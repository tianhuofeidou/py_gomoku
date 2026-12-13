# -*- coding: utf-8 -*-
"""对局会话：把 Game 状态机 + 同步好的引擎实例包装成一次对局。

GUI（play.py）与 CLI（play_cli.py）共用：落子后同步引擎内部状态，
AI 轮次用 service.ai_move 计算并落子；人人对战可只分析当前局面而不落子。
"""
from copy import copy, deepcopy

from gomoku.game import Game, BLACK, WHITE, games
from gomoku import service


class PlaySession:
    def __init__(self, sid='local'):
        self.sid = sid
        self.game = Game(human_player=BLACK, mode='ai', ai_mode='engine')
        saved = games.get(sid)
        if saved is not None:
            self.game.history = saved.history[:]
        self.game.register(sid)
        self.engine = service.create_engine()

    def reset(self, mode='ai', human_player=BLACK, *, external_engine=None):
        history = self.game.history[:]
        self.game = Game(human_player=human_player, mode=mode,
                         engine=external_engine or 'python',
                         ai_mode='external' if external_engine else 'engine')
        self.game.history = history
        self.game.register(self.sid)
        self.engine.reset()
        self.engine._reset_opening_orientation()  # 新对局重抽方向；悔棋重建不重抽。

    def place(self, r, c, player):
        res = self.game.place(r, c, player)
        if res['ok']:
            self.engine.on_move(self.game.board(), r, c, player)
        return res

    def ai_play(self, player=None):
        game = self.game
        if game.winner is not None:
            return None
        if player is None:
            player = game.ai_player()
        if player != game.current_player():
            return None
        mv, ranked, net_used = service.ai_move(game.board(), game.moves, player, engine=self.engine)
        if mv is None:
            return None
        r, c = mv
        res = self.place(r, c, player)
        if not res['ok']:
            raise RuntimeError(res['error'])
        return (r, c), ranked, net_used

    def analyze(self, player=None):
        """分析当前行棋方并返回推荐点和候选评分，不改变棋局或落子历史。"""
        game = self.game
        if game.winner is not None:
            return None
        if player is None:
            player = game.current_player()
        if player != game.current_player():
            return None
        board = game.board()
        # 保留本局盘面、档位、开局方向及参数；辅助分析建立独立搜索树。
        engine = copy(self.engine)
        engine.search = deepcopy(self.engine.search)
        engine.deep_search = copy(self.engine.deep_search)
        engine.deep_search.search = engine.search
        engine.deep_search.clear_search_cache()
        engine.deep_search._debug_observer = None
        engine._searched_sides = self.engine._searched_sides.copy()
        result = engine.analyze_turn(board, player)
        self.analysis_leaf_status = engine.deep_search.leaf_eval_status()
        self.analysis_opening_source = engine.opening_source
        part4 = result['part4_result']
        move = part4.get('move')
        ranked = part4.get('ranked') or []
        return move, ranked, False  # 保留既有三元组接口。

    def undo(self, by='human'):
        if by == 'human':
            self.game.undo_human_move()
        elif by == 'ai':
            self.game.undo_ai_move()
        else:
            self.game.undo_last_move()
        # Game 层悔棋只回退 moves，引擎增量状态表不回退 →
        # 全盘重建，否则幽灵子残留干扰后续候选/必杀检测（漏杀根因）
        self.engine.reset(self.game.moves)
