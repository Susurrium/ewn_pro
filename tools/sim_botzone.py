#!/usr/bin/env python3
"""
End-to-end Botzone EinStein Judge simulator for verifying dist/botzone_submit.cpp (V2).
Verifies BOTH:
  1. Keep-Running full multi-turn games (default Botzone V2 mode with >>>BOTZONE_REQUEST_KEEP_RUNNING<<<)
  2. Single-turn JSON mode (--single-turn)
  3. Zero illegal layouts, zero illegal moves, zero timeouts, and smooth fallback when data/ is absent.
"""

import argparse
import itertools
import json
import os
import random
import subprocess
import sys
import time
from pathlib import Path

RED_REGION = [[0, 0], [0, 1], [0, 2], [1, 0], [1, 1], [2, 0]]
BLUE_REGION = [[4, 4], [4, 3], [4, 2], [3, 4], [3, 3], [2, 4]]
ALL_PERMS = list(itertools.permutations([1, 2, 3, 4, 5, 6]))
KR_MARKER = ">>>BOTZONE_REQUEST_KEEP_RUNNING<<<"


def decode_code(code: int):
    if not isinstance(code, int) or code < 0 or code >= 720:
        raise ValueError(f"Invalid code: {code}")
    return list(ALL_PERMS[code])


def encode_layout(layout):
    if not isinstance(layout, list) or len(layout) != 6 or sorted(layout) != [1, 2, 3, 4, 5, 6]:
        raise ValueError(f"Invalid layout: {layout}")
    return ALL_PERMS.index(tuple(layout))


def movable_numbers(board, color: int, dice: int):
    alive = set()
    for r in range(5):
        for c in range(5):
            v = board[r][c]
            if color == 0 and v > 0:
                alive.add(v)
            elif color == 1 and v < 0:
                alive.add(-v)
    if dice in alive:
        return {dice}
    res = set()
    lowers = [p for p in alive if p < dice]
    highers = [p for p in alive if p > dice]
    if lowers:
        res.add(max(lowers))
    if highers:
        res.add(min(highers))
    return res


def validate_and_apply_move(board, color: int, dice: int, resp: dict):
    for k in ("x0", "y0", "x1", "y1"):
        if k not in resp or not isinstance(resp[k], int):
            raise ValueError(f"Missing or non-int '{k}' in response: {resp}")
    x0, y0, x1, y1 = resp["x0"], resp["y0"], resp["x1"], resp["y1"]
    if not (0 <= x0 < 5 and 0 <= y0 < 5 and 0 <= x1 < 5 and 0 <= y1 < 5):
        raise ValueError(f"Out-of-bounds move: {resp}")
    cell = board[x0][y0]
    if color == 0 and cell <= 0:
        raise ValueError(f"Red tried to move non-red cell {cell} at ({x0},{y0})")
    if color == 1 and cell >= 0:
        raise ValueError(f"Blue tried to move non-blue cell {cell} at ({x0},{y0})")
    num = cell if color == 0 else -cell
    allowed = movable_numbers(board, color, dice)
    if num not in allowed:
        raise ValueError(f"Piece {num} not in allowed {allowed} for dice {dice}")
    dx, dy = x1 - x0, y1 - y0
    if color == 0:
        if (dx, dy) not in ((0, 1), (1, 0), (1, 1)):
            raise ValueError(f"Illegal Red direction ({dx},{dy})")
    else:
        if (dx, dy) not in ((0, -1), (-1, 0), (-1, -1)):
            raise ValueError(f"Illegal Blue direction ({dx},{dy})")
    board[x0][y0] = 0
    board[x1][y1] = cell
    return x0, y0, x1, y1


def check_winner(board):
    if board[4][4] > 0:
        return 0
    if board[0][0] < 0:
        return 1
    has_red = any(board[r][c] > 0 for r in range(5) for c in range(5))
    has_blue = any(board[r][c] < 0 for r in range(5) for c in range(5))
    if not has_blue:
        return 0
    if not has_red:
        return 1
    return -1


def random_legal_move(board, color: int, dice: int, rng: random.Random):
    allowed = movable_numbers(board, color, dice)
    dirs = [(0, 1), (1, 0), (1, 1)] if color == 0 else [(0, -1), (-1, 0), (-1, -1)]
    cands = []
    for r in range(5):
        for c in range(5):
            v = board[r][c]
            if (color == 0 and v in allowed) or (color == 1 and -v in allowed):
                for dr, dc in dirs:
                    nr, nc = r + dr, c + dc
                    if 0 <= nr < 5 and 0 <= nc < 5:
                        cands.append({"x0": r, "y0": c, "x1": nr, "y1": nc})
    return rng.choice(cands)


def simulate_game(
    bot_exe: Path,
    seed: int,
    bot_sides: set[int],
    time_limit_s: float,
    keep_running: bool,
    cwd: Path,
):
    rng = random.Random(seed)
    reqs = [[], []]
    resps = [[], []]
    procs = [None, None]
    max_turn_ms = 0.0
    total_bot_turns = 0
    strict_over_limit_turns = 0

    def query_bot(color: int, req: dict, limit_s: float, is_first: bool):
        nonlocal max_turn_ms, total_bot_turns, strict_over_limit_turns
        reqs[color].append(req)
        if not keep_running:
            payload = {
                "requests": reqs[color],
                "responses": resps[color],
                "time_limit": limit_s,
                "memory_limit": 256,
            }
            line = json.dumps(payload, separators=(",", ":")) + "\n"
            t0 = time.perf_counter()
            proc = subprocess.run(
                [str(bot_exe), "--single-turn"],
                input=line,
                capture_output=True,
                text=True,
                cwd=str(cwd),
                timeout=5.0,
            )
            ms = (time.perf_counter() - t0) * 1000.0
            if proc.returncode != 0:
                raise RuntimeError(f"Bot exited {proc.returncode}: {proc.stderr}")
            out_line = proc.stdout.strip().splitlines()[0]
            out = json.loads(out_line)
        else:
            if procs[color] is None:
                procs[color] = subprocess.Popen(
                    [str(bot_exe)],
                    stdin=subprocess.PIPE,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE,
                    cwd=str(cwd),
                    text=True,
                    bufsize=1,
                )
            p = procs[color]
            if is_first:
                payload = {
                    "requests": reqs[color],
                    "responses": resps[color],
                    "time_limit": limit_s,
                    "memory_limit": 256,
                }
            else:
                payload = dict(req)
                payload["time_limit"] = limit_s
            line = json.dumps(payload, separators=(",", ":")) + "\n"
            t0 = time.perf_counter()
            p.stdin.write(line)
            p.stdin.flush()
            out_line = p.stdout.readline().strip()
            marker = p.stdout.readline().strip()
            ms = (time.perf_counter() - t0) * 1000.0
            if marker != KR_MARKER:
                raise RuntimeError(f"Expected Keep-Running marker, got: {marker!r}")
            out = json.loads(out_line)

        max_turn_ms = max(max_turn_ms, ms)
        total_bot_turns += 1
        if not is_first:
            if ms > limit_s * 1000.0:
                strict_over_limit_turns += 1
            if ms > limit_s * 1000.0 + 150.0:
                raise TimeoutError(f"Bot turn took {ms:.1f} ms > limit {limit_s*1000:.0f} ms")
        return out["response"]

    try:
        codes = [0, 0]
        layouts = [[], []]
        for color in (0, 1):
            region = RED_REGION if color == 0 else BLUE_REGION
            req = {"phase": "layout", "color": color, "region": region}
            if color in bot_sides:
                r = query_bot(color, req, 2.0, is_first=True)
                if "code" in r:
                    codes[color] = r["code"]
                    layouts[color] = decode_code(codes[color])
                elif "layout" in r:
                    layouts[color] = r["layout"]
                    codes[color] = encode_layout(layouts[color])
                else:
                    raise ValueError(f"Invalid layout response: {r}")
                resps[color].append(r)
            else:
                reqs[color].append(req)
                codes[color] = rng.randrange(720)
                layouts[color] = decode_code(codes[color])
                resps[color].append({"code": codes[color]})

        board = [[0] * 5 for _ in range(5)]
        for i, (r, c) in enumerate(RED_REGION):
            board[r][c] = layouts[0][i]
        for i, (r, c) in enumerate(BLUE_REGION):
            board[r][c] = -layouts[1][i]

        stm = 0
        last_move = (-1, -1, -1, -1)
        plies = 0
        while check_winner(board) < 0 and plies < 200:
            dice = rng.randint(1, 6)
            req = {
                "phase": "move",
                "color": stm,
                "dice": dice,
                "red_code": codes[0],
                "blue_code": codes[1],
                "opp_code": codes[1 - stm],
                "lastx0": last_move[0],
                "lasty0": last_move[1],
                "lastx1": last_move[2],
                "lasty1": last_move[3],
                "board": [row[:] for row in board],
            }
            if stm in bot_sides:
                move_resp = query_bot(stm, req, time_limit_s, is_first=False)
            else:
                reqs[stm].append(req)
                move_resp = random_legal_move(board, stm, dice, rng)

            last_move = validate_and_apply_move(board, stm, dice, move_resp)
            resps[stm].append(move_resp)
            stm ^= 1
            plies += 1

        winner = check_winner(board)
        assert winner in (0, 1), "Game did not terminate cleanly"
        return winner, plies, total_bot_turns, max_turn_ms, strict_over_limit_turns
    finally:
        for p in procs:
            if p is not None:
                try:
                    p.stdin.close()
                except Exception:
                    pass
                try:
                    p.wait(timeout=3.0)
                except Exception:
                    p.kill()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--src", default="dist/botzone_submit.cpp")
    parser.add_argument("--games", type=int, default=6)
    parser.add_argument("--time-limit", type=float, default=0.3)
    parser.add_argument("--compiler", default="g++")
    args = parser.parse_args()

    src_cpp = Path(args.src).resolve()
    exe_path = src_cpp.with_suffix(".sim.exe" if os.name == "nt" else ".sim.out")
    cmd = [
        args.compiler, "-O3", "-std=c++17", "-D_BOTZONE_ONLINE",
        "-Wall", "-Wextra", "-Wpedantic", "-Werror",
        str(src_cpp), "-o", str(exe_path),
    ]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        print(proc.stderr, file=sys.stderr)
        sys.exit(1)

    cwd_with_data = src_cpp.parent.parent  # ewn_pro (has data/tb_k4.bin if present)
    cwd_no_data = src_cpp.parent           # dist/ (no data/ -> tests graceful fallback!)

    try:
        for label, kr, cwd in (
            ("Keep-Running (with data/ if present)", True, cwd_with_data),
            ("Keep-Running (zero-asset fallback)", True, cwd_no_data),
            ("Single-Turn JSON", False, cwd_no_data),
        ):
            bot_wins = 0
            total_turns = 0
            strict_over = 0
            global_max_ms = 0.0
            n_self = max(1, args.games // 3)
            n_rand = max(2, args.games - n_self)
            for g in range(n_self):
                w, plies, turns, max_ms, over_n = simulate_game(
                    exe_path, 1000 + g, {0, 1}, args.time_limit, kr, cwd
                )
                total_turns += turns
                strict_over += over_n
                global_max_ms = max(global_max_ms, max_ms)
            for g in range(n_rand):
                bot_side = g % 2
                w, plies, turns, max_ms, over_n = simulate_game(
                    exe_path, 2000 + g, {bot_side}, args.time_limit, kr, cwd
                )
                total_turns += turns
                strict_over += over_n
                global_max_ms = max(global_max_ms, max_ms)
                if w == bot_side:
                    bot_wins += 1
            print(
                f"[sim_botzone] {label}: PASSED! "
                f"0 illegal layouts/moves, strict_over_limit={strict_over}/{total_turns} turns "
                f"(max_turn={global_max_ms:.1f}ms, limit={args.time_limit*1000:.0f}ms), "
                f"vs Random {bot_wins}/{n_rand}."
            )
    finally:
        if exe_path.exists():
            exe_path.unlink()


if __name__ == "__main__":
    main()
