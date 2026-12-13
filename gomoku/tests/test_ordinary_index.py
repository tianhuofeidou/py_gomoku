"""普通候选位图与旧全盘初筛的等价性，以及模拟落子后的恢复。"""
from contextlib import contextmanager
from copy import deepcopy
import unittest
from unittest.mock import patch

from gomoku.core.deep_search import DeepSearch
from gomoku.core.pattern import PatternAnalyzer
from gomoku.core.search import Search
from gomoku.core.utils import BLACK, EMPTY, SIZE, WHITE, empty_board, place


def _snapshot(search, board):
    return deepcopy((board, search.sb, search.sw, search._subclass_counts,
                     search._tactical_bits, search._ordinary_bits,
                     search._direction_levels, search._proximity_tables,
                     search.gear, search.gear_progress, search._gear_active,
                     search._position_bits, search._symmetry_mismatches))


def _play(search, board, r, c, player):
    place(board, r, c, player)
    search.on_move(board, r, c, player)


@contextmanager
def _simulate(search, board, r, c, player):
    journal = {}
    place(board, r, c, player)
    try:
        search.on_move(board, r, c, player, journal=journal, record_history=False)
        yield
    finally:
        search.restore(journal)
        board[r][c] = EMPTY


def _scan_empty(board, _side):
    """原初筛枚举两侧的全部空点，再判断决策子类。"""
    return [(r, c) for r in range(SIZE) for c in range(SIZE) if board[r][c] == EMPTY]


class OrdinaryIndexTest(unittest.TestCase):
    def _assert_index(self, search, board):
        for side, state in ((BLACK, search.sb), (WHITE, search.sw)):
            expected = [(r, c) for r, c in _scan_empty(board, side)
                        if state[r][c] == 3 or 5 <= state[r][c] <= 16]
            self.assertEqual(search._ordinary_bits[side],
                             sum(1 << (r * SIZE + c) for r, c in expected))
            self.assertEqual(search._ordinary_points(board, side), expected)

    def _assert_matches_scan(self, search, board):
        before = _snapshot(search, board)
        for player in (BLACK, WHITE):
            with self.subTest(perspective=player):
                indexed = search._ordinary_candidates(board, player, with_score=True)
                # 只替换初筛坐标来源，复现旧全盘扫描；比较最终有序列表和精确分数。
                with patch.object(search, '_ordinary_points', side_effect=_scan_empty):
                    scanned = search._ordinary_candidates(board, player, with_score=True)
                self.assertEqual(indexed, scanned)
        self.assertEqual(_snapshot(search, board), before)

    def test_raw_subclass_membership(self):
        search, board = Search(PatternAnalyzer()), empty_board()
        for side, state in ((BLACK, search.sb), (WHITE, search.sw)):
            # 覆盖全部原始编号，含 3→2（战术档不变）及 16→17（均无战术档）。
            for grade in (*range(18), 3, 2, 16, 17):
                with self.subTest(side=side, grade=grade):
                    search._write_tactical_state(state, side, 7, 7, grade)
                    self._assert_index(search, board)

    def test_empty_board_corner_edge_moves_and_rebuild(self):
        search, board = Search(PatternAnalyzer()), empty_board()
        self._assert_index(search, board)
        self._assert_matches_scan(search, board)
        edge = SIZE - 1
        for move in ((0, 1, BLACK), (edge, edge - 1, WHITE),
                     (0, 2, BLACK), (edge, edge - 2, WHITE)):
            _play(search, board, *move)
            self._assert_index(search, board)
        self.assertIn((0, 0), search._ordinary_points(board, BLACK))
        self.assertIn((edge, edge), search._ordinary_points(board, WHITE))
        self._assert_matches_scan(search, board)

        # 坐标提取还须挡住当前棋盘已占、尚未同步清位的格子。
        board[0][0] = WHITE
        self.assertNotIn((0, 0), search._ordinary_points(board, BLACK))
        search.on_move(board, 0, 0, WHITE)
        self._assert_index(search, board)
        bits = search._ordinary_bits.copy()
        search.rebuild_all(empty_board())
        self.assertEqual(search._ordinary_bits, {BLACK: 0, WHITE: 0})
        search.rebuild_all(board)
        self.assertEqual(search._ordinary_bits, bits)
        self._assert_index(search, board)
        self._assert_matches_scan(search, board)

    def test_d34_stays_indexed_but_only_current_counter_four_admits_it(self):
        point = (7, 3)
        for attacker in (BLACK, WHITE):
            with self.subTest(attacker=attacker):
                defender = 3 - attacker
                search, board = Search(PatternAnalyzer()), empty_board()
                for r, c in ((7, 4), (7, 5), (7, 6), (5, 3), (6, 3)):
                    place(board, r, c, attacker)
                for r, c in ((7, 7), (5, 2), (6, 2)):
                    place(board, r, c, defender)
                search.rebuild_all(board)
                state = search.sb if attacker == BLACK else search.sw
                for defensible in (False, True):
                    if defensible:
                        # 四三的必堵点 (7,2) 现在可反活四；四三中心不在本手影响轴上。
                        _play(search, board, 4, 2, defender)
                    self.assertEqual(state[7][3], 3)
                    self.assertIn(point, search._ordinary_points(board, attacker))
                    self.assertEqual(search._d34_is_defensible(board, *point, attacker),
                                     defensible)
                    self._assert_index(search, board)
                    self._assert_matches_scan(search, board)
                    with patch.object(search, '_fallback_by_count',
                                      wraps=search._fallback_by_count) as native:
                        search._ordinary_candidates(board, attacker, with_score=True)
                    bases = native.call_args.kwargs['prescored']
                    self.assertEqual(point in bases[attacker], defensible)
                    if defensible:
                        # 有降级分也不能进入原生五档名单，哪怕没有其他候选竞争。
                        self.assertEqual(search._fallback_by_count(
                            board, 1, 0, attacker, True,
                            prescored={attacker: {point: bases[attacker][point]}}), [])

    def test_nested_journals_restore_even_when_on_move_raises(self):
        search, board = Search(PatternAnalyzer()), empty_board()
        _play(search, board, 7, 7, BLACK)
        before = _snapshot(search, board)
        with _simulate(search, board, 6, 6, WHITE):
            self._assert_index(search, board)
            outer = _snapshot(search, board)
            outer_bits = search._ordinary_bits.copy()
            with _simulate(search, board, 7, 8, BLACK):
                self._assert_index(search, board)
                self.assertNotEqual(search._ordinary_bits, outer_bits)
                self._assert_matches_scan(search, board)
            self.assertEqual(_snapshot(search, board), outer)

            record_threats = search._record_gear_threats

            def fail_after_update(*args):
                record_threats(*args)
                self._assert_index(search, board)
                self.assertNotEqual(search._ordinary_bits, outer_bits)
                raise RuntimeError('模拟落子更新失败')

            with patch.object(search, '_record_gear_threats', side_effect=fail_after_update):
                with self.assertRaisesRegex(RuntimeError, '模拟落子更新失败'):
                    with _simulate(search, board, 7, 8, BLACK):
                        self.fail('on_move 应在进入分支前抛出异常')
            self.assertEqual(_snapshot(search, board), outer)
        self.assertEqual(_snapshot(search, board), before)
        self._assert_matches_scan(search, board)

    def test_real_deep_search_restores_all_move_state(self):
        search, board = Search(PatternAnalyzer()), empty_board()
        _play(search, board, 7, 7, BLACK)
        _play(search, board, 1, 2, WHITE)
        before = _snapshot(search, board)
        deep = DeepSearch(search)
        deep.T0 = 1.0    # 用默认最低三层走真实普通递归，不扩大后续搜索预算。
        on_move = search.on_move
        depths = []

        def check_move(board, *args, **kwargs):
            on_move(board, *args, **kwargs)
            self._assert_index(search, board)
            depths.append(sum(cell != EMPTY for row in board for cell in row) - 2)

        with patch.object(search, 'on_move', side_effect=check_move):
            deep.deep_search(board, [(7, 8)], BLACK)
        self.assertGreaterEqual(max(depths, default=0), 3)
        self.assertEqual(_snapshot(search, board), before)
        self._assert_matches_scan(search, board)
