"""现行五档的配额、切档、威胁事件和历史隔离回归。"""
import unittest
from unittest.mock import patch

from gomoku.core import search as policy
from gomoku.core.pattern import PatternAnalyzer
from gomoku.core.search import DEFAULT_GEAR, ORDINARY_GEAR_PROFILE, Search
from gomoku.core.utils import BLACK, WHITE, empty_board


class GearUnitTest(unittest.TestCase):
    def setUp(self):
        self.s = Search(PatternAnalyzer())
        self.board = empty_board()

    def test_fallback_gear_profiles(self):
        for i in range(10):
            self.s._write_tactical_state(self.s.sw, WHITE, 0, i, 13)
            self.s._write_tactical_state(self.s.sb, BLACK, 1, i, 13)
        self.assertEqual(DEFAULT_GEAR, 3)
        self.assertEqual(ORDINARY_GEAR_PROFILE[DEFAULT_GEAR], (2, 2))
        for player in (BLACK, WHITE):
            for gear in range(1, 6):
                attack, defense = ORDINARY_GEAR_PROFILE[gear]
                self.assertEqual((attack, defense), (gear - 1, 5 - gear))
                pts = self.s._fallback_by_count(self.board, attack, defense, player)
                self.assertEqual(len(set(pts)), 4)
                row = int(player == BLACK)
                self.assertEqual([r for r, _ in pts], [row] * attack + [1-row] * defense)

    def test_progress_crosses_threshold_and_preserves_remainder(self):
        self.assertEqual(self.s._gear_context(), (3, 3, 0, 0))
        self.s._advance_gear_progress(BLACK, 99)
        self.assertEqual(self.s._gear_context(), (3, 3, 99, -99))
        self.s._advance_gear_progress(BLACK, 31)
        self.assertEqual(self.s._gear_context(), (4, 2, 30, -30))
        self.s._advance_gear_progress(WHITE, 240)
        self.assertEqual(self.s._gear_context(), (2, 4, -10, 10))
        self.s._advance_gear_progress(WHITE, 100)
        self.assertEqual(self.s._gear_context(), (1, 5, 0, 0))

    def test_only_new_threats_of_mover_score(self):
        event = {(3, 5, 6): 80}
        active = {BLACK: event, WHITE: event}
        with patch.object(self.s, '_gear_threats', side_effect=lambda b, p: active[p]):
            self.s._record_gear_threats(self.board, BLACK)
            self.assertEqual(self.s._gear_context(), (3, 3, 80, -80))
            self.s._record_gear_threats(self.board, WHITE)
            self.s._record_gear_threats(self.board, BLACK)
            self.assertEqual(self.s._gear_context(), (3, 3, 80, -80))
            active[BLACK] = {}
            self.s._record_gear_threats(self.board, WHITE)
            active[BLACK] = event
            self.s._record_gear_threats(self.board, BLACK)
            self.assertEqual(self.s._gear_context(), (4, 2, 60, -60))

    def test_real_and_simulated_moves_share_gear_progress(self):
        simulated = Search(PatternAnalyzer())
        journals = []
        moves = [(7, 6, BLACK), (0, 0, WHITE), (7, 7, BLACK),
                 (0, 1, WHITE), (7, 8, BLACK)]
        for r, c, side in moves:
            self.board[r][c] = side
            self.s.on_move(self.board, r, c, side)
            journal = {}
            simulated.on_move(self.board, r, c, side, journal=journal, record_history=False)
            journals.append(journal)
            self.assertEqual(simulated._gear_context(), self.s._gear_context())
            self.assertEqual(simulated._gear_active, self.s._gear_active)
        self.assertNotEqual(simulated.gear_progress[BLACK], 0)
        for (r, c, _), journal in zip(reversed(moves), reversed(journals)):
            simulated.restore(journal)
            self.board[r][c] = 0
        self.assertEqual(simulated._gear_context(), (3, 3, 0, 0))
        self.assertFalse(any(simulated._gear_active.values()))

    def test_gear_disabled_returns_default(self):
        self.s._advance_gear_progress(WHITE, 200)
        with patch.object(policy, 'GEAR_ENABLED', False):
            for side in (BLACK, WHITE):
                self.assertEqual(self.s._ordinary_gear(side), DEFAULT_GEAR)
        self.assertEqual(self.s._gear_context(), (1, 5, 0, 0))


if __name__ == '__main__':
    unittest.main()
