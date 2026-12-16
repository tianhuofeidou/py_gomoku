#!/usr/bin/env python3
"""Black-box smoke test for the public-information LLM match CLI."""
from __future__ import annotations

import json
import subprocess
import sys
from pathlib import Path


def main() -> int:
    if len(sys.argv) != 2:
        raise SystemExit("usage: llm_cli_smoke.py <gomoku-llm-cli>")
    exe = Path(sys.argv[1])
    proc = subprocess.run(
        [str(exe)],
        input="MOVE 7 7\nQUIT\n",
        text=True,
        encoding="utf-8",
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        timeout=60,
        check=False,
    )
    if proc.returncode != 0:
        raise AssertionError(f"CLI failed ({proc.returncode}): {proc.stderr}")
    rows = [json.loads(line) for line in proc.stdout.splitlines() if line.strip()]
    if len(rows) != 2:
        raise AssertionError(f"expected initial and post-move states, got {len(rows)}")
    for row in rows:
        if row.get("ok") is not True:
            raise AssertionError(f"unexpected error response: {row}")
        if set(row) != {"ok", "board", "moves", "turn", "winner", "result"}:
            raise AssertionError(f"private or unexpected fields exposed: {sorted(row)}")
        if len(row["board"]) != 15 or any(len(line) != 15 for line in row["board"]):
            raise AssertionError("board must contain 15 rows of 15 cells")
    if rows[0]["moves"] or rows[0]["turn"] != "black":
        raise AssertionError(f"unexpected initial state: {rows[0]}")
    if len(rows[1]["moves"]) != 2 or rows[1]["turn"] != "black":
        raise AssertionError(f"engine did not answer the submitted move: {rows[1]}")
    if rows[1]["moves"][0] != {"r": 7, "c": 7, "player": 1}:
        raise AssertionError(f"submitted move missing from history: {rows[1]['moves']}")
    print("LLM CLI smoke passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
