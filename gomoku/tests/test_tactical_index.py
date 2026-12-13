"""六类战术候选位图与旧式全盘扫描的一致性。"""
import unittest
from unittest.mock import call, patch

from gomoku.core.engine import Engine
from gomoku.core.utils import BLACK, WHITE, EMPTY, SIZE, empty_board, place


KEYS = ('w_five', 'b_five', 'w_vcf', 'b_vcf', 'w_d33', 'b_d33')


def old_scan(search, board):
    """独立复刻原 candidates 的行优先扫描，作为对照口径。"""
    result = {}
    for key, state, ids in (
            ('w_five', search.sw, (0,)), ('b_five', search.sb, (0,)),
            ('w_vcf', search.sw, (1, 2, 3)), ('b_vcf', search.sb, (1, 2, 3)),
            ('w_d33', search.sw, (4,)), ('b_d33', search.sb, (4,))):
        result[key] = [(r, c) for r in range(SIZE) for c in range(SIZE)
                       if board[r][c] == EMPTY and state[r][c] in ids]
    return result


def play(engine, board, moves):
    for r, c, player in moves:
        assert place(board, r, c, player)
        engine.on_move(board, r, c, player)


class TacticalIndexTests(unittest.TestCase):
    def assert_index_matches(self, search, board):
        first = search.candidates(board)
        self.assertEqual(first, old_scan(search, board))
        for key in KEYS:
            self.assertIsNot(first[key], first[KEYS[(KEYS.index(key) + 1) % len(KEYS)]])
        return first

    def test_empty_buckets_do_not_extract_coordinates_for_either_color(self):
        search, board = Engine().search, empty_board()
        self.assertEqual(old_scan(search, board), dict.fromkeys(KEYS, []))
        for player in (BLACK, WHITE):
            with self.subTest(player=player), \
                    patch.object(search, '_bitmap_points', wraps=search._bitmap_points) as extract:
                self.assertEqual(search.tactical_candidates(board, player), (None, {}))
                extract.assert_not_called()

    def test_opp_five_skips_empty_high_and_nonempty_low_buckets(self):
        for player, mine, other in ((BLACK, 'b', 'w'), (WHITE, 'w', 'b')):
            with self.subTest(player=player):
                search, board = Engine().search, empty_board()
                state = {BLACK: search.sb, WHITE: search.sw}
                opp = 3 - player
                for r, c in ((8, 2), (5, 9), (2, 7)):
                    search._write_tactical_state(state[opp], opp, r, c, 0)
                search._write_tactical_state(state[player], player, 4, 4, 1)
                # 故意让位图中仍有占点，验证提取阶段也会过滤。
                board[5][9] = player
                expected = old_scan(search, board)
                self.assertEqual(expected[other + '_five'], [(2, 7), (8, 2)])
                self.assertTrue(expected[mine + '_vcf'])
                self.assert_index_matches(search, board)
                with patch.object(search, '_bitmap_points', wraps=search._bitmap_points) as extract:
                    reason, points = search.tactical_candidates(board, player)
                self.assertEqual(reason, 'opp-five')
                self.assertEqual(list(points.items()), [(p, 100.0) for p in expected[other + '_five']])
                extract.assert_called_once_with(board, search._tactical_bits[other + '_five'])

    def test_downgraded_vcf_buckets_continue_to_double_three_for_either_color(self):
        for player, mine, other in ((BLACK, 'b', 'w'), (WHITE, 'w', 'b')):
            with self.subTest(player=player):
                search, board = Engine().search, empty_board()
                state = {BLACK: search.sb, WHITE: search.sw}
                opp = 3 - player
                search._write_tactical_state(state[player], player, 4, 4, 3)
                search._write_tactical_state(state[opp], opp, 5, 5, 3)
                search._write_tactical_state(state[player], player, 7, 7, 4)
                search._write_tactical_state(state[opp], opp, 8, 8, 4)
                expected = old_scan(search, board)
                # 只固定反四判据的结果，实际位图读取和战术分派不替换。
                with patch.object(search, '_d34_is_defensible', return_value=True) as downgrade, \
                        patch.object(search, '_bitmap_points', wraps=search._bitmap_points) as extract, \
                        patch.object(search, '_vcf_proof') as proof:
                    reason, points = search.tactical_candidates(board, player, root=True)
                self.assertEqual(reason, 'my-d33')
                self.assertEqual(list(points.items()), [(p, 100.0) for p in expected[mine + '_d33']])
                self.assertEqual(downgrade.call_args_list, [call(board, 4, 4, player), call(board, 5, 5, opp)])
                self.assertEqual(extract.call_args_list, [call(board, search._tactical_bits[key])
                                 for key in (mine + '_vcf', other + '_vcf', mine + '_d33')])
                proof.assert_not_called()
                self.assertEqual(search.candidates(board), expected)

    def test_six_categories_and_rebuild_match_independent_scan(self):
        # 各局面均由合法、交替的真实落子形成；合并检查六种战术类别。
        cases = (
            ((7, 3, BLACK), (0, 0, WHITE), (7, 4, BLACK), (0, 2, WHITE),
             (7, 5, BLACK), (1, 0, WHITE), (7, 6, BLACK)),
            ((0, 0, BLACK), (3, 7, WHITE), (0, 2, BLACK), (4, 7, WHITE),
             (1, 0, BLACK), (5, 7, WHITE), (2, 0, BLACK), (6, 7, WHITE)),
            ((7, 3, BLACK), (0, 0, WHITE), (7, 4, BLACK), (0, 2, WHITE),
             (7, 5, BLACK), (7, 2, WHITE)),
            ((0, 0, BLACK), (6, 6, WHITE), (0, 2, BLACK), (6, 8, WHITE),
             (1, 0, BLACK), (8, 6, WHITE), (2, 0, BLACK), (8, 8, WHITE)),
            ((7, 6, BLACK), (0, 0, WHITE), (6, 7, BLACK), (0, 2, WHITE),
             (8, 7, BLACK), (1, 0, WHITE), (7, 8, BLACK)),
        )
        union = set()
        for moves in cases:
            engine, board = Engine(), empty_board()
            for i, move in enumerate(moves):
                self.assertEqual(move[2], BLACK if i % 2 == 0 else WHITE)
                play(engine, board, [move])
                found = self.assert_index_matches(engine.search, board)
                union.update(key for key, points in found.items() if points)
            engine.search.rebuild_all(board)
            self.assertEqual(engine.search.candidates(board), old_scan(engine.search, board))
        self.assertEqual(union, set(KEYS))

    def test_nested_simulation_journal_restores_bitmaps_and_state(self):
        engine, board = Engine(), empty_board()
        play(engine, board, ((7, 3, BLACK), (0, 0, WHITE), (7, 4, BLACK),
                             (0, 2, WHITE), (7, 5, BLACK), (1, 0, WHITE)))
        search = engine.search
        before = (search.candidates(board), search._tactical_bits.copy(),
                  [row[:] for row in search.sb], [row[:] for row in search.sw])
        journals = []
        for r, c, player in ((7, 6, BLACK), (2, 2, WHITE)):
            journal = {}
            board[r][c] = player
            search.on_move(board, r, c, player, journal=journal, record_history=False)
            journals.append((journal, r, c))
            self.assertEqual(search.candidates(board), old_scan(search, board))
        for journal, r, c in reversed(journals):
            search.restore(journal)
            board[r][c] = EMPTY
            self.assert_index_matches(search, board)
        self.assertEqual((search.candidates(board), search._tactical_bits,
                          search.sb, search.sw), before)


if __name__ == '__main__':
    unittest.main()
