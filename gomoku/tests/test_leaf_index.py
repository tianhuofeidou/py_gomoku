"""用独立旧式逐点扫描核对叶评索引。"""
import unittest

from gomoku.core.deep_search import DeepSearch
from gomoku.core.pattern import PatternAnalyzer
from gomoku.core.search import Search
from gomoku.core.utils import BLACK, WHITE, EMPTY, SIZE, empty_board


def scan_leaf(ds, board, my_state, opp_state, player):
    """只读棋盘和原始表；复用四三判据，不读取任何索引。"""
    tiers = [0, 0]
    totals = [0.0, 0.0]
    sides = ((my_state, player, ds.MY_SUB_VALUE),
             (opp_state, 3 - player, ds.OPP_SUB_VALUE))
    for r, row in enumerate(board):
        for c, cell in enumerate(row):
            if cell != EMPTY:
                continue
            for i, (state, side, values) in enumerate(sides):
                grade = state[r][c]
                if grade == 3:
                    grade = ds.search._decision_subclass(board, r, c, side, grade)
                if grade < 5:
                    tiers[i] = max(tiers[i], (3, 2, 2, 2, 1)[grade])
                elif grade < 17:
                    totals[i] += values[grade]
            if tiers[0] == 3:
                return 3, 0.0, 0, 0.0
    return tiers[0], totals[0], tiers[1], totals[1]


class LeafIndexTest(unittest.TestCase):
    def setUp(self):
        self.s = Search(PatternAnalyzer())
        self.ds = DeepSearch(self.s)
        self.board = empty_board()

    def play(self, r, c, side, journal=None):
        self.assertEqual(self.board[r][c], EMPTY)
        self.board[r][c] = side
        self.s.on_move(self.board, r, c, side, journal=journal,
                       record_history=journal is None)
        self.assertEqual((self.s.sb[r][c], self.s.sw[r][c]), (17, 17))

    def snapshot(self):
        return (tuple(map(tuple, self.board)), tuple(map(tuple, self.s.sb)),
                tuple(map(tuple, self.s.sw)), self.s._tactical_bits.copy(),
                tuple(tuple(self.s._subclass_counts[p]) for p in (BLACK, WHITE)))

    def assert_matches_scan(self):
        saved = self.snapshot()
        for side, state in ((BLACK, self.s.sb), (WHITE, self.s.sw)):
            counts = [0] * 17
            for r in range(SIZE):
                for c in range(SIZE):
                    grade = state[r][c]
                    if self.board[r][c] == EMPTY and grade < 17:
                        counts[grade] += 1
            self.assertEqual(self.s._subclass_counts[side], counts)
        for side, mine, other in ((BLACK, self.s.sb, self.s.sw),
                                  (WHITE, self.s.sw, self.s.sb)):
            args = (self.board, mine, other, side)
            expected = scan_leaf(self.ds, *args)
            self.assertEqual(self.ds._scan_leaf_tables(*args), expected)
            self.assertEqual(self.ds._scan_leaf_tables(*args), expected)
        self.assertEqual(self.snapshot(), saved)

    def test_moves_nested_restore_and_rebuild(self):
        self.assert_matches_scan()
        for move in ((7, 7, BLACK), (5, 5, WHITE), (7, 8, BLACK), (5, 6, WHITE)):
            self.play(*move)
            self.assert_matches_scan()
        base = self.snapshot()

        outer = {}
        self.play(7, 9, BLACK, outer)
        self.assert_matches_scan()
        outer_state = self.snapshot()
        inner = {}
        # 两次更新共用内层 journal，重叠刷新必须保留首次旧值。
        self.play(7, 10, WHITE, inner)
        self.assert_matches_scan()
        self.play(7, 6, BLACK, inner)
        self.assert_matches_scan()
        self.s.restore(inner)
        self.board[7][10] = self.board[7][6] = EMPTY
        self.assertEqual(self.snapshot(), outer_state)
        self.assert_matches_scan()
        self.s.restore(outer)
        self.board[7][9] = EMPTY
        self.assertEqual(self.snapshot(), base)
        self.assert_matches_scan()

        self.s.rebuild_all(self.board)
        self.assertEqual(self.snapshot(), base)
        self.assert_matches_scan()
        self.board = empty_board()
        self.s.rebuild_all(self.board)
        self.assert_matches_scan()

    def test_d34_both_colors_with_and_without_counter_four(self):
        for side in (BLACK, WHITE):
            with self.subTest(attacker=side):
                self.board = empty_board()
                for r, c in ((7, 4), (7, 5), (7, 6), (6, 7), (8, 7)):
                    self.board[r][c] = side
                defender = 3 - side
                self.board[7][3] = defender
                self.s.rebuild_all(self.board)
                state = self.s.sb if side == BLACK else self.s.sw
                self.assertEqual(state[7][7], 3)
                self.assertEqual(self.s._decision_subclass(self.board, 7, 7, side, 3), 3)
                self.assert_matches_scan()

                # 堵在唯一五点 (7,8) 时，防方竖线形成活四。
                for r in (5, 6, 8):
                    self.board[r][8] = defender
                self.s.rebuild_all(self.board)
                self.assertEqual(state[7][7], 3)
                self.assertIn(self.s._decision_subclass(self.board, 7, 7, side, 3),
                              (5, 6, 7, 8))
                self.assert_matches_scan()

    def test_quiet_leaf_does_not_read_board_or_table_cells(self):
        self.play(7, 7, BLACK)
        self.play(6, 6, WHITE)
        for side, mine, other in ((BLACK, self.s.sb, self.s.sw),
                                  (WHITE, self.s.sw, self.s.sb)):
            expected = scan_leaf(self.ds, self.board, mine, other, side)
            self.assertEqual((expected[0], expected[2]), (0, 0))
            # 无战术点时，叶评特征不需要读任何格子。
            unreadable = object()
            self.assertEqual(self.ds._scan_leaf_tables(unreadable, unreadable,
                                                       unreadable, side), expected)
