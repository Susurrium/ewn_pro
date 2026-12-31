"""
Phase 3 Large-Scale Orbit-Deduped Dataset Builder & Multi-Objective Student V2 Distillation
(Design2.md Section 6.2 & 6.3):
  1. Builds 3.5M-5.0M 8-way orbit-deduped dataset with exact Design2.md source ratios:
       - 35%-45% Multi-temperature Teacher V2 self-play (incl. Teacher V2 orbit pool)
       - 20%-25% High-regret / high-contact 6-8 piece midgames & blindspot rollouts
       - 10%-15% Stratified k<=4 exact TB (weight=1.75) + 5-piece boundary states (weight=1.3)
       - 10%-15% External strong bot games (021_xuanwenjing_v1, v1_botzone, 004_spamton_v7) + perturbations
       -  5%-10% Real competition high-regret replay counterfactuals & branch perturbations
     Every sample is strictly deduplicated by exact 12-byte 8-way canonical orbit key BEFORE splitting,
     guaranteeing zero orbit leakage across Train, General Val, and dedicated TB4 Val!
  2. Labels non-TB states with Teacher V2 + exact search (d=3 for k<=8 & ranking roots, d=2..3 for k>=9,
     complete k<=4 TB, MPC permanently OFF).
  3. Collects ~500,000 same-root counterfactual ranking tuples (s, dice, {a_i, Q*_i}) at exact d=3 + TB4.
  4. Trains Student V2 with joint loss:
       L = L_BCE^(w)(V_theta(s), V*(s)) + lambda1 * L_rank({V_theta(s'_ai)}, {Q*(s, a_i)}) + lambda2 * ||f_theta||_2^2
  5. Exports quantized .nnue + Base85 src/core/nn_weights_embed.h with strict T7 verification (< 0.005).
"""

from __future__ import annotations

import argparse
import concurrent.futures
import json
import subprocess
import sys
import time
from pathlib import Path
from typing import Tuple

import numpy as np
import torch

ROOT = Path(__file__).resolve().parent.parent  # ewn_pro
sys.path.insert(0, str(ROOT / "train"))
sys.path.insert(0, str(ROOT / "tools"))

from bench_h2h_crn import (
    BLUE_REGION,
    RED_REGION,
    BotRunner,
    check_winner as bz_check_winner,
    decode_code,
    encode_layout,
    validate_and_apply_move,
)
from bridge_wrapper import EwnBridge
from export_student_v2 import export_checkpoint_v2
from features_v2 import EVAL_MAX, EVAL_MIN, compute_orbit_keys, pack_ragged_sparse
from student_v2 import StudentNNUEV2, same_root_ranking_loss, weighted_bce_loss
from teacher_v2 import TeacherV2Net
from train_teacher_v2 import run_selfplay_batch_v2

DLL_PATH = ROOT / "build" / "ewn_bridge.dll"
TB_DIR = ROOT / "train" / "workspace" / "tb"
V2_TEACHER_DIR = ROOT / "train" / "workspace" / "teacher_v2"
DISTILL_V2_DIR = ROOT / "train" / "workspace" / "distill_v2"
PHASE2_DIR = ROOT / "train" / "workspace" / "phase2_proto"
REPLAYS_JSON = ROOT.parent / "v1-benchmark-340-logs" / "v1-benchmark-340-games-with-moves.json"
BOTS_DIR = ROOT / "work" / "baselines" / "bots"


def _play_external_bot_worker(
    bot_a_exe: str,
    bot_a_args: list[str],
    bot_b_exe: str,
    bot_b_args: list[str],
    num_games: int,
    seed: int,
    time_limit_s: float = 0.05,
) -> list[tuple[np.ndarray, int]]:
    """
    Uses the battle-tested BotRunner from tools/bench_h2h_crn.py to play fast games between
    external compiled Botzone bots and record every non-terminal k>=5 (pos[12], stm) state.
    """
    rng = np.random.default_rng(seed)
    positions: list[tuple[np.ndarray, int]] = []

    def board_to_pos12(board: list[list[int]]) -> np.ndarray:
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

    for g in range(num_games):
        red_is_a = (g % 2 == 0)
        r_exe, r_args = (bot_a_exe, bot_a_args) if red_is_a else (bot_b_exe, bot_b_args)
        b_exe, b_args = (bot_b_exe, bot_b_args) if red_is_a else (bot_a_exe, bot_a_args)
        red_bot = BotRunner(r_exe, r_args, cwd=str(ROOT), mode="auto")
        blue_bot = BotRunner(b_exe, b_args, cwd=str(ROOT), mode="auto")
        try:
            codes = [0, 0]
            layouts = [[], []]
            runners = [red_bot, blue_bot]
            for color in (0, 1):
                region = RED_REGION if color == 0 else BLUE_REGION
                resp = runners[color].query({"phase": "layout", "color": color, "region": region}, time_limit_s=1.0, is_layout=True)
                if "code" in resp:
                    codes[color] = int(resp["code"])
                    layouts[color] = decode_code(codes[color])
                elif "layout" in resp:
                    layouts[color] = [int(x) for x in resp["layout"]]
                    codes[color] = encode_layout(layouts[color])
                else:
                    raise ValueError(f"Bad layout resp: {resp}")

            board = [[0] * 5 for _ in range(5)]
            for i, (r, c) in enumerate(RED_REGION):
                board[r][c] = layouts[0][i]
            for i, (r, c) in enumerate(BLUE_REGION):
                board[r][c] = -layouts[1][i]

            stm = 0
            last_mv = (-1, -1, -1, -1)
            for _ in range(80):
                pos = board_to_pos12(board)
                if (pos >= 0).sum() >= 5:
                    positions.append((pos, stm))
                dice = int(rng.integers(1, 7))
                req = {
                    "phase": "move",
                    "color": stm,
                    "dice": dice,
                    "red_code": codes[0],
                    "blue_code": codes[1],
                    "opp_code": codes[1 - stm],
                    "lastx0": last_mv[0],
                    "lasty0": last_mv[1],
                    "lastx1": last_mv[2],
                    "lasty1": last_mv[3],
                    "board": [row[:] for row in board],
                }
                resp = runners[stm].query(req, time_limit_s=time_limit_s, is_layout=False)
                last_mv = validate_and_apply_move(board, stm, dice, resp)
                if bz_check_winner(board) >= 0:
                    break
                stm ^= 1
        except Exception:
            pass
        finally:
            red_bot.close()
            blue_bot.close()
    return positions


def collect_external_bot_seeds(num_games_per_pair: int = 160, workers: int = 8) -> tuple[np.ndarray, np.ndarray, list[dict]]:
    """
    Collects genuine OOD game trajectories from matches involving compiled external bots:
      - 021_xuanwenjing_v1.exe (--time-ms 15, Keep-Running) vs v2_phase1_botzone.exe (--time-ms 15)
      - 021_xuanwenjing_v1.exe (--time-ms 15) vs v1_botzone.exe (--time-ms 15)
    Records exact opponent binaries and CLI parameters in metadata.
    """
    bot_021 = BOTS_DIR / "021_xuanwenjing_v1.exe"
    bot_v1 = BOTS_DIR / "v1_botzone.exe"
    bot_p1 = BOTS_DIR / "v2_phase1_botzone.exe"

    pairs = []
    meta = []
    if bot_021.exists() and bot_p1.exists():
        pairs.append((str(bot_021), ["--time-ms", "15"], str(bot_p1), ["--time-ms", "15"]))
        meta.append({"bot_a": "021_xuanwenjing_v1.exe --time-ms 15", "bot_b": "v2_phase1_botzone.exe --time-ms 15", "games": num_games_per_pair})
    if bot_021.exists() and bot_v1.exists():
        pairs.append((str(bot_021), ["--time-ms", "15"], str(bot_v1), ["--time-ms", "15"]))
        meta.append({"bot_a": "021_xuanwenjing_v1.exe --time-ms 15", "bot_b": "v1_botzone.exe --time-ms 15", "games": num_games_per_pair})

    all_pos = []
    all_stm = []
    t0 = time.perf_counter()
    with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as ex:
        futs = []
        seed_base = 20260700
        for ea, aa, eb, ab in pairs:
            per_w = max(1, num_games_per_pair // workers)
            for w in range(workers):
                futs.append(ex.submit(_play_external_bot_worker, ea, aa, eb, ab, per_w, seed_base + w * 17))
            seed_base += 1000
        for fut in concurrent.futures.as_completed(futs):
            res = fut.result()
            for p, s in res:
                all_pos.append(p)
                all_stm.append(s)

    if not all_pos:
        return np.empty((0, 12), dtype=np.int8), np.empty((0,), dtype=np.uint8), meta

    pos_arr = np.asarray(all_pos, dtype=np.int8)
    stm_arr = np.asarray(all_stm, dtype=np.uint8)
    print(f"[DistillV2] Collected {len(stm_arr):,} raw states from external strong bot games in {time.perf_counter()-t0:.1f}s")
    return pos_arr, stm_arr, meta


def perturb_seeds_rollouts(
    bridge: EwnBridge,
    teacher: TeacherV2Net,
    device: torch.device,
    seed_pos: np.ndarray,
    seed_stm: np.ndarray,
    target_states: int,
    seed: int,
    max_plies: int = 8,
    expand_all_first: bool = True,
) -> Tuple[np.ndarray, np.ndarray]:
    """
    Expands all legal alternative moves from seed positions and runs short multi-step
    stochastic rollouts (using Teacher V2 d=1 / mixed policy) to produce rich OOD / counterfactual
    orbit neighborhoods without ever brute-force duplicating original samples.
    """
    if len(seed_stm) == 0:
        return np.empty((0, 12), dtype=np.int8), np.empty((0,), dtype=np.uint8)

    rng = np.random.default_rng(seed)
    out_p = [seed_pos.copy()]
    out_s = [seed_stm.copy()]
    collected = len(seed_stm)

    # First: expand all 6 dice * all legal moves from seeds (expand once per chunk, reuse for d=1..6!)
    if expand_all_first:
        sess = bridge.create_session()
        chunk_e = 8192
        try:
            for c0 in range(0, len(seed_stm), chunk_e):
                if collected >= target_states:
                    break
                batch_p = seed_pos[c0 : c0 + chunk_e]
                batch_s = seed_stm[c0 : c0 + chunk_e]
                lp, ls = bridge.expand_batch_canon8(sess, batch_p, batch_s, depth=1, use_tb=True)
                lv = np.full((len(ls),), 0.5, dtype=np.float32)
                for d in range(1, 7):
                    dice_arr = np.full((len(batch_s),), d, dtype=np.uint8)
                    _, mcnt, moves, _ = bridge.backup_batch(sess, batch_p, batch_s, lv, dice_arr)
                    for k in range(6):
                        valid = mcnt > k
                        if not np.any(valid):
                            continue
                        pk = batch_p[valid].copy()
                        sk = batch_s[valid].copy()
                        wk = bridge.step_games(pk, sk, moves[valid, k])
                        keep = (wk < 0) & ((pk >= 0).sum(axis=1) >= 5)
                        if np.any(keep):
                            out_p.append(pk[keep])
                            out_s.append(sk[keep])
                            collected += int(keep.sum())
        finally:
            bridge.destroy_session(sess)

    # Then run stochastic rollout waves starting from sampled seeds + 1-ply expansions
    base_p = np.concatenate(out_p, axis=0)
    base_s = np.concatenate(out_s, axis=0)
    sess = bridge.create_session()
    try:
        wave = 0
        while collected < target_states and wave < 25:
            wave += 1
            take = min(16384, max(4096, (target_states - collected) // max(1, max_plies // 2)))
            idx = rng.integers(0, len(base_s), size=take)
            cur_p = base_p[idx].copy()
            cur_s = base_s[idx].copy()
            active = np.ones((take,), dtype=bool)
            for ply in range(max_plies):
                act = np.where(active)[0]
                if len(act) == 0:
                    break
                sp = cur_p[act]
                ss = cur_s[act]
                dice = rng.integers(1, 7, size=len(act), dtype=np.uint8)
                lp, ls = bridge.expand_batch_canon8(sess, sp, ss, depth=1, use_tb=True)
                lv = (
                    teacher.predict_probs_bridge(bridge, lp, ls, device=device)
                    if len(ls) > 0
                    else np.empty((0,), dtype=np.float32)
                )
                _, mcnt, moves, mq = bridge.backup_batch(sess, sp, ss, lv, dice)
                # Softmax temperature 0.08 for realistic perturbed branches
                valid = np.arange(6)[None, :] < mcnt[:, None]
                qm = np.where(valid, mq, -1e9)
                ex = np.where(valid, np.exp(np.clip((qm - qm.max(axis=1, keepdims=True)) / 0.08, -40.0, 0.0)), 0.0)
                probs = ex / np.maximum(ex.sum(axis=1, keepdims=True), 1e-12)
                cdf = np.cumsum(probs, axis=1)
                sel_k = np.minimum(np.argmax(rng.random((len(act), 1)) <= cdf, axis=1), np.maximum(mcnt - 1, 0))
                mv = moves[np.arange(len(act)), sel_k]
                w = bridge.step_games(sp, ss, mv)
                cur_p[act] = sp
                cur_s[act] = ss
                alive_now = (w < 0) & ((sp >= 0).sum(axis=1) >= 5)
                if np.any(alive_now):
                    out_p.append(sp[alive_now].copy())
                    out_s.append(ss[alive_now].copy())
                    collected += int(alive_now.sum())
                active[act[~alive_now]] = False
                if collected >= target_states:
                    break
    finally:
        bridge.destroy_session(sess)

    return np.concatenate(out_p, axis=0), np.concatenate(out_s, axis=0)


def label_positions_exact(
    bridge: EwnBridge,
    teacher: TeacherV2Net,
    device: torch.device,
    pos: np.ndarray,
    stm: np.ndarray,
    depth_le8: int = 3,
    depth_ge9: int = 2,
    tag: str = "Label",
) -> np.ndarray:
    """
    Labels positions using exact Expectiminimax + complete k<=4 TB (MPC permanently OFF):
      - k <= 4: exact TB truth
      - 5 <= k <= 8: exact depth_le8 (default d=3) + TB4 + Teacher V2
      - k >= 9: exact depth_ge9 (default d=2 or d=3) + TB4 + Teacher V2
    """
    n = len(stm)
    out = np.empty((n,), dtype=np.float32)
    k_arr = (pos >= 0).sum(axis=1)

    # 1. Exact TB for k <= 4
    m_tb = k_arr <= 4
    if np.any(m_tb):
        out[m_tb] = bridge.probe_tb_batch(pos[m_tb], stm[m_tb])

    sess = bridge.create_session()
    t0 = time.perf_counter()
    try:
        for mask, depth, chunk, name in [
            ((k_arr >= 5) & (k_arr <= 8), depth_le8, 1024 if depth_le8 >= 3 else 4096, f"k=5..8 d={depth_le8}"),
            (k_arr >= 9, depth_ge9, 512 if depth_ge9 >= 3 else 4096, f"k>=9 d={depth_ge9}"),
        ]:
            idxs = np.where(mask)[0]
            if len(idxs) == 0:
                continue
            dummy_dice = np.zeros((chunk,), dtype=np.uint8)
            ts = time.perf_counter()
            for start in range(0, len(idxs), chunk):
                end = min(len(idxs), start + chunk)
                sel = idxs[start:end]
                sp = pos[sel]
                ss = stm[sel]
                lp, ls = bridge.expand_batch_canon8(sess, sp, ss, depth=depth, use_tb=True)
                lv = (
                    teacher.predict_probs_bridge(bridge, lp, ls, device=device, batch_size=32768, use_bf16=True)
                    if len(ls) > 0
                    else np.empty((0,), dtype=np.float32)
                )
                cv, _, _, _ = bridge.backup_batch(sess, sp, ss, lv, dummy_dice[: len(sel)])
                out[sel] = np.clip(cv, EVAL_MIN, EVAL_MAX)
                if (start // chunk) % 100 == 0 or end == len(idxs):
                    el = time.perf_counter() - ts
                    print(
                        f"  [{tag} {name}] {end:,}/{len(idxs):,} ({end/max(el,1e-6):.0f} pos/s, {el:.1f}s)",
                        flush=True,
                    )
    finally:
        bridge.destroy_session(sess)
    print(f"[{tag}] Finished {n:,} positions in {time.perf_counter()-t0:.1f}s", flush=True)
    return out


def build_ranking_tuples(
    bridge: EwnBridge,
    teacher: TeacherV2Net,
    device: torch.device,
    cand_pos: np.ndarray,
    cand_stm: np.ndarray,
    num_tuples: int,
    seed: int,
    depth_le8: int = 3,
    depth_ge9: int = 2,
    val_keys: set[bytes] | None = None,
) -> Path:
    """
    Collects `num_tuples` (~500K) same-root counterfactual ranking tuples (s, dice, {a_i, Q*_i})
    heavily enriched in k=6..9 tactical midgames, labeled with exact search + full k<=4 TB (MPC OFF).
    """
    rank_path = DISTILL_V2_DIR / "ranking_tuples_v2.npz"
    if rank_path.exists():
        print(f"[DistillV2] Reusing cached ranking tuples: {rank_path}")
        return rank_path

    rng = np.random.default_rng(seed)
    k_arr = (cand_pos >= 0).sum(axis=1)
    # Stratified sampling: 15% k=5, 60% k=6..8, 25% k=9..12
    idx_5 = np.where(k_arr == 5)[0]
    idx_68 = np.where((k_arr >= 6) & (k_arr <= 8))[0]
    idx_9p = np.where(k_arr >= 9)[0]

    n5 = min(len(idx_5), int(num_tuples * 0.15))
    n68 = min(len(idx_68), int(num_tuples * 0.60))
    n9p = min(len(idx_9p), num_tuples - n5 - n68)

    chosen = np.concatenate(
        [
            rng.choice(idx_5, size=n5, replace=False),
            rng.choice(idx_68, size=n68, replace=False),
            rng.choice(idx_9p, size=n9p, replace=False),
        ]
    )
    rng.shuffle(chosen)

    r_pos = cand_pos[chosen].copy()
    r_stm = cand_stm[chosen].copy()
    r_dice = rng.integers(1, 7, size=len(chosen), dtype=np.uint8)
    n = len(chosen)

    mcnt_all = np.zeros((n,), dtype=np.uint8)
    q_all = np.zeros((n, 6), dtype=np.float32)
    c_pos = np.full((n, 6, 12), -1, dtype=np.int8)
    c_stm = np.zeros((n, 6), dtype=np.uint8)
    c_win = np.zeros((n, 6), dtype=np.uint8)

    rk = (r_pos >= 0).sum(axis=1)
    sess = bridge.create_session()
    t0 = time.perf_counter()
    try:
        for mask, depth, chunk, name in [
            (rk <= 8, depth_le8, 1024 if depth_le8 >= 3 else 4096, f"rank k<=8 d={depth_le8}"),
            (rk >= 9, depth_ge9, 512 if depth_ge9 >= 3 else 4096, f"rank k>=9 d={depth_ge9}"),
        ]:
            idxs = np.where(mask)[0]
            if len(idxs) == 0:
                continue
            ts = time.perf_counter()
            for start in range(0, len(idxs), chunk):
                end = min(len(idxs), start + chunk)
                sel = idxs[start:end]
                sp = r_pos[sel]
                ss = r_stm[sel]
                sd = r_dice[sel]

                lp, ls = bridge.expand_batch_canon8(sess, sp, ss, depth=depth, use_tb=True)
                lv = (
                    teacher.predict_probs_bridge(bridge, lp, ls, device=device, batch_size=32768, use_bf16=True)
                    if len(ls) > 0
                    else np.empty((0,), dtype=np.float32)
                )
                _, mc, mv, mq = bridge.backup_batch(sess, sp, ss, lv, sd)
                mcnt_all[sel] = mc
                q_all[sel] = mq

                for k in range(6):
                    vm = mc > k
                    if not np.any(vm):
                        continue
                    pk = sp[vm].copy()
                    sk = ss[vm].copy()
                    wk = bridge.step_games(pk, sk, mv[vm, k])
                    sub_sel = sel[vm]
                    c_pos[sub_sel, k] = pk
                    c_stm[sub_sel, k] = sk
                    c_win[sub_sel, k] = (wk >= 0).astype(np.uint8)

                if (start // chunk) % 100 == 0 or end == len(idxs):
                    el = time.perf_counter() - ts
                    print(
                        f"  [{name}] {end:,}/{len(idxs):,} ({end/max(el,1e-6):.0f} roots/s, {el:.1f}s)",
                        flush=True,
                    )
    finally:
        bridge.destroy_session(sess)

    # Keep only roots with >= 2 legal moves AND zero candidate child overlap with val_keys
    keep = mcnt_all >= 2
    if val_keys:
        leaked = 0
        for i in range(n):
            if not keep[i]:
                continue
            mc_i = int(mcnt_all[i])
            child_p = c_pos[i, :mc_i]
            child_s = c_stm[i, :mc_i]
            child_w = c_win[i, :mc_i]
            non_term = child_w == 0
            if np.any(non_term):
                c8, _ = bridge.canonicalize_8way_batch(child_p[non_term], child_s[non_term])
                if any(row.tobytes() in val_keys for row in c8):
                    keep[i] = False
                    leaked += 1
        print(f"[DistillV2] Excluded {leaked} ranking tuples whose candidate child hit validation orbits")
    np.savez(
        rank_path,
        mcnt=mcnt_all[keep],
        target_q=q_all[keep],
        child_pos=c_pos[keep],
        child_stm=c_stm[keep],
        child_win=c_win[keep],
    )
    print(f"[DistillV2] Saved {int(keep.sum()):,} same-root ranking tuples to {rank_path} ({time.perf_counter()-t0:.1f}s)")
    return rank_path


def build_full_distill_dataset(
    bridge: EwnBridge,
    teacher: TeacherV2Net,
    device: torch.device,
    target_total: int = 3_600_000,
    num_rank_tuples: int = 450_000,
    depth_le8: int = 3,
    depth_ge9: int = 2,
) -> tuple[Path, Path]:
    ds_path = DISTILL_V2_DIR / "distill_v2_dataset.npz"
    rank_path = DISTILL_V2_DIR / "ranking_tuples_v2.npz"
    if ds_path.exists() and rank_path.exists():
        print(f"[DistillV2] Reusing cached dataset {ds_path} & {rank_path}")
        return ds_path, rank_path

    DISTILL_V2_DIR.mkdir(parents=True, exist_ok=True)
    t0 = time.perf_counter()
    rng = np.random.default_rng(20260401)

    # Reserve strictly orbit-disjoint validation keys (Phase 2 val sets + replay regret set)
    p2_ds = np.load(PHASE2_DIR / "proto_dataset.npz")
    val_mid_pos, val_mid_stm = p2_ds["val_mid_pos"], p2_ds["val_mid_stm"]
    val_tb_pos, val_tb_stm, val_tb_val = p2_ds["val_tb_pos"], p2_ds["val_tb_stm"], p2_ds["val_tb_val"]
    reg_data = dict(np.load(PHASE2_DIR / "replay_regret_2000.npz"))

    # Relabel val_mid with Teacher V2 exact d=3 + TB4 for a gold V2 general validation set!
    val_mid_v2 = label_positions_exact(
        bridge, teacher, device, val_mid_pos, val_mid_stm, depth_le8=3, depth_ge9=3, tag="GoldVal"
    )

    forbidden = set()
    for p_v, s_v in [(val_mid_pos, val_mid_stm), (val_tb_pos, val_tb_stm), (reg_data["pos"], reg_data["stm"])]:
        kv = compute_orbit_keys(p_v, s_v, bridge=bridge).tobytes()
        for i in range(0, len(kv), 12):
            forbidden.add(kv[i : i + 12])
    print(f"[DistillV2] Reserved {len(forbidden):,} orbit-disjoint validation keys")

    # Target quotas per Design2.md Section 6.2 (total ~3.6M unique 8-way orbits):
    q_selfplay = int(target_total * 0.40)   # 40% (spec 35%-45%)
    q_mid_hr   = int(target_total * 0.23)   # 23% (spec 20%-25%)
    q_tb_5p    = int(target_total * 0.14)   # 14% (spec 10%-15%: ~340K TB4 + ~160K 5p)
    q_ext_bots = int(target_total * 0.13)   # 13% (spec 10%-15%)
    q_replays  = target_total - q_selfplay - q_mid_hr - q_tb_5p - q_ext_bots  # 10% (spec 5%-10%)

    # Global deduplicator across sources
    seen_orbits: set[bytes] = set(forbidden)
    src_pos_list: list[np.ndarray] = []
    src_val_list: list[np.ndarray | None] = []  # None => needs Teacher V2 exact labeling
    src_w_list: list[np.ndarray] = []
    source_stats: dict[str, int] = {}

    def accept_unique_orbits(
        tag: str,
        raw_p: np.ndarray,
        raw_s: np.ndarray,
        quota: int,
        pre_vals: np.ndarray | None = None,
        weight_val: float = 1.0,
    ) -> np.ndarray:
        cpos, _ = bridge.canonicalize_8way_batch(raw_p, raw_s)
        keys_v = np.ascontiguousarray(cpos).view(np.dtype((np.void, 12))).ravel()
        _, u_idx = np.unique(keys_v, return_index=True)
        u_idx = rng.permutation(u_idx)

        kept_slots = []
        raw_b = np.ascontiguousarray(cpos[u_idx]).tobytes()
        for i in range(len(u_idx)):
            kb = raw_b[i * 12 : (i + 1) * 12]
            if kb not in seen_orbits:
                seen_orbits.add(kb)
                kept_slots.append(u_idx[i])
                if len(kept_slots) >= quota:
                    break
        kept_idx = np.asarray(kept_slots, dtype=np.int64)
        kp = np.ascontiguousarray(cpos[kept_idx], dtype=np.int8)
        src_pos_list.append(kp)
        src_val_list.append(pre_vals[kept_idx].astype(np.float32) if pre_vals is not None else None)
        src_w_list.append(np.full((len(kp),), weight_val, dtype=np.float32))
        source_stats[tag] = len(kp)
        print(f"  [Source {tag:18s}] raw={len(raw_s):9,} -> accepted_unique={len(kp):9,} (quota={quota:,})", flush=True)
        return kp

    # ---- Source 1: 40% Multi-temperature Teacher V2 self-play (+ Teacher V2 saved orbit pool) ----
    print("\n[DistillV2] Collecting Source 1 (40%): Multi-temperature Teacher V2 self-play...")
    sp_p_parts, sp_s_parts = [], []
    pool_file = V2_TEACHER_DIR / "teacher_v2_orbit_pool.npz"
    if pool_file.exists():
        pl = np.load(pool_file)
        pl_p = pl["cpos"]
        pl_k = (pl_p >= 0).sum(axis=1)
        m5 = pl_k >= 5
        sp_p_parts.append(pl_p[m5])
        sp_s_parts.append(np.zeros((int(m5.sum()),), dtype=np.uint8))
        print(f"  Loaded {int(m5.sum()):,} k>=5 unique orbits from Teacher V2 replay pool")

    # Add fresh multi-temperature Teacher V2 self-play batches until we exceed quota
    fresh_target = max(400_000, q_selfplay - sum(len(x) for x in sp_s_parts) + 300_000)
    fresh_got = 0
    batch_i = 0
    while fresh_got < fresh_target and batch_i < 24:
        batch_i += 1
        p_b, s_b, _, _ = run_selfplay_batch_v2(
            bridge,
            teacher,
            device,
            num_games=8192,
            search_depth=2,
            seed=20264000 + batch_i * 71,
            temp_plies=12,
            temp_scale=0.05 if (batch_i % 2 == 0) else 0.09,
        )
        m5 = (p_b >= 0).sum(axis=1) >= 5
        sp_p_parts.append(p_b[m5])
        sp_s_parts.append(s_b[m5])
        fresh_got += int(m5.sum())
    sp_p_all = np.concatenate(sp_p_parts, axis=0)
    sp_s_all = np.concatenate(sp_s_parts, axis=0)
    kp_sp = accept_unique_orbits("selfplay_v2", sp_p_all, sp_s_all, q_selfplay, pre_vals=None, weight_val=1.0)

    # ---- Source 2: 23% High-regret / high-contact 6-8 piece midgames & blindspot rollouts ----
    print("\n[DistillV2] Collecting Source 2 (23%): High-regret / high-contact k=6..8 midgames...")
    k_sp = (kp_sp >= 0).sum(axis=1)
    idx_68 = np.where((k_sp >= 6) & (k_sp <= 8))[0]
    sub_68 = kp_sp[rng.choice(idx_68, size=min(150_000, len(idx_68)), replace=False)]
    sub_68_s = np.zeros((len(sub_68),), dtype=np.uint8)
    # Score tactical sharpness |P_teacher - P_race| to enrich high-contact / non-trivial tactical seeds!
    p_tea_68 = teacher.predict_probs_bridge(bridge, sub_68, sub_68_s, device=device)
    p_rac_68 = bridge.race_prob_batch(sub_68, sub_68_s)
    tact_gap = np.abs(p_tea_68 - p_rac_68)
    top_k = np.argsort(-tact_gap)[:45_000]
    hr_seeds_p = sub_68[top_k]
    hr_seeds_s = sub_68_s[top_k]
    hr_p, hr_s = perturb_seeds_rollouts(
        bridge, teacher, device, hr_seeds_p, hr_seeds_s, target_states=int(q_mid_hr * 1.6), seed=20264101, max_plies=6
    )
    # Keep focused on k=5..9 tactical midgame
    k_hr = (hr_p >= 0).sum(axis=1)
    m_hr = (k_hr >= 5) & (k_hr <= 9)
    accept_unique_orbits("midgame_highregret", hr_p[m_hr], hr_s[m_hr], q_mid_hr, pre_vals=None, weight_val=1.15)

    # ---- Source 3: 14% k<=4 exact TB + 5-piece boundary states ----
    print("\n[DistillV2] Collecting Source 3 (14%): k<=4 exact TB + 5-piece boundary states...")
    q_tb = int(q_tb_5p * 0.68)
    q_5p = q_tb_5p - q_tb
    tb_p, tb_s, tb_v = bridge.sample_tb_k4_batch(seed=20264201, count=int(q_tb * 1.45))
    accept_unique_orbits("tb_k4_exact", tb_p, tb_s, q_tb, pre_vals=tb_v, weight_val=1.75)

    p5_p, p5_s = bridge.sample_5piece_batch(seed=20264202, count=int(q_5p * 1.4))
    accept_unique_orbits("boundary_5piece", p5_p, p5_s, q_5p, pre_vals=None, weight_val=1.30)

    # ---- Source 4: 13% External strong bots game distribution + perturbed branches ----
    print("\n[DistillV2] Collecting Source 4 (13%): External strong bots OOD games + branches...")
    ext_seed_p, ext_seed_s, ext_meta = collect_external_bot_seeds(num_games_per_pair=160, workers=8)
    if len(ext_seed_s) > 0:
        ext_p, ext_s = perturb_seeds_rollouts(
            bridge, teacher, device, ext_seed_p, ext_seed_s, target_states=int(q_ext_bots * 1.8), seed=20264301, max_plies=8
        )
        m_ext = (ext_p >= 0).sum(axis=1) >= 5
        accept_unique_orbits("external_bots_ood", ext_p[m_ext], ext_s[m_ext], q_ext_bots, pre_vals=None, weight_val=1.10)

    # ---- Source 5: 10% Real competition high-regret replay counterfactuals & perturbations ----
    print("\n[DistillV2] Collecting Source 5 (10%): Real competition replays counterfactuals & perturbations...")
    rdata = json.loads(REPLAYS_JSON.read_text(encoding="utf-8"))
    rep_p_list, rep_s_list = [], []
    for g in rdata["games"]:
        for mv in g["moves"]:
            pos = np.full((12,), -1, dtype=np.int8)
            board = mv["board_before"]
            for r in range(5):
                for c in range(5):
                    v = int(board[r][c])
                    sq = r * 5 + c
                    if 1 <= v <= 6:
                        pos[v - 1] = sq
                    elif -6 <= v <= -1:
                        pos[6 + (-v - 1)] = sq
            if (pos >= 0).sum() >= 5:
                rep_p_list.append(pos)
                rep_s_list.append(int(mv["color"]))
    rep_seed_p = np.asarray(rep_p_list, dtype=np.int8)
    rep_seed_s = np.asarray(rep_s_list, dtype=np.uint8)
    rep_p, rep_s = perturb_seeds_rollouts(
        bridge, teacher, device, rep_seed_p, rep_seed_s, target_states=int(q_replays * 1.9), seed=20264401, max_plies=8
    )
    m_rep = (rep_p >= 0).sum(axis=1) >= 5
    accept_unique_orbits("replay_counterfact", rep_p[m_rep], rep_s[m_rep], q_replays, pre_vals=None, weight_val=1.15)

    # ---- Exact Labeling of all non-TB unique canonical orbits (stm == 0) ----
    all_cpos = np.concatenate(src_pos_list, axis=0)
    all_w = np.concatenate(src_w_list, axis=0)
    all_v = np.empty((len(all_cpos),), dtype=np.float32)

    cursor = 0
    need_label_idx = []
    for cp_part, v_part in zip(src_pos_list, src_val_list):
        n_part = len(cp_part)
        if v_part is not None:
            all_v[cursor : cursor + n_part] = v_part
        else:
            need_label_idx.append(np.arange(cursor, cursor + n_part, dtype=np.int64))
        cursor += n_part

    need_idx = np.concatenate(need_label_idx)
    print(
        f"\n[DistillV2] Total unique 8-way orbits={len(all_cpos):,} "
        f"(pre-labeled TB={len(all_cpos)-len(need_idx):,}, to-label={len(need_idx):,})",
        flush=True,
    )
    need_stm = np.zeros((len(need_idx),), dtype=np.uint8)
    all_v[need_idx] = label_positions_exact(
        bridge,
        teacher,
        device,
        all_cpos[need_idx],
        need_stm,
        depth_le8=depth_le8,
        depth_ge9=depth_ge9,
        tag="DistillV2",
    )

    # Shuffle training dataset
    perm = rng.permutation(len(all_cpos))
    all_cpos = all_cpos[perm]
    all_v = all_v[perm]
    all_w = all_w[perm]

    np.savez(
        ds_path,
        train_cpos=all_cpos,
        train_val=all_v,
        train_w=all_w,
        val_mid_pos=val_mid_pos,
        val_mid_stm=val_mid_stm,
        val_mid_val=val_mid_v2,
        val_tb_pos=val_tb_pos,
        val_tb_stm=val_tb_stm,
        val_tb_val=val_tb_val,
    )
    meta = {
        "total_unique_8way_orbits": int(len(all_cpos)),
        "source_counts": source_stats,
        "external_bots": ext_meta,
        "label_depth_le8": depth_le8,
        "label_depth_ge9": depth_ge9,
        "build_time_s": round(time.perf_counter() - t0, 1),
    }
    (DISTILL_V2_DIR / "dataset_meta.json").write_text(json.dumps(meta, indent=2), encoding="utf-8")
    print(f"[DistillV2] Saved dataset ({len(all_cpos):,} unique 8-way orbits) to {ds_path} in {meta['build_time_s']}s")

    # ---- Build ~500K same-root counterfactual ranking tuples ----
    # Sample roots from k>=5 unique orbits
    m_k5 = (all_cpos >= 0).sum(axis=1) >= 5
    rk_cands = all_cpos[m_k5]
    rk_stm = np.zeros((len(rk_cands),), dtype=np.uint8)
    rank_path = build_ranking_tuples(
        bridge,
        teacher,
        device,
        rk_cands,
        rk_stm,
        num_tuples=num_rank_tuples,
        seed=20260499,
        depth_le8=depth_le8,
        depth_ge9=depth_ge9,
        val_keys=val_keys,
    )
    return ds_path, rank_path


def train_student_v2_distill(
    ds_path: Path,
    rank_path: Path,
    arch: str,
    h1: int,
    w1_bits: int,
    epochs: int,
    batch_size: int,
    rank_batch: int,
    lambda_rank: float,
    lambda_reg: float,
    lr: float,
    write_embed: bool,
    tb_weight_mult: float = 1.0,
    out_suffix: str = "",
) -> dict:
    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")
    bridge = EwnBridge(DLL_PATH, TB_DIR, num_threads=16)

    print(
        f"\n================ Phase 3 Multi-Objective Student V2 Distillation ================\n"
        f"arch={arch} H1={h1} w1_bits={w1_bits} epochs={epochs} bs={batch_size} "
        f"rank_bs={rank_batch} lambda_rank={lambda_rank} lambda_reg={lambda_reg} tb_w_mult={tb_weight_mult}"
    )
    ds = np.load(ds_path)
    rk = np.load(rank_path)
    reg_data = dict(np.load(PHASE2_DIR / "replay_regret_2000.npz"))

    tr_cpos = ds["train_cpos"]
    tr_val = ds["train_val"].astype(np.float32)
    tr_w = ds["train_w"].astype(np.float32)
    if tb_weight_mult != 1.0:
        is_tb_tr = (tr_cpos >= 0).sum(axis=1) <= 4
        tr_w = np.where(is_tb_tr, tr_w * tb_weight_mult, tr_w).astype(np.float32)
    n_train = len(tr_val)

    rk_mcnt = rk["mcnt"]
    rk_tq = rk["target_q"].astype(np.float32)
    rk_cpos = rk["child_pos"]
    rk_cstm = rk["child_stm"]
    rk_cwin = rk["child_win"]
    n_rank = len(rk_mcnt)

    print(f"[DistillV2] Loaded train={n_train:,} unique 8-way orbits, rank_tuples={n_rank:,}")

    def extract_fn(p: np.ndarray, s: np.ndarray):
        if arch == "proto_a":
            return bridge.extract_proto_a_batch(p, s)
        return bridge.extract_features_v2_batch(p, s)

    # Pre-pack validation sets on GPU
    vm_sp, vm_nsp, vm_d, vm_lr = extract_fn(ds["val_mid_pos"], ds["val_mid_stm"])
    vt_sp, vt_nsp, vt_d, vt_lr = extract_fn(ds["val_tb_pos"], ds["val_tb_stm"])
    vm_i, vm_o = pack_ragged_sparse(vm_sp, vm_nsp)
    vt_i, vt_o = pack_ragged_sparse(vt_sp, vt_nsp)
    vm_t = (
        torch.from_numpy(vm_i).to(device),
        torch.from_numpy(vm_o).to(device),
        torch.from_numpy(vm_d).to(device),
        torch.from_numpy(vm_lr).to(device),
        torch.from_numpy(ds["val_mid_val"].astype(np.float32)).to(device),
    )
    vt_t = (
        torch.from_numpy(vt_i).to(device),
        torch.from_numpy(vt_o).to(device),
        torch.from_numpy(vt_d).to(device),
        torch.from_numpy(vt_lr).to(device),
        torch.from_numpy(ds["val_tb_val"].astype(np.float32)).to(device),
    )

    torch.manual_seed(202605)
    np.random.seed(202605)
    model = StudentNNUEV2(arch=arch, h1=h1, h2=32, h3=16).to(device)
    print(f"[DistillV2] Student V2 params: {model.count_parameters():,}")

    optimizer = torch.optim.AdamW(model.parameters(), lr=lr, weight_decay=1e-4)
    steps_per_epoch = (n_train + batch_size - 1) // batch_size
    total_steps = epochs * steps_per_epoch
    warmup_steps = min(400, steps_per_epoch // 2)

    def lr_lambda(step: int) -> float:
        if step < warmup_steps:
            return float(step + 1) / float(warmup_steps)
        prog = min(1.0, float(step - warmup_steps) / max(1.0, float(total_steps - warmup_steps)))
        return 0.02 + 0.98 * 0.5 * (1.0 + np.cos(np.pi * prog))

    scheduler = torch.optim.lr_scheduler.LambdaLR(optimizer, lr_lambda)

    rng = np.random.default_rng(20260501)
    chunk_size = 131_072  # 131K positions per C++ multi-threaded feature extraction chunk
    dummy_stm_tr = np.zeros((chunk_size,), dtype=np.uint8)

    best_score = 1e9
    best_state = None
    best_metrics = {}
    t_start = time.perf_counter()

    for ep in range(1, epochs + 1):
        model.train()
        t_ep = time.perf_counter()
        perm = rng.permutation(n_train)
        rk_perm = rng.permutation(n_rank)
        rk_cursor = 0

        sum_bce = 0.0
        sum_rk = 0.0
        sum_reg = 0.0
        n_batches = 0

        for c_start in range(0, n_train, chunk_size):
            c_end = min(n_train, c_start + chunk_size)
            c_idx = perm[c_start:c_end]
            cn = len(c_idx)
            c_sp, c_nsp, c_d, c_lr = extract_fn(tr_cpos[c_idx], dummy_stm_tr[:cn])
            c_y = tr_val[c_idx]
            c_w = tr_w[c_idx]

            # Also pre-extract ranking tuples needed for this chunk
            n_sub_batches = (cn + batch_size - 1) // batch_size
            need_rk = n_sub_batches * rank_batch
            if rk_cursor + need_rk > n_rank:
                rk_perm = rng.permutation(n_rank)
                rk_cursor = 0
            r_sel = rk_perm[rk_cursor : rk_cursor + need_rk]
            rk_cursor += need_rk

            # Flatten valid non-winning children in r_sel for one batched C++ extraction
            r_mc = rk_mcnt[r_sel]
            r_tq = rk_tq[r_sel]
            r_cp = rk_cpos[r_sel]
            r_cs = rk_cstm[r_sel]
            r_cw = rk_cwin[r_sel]

            for bi in range(n_sub_batches):
                bs = bi * batch_size
                be = min(cn, bs + batch_size)
                if be - bs < 128:
                    continue
                sp_i, sp_o = pack_ragged_sparse(c_sp[bs:be], c_nsp[bs:be])
                t_idx = torch.from_numpy(sp_i).to(device, non_blocking=True)
                t_off = torch.from_numpy(sp_o).to(device, non_blocking=True)
                t_d = torch.from_numpy(c_d[bs:be]).to(device, non_blocking=True)
                t_lr = torch.from_numpy(c_lr[bs:be]).to(device, non_blocking=True)
                t_y = torch.from_numpy(c_y[bs:be]).to(device, non_blocking=True)
                t_w = torch.from_numpy(c_w[bs:be]).to(device, non_blocking=True)

                optimizer.zero_grad(set_to_none=True)
                logits, res_logit = model(t_idx, t_off, t_d, t_lr)
                l_bce = weighted_bce_loss(logits, t_y, t_w)
                l_reg = (res_logit * res_logit).mean()

                # Same-root counterfactual ranking loss
                l_rank = logits.new_zeros(())
                if lambda_rank > 0.0 and rank_batch > 0:
                    rs = bi * rank_batch
                    re = rs + rank_batch
                    sub_mc = r_mc[rs:re]
                    sub_tq = r_tq[rs:re]
                    sub_cp = r_cp[rs:re]
                    sub_cs = r_cs[rs:re]
                    sub_cw = r_cw[rs:re]

                    valid_np = np.arange(6)[None, :] < sub_mc[:, None]
                    nonwin_np = valid_np & (sub_cw == 0)
                    nw_rows, nw_cols = np.where(nonwin_np)

                    pred_q = torch.zeros((len(sub_mc), 6), dtype=torch.float32, device=device)
                    win_mask = torch.from_numpy(valid_np & (sub_cw == 1)).to(device)
                    pred_q = torch.where(win_mask, torch.ones_like(pred_q), pred_q)

                    if len(nw_rows) > 0:
                        flat_p = np.ascontiguousarray(sub_cp[nw_rows, nw_cols])
                        flat_s = np.ascontiguousarray(sub_cs[nw_rows, nw_cols])
                        f_sp, f_nsp, f_d, f_lr = extract_fn(flat_p, flat_s)
                        fi, fo = pack_ragged_sparse(f_sp, f_nsp)
                        ch_logits, _ = model(
                            torch.from_numpy(fi).to(device, non_blocking=True),
                            torch.from_numpy(fo).to(device, non_blocking=True),
                            torch.from_numpy(f_d).to(device, non_blocking=True),
                            torch.from_numpy(f_lr).to(device, non_blocking=True),
                        )
                        # Child is opponent to move => Q(s, a) = 1 - sigmoid(V(s')) = sigmoid(-V(s'))
                        ch_q = torch.sigmoid(-ch_logits)
                        pred_q[
                            torch.from_numpy(nw_rows).to(device),
                            torch.from_numpy(nw_cols).to(device),
                        ] = ch_q

                    l_rank = same_root_ranking_loss(
                        pred_q,
                        torch.from_numpy(sub_tq).to(device),
                        torch.from_numpy(valid_np).to(device),
                    )

                loss = l_bce + lambda_rank * l_rank + lambda_reg * l_reg
                loss.backward()
                torch.nn.utils.clip_grad_norm_(model.parameters(), 2.0)
                optimizer.step()
                model.clamp_weights_for_quantization_()
                scheduler.step()

                sum_bce += float(l_bce.item())
                sum_rk += float(l_rank.item())
                sum_reg += float(l_reg.item())
                n_batches += 1

        # Validation
        model.eval()
        with torch.inference_mode():
            ml, _ = model(vm_t[0], vm_t[1], vm_t[2], vm_t[3])
            mp = torch.sigmoid(ml).clamp(EVAL_MIN, EVAL_MAX)
            vm_bce = float(weighted_bce_loss(ml, vm_t[4]).item())
            vm_mae = float((mp - vm_t[4]).abs().mean().item())

            tl, _ = model(vt_t[0], vt_t[1], vt_t[2], vt_t[3])
            tp = torch.sigmoid(tl).clamp(EVAL_MIN, EVAL_MAX)
            vt_bce = float(weighted_bce_loss(tl, vt_t[4]).item())
            vt_mae = float((tp - vt_t[4]).abs().mean().item())

        comb = vm_bce + 0.5 * vt_bce
        mark = ""
        if comb < best_score:
            best_score = comb
            best_state = {k: v.detach().cpu().clone() for k, v in model.state_dict().items()}
            best_metrics = {
                "best_epoch": ep,
                "val_mid_bce": vm_bce,
                "val_mid_mae": vm_mae,
                "val_tb4_bce": vt_bce,
                "val_tb4_mae": vt_mae,
                "w_race": float(model.w_race.item()),
            }
            mark = " *BEST*"

        print(
            f"  [Ep {ep:2d}/{epochs}] bce={sum_bce/n_batches:.5f} rk={sum_rk/n_batches:.5f} "
            f"reg={sum_reg/n_batches:.4f} lr={optimizer.param_groups[0]['lr']:.2e} | "
            f"val_mid_mae={vm_mae:.5f} bce={vm_bce:.5f} | val_tb4_mae={vt_mae:.5f} | "
            f"w_race={model.w_race.item():.3f} ({time.perf_counter()-t_ep:.1f}s){mark}",
            flush=True,
        )

    out_name = f"student_v2_{arch}_h{h1}{out_suffix}"
    ckpt_path = DISTILL_V2_DIR / f"{out_name}.pt"
    nnue_path = DISTILL_V2_DIR / f"{out_name}.nnue"
    header_out = (ROOT / "src" / "core" / "nn_weights_embed.h") if write_embed else None

    torch.save(
        {"cfg": {"arch": arch, "h1": h1, "h2": 32, "h3": 16}, "model": best_state, "metrics": best_metrics},
        ckpt_path,
    )
    export_meta = export_checkpoint_v2(
        ckpt_path,
        nnue_path,
        header_out=header_out,
        dll_path=str(DLL_PATH),
        tb_dir=str(TB_DIR),
        w1_bits=w1_bits,
        strict_t7=True,
    )

    # Quantized C++ TB4 MAE & Replay 1-ply regret
    cpp_tb = bridge.eval_nnue_file_batch(nnue_path, ds["val_tb_pos"], ds["val_tb_stm"], mode=0)
    cpp_tb_mae = float(np.mean(np.abs(cpp_tb - ds["val_tb_val"])))

    mcnt = reg_data["mcnt"]
    oracle_q = reg_data["oracle_q"]
    c_pos = reg_data["child_pos"]
    c_stm = reg_data["child_stm"]
    c_win = reg_data["child_win"]
    n_rg = len(mcnt)
    pq = np.full((n_rg, 6), -1.0, dtype=np.float32)
    for k in range(6):
        v = mcnt > k
        if not np.any(v):
            continue
        nw = v & (c_win[:, k] == 0)
        pq[v & (c_win[:, k] == 1), k] = 1.0
        if np.any(nw):
            pq[nw, k] = 1.0 - bridge.eval_nnue_file_batch(nnue_path, c_pos[nw, k], c_stm[nw, k], mode=0)
    best_o = np.max(np.where(np.arange(6)[None, :] < mcnt[:, None], oracle_q, -1.0), axis=1)
    regret = np.maximum(0.0, best_o - oracle_q[np.arange(n_rg), np.argmax(pq, axis=1)])

    summary = {
        "name": out_name,
        "arch": arch,
        "h1": h1,
        "w1_bits": w1_bits,
        "train_orbits": n_train,
        "rank_tuples": n_rank,
        "train_time_s": round(time.perf_counter() - t_start, 1),
        "float_metrics": best_metrics,
        "quantized_tb4_mae": cpp_tb_mae,
        "replay_1ply_regret": float(np.mean(regret)),
        "replay_1ply_gt005": float(np.mean(regret > 0.05)),
        "export": export_meta,
        "nnue_path": str(nnue_path),
    }
    (DISTILL_V2_DIR / f"{out_name}_summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    print(
        f"\n[DistillV2 DONE] {out_name}: q_TB4_MAE={cpp_tb_mae:.5f} (gate < 0.020) | "
        f"1-ply regret={summary['replay_1ply_regret']:.5f} (>0.05={summary['replay_1ply_gt005']*100:.2f}%) | "
        f"T7_max={export_meta['t7']['scalar_max_diff']:.6f}"
    )
    return summary


def main() -> None:
    parser = argparse.ArgumentParser(description="Phase 3 Orbit-Deduped Dataset & Multi-Objective Student V2 Distillation")
    parser.add_argument("--teacher-ckpt", default=str(V2_TEACHER_DIR / "teacher_v2_best.pt"))
    parser.add_argument("--target-orbits", type=int, default=3_600_000)
    parser.add_argument("--rank-tuples", type=int, default=450_000)
    parser.add_argument("--depth-le8", type=int, default=3)
    parser.add_argument("--depth-ge9", type=int, default=2)
    parser.add_argument("--arch", default="proto_b", choices=["proto_a", "proto_b"])
    parser.add_argument("--h1", type=int, default=64, choices=[64, 128])
    parser.add_argument("--w1-bits", type=int, default=8, choices=[8, 16])
    parser.add_argument("--epochs", type=int, default=16)
    parser.add_argument("--batch-size", type=int, default=4096)
    parser.add_argument("--rank-batch", type=int, default=512)
    parser.add_argument("--lambda-rank", type=float, default=0.35)
    parser.add_argument("--lambda-reg", type=float, default=1e-4)
    parser.add_argument("--lr", type=float, default=2.5e-3)
    parser.add_argument("--tb-weight-mult", type=float, default=1.0)
    parser.add_argument("--out-suffix", default="")
    parser.add_argument("--write-embed", action="store_true")
    parser.add_argument("--data-only", action="store_true")
    parser.add_argument("--train-only", action="store_true")
    args = parser.parse_args()

    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")
    bridge = EwnBridge(DLL_PATH, TB_DIR, num_threads=16)

    if not args.train_only:
        ck = torch.load(args.teacher_ckpt, map_location=device, weights_only=False)
        teacher = TeacherV2Net(embed_dim=384, hidden_dim=384, num_blocks=4).to(device)
        teacher.load_state_dict(ck["model"])
        teacher.eval()
        print(f"[DistillV2] Loaded Teacher V2 from {args.teacher_ckpt} (gen={ck.get('gen', '?')})")
        ds_path, rank_path = build_full_distill_dataset(
            bridge,
            teacher,
            device,
            target_total=args.target_orbits,
            num_rank_tuples=args.rank_tuples,
            depth_le8=args.depth_le8,
            depth_ge9=args.depth_ge9,
        )
    else:
        ds_path = DISTILL_V2_DIR / "distill_v2_dataset.npz"
        rank_path = DISTILL_V2_DIR / "ranking_tuples_v2.npz"

    if not args.data_only:
        train_student_v2_distill(
            ds_path=ds_path,
            rank_path=rank_path,
            arch=args.arch,
            h1=args.h1,
            w1_bits=args.w1_bits,
            epochs=args.epochs,
            batch_size=args.batch_size,
            rank_batch=args.rank_batch,
            lambda_rank=args.lambda_rank,
            lambda_reg=args.lambda_reg,
            lr=args.lr,
            write_embed=args.write_embed,
            tb_weight_mult=args.tb_weight_mult,
            out_suffix=args.out_suffix,
        )


if __name__ == "__main__":
    main()
