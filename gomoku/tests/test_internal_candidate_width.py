"""普通叫权宽度、顺序、权重和真实回滚。"""
import copy
import unittest
from unittest.mock import patch

from gomoku.core.deep_search import DeepSearch
from gomoku.core.engine import Engine
from gomoku.core.ordinary_selector import _ranked
from gomoku.core.pattern import PatternAnalyzer
from gomoku.core.search import BID_TENTHS, Search
from gomoku.core.utils import empty_board, place, BLACK, WHITE

SYM_STONES = [(5, 5, BLACK), (6, 7, BLACK), (4, 8, BLACK),
              (9, 9, WHITE), (8, 7, WHITE), (10, 6, WHITE)]
M10 = [(7, 7, BLACK), (6, 6, WHITE), (5, 5, BLACK), (6, 8, WHITE),
       (5, 6, BLACK), (7, 6, WHITE), (4, 6, BLACK), (8, 8, WHITE),
       (5, 8, BLACK), (6, 7, WHITE)]


def sym_board():
    board = empty_board()
    for r, c, p in SYM_STONES:
        place(board, r, c, p)
    return board


def make_search(board):
    search = Search(PatternAnalyzer())
    search.rebuild_all(board)
    return search


def replay(moves):
    engine = Engine()
    board = empty_board()
    for r, c, p in moves:
        place(board, r, c, p)
        engine.on_move(board, r, c, p)
    return engine, board


def ordinary_points(search, board, player):
    return search._ordinary_candidates(board, player, with_score=True)


class InternalCandidateWidthTest(unittest.TestCase):

    def test_black_white_symmetry_without_forcing_coordinates(self):
        board = sym_board()
        search = make_search(board)
        black = ordinary_points(search, board, BLACK)
        white = ordinary_points(search, board, WHITE)
        self.assertLessEqual(len(black), 4)
        self.assertLessEqual(len(white), 4)
        self.assertEqual(sorted(weight for _r, _c, weight in black),
                         sorted(weight for _r, _c, weight in white))

    def test_five_gears_allow_one_sided_candidates(self):
        board = empty_board()
        place(board, 7, 7, BLACK)
        search = make_search(board)
        self.assertEqual(BID_TENTHS, (8, 9, 10, 11, 12))
        for gear in range(1, 6):
            search.gear = {WHITE: gear, BLACK: 6-gear}
            self.assertTrue(0 < len(ordinary_points(search, board, WHITE)) <= 4)

    def test_strong_side_weights_and_order(self):
        board = sym_board()
        search = make_search(board)
        self.assertEqual(ordinary_points(search, board, BLACK),
                         [(5, 7, 368.), (9, 7, 368.), (5, 6, 352.), (9, 8, 352.)])

    def test_overlap_does_not_force_a_place_in_top_four(self):
        engine, board = replay(M10)
        ranked = {divmod(i, 15): -score for score, _, i, _ in _ranked(engine.search, board, WHITE)}
        self.assertEqual(ranked[6, 4], 212 + 104 / 2)
        self.assertEqual(ordinary_points(engine.search, board, WHITE),
                         [(5, 4, 272.), (6, 4, 264.), (3, 6, 256.), (4, 5, 256.)])

    def test_ordinary_selection_restores_board_and_search_state(self):
        engine, board = replay(M10)
        search = engine.search

        def snapshot():
            return copy.deepcopy((board, engine.moves, search.sb, search.sw,
                                  search._direction_levels, search._position_bits,
                                  search._symmetry_mismatches, search.gear,
                                  search.gear_progress, search._gear_active))

        before = snapshot()
        for player in (BLACK, WHITE):
            ordinary_points(search, board, player)
        self.assertEqual(snapshot(), before)

    def test_root_uses_same_selector_width(self):
        board = sym_board()
        search = make_search(board)
        deep = DeepSearch(search)
        expected = ordinary_points(search, board, BLACK)
        root = deep._candidate_points(board, BLACK, 5, plies=0)
        self.assertEqual(root, expected)
        self.assertEqual(len(root), 4)
        engine, board2 = replay(SYM_STONES)
        result = engine.analyze_turn(board2, BLACK)
        self.assertEqual(result['part3_candidates']['type'], 'fallback')
        self.assertEqual(len(result['part3_candidates']['points']), 4)

    def test_each_internal_depth_at_most_four(self):
        board = sym_board()
        search = make_search(board)
        deep = DeepSearch(search)
        expected = ordinary_points(search, board, BLACK)
        for plies in (1, 2, 3, 5, 8, 13, 21):
            with self.subTest(plies=plies):
                got = deep._candidate_points(board, BLACK, 5, plies=plies)
                self.assertEqual(got, expected)
                self.assertLessEqual(len(got), 4)

    def test_actual_recursion_uses_current_gear(self):
        engine, board = replay([(7, 7, BLACK), (7, 6, WHITE), (6, 6, BLACK),
                                (6, 7, WHITE), (5, 8, BLACK), (8, 5, WHITE)])
        search = engine.search
        points = ordinary_points(search, board, BLACK)
        with patch.object(search, '_ordinary_gear', wraps=search._ordinary_gear) as gear, \
                patch.object(search, '_fallback_by_count', side_effect=AssertionError), \
                patch.object(engine.deep_search, '_candidate_points',
                             wraps=engine.deep_search._candidate_points) as levels:
            rows = engine.deep_search.rank_candidates(
                board, {(r, c): w for r, c, w in points}, BLACK)
        self.assertTrue(rows)
        self.assertEqual({call.args[0] for call in gear.call_args_list}, {BLACK, WHITE})
        self.assertGreaterEqual(max(call.kwargs.get('plies', 0) for call in levels.call_args_list), 2)

    def test_tactical_candidates_not_limited_to_four(self):
        deep = DeepSearch(make_search(empty_board()))
        tactical = ('my-vcf', {(0, index): 100 for index in range(8)})
        with patch.object(deep, '_tactical_result', return_value=tactical):
            internal = deep._candidate_points(empty_board(), BLACK, 5, plies=1)
            root = deep._candidate_points(empty_board(), BLACK, 5, plies=0)
        self.assertEqual(len(internal), 8)
        self.assertEqual(len(root), 8)

    def test_root_and_internal_candidate_cache_shared(self):
        """同盘面、行棋方与档位上下文相同，根层/内部共享候选缓存。"""
        engine, board = replay(SYM_STONES)
        deep = engine.deep_search
        try:
            deep._begin_search_cache(board, False)
            internal = deep._candidate_points(board, BLACK, 5, plies=1)
            root = deep._candidate_points(board, BLACK, 5, plies=0)
            self.assertEqual(len(internal), 4)
            self.assertEqual(len(root), 4)
            keys = set(deep._tree_root['candidates'].keys())
            self.assertEqual(keys, {(BLACK, engine.search._gear_context())})
            base = deep.cache_stats['candidate_hits']
            self.assertEqual(deep._candidate_points(board, BLACK, 5, plies=1),
                             internal)
            self.assertEqual(deep._candidate_points(board, BLACK, 5, plies=0),
                             root)
            self.assertEqual(deep.cache_stats['candidate_hits'] - base, 2)
        finally:
            deep._reuse_active = False
            deep._cache_positions = {}
            deep._cache_paths = {}

    def test_simulation_rollback(self):
        engine, board = replay(M10)
        search = engine.search

        def snapshot():
            return copy.deepcopy((board, engine.moves, search.sb, search.sw,
                                  search._direction_levels, search._position_bits,
                                  search._symmetry_mismatches, search.gear,
                                  search.gear_progress, search._gear_active))

        before = snapshot()
        points = ordinary_points(search, board, WHITE)
        rows = engine.deep_search.rank_candidates(
            board, {(r, c): weight for (r, c, weight) in points}, WHITE)
        self.assertTrue(rows)
        self.assertEqual(snapshot(), before)


if __name__ == '__main__':
    unittest.main(verbosity=2)
