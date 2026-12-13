"""普通候选同轮精筛复用与临时棋盘回滚。"""
import copy
import unittest
from collections import Counter
from unittest.mock import patch

from gomoku.core.ordinary_selector import _choose, _potential_strength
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

    def test_ordinary_selector_reuses_classification_and_dual_score(self):
        board = empty_board()
        place(board, 7, 7, BLACK)
        place(board, 5, 5, WHITE)
        search = Search(PatternAnalyzer())
        search.rebuild_all(board)
        expected = [
            (r, c, side, state[r][c])
            for side, state in ((WHITE, search.sw), (BLACK, search.sb))
            for r in range(SIZE) for c in range(SIZE)
            if board[r][c] == EMPTY and (state[r][c] == 3 or 5 <= state[r][c] <= 16)
        ]
        original = search._decision_subclass
        calls = []

        def counted(*args):
            calls.append(args[1:])
            return original(*args)

        with patch.object(search, '_decision_subclass', side_effect=counted), \
                patch.object(search, '_dual_score', wraps=search._dual_score) as dual, \
                patch.object(search, '_candidate_score',
                             wraps=search._candidate_score) as score:
            search._ordinary_candidates(board, WHITE, with_score=True)
        # 仅符合原始子类范围的空点进入初筛；先攻后防，各侧按行优先且只判一次。
        self.assertEqual(calls, expected)
        self.assertEqual(len(calls), len(set(calls)))
        self.assertEqual(score.call_count, dual.call_count)
        self.assertGreater(score.call_count, 0)

    def test_black_white_order_and_scores_match_scan_reclassification(self):
        board = empty_board()
        for r, c, p in ((7, 7, BLACK), (6, 6, WHITE), (7, 8, BLACK),
                        (8, 7, WHITE), (5, 9, BLACK), (9, 5, WHITE)):
            place(board, r, c, p)
        search = Search(PatternAnalyzer())
        search.rebuild_all(board)
        for player in (BLACK, WHITE):
            with self.subTest(player=player):
                optimized = search._ordinary_candidates(
                    board, player, with_score=True)
                score = search._candidate_score

                def rescore(b, r, c, side, mode, *_cached):
                    return score(b, r, c, side, mode)

                with patch.object(search, '_candidate_score', side_effect=rescore), \
                        patch.object(Search, '_proximity',
                                     new=lambda self, b, r, c, side:
                                     self._proximity_scan(b, r, c, side)):
                    reference = search._ordinary_candidates(
                        board, player, with_score=True)
                self.assertEqual(optimized, reference)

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
        board = empty_board()
        place(board, 7, 7, BLACK)
        search = Search(PatternAnalyzer())
        search.rebuild_all(board)
        score_calls = []
        symmetry_calls = []
        score = search._candidate_score
        symmetry = search._board_symmetries

        def count_score(*args):
            score_calls.append(args[1:5])
            return score(*args)

        def count_symmetry(*args):
            symmetry_calls.append(1)
            return symmetry(*args)

        with patch.object(Search, '_candidate_score', side_effect=count_score), \
                patch.object(Search, '_board_symmetries', side_effect=count_symmetry):
            got = search._ordinary_candidates(board, WHITE, with_score=True)
        self.assertTrue(got)
        self.assertEqual(len(score_calls), len(set(score_calls)))
        self.assertEqual(len(symmetry_calls), 1)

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

    def test_dedup_signatures_match_unshared_native_reference(self):
        for symmetric in (False, True):
            board, search = self._dedup_position(symmetric)
            self.assertEqual(len(search._board_symmetries(board)) > 1, symmetric)
            fallback = search._fallback_by_count

            def unshared_native(*args, **kwargs):
                # 只切断原生阶段的字典传递；两阶段照常取真实签名，模拟旧路径。
                kwargs.pop('dedup_cache', None)
                return fallback(*args, **kwargs)

            for player in (BLACK, WHITE):
                with self.subTest(symmetric=symmetric, player=player), \
                        patch.object(search, '_dedup_sig', wraps=search._dedup_sig) as sig:
                    with patch.object(search, '_fallback_by_count', side_effect=unshared_native):
                        reference = search._ordinary_candidates(board, player, with_score=True)
                    old_calls = self._signature_calls(sig)
                    sig.reset_mock()
                    reused = search._ordinary_candidates(board, player, with_score=True)
                    new_calls = self._signature_calls(sig)
                    self.assertTrue(reference)
                    self.assertEqual(reused, reference)
                    if not symmetric:
                        self.assertIn(2, old_calls.values())  # 原生名单与精筛确实重合
                    self.assertEqual(new_calls, Counter({point: 1 for point in old_calls}))

    def test_same_coordinate_keeps_separate_black_and_white_signatures(self):
        board, search = self._dedup_position()
        r, c = 7, 7
        syms = search._board_symmetries(board)
        black = search._dedup_sig(board, syms, r, c, BLACK)
        white = search._dedup_sig(board, syms, r, c, WHITE)
        self.assertNotEqual(black, white)
        with patch('gomoku.core.ordinary_selector._choose', wraps=_choose) as choose:
            search._ordinary_candidates(board, BLACK, with_score=True)
        rows = choose.call_args.args[0]
        signatures = {(row['r'], row['c']): (row['sig_a'], row['sig_d']) for row in rows}
        self.assertEqual(signatures[(r, c)], (black, white))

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

    def test_reused_potential_board_restores_after_nested_error(self):
        board = empty_board()
        place(board, 7, 7, BLACK)
        search = Search(PatternAnalyzer())
        search.rebuild_all(board)
        local = copy.deepcopy(board)
        before = copy.deepcopy(local)
        def fail_once(*args):
            raise RuntimeError('probe')

        with patch.object(search, '_direction_level', side_effect=fail_once):
            with self.assertRaises(RuntimeError):
                _potential_strength(search, board, 7, 8, BLACK,
                                    {0: 30, 1: 40}, local)
        self.assertEqual(local, before)
        self.assertEqual(board[7][8], 0)


if __name__ == '__main__':
    unittest.main()
