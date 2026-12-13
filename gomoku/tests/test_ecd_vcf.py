"""ECD前全量VCF证明的合法棋序回归。"""
import copy
import unittest
from unittest.mock import patch

from gomoku.core.engine import Engine
from gomoku.core.search import FOUR_GRADES
from gomoku.core.utils import BLACK, WHITE, empty_board, place


BLACK_SETUP = ('D8', 'E8', 'F8', 'G9', 'G10', 'E11', 'F11')
WHITE_SETUP = ('C8', 'G7', 'I7', 'K3', 'L3', 'M3', 'A15')


def rc(point):
    return int(point[1:]) - 1, ord(point[0]) - ord('A')


def build_prefix(swap=False, black_moves=BLACK_SETUP, white_moves=WHITE_SETUP):
    engine, board = Engine(), empty_board()
    # 交换攻守时先在远处补黑一手，保证仍按黑先交替落子。
    moves = [('A1', WHITE)] if swap else []
    for black, white in zip(black_moves, white_moves, strict=True):
        moves.extend(((black, BLACK), (white, WHITE)))
    for point, side in moves:
        r, c = rc(point)
        side = 3 - side if swap else side
        assert place(board, r, c, side)
        engine.on_move(board, r, c, side)
    return engine, board


class EcdVcfTests(unittest.TestCase):
    def snapshot(self, engine, board):
        search = engine.search
        return copy.deepcopy((board, search.sb, search.sw, search._direction_levels,
                              search.gear, search.gear_progress, search._gear_active))

    def test_real_g8_four_shape_and_vcf_proof_for_both_colors(self):
        for swap in (False, True):
            engine, board = build_prefix(swap)
            player = WHITE if swap else BLACK
            r, c = rc('G8')
            state = engine.search.sb if player == BLACK else engine.search.sw
            self.assertIn(state[r][c], FOUR_GRADES, '测试起手必须由真实状态表判为四档')
            before = self.snapshot(engine, board)
            journal = {}
            board[r][c] = player
            try:
                engine.search.on_move(board, r, c, player, journal=journal,
                                       record_history=False)
                self.assertGreaterEqual(len(engine.search._five_points(board, r, c, player)), 1)
            finally:
                engine.search.restore(journal)
                board[r][c] = 0
            self.assertEqual(self.snapshot(engine, board), before)
            proof = engine.search._vcf_proof(board, player)
            self.assertEqual(proof, rc('G8'))
            self.assertEqual(self.snapshot(engine, board), before)

    def test_real_ecd_proofs_cold_and_warm_without_temperature(self):
        for swap, kind, black, white in (
            (False, 'opp-vcf', BLACK_SETUP, WHITE_SETUP),
            (True, 'opp-vcf', BLACK_SETUP, WHITE_SETUP),
            (False, 'opp-d33', BLACK_SETUP + ('A1','O15','A15','O1'),
             ('C8','G7','I7','K10','M10','L9','L11','I11','F12','D7','G13')),
        ):
            e, b = build_prefix(swap, black, white)
            player = WHITE if swap else BLACK
            before = self.snapshot(e, b)
            with patch.object(e.search, '_vcf_proof', wraps=e.search._vcf_proof) as proof:
                self.assertEqual(e.deep_search._tactical_result(b, player)[0], kind)
                proof.assert_not_called()
            e.deep_search.OPENING_COLD_T0 = 0
            e.deep_search.MIN_SEARCH_PLIES = 0
            for _ in range(2):
                with patch.object(e.search, '_vcf_proof', wraps=e.search._vcf_proof) as proof:
                    result = e.analyze_turn(b, player)
                    proof.assert_called_once_with(b, player)
                self.assertIsNone(e.deep_search._root_vcf)
                self.assertEqual(result['part3_candidates']['reason'], 'my-vcf-proof')
                row = result['part4_result']['ranked'][0]
                self.assertEqual((row['r'], row['c']), rc('G8'))
                self.assertEqual((row['state'], row['score']), (1, 1000.))
                node = e.deep_search._tree_root['children'][(*rc('G8'), player)]
                self.assertIsNone(node['terminal'])
                self.assertEqual(self.snapshot(e, b), before)

    def test_root_proof_supersedes_cached_defense(self):
        e, b = build_prefix()
        # 模拟前一轮已为此局面缓存防守候选，换根后必须重新判定。
        with patch.object(e.search, '_vcf_proof', return_value=None):
            e.deep_search.OPENING_COLD_T0 = 0
            e.deep_search.MIN_SEARCH_PLIES = 0
            old = e.analyze_turn(b, BLACK)
        self.assertEqual(old['part3_candidates']['reason'], 'opp-vcf')
        self.assertIsNotNone(e.deep_search._tree_root)
        result = e.analyze_turn(b, BLACK)
        self.assertEqual(result['part3_candidates']['reason'], 'my-vcf-proof')
        self.assertEqual(result['part4_result']['move'], rc('G8'))
        self.assertEqual(result['part4_result']['ranked'][0]['state'], 1)

    def test_counter_four_block_can_continue_and_exception_rolls_back(self):
        e, b = build_prefix(False, BLACK_SETUP + ('A1','O1','O15'),
                            WHITE_SETUP + ('D15','E14','F13'))
        before = self.snapshot(e, b)
        self.assertEqual(e.search._vcf_proof(b, BLACK), rc('G8'))
        original = e.search.on_move
        def fail_after_block(board, r, c, player, **kw):
            original(board, r, c, player, **kw)
            if player == WHITE:
                raise RuntimeError('after forced block')
        with patch.object(e.search, 'on_move', side_effect=fail_after_block):
            with self.assertRaisesRegex(RuntimeError, 'after forced block'):
                e.search._vcf_proof(b, BLACK)
        self.assertEqual(self.snapshot(e, b), before)
        for token, side in [('G8', BLACK), ('H8', WHITE), ('G11', BLACK), ('G12', WHITE)]:
            self.assertTrue(place(b, *rc(token), side))
            e.on_move(b, *rc(token), side)
        self.assertEqual(e.search._five_points(b, *rc('G12'), WHITE), [rc('H11')])
        self.assertEqual(e.search._vcf_proof(b, BLACK), rc('H11'))

    def test_i8_refutation_has_two_distinct_wins(self):
        e, b = build_prefix(False, tuple('H8 I11 K9 G9 F8 G11 F10'.split()),
                            tuple('I9 J9 L8 J8 H10 I8 I7'.split()))
        for attack, block in [('E11','D12'), ('F11','H11'), ('F9',None)]:
            self.assertEqual(e.search._vcf_proof(b, BLACK), rc(attack))
            self.assertTrue(place(b, *rc(attack), BLACK))
            e.on_move(b, *rc(attack), BLACK)
            self.assertFalse(e.search.candidates(b)['w_five'])
            ends = e.search._five_points(b, *rc(attack), BLACK)
            if block is None:
                self.assertEqual(set(ends), {rc('F7'), rc('F12')})
            else:
                self.assertEqual(ends, [rc(block)])
                self.assertTrue(place(b, *rc(block), WHITE))
                e.on_move(b, *rc(block), WHITE)

    def test_both_ecd_entry_reasons_use_the_distinct_proof_contract(self):
        engine, board = build_prefix()
        search = engine.search
        for threat_kind in ('vcf', 'd33'):
            candidates = {key: [] for key in (
                'w_five', 'b_five', 'w_vcf', 'b_vcf', 'w_d33', 'b_d33')}
            candidates['w_' + threat_kind] = [(2, 2)]
            with self.subTest(threat_kind=threat_kind), \
                    patch.object(search, '_tactical_points', side_effect=lambda _, key: candidates[key]), \
                    patch.object(search, '_d34_is_defensible', return_value=False), \
                    patch.object(search, '_vcf_proof', return_value=(7, 6)) as proof:
                reason, points = search.tactical_candidates(board, BLACK, root=True)
                proof.assert_called_once_with(board, BLACK)
                self.assertEqual(reason, 'my-vcf-proof')
                self.assertEqual(points, {(7, 6): 100.0})

    def test_supplied_followup_line_is_legal(self):
        engine, board = build_prefix()
        for point, side in (('G8', BLACK), ('H8', WHITE), ('G11', BLACK),
                            ('G12', WHITE), ('D11', BLACK)):
            r, c = rc(point)
            self.assertEqual(board[r][c], 0)
            place(board, r, c, side)
            engine.on_move(board, r, c, side)
        self.assertEqual(board[7][6], BLACK)
        self.assertEqual(board[10][6], BLACK)

    def test_no_kill_returns_none_and_preserves_all_search_state(self):
        engine, board = Engine(), empty_board()
        before = self.snapshot(engine, board)
        for player in (BLACK, WHITE):
            self.assertIsNone(engine.search._vcf_proof(board, player))
            self.assertEqual(self.snapshot(engine, board), before)


if __name__ == '__main__':
    unittest.main()
