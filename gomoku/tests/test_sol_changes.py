"""换根权重、普通防守耗温及记忆与选棋隔离。"""
import unittest
from unittest.mock import patch

from gomoku.core import search as S
from gomoku.core.engine import Engine
from gomoku.core.utils import BLACK, WHITE, empty_board


class SolChangeTests(unittest.TestCase):
    def test_ordinary_cost_uses_both_sides_bid(self):
        for black, white, expected in ((11, 17, 140.), (17, 11, 140.),
                                       (16, 17, 1.), (9, 10, 430.)):
            deep = Engine().deep_search
            s = deep.search
            board = empty_board()
            s._write_tactical_state(s.sb, BLACK, 7, 7, black)
            s._write_tactical_state(s.sw, WHITE, 7, 7, white)
            for side in (BLACK, WHITE):
                self.assertEqual(s._ordinary_candidates(board, side, True), [(7, 7, expected)])
                self.assertAlmostEqual(deep._dt(expected), 3 + 200/(1+(expected/150)**2))

    def test_reroot_scales_all_descendant_edge_weights_by_old_root_weight(self):
        deep = Engine().deep_search
        board = empty_board()
        root = deep._new_tree_node(deep._position_key(board))
        child_board = empty_board()
        child_board[7][7] = BLACK
        child = deep._new_tree_node(deep._position_key(child_board))
        root['children'][(7, 7, BLACK)] = child
        root['edges'] = ((7, 7, BLACK, 0.4, 90., 0.4),)
        child['edges'] = ((6, 7, WHITE, 0.2, 80., 0.08),)
        child['pending_edges'] = child['edges']
        child['frontier'] = dict(path_weight=0.08, temperature=-4.)
        deep._tree_root = root
        deep.advance_search_cache(child_board, 7, 7, BLACK)
        self.assertIs(deep._tree_root, child)
        self.assertAlmostEqual(child['edges'][0][5], 0.2)
        self.assertAlmostEqual(child['pending_edges'][0][5], 0.2)
        self.assertAlmostEqual(child['frontier']['path_weight'], 0.2)
        self.assertEqual(child['edges'][0][4], 80.)
        self.assertEqual(child['frontier']['temperature'], -4.)
        self.assertFalse(deep._continuation_temperature(child['frontier'], depth=1)[1])

    def test_two_real_moves_remove_only_their_own_prefix(self):
        deep = Engine().deep_search
        board = empty_board()
        deep._tree_root = root = deep._new_tree_node(deep._position_key(board))
        first = (7, 7, BLACK)
        second = (6, 7, WHITE)
        board[7][7] = BLACK
        mid = deep._new_tree_node(deep._position_key(board))
        root['children'][first] = mid
        root['edges'] = ((*first, 40., 95., .4),)
        end_board = [row[:] for row in board]
        end_board[6][7] = WHITE
        end = deep._new_tree_node(deep._position_key(end_board))
        mid['children'][second] = end
        mid['edges'] = ((*second, 20., 75., .08),)
        end['frontier'] = dict(path_weight=.08, temperature=-8., tactical_count=5)
        end['resume_source'] = dict(end['frontier'])
        end['move_result'] = dict(score=5., state=0)
        deep.advance_search_cache(board, *first)
        self.assertAlmostEqual(mid['edges'][0][5], .2)
        self.assertAlmostEqual(end['frontier']['path_weight'], .2)
        deep.advance_search_cache(end_board, *second)
        self.assertIs(deep._tree_root, end)
        for name in ('frontier', 'resume_source'):
            self.assertAlmostEqual(end[name]['path_weight'], 1.)
            self.assertEqual((end[name]['temperature'], end[name]['tactical_count']), (-8., 5))
        self.assertEqual(end['move_result'], dict(score=5., state=0))

    def test_invalid_edge_weight_discards_subtree(self):
        for weight in (0., -1., float('nan'), float('inf')):
            deep = Engine().deep_search
            board = empty_board()
            deep._tree_root = root = deep._new_tree_node(deep._position_key(board))
            board[7][7] = BLACK
            child = deep._new_tree_node(deep._position_key(board))
            root['children'][(7, 7, BLACK)] = child
            root['edges'] = ((7, 7, BLACK, 30., 40., weight),)
            deep.advance_search_cache(board, 7, 7, BLACK)
            self.assertIsNot(deep._tree_root, child)

    def test_analyze_turn_never_queries_coordinate_memory(self):
        # 空盘命中前五手库，必须用已出谱且无战术的普通局面覆盖此路径。
        results = []
        for adjustment in (0., 15., -15.):
            engine = Engine()
            board = empty_board()
            for i, (r, c) in enumerate(((7,7),(3,4),(7,8),(11,4),(5,9),(9,11))):
                board[r][c] = side = BLACK if i % 2 == 0 else WHITE
                engine.on_move(board, r, c, side)
            with patch.object(engine, '_memory_bonus', return_value={(7,6): adjustment}) as lookup, \
                 patch.object(engine.opening_book, 'lookup', return_value=(1,1)):
                result = engine.analyze_turn(board, BLACK)
                lookup.assert_not_called()
            self.assertEqual(result['part3_candidates']['type'], 'fallback')
            self.assertIn((1,1), result['part3_candidates']['points'])
            results.append(result)
        self.assertEqual(results[0], results[1])
        self.assertEqual(results[0], results[2])

    def test_type_score_values_are_not_subclass_order(self):
        self.assertGreater(S.TYPE_SCORE[11], S.TYPE_SCORE[12])
