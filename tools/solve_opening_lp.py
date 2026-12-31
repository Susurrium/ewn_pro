#!/usr/bin/env python3
"""
Phase 4C Exact Zero-Sum LP Nash Solver & Exploitability Auditor (Design2.md Section 7.1).

Loads the full lossless 720x720 float32 opening payoff matrix M (where M[r, b] is Red's
exact win probability against Blue), verifies exact Klein 4-group symmetry {I, M, R, MR},
solves the exact zero-sum Nash equilibrium via SciPy HiGHS LP, audits Top-K orbit
truncation & re-optimized minimax pools, compares V1 / Orbit-16 / Opponent / New LP pools,
and exports Top-40 Red & Blue orbit candidates for H64 d=5 and H128 d=4 cross-checking.
"""

from __future__ import annotations

import argparse
import itertools
import json
from pathlib import Path
from typing import Dict, List, Tuple

import numpy as np
from scipy.optimize import linprog

ALL_PERMS = list(itertools.permutations([1, 2, 3, 4, 5, 6]))
PERM_TO_CODE = {p: i for i, p in enumerate(ALL_PERMS)}


def decode_code(code: int) -> Tuple[int, ...]:
    return ALL_PERMS[code]


def mirror_code(code: int) -> int:
    lay = ALL_PERMS[code]
    mir = (lay[0], lay[3], lay[5], lay[1], lay[4], lay[2])
    return PERM_TO_CODE[mir]


def reverse_code(code: int) -> int:
    lay = ALL_PERMS[code]
    rev = tuple(7 - x for x in lay)
    return PERM_TO_CODE[rev]


def mirror_reverse_code(code: int) -> int:
    return mirror_code(reverse_code(code))


# Current V1 pools from src/core/opening.cpp
V1_RED_POOL: List[Tuple[int, float]] = [
    (635, 0.1546), (697, 0.1546),
    (611, 0.1385), (703, 0.1385),
    (  2, 0.0615), ( 91, 0.0615),
    (606, 0.0533), (643, 0.0533),
    (  4, 0.0493), (115, 0.0493),
    (653, 0.0428), (705, 0.0428),
]

V1_BLUE_POOL: List[Tuple[int, float]] = [
    (  2, 0.1760), ( 91, 0.1760),
    (628, 0.0869), (717, 0.0869),
    (635, 0.0733), (697, 0.0733),
    ( 77, 0.0690), (107, 0.0690),
    ( 23, 0.0519), ( 78, 0.0519),
    ( 22, 0.0429), ( 84, 0.0429),
]


def pool_to_vec720(entries: List[Tuple[int, float]]) -> np.ndarray:
    v = np.zeros(720, dtype=np.float64)
    for code, w in entries:
        v[code] += float(w)
    s = v.sum()
    if s <= 0:
        raise ValueError("Empty pool")
    return v / s


def build_orbits() -> Tuple[List[int], List[Tuple[int, int, int, int]], np.ndarray]:
    orb_reps: List[int] = []
    orb_members: List[Tuple[int, int, int, int]] = []
    code_to_orb = np.full(720, -1, dtype=np.int32)
    for c in range(720):
        mc = mirror_code(c)
        rc = reverse_code(c)
        mrc = mirror_reverse_code(c)
        if c <= mc and c <= rc and c <= mrc:
            oid = len(orb_reps)
            orb_reps.append(c)
            members = (c, mc, rc, mrc)
            assert len(set(members)) == 4, f"Unexpected orbit size for {c}: {members}"
            orb_members.append(members)
            for m in members:
                code_to_orb[m] = oid
    assert len(orb_reps) == 180
    assert np.all(code_to_orb >= 0)
    return orb_reps, orb_members, code_to_orb


def verify_klein4_symmetry(M720: np.ndarray) -> float:
    map_m = np.array([mirror_code(c) for c in range(720)], dtype=np.int32)
    map_r = np.array([reverse_code(c) for c in range(720)], dtype=np.int32)
    map_mr = np.array([mirror_reverse_code(c) for c in range(720)], dtype=np.int32)
    err_m = float(np.max(np.abs(M720 - M720[np.ix_(map_m, map_m)])))
    err_r = float(np.max(np.abs(M720 - M720[np.ix_(map_r, map_r)])))
    err_mr = float(np.max(np.abs(M720 - M720[np.ix_(map_mr, map_mr)])))
    return max(err_m, err_r, err_mr)


def build_orbit_matrix(M720: np.ndarray, orb_reps: List[int], orb_members: List[Tuple[int, int, int, int]]) -> np.ndarray:
    """M_orb[o_r, o_b] = 1/4 * sum_{g in G} M720[r0(o_r), g(b0(o_b))]."""
    M = np.zeros((180, 180), dtype=np.float64)
    for ir, r0 in enumerate(orb_reps):
        row = M720[r0]
        for ib, members in enumerate(orb_members):
            M[ir, ib] = 0.25 * (row[members[0]] + row[members[1]] + row[members[2]] + row[members[3]])
    return M


def solve_red_lp(M_sub: np.ndarray) -> Tuple[np.ndarray, float]:
    """
    Maximize v s.t. p^T M_sub >= v * 1^T, sum(p) = 1, p >= 0.
    M_sub has shape (n_rows, n_cols).
    """
    n_rows, n_cols = M_sub.shape
    # Variables: x = [p_0, ..., p_{n_rows-1}, v]
    c = np.zeros(n_rows + 1, dtype=np.float64)
    c[-1] = -1.0  # minimize -v

    # -M_sub^T p + v <= 0
    A_ub = np.empty((n_cols, n_rows + 1), dtype=np.float64)
    A_ub[:, :n_rows] = -M_sub.T
    A_ub[:, n_rows] = 1.0
    b_ub = np.zeros(n_cols, dtype=np.float64)

    A_eq = np.zeros((1, n_rows + 1), dtype=np.float64)
    A_eq[0, :n_rows] = 1.0
    b_eq = np.array([1.0], dtype=np.float64)

    bounds = [(0.0, 1.0)] * n_rows + [(0.0, 1.0)]
    res = linprog(c, A_ub=A_ub, b_ub=b_ub, A_eq=A_eq, b_eq=b_eq, bounds=bounds, method="highs")
    if not res.success:
        raise RuntimeError(f"Red LP failed: {res.message}")
    p = np.maximum(res.x[:n_rows], 0.0)
    p /= p.sum()
    v = float(res.x[n_rows])
    return p, v


def solve_blue_lp(M_sub: np.ndarray) -> Tuple[np.ndarray, float]:
    """
    Minimize w s.t. M_sub q <= w * 1, sum(q) = 1, q >= 0.
    M_sub has shape (n_rows, n_cols).
    """
    n_rows, n_cols = M_sub.shape
    # Variables: y = [q_0, ..., q_{n_cols-1}, w]
    c = np.zeros(n_cols + 1, dtype=np.float64)
    c[-1] = 1.0  # minimize w

    # M_sub q - w <= 0
    A_ub = np.empty((n_rows, n_cols + 1), dtype=np.float64)
    A_ub[:, :n_cols] = M_sub
    A_ub[:, n_cols] = -1.0
    b_ub = np.zeros(n_rows, dtype=np.float64)

    A_eq = np.zeros((1, n_cols + 1), dtype=np.float64)
    A_eq[0, :n_cols] = 1.0
    b_eq = np.array([1.0], dtype=np.float64)

    bounds = [(0.0, 1.0)] * n_cols + [(0.0, 1.0)]
    res = linprog(c, A_ub=A_ub, b_ub=b_ub, A_eq=A_eq, b_eq=b_eq, bounds=bounds, method="highs")
    if not res.success:
        raise RuntimeError(f"Blue LP failed: {res.message}")
    q = np.maximum(res.x[:n_cols], 0.0)
    q /= q.sum()
    w = float(res.x[n_cols])
    return q, w


def orb_dist_to_vec720(w_orb: np.ndarray, orb_members: List[Tuple[int, int, int, int]]) -> np.ndarray:
    v = np.zeros(720, dtype=np.float64)
    for oid, w in enumerate(w_orb):
        if w > 0.0:
            for c in orb_members[oid]:
                v[c] = 0.25 * w
    return v / v.sum()


def evaluate_red_strategy(
    name: str,
    p720: np.ndarray,
    M720: np.ndarray,
    v_nash: float,
    ref_blue_pools: Dict[str, np.ndarray],
) -> Dict:
    col_pay = p720 @ M720  # Red winrate vs each Blue code 0..719
    worst_b = int(np.argmin(col_pay))
    v_red = float(col_pay[worst_b])
    avg_unif = float(np.mean(col_pay))
    vs_refs = {k: float(col_pay @ q) for k, q in ref_blue_pools.items()}
    return {
        "name": name,
        "support_codes": int(np.sum(p720 > 1e-9)),
        "v_red_minimax": v_red,
        "exploitability_vs_nash": float(v_nash - v_red),
        "worst_blue_code": worst_b,
        "worst_blue_layout": list(decode_code(worst_b)),
        "avg_vs_uniform720": avg_unif,
        "vs_blue_pools": vs_refs,
    }


def evaluate_blue_strategy(
    name: str,
    q720: np.ndarray,
    M720: np.ndarray,
    v_nash: float,
    ref_red_pools: Dict[str, np.ndarray],
) -> Dict:
    row_pay = M720 @ q720  # Red winrate for each Red code 0..719
    worst_r = int(np.argmax(row_pay))
    v_blue_red_cap = float(row_pay[worst_r])
    blue_minimax = 1.0 - v_blue_red_cap
    avg_blue_unif = 1.0 - float(np.mean(row_pay))
    vs_refs = {k: float(1.0 - (p @ row_pay)) for k, p in ref_red_pools.items()}
    return {
        "name": name,
        "support_codes": int(np.sum(q720 > 1e-9)),
        "v_blue_red_cap": v_blue_red_cap,
        "blue_minimax_winrate": blue_minimax,
        "exploitability_vs_nash": float(v_blue_red_cap - v_nash),
        "worst_red_code": worst_r,
        "worst_red_layout": list(decode_code(worst_r)),
        "avg_blue_vs_uniform720": avg_blue_unif,
        "blue_winrate_vs_red_pools": vs_refs,
    }


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--matrix", required=True, help="Path to 720x720 float32 binary matrix")
    ap.add_argument("--out-json", required=True, help="Path to write full LP & exploitability audit JSON")
    ap.add_argument("--out-candidates", default="", help="Optional directory to export Top-40 candidate lists")
    ap.add_argument("--opponent-pools", default="", help="Optional JSON of named opponent pools")
    args = ap.parse_args()

    mat_path = Path(args.matrix)
    M720 = np.fromfile(mat_path, dtype=np.float32).reshape(720, 720).astype(np.float64)
    meta_path = Path(str(mat_path) + ".meta.json")
    meta = json.loads(meta_path.read_text(encoding="utf-8")) if meta_path.exists() else {}

    sym_err = verify_klein4_symmetry(M720)
    print(f"[LP] Loaded {mat_path} shape={M720.shape} Klein-4 max_sym_err={sym_err:.3e}")
    if sym_err > 1e-6:
        raise RuntimeError(f"Matrix failed Klein-4 symmetry check: {sym_err}")

    orb_reps, orb_members, code_to_orb = build_orbits()
    M180 = build_orbit_matrix(M720, orb_reps, orb_members)

    p_orb, v_red_180 = solve_red_lp(M180)
    q_orb, v_blue_180 = solve_blue_lp(M180)
    p720_nash = orb_dist_to_vec720(p_orb, orb_members)
    q720_nash = orb_dist_to_vec720(q_orb, orb_members)

    # Direct full 720x720 verification
    v_red_720 = float(np.min(p720_nash @ M720))
    v_blue_720 = float(np.max(M720 @ q720_nash))
    game_val = float(p720_nash @ M720 @ q720_nash)
    gap_720 = v_blue_720 - v_red_720

    red_supp = [(int(i), float(p_orb[i])) for i in np.argsort(-p_orb) if p_orb[i] > 1e-7]
    blue_supp = [(int(i), float(q_orb[i])) for i in np.argsort(-q_orb) if q_orb[i] > 1e-7]

    print(f"[LP] Exact 720x720 Nash Equilibrium (SciPy HiGHS):")
    print(f"     Game Value (Red) = {game_val*100:.4f}% | Blue = {(1-game_val)*100:.4f}%")
    print(f"     V_red = {v_red_720*100:.4f}% | V_blue_cap = {v_blue_720*100:.4f}% | Gap = {gap_720:.3e}")
    print(f"     Support orbits: Red={len(red_supp)} ({len(red_supp)*4} codes), Blue={len(blue_supp)} ({len(blue_supp)*4} codes)")

    # Print exact LP support tables
    print("\n=== RED LP Nash Support (4-group orbits) ===")
    for oid, w in red_supp:
        r0 = orb_reps[oid]
        mems = orb_members[oid]
        avg_u = float(np.mean(M180[oid]))
        worst = float(np.min(M180[oid]))
        print(f"  orb={oid:3d} codes={mems} lay={list(decode_code(r0))} w={w:.5f} (each={w/4:.5f}) avg_unif={avg_u*100:.3f}% pure_min={worst*100:.3f}%")

    print("\n=== BLUE LP Nash Support (4-group orbits) ===")
    for oid, w in blue_supp:
        b0 = orb_reps[oid]
        mems = orb_members[oid]
        avg_u = 1.0 - float(np.mean(M180[:, oid]))
        worst = 1.0 - float(np.max(M180[:, oid]))
        print(f"  orb={oid:3d} codes={mems} lay={list(decode_code(b0))} w={w:.5f} (each={w/4:.5f}) blue_avg_unif={avg_u*100:.3f}% blue_pure_min={worst*100:.3f}%")

    # Named reference pools
    p720_v1 = pool_to_vec720(V1_RED_POOL)
    q720_v1 = pool_to_vec720(V1_BLUE_POOL)
    orb16_id = int(code_to_orb[16])
    orb16_mems = orb_members[orb16_id]
    q720_orb16 = pool_to_vec720([(c, 0.25) for c in orb16_mems])
    p720_orb16 = pool_to_vec720([(c, 0.25) for c in orb16_mems])

    ref_red_pools: Dict[str, np.ndarray] = {
        "LP_Full_Red": p720_nash,
        "V1_Red": p720_v1,
        "Uniform_720": np.full(720, 1.0 / 720.0),
    }
    ref_blue_pools: Dict[str, np.ndarray] = {
        "LP_Full_Blue": q720_nash,
        "V1_Blue": q720_v1,
        "Orbit16_Uniform": q720_orb16,
        "Uniform_720": np.full(720, 1.0 / 720.0),
    }

    if args.opponent_pools:
        opp_data = json.loads(Path(args.opponent_pools).read_text(encoding="utf-8"))
        for name, spec in opp_data.items():
            if "red" in spec and spec["red"]:
                ref_red_pools[name + "_Red"] = pool_to_vec720([(int(c), float(w)) for c, w in spec["red"]])
            if "blue" in spec and spec["blue"]:
                ref_blue_pools[name + "_Blue"] = pool_to_vec720([(int(c), float(w)) for c, w in spec["blue"]])

    # Audit Top-K truncation & re-optimization
    ks = [1, 2, 3, 4, 5, 6, 8, 10, 12]
    red_trunc_audit = []
    blue_trunc_audit = []

    red_order_lp = [oid for oid, _ in red_supp]
    # Extend with best remaining by worst-case payoff vs Nash if needed
    red_nash_val = M180 @ q_orb
    for oid in np.argsort(-red_nash_val):
        if int(oid) not in red_order_lp:
            red_order_lp.append(int(oid))

    blue_order_lp = [oid for oid, _ in blue_supp]
    blue_nash_val = p_orb @ M180
    for oid in np.argsort(blue_nash_val):
        if int(oid) not in blue_order_lp:
            blue_order_lp.append(int(oid))

    print("\n=== RED Top-K Orbit Truncation & Re-Opt Audit ===")
    for k in ks:
        if k > len(red_supp) and k > 12:
            continue
        chosen = red_order_lp[:k]
        # 1) Renormalized LP weights (when all in support)
        w_renorm = np.zeros(180, dtype=np.float64)
        for oid in chosen:
            w_renorm[oid] = max(p_orb[oid], 1e-12)
        w_renorm /= w_renorm.sum()
        ev_renorm = evaluate_red_strategy(f"Red_Top{k}_Renorm", orb_dist_to_vec720(w_renorm, orb_members), M720, game_val, ref_blue_pools)

        # 2) Re-optimized exact minimax over these k orbits vs ALL 180 opponent orbits
        p_sub, _ = solve_red_lp(M180[chosen, :])
        w_reopt = np.zeros(180, dtype=np.float64)
        for idx_i, oid in enumerate(chosen):
            w_reopt[oid] = p_sub[idx_i]
        ev_reopt = evaluate_red_strategy(f"Red_Top{k}_Reopt", orb_dist_to_vec720(w_reopt, orb_members), M720, game_val, ref_blue_pools)
        ev_reopt["orbits"] = [
            {"orb": int(oid), "codes": list(orb_members[oid]), "layout": list(decode_code(orb_reps[oid])), "weight": float(p_sub[idx_i])}
            for idx_i, oid in enumerate(chosen)
        ]
        red_trunc_audit.append({"k_orbits": k, "k_codes": 4 * k, "renorm": ev_renorm, "reopt": ev_reopt})
        print(
            f"  K={k:2d} ({4*k:2d} codes): "
            f"Renorm V_red={ev_renorm['v_red_minimax']*100:.4f}% (dGap={ev_renorm['exploitability_vs_nash']*100:.4f}%) | "
            f"Reopt V_red={ev_reopt['v_red_minimax']*100:.4f}% (dGap={ev_reopt['exploitability_vs_nash']*100:.4f}%) "
            f"vsUnif={ev_reopt['avg_vs_uniform720']*100:.3f}% vsV1B={ev_reopt['vs_blue_pools']['V1_Blue']*100:.3f}%"
        )

    print("\n=== BLUE Top-K Orbit Truncation & Re-Opt Audit ===")
    for k in ks:
        if k > len(blue_supp) and k > 12:
            continue
        chosen = blue_order_lp[:k]
        w_renorm = np.zeros(180, dtype=np.float64)
        for oid in chosen:
            w_renorm[oid] = max(q_orb[oid], 1e-12)
        w_renorm /= w_renorm.sum()
        ev_renorm = evaluate_blue_strategy(f"Blue_Top{k}_Renorm", orb_dist_to_vec720(w_renorm, orb_members), M720, game_val, ref_red_pools)

        q_sub, _ = solve_blue_lp(M180[:, chosen])
        w_reopt = np.zeros(180, dtype=np.float64)
        for idx_j, oid in enumerate(chosen):
            w_reopt[oid] = q_sub[idx_j]
        ev_reopt = evaluate_blue_strategy(f"Blue_Top{k}_Reopt", orb_dist_to_vec720(w_reopt, orb_members), M720, game_val, ref_red_pools)
        ev_reopt["orbits"] = [
            {"orb": int(oid), "codes": list(orb_members[oid]), "layout": list(decode_code(orb_reps[oid])), "weight": float(q_sub[idx_j])}
            for idx_j, oid in enumerate(chosen)
        ]
        blue_trunc_audit.append({"k_orbits": k, "k_codes": 4 * k, "renorm": ev_renorm, "reopt": ev_reopt})
        print(
            f"  K={k:2d} ({4*k:2d} codes): "
            f"Renorm BlueMin={ev_renorm['blue_minimax_winrate']*100:.4f}% (dGap={ev_renorm['exploitability_vs_nash']*100:.4f}%) | "
            f"Reopt BlueMin={ev_reopt['blue_minimax_winrate']*100:.4f}% (dGap={ev_reopt['exploitability_vs_nash']*100:.4f}%) "
            f"vsUnif={ev_reopt['avg_blue_vs_uniform720']*100:.3f}% vsV1R={ev_reopt['blue_winrate_vs_red_pools']['V1_Red']*100:.3f}%"
        )

    # Named comparisons
    named_red = [
        evaluate_red_strategy("LP_Full_Red", p720_nash, M720, game_val, ref_blue_pools),
        evaluate_red_strategy("V1_Red", p720_v1, M720, game_val, ref_blue_pools),
        evaluate_red_strategy(f"Orbit16_Uniform_{orb16_mems}", p720_orb16, M720, game_val, ref_blue_pools),
    ]
    for k, vec in ref_red_pools.items():
        if k not in ("LP_Full_Red", "V1_Red", "Uniform_720"):
            named_red.append(evaluate_red_strategy(k, vec, M720, game_val, ref_blue_pools))

    named_blue = [
        evaluate_blue_strategy("LP_Full_Blue", q720_nash, M720, game_val, ref_red_pools),
        evaluate_blue_strategy("V1_Blue", q720_v1, M720, game_val, ref_red_pools),
        evaluate_blue_strategy(f"Orbit16_Uniform_{orb16_mems}", q720_orb16, M720, game_val, ref_red_pools),
    ]
    for k, vec in ref_blue_pools.items():
        if k not in ("LP_Full_Blue", "V1_Blue", "Orbit16_Uniform", "Uniform_720"):
            named_blue.append(evaluate_blue_strategy(k, vec, M720, game_val, ref_red_pools))

    print("\n=== Named Pool Comparison (RED) ===")
    for item in named_red:
        print(
            f"  {item['name']:28s} V_red={item['v_red_minimax']*100:.3f}% "
            f"dGap={item['exploitability_vs_nash']*100:.3f}% "
            f"vsUnif={item['avg_vs_uniform720']*100:.3f}% "
            f"vsLP_B={item['vs_blue_pools']['LP_Full_Blue']*100:.3f}% "
            f"vsV1_B={item['vs_blue_pools']['V1_Blue']*100:.3f}%"
        )

    print("\n=== Named Pool Comparison (BLUE, Blue winrate %) ===")
    for item in named_blue:
        print(
            f"  {item['name']:28s} BlueMin={item['blue_minimax_winrate']*100:.3f}% "
            f"dGap={item['exploitability_vs_nash']*100:.3f}% "
            f"vsUnif={item['avg_blue_vs_uniform720']*100:.3f}% "
            f"vsLP_R={item['blue_winrate_vs_red_pools']['LP_Full_Red']*100:.3f}% "
            f"vsV1_R={item['blue_winrate_vs_red_pools']['V1_Red']*100:.3f}%"
        )

    # Top-40 candidate selection for Step 4 cross-check
    # Include: full LP support, V1 pool orbits, Orbit 16, opponent pool orbits, then fill by
    # best payoff vs Nash + pure minimax + avg vs uniform
    def select_top40_orbits(is_red: bool) -> List[int]:
        picked: List[int] = []
        seen = set()

        def add_orb(oid: int) -> None:
            if oid not in seen and len(picked) < 40:
                seen.add(oid)
                picked.append(oid)

        # 1. Full LP support
        for oid, _ in (red_supp if is_red else blue_supp):
            add_orb(oid)
        # 2. Orbit 16 & V1 orbits
        add_orb(orb16_id)
        for c, _ in (V1_RED_POOL if is_red else V1_BLUE_POOL):
            add_orb(int(code_to_orb[c]))
        # 3. Opponent pools
        pool_dict = ref_red_pools if is_red else ref_blue_pools
        for pname, vec in pool_dict.items():
            if pname in ("LP_Full_Red", "LP_Full_Blue", "Uniform_720"):
                continue
            for c in np.where(vec > 1e-6)[0]:
                add_orb(int(code_to_orb[int(c)]))
        # 4. Fill to 40 interleaving best vs Nash, best pure minimax, best avg vs uniform
        if is_red:
            rank_nash = list(np.argsort(-(M180 @ q_orb)))
            rank_min = list(np.argsort(-np.min(M180, axis=1)))
            rank_avg = list(np.argsort(-np.mean(M180, axis=1)))
        else:
            rank_nash = list(np.argsort(p_orb @ M180))
            rank_min = list(np.argsort(np.max(M180, axis=0)))
            rank_avg = list(np.argsort(np.mean(M180, axis=0)))
        for idx in range(180):
            add_orb(int(rank_nash[idx]))
            add_orb(int(rank_min[idx]))
            add_orb(int(rank_avg[idx]))
            if len(picked) >= 40:
                break
        return picked

    top40_red_orbs = select_top40_orbits(True)
    top40_blue_orbs = select_top40_orbits(False)

    if args.out_candidates:
        cdir = Path(args.out_candidates)
        cdir.mkdir(parents=True, exist_ok=True)
        top40_red_reps = [orb_reps[o] for o in top40_red_orbs]
        top40_blue_reps = [orb_reps[o] for o in top40_blue_orbs]
        top40_blue_4x = [c for o in top40_blue_orbs for c in orb_members[o]]
        top40_red_4x = [c for o in top40_red_orbs for c in orb_members[o]]
        (cdir / "top40_red_reps.txt").write_text(",".join(map(str, top40_red_reps)), encoding="utf-8")
        (cdir / "top40_blue_reps.txt").write_text(",".join(map(str, top40_blue_reps)), encoding="utf-8")
        (cdir / "top40_blue_4x.txt").write_text(",".join(map(str, top40_blue_4x)), encoding="utf-8")
        (cdir / "top40_red_4x.txt").write_text(",".join(map(str, top40_red_4x)), encoding="utf-8")
        (cdir / "top40_meta.json").write_text(
            json.dumps(
                {
                    "top40_red_orbs": top40_red_orbs,
                    "top40_red_reps": top40_red_reps,
                    "top40_red_members": [list(orb_members[o]) for o in top40_red_orbs],
                    "top40_blue_orbs": top40_blue_orbs,
                    "top40_blue_reps": top40_blue_reps,
                    "top40_blue_members": [list(orb_members[o]) for o in top40_blue_orbs],
                },
                indent=2,
            ),
            encoding="utf-8",
        )
        print(f"\n[LP] Exported Top-40 candidate lists to {cdir}")

    report = {
        "matrix_path": str(mat_path),
        "matrix_meta": meta,
        "klein4_max_sym_err": sym_err,
        "nash_exact": {
            "game_value_red": game_val,
            "game_value_blue": 1.0 - game_val,
            "v_red_minimax_720": v_red_720,
            "v_blue_red_cap_720": v_blue_720,
            "exploitability_gap_720": gap_720,
            "red_support_orbits": [
                {
                    "orb": oid,
                    "rep": orb_reps[oid],
                    "codes": list(orb_members[oid]),
                    "layout": list(decode_code(orb_reps[oid])),
                    "orbit_weight": w,
                    "code_weight": 0.25 * w,
                    "avg_vs_uniform": float(np.mean(M180[oid])),
                    "pure_minimax": float(np.min(M180[oid])),
                }
                for oid, w in red_supp
            ],
            "blue_support_orbits": [
                {
                    "orb": oid,
                    "rep": orb_reps[oid],
                    "codes": list(orb_members[oid]),
                    "layout": list(decode_code(orb_reps[oid])),
                    "orbit_weight": w,
                    "code_weight": 0.25 * w,
                    "blue_avg_vs_uniform": 1.0 - float(np.mean(M180[:, oid])),
                    "blue_pure_minimax": 1.0 - float(np.max(M180[:, oid])),
                }
                for oid, w in blue_supp
            ],
        },
        "orbit_16_info": {
            "orb": orb16_id,
            "codes": list(orb16_mems),
            "rep_layout": list(decode_code(orb_reps[orb16_id])),
            "code_16_layout": list(decode_code(16)),
        },
        "named_red_audit": named_red,
        "named_blue_audit": named_blue,
        "red_truncation_audit": red_trunc_audit,
        "blue_truncation_audit": blue_trunc_audit,
        "top40_red_orbs": top40_red_orbs,
        "top40_blue_orbs": top40_blue_orbs,
    }

    out_path = Path(args.out_json)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"[LP] Wrote exact LP Nash & exploitability audit to {out_path}")


if __name__ == "__main__":
    main()
