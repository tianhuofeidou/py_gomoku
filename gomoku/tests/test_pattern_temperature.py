"""普通步使用完整叫权分扣温；小场景验证各落子及缓存建边入口。"""
import copy
import unittest
from unittest.mock import patch

from gomoku.core.deep_search import DeepSearch
from gomoku.core.engine import Engine
from gomoku.core import search as S
from gomoku.core.utils import BLACK, WHITE, empty_board


class Observer:
    def __init__(self):
        self.steps = []

    def record(self, kind, node=None, **data):
        if kind == 'temperature':
            self.steps.append(data)


class PatternTemperatureTests(unittest.TestCase):
    def test_all_ordinary_subclasses_use_full_bid(self):
        for player in (BLACK, WHITE):
            for sub in range(5, 17):
                d = Engine().deep_search
                state = d.search.sb if player == BLACK else d.search.sw
                d.search._write_tactical_state(state, player, 7, 7, sub)
                bid = max(1., S.ORDINARY_VALUES[sub])
                for turn in (player, 3-player):
                    self.assertEqual(d._candidate_points(empty_board(), turn), [(7, 7, bid)])
                    self.assertAlmostEqual(d._dt(bid), 3+200/(1+(bid/150)**2))

    def test_defense_uses_weighted_bid_for_either_mover(self):
        d = Engine().deep_search
        d.search._write_tactical_state(d.search.sw, WHITE, 7, 7, 10)
        d.search.gear = {WHITE: 5, BLACK: 1}
        for player in (BLACK, WHITE):
            self.assertEqual(d._candidate_points(empty_board(), player), [(7, 7, 264.)])

    def test_cache_edges_preserve_composite_weight_and_its_temperature(self):
        for player in (BLACK, WHITE):
            for composite in (10., 90., 129.6, 393.6):
                d = Engine().deep_search
                with patch.object(d, '_tactical_result', return_value=(None, {})), \
                        patch.object(d, '_sub_at', return_value=11):
                    board = empty_board()
                    d._begin_search_cache(board, False)
                    try:
                        d._cache_edges(board, d._tree_root, player, [(1., 7, 7, composite)], 120., player)
                        edge = d._tree_root['edges'][0]
                        self.assertEqual(edge[:4], (7, 7, player, composite))
                        self.assertAlmostEqual(edge[4], 120 - (3 + 200/(1+(composite/150)**2)))
                        self.assertEqual(edge[5], 1.)
                    finally:
                        d._reuse_active = False

    def test_root_recursive_and_reply_read_type_before_move_and_rollback(self):
        for player in (BLACK, WHITE):
            engine = Engine()
            d = engine.deep_search
            d.T0 = 1.
            board = empty_board()
            points = [(0, 0), (2, 2), (4, 4)]
            before = copy.deepcopy((board, engine.search.sb, engine.search.sw,
                engine.search._direction_levels, engine.search._position_bits,
                engine.search._symmetry_mismatches, engine.search.gear, engine.search.gear_progress))
            observer = Observer()
            d._debug_observer = observer

            def candidates(b, side, n=5, plies=0):
                count = sum(cell!=0 for row in b for cell in row)
                return [(*points[count], 90.)] if count<3 else []

            def subtype(side, r, c):
                self.assertEqual(board[r][c], 0, '棋型必须在落子前读取')
                return 11

            with patch.object(d, '_candidate_points', side_effect=candidates), \
                    patch.object(d, '_tactical_result', return_value=(None, {})), \
                    patch.object(d, '_sub_at', side_effect=subtype), \
                    patch.object(d, '_check_win', return_value=False):
                rows = d.rank_candidates(board, {points[0]: 90.}, player)
            self.assertTrue(rows)
            self.assertEqual(len(observer.steps), 3)
            self.assertEqual([step['weight'] for step in observer.steps], [90.]*3)
            cost = 3 + 200/(1+(90/150)**2)
            for index, step in enumerate(observer.steps, 1):
                self.assertEqual(step['cost_weight'], 90.)
                self.assertAlmostEqual(step['cost'], cost)
                self.assertAlmostEqual(step['temperature'], 1 - cost*index)
            after = (board, engine.search.sb, engine.search.sw, engine.search._direction_levels,
                     engine.search._position_bits, engine.search._symmetry_mismatches,
                     engine.search.gear, engine.search.gear_progress)
            self.assertEqual(after, before)

    def test_actual_f5_uses_full_bid_for_either_color(self):
        labels = ('H8','H7','G7','F6','I9','J10','G9','G6','H6')
        original = [(int(p[1:])-1, ord(p[0])-65, BLACK if i%2==0 else WHITE)
                    for i,p in enumerate(labels)]
        for swap in (False, True):
            moves = [(r,c,3-p if swap else p) for r,c,p in original]
            engine = Engine()
            engine.reset(moves)
            player = BLACK if swap else WHITE
            d = engine.deep_search
            self.assertEqual(d._sub_at(player, 4, 5), 11)
            board = empty_board()
            for r, c, side in moves:
                board[r][c] = side
            from gomoku.core.ordinary_selector import _ranked
            weight = next(-v for v, _, i, _ in _ranked(engine.search, board, player)
                          if i == 4*15+5)
            self.assertGreaterEqual(weight, 80.)
            self.assertAlmostEqual(d._path_temperature_cost(weight, False, 20, 120.),
                                   3 + 200/(1+(weight/150)**2))

    def test_tactical_gradient_unchanged(self):
        d = Engine().deep_search
        for count, expected in ((0,0.), (7,0.), (8,2.), (15,2.), (16,4.), (24,8.)):
            self.assertEqual(d._path_temperature_cost(100., True, count, 120.), expected)

    def test_changing_scale_invalidates_cached_tree(self):
        d = Engine().deep_search
        board = empty_board()
        d._begin_search_cache(board, False)
        old = d._tree_root
        try:
            with patch.object(DeepSearch, 'DT_SCALE', 70.):
                d._begin_search_cache(board, False)
                self.assertIsNot(d._tree_root, old)
        finally:
            d._reuse_active = False


if __name__ == '__main__':
    unittest.main()
