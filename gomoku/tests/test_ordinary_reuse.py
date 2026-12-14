"""普通候选叫权复用与临时棋盘回滚。"""
import copy
import unittest
from collections import Counter
from unittest.mock import patch

from gomoku.core import ordinary_selector as selector
from gomoku.core.pattern import PatternAnalyzer
from gomoku.core.search import Search
from gomoku.core.utils import BLACK, EMPTY, WHITE, SIZE, empty_board, place


class OrdinaryReuseTest(unittest.TestCase):
    def _assert_proximity_matches_scan(self, search, board):
        for player in (BLACK, WHITE):
            table = search._proximity_tables[player]
            for r in range(SIZE):
                for c in range(SIZE):
                    self.assertAlmostEqual(
                        table[r * SIZE + c],
                        search._proximity_scan(board, r, c, player))

    def test_proximity_cache_matches_scan_after_rebuild_and_moves(self):
        board = empty_board()
        search = Search(PatternAnalyzer())
        for r, c, player in ((0, 0, BLACK), (0, 14, WHITE),
                              (7, 7, BLACK), (14, 14, WHITE),
                              (4, 8, BLACK)):
            board[r][c] = player
            search.on_move(board, r, c, player)
            self._assert_proximity_matches_scan(search, board)
        search.rebuild_all(board)
        self._assert_proximity_matches_scan(search, board)

    def test_proximity_cache_journals_nested_moves_and_exceptions(self):
        board = empty_board()
        place(board, 7, 7, BLACK)
        search = Search(PatternAnalyzer())
        search.rebuild_all(board)
        before = copy.deepcopy(search._proximity_tables)
        board[7][8] = WHITE
        outer = {}
        search.on_move(board, 7, 8, WHITE, journal=outer, record_history=False)
        board[6][8] = BLACK
        inner = {}
        search.on_move(board, 6, 8, BLACK, journal=inner, record_history=False)
        search.restore(inner)
        board[6][8] = 0
        self._assert_proximity_matches_scan(search, board)
        search.restore(outer)
        board[7][8] = 0
        self.assertEqual(search._proximity_tables, before)

        board[7][8] = WHITE
        failed = {}
        with patch.object(search, '_update', side_effect=RuntimeError('probe')):
            with self.assertRaises(RuntimeError):
                search.on_move(board, 7, 8, WHITE, journal=failed)
        search.restore(failed)
        board[7][8] = 0
        self.assertEqual(search._proximity_tables, before)

    def test_non_default_proximity_weights_use_exact_scan(self):
        board = empty_board()
        place(board, 7, 7, BLACK)
        search = Search(PatternAnalyzer())
        search.rebuild_all(board)
        with patch('gomoku.core.search.PROX_DIST_W', {1: 3.0, 2: 0.25}), \
                patch('gomoku.core.search.PROX_DIR_W', {'line': 4.0, 'other': 0.75}):
            for r, c in ((7, 8), (5, 7), (6, 8)):
                self.assertEqual(search._proximity(board, r, c, BLACK),
                                 search._proximity_scan(board, r, c, BLACK))

    def test_no_old_dual_or_lookahead_pass(self):
        board, search = self._dedup_position()
        with patch.object(search, '_dual_score', side_effect=AssertionError), \
                patch.object(search, '_candidate_score', side_effect=AssertionError), \
                patch.object(search, '_ordinary_points', wraps=search._ordinary_points) as pts:
            self.assertTrue(search._ordinary_candidates(board, WHITE, with_score=True))
            self.assertEqual([call.args[1] for call in pts.call_args_list], [WHITE, BLACK])

    def test_side_scores_equal_independent_neighbor_scan(self):
        from gomoku.core.search import ORDINARY_VALUES
        for symmetric in (False, True):
            board, search = self._dedup_position(symmetric)
            for side in (BLACK, WHITE):
                grades, values, weak = selector._side_scores(search, board, side)
                for i, g in grades.items():
                    r, c = divmod(i, SIZE)
                    expected = ORDINARY_VALUES[g]
                    src = search.threat_source(side, i, g) if g <= 12 else 0
                    for j, h in grades.items():
                        a, b = divmod(j, SIZE)
                        distance = max(abs(r-a), abs(c-b))
                        if distance not in (1, 2):
                            continue
                        if src and h <= 12 and src == search.threat_source(side, j, h):
                            continue
                        expected += ORDINARY_VALUES[h] * (0.6 if distance == 1 else 0.3)
                    self.assertEqual(values[i], expected)
                    self.assertEqual(bool(weak & (1 << i)), g == 16)

    def test_proximity_scan_is_independent_reference(self):
        """默认缓存的查表值与原始逐格扫描逐点一致。"""
        board = empty_board()
        for r, c, p in ((0, 0, BLACK), (1, 2, WHITE), (7, 7, BLACK),
                        (13, 14, WHITE), (14, 14, BLACK)):
            place(board, r, c, p)
        search = Search(PatternAnalyzer())
        search.rebuild_all(board)
        self._assert_proximity_matches_scan(search, board)

    def test_selector_reuses_side_scores_and_symmetries(self):
        board, search = self._dedup_position()
        with patch.object(selector, '_side_scores', wraps=selector._side_scores) as scores, \
                patch.object(search, '_board_symmetries', wraps=search._board_symmetries) as sym:
            search._ordinary_candidates(board, WHITE, True)
            self.assertEqual([c.args[2] for c in scores.call_args_list], [WHITE, BLACK])
            sym.assert_called_once_with(board)

    @staticmethod
    def _dedup_position(symmetric=False):
        board = empty_board()
        # 中心空点对黑白都合格；非对称例中黑是连三，白带缝，签名不同。
        moves = (((7, 6, BLACK), (6, 7, WHITE), (7, 8, BLACK), (8, 7, WHITE))
                 if symmetric else
                 ((7, 5, BLACK), (5, 7, WHITE), (7, 6, BLACK), (8, 7, WHITE)))
        for r, c, side in moves:
            place(board, r, c, side)
        search = Search(PatternAnalyzer())
        search.rebuild_all(board)
        return board, search

    @staticmethod
    def _signature_calls(spy):
        return Counter(call.args[2:] for call in spy.call_args_list)

    def test_signatures_only_evaluated_once_and_stop_at_four(self):
        for symmetric in (False, True):
            board, search = self._dedup_position(symmetric)
            for player in (BLACK, WHITE):
                with patch.object(search, '_dedup_sig', wraps=search._dedup_sig) as sig:
                    points = search._ordinary_candidates(board, player, True)
                calls = self._signature_calls(sig)
                self.assertTrue(points)
                self.assertEqual(set(calls.values()), {1})
                self.assertEqual(sig.call_args.args[2:4], points[-1][:2])

    def test_same_coordinate_keeps_separate_black_and_white_signatures(self):
        board, search = self._dedup_position()
        r, c = 7, 7
        syms = search._board_symmetries(board)
        black = search._dedup_sig(board, syms, r, c, BLACK)
        white = search._dedup_sig(board, syms, r, c, WHITE)
        self.assertNotEqual(black, white)
        for side in (BLACK, WHITE):
            rows = list(selector._ranked(search, board, side))
            self.assertEqual(sum(i == r*SIZE+c for _, _, i, _ in rows), 1)

    def test_dedup_signatures_are_recomputed_on_each_call(self):
        board, search = self._dedup_position()
        with patch.object(search, '_dedup_sig', wraps=search._dedup_sig) as sig:
            first = search._ordinary_candidates(board, BLACK, with_score=True)
            first_calls = self._signature_calls(sig)
            sig.reset_mock()
            second = search._ordinary_candidates(board, BLACK, with_score=True)
            second_calls = self._signature_calls(sig)
        self.assertTrue(first_calls)
        self.assertEqual(second_calls, first_calls)
        self.assertEqual(second, first)

    def test_dedup_pattern_scan_restores_board_on_exception(self):
        board, search = self._dedup_position()
        before = copy.deepcopy(board)

        def fail_during_scan(current, r, c, side):
            self.assertIs(current, board)
            self.assertEqual(before[r][c], EMPTY)
            self.assertEqual(current[r][c], side)
            raise RuntimeError('signature probe')

        with patch.object(search.pattern, 'analyze_point', side_effect=fail_during_scan):
            with self.assertRaisesRegex(RuntimeError, 'signature probe'):
                search._ordinary_candidates(board, BLACK, with_score=True)
        self.assertEqual(board, before)

    def test_read_only_support_exception_restores_board(self):
        board, search = self._dedup_position()
        before = copy.deepcopy((board, search.sb, search.sw, search._direction_sources))
        with patch.object(search, 'threat_source', side_effect=RuntimeError('probe')):
            with self.assertRaisesRegex(RuntimeError, 'probe'):
                search._ordinary_candidates(board, BLACK, True)
        self.assertEqual((board, search.sb, search.sw, search._direction_sources), before)
