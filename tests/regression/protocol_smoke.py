"""External Gomocup protocol smoke test for the C++ pbrain-gomoku executable.

Usage:
    python -B -X utf8 tests/regression/protocol_smoke.py <pbrain-gomoku(.exe)>
"""
from __future__ import annotations

import subprocess
import sys
from pathlib import Path

ABOUT = 'name="QifengXiaojing", version="1.17.0", author="tianhuofeidou", country="CHN"'


def parse_coord(line: str) -> tuple[int, int]:
    parts = line.strip().split(",")
    if len(parts) != 2:
        raise AssertionError(f"not a coordinate reply: {line!r}")
    x = int(parts[0])
    y = int(parts[1])
    if not (0 <= x < 15 and 0 <= y < 15):
        raise AssertionError(f"coordinate out of range: {line!r}")
    return x, y


def run(exe: Path, args: list[str], payload: str) -> list[str]:
    proc = subprocess.run(
        [str(exe), *args],
        input=payload.encode("utf-8"),
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        timeout=60,
        check=False,
    )
    if proc.returncode != 0:
        raise AssertionError(
            f"executable exited {proc.returncode}; stderr={proc.stderr.decode('utf-8', 'replace')!r}"
        )
    stdout = proc.stdout.decode("utf-8", "strict")
    if "__END__" in stdout:
        raise AssertionError("internal END marker leaked to stdout")
    return stdout.splitlines()


def main() -> int:
    if len(sys.argv) != 2:
        raise SystemExit("usage: protocol_smoke.py <pbrain-gomoku.exe>")
    exe = Path(sys.argv[1])
    if not exe.is_file():
        raise SystemExit(f"missing executable: {exe}")

    default_lines = run(
        exe,
        ["--t0", "1"],
        "START 15\r\n"
        "INFO timeout_turn 1000\r\n"
        "ABOUT\r\n"
        "BEGIN\r\n"
        "TURN 0,0\r\n"
        "BOARD\r\n7,7,1\r\n6,6,2\r\nDONE\r\n"
        "RESTART\r\n"
        "END\r\n",
    )
    if len(default_lines) != 6:
        raise AssertionError(f"unexpected reply line count {len(default_lines)}: {default_lines!r}")
    if default_lines[0] != "OK":
        raise AssertionError(f"START reply mismatch: {default_lines[0]!r}")
    if default_lines[1] != ABOUT:
        raise AssertionError(f"ABOUT reply mismatch: {default_lines[1]!r}")
    begin = parse_coord(default_lines[2])
    if begin != (7, 7):
        raise AssertionError(f"empty-board BEGIN must return 7,7: got {begin}")
    turn = parse_coord(default_lines[3])
    if turn in {(7, 7), (0, 0)}:
        raise AssertionError(f"TURN 0,0 returned occupied or input point: {turn}")
    board_reply = parse_coord(default_lines[4])
    if board_reply in {(7, 7), (6, 6)}:
        raise AssertionError(f"BOARD returned occupied point: {board_reply}")
    if default_lines[5] != "OK":
        raise AssertionError(f"RESTART reply mismatch: {default_lines[5]!r}")

    competition_lines = run(
        exe,
        ["--competition", "--t0", "1"],
        "START 15\nABOUT\nBEGIN\nEND\n",
    )
    if len(competition_lines) != 3:
        raise AssertionError(
            f"unexpected competition reply line count {len(competition_lines)}: {competition_lines!r}"
        )
    if competition_lines[0] != "OK" or competition_lines[1] != ABOUT:
        raise AssertionError(f"competition handshake mismatch: {competition_lines[:2]!r}")
    parse_coord(competition_lines[2])

    print("protocol smoke passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
