# -*- coding: utf-8 -*-
"""方向增量缓存：与完整四方向更新等价，模拟后缓存及状态表全部恢复。"""
import copy
import random
import unittest
from unittest.mock import patch

from gomoku.core.deep_search import DeepSearch
from gomoku.core.pattern import PatternAnalyzer
from gomoku.core.search import Search
from gomoku.core.utils import BLACK, WHITE, EMPTY, SIZE, DIRECTIONS, empty_board


def trial_source(search, board, r, c, side, axis, level):
    """独立按旧叶评逐子试删，不使用来源位图或窗口表。"""
    if level not in (2, 3):
        return 0
    dr, dc = DIRECTIONS[axis]
    work = [row[:] for row in board]
    work[r][c] = side
    source = 0
    for step in (-4, -3, -2, -1, 1, 2, 3, 4):
        i, j = r + step * dr, c + step * dc
        if 0 <= i < SIZE and 0 <= j < SIZE and work[i][j] == side:
            work[i][j] = EMPTY
            if search._direction_level(work, r, c, side, dr, dc) != level:
                source |= 1 << (i * SIZE + j)
            work[i][j] = side
    return source


class FullDirectionSearch(Search):
    """优化前的更新方式：棋段区内每点、每方完整扫描四方向，不读方向缓存。"""

    def _update(self, board, region, move_r, move_c, journal=None):
        # 独立重算全部方向，其余派生状态与正式路径采用相同的写入和回滚规则。
        for side, state in ((BLACK, self.sb), (WHITE, self.sw)):
            for rr, cc in region:
                if board[rr][cc] == EMPTY:
                    for axis, (dr, dc) in enumerate(DIRECTIONS):
                        lv = self._direction_level(board, rr, cc, side, dr, dc)
                        index = rr * SIZE + cc
                        self._write_state(self._direction_levels[side], index, axis, lv, journal)
                        self._write_state(self._direction_sources[side], index, axis,
                                          trial_source(self, board, rr, cc, side, axis, lv), journal)
                value = self._eval(board, rr, cc, side) if board[rr][cc] == EMPTY else 17
                self._write_tactical_state(state, side, rr, cc, value, journal)


def snapshot(search, board):
    return copy.deepcopy((board, search.sb, search.sw, search._direction_levels, search._direction_sources,
                          search.gear, search.gear_progress, search._gear_active))


def play(search, board, moves):
    for r, c, player in moves:
        board[r][c] = player
        search.on_move(board, r, c, player)


class DirectionCacheTest(unittest.TestCase):
    def assert_full_rebuild_matches(self, search, board):
        reference = Search(PatternAnalyzer())
        reference.rebuild_all(board)
        self.assertEqual(search.sb, reference.sb)
        self.assertEqual(search.sw, reference.sw)
        for r in range(SIZE):
            for c in range(SIZE):
                if board[r][c] != EMPTY:
                    continue  # 占点缓存不可读，允许保留落子前的值以供回滚。
                index = r * SIZE + c
                for player in (BLACK, WHITE):
                    self.assertEqual(search._direction_levels[player][index],
                                     reference._direction_levels[player][index],
                                     (r, c, player))
                    expected = [trial_source(search, board, r, c, player, axis, level)
                                for axis, level in enumerate(reference._direction_levels[player][index])]
                    self.assertEqual(search._direction_sources[player][index], expected)
                    self.assertEqual(reference._direction_sources[player][index], expected)

    def test_random_moves_match_full_direction_updates(self):
        rng = random.Random(20261019)
        cells = [(r, c) for r in range(SIZE) for c in range(SIZE)]
        for _ in range(4):
            search = Search(PatternAnalyzer())
            reference = FullDirectionSearch(PatternAnalyzer())
            board = empty_board()
            for turn, (r, c) in enumerate(rng.sample(cells, 60)):
                player = BLACK if turn % 2 == 0 else WHITE
                board[r][c] = player
                search.on_move(board, r, c, player)
                reference.on_move(board, r, c, player)
                self.assertEqual(search.sb, reference.sb)
                self.assertEqual(search.sw, reference.sw)
                self.assertEqual(search.gear_progress, reference.gear_progress)
                self.assertEqual(search._gear_active, reference._gear_active)
                if turn % 10 == 0:
                    self.assert_full_rebuild_matches(search, board)

    def test_same_live_three_changes_source_and_rolls_back(self):
        # H8 假设落子。F8、I8 支撑跳三，加入 K8 后两条跳三只共享 I8。
        for side in (BLACK, WHITE):
            search = Search(PatternAnalyzer())
            board = empty_board()
            play(search, board, [(7, c, side) for c in (5, 8)])
            index = 7 * SIZE + 7
            before = snapshot(search, board)
            self.assertEqual(search._direction_levels[side][index][0], 3)
            self.assertEqual(search._direction_sources[side][index][0],
                             (1 << (index-2)) | (1 << (index+1)))
            journal = {}
            board[7][10] = side
            search.on_move(board, 7, 10, side, journal=journal, record_history=False)
            self.assertEqual(search._direction_levels[side][index][0], 3)
            self.assertEqual(search._direction_sources[side][index][0], 1 << (index+1))
            search.restore(journal)
            board[7][10] = EMPTY
            self.assertEqual(snapshot(search, board), before)

    def test_only_affected_direction_is_scanned(self):
        search = Search(PatternAnalyzer())
        board = empty_board()
        play(search, board, [(7, 7, BLACK), (6, 6, WHITE)])
        r, c, player = 8, 7, BLACK
        board[r][c] = player
        region = search.scope._both_segment_scope(board, r, c)
        empty_count = sum(board[rr][cc] == EMPTY for rr, cc in region)
        with patch.object(search, '_direction_level', wraps=search._direction_level) as scan:
            search.on_move(board, r, c, player)
        self.assertGreater(empty_count, 0)
        self.assertEqual(scan.call_count, 2 * empty_count)  # 每空点黑白各一个方向。
        for call in scan.call_args_list:
            _, rr, cc, _, dr, dc = call.args
            self.assertEqual((r - rr) * dc, (c - cc) * dr)
        self.assert_full_rebuild_matches(search, board)

    def test_journal_restores_changed_direction_when_subclass_is_unchanged(self):
        search = Search(PatternAnalyzer())
        board = empty_board()
        play(search, board, [(7, c, BLACK) for c in (3, 4, 5, 6)])
        before = snapshot(search, board)
        index = 7 * SIZE + 7
        self.assertEqual(search.sb[7][7], 0)
        old_level = search._direction_levels[BLACK][index][1]
        board[5][7] = BLACK
        journal = {}
        search.on_move(board, 5, 7, BLACK, journal=journal, record_history=False)
        self.assertEqual(search.sb[7][7], 0)
        self.assertNotEqual(search._direction_levels[BLACK][index][1], old_level)
        self.assertIn((id(search._direction_levels[BLACK]), index, 1), journal)
        self.assertNotIn((id(search.sb), 7, 7), journal)
        search.restore(journal)
        board[5][7] = EMPTY
        self.assertEqual(snapshot(search, board), before)

    def test_nested_journals_and_shared_journal_restore_all_state(self):
        search = Search(PatternAnalyzer())
        board = empty_board()
        play(search, board, [(7, 7, BLACK), (6, 6, WHITE), (8, 8, BLACK)])
        moves = [(6, 8, WHITE), (7, 8, BLACK), (5, 7, WHITE), (8, 7, BLACK)]
        for shared in (False, True):
            before = snapshot(search, board)
            journal = {}
            steps = []
            for r, c, player in moves:
                if not shared:
                    journal = {}
                board[r][c] = player
                search.on_move(board, r, c, player, journal=journal, record_history=False)
                steps.append((r, c, journal))
                self.assert_full_rebuild_matches(search, board)
            if shared:
                search.restore(journal)
                for r, c, _ in steps:
                    board[r][c] = EMPTY
            else:
                for r, c, journal in reversed(steps):
                    search.restore(journal)
                    board[r][c] = EMPTY
                    self.assert_full_rebuild_matches(search, board)
            self.assertEqual(snapshot(search, board), before)

    def test_rebuild_replaces_stale_cache_and_supports_next_move(self):
        search = Search(PatternAnalyzer())
        board = empty_board()
        play(search, board, [(7, 7, BLACK), (6, 6, WHITE), (8, 8, BLACK)])
        board[8][8] = EMPTY  # 模拟悔棋，旧缓存必须作废。
        for levels in search._direction_levels.values():
            for point in levels:
                point[:] = [0] * len(DIRECTIONS)
        search.rebuild_all(board)
        self.assert_full_rebuild_matches(search, board)
        self.assertFalse(any(search.gear_progress.values()))
        play(search, board, [(6, 8, BLACK)])
        self.assert_full_rebuild_matches(search, board)

    def test_independent_eval_ignores_and_preserves_cached_directions(self):
        search = Search(PatternAnalyzer())
        board = empty_board()
        play(search, board, [(7, 7, BLACK), (6, 6, WHITE)])
        before = snapshot(search, board)
        temporary = copy.deepcopy(board)
        temporary[7][8] = BLACK  # 临时棋盘没有经过 on_move，不得读取方向缓存。
        reference = Search(PatternAnalyzer())
        self.assertEqual(search._eval(temporary, 7, 9, BLACK),
                         reference._eval(temporary, 7, 9, BLACK))
        self.assertEqual(snapshot(search, board), before)
        empty_before = copy.deepcopy(temporary)
        with patch.object(search, '_direction_level', side_effect=RuntimeError('scan failed')):
            with self.assertRaisesRegex(RuntimeError, 'scan failed'):
                search._eval(temporary, 7, 9, BLACK)
        self.assertEqual(temporary, empty_before)
        self.assertEqual(snapshot(search, board), before)

    def test_ranked_and_leaf_counts_match_original_update_for_both_colors(self):
        positions = [
            [(7, 7, BLACK), (6, 6, WHITE), (5, 5, BLACK), (6, 8, WHITE),
             (5, 6, BLACK), (7, 6, WHITE), (4, 6, BLACK), (8, 8, WHITE)],
            [(7, 7, BLACK), (7, 8, WHITE), (10, 8, BLACK), (6, 9, WHITE),
             (8, 7, BLACK), (6, 7, WHITE), (9, 7, BLACK), (8, 6, WHITE),
             (10, 7, BLACK), (11, 7, WHITE), (9, 8, BLACK)],
        ]
        for moves in positions:
            for player in (BLACK, WHITE):
                outputs = []
                for cls in (Search, FullDirectionSearch):
                    search = cls(PatternAnalyzer())
                    board = empty_board()
                    play(search, board, moves)
                    before = snapshot(search, board)
                    reason, points = search.tactical_candidates(board, player)
                    if not reason:
                        points = {(r, c): w for r, c, w in search._fallback_by_count(
                            board, 3, 2, player=player, with_score=True)}
                    deep = DeepSearch(search)
                    deep.T0 = 40
                    outputs.append((deep.rank_candidates(board, points, player),
                                    deep.leaf_eval_status()))
                    self.assertEqual(snapshot(search, board), before)
                self.assertEqual(outputs[0], outputs[1])


if __name__ == '__main__':
    unittest.main()
