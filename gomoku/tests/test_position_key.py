"""完整盘面键编码等价：行列次序、逐格区分、输入不变及合法行表示。"""
import copy
import random
import unittest
from unittest.mock import patch

from gomoku.core.deep_search import DeepSearch
from gomoku.core.engine import Engine
from gomoku.core.utils import SIZE,empty_board


class PositionKeyTest(unittest.TestCase):
    def test_search_bitmap_incremental_rebuild_and_nested_journal_rollback(self):
        engine = Engine()
        search = engine.search
        board = empty_board()
        initial = search._position_bits
        board[7][7] = 1
        outer = {}
        search.on_move(board, 7, 7, 1, journal=outer, record_history=False)
        self.assertEqual(search._position_bits, DeepSearch._position_key(board))
        board[7][8] = 2
        inner = {}
        search.on_move(board, 7, 8, 2, journal=inner, record_history=False)
        self.assertEqual(search._position_bits, DeepSearch._position_key(board))
        search.restore(inner)
        board[7][8] = 0
        self.assertEqual(search._position_bits, DeepSearch._position_key(board))
        search.restore(outer)
        board[7][7] = 0
        self.assertEqual(search._position_bits, initial)
        board[0][0] = 1
        search.rebuild_all(board)
        self.assertEqual(search._position_bits, DeepSearch._position_key(board))

    def test_exceptional_nested_journal_restores_position_key(self):
        search = Engine().search
        board = empty_board()
        original = search._position_bits
        board[7][7] = 1
        outer = {}
        try:
            search.on_move(board, 7, 7, 1, journal=outer, record_history=False)
            board[7][8] = 2
            inner = {}
            search.on_move(board, 7, 8, 2, journal=inner, record_history=False)
            raise RuntimeError('test rollback')
        except RuntimeError:
            search.restore(inner)
            board[7][8] = 0
            search.restore(outer)
            board[7][7] = 0
        self.assertEqual(search._position_bits, original)

    def test_root_entry_revalidates_mutated_same_and_distinct_board_objects(self):
        engine = Engine()
        deep = engine.deep_search
        board = empty_board()
        first = DeepSearch._position_key(board)
        board[0][0] = 1
        second = DeepSearch._position_key(board)
        self.assertNotEqual(first, second)
        deep.rank_candidates(board, {}, 1)
        self.assertEqual(deep._tree_root['board'], second)
        other = [row[:] for row in board]
        other[1][1] = 2
        deep.rank_candidates(other, {}, 1)
        self.assertEqual(deep._tree_root['board'], DeepSearch._position_key(other))
        self.assertFalse(deep._key_sync_active)
        self.assertIsNone(deep._key_board)

    def test_active_simulated_node_queries_do_not_reencode_board(self):
        engine = Engine()
        deep = engine.deep_search
        board = empty_board()
        deep._key_board = board
        deep._key_sync_active = True
        deep._reuse_active = True
        deep._cache_positions = {}
        expected = DeepSearch._position_key(board)
        deep.search._position_bits = expected
        with patch.object(DeepSearch, '_position_key', side_effect=AssertionError('full scan')):
            first = deep._position_node(board)
            second = deep._position_node(board)
        self.assertIs(first, second)
        self.assertEqual(first['board'], expected)
        deep._key_sync_active = False
        deep._key_board = None

    def test_empty_full_and_known_row_major_coordinates(self):
        self.assertEqual(DeepSearch._position_key(empty_board()),(0,0))
        for color in (1,2):
            key=DeepSearch._position_key([[color]*SIZE for _ in range(SIZE)])
            self.assertEqual(key[color-1],(1<<225)-1)
            self.assertEqual(key[2-color],0)
        board=empty_board()
        board[0][1]=1; board[1][0]=2; board[14][14]=1
        self.assertEqual(DeepSearch._position_key(board),(1<<1 | 1<<224,1<<15))

    def test_every_cell_and_color_remains_distinguishable(self):
        keys={(0,0)}
        for r in range(SIZE):
            for c in range(SIZE):
                for color in (1,2):
                    board=empty_board(); board[r][c]=color
                    key=DeepSearch._position_key(board)
                    expected=(1<<(15*r+c),0) if color==1 else (0,1<<(15*r+c))
                    self.assertEqual(key,expected)
                    self.assertNotIn(key,keys)
                    keys.add(key)
        self.assertEqual(len(keys),451)

    def test_seeded_boards_match_previous_encoder_without_mutation(self):
        rng=random.Random(20261104)
        for _ in range(128):
            board=[[rng.randrange(3) for _ in range(SIZE)] for _ in range(SIZE)]
            before=copy.deepcopy(board)
            reference=tuple(sum((1<<(15*r+c)) for r,row in enumerate(board)
                                for c,cell in enumerate(row) if cell==color)
                            for color in (1,2))
            self.assertEqual(DeepSearch._position_key(board),reference)
            decoded=[1 if reference[0]>>i&1 else 2 if reference[1]>>i&1 else 0
                     for i in range(225)]
            self.assertEqual(decoded,[cell for row in board for cell in row])
            self.assertEqual(board,before)

    def test_list_tuple_and_byte_rows_have_identical_keys(self):
        board=[[(r+2*c)%3 for c in range(SIZE)] for r in range(SIZE)]
        expected=DeepSearch._position_key(board)
        for rows in (tuple(tuple(row) for row in board),[bytes(row) for row in board],
                     [bytearray(row) for row in board]):
            self.assertEqual(DeepSearch._position_key(rows),expected)
            decoded=[1 if expected[0]>>i&1 else 2 if expected[1]>>i&1 else 0
                     for i in range(225)]
            self.assertEqual(decoded,[cell for row in rows for cell in row])


if __name__=='__main__':
    unittest.main()
