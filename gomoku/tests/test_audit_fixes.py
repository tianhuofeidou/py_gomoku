"""五子棋全流程审查中复现问题的定向回归。"""
from argparse import Namespace
from contextlib import redirect_stdout
from copy import deepcopy
from io import StringIO
from importlib.util import module_from_spec, spec_from_file_location
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from gomoku import game, loss_book, memory, paths, protocol, service
from gomoku.adapter import server
from gomoku.core.deep_search import DeepSearch
from gomoku.core.engine import Engine
from gomoku.core.utils import BLACK, WHITE, EMPTY, empty_board
from gomoku.session import PlaySession
from gomoku.tools import eval_openings, ga_tune, replay_gui, tune_params


def point(text):
    return int(text[1:]) - 1, ord(text[0]) - ord('A')


def position(black, white, transform=lambda r, c, p: (r, c, p)):
    engine = Engine()
    moves = [transform(*point(label), player)
             for player, labels in ((BLACK, black), (WHITE, white)) for label in labels.split()]
    return engine, install(engine, moves)


def install(engine, moves):
    engine.reset(moves)
    board = empty_board()
    for r, c, p in engine.moves:
        board[r][c] = p
    return board


def completions(board, player):
    wins = set()
    for r in range(15):
        for c in range(15):
            if board[r][c] == EMPTY and game.check_win(board, r, c, player):
                wins.add((r, c))
    return wins


class AuditTactics(unittest.TestCase):
    def test_half_open_three_remote_end_is_common_defense(self):
        e, b = position('F8 G8 H6 H7 J5 J6 I4 K4', 'D8 J2 I6 G4 O1 A15 O15')
        sources = [point('H8'), point('J4')]
        self.assertTrue(all(e.search.sb[r][c] == 4 for r, c in sources))
        reason, points = e.search.tactical_candidates(b, WHITE)
        self.assertEqual((reason, points), ('opp-d33', {point('J8'): 80.}))
        b[7][9] = WHITE
        self.assertEqual([e.search._eval(b, *p, BLACK) for p in sources], [10, 10])

    def test_two_distinct_completions_on_one_axis(self):
        for color in (BLACK, WHITE):
            with self.subTest(color=color):
                e, b = position('E8 G8 I8 K8', 'A1 D1 G1 J1',
                                lambda r, c, p: (r, c, p if color == BLACK else 3 - p))
                table = e.search.sb if color == BLACK else e.search.sw
                self.assertEqual(table[7][7], 2)
                self.assertIn(point('H8'), e.search.tactical_candidates(b, color)[1])
                snapshot = deepcopy((table, e.search._direction_levels))
                journal = {}
                b[7][7] = color
                self.assertEqual(completions(b, color), {point('F8'), point('J8')})
                e.search.on_move(b, 7, 7, color, journal=journal, record_history=False)
                e.search.restore(journal)
                b[7][7] = EMPTY
                self.assertEqual((table, e.search._direction_levels), snapshot)

    def test_split_gaps_have_individual_sides(self):
        e = Engine()
        b = empty_board()
        for c in (3, 4, 6, 7, 9, 10):
            b[7][c] = BLACK
        records = e.pattern.analyze_direction(b, 7, 6, BLACK, 0, 1)
        self.assertEqual([rec['gap_sides'] for rec in records], [(2, 2), (2, 2)])

    def test_counter_four_forced_reply_preserves_attack(self):
        for change in (lambda r, c, p: (r, c, p), lambda r, c, p: (c, 14 - r, 3 - p)):
            e, b = position('E8 F8 G8 H6 H7 M4', 'D8 J7 K6 L5 A1 O15', change)
            r, c, color = change(*point('H8'), BLACK)
            self.assertIn((r, c), e.search.tactical_candidates(b, color)[1])
            for move, turn, expected in (('H8', BLACK, ['I8']), ('I8', WHITE, ['H9']),
                                         ('H9', BLACK, ['H5', 'H10'])):
                r, c, p = change(*point(move), turn)
                b[r][c] = p
                self.assertEqual(completions(b, p), {change(*point(x), turn)[:2] for x in expected})


class AuditSearch(unittest.TestCase):
    def test_book_controls_a_warm_root(self):
        e = Engine()
        e._opening_symmetry = 0
        b = empty_board()
        e.analyze_turn(b, BLACK)
        for label, p in (('H8', BLACK), ('G7', WHITE)):
            r, c = point(label)
            b[r][c] = p
            e.on_move(b, r, c, p)
        for _ in range(2):
            result = e.analyze_turn(b, BLACK)
            self.assertEqual(result['part4_result']['move'], point('F7'))
            self.assertEqual(e.opening_source, 'book')

    def test_explicit_roots_and_weights_override_cache(self):
        d = Engine().deep_search
        d.T0 = 1.
        d.MIN_SEARCH_PLIES = 0
        b = empty_board()
        for p, w in [((7, 7), 80.), ((7, 7), 50.), ((6, 6), 50.)]:
            rows = d.rank_candidates(b, {p: w}, BLACK)
            self.assertEqual([(x['r'], x['c']) for x in rows], [p])
            self.assertEqual(d._tree_root['edges'][0][:4], (*p, BLACK, w))

    def test_analysis_does_not_replace_session_search(self):
        with patch.dict(game.games, clear=True), patch.object(game, 'persist'):
            session = PlaySession('audit')
            session.engine._opening_symmetry = 0
            b = session.game.board()
            session.engine.analyze_turn(b, BLACK)
            session.place(7, 7, BLACK)
            d = session.engine.deep_search
            root, epoch, stats = d._tree_root, d._tree_epoch, d.cache_stats.copy()
            out = session.analyze(WHITE)
            self.assertTrue(out[1])
            self.assertIs(d._tree_root, root)
            self.assertEqual((d._tree_epoch, d.cache_stats), (epoch, stats))
            self.assertTrue(session.analysis_leaf_status)

    def test_observer_exception_restores_all_simulated_state(self):
        e, b = position('H8 F8', 'G7 G6')
        before = deepcopy((b, vars(e.search), e.moves))
        for depth in (1, 2, 3):
            with self.subTest(depth=depth):
                seen = []

                class Stop:
                    def record(self, kind, node, **data):
                        if kind == 'enter' and data['depth'] == depth:
                            seen.append(depth)
                            raise RuntimeError('interrupt after move')

                e.deep_search._debug_observer = Stop()
                with self.assertRaisesRegex(RuntimeError, 'interrupt after move'):
                    e._rank_search(b, {point('H7'): 95.}, BLACK, False)
                self.assertEqual(seen, [depth])
                self.assertEqual(b, before[0])
                self.assertEqual(e.moves, before[2])
                for name, value in before[1].items():
                    if isinstance(value, (dict, list)):
                        self.assertEqual(vars(e.search)[name], value, name)
                self.assertIsNone(e.deep_search._tree_root)
        e.deep_search._debug_observer = None
        fresh, fresh_board = position('H8 F8', 'G7 G6')
        roots = {point('H7'): 95.}
        self.assertEqual(e._rank_search(b, roots, BLACK, False),
                         fresh._rank_search(fresh_board, roots, BLACK, False))

    def test_root_keeps_first_batch_with_soft_risk(self):
        moves = 'H8 I9 I11 J9 K9 L8 G9 J8 F8 H10 G11'.split()
        e = Engine()
        b = install(e, [(*point(move), BLACK + i % 2) for i, move in enumerate(moves)])
        self.assertEqual(e.search.tactical_candidates(b, WHITE)[0], 'opp-d33')
        # 新叫权树里 G8 有下一手失误风险，尚非硬败，不得提前补查。
        for _ in range(2):
            with patch.object(e.search, '_vcf_proof', wraps=e.search._vcf_proof) as proof:
                r = e.analyze_turn(b, WHITE)['part4_result']
                proof.assert_called_once_with(b, WHITE)
            states = {(row['r'], row['c']): row['state'] for row in r['ranked']}
            self.assertEqual(states, {point('G8'): DeepSearch.STATE_EXISTS_LOSE,
                                      point('G10'): DeepSearch.STATE_LOSE,
                                      point('E8'): DeepSearch.STATE_LOSE})
            self.assertEqual(r['move'], point('G8'))
            node = e.deep_search._tree_root['children'][*point('G8'), WHITE]
            self.assertTrue(any(g['move_result'] and g['move_result']['state'] == DeepSearch.STATE_LOSE
                                for child in node['children'].values() for g in child['children'].values()))

    def test_root_checks_pending_when_first_batch_all_lose(self):
        # 仅控制根候选顺序。前三点均漏堵黑四，第二批 L8 既堵五又成五。
        e, b = position('H8 I8 J8 K8 L3 A1', 'G8 L4 L5 L6 L7')
        snapshot = deepcopy(b)
        original = e.search.tactical_candidates

        def ordered(board, player, *, root=False):
            if player == WHITE and board == snapshot:
                return 'opp-vcf', {point(k): 100. for k in ('A2', 'B1', 'C4', 'L8')}
            return original(board, player)

        with patch.object(e.search, 'tactical_candidates', new=ordered):
            for _ in range(2):
                r = e.analyze_turn(b, WHITE)['part4_result']
                states = {(row['r'], row['c']): row['state'] for row in r['ranked']}
                self.assertEqual(states, {point('A2'): -1, point('B1'): -1,
                                          point('C4'): -1, point('L8'): 1})
                self.assertEqual(r['move'], point('L8'))

    def test_text_trace_and_offline_recorder_use_first_tactical_batch(self):
        e, b = position('H8 J8 H6 J6', 'A1 C2 E3 G4')
        points = {(2, c): 100. for c in (1, 3, 5, 7)}
        reason = {BLACK: ('my-vcf', points), WHITE: (None, {})}
        outputs = []
        for deep, trace in ((e.deep_search, False), (e.deep_search, True),
                            (tune_params.RecordingSearch(e.search, record=True), False)):
            deep.T0 = 1.
            deep.MIN_SEARCH_PLIES = 0
            with patch.object(deep, '_tactical_result',
                              side_effect=lambda board, player: reason[player] if board == b0 else (None, {})), \
                 patch.object(deep, '_candidate_points', return_value=[]), redirect_stdout(StringIO()):
                b0 = deepcopy(b)
                rows = deep.rank_candidates(b, points, BLACK, trace=trace)
            self.assertEqual(len(rows), 3)
            outputs.append(rows)
        self.assertEqual(outputs[0], outputs[1])
        self.assertEqual(outputs[0], outputs[2])

    def test_recording_replays_gear_transitions_via_engine(self):
        self.assertFalse(hasattr(tune_params.Engine().search, '_choose_gear'))
        with patch.object(tune_params.Engine, '_opening_candidates', return_value=None):
            got = tune_params.search_position(
                {'moves': [(*point('H8'), BLACK), (*point('G7'), WHITE)], 'player': BLACK},
                tune_params.defaults(), t0=4)
        self.assertTrue(got['rows'])


class AuditEntrypoints(unittest.TestCase):
    def test_invalid_turn_and_board_leave_active_game_intact(self):
        brain = protocol.Brain()
        brain.handle('START 15')
        with patch.object(protocol.service, 'ai_move', side_effect=[((7, 7), [], False),
                                                                   ((6, 5), [], False)]):
            self.assertEqual(brain.handle('BEGIN'), '7,7')
            original_engine = brain.engine
            before = deepcopy((brain.board, brain.moves, brain.my_color, brain.engine.moves))
            for call in ('TURN 7,7', 'TURN 15,0', 'TURN a,b', 'TURN', 'TURN 1,2,3'):
                self.assertTrue(brain.handle(call).startswith('ERROR'))
            self.assertTrue(brain.read_board(StringIO('1,1,3\nDONE\n')).startswith('ERROR'))
            self.assertIs(brain.engine, original_engine)
            self.assertEqual((brain.board, brain.moves, brain.my_color, brain.engine.moves), before)
            self.assertEqual(brain.handle('TURN 6,6'), '5,6')

    def test_protocol_and_node_import_start_with_middle_cold_temperature(self):
        observed = []

        def analyze(e, b, p):
            with patch.object(e.deep_search, 'rank_candidates',
                              side_effect=lambda *args: observed.append(e.deep_search._initial_temperature()) or []):
                e._rank_search(b, {}, p, False)

        brain = protocol.Brain()
        with patch.object(protocol.service, 'ai_move',
                          side_effect=lambda b, m, p, engine: (analyze(engine, b, p), [], False)):
            brain.read_board(StringIO('7,7,2\nDONE\n'))
        with patch.dict(server.sessions, clear=True), patch.object(server, 'compute_move',
                side_effect=lambda e, b, m, p: (analyze(e, b, p), None, [], False)):
            server.handle({'type': 'move', 'session': 'audit', 'player': WHITE,
                           'moves': [{'r': 7, 'c': 7, 'player': BLACK}]})
        self.assertEqual(observed, [120., 120.])

    def test_ga_and_opening_evaluation_use_explicit_cold_settings(self):
        seen = []

        def stop(engine, board, player):
            deep = engine.deep_search
            seen.append((deep.OPENING_COLD_T0, deep.MIDDLE_COLD_T0, deep.CONTINUE_BASE))
            return {'part4_result': {'move': None}}

        base = dict(ga_tune.BASELINE, deep_t0=31.)
        with patch.object(Engine, 'analyze_turn', new=stop), patch.object(DeepSearch, 'T0', 160.), \
             patch.object(ga_tune, 'apply_params', side_effect=lambda cfg: setattr(DeepSearch, 'T0', cfg['deep_t0'])):
            ga_tune.play_game(base, base, [], use_fast_t0=False)
            ga_tune.play_game(base, base, [], fast_t0=17.)
            eval_openings.play_from(empty_board(), BLACK, Engine(), Engine(), 19.)
        self.assertEqual(seen, [(31., 31., 64.), (17., 17., 64.), (19., 19., 64.)])

    def test_android_draws_orientation_only_for_new_games(self):
        path = (Path(__file__).resolve().parents[2] /
                'android/app/src/main/python/android_api.py')
        spec = spec_from_file_location('gomoku_audit_android_api', path)
        api = module_from_spec(spec)
        spec.loader.exec_module(api)
        api._game_mod, api._service_mod = game, service
        archived = game.Game()
        archived.moves = [{'r': 7, 'c': 7, 'player': BLACK}]
        with patch.dict(game.games, {api.AndroidSession.SID: archived}, clear=True), \
             patch.object(game, 'persist'), patch('gomoku.core.engine.SystemRandom') as random:
            random.return_value.randrange.side_effect = [3, 5, 7]
            session = api.AndroidSession()
            self.assertEqual((session.engine._opening_symmetry, len(session.engine.moves)), (3, 1))
            session.undo()
            self.assertEqual(session.engine._opening_symmetry, 3)
            session.reset(WHITE)
            self.assertEqual(session.engine._opening_symmetry, 5)
            session.reset(BLACK)
            self.assertEqual(session.engine._opening_symmetry, 7)

    def test_desktop_keeps_old_archive_and_replay_reads_it(self):
        archived = game.Game()
        moves = [{'r': 7, 'c': 7, 'player': BLACK}, {'r': 6, 'c': 6, 'player': WHITE}]
        archived.history = [{'moves': moves, 'winner': WHITE, 'humanPlayer': BLACK,
                             'aiMode': 'external', 'engine': 'example'}]
        with tempfile.TemporaryDirectory() as tmp, patch.dict(game.games, clear=True):
            path = Path(tmp) / 'games.json'
            with patch.object(paths, 'games_file', return_value=str(path)), patch.object(paths, 'ensure_base'):
                archived.register('local')
                game.games.clear()
                game.load_all()
                new = PlaySession('local')
                self.assertEqual(new.game.history, archived.history)
                self.assertEqual(json.loads(path.read_text(encoding='utf-8'))['local']['history'],
                                 archived.history)
                records, errors = replay_gui.read_records(path)
        self.assertEqual(errors, [])
        self.assertEqual([(r.identity, r.our_color, r.result, len(r.moves)) for r in records],
                         [('local#1', 'black', 'loss', 2)])

    def test_seed_counts_old_internal_games_only_and_once(self):
        archived = game.Game()
        archived.history = [{'winner': WHITE, 'aiMode': 'external', 'humanPlayer': BLACK}]
        totals = dict(wins=0, losses=0, draws=0)
        with patch.dict(game.games, {'archive': archived}, clear=True), \
             patch.object(memory, '_global_memory', {'totals': totals, 'dualMem': {}}), \
             patch.object(memory, 'save_global_memory') as save:
            memory._seed_global_memory_from_games()
            self.assertEqual(totals['wins'], 0)
            archived.history.append({'winner': WHITE, 'humanPlayer': BLACK})
            memory._seed_global_memory_from_games()
            memory._seed_global_memory_from_games()
            self.assertEqual(totals, dict(wins=1, losses=0, draws=0))
            save.assert_called_once()


class AuditLossBook(unittest.TestCase):
    def test_fingerprints_cover_ordinary_candidates_front_book_and_rule(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'core').mkdir()
            for name in ('opening_book_data.py', 'ordinary_selector.py', 'opening_book_front.py'):
                (root / 'core' / name).write_text('old', encoding='utf-8')
            with patch.object(loss_book, '__file__', str(root / 'loss_book.py')):
                old = loss_book.current_fingerprint()
                for name, field in (('ordinary_selector.py', 'engine'), ('opening_book_front.py', 'book')):
                    source = root / 'core' / name
                    source.write_text('new', encoding='utf-8')
                    current = loss_book.current_fingerprint()
                    self.assertNotEqual(current[field], old[field])
                    self.assertFalse(loss_book._fp_matches(old, current))
                    source.write_text('old', encoding='utf-8')
                self.assertFalse(loss_book._fp_matches(old, dict(old, rule='other')))

    def test_active_batch_and_stale_selection_ignore_late_old_results(self):
        current = loss_book.current_fingerprint()
        old = dict(current, rule='older')
        batch = {'id': 'active', 'expectedStarts': [1, 2], 'fingerprint': current}
        case = {'id': 'case', 'status': 'pending', 'retestBatch': batch, 'retests': []}
        store = {'cases': [case]}
        for start in (1, 2):
            record = dict(startPly=start, result=loss_book.RETEST_WIN, fingerprint=current)
            loss_book._record_retest(case, record, store, batch_id='active')
            self.assertEqual(case['status'], 'pending' if start == 1 else 'passed')
        record = dict(startPly=1, result=loss_book.RETEST_LOSS, fingerprint=old)
        loss_book._record_retest(case, record, store, batch_id='old')
        self.assertEqual(case['status'], 'passed')
        self.assertEqual(loss_book.list_cases(fingerprint=current, store=store), [])
        self.assertEqual(loss_book.evaluate_status(case, old), 'pending')
        self.assertEqual(loss_book.list_cases(fingerprint=old, store=store), [case])



    def test_stale_cli_includes_previously_passed_older_version(self):
        from gomoku.tools import loss_book as cli

        current = loss_book.current_fingerprint()
        old = dict(current, rule='old-rule')
        prior = dict(id='prior-case', status='passed', fingerprint=old, manualPly=1)
        recent = dict(id='recent-case', status='passed', fingerprint=current, manualPly=1)
        with patch.object(loss_book, 'load_store', return_value={'cases': [prior, recent]}), \
             patch.object(loss_book, 'retest_starts', return_value=[]) as starts, \
             redirect_stdout(StringIO()):
            self.assertEqual(cli.cmd_retest(Namespace(stale=True, id=None)), 0)
        starts.assert_called_once_with(prior, manual_ply=1)
