"""完整叫权分、邻近接应、去重、合法性及缓存身份。"""
import copy
import unittest
from unittest.mock import patch

from gomoku.core import ordinary_selector
from gomoku.core import search as search_mod
from gomoku.core.deep_search import DeepSearch
from gomoku.core.engine import Engine
from gomoku.core.pattern import PatternAnalyzer
from gomoku.core.search import Search
from gomoku.tests.test_leaf_value import set_cell_state
from gomoku.core.utils import (
    BLACK, DIRECTIONS, EMPTY, SIZE, WHITE, empty_board, place,
)

SYM_STONES = [(5, 5, BLACK), (6, 7, BLACK), (4, 8, BLACK),
              (9, 9, WHITE), (8, 7, WHITE), (10, 6, WHITE)]
M10 = [(7, 7, BLACK), (6, 6, WHITE), (5, 5, BLACK), (6, 8, WHITE),
       (5, 6, BLACK), (7, 6, WHITE), (4, 6, BLACK), (8, 8, WHITE),
       (5, 8, BLACK), (6, 7, WHITE)]
FIVE = [(7, 3, BLACK), (7, 4, BLACK), (7, 5, BLACK), (7, 6, BLACK)]


def board_of(stones):
    board = empty_board()
    for r, c, p in stones:
        place(board, r, c, p)
    return board


def make_search(board):
    search = Search(PatternAnalyzer())
    search.rebuild_all(board)
    return search


def replay(stones):
    engine = Engine()
    board = empty_board()
    for r, c, p in stones:
        place(board, r, c, p)
        engine.on_move(board, r, c, p)
    return engine, board


def snapshot(board, search):
    return copy.deepcopy((
        board, search.sb, search.sw, search._direction_levels,
        search.gear, search.gear_progress, search._gear_active,
        search._position_bits, search._symmetry_mismatches,
    ))


class BidTest(unittest.TestCase):
    def setUp(self):
        self.e = Engine()
        self.s = self.e.search
        self.b = empty_board()
        self.s.rebuild_all(self.b)

    def point(self, r, c, a, d=17):
        set_cell_state(self.e, BLACK, r, c, a)
        set_cell_state(self.e, WHITE, r, c, d)

    def chosen(self, player=BLACK):
        with patch.object(self.s, '_dedup_sig', side_effect=lambda b, sy, r, c, side: (r, c)):
            return self.s._ordinary_candidates(self.b, player, True)

    def test_strong_plus_half_only_for_dual_threats(self):
        self.point(1, 1, 6, 7)
        self.point(9, 9, 7, 13)
        self.assertEqual(self.chosen(), [(1, 1, 290.), (9, 9, 140.)])
        self.assertEqual(self.chosen(WHITE), self.chosen())

    def test_uncapped_and_nonzero_floor(self):
        self.point(0, 0, 5, 5)
        self.point(14, 14, 16)
        self.assertEqual(self.chosen(), [(0, 0, 480.), (14, 14, 1.)])

    def test_all_gears_before_blending(self):
        self.point(7, 7, 7, 7)
        for gear, expected in enumerate((224, 217, 210, 217, 224), 1):
            self.s.gear = {BLACK: gear, WHITE: 6-gear}
            for side in (BLACK, WHITE):
                self.assertEqual(self.chosen(side), [(7, 7, expected)])

    def test_signature_dedup_is_role_scoped(self):
        self.point(0, 0, 7)
        self.point(4, 4, 6)
        self.point(8, 8, 17, 6)
        with patch.object(self.s, '_dedup_sig', return_value=('same',)):
            self.assertEqual(self.s._ordinary_candidates(self.b, BLACK, True),
                             [(4, 4, 220.), (8, 8, 220.)])

    def test_equal_bid_uses_attack_signature(self):
        self.point(1, 1, 7, 7)
        for side in (BLACK, WHITE):
            with patch.object(self.s, '_dedup_sig', wraps=self.s._dedup_sig) as sig:
                self.s._ordinary_candidates(self.b, side, True)
                self.assertEqual(sig.call_args.args[-1], side)

    def test_support_is_not_recursive(self):
        self.point(0, 0, 7)
        self.point(0, 1, 15)
        self.point(0, 2, 6)
        self.assertEqual(self.chosen(), [(0, 2, 286.), (0, 1, 256.), (0, 0, 230.)])

    def test_same_source_threats_do_not_support_one_another(self):
        self.point(7, 7, 7)
        self.point(7, 8, 8)
        with patch.object(self.s, 'threat_source', return_value=3):
            self.assertEqual(self.chosen(), [(7, 7, 140.), (7, 8, 80.)])
        with patch.object(self.s, 'threat_source', return_value=0):
            self.assertEqual(self.chosen(), [(7, 7, 188.), (7, 8, 164.)])

    def test_low_only_fills_vacancies_after_dedup(self):
        for c in (0, 4, 8, 12):
            self.point(0, c, 15)
        self.point(0, 0, 5)
        self.point(1, 0, 16)
        self.assertEqual(self.chosen(), [(0, 0, 320.), (0, 4, 40.), (0, 8, 40.), (0, 12, 40.)])
        self.point(0, 12, 17)
        self.assertEqual(self.chosen()[-1], (1, 0, 192.))

    def test_sparse_tie_only_orders_and_does_not_change_weight(self):
        for c in (0, 5, 6, 8):
            self.point(7, c, 16)
        self.assertEqual(self.chosen(), [(7, 6, 1.), (7, 5, 1.), (7, 8, 1.), (7, 0, 1.)])

    def test_complete_weight_and_context_are_not_tactical(self):
        self.point(7, 7, 5, 6)
        deep = self.e.deep_search
        self.assertEqual(deep._candidate_points(self.b, BLACK), [(7, 7, 430.)])
        ctx = deep._make_ctx(self.b, BLACK, BLACK, 430., [430.])
        self.assertEqual((ctx['kill'], ctx['gear']), (0, 3))
        self.assertAlmostEqual(deep._dt(430), 3 + 200 / (1 + (430 / 150)**2))

    def test_full_pool_even_when_old_scoring_disabled(self):
        for c in range(14):
            self.point(0, c, 16)
        self.point(14, 14, 17, 7)
        with patch.object(self.s, '_candidate_score', side_effect=AssertionError):
            self.assertEqual(self.chosen()[0], (14, 14, 140.))

    def test_bid_does_not_mutate_state(self):
        e, board = replay(M10)
        before = snapshot(board, e.search)
        for side in (BLACK, WHITE):
            self.assertTrue(e.search._ordinary_candidates(board, side, True))
            self.assertEqual(snapshot(board, e.search), before)

    def test_engine_immediate_five_skips_ordinary_selector(self):
        engine, board = replay(FIVE)
        with patch.object(Search, '_ordinary_candidates',
                          side_effect=AssertionError('战术路径不得调用普通入口')):
            result = engine.analyze_turn(board, BLACK)
        self.assertEqual(result['part3_candidates']['reason'], 'my-five')
        self.assertEqual(result['part4_result']['type'], 'direct')
        self.assertIn(result['part4_result']['move'], {(7, 2), (7, 7)})

    def test_deep_search_tactical_candidates_not_truncated_or_ordinary(self):
        search = make_search(empty_board())
        deep = DeepSearch(search)
        tactical = ('my-vcf', {(0, index): 100 for index in range(8)})
        with patch.object(deep, '_tactical_result', return_value=tactical), \
                patch.object(Search, '_ordinary_candidates',
                             side_effect=AssertionError('战术路径不得调用普通入口')):
            internal = deep._candidate_points(empty_board(), BLACK, 5, plies=1)
            root = deep._candidate_points(empty_board(), BLACK, 5, plies=0)
        self.assertEqual(len(internal), 8)
        self.assertEqual(len(root), 8)


class WidthAndLegalityTest(unittest.TestCase):
    """空/稀疏/已占点边界：最多 4 点且均为合法空点。"""

    def test_empty_board_has_no_ordinary_candidates(self):
        board = empty_board()
        search = make_search(board)
        self.assertEqual(search._ordinary_candidates(board, BLACK, True), [])

    def test_sparse_board_returns_legal_points_within_width(self):
        board = board_of([(7, 7, BLACK)])
        search = make_search(board)
        points = search._ordinary_candidates(board, WHITE, True)
        self.assertGreater(len(points), 0)
        self.assertLessEqual(len(points), 4)
        self._assert_legal(board, points)

    def test_occupied_points_never_returned_and_width_capped(self):
        board = board_of(SYM_STONES)
        search = make_search(board)
        for player in (BLACK, WHITE):
            with self.subTest(player=player):
                points = search._ordinary_candidates(board, player, True)
                self.assertEqual(len(points), 4)
                self.assertLessEqual(len(points), 4)
                self._assert_legal(board, points)
                self.assertEqual(len({(r, c) for r, c, _w in points}), 4)

    def _assert_legal(self, board, points):
        occupied = {(r, c) for r in range(SIZE) for c in range(SIZE)
                    if board[r][c] != EMPTY}
        for r, c, _weight in points:
            self.assertTrue(0 <= r < SIZE and 0 <= c < SIZE)
            self.assertEqual(board[r][c], EMPTY)
            self.assertNotIn((r, c), occupied)


class CacheIdentityTest(unittest.TestCase):
    """普通候选参数变化必须改变缓存身份，不能继承旧树结论。"""

    def test_signature_includes_ordinary_parameters(self):
        board = board_of(SYM_STONES)
        deep = DeepSearch(make_search(board))
        deep._begin_search_cache(board, False)
        signature = deep._reuse_signature()
        names = {name for name, _value in signature[1]}
        for name in ('BID_TENTHS', 'ORDINARY_VALUES', 'ORDINARY_POLICY'):
            self.assertIn(name, names)

        root = deep._tree_root
        with patch.object(search_mod, 'BID_TENTHS', (8, 9, 11, 11, 12)):
            self.assertNotEqual(deep._reuse_signature(), signature)
            deep._begin_search_cache(board, False)
            self.assertIsNot(deep._tree_root, root)
            self.assertNotEqual(deep._tree_signature, signature)

        with patch.object(search_mod, 'ORDINARY_VALUES', (0,) * 18):
            self.assertNotEqual(deep._reuse_signature(), signature)


if __name__ == '__main__':
    unittest.main(verbosity=2)
