#!/usr/bin/env python3
"""
Phase 4A Independent Leak-Free Evaluation & Real Search Diagnostics (tools/eval_phase4a_independent.py).

Performs four rigorous, leak-free checks on the frozen Phase 3 model (V2.1 H64):
  1. Generates 240 brand-new real games (independent seeds) between frozen V2_Phase3 and
     three diverse opponents (004_spamton_v7, 021_xuanwenjing_v1, V1_botzone), recording every move.
  2. Audits exact 8-way orbit overlap of root positions AND all non-terminal candidate children
     against BOTH the 3.84M value training set (distill_v21_dataset.npz) and the 1.65M ranking
     child orbits (ranking_tuples_v21.npz).
  3. Evaluates move regret on BOTH all moves AND the strictly-unseen-children subset using an
     independent deeper C++ exact oracle (H128_v21 + exact 4-ply + complete k<=4 TB, strict TT, MPC OFF)
     and compares V1_NNUE vs V2.1_H64 at 1-ply and 3-ply+TB4.
  4. Audits TB4 MAE on 200,000+ brand-new strictly unseen k<=4 states (0 overlap with value+ranking sets),
     and runs full 1.0s real search diagnostics (stop_reason, true nontrivial depth, aborted_nodes,
     eval_cache hit rate, timing) via diag_phase4a_search.exe.
"""

from __future__ import annotations

import concurrent.futures
import datetime
import json
import math
import random
import struct
import subprocess
import sys
import time
from pathlib import Path
from typing import Any, Dict, List, Tuple

import numpy as np

EWN_PRO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(EWN_PRO / "tools"))
sys.path.insert(0, str(EWN_PRO / "train"))

from bench_h2h_crn import (  # noqa: E402
    BLUE_REGION,
    RED_REGION,
    BotRunner,
    check_winner,
    decode_code,
    encode_layout,
    validate_and_apply_move,
)
from bridge_wrapper import EwnBridge  # noqa: E402

DISTILL_V21_DIR = EWN_PRO / "train" / "workspace" / "distill_v2_1"
DATASETS_DIR = EWN_PRO / "work" / "datasets"
REPORTS_DIR = EWN_PRO / "work" / "reports"
BOTS_DIR = EWN_PRO / "work" / "baselines" / "bots"
DIAG_EXE = EWN_PRO / "work" / "diag_phase4a_search.exe"

V1_NNUE = EWN_PRO / "train" / "workspace" / "distill" / "nnue" / "student_final_h64_screlu_b1.nnue"
H64_NNUE = DISTILL_V21_DIR / "student_v2_final.nnue"
H128_NNUE = DISTILL_V21_DIR / "student_v2_proto_b_h128_v21.nnue"
TB_K4 = EWN_PRO / "data" / "tb_k4.bin"


def play_recorded_game(task: Tuple[int, str, Dict[str, Any], Dict[str, Any], float, int]) -> Dict[str, Any]:
    game_id, opp_name, spec_red, spec_blue, time_limit_s, seed = task
    rng = random.Random(seed)
    dice_seq = [rng.randint(1, 6) for _ in range(256)]
    runners = [
        BotRunner(spec_red["exe"], spec_red["args"], spec_red["cwd"], spec_red["mode"]),
        BotRunner(spec_blue["exe"], spec_blue["args"], spec_blue["cwd"], spec_blue["mode"]),
    ]
    mover_names = [spec_red["name"], spec_blue["name"]]
    moves_log: List[Dict[str, Any]] = []
    try:
        codes = [0, 0]
        layouts = [[], []]
        for color in (0, 1):
            region = RED_REGION if color == 0 else BLUE_REGION
            resp = runners[color].query({"phase": "layout", "color": color, "region": region}, 2.0, is_layout=True)
            if "code" in resp:
                codes[color] = int(resp["code"])
                layouts[color] = decode_code(codes[color])
            else:
                layouts[color] = [int(x) for x in resp["layout"]]
                codes[color] = encode_layout(layouts[color])

        board = [[0] * 5 for _ in range(5)]
        for i, (r, c) in enumerate(RED_REGION):
            board[r][c] = layouts[0][i]
        for i, (r, c) in enumerate(BLUE_REGION):
            board[r][c] = -layouts[1][i]

        stm = 0
        last_move = (-1, -1, -1, -1)
        plies = 0
        while check_winner(board) < 0 and plies < 200:
            dice = dice_seq[plies]
            board_snap = [row[:] for row in board]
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
            x0, y0, x1, y1 = validate_and_apply_move(board, stm, dice, resp)
            moves_log.append(
                {
                    "ply": plies,
                    "color": stm,
                    "dice": dice,
                    "board_before": board_snap,
                    "move": [x0, y0, x1, y1],
                    "mover": mover_names[stm],
                }
            )
            last_move = (x0, y0, x1, y1)
            stm ^= 1
            plies += 1

        return {
            "game_id": game_id,
            "opponent": opp_name,
            "red": spec_red["name"],
            "blue": spec_blue["name"],
            "red_code": codes[0],
            "blue_code": codes[1],
            "winner": check_winner(board),
            "plies": plies,
            "moves": moves_log,
        }
    finally:
        runners[0].close()
        runners[1].close()


def generate_independent_games(out_json: Path, games_per_opp: int = 80, workers: int = 12) -> Dict[str, Any]:
    if out_json.exists():
        print(f"[Phase4A] Reusing cached independent games: {out_json}")
        return json.loads(out_json.read_text(encoding="utf-8"))

    cwd = str(EWN_PRO)
    v2_spec = {"name": "V2_Phase3_Frozen", "exe": str(BOTS_DIR / "v2_phase3_frozen.exe"), "args": [], "cwd": cwd, "mode": "auto"}
    opps = [
        ("004_spamton_v7", {"name": "004_spamton_v7", "exe": str(BOTS_DIR / "004_spamton_v7.exe"), "args": [], "cwd": cwd, "mode": "auto"}, 0.2),
        ("021_xuanwenjing_v1", {"name": "021_xuanwenjing_v1", "exe": str(BOTS_DIR / "021_xuanwenjing_v1.exe"), "args": ["--time-ms", "150"], "cwd": cwd, "mode": "auto"}, 0.2),
        ("V1_botzone", {"name": "V1_botzone", "exe": str(BOTS_DIR / "v1_botzone.exe"), "args": [], "cwd": cwd, "mode": "auto"}, 0.2),
    ]

    tasks = []
    gid = 0
    base_seed = 20260410
    for opp_name, opp_spec, tl in opps:
        for i in range(games_per_opp):
            if i % 2 == 0:
                tasks.append((gid, opp_name, v2_spec, opp_spec, tl, base_seed + gid * 9973))
            else:
                tasks.append((gid, opp_name, opp_spec, v2_spec, tl, base_seed + gid * 9973))
            gid += 1

    print(f"[Phase4A] Generating {len(tasks)} independent real games ({games_per_opp} per opp, workers={workers})...", flush=True)
    t0 = time.perf_counter()
    games = []
    with concurrent.futures.ProcessPoolExecutor(max_workers=workers) as ex:
        for idx, g in enumerate(ex.map(play_recorded_game, tasks), 1):
            games.append(g)
            if idx % 40 == 0 or idx == len(tasks):
                print(f"  [{idx:3d}/{len(tasks)}] elapsed={time.perf_counter()-t0:.1f}s", flush=True)

    payload = {
        "schema_version": "ewn_v2_phase4a_indep_games_v1",
        "timestamp_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "seed": base_seed,
        "total_games": len(games),
        "total_moves": sum(len(g["moves"]) for g in games),
        "games": games,
    }
    out_json.parent.mkdir(parents=True, exist_ok=True)
    out_json.write_text(json.dumps(payload, separators=(",", ":")), encoding="utf-8")
    print(f"[Phase4A] Saved {payload['total_games']} games ({payload['total_moves']} moves) to {out_json}", flush=True)
    return payload


def board_to_pos(board: List[List[int]]) -> np.ndarray:
    pos = np.full((12,), -1, dtype=np.int8)
    for r in range(5):
        for c in range(5):
            v = int(board[r][c])
            sq = r * 5 + c
            if 1 <= v <= 6:
                pos[v - 1] = sq
            elif -6 <= v <= -1:
                pos[6 + (-v - 1)] = sq
    return pos


def run_cpp_oracle(pos: np.ndarray, stm: np.ndarray, dice: np.ndarray, nnue_path: Path, depth: int, tag: str) -> Tuple[np.ndarray, np.ndarray, np.ndarray]:
    tmp_in = DATASETS_DIR / f"_tmp_p4a_{tag}_in.bin"
    tmp_out = DATASETS_DIR / f"_tmp_p4a_{tag}_out.bin"
    n = len(stm)
    with open(tmp_in, "wb") as f:
        for i in range(n):
            f.write(pos[i].tobytes())
            f.write(struct.pack("<BBBB", int(stm[i]), int(dice[i]), 0, 0))
    cmd = [
        str(DIAG_EXE), "oracle", str(tmp_in), str(tmp_out),
        "--depth", str(depth),
        "--nnue", str(nnue_path),
        "--tb", str(TB_K4),
        "--threads", "12",
    ]
    subprocess.run(cmd, cwd=str(EWN_PRO), check=True)
    raw = tmp_out.read_bytes()
    mcnt = np.zeros((n,), dtype=np.uint8)
    best_idx = np.zeros((n,), dtype=np.uint8)
    qs = np.zeros((n, 6), dtype=np.float32)
    for i in range(n):
        m, bi, _, _ = struct.unpack_from("<BBBB", raw, i * 28)
        qv = struct.unpack_from("<6f", raw, i * 28 + 4)
        mcnt[i] = m
        best_idx[i] = bi
        qs[i] = qv
    tmp_in.unlink(missing_ok=True)
    tmp_out.unlink(missing_ok=True)
    return mcnt, best_idx, qs


def summarize_regret(oracle_q: np.ndarray, oracle_mc: np.ndarray, pred_best: np.ndarray, k_arr: np.ndarray, mask: np.ndarray) -> Dict[str, Any]:
    sel = np.where(mask & (oracle_mc >= 2))[0]
    if len(sel) == 0:
        return {"count": 0}

    def bucket_stats(idxs: np.ndarray) -> Dict[str, Any]:
        if len(idxs) == 0:
            return {"count": 0}
        regs = []
        exact = 0
        for i in idxs:
            mc = int(oracle_mc[i])
            qv = oracle_q[i, :mc]
            best_v = float(np.max(qv))
            chosen_v = float(qv[int(pred_best[i])])
            r = max(0.0, best_v - chosen_v)
            regs.append(r)
            if r <= 1e-6:
                exact += 1
        arr = np.asarray(regs, dtype=np.float64)
        return {
            "count": int(len(arr)),
            "mean_regret": round(float(arr.mean()), 6),
            "p95_regret": round(float(np.percentile(arr, 95)), 6),
            "exact_rate": round(exact / len(arr), 5),
            "gt_001_rate": round(float((arr > 0.01).mean()), 5),
            "gt_002_rate": round(float((arr > 0.02).mean()), 5),
            "gt_005_rate": round(float((arr > 0.05).mean()), 5),
        }

    out = {"overall": bucket_stats(sel), "by_bucket": {}}
    buckets = [
        ("k=12", k_arr == 12),
        ("k=10-11", (k_arr >= 10) & (k_arr <= 11)),
        ("k=8-9", (k_arr >= 8) & (k_arr <= 9)),
        ("k=6-7", (k_arr >= 6) & (k_arr <= 7)),
        ("k=5", k_arr == 5),
        ("k<=4", k_arr <= 4),
    ]
    for bname, bm in buckets:
        out["by_bucket"][bname] = bucket_stats(np.where(mask & (oracle_mc >= 2) & bm)[0])
    return out


def main() -> None:
    games_json = DATASETS_DIR / "phase4a_independent_games.json"
    games_data = generate_independent_games(games_json, games_per_opp=80, workers=12)

    # 1. Extract all moves from independent games
    pos_list, stm_list, dice_list, opp_list = [], [], [], []
    for g in games_data["games"]:
        for mv in g["moves"]:
            pos_list.append(board_to_pos(mv["board_before"]))
            stm_list.append(int(mv["color"]))
            dice_list.append(int(mv["dice"]))
            opp_list.append(g["opponent"])

    pos_all = np.asarray(pos_list, dtype=np.int8)
    stm_all = np.asarray(stm_list, dtype=np.uint8)
    dice_all = np.asarray(dice_list, dtype=np.uint8)
    k_all = (pos_all >= 0).sum(axis=1)
    n_moves = len(stm_all)
    print(f"[Phase4A] Extracted {n_moves:,} moves from {games_data['total_games']} independent games.", flush=True)

    # 2. Load training & ranking orbit sets for strict leak audit
    print("[Phase4A] Loading Phase 3 training & ranking orbits for overlap audit...", flush=True)
    tb_dir = EWN_PRO / "train" / "workspace" / "tb"
    bridge = EwnBridge(str(EWN_PRO / "build" / "ewn_bridge.dll"), tb_dir=str(tb_dir), num_threads=12)
    print(f"[Phase4A] EwnBridge initialized from {tb_dir} (tb_flags=0x{bridge.tb_flags:x})", flush=True)
    assert bridge.tb_flags >= 7, f"Incomplete TB loaded from {tb_dir} (tb_flags={bridge.tb_flags})"
    ds = np.load(DISTILL_V21_DIR / "distill_v21_dataset.npz")
    train_cpos = ds["train_cpos"]
    train_key_set = set(train_cpos[i].tobytes() for i in range(len(train_cpos)))

    rk = np.load(DISTILL_V21_DIR / "ranking_tuples_v21.npz")
    rk_mcnt = rk["mcnt"]
    rk_cpos = rk["child_pos"]
    rk_cstm = rk["child_stm"]
    rk_cwin = rk["child_win"]
    # Collect all non-terminal ranking child canonical orbits in batches
    rank_child_p, rank_child_s = [], []
    for slot in range(6):
        m = (rk_mcnt > slot) & (rk_cwin[:, slot] == 0)
        if np.any(m):
            rank_child_p.append(rk_cpos[m, slot])
            rank_child_s.append(rk_cstm[m, slot])
    rcp_all = np.concatenate(rank_child_p, axis=0)
    rcs_all = np.concatenate(rank_child_s, axis=0)
    rank_c8, _ = bridge.canonicalize_8way_batch(rcp_all, rcs_all)
    rank_key_set = set(rank_c8[i].tobytes() for i in range(len(rank_c8)))
    all_seen_keys = train_key_set | rank_key_set
    print(
        f"[Phase4A] Loaded seen orbits: value_train={len(train_key_set):,}, "
        f"rank_children={len(rank_key_set):,}, union={len(all_seen_keys):,}",
        flush=True,
    )

    # Audit independent games root + candidate children overlap
    root_c8, _ = bridge.canonicalize_8way_batch(pos_all, stm_all)
    root_hit_train = np.array([root_c8[i].tobytes() in train_key_set for i in range(n_moves)], dtype=bool)
    root_hit_any = np.array([root_c8[i].tobytes() in all_seen_keys for i in range(n_moves)], dtype=bool)

    sess = bridge.create_session()
    try:
        # Generate all legal moves and children via depth=1 expand+backup
        lp, ls = bridge.expand_batch_canon8(sess, pos_all, stm_all, depth=1, use_tb=False)
        lv = np.full((len(ls),), 0.5, dtype=np.float32)
        _, mc_all, mv_all, _ = bridge.backup_batch(sess, pos_all, stm_all, lv, dice_all)
    finally:
        bridge.destroy_session(sess)

    total_nt_children = 0
    hit_nt_children_train = 0
    hit_nt_children_any = 0
    move_any_child_hit_train = np.zeros((n_moves,), dtype=bool)
    move_any_child_hit_any = np.zeros((n_moves,), dtype=bool)

    for slot in range(6):
        vm = mc_all > slot
        if not np.any(vm):
            continue
        idxs = np.where(vm)[0]
        pk = pos_all[idxs].copy()
        sk = stm_all[idxs].copy()
        wk = bridge.step_games(pk, sk, mv_all[idxs, slot])
        nt = wk < 0
        if not np.any(nt):
            continue
        nt_idxs = idxs[nt]
        c8, _ = bridge.canonicalize_8way_batch(pk[nt], sk[nt])
        total_nt_children += len(nt_idxs)
        for j, mi in enumerate(nt_idxs):
            kb = c8[j].tobytes()
            if kb in train_key_set:
                hit_nt_children_train += 1
                move_any_child_hit_train[mi] = True
            if kb in all_seen_keys:
                hit_nt_children_any += 1
                move_any_child_hit_any[mi] = True

    strictly_unseen_mask = (~root_hit_any) & (~move_any_child_hit_any)
    overlap_audit = {
        "total_moves": int(n_moves),
        "unique_root_orbits": int(len(set(root_c8[i].tobytes() for i in range(n_moves)))),
        "root_hit_value_train": int(root_hit_train.sum()),
        "root_hit_any_seen": int(root_hit_any.sum()),
        "total_nonterminal_children": int(total_nt_children),
        "children_hit_value_train": int(hit_nt_children_train),
        "children_hit_any_seen": int(hit_nt_children_any),
        "moves_with_any_child_hit_any_seen": int(move_any_child_hit_any.sum()),
        "strictly_unseen_moves_count": int(strictly_unseen_mask.sum()),
        "strictly_unseen_moves_frac": round(float(strictly_unseen_mask.mean()), 5),
    }
    print(f"[Phase4A] Overlap audit: {json.dumps(overlap_audit)}", flush=True)

    # 3. 200,000+ strictly unseen TB4 MAE check (SE ~ 0.00007)
    print("[Phase4A] Auditing 200,000+ strictly unseen k<=4 TB states...", flush=True)
    tb_p, tb_s, tb_v = bridge.sample_tb_k4_batch(seed=20269999, count=260000)
    tb_c8, _ = bridge.canonicalize_8way_batch(tb_p, tb_s)
    unseen_tb_idx = []
    seen_tb_local = set()
    for i in range(len(tb_v)):
        kb = tb_c8[i].tobytes()
        if kb not in all_seen_keys and kb not in seen_tb_local:
            seen_tb_local.add(kb)
            unseen_tb_idx.append(i)
            if len(unseen_tb_idx) >= 200000:
                break
    u_idx = np.asarray(unseen_tb_idx, dtype=np.int64)
    u_pos, u_stm, u_val = tb_p[u_idx], tb_s[u_idx], tb_v[u_idx]
    h64_tb_pred = bridge.eval_nnue_file_batch(str(H64_NNUE), u_pos, u_stm, mode=0)
    h128_tb_pred = bridge.eval_nnue_file_batch(str(H128_NNUE), u_pos, u_stm, mode=0)
    v1_tb_pred = bridge.eval_nnue_file_batch(str(V1_NNUE), u_pos, u_stm, mode=0)
    err_h64 = np.abs(h64_tb_pred - u_val)
    err_h128 = np.abs(h128_tb_pred - u_val)
    err_v1 = np.abs(v1_tb_pred - u_val)
    tb4_200k_audit = {
        "unseen_unique_tb4_states": int(len(u_val)),
        "v1_nnue_mae": round(float(err_v1.mean()), 6),
        "v21_h64_mae": round(float(err_h64.mean()), 6),
        "v21_h64_se": round(float(err_h64.std(ddof=1) / math.sqrt(len(err_h64))), 6),
        "v21_h64_95ci": [
            round(float(err_h64.mean() - 1.96 * err_h64.std(ddof=1) / math.sqrt(len(err_h64))), 6),
            round(float(err_h64.mean() + 1.96 * err_h64.std(ddof=1) / math.sqrt(len(err_h64))), 6),
        ],
        "v21_h128_mae": round(float(err_h128.mean()), 6),
        "v21_h128_se": round(float(err_h128.std(ddof=1) / math.sqrt(len(err_h128))), 6),
    }
    print(f"[Phase4A] 200K Unseen TB4 audit: {json.dumps(tb4_200k_audit)}", flush=True)

    # 4. Independent Deep-Oracle Regret (Oracle = H128_v21 exact d=4 + complete TB4, strict TT, MPC OFF)
    print("[Phase4A] Computing independent deep Oracle (H128_v21 exact d=4 + TB4) and model comparisons...", flush=True)
    ora_mc, ora_best, ora_q = run_cpp_oracle(pos_all, stm_all, dice_all, H128_NNUE, depth=4, tag="ora_h128_d4")
    _, v1_d1_best, _ = run_cpp_oracle(pos_all, stm_all, dice_all, V1_NNUE, depth=1, tag="v1_d1")
    _, h64_d1_best, _ = run_cpp_oracle(pos_all, stm_all, dice_all, H64_NNUE, depth=1, tag="h64_d1")
    _, v1_d3_best, _ = run_cpp_oracle(pos_all, stm_all, dice_all, V1_NNUE, depth=3, tag="v1_d3")
    _, h64_d3_best, _ = run_cpp_oracle(pos_all, stm_all, dice_all, H64_NNUE, depth=3, tag="h64_d3")
    _, h64_d4_best, _ = run_cpp_oracle(pos_all, stm_all, dice_all, H64_NNUE, depth=4, tag="h64_d4")

    all_mask = np.ones((n_moves,), dtype=bool)
    regret_results = {
        "oracle_description": "H128_v21 + exact d=4 + complete k<=4 TB (strict_exact_depth_tt=true, MPC OFF)",
        "all_independent_moves": {
            "V1_NNUE_1ply": summarize_regret(ora_q, ora_mc, v1_d1_best, k_all, all_mask),
            "V21_H64_1ply": summarize_regret(ora_q, ora_mc, h64_d1_best, k_all, all_mask),
            "V1_NNUE_3ply_TB4": summarize_regret(ora_q, ora_mc, v1_d3_best, k_all, all_mask),
            "V21_H64_3ply_TB4": summarize_regret(ora_q, ora_mc, h64_d3_best, k_all, all_mask),
            "V21_H64_4ply_TB4": summarize_regret(ora_q, ora_mc, h64_d4_best, k_all, all_mask),
        },
        "strictly_unseen_children_subset": {
            "V1_NNUE_1ply": summarize_regret(ora_q, ora_mc, v1_d1_best, k_all, strictly_unseen_mask),
            "V21_H64_1ply": summarize_regret(ora_q, ora_mc, h64_d1_best, k_all, strictly_unseen_mask),
            "V1_NNUE_3ply_TB4": summarize_regret(ora_q, ora_mc, v1_d3_best, k_all, strictly_unseen_mask),
            "V21_H64_3ply_TB4": summarize_regret(ora_q, ora_mc, h64_d3_best, k_all, strictly_unseen_mask),
            "V21_H64_4ply_TB4": summarize_regret(ora_q, ora_mc, h64_d4_best, k_all, strictly_unseen_mask),
        },
    }

    # 5. Real 1.0s Search Diagnostics on 200 stratified independent moves
    print("[Phase4A] Running real 1.0s search diagnostics on 200 stratified independent moves...", flush=True)
    rng = np.random.default_rng(20260415)
    diag_idxs = []
    for cond, target_n in [
        (k_all >= 10, 60),
        ((k_all >= 8) & (k_all <= 9), 50),
        ((k_all >= 6) & (k_all <= 7), 50),
        (k_all == 5, 25),
        (k_all <= 4, 15),
    ]:
        pool = np.where(cond)[0]
        take = min(len(pool), target_n)
        if take > 0:
            diag_idxs.extend(rng.choice(pool, size=take, replace=False).tolist())
    diag_idxs = np.asarray(diag_idxs, dtype=np.int64)
    diag_in = DATASETS_DIR / "_tmp_p4a_diag_in.bin"
    diag_out = REPORTS_DIR / "_tmp_p4a_diag_1000ms.json"
    if not diag_out.exists():
        with open(diag_in, "wb") as f:
            for i in diag_idxs:
                f.write(pos_all[i].tobytes())
                f.write(struct.pack("<BBBB", int(stm_all[i]), int(dice_all[i]), 0, 0))
        subprocess.run(
            [str(DIAG_EXE), "diag", str(diag_in), str(diag_out), "--time-ms", "1000", "--nnue", str(H64_NNUE), "--tb", str(TB_K4)],
            cwd=str(EWN_PRO),
            check=True,
        )
    raw_diag_txt = diag_out.read_text(encoding="utf-8").replace("\\", "/")
    diag_json = json.loads(raw_diag_txt)
    diag_in.unlink(missing_ok=True)
    diag_out.unlink(missing_ok=True)

    # Save consolidated report
    report = {
        "schema_version": "ewn_v2_phase4a_indep_eval_v1",
        "timestamp_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "games_dataset": str(games_json),
        "overlap_audit": overlap_audit,
        "tb4_200k_unseen_audit": tb4_200k_audit,
        "independent_regret_eval": regret_results,
        "search_diagnostics_1000ms": diag_json,
    }
    out_report = REPORTS_DIR / "phase4a_independent_eval.json"
    out_report.write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
    print(f"[Phase4A] Saved independent evaluation & diagnostics to {out_report}", flush=True)


if __name__ == "__main__":
    main()
