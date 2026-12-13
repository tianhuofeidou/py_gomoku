"""桌面人机对局使用的本地 Gomocup 引擎连接。"""
from pathlib import Path
import subprocess
import threading

from gomoku.game import SIZE
from gomoku.tools.match import Engine


TURN_MS = 30000


def discover_opponents(app_dir):
    """源码和项目内的试用 EXE 共用项目引擎目录。"""
    app_dir = Path(app_dir).resolve()
    for directory in (app_dir, *app_dir.parents):
        library = directory / 'storages' / 'engines'
        if library.is_dir():
            opponents = {}
            for path in sorted(library.rglob('pbrain-*.exe')):
                if path.is_file():
                    name = ' / '.join(path.parent.relative_to(library).parts) or path.stem
                    if name in opponents:
                        name += f' · {path.stem}'
                    opponents[name] = path
            return opponents
    return {}


class ExternalOpponent:
    """一局一个子进程，重连时由真实棋谱恢复外部棋盘。"""

    def __init__(self, name, path):
        self.name = name
        self.path = Path(path).resolve()
        self._engine = None
        self._closed = False
        self._lock = threading.Lock()

    def request_move(self, moves, player):
        with self._lock:
            if self._closed:
                raise RuntimeError('对手连接已关闭')
            first = self._engine is None
            if first:
                self._engine = Engine(self.name, [str(self.path)], timeout_turn=TURN_MS,
                                      cwd=self.path.parent,
                                      creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
            engine = self._engine
        try:
            if first and not engine.start_game(SIZE, TURN_MS, game_type=0):
                raise RuntimeError('启动握手失败：' + engine.last_reply)
            if not moves:
                row, col, ms = engine.ask_move('BEGIN')
            elif first and len(moves) > 1:
                payload = [(m['c'], m['r'], 1 if m['player'] == player else 2) for m in moves]
                row, col, ms = engine.ask_move('BOARD', payload)
            else:
                last = moves[-1]
                row, col, ms = engine.ask_move('TURN %d,%d' % (last['c'], last['r']))
            if row is None or col is None:
                raise RuntimeError('没有收到合法坐标：' + engine.last_reply)
            return row, col, ms / 1000.0
        except (OSError, ValueError, RuntimeError, TimeoutError):
            self.disconnect(force=True)
            raise

    def disconnect(self, *, force=False):
        """悔棋和失败后断开，下一次请求从实际棋谱重建。"""
        with self._lock:
            self._disconnect(force)

    def close(self, *, force=False):
        with self._lock:
            self._closed = True
            self._disconnect(force)

    def _disconnect(self, force):
        if self._engine is not None:
            self._engine.close(force=force)
            self._engine = None
