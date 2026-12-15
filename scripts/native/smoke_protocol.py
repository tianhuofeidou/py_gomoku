#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""原生协议冒烟检查：pbrain-gomoku 与 gomoku-service。

只做外部进程黑盒冒烟，不比较棋力、不证明与 Python 实现等价：
- pbrain-gomoku：Gomocup/Piskvork 基本握手、落子、BOARD、RESTART、比赛参数与 END；
- gomoku-service：单行 UTF-8 JSON 的 reset/move/analyze/undo/rebuild/close，
  验证 analyze 不改变真实棋盘、双方实际落子走 move、响应关键字段与胜负字段。
"""
from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
from pathlib import Path

try:
    from ._common import (ROOT, configure_stdio, eprint, find_binary,
                          platform_tag)
except ImportError:
    from _common import (ROOT, configure_stdio, eprint, find_binary,
                         platform_tag)

ABOUT = 'name="QifengXiaojing", version="1.17.0", author="tianhuofeidou", country="CHN"'
STATE_NAMES = {1: '必胜', 2: '存在必胜', 0: '无', -2: '存在必败', -1: '必败'}
CHILD_STATES = {2: 'exists_win', -2: 'exists_lose', 1: 'none', 0: 'none', -1: 'none'}
RANKED_REQUIRED_KEYS = {
    'r', 'c', 'score', 'score_complete', 'state', 'state_name',
    'child_state', 'forced', 'fatal_ratio',
}


class SmokeFailure(Exception):
    pass


def _communicate(exe: Path, args: list[str], payload: str, timeout: float) -> tuple[int, str, str]:
    creationflags = getattr(subprocess, 'CREATE_NO_WINDOW', 0) if os.name == 'nt' else 0
    proc = subprocess.Popen(
        [str(exe), *args],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        creationflags=creationflags,
    )
    try:
        out_bytes, err_bytes = proc.communicate(payload.encode('utf-8'), timeout=timeout)
    except subprocess.TimeoutExpired:
        proc.kill()
        out_bytes, err_bytes = proc.communicate()
        raise SmokeFailure(
            f'进程超时({timeout}s): {exe}；stderr={err_bytes.decode("utf-8", "replace")!r}'
        )
    return (proc.returncode,
            out_bytes.decode('utf-8', 'strict'),
            err_bytes.decode('utf-8', 'replace'))


def _parse_coord(text: str) -> tuple[int, int]:
    parts = text.strip().split(',')
    if len(parts) != 2:
        raise SmokeFailure(f'协议回复不是坐标: {text!r}')
    try:
        x, y = int(parts[0]), int(parts[1])
    except ValueError as exc:
        raise SmokeFailure(f'协议回复坐标不是整数: {text!r}') from exc
    if not (0 <= x < 15 and 0 <= y < 15):
        raise SmokeFailure(f'协议坐标越界: {text!r}')
    return x, y


def check_pbrain(exe: Path, timeout: float) -> None:
    payload = (
        'START 15\r\n'
        'INFO timeout_turn 1000\r\n'
        'ABOUT\r\n'
        'BEGIN\r\n'
        'TURN 0,0\r\n'
        'BOARD\r\n7,7,1\r\n6,6,2\r\nDONE\r\n'
        'RESTART\r\n'
        'END\r\n'
    )
    code, stdout, stderr = _communicate(exe, ['--t0', '1'], payload, timeout)
    if code != 0:
        raise SmokeFailure(f'pbrain-gomoku 退出码 {code}；stderr={stderr!r}')
    if '__END__' in stdout:
        raise SmokeFailure('pbrain-gomoku 把内部 END 标记输出到了 stdout')
    lines = stdout.splitlines()
    if len(lines) != 6:
        raise SmokeFailure(f'pbrain-gomoku 回复行数应为 6，实际 {len(lines)}: {lines!r}')
    if lines[0] != 'OK':
        raise SmokeFailure(f'pbrain-gomoku START 回复异常: {lines[0]!r}')
    if lines[1] != ABOUT:
        raise SmokeFailure(f'pbrain-gomoku ABOUT 回复异常: {lines[1]!r}')
    begin = _parse_coord(lines[2])
    if begin != (7, 7):
        raise SmokeFailure(f'pbrain-gomoku 空盘 BEGIN 应为 7,7，实际 {begin}')
    turn = _parse_coord(lines[3])
    if turn in {(7, 7), (0, 0)}:
        raise SmokeFailure(f'pbrain-gomoku TURN 0,0 返回已占点: {turn}')
    board_reply = _parse_coord(lines[4])
    if board_reply in {(7, 7), (6, 6)}:
        raise SmokeFailure(f'pbrain-gomoku BOARD 返回已占点: {board_reply}')
    if lines[5] != 'OK':
        raise SmokeFailure(f'pbrain-gomoku RESTART 回复异常: {lines[5]!r}')

    comp_payload = 'START 15\nABOUT\nBEGIN\nEND\n'
    code, stdout, stderr = _communicate(exe, ['--competition', '--t0', '1'], comp_payload, timeout)
    if code != 0:
        raise SmokeFailure(f'pbrain-gomoku --competition 退出码 {code}；stderr={stderr!r}')
    comp_lines = stdout.splitlines()
    if len(comp_lines) != 3:
        raise SmokeFailure(f'pbrain-gomoku 比赛模式回复行数应为 3，实际 {len(comp_lines)}: {comp_lines!r}')
    if comp_lines[0] != 'OK' or comp_lines[1] != ABOUT:
        raise SmokeFailure(f'pbrain-gomoku 比赛模式握手异常: {comp_lines[:2]!r}')
    _parse_coord(comp_lines[2])
    print('[smoke] pbrain-gomoku 通过')


def _request_line(obj: dict) -> str:
    return json.dumps(obj, ensure_ascii=False, separators=(',', ':')) + '\n'


def _ensure(condition: bool, message: str) -> None:
    if not condition:
        raise SmokeFailure(message)


def _check_int_int(value, name: str) -> int:
    _ensure(type(value) is int, f'{name} 必须是整数，实际 {value!r}')
    return value


def _validate_moves(moves, label: str) -> list[tuple[int, int, int]]:
    _ensure(isinstance(moves, list), f'{label}.moves 必须是数组，实际 {type(moves).__name__}')
    out = []
    occupied = set()
    for index, item in enumerate(moves):
        _ensure(isinstance(item, dict), f'{label}.moves[{index}] 必须是对象')
        for key in ('r', 'c', 'player'):
            _ensure(key in item, f'{label}.moves[{index}] 缺少字段 {key}')
        r = _check_int_int(item['r'], f'{label}.moves[{index}].r')
        c = _check_int_int(item['c'], f'{label}.moves[{index}].c')
        p = _check_int_int(item['player'], f'{label}.moves[{index}].player')
        _ensure(0 <= r < 15 and 0 <= c < 15, f'{label}.moves[{index}] 坐标越界: {(r, c)}')
        _ensure(p in (1, 2), f'{label}.moves[{index}] player 非法: {p}')
        _ensure((r, c) not in occupied, f'{label}.moves[{index}] 重复落点: {(r, c)}')
        occupied.add((r, c))
        out.append((r, c, p))
    return out


def _validate_ranked(ranked, label: str) -> None:
    _ensure(isinstance(ranked, list), f'{label}.ranked 必须是数组')
    for index, row in enumerate(ranked):
        _ensure(isinstance(row, dict), f'{label}.ranked[{index}] 必须是对象')
        missing = sorted(RANKED_REQUIRED_KEYS - set(row.keys()))
        _ensure(not missing, f'{label}.ranked[{index}] 缺少字段: {missing}')
        r = _check_int_int(row['r'], f'{label}.ranked[{index}].r')
        c = _check_int_int(row['c'], f'{label}.ranked[{index}].c')
        _ensure(0 <= r < 15 and 0 <= c < 15, f'{label}.ranked[{index}] 坐标越界: {(r, c)}')
        state = _check_int_int(row['state'], f'{label}.ranked[{index}].state')
        _ensure(state in STATE_NAMES, f'{label}.ranked[{index}] 五态值非法: {state}')
        _ensure(row['state_name'] == STATE_NAMES[state],
                f'{label}.ranked[{index}] state_name 与 state 不一致: {row["state_name"]!r} vs {state}')
        _ensure(row['child_state'] == CHILD_STATES[state],
                f'{label}.ranked[{index}] child_state 与 state 不一致: {row["child_state"]!r} vs {state}')
        forced = row['forced']
        _ensure(forced in (-1, 0, 1) and type(forced) is int,
                f'{label}.ranked[{index}] forced 非法: {forced!r}')
        expected_forced = state if state in (-1, 1) else 0
        _ensure(forced == expected_forced,
                f'{label}.ranked[{index}] forced 与 state 不一致: {forced} vs {state}')
        _ensure(isinstance(row['score_complete'], bool),
                f'{label}.ranked[{index}] score_complete 必须是布尔值')


def _validate_leaf_stats(stats, label: str) -> None:
    _ensure(isinstance(stats, dict), f'{label}.leaf_eval_stats 必须是对象')
    for key in ('heuristic', 'total'):
        _ensure(key in stats, f'{label}.leaf_eval_stats 缺少字段 {key}')
        value = _check_int_int(stats[key], f'{label}.leaf_eval_stats.{key}')
        _ensure(value >= 0, f'{label}.leaf_eval_stats.{key} 不能为负: {value}')
    _ensure(stats['heuristic'] <= stats['total'],
            f'{label}.leaf_eval_stats heuristic 大于 total: {stats}')
    reason = stats.get('reason')
    _ensure(reason is None or isinstance(reason, str), f'{label}.leaf_eval_stats.reason 类型非法')
    mode = stats.get('mode')
    _ensure(mode is None or (isinstance(mode, str) and mode in ('heuristic', 'not_triggered')),
            f'{label}.leaf_eval_stats.mode 非法: {mode!r}')


def _validate_analyze_response(resp: dict, label: str) -> dict:
    for key in ('ok', 'move', 'ranked', 'leaf_eval_stats', 'opening_source',
                'winner', 'moves'):
        _ensure(key in resp, f'{label} 响应缺少字段 {key}: {resp}')
    _ensure(resp.get('ok') is True, f'{label} 响应 ok 非 true: {resp}')
    move = resp['move']
    _ensure(isinstance(move, dict), f'{label}.move 必须是对象，实际 {move!r}')
    for key in ('r', 'c'):
        _ensure(key in move, f'{label}.move 缺少字段 {key}')
    r = _check_int_int(move['r'], f'{label}.move.r')
    c = _check_int_int(move['c'], f'{label}.move.c')
    _ensure(0 <= r < 15 and 0 <= c < 15, f'{label}.move 坐标越界: {(r, c)}')
    _validate_ranked(resp['ranked'], label)
    _validate_leaf_stats(resp['leaf_eval_stats'], label)
    source = resp['opening_source']
    _ensure(source is None or isinstance(source, str),
            f'{label}.opening_source 类型非法: {source!r}')
    winner = resp['winner']
    _ensure(winner is None or (type(winner) is int and winner in (0, 1, 2)),
            f'{label}.winner 非法: {winner!r}')
    _validate_moves(resp['moves'], label)
    return resp


def _check_resp_ok(resp: dict, label: str) -> dict:
    _ensure(isinstance(resp, dict), f'{label} 响应不是 JSON 对象: {resp!r}')
    _ensure(resp.get('ok') is True, f'{label} 失败: {resp}')
    return resp


def check_service(exe: Path, timeout: float) -> None:
    requests = [
        {'op': 'reset', 'session': 'smoke-1'},
        {'op': 'analyze', 'session': 'smoke-1', 'player': 1},
        {'op': 'move', 'session': 'smoke-1', 'player': 1, 'r': 7, 'c': 7},
        {'op': 'analyze', 'session': 'smoke-1', 'player': 2},
        {'op': 'undo', 'session': 'smoke-1'},
        {'op': 'rebuild', 'session': 'smoke-1', 'moves': [
            {'r': 7, 'c': 7, 'player': 1},
            {'r': 8, 'c': 8, 'player': 2},
        ]},
        {'op': 'analyze', 'session': 'smoke-1', 'player': 1},
        {'op': 'reset', 'session': 'smoke-2'},
    ]
    # 第二会话：黑方在 (7,3)..(7,7) 连成五，验证 winner 字段。
    winner_moves = []
    for col in range(3, 8):
        winner_moves.append({'op': 'move', 'session': 'smoke-2', 'player': 1, 'r': 7, 'c': col})
        if col < 7:
            winner_moves.append({'op': 'move', 'session': 'smoke-2', 'player': 2, 'r': 8, 'c': col})
    requests.extend(winner_moves)
    requests.append({'op': 'close', 'session': 'smoke-2'})
    requests.append({'op': 'close', 'session': 'smoke-1'})

    payload = ''.join(_request_line(item) for item in requests)
    code, stdout, stderr = _communicate(exe, [], payload, timeout)
    if code != 0:
        raise SmokeFailure(f'gomoku-service 退出码 {code}；stderr={stderr!r}')
    lines = [line for line in stdout.splitlines() if line.strip()]
    if len(lines) != len(requests):
        raise SmokeFailure(
            f'gomoku-service 响应行数应为 {len(requests)}，实际 {len(lines)}；'
            f'stderr={stderr!r}; stdout={stdout!r}'
        )
    responses = []
    for index, line in enumerate(lines):
        try:
            obj = json.loads(line)
        except json.JSONDecodeError as exc:
            raise SmokeFailure(f'gomoku-service 第 {index + 1} 行不是合法 JSON: {line!r}') from exc
        _ensure(isinstance(obj, dict), f'gomoku-service 第 {index + 1} 行不是 JSON 对象')
        responses.append(obj)

    idx = 0
    reset_resp = _check_resp_ok(responses[idx], 'reset'); idx += 1
    _ensure('moves' in reset_resp, f'reset 响应缺少 moves 字段: {reset_resp}')
    _ensure(_validate_moves(reset_resp['moves'], 'reset') == [], 'reset 后 moves 应为空')

    analyze_empty = _validate_analyze_response(responses[idx], 'analyze(empty)'); idx += 1
    _ensure(_validate_moves(analyze_empty['moves'], 'analyze(empty)') == [],
            'analyze(empty) 不应改变真实棋盘')
    if analyze_empty.get('winner') is not None:
        raise SmokeFailure(f'空盘 analyze winner 应为 null: {analyze_empty["winner"]!r}')

    move_resp = _check_resp_ok(responses[idx], 'move(black 7,7)'); idx += 1
    _ensure('moves' in move_resp, f'move 响应缺少 moves 字段: {move_resp}')
    moves_after = _validate_moves(move_resp['moves'], 'move(black 7,7)')
    _ensure(moves_after == [(7, 7, 1)], f'move 后 moves 异常: {moves_after}')

    analyze_after = _validate_analyze_response(responses[idx], 'analyze(after move)'); idx += 1
    _ensure(_validate_moves(analyze_after['moves'], 'analyze(after move)') == [(7, 7, 1)],
            'analyze 不应改变真实棋盘或着法历史')
    _ensure((analyze_after['move']['r'], analyze_after['move']['c']) != (7, 7),
            'analyze 推荐了已占据点 (7,7)')

    undo_resp = _check_resp_ok(responses[idx], 'undo'); idx += 1
    _ensure('moves' in undo_resp, f'undo 响应缺少 moves 字段: {undo_resp}')
    _ensure(_validate_moves(undo_resp['moves'], 'undo') == [], 'undo 后 moves 应为空')

    rebuild_moves = [
        {'r': 7, 'c': 7, 'player': 1},
        {'r': 8, 'c': 8, 'player': 2},
    ]
    rebuild_resp = _check_resp_ok(responses[idx], 'rebuild'); idx += 1
    _ensure('moves' in rebuild_resp, f'rebuild 响应缺少 moves 字段: {rebuild_resp}')
    got = _validate_moves(rebuild_resp['moves'], 'rebuild')
    _ensure(got == [(7, 7, 1), (8, 8, 2)], f'rebuild 后 moves 异常: {got}')

    analyze_rebuilt = _validate_analyze_response(responses[idx], 'analyze(rebuilt)'); idx += 1
    _ensure(_validate_moves(analyze_rebuilt['moves'], 'analyze(rebuilt)') == [(7, 7, 1), (8, 8, 2)],
            'rebuild 后 analyze 不应改变真实棋盘')
    _ensure((analyze_rebuilt['move']['r'], analyze_rebuilt['move']['c']) not in {(7, 7), (8, 8)},
            'rebuild 后 analyze 推荐了已占据点')

    _check_resp_ok(responses[idx], 'reset(smoke-2)'); idx += 1

    last_move_resp = None
    for step, req in enumerate(winner_moves):
        resp = _check_resp_ok(responses[idx], f'winner move {step + 1}'); idx += 1
        if req['player'] == 1 and req['c'] == 7:
            last_move_resp = resp
    _ensure(last_move_resp is not None, '内部测试序列缺少黑方成五落子')
    _ensure(last_move_resp.get('winner') == 1,
            f'成五落子后 winner 应为 1，实际: {last_move_resp.get("winner")!r}')

    _check_resp_ok(responses[idx], 'close(smoke-2)'); idx += 1
    _check_resp_ok(responses[idx], 'close(smoke-1)'); idx += 1
    print('[smoke] gomoku-service 通过')


def main(argv=None) -> int:
    configure_stdio()
    parser = argparse.ArgumentParser(description='原生协议与 JSON 服务冒烟检查')
    parser.add_argument('--build-dir', default=None, help='构建目录，自动查找两个可执行文件')
    parser.add_argument('--pbrain', default=None, help='pbrain-gomoku 路径')
    parser.add_argument('--service', default=None, help='gomoku-service 路径')
    parser.add_argument('--mode', choices=('all', 'pbrain', 'service'), default='all')
    parser.add_argument('--timeout', type=float, default=60.0, help='单次进程超时秒数，默认 60')
    args = parser.parse_args(argv)

    root = ROOT
    build_dir = None
    if args.build_dir:
        build_dir = Path(args.build_dir)
        if not build_dir.is_absolute():
            build_dir = Path.cwd() / build_dir
        build_dir = build_dir.resolve()

    def resolve(explicit, stem):
        if explicit:
            path = Path(explicit)
            if not path.is_absolute():
                path = Path.cwd() / path
            if not path.is_file():
                raise FileNotFoundError(f'{stem} 不存在: {path}')
            return path.resolve()
        if build_dir is not None:
            found = find_binary(build_dir, stem, 'Release') or find_binary(build_dir, stem)
            if found is None:
                raise FileNotFoundError(f'在构建目录未找到 {stem}: {build_dir}')
            return found.resolve()
        raise ValueError(f'请提供 --{stem.split("-")[0]} 或 --build-dir')

    try:
        if args.mode in ('all', 'pbrain'):
            pbrain = resolve(args.pbrain, 'pbrain-gomoku')
            check_pbrain(pbrain, args.timeout)
        if args.mode in ('all', 'service'):
            service = resolve(args.service, 'gomoku-service')
            check_service(service, args.timeout)
    except (SmokeFailure, FileNotFoundError, ValueError) as exc:
        eprint(f'[smoke] 失败: {exc}')
        return 1
    except OSError as exc:
        eprint(f'[smoke] 无法启动进程: {exc}')
        return 1
    print(f'[smoke] 全部通过（平台 {platform_tag()}）')
    return 0


if __name__ == '__main__':
    sys.exit(main())
