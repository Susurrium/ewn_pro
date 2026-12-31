#!/usr/bin/env python3
"""
Phase 4D Logit-Space Heavy-Tail MPC Calibration & Offline Cutoff Audit (Design2.md Section 4.2).

Reads exact-labeled real internal Chance nodes from work/datasets/mpc_calib_nodes.bin,
fits Huber-robust linear models in logit space per (depth, shallow_depth, k_bucket),
computes heavy-tail empirical quantiles (q95..q999) + Huber/MAD sigma,
audits native vs topup consistency and real-window (alpha, beta) false-cutoff rates,
and emits calibrated C++ tables + JSON report.
"""

import argparse
import json
import math
import struct
import sys
from pathlib import Path

import numpy as np
from scipy.optimize import least_squares
from scipy.stats import kurtosis

EVAL_MIN = 1e-5
EVAL_MAX = 1.0 - 1e-5

RECORD_DTYPE = np.dtype([
    ("pos", "12i1"),
    ("stm", "u1"),
    ("depth", "u1"),
    ("nr", "u1"),
    ("nb", "u1"),
    ("contact_flag", "u1"),
    ("topup_flag", "u1"),
    ("pad", "2u1"),
    ("alpha", "<f4"),
    ("beta", "<f4"),
    ("v_deep", "<f4"),
    ("v_d0", "<f4"),
    ("v_d1", "<f4"),
    ("v_d2", "<f4"),
    ("v_d3", "<f4"),
    ("v_d4", "<f4"),
    ("v_d5", "<f4"),
    ("v_d6", "<f4"),
])
assert RECORD_DTYPE.itemsize == 60

KB_NAMES = {0: "k6-7", 1: "k8-9", 2: "k10-12"}


def logit_arr(v: np.ndarray) -> np.ndarray:
    vc = np.clip(v.astype(np.float64), EVAL_MIN, EVAL_MAX)
    return np.log(vc / (1.0 - vc))


def sigmoid_arr(z: np.ndarray) -> np.ndarray:
    zc = np.clip(z, -30.0, 30.0)
    return 1.0 / (1.0 + np.exp(-zc))


def load_dataset(path: Path) -> np.ndarray:
    with path.open("rb") as f:
        hdr = f.read(16)
        magic, version, count, rec_bytes = struct.unpack("<4I", hdr)
        if magic != 0x43504D45 or version != 1 or rec_bytes != 60:
            raise ValueError(f"Invalid EMPC header: magic={hex(magic)} v={version} rec={rec_bytes}")
        data = np.fromfile(f, dtype=RECORD_DTYPE, count=count)
    if len(data) != count:
        raise ValueError(f"Expected {count} records, read {len(data)}")
    return data


def fit_huber_line(x: np.ndarray, y: np.ndarray) -> tuple[float, float]:
    if len(x) < 10:
        return 1.0, 0.0

    def res_fn(params):
        return params[0] * x + params[1] - y

    # Robust Huber regression with f_scale=0.5 logit units (~0.12 prob around 0.5)
    sol = least_squares(res_fn, x0=np.array([1.0, 0.0]), loss="huber", f_scale=0.5)
    a, b = float(sol.x[0]), float(sol.x[1])
    # Clamp slope safely into reasonable positive range
    a = max(0.5, min(1.5, a))
    return a, b


def analyze_pair(sub: np.ndarray, d_deep: int, d_shallow: int) -> dict:
    col = f"v_d{d_shallow}"
    v_y = sub["v_deep"].astype(np.float64)
    v_x = sub[col].astype(np.float64)
    valid = (v_x >= 0.0) & (v_y >= 0.0)
    sub = sub[valid]
    v_y = v_y[valid]
    v_x = v_x[valid]
    n = len(v_y)
    if n < 20:
        return {"n": n, "valid": False}

    x = logit_arr(v_x)
    y = logit_arr(v_y)

    # Fit Huber line on non-endpoint samples (exclude exact 0.0/1.0 which saturate logit)
    interior = (v_x > 1e-6) & (v_x < 1.0 - 1e-6) & (v_y > 1e-6) & (v_y < 1.0 - 1e-6)
    if np.sum(interior) >= 20:
        a, b = fit_huber_line(x[interior], y[interior])
    else:
        a, b = fit_huber_line(x, y)

    # Residuals evaluated on ALL nodes (including any sudden swing to exact 0.0 / 1.0!)
    resid = y - (a * x + b)
    med = float(np.median(resid))
    mad_sigma = float(1.4826 * np.median(np.abs(resid - med)))
    std_sigma = float(np.std(resid))
    kurt = float(kurtosis(resid, fisher=True))
    r_corr = float(np.corrcoef(x, y)[0, 1]) if np.std(x) > 1e-9 and np.std(y) > 1e-9 else 0.0

    # Empirical tail quantiles (lower tail for beta-cut, upper tail for alpha-cut)
    tail_ps = [0.05, 0.02, 0.01, 0.005, 0.002, 0.001]
    lo_margins = {}
    hi_margins = {}
    for p in tail_ps:
        key = f"p{p:g}"
        q_lo = float(np.quantile(resid, p))
        q_hi = float(np.quantile(resid, 1.0 - p))
        lo_margins[key] = max(0.0, -q_lo)
        hi_margins[key] = max(0.0, q_hi)

    # Native vs topup consistency check
    nat_mask = sub["topup_flag"] == 0
    n_nat = int(np.sum(nat_mask))
    nat_check = {}
    if n_nat >= 50:
        r_nat = resid[nat_mask]
        nat_check = {
            "n_native": n_nat,
            "mad_sigma_native": round(float(1.4826 * np.median(np.abs(r_nat - np.median(r_nat)))), 4),
            "std_native": round(float(np.std(r_nat)), 4),
            "lo_p0.01_native": round(float(max(0.0, -np.quantile(r_nat, 0.01))), 4),
            "hi_p0.01_native": round(float(max(0.0, np.quantile(r_nat, 0.99))), 4),
        }

    # Contact vs decoupled check
    c1 = sub["contact_flag"] == 1
    contact_check = {}
    if np.sum(c1) >= 50 and np.sum(~c1) >= 50:
        contact_check = {
            "n_contact": int(np.sum(c1)),
            "mad_contact": round(float(1.4826 * np.median(np.abs(resid[c1] - np.median(resid[c1])))), 4),
            "n_decoupled": int(np.sum(~c1)),
            "mad_decoupled": round(float(1.4826 * np.median(np.abs(resid[~c1] - np.median(resid[~c1])))), 4),
        }

    # Real-window (alpha, beta) offline cutoff simulation across candidate safety tiers
    alphas = sub["alpha"].astype(np.float64)
    betas = sub["beta"].astype(np.float64)
    # Use native nodes if >= 200, else all nodes (all have real 1.0s search windows)
    sim_mask = nat_mask if n_nat >= 200 else np.ones(n, dtype=bool)
    sim_vx = v_x[sim_mask]
    sim_vy = v_y[sim_mask]
    sim_a = alphas[sim_mask]
    sim_b = betas[sim_mask]
    sim_n = len(sim_vx)

    sim_tiers = {}
    for tier_name, p_key, z_floor in [
        ("aggressive_p02", "p0.02", 2.0),
        ("balanced_p01", "p0.01", 2.33),
        ("safe_p005", "p0.005", 2.58),
        ("strict_p002", "p0.002", 2.88),
        ("ultra_p001", "p0.001", 3.10),
    ]:
        m_lo = max(z_floor * mad_sigma, lo_margins[p_key])
        m_hi = max(z_floor * mad_sigma, hi_margins[p_key])

        # Beta ProbCut eligible ONLY when beta is strictly interior (1e-4, 1 - 1e-4)
        b_elig = (sim_b > 1e-4) & (sim_b < (1.0 - 1e-4))
        l_b = logit_arr(np.where(b_elig, sim_b, 0.5))
        b_cut = sigmoid_arr((l_b - b + m_lo) / a)
        b_fire = b_elig & (b_cut > 1e-5) & (b_cut < (1.0 - 1e-5)) & (sim_vx >= b_cut)
        b_false = b_fire & (sim_vy < sim_b - 1e-6)
        b_err = np.where(b_false, sim_b - sim_vy, 0.0)
        b_catastrophic = int(np.sum(b_fire & (sim_vy <= 1e-9)))

        # Alpha ProbCut eligible ONLY when alpha is strictly interior (1e-4, 1 - 1e-4) and beta didn't already fire
        a_elig = (~b_fire) & (sim_a > 1e-4) & (sim_a < (1.0 - 1e-4))
        l_a = logit_arr(np.where(a_elig, sim_a, 0.5))
        a_cut = sigmoid_arr((l_a - b - m_hi) / a)
        a_fire = a_elig & (a_cut > 1e-5) & (a_cut < (1.0 - 1e-5)) & (sim_vx <= a_cut)
        a_false = a_fire & (sim_vy > sim_a + 1e-6)
        a_err = np.where(a_false, sim_vy - sim_a, 0.0)
        a_catastrophic = int(np.sum(a_fire & (sim_vy >= 1.0 - 1e-9)))

        tot_fire = int(np.sum(b_fire) + np.sum(a_fire))
        tot_false = int(np.sum(b_false) + np.sum(a_false))
        all_errs = np.concatenate([b_err[b_false], a_err[a_false]])
        sim_tiers[tier_name] = {
            "m_lo": round(m_lo, 4),
            "m_hi": round(m_hi, 4),
            "sim_n": sim_n,
            "cut_rate": round(tot_fire / max(1, sim_n), 4),
            "beta_cuts": int(np.sum(b_fire)),
            "alpha_cuts": int(np.sum(a_fire)),
            "false_cut_count": tot_false,
            "false_cut_rate_given_cut": round(tot_false / max(1, tot_fire), 5),
            "false_cut_rate_overall": round(tot_false / max(1, sim_n), 5),
            "mean_prob_err_on_false": round(float(np.mean(all_errs)), 5) if len(all_errs) else 0.0,
            "max_prob_err_on_false": round(float(np.max(all_errs)), 5) if len(all_errs) else 0.0,
            "expected_prob_loss_per_node": round(float(np.sum(all_errs) / max(1, sim_n)), 6),
            "exact_endpoint_violations": b_catastrophic + a_catastrophic,
        }

    return {
        "n": n,
        "n_native": n_nat,
        "valid": True,
        "d_deep": d_deep,
        "d_shallow": d_shallow,
        "a": round(a, 5),
        "b": round(b, 5),
        "corr": round(r_corr, 5),
        "mad_sigma": round(mad_sigma, 5),
        "std_sigma": round(std_sigma, 5),
        "excess_kurtosis": round(kurt, 3),
        "lo_margins": {k: round(v, 4) for k, v in lo_margins.items()},
        "hi_margins": {k: round(v, 4) for k, v in hi_margins.items()},
        "native_check": nat_check,
        "contact_check": contact_check,
        "sim_tiers": sim_tiers,
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--data", type=Path, default=Path("work/datasets/mpc_calib_nodes.bin"))
    ap.add_argument("--out", type=Path, default=Path("work/reports/phase4d_mpc_calib_analysis.json"))
    args = ap.parse_args()

    data = load_dataset(args.data)
    print(f"[calibrate_mpc] Loaded {len(data)} exact-labeled internal Chance nodes from {args.data}")

    ks = data["nr"].astype(int) + data["nb"].astype(int)
    kbs = np.where(ks <= 7, 0, np.where(ks <= 9, 1, 2))

    # Candidate (depth, shallow_depth) pairs: include same-parity (d-2, d-4) and d'=1/2
    candidate_shallow = {
        3: [1, 2],
        4: [1, 2],
        5: [1, 2, 3],
        6: [2, 3, 4],
        7: [2, 3, 5],
        8: [2, 3, 4, 6],
    }

    report = {
        "total_nodes": int(len(data)),
        "dataset": str(args.data),
        "buckets": {},
        "recommended_table": {},
    }

    print("\n=== Logit-Space Heavy-Tail Regression & Real-Window Cutoff Audit ===")
    for d in range(3, 9):
        for kb in range(3):
            mask = (data["depth"] == d) & (kbs == kb)
            sub = data[mask]
            if len(sub) < 20:
                continue
            print(f"\n--- depth={d}, {KB_NAMES[kb]} (n={len(sub)}, native={int(np.sum(sub['topup_flag']==0))}) ---")
            for ds in candidate_shallow[d]:
                res = analyze_pair(sub, d, ds)
                key = f"d{d}_s{ds}_{KB_NAMES[kb]}"
                report["buckets"][key] = res
                if not res["valid"]:
                    continue
                t01 = res["sim_tiers"]["balanced_p01"]
                t005 = res["sim_tiers"]["safe_p005"]
                t002 = res["sim_tiers"]["strict_p002"]
                print(
                    f"  d'={ds}: a={res['a']:.3f} b={res['b']:+.3f} r={res['corr']:.4f} "
                    f"mad={res['mad_sigma']:.3f} std={res['std_sigma']:.3f} kurt={res['excess_kurtosis']:5.1f} | "
                    f"p01(m={t01['m_lo']:.2f}/{t01['m_hi']:.2f}, cut={100*t01['cut_rate']:4.1f}%, fp={100*t01['false_cut_rate_given_cut']:.2f}%, ep={t01['exact_endpoint_violations']}) | "
                    f"p005(m={t005['m_lo']:.2f}/{t005['m_hi']:.2f}, cut={100*t005['cut_rate']:4.1f}%, fp={100*t005['false_cut_rate_given_cut']:.2f}%) | "
                    f"p002(cut={100*t002['cut_rate']:4.1f}%, fp={100*t002['false_cut_rate_given_cut']:.2f}%)"
                )

    # Select canonical shallow depth per depth (same-parity / optimal cost-accuracy):
    #   d=3 -> d'=1
    #   d=4 -> d'=2
    #   d=5 -> d'=1 (fast) or d'=3 (accurate) -> emit both in report!
    #   d=6 -> d'=2
    #   d=7 -> d'=3
    #   d=8 -> d'=4
    canonical_map = {3: 1, 4: 2, 5: 3, 6: 2, 7: 3, 8: 4}
    print("\n=== Recommended C++ Table (Same-Parity / Balanced Cost-Accuracy: 3->1, 4->2, 5->3, 6->2, 7->3, 8->4) ===")
    for tier in ["aggressive_p02", "balanced_p01", "safe_p005", "strict_p002", "ultra_p001"]:
        rows = []
        for d in range(3, 9):
            ds = canonical_map[d]
            for kb in range(3):
                key = f"d{d}_s{ds}_{KB_NAMES[kb]}"
                # Fallback to kb-1 if high-k deep bucket wasn't sampled (e.g. d=8 k=10..12)
                if key not in report["buckets"] or not report["buckets"][key].get("valid"):
                    fallback_kb = kb - 1
                    while fallback_kb >= 0:
                        fk = f"d{d}_s{ds}_{KB_NAMES[fallback_kb]}"
                        if fk in report["buckets"] and report["buckets"][fk].get("valid"):
                            key = fk
                            break
                        fallback_kb -= 1
                entry = report["buckets"][key]
                tr = entry["sim_tiers"][tier]
                rows.append({
                    "depth": d,
                    "k_bucket": kb,
                    "d_shallow": ds,
                    "a": entry["a"],
                    "b": entry["b"],
                    "m_lo": tr["m_lo"],
                    "m_hi": tr["m_hi"],
                    "source_key": key,
                })
        report["recommended_table"][tier] = rows

    args.out.parent.mkdir(parents=True, exist_ok=True)
    with args.out.open("w", encoding="utf-8") as f:
        json.dump(report, f, indent=2)
    print(f"\n[calibrate_mpc] Saved calibration analysis to {args.out}")


if __name__ == "__main__":
    main()
