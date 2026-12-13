"""Runtime regressions; all persistence is redirected to temporary storage."""
import copy
import json
import os
import random
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from gomoku import game, memory, service
from gomoku.adapter import server, ai_move
from gomoku.core.engine import Engine
from gomoku.core.search import DEFAULT_GEAR
from gomoku.core.deep_search import DeepSearch
from gomoku.core.utils import BLACK, WHITE, empty_board
from gomoku.session import PlaySession


class RegressionTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.home = tmp.name
        for context in (
                patch.dict(os.environ, {'GOMOKU_HOME': self.home, 'DSH_GOMOKU_GA': '0',
                                        'DSH_GOMOKU_USE_NET': '0'}),
                patch.object(game, 'games', {}),
                patch.object(memory, '_global_memory', None),
                patch.object(server, 'sessions', {}),
                patch.object(service, '_engine', None)):
            context.start()
            self.addCleanup(context.stop)

    def board_engine(self, stones):
        board = empty_board()
        e = Engine()
        for r, c, p in stones:
            board[r][c] = p
            e.on_move(board, r, c, p)
        return board, e

    def test_recursive_forced_block_for_both_colors(self):
        for attacker in (BLACK, WHITE):
            defender = 3 - attacker
            board, e = self.board_engine(
                [(7, c, attacker) for c in (4, 5, 6, 7)] +
                [(7, 3, defender), (2, 10, defender), (12, 12, defender)] +
                [(1, c, defender) for c in (2, 3, 4)])
            self.assertEqual(e.deep_search._candidate_points(board, defender), [(7, 8, 100.0)])
            self.assertEqual(e.analyze_turn(board, defender)['part4_result']['move'], (7, 8))

    def test_own_win_precedes_block(self):
        board, e = self.board_engine([(7, c, BLACK) for c in (4, 5, 6, 7)] +
                                     [(1, c, WHITE) for c in (4, 5, 6, 7)])
        for p, row in ((BLACK, 7), (WHITE, 1)):
            self.assertTrue(all(r == row for r, c, w in e.deep_search._candidate_points(board, p)))

    def test_recursive_defense_preserves_all_points_and_weights_before_batching(self):
        board, e = self.board_engine([(7, c, BLACK) for c in (5, 6, 7)])
        reason, points = e.search.tactical_candidates(board, WHITE)
        self.assertEqual(reason, 'opp-vcf')
        self.assertEqual({(r, c): w for r, c, w in e.deep_search._candidate_points(board, WHITE, n=1)},
                         points)
        points = {(0, c): 100.0 if c == 0 else 80.0 for c in range(8)}
        with patch.object(e.search, 'tactical_candidates', return_value=('opp-vcf', points)):
            self.assertEqual(e.deep_search._candidate_points(board, WHITE),
                             [(r, c, w) for (r, c), w in points.items()])

    def test_fallback_attack_defense_modes_are_symmetric(self):
        """黑白候选评分模式必须对称：进攻列表用 attack，防守列表用 defend。

        旧实现按 player==WHITE 硬编码，黑方进攻候选会被按 defend 评分，
        机机/黑方对局因此不主动造威胁。"""
        board, e = self.board_engine(
            [(5, c, BLACK) for c in (5, 6, 7)] +
            [(9, c, WHITE) for c in (7, 8, 9)])
        orig = e.search._candidate_score
        calls = []

        def spy(b, r, c, player, mode):
            calls.append((player, mode))
            return orig(b, r, c, player, mode)

        with patch.object(e.search, '_dual_score', return_value=0.0), \
                patch.object(e.search, '_candidate_score', side_effect=spy):
            e.search._fallback_by_count(board, 3, 2, player=BLACK)
        self.assertEqual(set(calls), {(BLACK, 'attack'), (WHITE, 'defend')})

        calls.clear()
        with patch.object(e.search, '_dual_score', return_value=0.0), \
                patch.object(e.search, '_candidate_score', side_effect=spy):
            e.search._fallback_by_count(board, 3, 2, player=WHITE)
        self.assertEqual(set(calls), {(WHITE, 'attack'), (BLACK, 'defend')})

    def test_defense_candidates_include_threat_adjacent_gaps(self):
        """防守反推必须包含紧贴威胁点的缝位，不能被漏掉（F9/G9 回归）。"""
        moves = [(7, 7, BLACK), (6, 6, WHITE), (5, 5, BLACK), (5, 7, WHITE),
                 (7, 5, BLACK), (4, 5, WHITE), (7, 6, BLACK), (7, 4, WHITE),
                 (6, 5, BLACK), (5, 4, WHITE), (6, 3, BLACK), (4, 4, WHITE),
                 (6, 4, BLACK), (4, 6, WHITE), (4, 7, BLACK), (3, 5, WHITE),
                 (6, 8, BLACK)]
        board, e = self.board_engine(moves)
        reason, points = e.search.tactical_candidates(board, WHITE)
        self.assertEqual(reason, 'opp-vcf')
        # F10 是威胁点中心；F9/G9 是紧贴威胁点的两个缝位防守点。
        self.assertIn((9, 5), points)
        self.assertIn((8, 5), points)
        self.assertIn((8, 6), points)
        self.assertEqual(points[(9, 5)], 100.0)
        self.assertEqual(points[(8, 5)], 80.0)
        self.assertEqual(points[(8, 6)], 80.0)

    def test_local_update_journal_restores_state(self):
        rng = random.Random(7)
        board, e = self.board_engine([])
        for i, (r, c) in enumerate([(2, 4)] + rng.sample([(r, c) for r in range(15)
                                                        for c in range(15) if (r, c) != (2, 4)], 29)):
            p = 1 + i % 2
            board[r][c] = p
            before = copy.deepcopy((e.search.sb, e.search.sw,
                                    e.search._proximity_tables))
            journal = {}
            e.search.on_move(board, r, c, p, journal=journal, record_history=False)
            e.search.restore(journal)
            self.assertEqual((e.search.sb, e.search.sw,
                              e.search._proximity_tables), before)
            e.on_move(board, r, c, p)

    def test_memory_bonus_respects_all_symmetries(self):
        gm = memory.global_memory()
        gm['goodLines'] = [{'ai': [{'r': 8, 'c': 9}]}]
        bonus = memory.move_memory_bonus()
        for transform in memory.SYMMS:
            self.assertEqual(bonus[transform(8, 9)], memory.MEM_W_WIN)

    def test_server_replaces_equal_length_or_changed_prefix(self):
        histories = [[(7, 7, 1)], [(0, 0, 1)],
                     [(7, 7, 1), (6, 6, 2), (8, 8, 1)], [(7, 7, 1)]]
        with patch.object(server, 'compute_move', return_value=(1, 1, [], False)):
            for history in histories:
                moves = [dict(r=r, c=c, player=p) for r, c, p in history]
                out = server.handle({'id': 9, 'type': 'move', 'session': 's', 'moves': moves})
                self.assertTrue(out['ok'])
                expected = empty_board()
                for r, c, p in history:
                    expected[r][c] = p
                self.assertEqual(server.sessions['s'].board, expected)
                self.assertEqual(server.sessions['s'].engine.moves, history)

    def test_server_appends_without_replacing_engine(self):
        with patch.object(server, 'compute_move', return_value=(1, 1, [], False)):
            first = [{'r': 7, 'c': 7, 'player': 1}]
            server.handle({'type': 'move', 'session': 's', 'moves': first})
            engine = server.sessions['s'].engine
            server.handle({'type': 'move', 'session': 's', 'moves': first + [{'r': 6, 'c': 6, 'player': 2}]})
            self.assertIs(server.sessions['s'].engine, engine)

    def test_invalid_request_preserves_session_and_id(self):
        with patch.object(server, 'compute_move', return_value=(1, 1, [], False)):
            first = [{'r': 7, 'c': 7, 'player': 1}]
            server.handle({'type': 'move', 'session': 's', 'moves': first})
            for bad in ({'r': -1, 'c': 0, 'player': 2}, {'r': 7, 'c': 7, 'player': 2}):
                result = server.handle({'id': 42, 'type': 'move', 'session': 's', 'moves': first + [bad]})
                self.assertFalse(result['ok'])
                self.assertEqual(result['id'], 42)
                self.assertEqual(server.sessions['s'].count, 1)

    def test_sessions_are_independent_and_reset_all_state(self):
        one, two = PlaySession('one'), PlaySession('two')
        self.assertIsNot(one.engine, two.engine)
        one.place(7, 7, BLACK)
        one.place(6, 6, WHITE)
        one.engine.search.gear[BLACK] = 1
        one.engine.search.gear_progress[BLACK] = 91
        one.undo('last')
        self.assertEqual(one.engine.moves, [(7, 7, BLACK)])
        self.assertEqual(one.engine.search.gear_progress[BLACK], 0)
        self.assertEqual(one.engine.search.gear[BLACK], DEFAULT_GEAR)
        one.reset()
        self.assertEqual(one.engine.moves, [])
        self.assertEqual(two.engine.moves, [])

    def test_pvp_analysis_returns_candidates_without_placing_move(self):
        session = PlaySession('pvp-analysis')
        session.reset(mode='pvp')
        self.assertTrue(session.place(7, 7, BLACK)['ok'])
        before_moves = copy.deepcopy(session.game.moves)
        ranked = [{'r': 6, 'c': 6, 'score': 42.0, 'state': 0, 'state_name': '无'}]
        analysis = {'part4_result': {'move': (6, 6), 'ranked': ranked}}
        with patch.object(session.engine, 'analyze_turn', return_value=analysis) as analyze:
            move, actual_ranked, net_used = session.analyze()
        self.assertEqual(move, (6, 6))
        self.assertEqual(actual_ranked, ranked)
        self.assertFalse(net_used)
        self.assertEqual(session.game.moves, before_moves)
        self.assertEqual(session.game.current_player(), WHITE)
        analyze.assert_called_once_with(session.game.board(), WHITE)

    def test_pvp_analysis_empty_board_recommends_center_without_placing(self):
        session = PlaySession('pvp-empty-analysis')
        session.reset(mode='pvp')
        move, ranked, net_used = session.analyze()
        self.assertEqual(move, (7, 7))
        self.assertEqual([(x['r'], x['c']) for x in ranked], [(7, 7)])
        self.assertFalse(net_used)
        self.assertEqual(session.game.moves, [])
        self.assertEqual(session.engine.moves, [])

    def test_real_moves_only_keep_current_gear_state(self):
        board, e = self.board_engine([(7, 7, BLACK), (6, 6, WHITE)])
        self.assertEqual(e.search._gear_context(), (3, 3, 0, 0))
        self.assertNotIn('zero_history', vars(e.search))
        self.assertNotIn('zero_active', vars(e.search))

    def test_compute_move_honors_black(self):
        board, e = self.board_engine([(7, c, BLACK) for c in range(4, 8)] + [(7, 3, WHITE)])
        self.assertEqual(e.compute_move(board, BLACK), (7, 8))
        with patch.object(e, 'analyze_turn', wraps=e.analyze_turn) as analyze:
            e.compute_move(board, BLACK)
            self.assertEqual(analyze.call_args.args[1], BLACK)

    def finish_game(self, sid):
        g = game.Game()
        g.register(sid)
        for r, c, p in [(7, 0, 1), (0, 0, 2), (7, 1, 1), (0, 2, 2),
                        (7, 2, 1), (0, 4, 2), (7, 3, 1), (0, 6, 2), (7, 4, 1)]:
            self.assertTrue(g.place(r, c, p)['ok'])
        return g

    def test_terminal_undo_reverses_only_its_own_record_after_reload(self):
        self.finish_game('other')
        g = self.finish_game('one')
        self.assertEqual(memory.global_memory()['totals']['losses'], 2)
        game.games.clear()
        game.load_all()
        g = game.games['one']
        g.undo_last_move()
        gm = memory.global_memory()
        self.assertEqual(gm['totals']['losses'], 1)
        self.assertEqual(len(gm['badLines']), 1)
        self.assertEqual(sum(gm['lossByType'].values()), 1)
        self.assertFalse(g.archived)
        self.assertEqual(g.sid, 'one')
        self.assertEqual(g.history, [])
        g.exec('draw', 'human')
        self.assertEqual(gm['totals'], {'wins': 0, 'losses': 1, 'draws': 1})
        self.assertEqual(len(g.history), 1)
        g.undo_last_move()
        self.assertEqual(gm['totals']['draws'], 0)

    def test_legacy_terminal_undo(self):
        g = self.finish_game('legacy')
        g.history[-1].pop('memoryReceipt')
        memory.global_memory()['badLines'][-1].pop('resultId')
        g.undo_last_move()
        self.assertEqual(memory.global_memory()['totals']['losses'], 0)
        self.assertEqual(memory.global_memory()['badLines'], [])
        g.place(7, 4, BLACK)
        self.assertEqual(memory.global_memory()['totals']['losses'], 1)

    def test_new_game_retains_history(self):
        s = PlaySession('local')
        s.game = self.finish_game('local')
        s.reset()
        self.assertEqual(len(s.game.history), 1)

    def test_ga_is_opt_in_and_path_is_shared(self):
        self.assertIs(server.load_ga_params, service.load_ga_params)
        self.assertIs(ai_move.load_ga_params, service.load_ga_params)
        with patch.object(service.G, 'apply_params') as apply:
            for loader in (service.load_ga_params, server.load_ga_params, ai_move.load_ga_params):
                loader()
            apply.assert_not_called()
            with patch.dict(os.environ, {'DSH_GOMOKU_GA': '1'}):
                service.load_ga_params()
            apply.assert_called_once()
            self.assertIn('deep_t0', apply.call_args.args[0])

    def test_opening_is_identical_in_both_adapters(self):
        moves = [{'r': 7, 'c': 7, 'player': 1}, {'r': 6, 'c': 6, 'player': 2}]
        root = Path(__file__).resolve().parents[2]
        for symmetry in range(8):
            with self.subTest(symmetry=symmetry):
                # 两个独立进程各自会抽签；比较入口一致性时固定同一方向，保留完整输出断言。
                with patch('gomoku.core.engine.SystemRandom') as source:
                    source.return_value.randrange.return_value = symmetry
                    result = server.handle({'type': 'move', 'session': f'opening-{symmetry}',
                                            'moves': moves, 'player': 1})
                child = (
                    'from unittest.mock import patch\n'
                    'from gomoku.core.deep_search import DeepSearch\n'
                    + ''.join(f'DeepSearch.{name} = {getattr(DeepSearch, name)!r}\n'
                              for name in ('MIN_SEARCH_PLIES', 'TACTICAL_FREE_PLIES',
                                           'TACTICAL_BATCH_SIZE', 'MIDDLE_COLD_T0'))
                    + 'from gomoku.adapter.ai_move import main\n'
                    "with patch('gomoku.core.engine.SystemRandom') as source:\n"
                    f'    source.return_value.randrange.return_value = {symmetry}\n'
                    '    main()\n')
                out = subprocess.run([sys.executable, '-B', '-c', child],
                                     input=json.dumps({'moves': moves, 'player': 1}), text=True,
                                     capture_output=True, cwd=root, timeout=15, check=True)
                once = json.loads(out.stdout)
                self.assertEqual(once, {k: result[k] for k in ('row', 'col', 'ranked', 'net_used')})

    def test_removed_network_api(self):
        e = Engine()
        self.assertFalse(hasattr(e, 'use_decision_net'))
        self.assertFalse(hasattr(e, '_decision_pick'))
        self.assertFalse(hasattr(e.deep_search, 'use_nn'))
        self.assertFalse(hasattr(e.deep_search, 'model_path'))
        with self.assertRaises(TypeError):
            Engine(use_decision_net=True)



# 本轮发布默认改为8/3/120；以下旧机制回归显式固定旧口径。
from gomoku.tests._legacy_defaults import enter_legacy as _enter_legacy, leave_legacy as _leave_legacy

def setUpModule():
    _enter_legacy()

def tearDownModule():
    _leave_legacy()
if __name__ == '__main__':
    unittest.main()
