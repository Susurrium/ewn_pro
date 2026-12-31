#!/usr/bin/env python3
"""
Phase 4C Top-40 Cross-Check Analyzer (H64 d=4 vs H64 d=5 vs H128 d=4).
Computes exact 40x40 orbit-averaged matrices, LP Nash equilibria, rank correlations,
and head-to-head pool evaluations across all 3 exact evaluators.
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
from typing import Dict, List

import numpy as np
from scipy.stats import spearmanr

import solve_opening_lp as lp


def collapse_40x160_to_40x40(mat_40x160: np.ndarray) -> np.ndarray:
    """Average each consecutive group of 4 Blue Klein-4 orbit members."""
    assert mat_40x160.shape == (40, 160)
    return mat_40x160.reshape(40, 40, 4).mean(axis=2)


def analyze_submatrix(name: str, M40: np.ndarray, red_orbs: List[int], blue_orbs: List[int],
                      orb_reps: List[int], orb_members: List) -> Dict:
    p, v_r = lp.solve_red_lp(M40)
    q, v_b = lp.solve_blue_lp(M40)
    game_val = float(p @ M40 @ q)
    gap = float(v_b - v_r)

    red_supp = [
        {
            "orb": int(red_orbs[i]),
            "codes": list(orb_members[red_orbs[i]]),
            "layout": list(lp.decode_code(orb_reps[red_orbs[i]])),
            "weight": float(p[i]),
        }
        for i in np.argsort(-p) if p[i] > 1e-6
    ]
    blue_supp = [
        {
            "orb": int(blue_orbs[j]),
            "codes": list(orb_members[blue_orbs[j]]),
            "layout": list(lp.decode_code(orb_reps[blue_orbs[j]])),
            "weight": float(q[j]),
        }
        for j in np.argsort(-q) if q[j] > 1e-6
    ]

    red_vs_nash = M40 @ q
    blue_vs_nash = 1.0 - (p @ M40)
    red_min = np.min(M40, axis=1)
    blue_min = 1.0 - np.max(M40, axis=0)
    red_mean = np.mean(M40, axis=1)
    blue_mean = 1.0 - np.mean(M40, axis=0)

    top10_red = [
        {
            "rank": rank,
            "orb": int(red_orbs[i]),
            "codes": list(orb_members[red_orbs[i]]),
            "layout": list(lp.decode_code(orb_reps[red_orbs[i]])),
            "lp_w": float(p[i]),
            "vs_nash": float(red_vs_nash[i]),
            "min_over_top40": float(red_min[i]),
            "mean_over_top40": float(red_mean[i]),
        }
        for rank, i in enumerate(np.argsort(-red_vs_nash)[:10], 1)
    ]
    top10_blue = [
        {
            "rank": rank,
            "orb": int(blue_orbs[j]),
            "codes": list(orb_members[blue_orbs[j]]),
            "layout": list(lp.decode_code(orb_reps[blue_orbs[j]])),
            "lp_w": float(q[j]),
            "blue_vs_nash": float(blue_vs_nash[j]),
            "blue_min_over_top40": float(blue_min[j]),
            "blue_mean_over_top40": float(blue_mean[j]),
        }
        for rank, j in enumerate(np.argsort(-blue_vs_nash)[:10], 1)
    ]

    return {
        "name": name,
        "game_value_red": game_val,
        "game_value_blue": 1.0 - game_val,
        "v_red": float(v_r),
        "v_blue_cap": float(v_b),
        "gap": gap,
        "red_support": red_supp,
        "blue_support": blue_supp,
        "top10_red": top10_red,
        "top10_blue": top10_blue,
        "red_mean_vec": red_mean.tolist(),
        "blue_mean_vec": blue_mean.tolist(),
        "red_min_vec": red_min.tolist(),
        "blue_min_vec": blue_min.tolist(),
    }


def pool_to_orb40(entries, code_to_orb, orbs_40: List[int]) -> np.ndarray:
    orb_idx = {o: i for i, o in enumerate(orbs_40)}
    v = np.zeros(len(orbs_40), dtype=np.float64)
    for c, w in entries:
        o = int(code_to_orb[int(c)])
        if o not in orb_idx:
            raise ValueError(f"Orbit {o} (code {c}) missing from Top-40 list!")
        v[orb_idx[o]] += float(w)
    return v / v.sum()


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--h64-d4", required=True)
    ap.add_argument("--h64-d5", required=True)
    ap.add_argument("--h128-d4", required=True)
    ap.add_argument("--top40-meta", required=True)
    ap.add_argument("--opponent-pools", required=True)
    ap.add_argument("--out-json", required=True)
    args = ap.parse_args()

    meta = json.loads(Path(args.top40_meta).read_text(encoding="utf-8"))
    red_orbs = meta["top40_red_orbs"]
    blue_orbs = meta["top40_blue_orbs"]

    orb_reps, orb_members, code_to_orb = lp.build_orbits()
    M720_d4 = np.fromfile(args.h64_d4, dtype=np.float32).reshape(720, 720).astype(np.float64)
    M180_d4 = lp.build_orbit_matrix(M720_d4, orb_reps, orb_members)
    M40_h64_d4 = M180_d4[np.ix_(red_orbs, blue_orbs)]

    M40_h64_d5 = collapse_40x160_to_40x40(
        np.fromfile(args.h64_d5, dtype=np.float32).reshape(40, 160).astype(np.float64)
    )
    M40_h128_d4 = collapse_40x160_to_40x40(
        np.fromfile(args.h128_d4, dtype=np.float32).reshape(40, 160).astype(np.float64)
    )

    mats = {
        "H64_d4": M40_h64_d4,
        "H64_d5": M40_h64_d5,
        "H128_d4": M40_h128_d4,
    }

    results = {}
    for name, M40 in mats.items():
        res = analyze_submatrix(name, M40, red_orbs, blue_orbs, orb_reps, orb_members)
        results[name] = res
        print(f"\n================ {name} (40x40 Orbit Submatrix) ================")
        print(f"Nash Game Value: Red={res['game_value_red']*100:.4f}% | Blue={res['game_value_blue']*100:.4f}% | Gap={res['gap']:.2e}")
        print("Red LP support:")
        for s in res["red_support"]:
            print(f"  orb={s['orb']:3d} codes={tuple(s['codes'])} lay={s['layout']} w={s['weight']:.4f}")
        print("Blue LP support:")
        for s in res["blue_support"]:
            print(f"  orb={s['orb']:3d} codes={tuple(s['codes'])} lay={s['layout']} w={s['weight']:.4f}")
        print("Top-5 Red (by vs_nash):")
        for s in res["top10_red"][:5]:
            print(f"  #{s['rank']} orb={s['orb']:3d} codes={tuple(s['codes'])} vsNash={s['vs_nash']*100:.4f}% min40={s['min_over_top40']*100:.4f}% mean40={s['mean_over_top40']*100:.4f}%")
        print("Top-5 Blue (by blue_vs_nash):")
        for s in res["top10_blue"][:5]:
            print(f"  #{s['rank']} orb={s['orb']:3d} codes={tuple(s['codes'])} vsNash={s['blue_vs_nash']*100:.4f}% min40={s['blue_min_over_top40']*100:.4f}% mean40={s['blue_mean_over_top40']*100:.4f}%")

    # Correlations between evaluators
    corrs = {}
    pairs = [("H64_d4", "H64_d5"), ("H64_d4", "H128_d4"), ("H64_d5", "H128_d4")]
    print("\n================ Cross-Evaluator Stability ================")
    for a, b in pairs:
        Ma, Mb = mats[a], mats[b]
        diff = Ma - Mb
        cell_pearson = float(np.corrcoef(Ma.ravel(), Mb.ravel())[0, 1])
        red_rho = float(spearmanr(results[a]["red_mean_vec"], results[b]["red_mean_vec"]).statistic)
        blue_rho = float(spearmanr(results[a]["blue_mean_vec"], results[b]["blue_mean_vec"]).statistic)
        key = f"{a}_vs_{b}"
        corrs[key] = {
            "cell_mae": float(np.mean(np.abs(diff))),
            "cell_max_abs": float(np.max(np.abs(diff))),
            "cell_mean_bias_a_minus_b": float(np.mean(diff)),
            "cell_pearson": cell_pearson,
            "red_rank_spearman": red_rho,
            "blue_rank_spearman": blue_rho,
        }
        print(
            f"  {key:18s}: cell_MAE={corrs[key]['cell_mae']*100:.4f}% "
            f"Pearson={cell_pearson:.5f} Red_Spearman={red_rho:.4f} Blue_Spearman={blue_rho:.4f}"
        )

    # Named pool comparisons across all 3 evaluators
    opp = json.loads(Path(args.opponent_pools).read_text(encoding="utf-8"))
    o16 = int(code_to_orb[16])
    o17 = int(code_to_orb[17])
    o10 = int(code_to_orb[10])
    red_pools = {
        "Orbit16_Uniform": pool_to_orb40([(16, 1.0)], code_to_orb, red_orbs),
        "Top2_O16_O17_80_20": pool_to_orb40([(16, 0.8), (17, 0.2)], code_to_orb, red_orbs),
        "Top3_O16_O17_O10_70_15_15": pool_to_orb40([(16, 0.7), (17, 0.15), (10, 0.15)], code_to_orb, red_orbs),
        "V1_Red": pool_to_orb40(lp.V1_RED_POOL, code_to_orb, red_orbs),
        "Bot021_Red": pool_to_orb40(opp["Bot021_Xuanwenjing"]["red"], code_to_orb, red_orbs),
    }
    blue_pools = {
        "Orbit16_Uniform": pool_to_orb40([(16, 1.0)], code_to_orb, blue_orbs),
        "Top2_O16_O17_80_20": pool_to_orb40([(16, 0.8), (17, 0.2)], code_to_orb, blue_orbs),
        "Top3_O16_O17_O10_70_15_15": pool_to_orb40([(16, 0.7), (17, 0.15), (10, 0.15)], code_to_orb, blue_orbs),
        "V1_Blue": pool_to_orb40(lp.V1_BLUE_POOL, code_to_orb, blue_orbs),
        "Bot021_Blue": pool_to_orb40(opp["Bot021_Xuanwenjing"]["blue"], code_to_orb, blue_orbs),
    }

    pool_eval = {}
    print("\n================ Pool Advantage Across All 3 Evaluators ================")
    for name, M40 in mats.items():
        pe = {}
        r_o16_vs_v1b = float(red_pools["Orbit16_Uniform"] @ M40 @ blue_pools["V1_Blue"])
        r_v1_vs_o16b = float(red_pools["V1_Red"] @ M40 @ blue_pools["Orbit16_Uniform"])
        r_v1_vs_v1b = float(red_pools["V1_Red"] @ M40 @ blue_pools["V1_Blue"])
        r_o16_vs_o16b = float(red_pools["Orbit16_Uniform"] @ M40 @ blue_pools["Orbit16_Uniform"])
        b_o16_vs_v1r = 1.0 - r_v1_vs_o16b
        b_v1_vs_v1r = 1.0 - r_v1_vs_v1b
        paired_o16_vs_v1 = 0.5 * (r_o16_vs_v1b + b_o16_vs_v1r)
        pe["Orbit16_vs_V1"] = {
            "Red_O16_vs_V1B": r_o16_vs_v1b,
            "Blue_O16_vs_V1R": b_o16_vs_v1r,
            "Paired_O16_vs_V1": paired_o16_vs_v1,
            "Red_gain_vs_V1R_vs_O16B": r_o16_vs_o16b - r_v1_vs_o16b,
            "Blue_gain_vs_V1B_vs_O16R": (1.0 - r_o16_vs_o16b) - (1.0 - r_o16_vs_v1b),
        }
        pe["Orbit16_vs_Bot021"] = {
            "Red_O16_vs_021B": float(red_pools["Orbit16_Uniform"] @ M40 @ blue_pools["Bot021_Blue"]),
            "Blue_O16_vs_021R": 1.0 - float(red_pools["Bot021_Red"] @ M40 @ blue_pools["Orbit16_Uniform"]),
        }
        pe["Orbit16_vs_Bot021"]["Paired_O16_vs_021"] = 0.5 * (
            pe["Orbit16_vs_Bot021"]["Red_O16_vs_021B"] + pe["Orbit16_vs_Bot021"]["Blue_O16_vs_021R"]
        )
        pool_eval[name] = pe
        print(
            f"  {name:8s}: O16_vs_V1 Paired={paired_o16_vs_v1*100:.3f}% "
            f"(Red={r_o16_vs_v1b*100:.3f}%, Blue={b_o16_vs_v1r*100:.3f}%) | "
            f"RedGain=+{pe['Orbit16_vs_V1']['Red_gain_vs_V1R_vs_O16B']*100:.3f}% "
            f"BlueGain=+{pe['Orbit16_vs_V1']['Blue_gain_vs_V1B_vs_O16R']*100:.3f}% | "
            f"O16_vs_021 Paired={pe['Orbit16_vs_Bot021']['Paired_O16_vs_021']*100:.3f}%"
        )

    out = {
        "evaluators": results,
        "correlations": corrs,
        "pool_evaluations": pool_eval,
    }
    Path(args.out_json).write_text(json.dumps(out, indent=2), encoding="utf-8")
    print(f"\n[CrossCheck] Saved report to {args.out_json}")


if __name__ == "__main__":
    main()
