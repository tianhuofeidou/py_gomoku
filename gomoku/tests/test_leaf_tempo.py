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


VALUES = (325, 275, 230, 185, 275, 230, 170, 115, 90, 67.5, 45, 22.5)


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
                            points.append(VALUES[grade - 5])
            totals[side], tops[side] = sum(points), max(points, default=0.)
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
                    delta = 100 * (tops[turn] / 325) ** 2
                    expected = tax(totals[player] - totals[opp] + (delta if turn == player else -delta))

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
                set_cell_state(e, WHITE, 0, 0, 6)
                if memo:
                    ds._root_pass = dict(memo_leaves=True, leaves={})
                else:
                    ds._begin_search_cache(board, False)
                black_turn = tax(50 + 100)
                white_turn = tax(50 - 100 * (275 / 325) ** 2)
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
                expected = tax(100 * (value / 325) ** 2)
                self.assertAlmostEqual(self.cutoff(ds, board, BLACK, BLACK), expected)
                with patch.object(ds, '_candidate_points', side_effect=AssertionError('不生成候选')):
                    e.search._advance_gear_progress(BLACK, 40)
                    branch = [(i, 14, BLACK if i % 2 == 0 else WHITE, 20.) for i in range(7)]
                    self.assertAlmostEqual(self.cutoff(ds, board, BLACK, BLACK, branch), expected)
        set_cell_state(e, WHITE, 2, 2, 17)
        set_cell_state(e, WHITE, 2, 3, 17)
        self.assertAlmostEqual(self.cutoff(ds, board, BLACK, WHITE), tax(650.))

    def test_max_uses_value_not_grade_order_without_scanning_cells(self):
        e, _board = engine_with([])
        ds = e.deep_search
        for side in (BLACK, WHITE):
            set_cell_state(e, side, 2, 2, 8)  # 185
            set_cell_state(e, side, 2, 3, 9)  # 275，编号较大但分值较高
        # 隔离战术取候选；实际普通评分只应从增量计数读取，不访问棋盘或状态表格子。
        with patch.object(ds, '_tactical_result', return_value=(None, {})), \
                patch.object(e.search, 'sb', object()), patch.object(e.search, 'sw', object()):
            value = self.cutoff(ds, object(), BLACK, BLACK)
        self.assertAlmostEqual(value, tax(100 * (275 / 325) ** 2))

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
        self.assertAlmostEqual(value, tax(185 + 90 + tempo))
        constant, terms = tune.flatten(value)
        counts = [0] * 24
        counts[8 - 5] = counts[13 - 5] = 1
        self.assertEqual(terms, [[1., counts + [1., tempo]]])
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
                bonus = 100 * (tops[opp] / 325) ** 2
                expected = tax(totals[opp] - totals[turn] + bonus)
                before = snapshot(e, board)
                for player in (opp, turn):
                    sign = 1 if player == opp else -1
                    value = self.cutoff(ds, board, player, turn)
                    self.assertAlmostEqual(value, sign * expected)
                    constant, terms = tune.flatten(value)
                    self.assertEqual(len(terms), 1)
                    self.assertEqual(terms[0][0], sign)
                    self.assertEqual(terms[0][1][25], bonus)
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

    def test_fixed_signed_tempo_old_replay_and_gradient(self):
        e, board = engine_with([])
        ds = tune.RecordingSearch(e.search, record=True)
        base = tune.defaults()
        set_cell_state(e, BLACK, 3, 2, 5)
        set_cell_state(e, WHITE, 3, 2, 6)
        changed = dict(base, my_0=400., opp_1=100.)
        with tune.parameter_scope(changed):
            value = self.cutoff(ds, board, BLACK, WHITE)
        constant, terms = tune.flatten(value)
        feature = terms[0][1]
        tempo = -100 * (275 / 325) ** 2
        self.assertEqual(feature[24:], [1., tempo])
        row = dict(constant=constant, terms=terms)
        self.assertAlmostEqual(value, tax(400 - 100 + tempo))
        self.assertAlmostEqual(tune.replay_row(row, changed)[0], value)
        score, grad = tune.replay_row(row, base, gradient=True)
        self.assertAlmostEqual(score, tax(50 + tempo))
        for index in (0, 13):
            key = tune.LEAF_KEYS[index]
            above, below = dict(base), dict(base)
            above[key] += .001
            below[key] -= .001
            slope = (tune.replay_row(row, above)[0] - tune.replay_row(row, below)[0]) / .002
            self.assertAlmostEqual(slope, grad[index], places=7)
        legacy = dict(constant=constant, terms=[[1., feature[:24] + [1.2]]])
        old_score, old_grad = tune.replay_row(legacy, base, gradient=True)
        self.assertAlmostEqual(old_score, tax(325 - 1.2 * 275))
        self.assertAlmostEqual(old_grad[13], -1.2 * old_grad[0])
