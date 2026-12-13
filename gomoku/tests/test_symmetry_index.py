"""Search 对称计数器与独立全盘变换参考的一致性。"""
import copy
import random
import unittest
from unittest.mock import patch

from gomoku.core.pattern import PatternAnalyzer
from gomoku.core.search import (Search, rot90, rot180, rot270,
                                mir_h, mir_v, mir_d1, mir_d2)
from gomoku.core.utils import BLACK, WHITE, EMPTY, SIZE, empty_board


def reference(board):
    n = SIZE
    transforms = (
        lambda r, c: (r, c), lambda r, c: (c, n - 1 - r),
        lambda r, c: (n - 1 - r, n - 1 - c), lambda r, c: (n - 1 - c, r),
        lambda r, c: (n - 1 - r, c), lambda r, c: (r, n - 1 - c),
        lambda r, c: (c, r), lambda r, c: (n - 1 - c, n - 1 - r))
    return [f for f in transforms
            if all(board[r][c] == board[f(r, c)[0]][f(r, c)[1]]
                   for r in range(n) for c in range(n))]


def reference_counts(board):
    """独立按棋盘逐点比较，旋转只正向计，反射仅计半边。"""
    transforms = ((rot90, 0, False), (rot180, 1, True),
                  (mir_h, 2, True), (mir_v, 3, True),
                  (mir_d1, 4, True), (mir_d2, 5, True))
    counts = [0] * 6
    for transform, slot, half in transforms:
        for r in range(SIZE):
            for c in range(SIZE):
                rr, cc = transform(r, c)
                if half and r * SIZE + c >= rr * SIZE + cc:
                    continue
                counts[slot] += board[r][c] != board[rr][cc]
    return counts


class CountingBoard:
    def __init__(self, board):
        self.board = board
        self.reads = 0

    def __getitem__(self, r):
        return CountingRow(self, r)


class CountingRow:
    def __init__(self, owner, r):
        self.owner, self.r = owner, r

    def __getitem__(self, c):
        self.owner.reads += 1
        return self.owner.board[self.r][c]


class SymmetryIndexTest(unittest.TestCase):
    def setUp(self):
        self.board = empty_board()
        self.search = Search(PatternAnalyzer())
        self.search.rebuild_all(self.board)

    def assert_reference(self):
        expected = reference(self.board)
        actual = self.search._board_symmetries(self.board)
        probes = ((2, 7), (1, 9), (13, 3))
        self.assertEqual([[f(*p) for f in actual] for p in probes],
                         [[f(*p) for f in expected] for p in probes])
        self.assertEqual(self.search._symmetry_mismatches,
                         reference_counts(self.board))

    def test_ordinary_candidate_order_and_scores_match_full_scan_reference(self):
        boards = []
        symmetric = empty_board()
        symmetric[4][5] = symmetric[10][9] = BLACK
        symmetric[5][10] = symmetric[9][4] = WHITE
        boards.append(symmetric)
        asymmetric = empty_board()
        asymmetric[3][4], asymmetric[7][9] = BLACK, WHITE
        asymmetric[11][2] = BLACK
        boards.append(asymmetric)
        for board in boards:
            search = Search(PatternAnalyzer())
            search.rebuild_all(board)
            expected_symmetries = reference(board)
            for player in (BLACK, WHITE):
                actual = search._ordinary_candidates(board, player, with_score=True)
                with patch.object(Search, '_board_symmetries',
                                  return_value=expected_symmetries):
                    expected = search._ordinary_candidates(board, player, with_score=True)
                self.assertEqual(actual, expected)

    def test_centers_rings_colors_axes_edges_corners_and_rebuild(self):
        for point, player in (((7, 7), BLACK), ((0, 0), BLACK),
                              ((0, 7), WHITE), ((3, 7), BLACK),
                              ((7, 3), BLACK), ((2, 10), WHITE)):
            board = empty_board()
            search = Search(PatternAnalyzer())
            search.rebuild_all(board)
            board[point[0]][point[1]] = player
            search.on_move(board, *point, player)
            self.assert_reference_state(search, board)
        # 同色对称子使匹配计数回归0；异色位置保留不匹配。
        board = empty_board()
        search = Search(PatternAnalyzer())
        search.rebuild_all(board)
        for r, c, player in ((2, 5, BLACK), (5, 12, BLACK),
                             (12, 9, BLACK), (9, 2, BLACK)):
            board[r][c] = player
            search.on_move(board, r, c, player)
            self.assert_reference_state(search, board)
        board[2][5] = EMPTY
        search.rebuild_all(board)
        self.assert_reference_state(search, board)

    def assert_reference_state(self, search, board):
        self.assertEqual(search._symmetry_mismatches, reference_counts(board))
        self.assertEqual([[f(*p) for f in search._board_symmetries(board)]
                          for p in ((2, 7), (1, 9), (13, 3))],
                         [[f(*p) for f in reference(board)]
                          for p in ((2, 7), (1, 9), (13, 3))])

    def test_incremental_rebuild_random_moves_and_black_white_candidates(self):
        rng = random.Random(90513)
        for _ in range(36):
            r, c = rng.choice([(r, c) for r in range(SIZE) for c in range(SIZE)
                               if self.board[r][c] == EMPTY])
            player = BLACK if rng.randrange(2) == 0 else WHITE
            self.board[r][c] = player
            self.search.on_move(self.board, r, c, player)
            self.assert_reference()
        self.assert_reference_state(self.search, self.board)
        self.search.rebuild_all(self.board)
        self.assert_reference()

    def test_incremental_journals_exception_and_bounded_board_reads(self):
        before = copy.deepcopy(self.search._symmetry_mismatches)
        journal = {}
        self.board[0][0] = BLACK
        self.search.on_move(self.board, 0, 0, BLACK, journal=journal)
        nested = {}
        self.board[7][7] = WHITE
        self.search.on_move(self.board, 7, 7, WHITE, journal=nested)
        self.search.restore(nested)
        self.board[7][7] = EMPTY
        self.search.restore(journal)
        self.board[0][0] = EMPTY
        self.assertEqual(self.search._symmetry_mismatches, before)
        self.assert_reference()
        # 每个坐标更新只读至多7个配对目标，查询不读棋盘。
        for r in range(SIZE):
            for c in range(SIZE):
                counted = CountingBoard(self.board)
                read_journal = {}
                self.search._update_symmetry_counts(counted, r, c, BLACK,
                                                    read_journal)
                self.assertLessEqual(counted.reads, 7)
                self.search.restore(read_journal)
                counted.reads = 0
                self.search._board_symmetries(counted)
                self.assertEqual(counted.reads, 0)

        before = copy.deepcopy(self.search._symmetry_mismatches)
        self.board[6][6] = BLACK
        journal = {}
        with patch.object(self.search, '_update', side_effect=RuntimeError('test')):
            with self.assertRaisesRegex(RuntimeError, 'test'):
                self.search.on_move(self.board, 6, 6, BLACK, journal=journal)
        self.search.restore(journal)
        self.board[6][6] = EMPTY
        self.assertEqual(self.search._symmetry_mismatches, before)
        self.assert_reference()

    def test_real_deep_search_restores_symmetry_counts(self):
        from gomoku.core.engine import Engine
        engine = Engine()
        board = empty_board()
        moves = ((7, 7, BLACK), (7, 8, WHITE), (8, 8, BLACK),
                 (6, 7, WHITE), (8, 7, BLACK), (6, 8, WHITE))
        for r, c, player in moves:
            board[r][c] = player
            engine.on_move(board, r, c, player)
        before = copy.deepcopy(engine.search._symmetry_mismatches)
        from gomoku.core.deep_search import DeepSearch
        deep = DeepSearch(engine.search)
        deep.rank_candidates(board, {(7, 6): 50.0, (9, 8): 40.0}, BLACK)
        self.assertEqual(engine.search._symmetry_mismatches, before)
        self.assertEqual(before, reference_counts(board))


if __name__ == '__main__':
    unittest.main()
