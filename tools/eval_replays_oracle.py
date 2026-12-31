#!/usr/bin/env python3
"""
Phase 0 Reproducible Counterfactual Oracle Replay Analyzer (tools/eval_replays_oracle.py).

Evaluates every move across the recorded Botzone benchmark games (e.g., 340 games / 5,425 moves)
by computing exact counterfactual Q*(s, a_i) for ALL legal moves a_i using:
  1. Immediate terminal win (1.0)
  2. Exact retrograde endgame tablebase (1v1, 2v1/1v2, 2v2, and 3v1/1v3 when loaded in ewn_bridge)
  3. Exact batched Expectiminimax expansion via ewn_bridge.dll (no MPC) + Teacher CUDA GPU leaves

Outputs a fully reproducible JSON report to work/reports/oracle_baseline.json (or --out).
"""

from __future__ import annotations

import argparse
import datetime
import json
import math
import platform
import statistics
import sys
import time
from collections import defaultdict
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

import numpy as np
import torch

SCRIPT_DIR = Path(__file__).resolve().parent
PROJECT_ROOT = SCRIPT_DIR.parent
TRAIN_DIR = PROJECT_ROOT / "train"
if str(TRAIN_DIR) not in sys.path:
    sys.path.insert(0, str(TRAIN_DIR))

from bridge_wrapper import EwnBridge  # noqa: E402
from teacher_model import TeacherTransformer  # noqa: E402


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


def board_to_pos(board: List[List[int]]) -> np.ndarray:
    """Convert 5x5 Botzone board (1..6 Red, -1..-6 Blue) to pos[12] int8 (-1 dead, 0..24 sq)."""
    pos = np.full(12, -1, dtype=np.int8)
    for r in range(5):
        for c in range(5):
            v = int(board[r][c])
            sq = r * 5 + c
            if 1 <= v <= 6:
                pos[v - 1] = sq
            elif -6 <= v <= -1:
                pos[6 + (-v - 1)] = sq
    return pos


def movable_indices(mask: int, dice: int) -> List[int]:
    d = dice - 1
    if (mask >> d) & 1:
        return [d]
    lo = -1
    for i in range(d - 1, -1, -1):
        if (mask >> i) & 1:
            lo = i
            break
    hi = -1
    for i in range(d + 1, 6):
        if (mask >> i) & 1:
            hi = i
            break
    res = []
    if lo >= 0:
        res.append(lo)
    if hi >= 0:
        res.append(hi)
    return res


def gen_legal_moves_py(pos: np.ndarray, color: int, dice: int) -> List[Tuple[int, int, int, int]]:
    """
    Returns list of (piece_id_0_11, from_sq, to_sq, captured_id_or_neg1).
    """
    mask = 0
    base = 0 if color == 0 else 6
    sq_to_p = {}
    for p in range(12):
        sq = int(pos[p])
        if sq >= 0:
            sq_to_p[sq] = p
            if base <= p < base + 6:
                mask |= 1 << (p - base)

    mov = movable_indices(mask, dice)
    dirs = ((0, 1), (1, 0), (1, 1)) if color == 0 else ((0, -1), (-1, 0), (-1, -1))
    out: List[Tuple[int, int, int, int]] = []
    for idx0 in mov:
        p = base + idx0
        sq = int(pos[p])
        r, c = divmod(sq, 5)
        for dr, dc in dirs:
            nr, nc = r + dr, c + dc
            if 0 <= nr < 5 and 0 <= nc < 5:
                nsq = nr * 5 + nc
                cap = sq_to_p.get(nsq, -1)
                out.append((p, sq, nsq, cap))
    return out


def apply_move_pos(pos: np.ndarray, color: int, move: Tuple[int, int, int, int]) -> Tuple[np.ndarray, int, bool]:
    """
    Returns (child_pos, child_stm, is_immediate_win).
    """
    p, _from_sq, to_sq, cap = move
    goal_sq = 24 if color == 0 else 0
    if to_sq == goal_sq:
        return pos, color ^ 1, True

    child = pos.copy()
    child[p] = to_sq
    if cap >= 0:
        child[cap] = -1
        # Check enemy elimination
        opp_base = 6 if color == 0 else 0
        if np.all(child[opp_base : opp_base + 6] < 0):
            return child, color ^ 1, True
    return child, color ^ 1, False


def eval_leaves_teacher(
    model: TeacherTransformer,
    leaf_pos: np.ndarray,
    leaf_stm: np.ndarray,
    device: torch.device,
    batch_size: int = 8192,
    use_bf16: bool = True,
    tta_8way: bool = False,
) -> np.ndarray:
    """Evaluate leaf states [N, 12], [N] using TeacherTransformer on CUDA/CPU."""
    n = len(leaf_stm)
    if n == 0:
        return np.empty((0,), dtype=np.float32)

    out = np.empty((n,), dtype=np.float32)
    amp_enabled = (device.type == "cuda") and use_bf16

    with torch.no_grad():
        for start in range(0, n, batch_size):
            end = min(n, start + batch_size)
            p_t = torch.from_numpy(leaf_pos[start:end]).to(device=device, dtype=torch.long)
            s_t = torch.from_numpy(leaf_stm[start:end]).to(device=device, dtype=torch.long)

            if not tta_8way:
                with torch.amp.autocast("cuda", dtype=torch.bfloat16, enabled=amp_enabled):
                    logits = model(p_t, s_t, augment=False)
                probs = torch.sigmoid(logits.float())
            else:
                # Canonical stm=RED first, then average probabilities across all 8 exact symmetries
                is_blue = s_t.to(torch.bool).unsqueeze(1)
                swapped = torch.cat([p_t[:, 6:12], p_t[:, 0:6]], dim=1)
                rotated = torch.where(swapped >= 0, 24 - swapped, swapped)
                p_base = torch.where(is_blue, rotated, p_t)
                zero_stm = torch.zeros_like(s_t)

                prob_sum = torch.zeros(end - start, device=device, dtype=torch.float32)
                for diag in (False, True):
                    if diag:
                        r = torch.div(p_base, 5, rounding_mode="floor")
                        c = p_base - r * 5
                        p_d = torch.where(p_base >= 0, c * 5 + r, p_base)
                    else:
                        p_d = p_base
                    for fr in (False, True):
                        p_my = torch.flip(p_d[:, 0:6], dims=[1]) if fr else p_d[:, 0:6]
                        for fb in (False, True):
                            p_op = torch.flip(p_d[:, 6:12], dims=[1]) if fb else p_d[:, 6:12]
                            p_sym = torch.cat([p_my, p_op], dim=1)
                            with torch.amp.autocast("cuda", dtype=torch.bfloat16, enabled=amp_enabled):
                                logits = model(p_sym, zero_stm, augment=False)
                            prob_sum += torch.sigmoid(logits.float())
                probs = prob_sum * 0.125

            probs = torch.clamp(probs, 1e-5, 1.0 - 1e-5)
            out[start:end] = probs.cpu().numpy()

    return out


def piece_bucket(total_pieces: int) -> str:
    if total_pieces == 12:
        return "k=12"
    if total_pieces >= 10:
        return "k=10-11"
    if total_pieces >= 8:
        return "k=8-9"
    if total_pieces >= 6:
        return "k=6-7"
    if total_pieces == 5:
        return "k=5"
    return "k<=4"


def ply_bucket(ply: int) -> str:
    if ply <= 4:
        return "ply_01-04"
    if ply <= 8:
        return "ply_05-08"
    if ply <= 12:
        return "ply_09-12"
    if ply <= 16:
        return "ply_13-16"
    return "ply_17+"


def summarize_records(records: List[Dict[str, Any]]) -> Dict[str, Any]:
    n = len(records)
    if n == 0:
        return {"count": 0}
    regrets = [r["regret"] for r in records]
    exact = sum(1 for r in records if r["regret"] <= 1e-6)
    gt_001 = sum(1 for r in records if r["regret"] > 0.01)
    gt_003 = sum(1 for r in records if r["regret"] > 0.03)
    gt_005 = sum(1 for r in records if r["regret"] > 0.05)
    gt_010 = sum(1 for r in records if r["regret"] > 0.10)
    missed_w1 = sum(1 for r in records if r["missed_win_in_1"])
    return {
        "count": n,
        "mean_regret": round(float(statistics.mean(regrets)), 6),
        "median_regret": round(percentile(regrets, 0.50), 6),
        "p90_regret": round(percentile(regrets, 0.90), 6),
        "p95_regret": round(percentile(regrets, 0.95), 6),
        "max_regret": round(float(max(regrets)), 6),
        "exact_match_rate": round(exact / n, 5),
        "rate_gt_0.01": round(gt_001 / n, 5),
        "rate_gt_0.03": round(gt_003 / n, 5),
        "rate_gt_0.05": round(gt_005 / n, 5),
        "rate_gt_0.10": round(gt_010 / n, 5),
        "count_gt_0.05": gt_005,
        "count_gt_0.10": gt_010,
        "missed_win_in_1": missed_w1,
    }


def group_summary(records: List[Dict[str, Any]], key_fn) -> Dict[str, Any]:
    buckets: Dict[str, List[Dict[str, Any]]] = defaultdict(list)
    for r in records:
        buckets[key_fn(r)].append(r)
    return {k: summarize_records(v) for k, v in sorted(buckets.items())}


def main() -> None:
    parser = argparse.ArgumentParser(description="Counterfactual Oracle replay analysis for EWN")
    parser.add_argument(
        "--logs",
        default=str(PROJECT_ROOT.parent / "v1-benchmark-340-logs" / "v1-benchmark-340-games-with-moves.json"),
        help="Path to benchmark games-with-moves JSON",
    )
    parser.add_argument(
        "--dll",
        default=str(PROJECT_ROOT / "build" / "ewn_bridge.dll"),
        help="Path to ewn_bridge.dll",
    )
    parser.add_argument(
        "--tb-dir",
        default=str(PROJECT_ROOT / "train" / "workspace" / "tb"),
        help="Path to endgame tablebase directory",
    )
    parser.add_argument(
        "--teacher",
        default=str(PROJECT_ROOT / "train" / "workspace" / "teacher" / "checkpoints" / "teacher_final.pt"),
        help="Path to Teacher PyTorch checkpoint",
    )
    parser.add_argument(
        "--oracle-depth",
        type=int,
        default=2,
        help="Search depth on each child afterstate (depth=2 on child => 3-ply from root)",
    )
    parser.add_argument("--tta-8way", action="store_true", help="Use 8-way TTA on Teacher leaf evaluation")
    parser.add_argument("--threads", type=int, default=16, help="C++ threads for bridge tree expansion")
    parser.add_argument("--chunk-size", type=int, default=2048, help="Child states per expansion chunk")
    parser.add_argument("--batch-size", type=int, default=8192, help="GPU batch size for Teacher inference")
    parser.add_argument(
        "--out",
        default=str(PROJECT_ROOT / "work" / "reports" / "oracle_baseline.json"),
        help="Output JSON report path",
    )
    parser.add_argument(
        "--dump-moves",
        default="",
        help="Optional path to dump per-move counterfactual Q values (.jsonl) for offline reuse",
    )
    args = parser.parse_args()

    t_start = time.perf_counter()
    logs_path = Path(args.logs).resolve()
    raw_data = json.loads(logs_path.read_text(encoding="utf-8"))
    games = raw_data["games"]
    print(f"[Oracle] Loaded {len(games)} games from {logs_path}")

    # 1. Extract all move entries and enumerate all legal child afterstates
    move_meta: List[Dict[str, Any]] = []
    # Unique deduplication table of non-terminal child afterstates: key = (pos_bytes, stm) -> idx
    child_key_to_idx: Dict[Tuple[bytes, int], int] = {}
    unique_child_pos: List[np.ndarray] = []
    unique_child_stm: List[int] = []

    for g in games:
        v1_color = 0 if g["v1_color"] == "red" else 1
        g_idx = g.get("global_index", -1)
        opp_name = g.get("opponent", "unknown")
        opp_rating = g.get("opponent_rating_2026_12_14", None)
        v1_win = bool(g.get("v1_win", False))

        for m in g["moves"]:
            board = m["board_before"]
            color = int(m["color"])
            dice = int(m["dice"])
            pos = board_to_pos(board)
            legal = gen_legal_moves_py(pos, color, dice)
            assert len(legal) >= 1, f"No legal moves in game {g_idx} ply {m['ply']}"

            played_from = int(m["x0"]) * 5 + int(m["y0"])
            played_to = int(m["x1"]) * 5 + int(m["y1"])
            played_idx = -1

            cand_refs: List[Tuple[int, bool]] = []  # (unique_child_idx or -1, is_immediate_win)
            has_enemy_cap = False
            has_friendly_cap = False
            played_enemy_cap = False
            played_friendly_cap = False
            mov_pieces = set()

            for ci, mv in enumerate(legal):
                p, fsq, tsq, cap = mv
                mov_pieces.add(p)
                if cap >= 0:
                    cap_side = 0 if cap < 6 else 1
                    if cap_side != color:
                        has_enemy_cap = True
                    else:
                        has_friendly_cap = True

                if fsq == played_from and tsq == played_to:
                    played_idx = ci
                    if cap >= 0:
                        cap_side = 0 if cap < 6 else 1
                        if cap_side != color:
                            played_enemy_cap = True
                        else:
                            played_friendly_cap = True

                cpos, cstm, is_win = apply_move_pos(pos, color, mv)
                if is_win:
                    cand_refs.append((-1, True))
                else:
                    key = (cpos.tobytes(), cstm)
                    uidx = child_key_to_idx.get(key)
                    if uidx is None:
                        uidx = len(unique_child_pos)
                        child_key_to_idx[key] = uidx
                        unique_child_pos.append(cpos)
                        unique_child_stm.append(cstm)
                    cand_refs.append((uidx, False))

            assert played_idx >= 0, (
                f"Played move ({m['x0']},{m['y0']})->({m['x1']},{m['y1']}) not in legal moves "
                f"at game {g_idx} ply {m['ply']}"
            )

            my_base = 0 if color == 0 else 6
            opp_base = 6 if color == 0 else 0
            my_pieces = int(np.sum(pos[my_base : my_base + 6] >= 0))
            opp_pieces = int(np.sum(pos[opp_base : opp_base + 6] >= 0))

            move_meta.append(
                {
                    "game_index": g_idx,
                    "opponent": opp_name,
                    "opponent_rating": opp_rating,
                    "v1_win": v1_win,
                    "role": "v1" if color == v1_color else "opponent",
                    "color": "red" if color == 0 else "blue",
                    "ply": int(m["ply"]),
                    "dice": dice,
                    "time_ms": float(m.get("time_ms", 0.0)),
                    "total_pieces": my_pieces + opp_pieces,
                    "my_pieces": my_pieces,
                    "opp_pieces": opp_pieces,
                    "num_legal": len(legal),
                    "dice_mode": "choice_2pieces" if len(mov_pieces) == 2 else "forced_piece",
                    "has_enemy_cap": has_enemy_cap,
                    "has_friendly_cap": has_friendly_cap,
                    "played_enemy_cap": played_enemy_cap,
                    "played_friendly_cap": played_friendly_cap,
                    "legal": legal,
                    "played_idx": played_idx,
                    "cand_refs": cand_refs,
                    "board_before": board,
                }
            )

    num_unique_children = len(unique_child_pos)
    print(
        f"[Oracle] Total moves: {len(move_meta)}, "
        f"unique non-terminal child afterstates: {num_unique_children}"
    )

    # 2. Load C++ bridge & PyTorch Teacher on CUDA
    bridge = EwnBridge(args.dll, tb_dir=args.tb_dir, num_threads=args.threads)
    print(f"[Oracle] ewn_bridge initialized (tb_flags={bridge.tb_flags}, threads={args.threads})")

    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")
    ckpt = torch.load(args.teacher, map_location=device, weights_only=False)
    model = TeacherTransformer(d_model=128, nhead=4, num_layers=4, ffn_dim=512).to(device)
    state_dict = ckpt["model"] if isinstance(ckpt, dict) and "model" in ckpt else ckpt
    model.load_state_dict(state_dict)
    model.eval()
    print(f"[Oracle] Loaded Teacher checkpoint {Path(args.teacher).name} on {device}")

    child_pos_arr = np.stack(unique_child_pos, axis=0).astype(np.int8)
    child_stm_arr = np.array(unique_child_stm, dtype=np.uint8)
    child_vals = np.empty((num_unique_children,), dtype=np.float32)
    child_is_tb = np.zeros((num_unique_children,), dtype=bool)

    # First probe exact TB for all unique child states
    tb_raw = bridge.probe_tb_batch(child_pos_arr, child_stm_arr)
    tb_hit_mask = tb_raw >= 0.0
    child_vals[tb_hit_mask] = tb_raw[tb_hit_mask]
    child_is_tb[tb_hit_mask] = True

    non_tb_indices = np.nonzero(~tb_hit_mask)[0]
    print(
        f"[Oracle] Exact TB hits on child afterstates: {int(tb_hit_mask.sum())}/{num_unique_children}; "
        f"expanding {len(non_tb_indices)} states at child depth={args.oracle_depth} "
        f"({args.oracle_depth + 1}-ply from root)..."
    )

    sess = bridge.create_session()
    total_leaves_evaluated = 0
    try:
        if args.oracle_depth == 0:
            sub_pos = child_pos_arr[non_tb_indices]
            sub_stm = child_stm_arr[non_tb_indices]
            vals = eval_leaves_teacher(
                model, sub_pos, sub_stm, device, batch_size=args.batch_size, tta_8way=args.tta_8way
            )
            child_vals[non_tb_indices] = vals
            total_leaves_evaluated += len(sub_stm)
        else:
            for start in range(0, len(non_tb_indices), args.chunk_size):
                end = min(len(non_tb_indices), start + args.chunk_size)
                idx_chunk = non_tb_indices[start:end]
                sub_pos = child_pos_arr[idx_chunk]
                sub_stm = child_stm_arr[idx_chunk]

                leaf_pos, leaf_stm = bridge.expand_batch(
                    sess, sub_pos, sub_stm, depth=args.oracle_depth, use_tb=True
                )
                total_leaves_evaluated += len(leaf_stm)
                leaf_vals = eval_leaves_teacher(
                    model, leaf_pos, leaf_stm, device, batch_size=args.batch_size, tta_8way=args.tta_8way
                )
                # Dummy dice=0 (we only need chance root_v = V*(child_afterstate))
                dummy_dice = np.zeros((len(idx_chunk),), dtype=np.uint8)
                root_v, _mc, _mv, _mq = bridge.backup_batch(
                    sess, sub_pos, sub_stm, leaf_vals, dummy_dice
                )
                child_vals[idx_chunk] = root_v
                if (start // args.chunk_size) % 5 == 0 or end == len(non_tb_indices):
                    print(
                        f"  [Oracle] Evaluated {end}/{len(non_tb_indices)} child states "
                        f"(cum leaves={total_leaves_evaluated:,}, elapsed={time.perf_counter()-t_start:.1f}s)"
                    )
    finally:
        bridge.destroy_session(sess)

    # 3. Compute per-move counterfactual Q values & regrets
    records: List[Dict[str, Any]] = []
    dump_f = open(args.dump_moves, "w", encoding="utf-8") if args.dump_moves else None

    for mm in move_meta:
        q_vals: List[float] = []
        all_exact_tb = True
        for uidx, is_win in mm["cand_refs"]:
            if is_win:
                q_vals.append(1.0)
            else:
                q_vals.append(float(1.0 - child_vals[uidx]))
                if not child_is_tb[uidx]:
                    all_exact_tb = False

        best_q = max(q_vals)
        best_idx = int(np.argmax(q_vals))
        played_q = q_vals[mm["played_idx"]]
        regret = max(0.0, best_q - played_q)
        has_win_in_1 = any(is_win for _u, is_win in mm["cand_refs"])
        missed_win_in_1 = has_win_in_1 and (played_q < 1.0 - 1e-6)

        if has_win_in_1:
            tactical_cat = "win_in_1"
        elif mm["has_enemy_cap"]:
            tactical_cat = "enemy_capture_avail"
        elif mm["has_friendly_cap"]:
            tactical_cat = "friendly_capture_avail"
        else:
            tactical_cat = "quiet"

        rec = {
            "game_index": mm["game_index"],
            "opponent": mm["opponent"],
            "opponent_rating": mm["opponent_rating"],
            "v1_win": mm["v1_win"],
            "role": mm["role"],
            "color": mm["color"],
            "ply": mm["ply"],
            "dice": mm["dice"],
            "time_ms": mm["time_ms"],
            "total_pieces": mm["total_pieces"],
            "my_pieces": mm["my_pieces"],
            "opp_pieces": mm["opp_pieces"],
            "piece_bucket": piece_bucket(mm["total_pieces"]),
            "ply_bucket": ply_bucket(mm["ply"]),
            "num_legal": mm["num_legal"],
            "is_forced": mm["num_legal"] == 1,
            "dice_mode": mm["dice_mode"],
            "tactical_cat": tactical_cat,
            "has_win_in_1": has_win_in_1,
            "missed_win_in_1": missed_win_in_1,
            "has_enemy_cap": mm["has_enemy_cap"],
            "has_friendly_cap": mm["has_friendly_cap"],
            "played_enemy_cap": mm["played_enemy_cap"],
            "played_friendly_cap": mm["played_friendly_cap"],
            "all_exact_tb": all_exact_tb,
            "best_q": round(best_q, 6),
            "played_q": round(played_q, 6),
            "regret": round(regret, 6),
            "played_move": mm["legal"][mm["played_idx"]],
            "best_move": mm["legal"][best_idx],
        }
        records.append(rec)

        if dump_f is not None:
            dump_row = dict(rec)
            dump_row["q_vals"] = [round(x, 6) for x in q_vals]
            dump_row["legal_moves"] = mm["legal"]
            dump_row["board_before"] = mm["board_before"]
            dump_f.write(json.dumps(dump_row, ensure_ascii=False) + "\n")

    if dump_f is not None:
        dump_f.close()

    # 4. Aggregate grouped reports
    all_non_forced = [r for r in records if not r["is_forced"]]
    all_non_trivial = [r for r in records if (not r["is_forced"]) and (not r["has_win_in_1"])]
    v1_all = [r for r in records if r["role"] == "v1"]
    v1_non_forced = [r for r in v1_all if not r["is_forced"]]
    opp_all = [r for r in records if r["role"] == "opponent"]
    opp_non_forced = [r for r in opp_all if not r["is_forced"]]

    def build_role_breakdown(sub: List[Dict[str, Any]]) -> Dict[str, Any]:
        return {
            "overall": summarize_records(sub),
            "by_piece_bucket": group_summary(sub, lambda r: r["piece_bucket"]),
            "by_ply_bucket": group_summary(sub, lambda r: r["ply_bucket"]),
            "by_color": group_summary(sub, lambda r: r["color"]),
            "by_dice_mode": group_summary(sub, lambda r: r["dice_mode"]),
            "by_tactical_cat": group_summary(sub, lambda r: r["tactical_cat"]),
            "by_exact_tb": group_summary(sub, lambda r: "exact_tb" if r["all_exact_tb"] else "search_teacher"),
            "by_opponent": group_summary(sub, lambda r: r["opponent"]),
        }

    top_v1_blunders = sorted(v1_all, key=lambda r: -r["regret"])[:30]

    elapsed_s = time.perf_counter() - t_start
    report = {
        "schema_version": "ewn_v2_oracle_report_v1",
        "timestamp_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "command": " ".join(sys.argv),
        "platform": {
            "os": platform.platform(),
            "python": platform.python_version(),
            "device": str(device),
            "gpu_name": torch.cuda.get_device_name(0) if device.type == "cuda" else "cpu",
        },
        "oracle_config": {
            "logs_path": str(logs_path),
            "teacher_checkpoint": str(Path(args.teacher).resolve()),
            "dll_path": str(Path(args.dll).resolve()),
            "tb_dir": str(Path(args.tb_dir).resolve()),
            "tb_flags": int(bridge.tb_flags),
            "oracle_child_depth": int(args.oracle_depth),
            "effective_root_plies": int(args.oracle_depth + 1),
            "mpc_enabled": False,
            "tta_8way": bool(args.tta_8way),
            "unique_child_states": int(num_unique_children),
            "exact_tb_child_hits": int(tb_hit_mask.sum()),
            "total_leaves_evaluated": int(total_leaves_evaluated),
            "elapsed_sec": round(elapsed_s, 2),
        },
        "counts": {
            "total_games": len(games),
            "total_moves": len(records),
            "non_forced_moves": len(all_non_forced),
            "non_trivial_choice_moves": len(all_non_trivial),
            "v1_moves": len(v1_all),
            "v1_non_forced_moves": len(v1_non_forced),
            "opponent_moves": len(opp_all),
            "opponent_non_forced_moves": len(opp_non_forced),
        },
        "all_moves": build_role_breakdown(records),
        "all_non_forced": build_role_breakdown(all_non_forced),
        "v1_all": build_role_breakdown(v1_all),
        "v1_non_forced": build_role_breakdown(v1_non_forced),
        "opponent_all": build_role_breakdown(opp_all),
        "opponent_non_forced": build_role_breakdown(opp_non_forced),
        "top_30_v1_blunders": top_v1_blunders,
    }

    out_path = Path(args.out).resolve()
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")

    print(f"\n[Oracle] Report saved to {out_path} ({elapsed_s:.1f}s)")
    print(f"  All moves ({len(records)}): mean_regret={report['all_moves']['overall']['mean_regret']:.5f}, "
          f"p90={report['all_moves']['overall']['p90_regret']:.5f}, "
          f">0.05={report['all_moves']['overall']['rate_gt_0.05']*100:.2f}%")
    print(f"  V1  moves ({len(v1_all)}): mean_regret={report['v1_all']['overall']['mean_regret']:.5f}, "
          f"p90={report['v1_all']['overall']['p90_regret']:.5f}, "
          f">0.05={report['v1_all']['overall']['rate_gt_0.05']*100:.2f}%, "
          f"missed_w1={report['v1_all']['overall']['missed_win_in_1']}")
    print(f"  Opp moves ({len(opp_all)}): mean_regret={report['opponent_all']['overall']['mean_regret']:.5f}, "
          f"p90={report['opponent_all']['overall']['p90_regret']:.5f}, "
          f">0.05={report['opponent_all']['overall']['rate_gt_0.05']*100:.2f}%, "
          f"missed_w1={report['opponent_all']['overall']['missed_win_in_1']}")
    print("  V1 regret by piece count:")
    for kb, st in report["v1_all"]["by_piece_bucket"].items():
        print(f"    {kb:8s}: n={st['count']:4d}, mean={st['mean_regret']:.5f}, >0.05={st['rate_gt_0.05']*100:.2f}%")


if __name__ == "__main__":
    main()
