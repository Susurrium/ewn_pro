#!/usr/bin/env python3
"""
Phase 0/1/3/4 Unified Cross-Bot Paired CRN Head-to-Head Benchmark (tools/bench_h2h_crn.py).

Supports any Botzone-compatible executables (including third-party open-source C++ bots),
automatically supporting both single-turn JSON mode and Keep-Running mode
(`>>>BOTZONE_REQUEST_KEEP_RUNNING<<<`).

Paired Common Random Numbers (CRN):
  For each pair p, generates a deterministic dice sequence dice[0..255]:
    - Game 0: Bot A plays Red (0), Bot B plays Blue (1)
    - Game 1: Bot B plays Red (0), Bot A plays Blue (1) with the EXACT SAME dice sequence.

Outputs a reproducible JSON report matching Design2.md Section 8.2 schema.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import datetime
import itertools
import json
import math
import os
import platform
import random
import shlex
import statistics
import subprocess
import sys
import time
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

RED_REGION = [[0, 0], [0, 1], [0, 2], [1, 0], [1, 1], [2, 0]]
BLUE_REGION = [[4, 4], [4, 3], [4, 2], [3, 4], [3, 3], [2, 4]]
ALL_PERMS = list(itertools.permutations([1, 2, 3, 4, 5, 6]))
KEEP_RUNNING_MARKER = ">>>BOTZONE_REQUEST_KEEP_RUNNING<<<"


def wilson_ci(wins: int, total: int, z: float = 1.959963984540054) -> Tuple[float, float]:
    if total <= 0:
        return (0.0, 1.0)
    p = wins / total
    den = 1.0 + z * z / total
    mid = (p + z * z / (2.0 * total)) / den
    half = z * math.sqrt(p * (1.0 - p) / total + z * z / (4.0 * total * total)) / den
    return (max(0.0, mid - half), min(1.0, mid + half))


def percentile(xs: List[float], q: float) -> float:
    if not xs:
        return 0.0
    ys = sorted(xs)
    k = (len(ys) - 1) * q
    lo = math.floor(k)
    hi = math.ceil(k)
    if lo == hi:
        return float(ys[lo])
    return float(ys[lo] + (ys[hi] - ys[lo]) * (k - lo))


def decode_code(code: int) -> List[int]:
    if not isinstance(code, int) or code < 0 or code >= 720:
        raise ValueError(f"Invalid layout code: {code}")
    return list(ALL_PERMS[code])


def encode_layout(layout: List[int]) -> int:
    if not isinstance(layout, list) or len(layout) != 6 or sorted(layout) != [1, 2, 3, 4, 5, 6]:
        raise ValueError(f"Invalid layout array: {layout}")
    return ALL_PERMS.index(tuple(layout))


def movable_numbers(board: List[List[int]], color: int, dice: int) -> set[int]:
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


def validate_and_apply_move(board: List[List[int]], color: int, dice: int, resp: Dict[str, Any]) -> Tuple[int, int, int, int]:
    for k in ("x0", "y0", "x1", "y1"):
        if k not in resp or not isinstance(resp[k], int):
            raise ValueError(f"Missing or non-int '{k}' in move response: {resp}")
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


def check_winner(board: List[List[int]]) -> int:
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


class BotRunner:
    """Manages one bot instance for a single game, supporting both single-turn and Keep-Running."""

    def __init__(
        self,
        exe_path: str,
        extra_args: List[str],
        cwd: str,
        mode: str = "auto",
        timeout_margin_s: float = 2.0,
    ):
        self.cmd = [exe_path] + extra_args
        self.cwd = cwd
        self.mode = mode  # "auto", "single", "keep_running"
        self.timeout_margin_s = timeout_margin_s
        self.proc: Optional[subprocess.Popen] = None
        self.is_keep_running: Optional[bool] = (
            True if mode == "keep_running" else (False if mode == "single" else None)
        )
        self.reqs: List[Dict[str, Any]] = []
        self.resps: List[Dict[str, Any]] = []
        self.turn_times_ms: List[float] = []
        self.layout_time_ms: float = 0.0

    def _spawn(self) -> subprocess.Popen:
        return subprocess.Popen(
            self.cmd,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            cwd=self.cwd,
            text=True,
            encoding="utf-8",
            errors="replace",
            bufsize=1,
        )

    def query(self, req: Dict[str, Any], time_limit_s: float, is_layout: bool = False) -> Dict[str, Any]:
        self.reqs.append(req)
        hard_timeout = max(3.0, time_limit_s + self.timeout_margin_s)

        if self.is_keep_running is False:
            payload = {
                "requests": self.reqs,
                "responses": self.resps,
                "time_limit": time_limit_s,
                "memory_limit": 256,
            }
            line = json.dumps(payload, separators=(",", ":")) + "\n"
            t0 = time.perf_counter()
            proc = subprocess.run(
                self.cmd,
                input=line,
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                cwd=self.cwd,
                timeout=hard_timeout,
            )
            elapsed_ms = (time.perf_counter() - t0) * 1000.0
            if proc.returncode != 0:
                raise RuntimeError(f"Bot {self.cmd[0]} exited {proc.returncode}: {proc.stderr[:400]}")
            lines = [ln.strip() for ln in proc.stdout.splitlines() if ln.strip()]
            if not lines:
                raise RuntimeError(f"Bot {self.cmd[0]} produced empty output")
            out = json.loads(lines[0])
        else:
            # First turn (auto or keep_running) or subsequent keep-running turn
            if self.proc is None:
                self.proc = self._spawn()
                payload = {
                    "requests": self.reqs,
                    "responses": self.resps,
                    "time_limit": time_limit_s,
                    "memory_limit": 256,
                }
            else:
                # Subsequent keep-running turn: bare request with time_limit attached
                payload = dict(req)
                payload["time_limit"] = time_limit_s

            line = json.dumps(payload, separators=(",", ":")) + "\n"
            t0 = time.perf_counter()
            assert self.proc.stdin is not None and self.proc.stdout is not None
            self.proc.stdin.write(line)
            self.proc.stdin.flush()

            # Read JSON response line
            json_line = ""
            while True:
                ln = self.proc.stdout.readline()
                if not ln:
                    break
                ln_s = ln.strip()
                if ln_s:
                    json_line = ln_s
                    break
            if not json_line:
                err = self.proc.stderr.read() if self.proc.stderr else ""
                raise RuntimeError(f"Bot {self.cmd[0]} closed stdout unexpectedly: {err[:400]}")

            # Read next line: either KEEP_RUNNING marker or EOF (for single-turn bots in auto mode)
            marker_line = ""
            while True:
                ln = self.proc.stdout.readline()
                if not ln:
                    break
                ln_s = ln.strip()
                if ln_s:
                    marker_line = ln_s
                    break
            elapsed_ms = (time.perf_counter() - t0) * 1000.0

            if marker_line == KEEP_RUNNING_MARKER:
                self.is_keep_running = True
            else:
                # Process exited after single turn
                self.is_keep_running = False
                self.close()

            out = json.loads(json_line)

        if is_layout:
            self.layout_time_ms = elapsed_ms
        else:
            self.turn_times_ms.append(elapsed_ms)

        resp = out.get("response", out)
        self.resps.append(resp)
        return resp

    def close(self) -> None:
        if self.proc is not None:
            try:
                if self.proc.stdin:
                    self.proc.stdin.close()
            except Exception:
                pass
            try:
                self.proc.wait(timeout=1.5)
            except Exception:
                try:
                    self.proc.kill()
                except Exception:
                    pass
            self.proc = None


def play_single_game(
    red_spec: Dict[str, Any],
    blue_spec: Dict[str, Any],
    dice_seq: List[int],
    time_limit_s: float,
    layout_time_limit_s: float,
    forced_layouts: Optional[Tuple[int, int]] = None,
) -> Dict[str, Any]:
    runners = [
        BotRunner(red_spec["exe"], red_spec["args"], red_spec["cwd"], red_spec["mode"]),
        BotRunner(blue_spec["exe"], blue_spec["args"], blue_spec["cwd"], blue_spec["mode"]),
    ]
    try:
        codes = [0, 0]
        layouts = [[], []]
        for color in (0, 1):
            region = RED_REGION if color == 0 else BLUE_REGION
            req = {"phase": "layout", "color": color, "region": region}
            resp = runners[color].query(req, layout_time_limit_s, is_layout=True)
            if forced_layouts is not None:
                codes[color] = forced_layouts[color]
                layouts[color] = decode_code(codes[color])
            elif "code" in resp:
                codes[color] = int(resp["code"])
                layouts[color] = decode_code(codes[color])
            elif "layout" in resp:
                layouts[color] = [int(x) for x in resp["layout"]]
                codes[color] = encode_layout(layouts[color])
            else:
                raise ValueError(f"Invalid layout response from color={color}: {resp}")

        board = [[0] * 5 for _ in range(5)]
        for i, (r, c) in enumerate(RED_REGION):
            board[r][c] = layouts[0][i]
        for i, (r, c) in enumerate(BLUE_REGION):
            board[r][c] = -layouts[1][i]

        stm = 0
        last_move = (-1, -1, -1, -1)
        plies = 0
        while check_winner(board) < 0 and plies < 250:
            dice = dice_seq[plies % len(dice_seq)]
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
            resp = runners[stm].query(req, time_limit_s, is_layout=False)
            last_move = validate_and_apply_move(board, stm, dice, resp)
            stm ^= 1
            plies += 1

        winner = check_winner(board)
        if winner not in (0, 1):
            raise RuntimeError("Game exceeded 250 plies without winner")

        return {
            "winner": winner,
            "plies": plies,
            "red_code": codes[0],
            "blue_code": codes[1],
            "red_times_ms": runners[0].turn_times_ms,
            "blue_times_ms": runners[1].turn_times_ms,
            "red_layout_ms": runners[0].layout_time_ms,
            "blue_layout_ms": runners[1].layout_time_ms,
            "red_kr": bool(runners[0].is_keep_running),
            "blue_kr": bool(runners[1].is_keep_running),
        }
    finally:
        runners[0].close()
        runners[1].close()


STRONG_OPENING_POOL = [16, 703, 108, 611, 635, 697, 2, 91, 606, 643, 628, 717]


def exact_sign_test_p_two_sided(k_pos: int, k_neg: int) -> float:
    n = k_pos + k_neg
    if n <= 0:
        return 1.0
    m = min(k_pos, k_neg)
    # Two-sided exact binomial test P(X <= m) * 2 under p=0.5
    tail = sum(math.comb(n, i) for i in range(m + 1)) / (2.0 ** n)
    return min(1.0, 2.0 * tail)


def run_crn_pair(task: Tuple[int, int, Dict[str, Any], Dict[str, Any], float, float, str]) -> Dict[str, Any]:
    pair_idx, base_seed, spec_a, spec_b, time_limit_s, layout_time_limit_s, layout_mode = task
    rng = random.Random(base_seed + pair_idx * 1000003)
    dice_seq = [rng.randint(1, 6) for _ in range(256)]
    forced_layouts = None
    if layout_mode == "paired_random":
        forced_layouts = (rng.randrange(720), rng.randrange(720))
    elif layout_mode == "strong_pool":
        forced_layouts = (rng.choice(STRONG_OPENING_POOL), rng.choice(STRONG_OPENING_POOL))

    # Game 0: A=Red, B=Blue
    g0 = play_single_game(spec_a, spec_b, dice_seq, time_limit_s, layout_time_limit_s, forced_layouts)
    # Game 1: B=Red, A=Blue (identical dice sequence; if paired_random, identical board too)
    g1 = play_single_game(spec_b, spec_a, dice_seq, time_limit_s, layout_time_limit_s, forced_layouts)

    a_win_red = 1 if g0["winner"] == 0 else 0
    a_win_blue = 1 if g1["winner"] == 1 else 0
    return {
        "pair_idx": pair_idx,
        "a_win_red": a_win_red,
        "a_win_blue": a_win_blue,
        "plies": [g0["plies"], g1["plies"]],
        "a_times_ms": g0["red_times_ms"] + g1["blue_times_ms"],
        "b_times_ms": g0["blue_times_ms"] + g1["red_times_ms"],
        "a_layout_ms": [g0["red_layout_ms"], g1["blue_layout_ms"]],
        "b_layout_ms": [g0["blue_layout_ms"], g1["red_layout_ms"]],
        "a_kr": g0["red_kr"] and g1["blue_kr"],
        "b_kr": g0["blue_kr"] and g1["red_kr"],
    }


def summarize_match(
    pair_results: List[Dict[str, Any]],
    spec_a: Dict[str, Any],
    spec_b: Dict[str, Any],
    args: argparse.Namespace,
    elapsed_s: float,
) -> Dict[str, Any]:
    pairs = len(pair_results)
    total_games = pairs * 2
    a_red_wins = sum(r["a_win_red"] for r in pair_results)
    a_blue_wins = sum(r["a_win_blue"] for r in pair_results)
    a_wins = a_red_wins + a_blue_wins
    b_wins = total_games - a_wins

    a_2_0 = sum(1 for r in pair_results if r["a_win_red"] + r["a_win_blue"] == 2)
    split_1_1 = sum(1 for r in pair_results if r["a_win_red"] + r["a_win_blue"] == 1)
    b_2_0 = sum(1 for r in pair_results if r["a_win_red"] + r["a_win_blue"] == 0)

    # Paired win-rate delta per pair: (a_pair_score / 2) - 0.5 in {-0.5, 0.0, +0.5}
    pair_scores = [(r["a_win_red"] + r["a_win_blue"]) * 0.5 for r in pair_results]
    paired_mean = statistics.mean(pair_scores) if pair_scores else 0.5
    paired_se = (statistics.stdev(pair_scores) / math.sqrt(pairs)) if pairs > 1 else 0.0
    paired_ci_lo = max(0.0, paired_mean - 1.959963984540054 * paired_se)
    paired_ci_hi = min(1.0, paired_mean + 1.959963984540054 * paired_se)
    paired_p_two = exact_sign_test_p_two_sided(a_2_0, b_2_0)

    a_times = [t for r in pair_results for t in r["a_times_ms"]]
    b_times = [t for r in pair_results for t in r["b_times_ms"]]
    a_l_times = [t for r in pair_results for t in r["a_layout_ms"]]
    b_l_times = [t for r in pair_results for t in r["b_layout_ms"]]
    all_plies = [p for r in pair_results for p in r["plies"]]
    strict_lim_ms = args.time_limit * 1000.0
    a_strict_over = sum(1 for t in a_times if t > strict_lim_ms)
    b_strict_over = sum(1 for t in b_times if t > strict_lim_ms)

    w_all = wilson_ci(a_wins, total_games)
    w_red = wilson_ci(a_red_wins, pairs)
    w_blue = wilson_ci(a_blue_wins, pairs)

    return {
        "schema_version": "ewn_v2_h2h_crn_v1",
        "timestamp_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "command": " ".join(sys.argv),
        "platform": {
            "os": platform.platform(),
            "cpu_count": os.cpu_count(),
            "python": platform.python_version(),
        },
        "config": {
            "pairs": pairs,
            "total_games": total_games,
            "seed": args.seed,
            "time_limit_s": args.time_limit,
            "layout_time_limit_s": args.layout_time_limit,
            "layout_mode": args.layout_mode,
            "workers": args.workers,
            "elapsed_sec": round(elapsed_s, 2),
        },
        "bot_a": {
            "name": spec_a["name"],
            "exe": spec_a["exe"],
            "args": spec_a["args"],
            "cwd": spec_a["cwd"],
            "version": spec_a["version"],
            "compiler_flags": spec_a["compiler_flags"],
            "tb_k4": spec_a["tb_k4"],
            "opening_book": spec_a["opening_book"],
            "opening_strategy": spec_a["opening_strategy"],
            "keep_running_detected": all(r["a_kr"] for r in pair_results),
        },
        "bot_b": {
            "name": spec_b["name"],
            "exe": spec_b["exe"],
            "args": spec_b["args"],
            "cwd": spec_b["cwd"],
            "version": spec_b["version"],
            "compiler_flags": spec_b["compiler_flags"],
            "tb_k4": spec_b["tb_k4"],
            "opening_book": spec_b["opening_book"],
            "opening_strategy": spec_b["opening_strategy"],
            "keep_running_detected": all(r["b_kr"] for r in pair_results),
        },
        "results": {
            "a_wins": a_wins,
            "b_wins": b_wins,
            "a_win_rate": round(a_wins / max(1, total_games), 5),
            "a_wilson_95ci": [round(w_all[0], 5), round(w_all[1], 5)],
            "a_as_red": {
                "wins": a_red_wins,
                "games": pairs,
                "win_rate": round(a_red_wins / max(1, pairs), 5),
                "wilson_95ci": [round(w_red[0], 5), round(w_red[1], 5)],
            },
            "a_as_blue": {
                "wins": a_blue_wins,
                "games": pairs,
                "win_rate": round(a_blue_wins / max(1, pairs), 5),
                "wilson_95ci": [round(w_blue[0], 5), round(w_blue[1], 5)],
            },
            "pair_outcomes": {
                "a_2_0": a_2_0,
                "split_1_1": split_1_1,
                "b_2_0": b_2_0,
                "paired_win_rate": round(paired_mean, 5),
                "paired_se": round(paired_se, 5),
                "paired_95ci": [round(paired_ci_lo, 5), round(paired_ci_hi, 5)],
                "paired_z_vs_50": round((paired_mean - 0.5) / paired_se, 3) if paired_se > 0 else 0.0,
                "paired_sign_p_two_sided": round(paired_p_two, 5),
            },
            "mean_plies": round(statistics.mean(all_plies), 2) if all_plies else 0.0,
            "timing_ms": {
                "a_move_mean": round(statistics.mean(a_times), 2) if a_times else 0.0,
                "a_move_p95": round(percentile(a_times, 0.95), 2),
                "a_move_max": round(max(a_times), 2) if a_times else 0.0,
                "a_strict_over_limit_moves": a_strict_over,
                "a_layout_mean": round(statistics.mean(a_l_times), 2) if a_l_times else 0.0,
                "b_move_mean": round(statistics.mean(b_times), 2) if b_times else 0.0,
                "b_move_p95": round(percentile(b_times, 0.95), 2),
                "b_move_max": round(max(b_times), 2) if b_times else 0.0,
                "b_strict_over_limit_moves": b_strict_over,
                "b_layout_mean": round(statistics.mean(b_l_times), 2) if b_l_times else 0.0,
            },
        },
    }


def main() -> None:
    parser = argparse.ArgumentParser(description="Cross-bot paired CRN head-to-head benchmark")
    parser.add_argument("--bot-a", required=True, help="Path to Bot A executable")
    parser.add_argument("--bot-b", required=True, help="Path to Bot B executable")
    parser.add_argument("--name-a", default="", help="Display name for Bot A")
    parser.add_argument("--name-b", default="", help="Display name for Bot B")
    parser.add_argument("--args-a", default="", help="Extra CLI args for Bot A (quoted string)")
    parser.add_argument("--args-b", default="", help="Extra CLI args for Bot B (quoted string)")
    parser.add_argument("--cwd-a", default=".", help="Working directory for Bot A (for data/ assets)")
    parser.add_argument("--cwd-b", default=".", help="Working directory for Bot B (for data/ assets)")
    parser.add_argument("--mode-a", default="auto", choices=["auto", "single", "keep_running"])
    parser.add_argument("--mode-b", default="auto", choices=["auto", "single", "keep_running"])
    parser.add_argument("--ver-a", default="unknown")
    parser.add_argument("--ver-b", default="unknown")
    parser.add_argument("--flags-a", default="g++ -O2 -std=c++17 -D_BOTZONE_ONLINE")
    parser.add_argument("--flags-b", default="g++ -O2 -std=c++17 -D_BOTZONE_ONLINE")
    parser.add_argument("--tb-a", default="1v1_embed")
    parser.add_argument("--tb-b", default="unknown")
    parser.add_argument("--book-a", default="none")
    parser.add_argument("--book-b", default="none")
    parser.add_argument("--opening-a", default="bot_native")
    parser.add_argument("--opening-b", default="bot_native")
    parser.add_argument("--pairs", type=int, default=200, help="Number of CRN pairs (total games = 2 * pairs)")
    parser.add_argument("--time-limit", type=float, default=0.2, help="Per-move time limit in seconds")
    parser.add_argument("--layout-time-limit", type=float, default=2.0, help="Layout turn time limit in seconds")
    parser.add_argument("--layout-mode", default="bot", choices=["bot", "paired_random", "strong_pool"])
    parser.add_argument("--seed", type=int, default=20261214, help="Base PRNG seed")
    parser.add_argument("--workers", type=int, default=1, help="Parallel worker processes")
    parser.add_argument("--out", default="", help="Optional output JSON report path")
    parser.add_argument("--append-suite", default="", help="Optional suite JSON file to append/merge matchup into")
    args = parser.parse_args()

    exe_a = str(Path(args.bot_a).resolve())
    exe_b = str(Path(args.bot_b).resolve())
    spec_a = {
        "name": args.name_a or Path(exe_a).stem,
        "exe": exe_a,
        "args": shlex.split(args.args_a) if args.args_a else [],
        "cwd": str(Path(args.cwd_a).resolve()),
        "mode": args.mode_a,
        "version": args.ver_a,
        "compiler_flags": args.flags_a,
        "tb_k4": args.tb_a,
        "opening_book": args.book_a,
        "opening_strategy": args.opening_a if args.layout_mode == "bot" else args.layout_mode,
    }
    spec_b = {
        "name": args.name_b or Path(exe_b).stem,
        "exe": exe_b,
        "args": shlex.split(args.args_b) if args.args_b else [],
        "cwd": str(Path(args.cwd_b).resolve()),
        "mode": args.mode_b,
        "version": args.ver_b,
        "compiler_flags": args.flags_b,
        "tb_k4": args.tb_b,
        "opening_book": args.book_b,
        "opening_strategy": args.opening_b if args.layout_mode == "bot" else args.layout_mode,
    }

    print(
        f"[CRN H2H] {spec_a['name']} vs {spec_b['name']} | "
        f"{args.pairs} pairs ({args.pairs * 2} games), time_limit={args.time_limit}s, "
        f"layout={args.layout_mode}, workers={args.workers}, seed={args.seed}"
    )
    t0 = time.perf_counter()
    tasks = [
        (p, args.seed, spec_a, spec_b, args.time_limit, args.layout_time_limit, args.layout_mode)
        for p in range(args.pairs)
    ]

    results: List[Dict[str, Any]] = []
    if args.workers <= 1:
        for idx, t in enumerate(tasks, 1):
            r = run_crn_pair(t)
            results.append(r)
            if idx % max(1, args.pairs // 10) == 0 or idx == args.pairs:
                aw = sum(x["a_win_red"] + x["a_win_blue"] for x in results)
                tot = len(results) * 2
                print(
                    f"  [{idx:4d}/{args.pairs}] {spec_a['name']} {aw}-{tot-aw} "
                    f"({100.0*aw/tot:.1f}%) elapsed={time.perf_counter()-t0:.1f}s"
                )
    else:
        with concurrent.futures.ProcessPoolExecutor(max_workers=args.workers) as ex:
            futs = [ex.submit(run_crn_pair, t) for t in tasks]
            done = 0
            for fut in concurrent.futures.as_completed(futs):
                results.append(fut.result())
                done += 1
                if done % max(1, args.pairs // 10) == 0 or done == args.pairs:
                    aw = sum(x["a_win_red"] + x["a_win_blue"] for x in results)
                    tot = len(results) * 2
                    print(
                        f"  [{done:4d}/{args.pairs}] {spec_a['name']} {aw}-{tot-aw} "
                        f"({100.0*aw/tot:.1f}%) elapsed={time.perf_counter()-t0:.1f}s"
                    )

    results.sort(key=lambda r: r["pair_idx"])
    elapsed_s = time.perf_counter() - t0
    report = summarize_match(results, spec_a, spec_b, args, elapsed_s)

    res = report["results"]
    ci = res["a_wilson_95ci"]
    po = res["pair_outcomes"]
    tm = res["timing_ms"]
    print(
        f"[CRN H2H DONE] {spec_a['name']} vs {spec_b['name']}: "
        f"{res['a_wins']}-{res['b_wins']} ({res['a_win_rate']*100:.2f}%, "
        f"95% CI [{ci[0]*100:.2f}%, {ci[1]*100:.2f}%]) | "
        f"Red {res['a_as_red']['wins']}/{res['a_as_red']['games']} ({res['a_as_red']['win_rate']*100:.1f}%), "
        f"Blue {res['a_as_blue']['wins']}/{res['a_as_blue']['games']} ({res['a_as_blue']['win_rate']*100:.1f}%) | "
        f"Pairs 2-0:{po['a_2_0']} 1-1:{po['split_1_1']} 0-2:{po['b_2_0']} "
        f"(z={po['paired_z_vs_50']:+.2f}, p={po['paired_sign_p_two_sided']:.4f}, "
        f"pCI=[{po['paired_95ci'][0]*100:.2f}%, {po['paired_95ci'][1]*100:.2f}%]) | "
        f"ms A:{tm['a_move_mean']:.1f}(p95 {tm['a_move_p95']:.1f}, >lim:{tm['a_strict_over_limit_moves']}) "
        f"B:{tm['b_move_mean']:.1f}(p95 {tm['b_move_p95']:.1f}, >lim:{tm['b_strict_over_limit_moves']})"
    )

    if args.out:
        out_path = Path(args.out).resolve()
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
        print(f"[CRN H2H] Saved report to {out_path}")

    if args.append_suite:
        suite_path = Path(args.append_suite).resolve()
        suite_path.parent.mkdir(parents=True, exist_ok=True)
        if suite_path.exists():
            suite = json.loads(suite_path.read_text(encoding="utf-8"))
        else:
            suite = {"schema_version": "ewn_v2_h2h_suite_v1", "matchups": []}
        # Replace existing matchup with same names/time_limit or append
        key = (spec_a["name"], spec_b["name"], args.time_limit, args.layout_mode)
        suite["matchups"] = [
            m
            for m in suite.get("matchups", [])
            if (m["bot_a"]["name"], m["bot_b"]["name"], m["config"]["time_limit_s"], m["config"]["layout_mode"]) != key
        ]
        suite["matchups"].append(report)
        suite["updated_utc"] = datetime.datetime.now(datetime.timezone.utc).isoformat()
        suite_path.write_text(json.dumps(suite, indent=2, ensure_ascii=False), encoding="utf-8")
        print(f"[CRN H2H] Updated suite report {suite_path}")


if __name__ == "__main__":
    main()
