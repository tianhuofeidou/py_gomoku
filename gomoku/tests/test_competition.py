"""比赛模式的时钟、挂起、换根和紧急返回。"""
import copy
import unittest
from unittest.mock import patch

from gomoku.core.engine import Engine
from gomoku.core.utils import BLACK, WHITE, empty_board
from gomoku.protocol import Brain, main


class CompetitionTests(unittest.TestCase):
    def test_opt_in(self):
        with patch('gomoku.protocol.run', return_value=0) as run:
            main([])
            run.assert_called_with(competition=False)
            main(['--competition'])
            run.assert_called_with(competition=True)
        self.assertFalse(Brain().competition)

    def test_shorter_clock_and_restart(self):
        brain = Brain(competition=True)
        brain.handle('START 15')
        brain.handle('INFO timeout_turn 30000')
        brain.handle('INFO time_left 4200')
        def choose(*args, engine):
            clock = engine.deep_search._competition
            self.assertAlmostEqual(clock.settle_at, 102.2)
            self.assertAlmostEqual(clock.return_at, 104.)
            self.assertEqual(engine.search.vcf_deadline, clock.settle_at)
            return (7, 7), [], False
        with patch('gomoku.protocol.monotonic', return_value=100.), \
                patch('gomoku.protocol.service.ai_move', side_effect=choose):
            self.assertEqual(brain.handle('BEGIN'), '7,7')
        self.assertIsNone(brain.engine.deep_search._competition)
        self.assertIsNone(brain.engine.search.vcf_deadline)
        brain.handle('RESTART')
        self.assertIsNone(brain.time_left)

    def test_pause_before_score_and_resume_once(self):
        for player in (BLACK, WHITE):
            e, b = Engine(), empty_board()
            ds = e.deep_search
            events = []
            def points(board, turn, n, plies):
                events.append(('expand', board[0][0], plies))
                return [(plies // 14 + 1, plies % 14, 750.)]
            def leaf(board, branch, status, side, contexts):
                events.append(('score', board[0][0], len(branch)))
                return 7.
            before = copy.deepcopy((b, e.search.sb, e.search.sw, e.search._gear_context()))
            with patch('gomoku.core.deep_search.monotonic', return_value=1.), \
                    ds.competition_turn(0., 30.) as clock, \
                    patch.object(ds, '_tactical_result', return_value=(None, {})), \
                    patch.object(ds, '_candidate_points', side_effect=points), \
                    patch.object(ds, '_leaf_score', side_effect=leaf):
                ranked = ds.rank_candidates(b, {(0, 0): 750., (0, 1): 750.}, player)
                self.assertEqual(len(ranked), 2)
                self.assertEqual([x[1] for x in events if x[2] == 7], [player, 0])
                self.assertLess(events.index(('expand', 0, 7)), events.index(('expand', player, 8)))
                self.assertEqual(len([x for x in events if x[0] == 'score']), 2)
                self.assertFalse(any(x[0] == 'score' and x[2] <= 8 for x in events))
                self.assertEqual(ds.cache_stats['frontier_resumes'], 0)
                self.assertFalse(clock.interrupted)
                for node in ds._tree_root['children'].values():
                    for _ in range(7):
                        node = next(iter(node['children'].values()))
                    self.assertAlmostEqual(node['branch_temperature'], ds.T0 - 8 * ds._dt(750.))
                previous = list(events)
                self.assertIsNotNone(ds.cached_turn(b, player))
                self.assertEqual(previous, events)
            self.assertEqual(before, (b, e.search.sb, e.search.sw, e.search._gear_context()))

    def test_deadline_rolls_back_and_returns_legal_move(self):
        e, b = Engine(), empty_board()
        ds = e.deep_search
        before = copy.deepcopy((b, e.search.sb, e.search.sw, e.search._gear_context()))
        with ds.competition_turn(0., 30.) as clock, \
                patch('gomoku.core.deep_search.monotonic', side_effect=lambda: 29.9 if b[7][7] else 1.):
            rows = ds.rank_candidates(b, {(7, 7): 300., (8, 7): 100.}, BLACK)
            self.assertTrue(clock.interrupted)
            self.assertEqual((rows[0]['r'], rows[0]['c'], rows[0]['state']), (7, 7, 0))
            self.assertFalse(rows[0]['score_complete'])
        self.assertIsNone(ds._tree_root)
        self.assertEqual(before, (b, e.search.sb, e.search.sw, e.search._gear_context()))

    def test_settlement_and_immediate_win(self):
        for player in (BLACK, WHITE):
            e, b = Engine(), empty_board()
            ds = e.deep_search
            with ds.competition_turn(0., 30.) as clock, \
                    patch('gomoku.core.deep_search.monotonic', return_value=28.01):
                rows = ds.rank_candidates(b, {(7, 7): 310., (7, 8): 300.}, player)
                self.assertEqual(len(rows), 2)
                self.assertFalse(clock.interrupted)
                self.assertTrue(all(not child['edges'] for child in ds._tree_root['children'].values()))
            for c in range(4):
                b[7][c] = player
                e.on_move(b, 7, c, player)
            with ds.competition_turn(0., 0.):
                self.assertEqual(e.analyze_turn(b, player)['part4_result']['move'], (7, 4))

    def test_completed_first_candidate_not_overwritten_by_interrupted_second(self):
        e, b = Engine(), empty_board()
        ds = e.deep_search
        before = copy.deepcopy((b, e.search.sb, e.search.sw, e.search._gear_context()))

        def now():
            root = ds._tree_root
            first_done = root is not None and any(
                key[:2] == (7, 7) and child.get('move_result')
                for key, child in root['children'].items())
            return 29.9 if first_done and b[8][7] == BLACK else 28.1

        with ds.competition_turn(0., 30.) as clock, \
                patch('gomoku.core.deep_search.monotonic', side_effect=now):
            rows = ds.rank_candidates(
                b, {(7, 7): 300., (8, 7): 100.}, BLACK)
            self.assertTrue(clock.interrupted)
            self.assertEqual((rows[0]['r'], rows[0]['c']), (7, 7))
            self.assertTrue(rows[0]['score_complete'])
            self.assertFalse(any(
                (row['r'], row['c']) == (8, 7) and row['score_complete']
                for row in rows))
            self.assertEqual(b[8][7], 0)
            self.assertIsNotNone(ds._tree_root)
        self.assertIsNone(ds._tree_root)
        self.assertEqual(
            before, (b, e.search.sb, e.search.sw, e.search._gear_context()))

    def test_competition_and_normal_cache_are_isolated_but_reusable(self):
        e, b = Engine(), empty_board()
        ds = e.deep_search
        weights = {(7, 7): 300., (8, 7): 100.}

        ds.rank_candidates(b, weights, BLACK)
        normal_root = ds._tree_root
        self.assertIsNotNone(normal_root)
        ds.rank_candidates(b, weights, BLACK)
        self.assertIs(ds._tree_root, normal_root)

        with patch('gomoku.core.deep_search.monotonic', return_value=28.1), \
                ds.competition_turn(0., 30.) as clock:
            ds.rank_candidates(b, weights, BLACK)
            competition_root = ds._tree_root
            self.assertIsNotNone(competition_root)
            self.assertIsNot(competition_root, normal_root)
            ds.rank_candidates(b, weights, BLACK)
            self.assertIs(ds._tree_root, competition_root)
            self.assertFalse(clock.interrupted)

        ds.rank_candidates(b, weights, BLACK)
        normal_again = ds._tree_root
        self.assertIsNotNone(normal_again)
        self.assertIsNot(normal_again, competition_root)
        self.assertIsNot(normal_again, normal_root)
        ds.rank_candidates(b, weights, BLACK)
        self.assertIs(ds._tree_root, normal_again)
