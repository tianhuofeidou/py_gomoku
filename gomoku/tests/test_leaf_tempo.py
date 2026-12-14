"""实走温尽边界、缓存及离线重放的普通叶子先手分回归。"""
import copy
import math
import unittest
from unittest.mock import patch

from gomoku.core.deep_search import DeepSearch
from gomoku.core.engine import Engine
from gomoku.core.utils import BLACK, WHITE, EMPTY, empty_board
from gomoku.tests.test_leaf_value import engine_with, set_cell_state
from gomoku.tools import tune_params as tune


BASE = (320, 220, 140, 80, 320, 220, 140, 80, 140, 80, 40, 0)
VALUES = (325, 275, 230, 185, 275, 230, 170, 115, 90, 67.5, 45, 22.5)


def waiting_score(*scores):
    return sum(x * (.5 + .5 * min(1., x / 160.) ** 2) for x in scores)


def tax(diff):
    x = abs(diff)
    return math.copysign(.05 * x + 475 * (1 - math.exp(-x / 500)), diff)


def snapshot(e, board):
    s = e.search
    return copy.deepcopy((board, s.sb, s.sw, s._subclass_counts, s._tactical_bits,
                          s._position_bits, s.gear, s.gear_progress, s._gear_active))


class LeafTempoTest(unittest.TestCase):
    def cutoff(self, ds, board, player, turn, branch=()):
        return ds._cutoff_leaf(board, ds._position_node(board), branch, [],
                               player, turn, -1., 1.)

    def quiet_totals(self, board):
        # 独立重建并逐格核算真值；这些真实局面在评估时没有原始必杀子类。
        search = Engine().search
        search.rebuild_all(board)
        totals, tops = {}, {}
        for side, state in ((BLACK, search.sb), (WHITE, search.sw)):
            points = []
            for r, row in enumerate(board):
                for c, cell in enumerate(row):
                    if cell == EMPTY:
                        grade = state[r][c]
                        self.assertGreaterEqual(grade, 5)
                        if grade < 17:
                            points.append(grade - 5)
            totals[side], tops[side] = sum(BASE[i] for i in points), max((VALUES[i] for i in points), default=0.)
        return totals, tops

    def test_rank_after_own_move_and_after_reply_for_both_colors(self):
        root, reply = (12, 12), (12, 2)
        for player in (BLACK, WHITE):
            opp = 3 - player
            for depth in (1, 2):
                with self.subTest(player=player, depth=depth):
                    e, board = engine_with([(7, 7, player), (2, 2, opp),
                                            (7, 8, player), (2, 3, opp)])
                    ds = e.deep_search
                    ds.T0 = 1.
                    before = snapshot(e, board)
                    leaf_board = copy.deepcopy(board)
                    leaf_board[root[0]][root[1]] = player
                    if depth == 2:
                        leaf_board[reply[0]][reply[1]] = opp
                    totals, tops = self.quiet_totals(leaf_board)
                    turn = opp if depth == 1 else player
                    self.assertGreater(tops[turn], 0.)
                    # 两个连二的接应按原盘逐点核算，双方都有威胁时不再另加先手分。
                    mine = (96, 128, 128, 96)
                    other = (128, 128, 96)
                    expected = tax(sum(mine) - waiting_score(*other) if turn == player
                                   else waiting_score(*mine) - sum(other))

                    def candidates(_board, side, n=5, plies=0):
                        point = root if side == player else reply
                        return [(*point, 100.)]

                    with patch.object(DeepSearch, 'MIN_SEARCH_PLIES', depth), \
                            patch.object(ds, '_candidate_points', side_effect=candidates):
                        rows = ds.rank_candidates(board, {root: 100.}, player)
                    self.assertEqual(rows[0]['state'], ds.STATE_NONE)
                    self.assertAlmostEqual(rows[0]['score'], expected)
                    leaf = ds._tree_root['children'][(*root, player)]
                    if depth == 2:
                        leaf = leaf['children'][(*reply, opp)]
                    self.assertEqual(leaf['frontier']['to_move'], turn)
                    self.assertEqual(leaf['frontier']['depth'], depth)
                    self.assertEqual(snapshot(e, board), before)
                    self.assertIsNone(ds._leaf_turn)

    def test_both_leaf_caches_separate_turn_and_score_viewpoint(self):
        for memo in (False, True):
            with self.subTest(root_memo=memo):
                e, board = engine_with([])
                ds = e.deep_search
                set_cell_state(e, BLACK, 0, 0, 5)
                set_cell_state(e, WHITE, 0, 0, 7)
                if memo:
                    ds._root_pass = dict(memo_leaves=True, leaves={})
                else:
                    ds._begin_search_cache(board, False)
                black_turn = tax(320)
                white_turn = tax(-140)
                for turn, expected in ((BLACK, black_turn), (WHITE, white_turn), (BLACK, black_turn)):
                    for player, sign in ((BLACK, 1), (WHITE, -1)):
                        self.assertAlmostEqual(self.cutoff(ds, board, player, turn), sign * expected)
                self.assertEqual(ds.leaf_eval_stats['heuristic'], 4)
                if memo:
                    self.assertEqual(len(ds._root_pass['leaves']), 4)
                else:
                    self.assertEqual(ds.cache_stats['leaf_hits'], 2)

    def test_no_point_ties_square_depth_and_history(self):
        e, board = engine_with([])
        ds = e.deep_search
        self.assertEqual(self.cutoff(ds, board, BLACK, BLACK), 0.)
        for grade, value in ((16, 22.5), (6, 275.), (5, 325.)):
            with self.subTest(grade=grade):
                # 两个最强点并列，双方普通基础和相同；不把候选分误当先手分。
                for side in (BLACK, WHITE):
                    for c in (2, 3):
                        set_cell_state(e, side, 2, c, grade)
                expected = tax(100 * (value / 325) ** 2) if grade == 16 else tax(2 * (BASE[grade-5] * 1.4))
                self.assertAlmostEqual(self.cutoff(ds, board, BLACK, BLACK), expected)
                with patch.object(ds, '_candidate_points', side_effect=AssertionError('不生成候选')):
                    e.search._advance_gear_progress(BLACK, 40)
                    branch = [(i, 14, BLACK if i % 2 == 0 else WHITE, 20.) for i in range(7)]
                    self.assertAlmostEqual(self.cutoff(ds, board, BLACK, BLACK, branch), expected)
        set_cell_state(e, WHITE, 2, 2, 17)
        set_cell_state(e, WHITE, 2, 3, 17)
        self.assertAlmostEqual(self.cutoff(ds, board, BLACK, WHITE), tax(2 * (320 + 128)))

    def test_max_uses_value_not_grade_order_without_scanning_cells(self):
        e, _board = engine_with([])
        ds = e.deep_search
        set_cell_state(e, BLACK, 2, 2, 8)  # 185
        set_cell_state(e, BLACK, 2, 3, 9)  # 275，编号较大但分值较高
        # 隔离战术和协同计算，先手分本身仍只读增量计数。
        with patch.object(ds, '_tactical_result', return_value=(None, {})), \
                patch.object(ds, '_leaf_support', return_value={(2, 2): (8, 0.), (2, 3): (9, 0.)}), \
                patch.object(e.search, 'sb', object()), patch.object(e.search, 'sw', object()):
            value = self.cutoff(ds, object(), BLACK, BLACK)
        self.assertAlmostEqual(value, tax(80 + 320 + 100 * (275 / 325) ** 2))

    def test_kill_tiers_ignore_tempo(self):
        e, board = engine_with([])
        ds = e.deep_search
        set_cell_state(e, BLACK, 7, 7, 5)
        # 保持在静态评分入口，逐一验证六档既有值，而非展开战术预算探针。
        with patch.object(ds, 'TACTICAL_FREE_PLIES', None):
            for grade, my_value, opp_value in ((0, 920., -920.), (1, 850., -700.),
                                               (4, 650., -500.)):
                set_cell_state(e, WHITE, 7, 8, grade)
                for turn in (BLACK, WHITE):
                    self.assertEqual(self.cutoff(ds, board, WHITE, turn), my_value)
                    self.assertEqual(self.cutoff(ds, board, BLACK, turn), opp_value)

    def test_downgraded_d34_is_counted_without_mutating_index(self):
        e, board = engine_with([])
        ds = tune.RecordingSearch(e.search, record=True)
        set_cell_state(e, BLACK, 7, 7, 3)
        set_cell_state(e, BLACK, 8, 8, 13)
        before = snapshot(e, board)
        with patch.object(ds, '_tactical_result', return_value=(None, {})), \
                patch.object(e.search, '_decision_subclass', return_value=8) as downgrade:
            value = self.cutoff(ds, board, BLACK, BLACK)
        downgrade.assert_called_once_with(board, 7, 7, BLACK, 3)
        tempo = 100 * (185 / 325) ** 2
        self.assertAlmostEqual(value, tax(80 + 140 + 56 + tempo))
        constant, terms = tune.flatten(value)
        counts = [0] * 24
        counts[8 - 5] = counts[13 - 5] = 1
        self.assertEqual(terms, [[1., counts + [1., tempo, 56.]]])
        self.assertAlmostEqual(tune.replay_row(dict(constant=constant, terms=terms), tune.defaults())[0], value)
        self.assertEqual(snapshot(e, board), before)

    def test_tactical_probe_uses_next_turn_and_converts_once(self):
        for turn in (BLACK, WHITE):
            opp = 3 - turn
            with self.subTest(turn=turn):
                e, board = engine_with([(7, c, opp) for c in range(4, 8)]
                    + [(7, 3, turn), (2, 2, opp), (2, 3, opp), (12, 2, turn), (12, 3, turn)])
                ds = tune.RecordingSearch(e.search, record=True)
                reason, points = ds._tactical_result(board, turn)
                self.assertEqual(reason, 'opp-five')
                self.assertEqual(set(points), {(7, 8)})
                leaf_board = copy.deepcopy(board)
                leaf_board[7][8] = turn
                totals, tops = self.quiet_totals(leaf_board)
                self.assertGreater(tops[opp], 0.)
                # 堵五后轮到原进攻方，其三个威胁点全额计算。
                expected = tax(152 + 160 + 128 - waiting_score(128, 128, 96))
                before = snapshot(e, board)
                for player in (opp, turn):
                    sign = 1 if player == opp else -1
                    value = self.cutoff(ds, board, player, turn)
                    self.assertAlmostEqual(value, sign * expected)
                    constant, terms = tune.flatten(value)
                    self.assertEqual(len(terms), 1)
                    self.assertEqual(terms[0][0], sign)
                    self.assertEqual(terms[0][1][25:28], [0., 88., -1])
                    self.assertAlmostEqual(tune.replay_row(dict(constant=constant, terms=terms),
                                                           tune.defaults())[0], sign * expected)
                self.assertEqual(ds.cache_stats['tactical_probe_moves'], 2)
                self.assertEqual(snapshot(e, board), before)

    def test_turn_context_is_restored_even_on_exception(self):
        e, board = engine_with([])
        ds = e.deep_search
        ds._leaf_turn = WHITE
        with patch.object(ds, '_leaf_score', side_effect=RuntimeError('断开评分')) as score:
            with self.assertRaisesRegex(RuntimeError, '断开评分'):
                self.cutoff(ds, board, BLACK, BLACK)
        score.assert_called_once_with(board, (), 'stale', BLACK, [])
        self.assertEqual(ds._leaf_turn, WHITE)

    def test_support_on_f9_and_color_swap(self):
        moves = "H8 G8 F8 G7 G9 F10 H10 I11 E7 D6 E9 H9 F7 E6 F6 F5 C9 B10 D9 F9"
        for first in (BLACK, WHITE):
            second = 3 - first
            e, board = engine_with([(int(m[1:])-1, ord(m[0])-65, first if i % 2 == 0 else second)
                                    for i, m in enumerate(moves.split())])
            ds = e.deep_search
            before = snapshot(e, board)
            for side, expected in ((first, 744.), (second, 356.)):
                table = e.search.sb if side == BLACK else e.search.sw
                self.assertEqual(sum(v for _, v in ds._leaf_support(board, table, side, {}).values()), expected)
            expected = tax(sum((128, 144, 128, 296, 236, 132, 212, 288))
                           - waiting_score(88, 128, 128, 268, 196, 148, 196, 104))
            self.assertAlmostEqual(ds._stale_result_score(board, second, turn=first), -expected)
            self.assertAlmostEqual(ds._stale_result_score(board, first, turn=first), expected)
            self.assertEqual(snapshot(e, board), before)

    def test_support_excludes_same_line_and_occupied_points(self):
        e, board = engine_with([(8, c, BLACK) for c in (2, 3, 4)] + [(8, 5, WHITE)])
        ds = e.deep_search
        for c in (0, 1):
            source = e.search.threat_source(BLACK, 8 * 15 + c, e.search.sb[8][c])
            self.assertEqual(source, sum(1 << (8 * 15 + i) for i in (2, 3, 4)))
        # A9、B9同源，仅计C7/C8/C10/C11及B9附近的D8/D10。
        self.assertEqual(ds._leaf_support(board, e.search.sb, BLACK, {}), {(8, 0): (8, 32.), (8, 1): (8, 80.)})

    def test_shared_and_independent_threats_replay(self):
        for turn in (BLACK, WHITE):
            waiting = 3 - turn
            e, board = engine_with([])
            for side in (turn, waiting):
                set_cell_state(e, side, 0, 0, 7)
                set_cell_state(e, side, 0, 4, 8)
            set_cell_state(e, turn, 4, 0, 6)
            set_cell_state(e, waiting, 4, 4, 7)
            ds = tune.RecordingSearch(e.search, record=True)
            for player, sign in ((turn, 1), (waiting, -1)):
                with self.subTest(turn=turn, player=player):
                    value = ds._stale_result_score(board, player, turn=turn)
                    expected = sign * tax(140 + 80 + 220 - waiting_score(140))
                    self.assertAlmostEqual(value, expected)
                    constant, terms = tune.flatten(value)
                    score, _ = tune.replay_row(dict(constant=constant, terms=terms),
                                               tune.defaults(), gradient=True)
                    self.assertAlmostEqual(score, expected)

    def test_discount_threshold_includes_support_and_replay_gradient(self):
        e, board = engine_with([])
        ds = tune.RecordingSearch(e.search, record=True)
        set_cell_state(e, BLACK, 3, 2, 7)
        set_cell_state(e, WHITE, 3, 8, 7)
        # 双方各140，黑方多一个不邻近的独立四潜力点，不应进入评价。
        set_cell_state(e, BLACK, 12, 12, 13)
        for bonus in (0., 19., 20., 21., 200.):
            with patch.object(ds, '_leaf_support', side_effect=lambda b, s, p, d: {
                    (3, 2 if p == BLACK else 8): (7, bonus)}):
                for turn in (BLACK, WHITE):
                    value = ds._stale_result_score(board, BLACK, turn=turn)
                    sign = 1 if turn == BLACK else -1
                    expected = tax(sign * (140 + bonus - waiting_score(140 + bonus)))
                    self.assertAlmostEqual(value, expected)
                    constant, terms = tune.flatten(value)
                    row = dict(constant=constant, terms=terms)
                    base = tune.defaults()
                    score, grad = tune.replay_row(row, base, gradient=True)
                    self.assertAlmostEqual(score, expected)
                    if bonus != 20.:  # 阈值处只有单侧导数
                        for index in (2, 14):
                            key = tune.LEAF_KEYS[index]
                            def shifted(step):
                                return tune.replay_row(row, dict(base, **{key: base[key]+step}))[0]
                            # 分差为零时绝对值压缩的二阶导数跳变，消去中心差分的一阶误差。
                            coarse = (shifted(.001) - shifted(-.001)) / .002
                            fine = (shifted(.0005) - shifted(-.0005)) / .001
                            self.assertAlmostEqual(grad[index], 2 * fine - coarse)

    def test_fixed_signed_tempo_old_replay_and_gradient(self):
        e, board = engine_with([])
        ds = tune.RecordingSearch(e.search, record=True)
        base = tune.defaults()
        set_cell_state(e, BLACK, 3, 2, 5)
        set_cell_state(e, WHITE, 3, 2, 13)
        changed = dict(base, my_0=400., opp_8=100.)
        with tune.parameter_scope(changed):
            value = self.cutoff(ds, board, BLACK, WHITE)
        constant, terms = tune.flatten(value)
        feature = terms[0][1]
        tempo = -100 * (90 / 325) ** 2
        self.assertEqual(feature[24:], [1., tempo, 0.])
        row = dict(constant=constant, terms=terms)
        self.assertAlmostEqual(value, tax(400 - 100 + tempo))
        self.assertAlmostEqual(tune.replay_row(row, changed)[0], value)
        score, grad = tune.replay_row(row, base, gradient=True)
        self.assertAlmostEqual(score, tax(180 + tempo))
        for index in (0, 20):
            key = tune.LEAF_KEYS[index]
            above, below = dict(base), dict(base)
            above[key] += .001
            below[key] -= .001
            slope = (tune.replay_row(row, above)[0] - tune.replay_row(row, below)[0]) / .002
            self.assertAlmostEqual(slope, grad[index], places=7)
        legacy = dict(constant=constant, terms=[[1., feature[:24] + [1.2]]])
        old_score, old_grad = tune.replay_row(legacy, base, gradient=True)
        self.assertAlmostEqual(old_score, tax(320 - 1.2 * 140))
        self.assertAlmostEqual(old_grad[20], -1.2 * old_grad[0])
