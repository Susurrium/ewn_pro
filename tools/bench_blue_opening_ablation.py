#!/usr/bin/env python3
"""
Phase 4C Controlled Blue-Opening Ablation (Design2.md Section 7.1(3)).

Holds the engine (v2_phase4b_exact.exe), Red opening layouts, and CRN dice sequences
100% identical across all candidate Blue opening pools:
  1. V1_Blue      (old V1 12-code pool from opening.cpp)
  2. Orbit16_LP   (exact LP Nash equilibrium: uniform {16, 108, 703, 611})
  3. Top3_Mix     (70% Orbit 16 + 15% Orbit 17 + 15% Orbit 10)

Reports paired McNemar / exact two-sided sign test p-values, paired 95% CI,
Wilson 95% CI, and breakdown by Red opponent type (V1_Red vs Orbit16_Red).
"""

from __future__ import annotations

import argparse
import concurrent.futures
import json
import math
import random
import statistics
import time
from pathlib import Path
from typing import Any, Dict, List, Tuple

import bench_h2h_crn as crn

V1_RED_POOL = [
    (635, 0.1546), (697, 0.1546),
    (611, 0.1385), (703, 0.1385),
    (  2, 0.0615), ( 91, 0.0615),
    (606, 0.0533), (643, 0.0533),
    (  4, 0.0493), (115, 0.0493),
    (653, 0.0428), (705, 0.0428),
]

V1_BLUE_POOL = [
    (  2, 0.1760), ( 91, 0.1760),
    (628, 0.0869), (717, 0.0869),
    (635, 0.0733), (697, 0.0733),
    ( 77, 0.0690), (107, 0.0690),
    ( 23, 0.0519), ( 78, 0.0519),
    ( 22, 0.0429), ( 84, 0.0429),
]

ORBIT16_POOL = [
    ( 16, 0.25), (108, 0.25), (703, 0.25), (611, 0.25),
]

TOP3_MIX_POOL = [
    ( 16, 0.1750), (108, 0.1750), (703, 0.1750), (611, 0.1750),
    ( 17, 0.0375), (102, 0.0375), (702, 0.0375), (617, 0.0375),
    ( 10, 0.0375), (114, 0.0375), (709, 0.0375), (605, 0.0375),
]


def sample_pool(rng: random.Random, pool: List[Tuple[int, float]]) -> int:
    tot = sum(w for _, w in pool)
    r = rng.random() * tot
    acc = 0.0
    for c, w in pool:
        acc += w
        if r <= acc:
            return c
    return pool[-1][0]


def run_trial(task: Tuple) -> Dict[str, Any]:
    idx, seed, bot_spec, time_limit_s, layout_limit_s = task
    rng = random.Random(seed + idx * 104729 + 31337)
    dice_seq = [rng.randint(1, 6) for _ in range(256)]
    red_src = "V1_Red" if (idx % 2 == 0) else "Orbit16_Red"
    red_code = sample_pool(rng, V1_RED_POOL) if red_src == "V1_Red" else sample_pool(rng, ORBIT16_POOL)

    b_v1 = sample_pool(rng, V1_BLUE_POOL)
    b_o16 = sample_pool(rng, ORBIT16_POOL)
    b_top3 = sample_pool(rng, TOP3_MIX_POOL)

    g_v1 = crn.play_single_game(bot_spec, bot_spec, dice_seq, time_limit_s, layout_limit_s, (red_code, b_v1))
    g_o16 = crn.play_single_game(bot_spec, bot_spec, dice_seq, time_limit_s, layout_limit_s, (red_code, b_o16))
    g_top3 = crn.play_single_game(bot_spec, bot_spec, dice_seq, time_limit_s, layout_limit_s, (red_code, b_top3))

    return {
        "idx": idx,
        "red_src": red_src,
        "red_code": red_code,
        "b_v1": b_v1,
        "b_o16": b_o16,
        "b_top3": b_top3,
        "win_v1": 1 if g_v1["winner"] == 1 else 0,
        "win_o16": 1 if g_o16["winner"] == 1 else 0,
        "win_top3": 1 if g_top3["winner"] == 1 else 0,
        "over_lim": sum(
            1 for g in (g_v1, g_o16, g_top3)
            for t in (g["red_times_ms"] + g["blue_times_ms"])
            if t > time_limit_s * 1000.0
        ),
    }


def paired_compare(xs: List[int], ys: List[int]) -> Dict[str, Any]:
    n = len(xs)
    x_only = sum(1 for a, b in zip(xs, ys) if a == 1 and b == 0)
    y_only = sum(1 for a, b in zip(xs, ys) if a == 0 and b == 1)
    both_1 = sum(1 for a, b in zip(xs, ys) if a == 1 and b == 1)
    both_0 = sum(1 for a, b in zip(xs, ys) if a == 0 and b == 0)
    diffs = [a - b for a, b in zip(xs, ys)]
    mean_d = statistics.mean(diffs) if diffs else 0.0
    se_d = (statistics.stdev(diffs) / math.sqrt(n)) if n > 1 else 0.0
    p_two = crn.exact_sign_test_p_two_sided(x_only, y_only)
    return {
        "n": n,
        "x_wins": sum(xs),
        "y_wins": sum(ys),
        "x_rate": round(sum(xs) / n, 5),
        "y_rate": round(sum(ys) / n, 5),
        "delta": round(mean_d, 5),
        "paired_se": round(se_d, 5),
        "paired_delta_95ci": [round(mean_d - 1.959964 * se_d, 5), round(mean_d + 1.959964 * se_d, 5)],
        "discordant_x_only": x_only,
        "discordant_y_only": y_only,
        "concordant_1_1": both_1,
        "concordant_0_0": both_0,
        "mcnemar_exact_p_two_sided": round(p_two, 5),
    }


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--bot", required=True)
    ap.add_argument("--cwd", default=".")
    ap.add_argument("--trials", type=int, default=1000)
    ap.add_argument("--time-limit", type=float, default=0.15)
    ap.add_argument("--seed", type=int, default=20264301)
    ap.add_argument("--workers", type=int, default=16)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    bot_spec = {
        "exe": str(Path(args.bot).resolve()),
        "args": [],
        "cwd": str(Path(args.cwd).resolve()),
        "mode": "keep_running",
    }

    print(f"[BlueAblation] bot={args.bot} trials={args.trials} (3x={args.trials*3} games) tl={args.time_limit}s workers={args.workers} seed={args.seed}")
    t0 = time.perf_counter()
    tasks = [(i, args.seed, bot_spec, args.time_limit, 2.0) for i in range(args.trials)]
    rows: List[Dict[str, Any]] = []
    with concurrent.futures.ProcessPoolExecutor(max_workers=args.workers) as ex:
        futs = [ex.submit(run_trial, t) for t in tasks]
        done = 0
        for fut in concurrent.futures.as_completed(futs):
            rows.append(fut.result())
            done += 1
            if done % max(1, args.trials // 10) == 0 or done == args.trials:
                w_v1 = sum(r["win_v1"] for r in rows)
                w_o16 = sum(r["win_o16"] for r in rows)
                w_top3 = sum(r["win_top3"] for r in rows)
                print(
                    f"  [{done:4d}/{args.trials}] Blue wins: V1={w_v1} ({100*w_v1/done:.2f}%) | "
                    f"O16={w_o16} ({100*w_o16/done:.2f}%) | Top3={w_top3} ({100*w_top3/done:.2f}%) "
                    f"elapsed={time.perf_counter()-t0:.1f}s"
                )
    rows.sort(key=lambda r: r["idx"])
    elapsed = time.perf_counter() - t0

    def summarize_subset(sub: List[Dict[str, Any]]) -> Dict[str, Any]:
        n = len(sub)
        v1 = [r["win_v1"] for r in sub]
        o16 = [r["win_o16"] for r in sub]
        top3 = [r["win_top3"] for r in sub]
        return {
            "trials": n,
            "V1_Blue": {"wins": sum(v1), "rate": round(sum(v1) / n, 5), "wilson_95ci": [round(x, 5) for x in crn.wilson_ci(sum(v1), n)]},
            "Orbit16_LP": {"wins": sum(o16), "rate": round(sum(o16) / n, 5), "wilson_95ci": [round(x, 5) for x in crn.wilson_ci(sum(o16), n)]},
            "Top3_Mix": {"wins": sum(top3), "rate": round(sum(top3) / n, 5), "wilson_95ci": [round(x, 5) for x in crn.wilson_ci(sum(top3), n)]},
            "Orbit16_vs_V1": paired_compare(o16, v1),
            "Orbit16_vs_Top3": paired_compare(o16, top3),
            "Top3_vs_V1": paired_compare(top3, v1),
        }

    report = {
        "schema_version": "ewn_phase4c_blue_ablation_v1",
        "bot": args.bot,
        "trials": args.trials,
        "total_games": args.trials * 3,
        "time_limit_s": args.time_limit,
        "seed": args.seed,
        "elapsed_sec": round(elapsed, 2),
        "strict_over_limit_moves": sum(r["over_lim"] for r in rows),
        "all": summarize_subset(rows),
        "vs_V1_Red": summarize_subset([r for r in rows if r["red_src"] == "V1_Red"]),
        "vs_Orbit16_Red": summarize_subset([r for r in rows if r["red_src"] == "Orbit16_Red"]),
    }

    out_p = Path(args.out)
    out_p.parent.mkdir(parents=True, exist_ok=True)
    out_p.write_text(json.dumps(report, indent=2), encoding="utf-8")

    a = report["all"]
    cmp_o16_v1 = a["Orbit16_vs_V1"]
    cmp_o16_t3 = a["Orbit16_vs_Top3"]
    print(f"\n[BlueAblation DONE] ({elapsed:.1f}s, >lim moves={report['strict_over_limit_moves']})")
    print(f"  V1_Blue    : {a['V1_Blue']['wins']}/{args.trials} ({a['V1_Blue']['rate']*100:.2f}%)")
    print(f"  Orbit16_LP : {a['Orbit16_LP']['wins']}/{args.trials} ({a['Orbit16_LP']['rate']*100:.2f}%)")
    print(f"  Top3_Mix   : {a['Top3_Mix']['wins']}/{args.trials} ({a['Top3_Mix']['rate']*100:.2f}%)")
    print(f"  O16 - V1   : {cmp_o16_v1['delta']*100:+.2f}% (95% CI [{cmp_o16_v1['paired_delta_95ci'][0]*100:+.2f}%, {cmp_o16_v1['paired_delta_95ci'][1]*100:+.2f}%], disc {cmp_o16_v1['discordant_x_only']}-{cmp_o16_v1['discordant_y_only']}, p={cmp_o16_v1['mcnemar_exact_p_two_sided']:.4f})")
    print(f"  O16 - Top3 : {cmp_o16_t3['delta']*100:+.2f}% (disc {cmp_o16_t3['discordant_x_only']}-{cmp_o16_t3['discordant_y_only']}, p={cmp_o16_t3['mcnemar_exact_p_two_sided']:.4f})")
    print(f"  Saved to {out_p}")


if __name__ == "__main__":
    main()
