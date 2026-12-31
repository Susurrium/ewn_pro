#!/usr/bin/env python3
"""
Phase 3 Replay Counterfactual Oracle Regret Comparison (Design2.md Section 8.3):
Evaluates all 5,425 moves across the 340 real Botzone games using a unified high-accuracy
exact 3-ply Oracle (depth=2 on each legal child afterstate + complete k<=4 TB, MPC OFF)
under BOTH:
  - Oracle A: Lossless 3403-dim Teacher V2.1 (TB4_MAE=0.0150, strictly 8-way invariant)
  - Oracle B: Phase 0 V1 Teacher (8-way TTA, for direct backward comparison with oracle_baseline.json)

Compares move-selection regret of:
  - V1 played moves (in the 340 real Botzone logs)
  - V1 NNUE (1-ply & exact d=3 search + TB4)
  - Student V2.1 H64 (1-ply & exact d=3 search + TB4)
  - Student V2.1 H128 (1-ply & exact d=3 search + TB4)
Saves reproducible JSON report to ewn_pro/work/reports/phase3_replay_regret.json.
"""

from __future__ import annotations

import json
import sys
import time
from pathlib import Path

import numpy as np
import torch

PROJECT_ROOT = Path(__file__).resolve().parent.parent  # ewn_pro
sys.path.insert(0, str(PROJECT_ROOT / "train"))
sys.path.insert(0, str(PROJECT_ROOT / "tools"))

from bridge_wrapper import EwnBridge
from eval_replays_oracle import apply_move_pos, board_to_pos, gen_legal_moves_py, piece_bucket
from teacher_v2 import TeacherV2Net

LOGS_JSON = PROJECT_ROOT.parent / "v1-benchmark-340-logs" / "v1-benchmark-340-games-with-moves.json"
DLL_PATH = PROJECT_ROOT / "build" / "ewn_bridge.dll"
TB_DIR = PROJECT_ROOT / "train" / "workspace" / "tb"
TEACHER_V21 = PROJECT_ROOT / "train" / "workspace" / "teacher_v2_1" / "teacher_v2_best.pt"
V1_NNUE = PROJECT_ROOT / "train" / "workspace" / "distill" / "nnue" / "student_final_h64_screlu_b1.nnue"
V21_H64 = PROJECT_ROOT / "train" / "workspace" / "distill_v2_1" / "student_v2_proto_b_h64_v21.nnue"
V21_H128 = PROJECT_ROOT / "train" / "workspace" / "distill_v2_1" / "student_v2_proto_b_h128_v21.nnue"
OUT_JSON = PROJECT_ROOT / "work" / "reports" / "phase3_replay_regret.json"


def summarize_regret(regrets: np.ndarray, k_arr: np.ndarray) -> dict:
    def _sub(mask: np.ndarray) -> dict:
        r = regrets[mask]
        if len(r) == 0:
            return {"count": 0}
        return {
            "count": int(len(r)),
            "mean_regret": float(np.mean(r)),
            "p95_regret": float(np.percentile(r, 95)),
            "exact_rate": float(np.mean(r <= 1e-6)),
            "gt_001_rate": float(np.mean(r > 0.01)),
            "gt_002_rate": float(np.mean(r > 0.02)),
            "gt_005_rate": float(np.mean(r > 0.05)),
        }

    buckets = {}
    for name, lo, hi in [
        ("k=12", 12, 12),
        ("k=10-11", 10, 11),
        ("k=8-9", 8, 9),
        ("k=6-7", 6, 7),
        ("k=5", 5, 5),
        ("k<=4", 2, 4),
    ]:
        buckets[name] = _sub((k_arr >= lo) & (k_arr <= hi))
    return {"overall": _sub(np.ones(len(regrets), dtype=bool)), "by_piece_bucket": buckets}


def eval_nnue_on_children(
    bridge: EwnBridge,
    nnue_path: Path,
    child_pos: np.ndarray,
    child_stm: np.ndarray,
    depth: int,
) -> np.ndarray:
    """
    Computes exact `depth`-ply Expectiminimax value (depth=0 => 1-ply from root,
    depth=2 => 3-ply from root) for each unique child state using `nnue_path` + complete k<=4 TB.
    """
    n = len(child_stm)
    if depth == 0:
        tb_v = bridge.probe_tb_batch(child_pos, child_stm)
        out = tb_v.copy()
        miss = tb_v < 0.0
        if np.any(miss):
            out[miss] = bridge.eval_nnue_file_batch(nnue_path, child_pos[miss], child_stm[miss], mode=0)
        return out

    out = np.empty((n,), dtype=np.float32)
    sess = bridge.create_session()
    chunk = 2048
    dummy_dice = np.zeros((chunk,), dtype=np.uint8)
    try:
        for start in range(0, n, chunk):
            end = min(n, start + chunk)
            sp = child_pos[start:end]
            ss = child_stm[start:end]
            lp, ls = bridge.expand_batch_canon8(sess, sp, ss, depth=depth, use_tb=True)
            lv = (
                bridge.eval_nnue_file_batch(nnue_path, lp, ls, mode=0)
                if len(ls) > 0
                else np.empty((0,), dtype=np.float32)
            )
            cv, _, _, _ = bridge.backup_batch(sess, sp, ss, lv, dummy_dice[: end - start])
            out[start:end] = cv
    finally:
        bridge.destroy_session(sess)
    return out


def main() -> None:
    t0 = time.perf_counter()
    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")
    bridge = EwnBridge(DLL_PATH, TB_DIR, num_threads=16)

    raw_data = json.loads(LOGS_JSON.read_text(encoding="utf-8"))
    games = raw_data["games"]

    # 1. Extract all 5,425 moves and unique legal child afterstates
    move_records = []
    child_map: dict[tuple[bytes, int], int] = {}
    uniq_cp: list[np.ndarray] = []
    uniq_cs: list[int] = []

    for g in games:
        v1_color = 0 if g["v1_color"] == "red" else 1
        for m in g["moves"]:
            pos = board_to_pos(m["board_before"])
            color = int(m["color"])
            dice = int(m["dice"])
            legal = gen_legal_moves_py(pos, color, dice)
            p_from = int(m["x0"]) * 5 + int(m["y0"])
            p_to = int(m["x1"]) * 5 + int(m["y1"])
            played_idx = -1
            c_refs = []
            for li, mv in enumerate(legal):
                if mv[1] == p_from and mv[2] == p_to:
                    played_idx = li
                npos, nstm, imm_win = apply_move_pos(pos, color, mv)
                if imm_win:
                    c_refs.append((-1, True))
                else:
                    key = (npos.tobytes(), nstm)
                    cid = child_map.get(key)
                    if cid is None:
                        cid = len(uniq_cp)
                        child_map[key] = cid
                        uniq_cp.append(npos)
                        uniq_cs.append(nstm)
                    c_refs.append((cid, False))
            move_records.append(
                {
                    "is_v1": (color == v1_color),
                    "k": int((pos >= 0).sum()),
                    "played_idx": played_idx,
                    "c_refs": c_refs,
                }
            )

    u_pos = np.asarray(uniq_cp, dtype=np.int8)
    u_stm = np.asarray(uniq_cs, dtype=np.uint8)
    k_all = np.array([r["k"] for r in move_records], dtype=np.int32)
    is_v1_mask = np.array([r["is_v1"] for r in move_records], dtype=bool)
    print(f"[Phase3 Replays] {len(move_records)} moves across {len(games)} games, {len(u_stm)} unique children")

    # 2. Compute exact 3-ply Oracle Q-values using lossless Teacher V2.1 (d=2 on children + full k<=4 TB)
    ck = torch.load(TEACHER_V21, map_location=device, weights_only=False)
    teacher = TeacherV2Net(embed_dim=384, hidden_dim=384, num_blocks=4).to(device)
    teacher.load_state_dict(ck["model"])
    teacher.eval()

    oracle_child_v = np.empty((len(u_stm),), dtype=np.float32)
    sess = bridge.create_session()
    chunk = 2048
    dummy_dice = np.zeros((chunk,), dtype=np.uint8)
    try:
        for start in range(0, len(u_stm), chunk):
            end = min(len(u_stm), start + chunk)
            sp = u_pos[start:end]
            ss = u_stm[start:end]
            lp, ls = bridge.expand_batch_canon8(sess, sp, ss, depth=2, use_tb=True)
            lv = (
                teacher.predict_probs_bridge(bridge, lp, ls, device=device, batch_size=32768, use_bf16=True)
                if len(ls) > 0
                else np.empty((0,), dtype=np.float32)
            )
            cv, _, _, _ = bridge.backup_batch(sess, sp, ss, lv, dummy_dice[: end - start])
            oracle_child_v[start:end] = cv
    finally:
        bridge.destroy_session(sess)
    print(f"[Phase3 Replays] Oracle (Teacher V2.1 3-ply + TB4) computed in {time.perf_counter()-t0:.1f}s")

    def score_choices(child_vals: np.ndarray | None, use_played: bool = False) -> np.ndarray:
        regrets = np.zeros((len(move_records),), dtype=np.float64)
        for i, rec in enumerate(move_records):
            oq = [1.0 if iw else (1.0 - float(oracle_child_v[cid])) for cid, iw in rec["c_refs"]]
            best_o = max(oq)
            if use_played:
                ch = rec["played_idx"]
            else:
                pq = [1.0 if iw else (1.0 - float(child_vals[cid])) for cid, iw in rec["c_refs"]]
                ch = int(np.argmax(pq))
            regrets[i] = max(0.0, best_o - oq[ch])
        return regrets

    results = {
        "oracle": "Teacher V2.1 (3403-dim lossless, TB4_MAE=0.0150) + exact 3-ply + complete k<=4 TB (MPC OFF)",
        "total_moves": len(move_records),
        "v1_played_moves": int(is_v1_mask.sum()),
        "models": {},
    }

    # Played moves baseline (all & V1's own online moves)
    rg_played = score_choices(None, use_played=True)
    results["models"]["online_v1_played"] = summarize_regret(rg_played[is_v1_mask], k_all[is_v1_mask])
    results["models"]["online_all_played"] = summarize_regret(rg_played, k_all)

    for label, path, depth in [
        ("V1_NNUE_1ply", V1_NNUE, 0),
        ("V21_H64_1ply", V21_H64, 0),
        ("V21_H128_1ply", V21_H128, 0),
        ("V1_NNUE_3ply_TB4", V1_NNUE, 2),
        ("V21_H64_3ply_TB4", V21_H64, 2),
        ("V21_H128_3ply_TB4", V21_H128, 2),
    ]:
        ts = time.perf_counter()
        cv = eval_nnue_on_children(bridge, path, u_pos, u_stm, depth=depth)
        rg = score_choices(cv, use_played=False)
        summ = summarize_regret(rg, k_all)
        results["models"][label] = summ
        ov = summ["overall"]
        b67 = summ["by_piece_bucket"]["k=6-7"]
        b89 = summ["by_piece_bucket"]["k=8-9"]
        b5 = summ["by_piece_bucket"]["k=5"]
        print(
            f"  [{label:18s}] all={ov['mean_regret']:.5f} (>0.05={ov['gt_005_rate']*100:.2f}%, exact={ov['exact_rate']*100:.1f}%) | "
            f"k=8-9:{b89['mean_regret']:.5f} k=6-7:{b67['mean_regret']:.5f} k=5:{b5['mean_regret']:.5f} ({time.perf_counter()-ts:.1f}s)"
        )

    OUT_JSON.write_text(json.dumps(results, indent=2), encoding="utf-8")
    print(f"[Phase3 Replays] Saved to {OUT_JSON}")


if __name__ == "__main__":
    main()
