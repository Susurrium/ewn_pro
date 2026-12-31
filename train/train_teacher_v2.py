"""
Teacher V2 Training Pipeline (Design2.md Section 6.1):
  - Single persistent AdamW optimizer + smooth single CosineAnnealingLR (NEVER reset across gens!)
  - Rolling 8-way orbit-deduplicated replay pool (2,000,000+ unique 8-way orbits)
  - Strictly orbit-disjoint held-out validation sets (general val + k<=4 TB val + replay regret)
  - High-SNR exact search labels via ewn_bridge.dll (d=2 bootstrap -> d=3 exact + full k<=4 TB, MPC OFF)
  - Target: 0.9 * V_search + 0.1 * z for k>=5; exact TB truth (weight=1.5) for k<=4
"""

from __future__ import annotations

import argparse
import json
import sys
import time
from pathlib import Path
from typing import Tuple

import numpy as np
import torch
import torch.nn.functional as F

ROOT = Path(__file__).resolve().parent.parent  # ewn_pro
sys.path.insert(0, str(ROOT / "train"))

from bridge_wrapper import EwnBridge
from features_v2 import EVAL_MAX, EVAL_MIN, compute_orbit_keys, pack_ragged_sparse
from student_v2 import weighted_bce_loss
from teacher_v2 import TeacherV2Net

DLL_PATH = ROOT / "build" / "ewn_bridge.dll"
TB_DIR = ROOT / "train" / "workspace" / "tb"
V2_DIR = ROOT / "train" / "workspace" / "teacher_v2"
V1_DISTILL_BIN = ROOT / "train" / "workspace" / "distill" / "distill_train.bin"
PHASE2_DIR = ROOT / "train" / "workspace" / "phase2_proto"

DISTILL_DTYPE = np.dtype(
    [
        ("pos", np.int8, (12,)),
        ("stm", np.uint8),
        ("soft_v", np.float32),
    ],
    align=False,
)


class OrbitReplayPool:
    """
    Rolling 8-way orbit-deduplicated replay pool (2M+ unique canonical orbits).
    Stores canonicalized pos [cap, 12] (stm is always RED=0), target [cap], weight [cap].
    When an existing orbit is seen again, its target/weight is refreshed in-place (higher-SNR newer gen).
    Strictly rejects any orbit key present in `forbidden_val_keys`.
    """

    def __init__(self, capacity: int, forbidden_val_keys: set[bytes]):
        self.capacity = capacity
        self.forbidden = forbidden_val_keys
        self.pos = np.zeros((capacity, 12), dtype=np.int8)
        self.target = np.zeros((capacity,), dtype=np.float32)
        self.weight = np.ones((capacity,), dtype=np.float32)
        self.key_to_slot: dict[bytes, int] = {}
        self.slot_to_key: list[bytes | None] = [None] * capacity
        self.size = 0
        self.cursor = 0

    def add_batch(
        self,
        bridge: EwnBridge,
        raw_pos: np.ndarray,
        raw_stm: np.ndarray,
        targets: np.ndarray,
        weights: np.ndarray,
    ) -> Tuple[int, int]:
        if len(raw_stm) == 0:
            return 0, 0
        cpos, _ = bridge.canonicalize_8way_batch(raw_pos, raw_stm)
        # First deduplicate within incoming batch (keep last = freshest)
        keys_v = np.ascontiguousarray(cpos).view(np.dtype((np.void, 12))).ravel()
        # Reverse so np.unique keeps the last occurrence
        _, rev_idx = np.unique(keys_v[::-1], return_index=True)
        keep_idx = (len(keys_v) - 1) - rev_idx

        added_new = 0
        updated = 0
        raw_bytes = np.ascontiguousarray(cpos[keep_idx]).tobytes()
        t_sub = targets[keep_idx]
        w_sub = weights[keep_idx]
        cp_sub = cpos[keep_idx]

        for i in range(len(keep_idx)):
            kb = raw_bytes[i * 12 : (i + 1) * 12]
            if kb in self.forbidden:
                continue
            slot = self.key_to_slot.get(kb)
            if slot is not None:
                self.target[slot] = t_sub[i]
                self.weight[slot] = w_sub[i]
                updated += 1
            else:
                if self.size < self.capacity:
                    slot = self.size
                    self.size += 1
                else:
                    slot = self.cursor
                    self.cursor = (self.cursor + 1) % self.capacity
                    old_k = self.slot_to_key[slot]
                    if old_k is not None:
                        self.key_to_slot.pop(old_k, None)
                self.pos[slot] = cp_sub[i]
                self.target[slot] = t_sub[i]
                self.weight[slot] = w_sub[i]
                self.key_to_slot[kb] = slot
                self.slot_to_key[slot] = kb
                added_new += 1
        return added_new, updated


def run_selfplay_batch_v2(
    bridge: EwnBridge,
    teacher: TeacherV2Net,
    device: torch.device,
    num_games: int,
    search_depth: int,
    seed: int,
    temp_plies: int = 10,
    temp_scale: float = 0.06,
    eval_batch_size: int = 32768,
) -> Tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray]:
    """
    Plays `num_games` batched self-play games using Teacher V2 + exact search (MPC OFF) + full k<=4 TB.
    Returns (pos [M, 12], stm [M], search_v [M], game_z [M]).
    """
    rng = np.random.default_rng(seed)
    red_codes = rng.integers(0, 720, size=num_games, dtype=np.int32)
    blue_codes = rng.integers(0, 720, size=num_games, dtype=np.int32)
    pos, stm = bridge.setup_games(red_codes, blue_codes)

    active = np.ones((num_games,), dtype=bool)
    winners = np.full((num_games,), -1, dtype=np.int8)

    # Store per-ply trajectories
    rec_pos = []
    rec_stm = []
    rec_sv = []
    rec_gid = []

    sess = bridge.create_session()
    ply = 0
    try:
        while np.any(active) and ply < 80:
            act_idx = np.where(active)[0]
            sub_p = pos[act_idx]
            sub_s = stm[act_idx]
            dice = rng.integers(1, 7, size=len(act_idx), dtype=np.uint8)

            # Adaptive exact depth: keep leaf batches crisp on early/mid/late game
            # Use full requested `search_depth` (2 or 3)
            leaf_p, leaf_s = bridge.expand_batch_canon8(sess, sub_p, sub_s, depth=search_depth, use_tb=True)
            if len(leaf_s) > 0:
                lv = teacher.predict_probs_bridge(
                    bridge, leaf_p, leaf_s, device=device, batch_size=eval_batch_size, use_bf16=True
                )
            else:
                lv = np.empty((0,), dtype=np.float32)

            chance_v, mcnt, moves, move_q = bridge.backup_batch(sess, sub_p, sub_s, lv, dice)

            rec_pos.append(sub_p.copy())
            rec_stm.append(sub_s.copy())
            rec_sv.append(chance_v.copy())
            rec_gid.append(act_idx.astype(np.int32))

            # Move selection: multi-temperature softmax exploration in early plies, greedy thereafter
            chosen_moves = np.empty((len(act_idx), 3), dtype=np.uint8)
            if ply < temp_plies and temp_scale > 0.0:
                # Vectorized softmax over valid moves
                valid = np.arange(6)[None, :] < mcnt[:, None]
                q_masked = np.where(valid, move_q, -1e9)
                q_max = q_masked.max(axis=1, keepdims=True)
                # Use mixed temperatures: half sharp (temp_scale*0.5), half exploratory (temp_scale*1.5)
                t_vec = np.where((act_idx & 1) == 0, temp_scale * 0.5, temp_scale * 1.5)[:, None]
                ex = np.where(valid, np.exp(np.clip((q_masked - q_max) / t_vec, -40.0, 0.0)), 0.0)
                probs = ex / np.maximum(ex.sum(axis=1, keepdims=True), 1e-12)
                cdf = np.cumsum(probs, axis=1)
                u = rng.random(size=(len(act_idx), 1))
                sel_k = np.argmax(u <= cdf, axis=1)
                sel_k = np.minimum(sel_k, np.maximum(mcnt - 1, 0))
            else:
                valid = np.arange(6)[None, :] < mcnt[:, None]
                sel_k = np.argmax(np.where(valid, move_q, -1e9), axis=1)

            chosen_moves = moves[np.arange(len(act_idx)), sel_k]
            w_step = bridge.step_games(sub_p, sub_s, chosen_moves)
            pos[act_idx] = sub_p
            stm[act_idx] = sub_s

            done_mask = w_step >= 0
            if np.any(done_mask):
                done_gids = act_idx[done_mask]
                winners[done_gids] = w_step[done_mask]
                active[done_gids] = False
            ply += 1
    finally:
        bridge.destroy_session(sess)

    all_pos = np.concatenate(rec_pos, axis=0)
    all_stm = np.concatenate(rec_stm, axis=0)
    all_sv = np.concatenate(rec_sv, axis=0)
    all_gid = np.concatenate(rec_gid, axis=0)
    all_win = winners[all_gid]

    # Filter out any unfinished games (should be 0)
    ok = all_win >= 0
    all_pos = all_pos[ok]
    all_stm = all_stm[ok]
    all_sv = all_sv[ok]
    all_z = (all_win[ok] == all_stm).astype(np.float32)
    return all_pos, all_stm, all_sv, all_z


@torch.inference_mode()
def evaluate_teacher_v2(
    teacher: TeacherV2Net,
    bridge: EwnBridge,
    val_mid: tuple[np.ndarray, np.ndarray, np.ndarray],
    val_tb: tuple[np.ndarray, np.ndarray, np.ndarray],
    reg_data: dict,
    device: torch.device,
) -> dict:
    teacher.eval()
    vm_p, vm_s, vm_y = val_mid
    vt_p, vt_s, vt_y = val_tb

    pred_m = teacher.predict_probs_bridge(bridge, vm_p, vm_s, device=device)
    pred_t = teacher.predict_probs_bridge(bridge, vt_p, vt_s, device=device)

    eps = 1e-6
    pm_c = np.clip(pred_m, eps, 1.0 - eps)
    pt_c = np.clip(pred_t, eps, 1.0 - eps)
    mid_bce = float(-np.mean(vm_y * np.log(pm_c) + (1.0 - vm_y) * np.log(1.0 - pm_c)))
    mid_mae = float(np.mean(np.abs(pred_m - vm_y)))
    tb_bce = float(-np.mean(vt_y * np.log(pt_c) + (1.0 - vt_y) * np.log(1.0 - pt_c)))
    tb_mae = float(np.mean(np.abs(pred_t - vt_y)))

    # 1-ply replay regret against Phase 0/2 2,000-pos oracle set
    mcnt = reg_data["mcnt"]
    oracle_q = reg_data["oracle_q"]
    child_pos = reg_data["child_pos"]
    child_stm = reg_data["child_stm"]
    child_win = reg_data["child_win"]
    n = len(mcnt)
    pred_q = np.full((n, 6), -1.0, dtype=np.float32)
    for k in range(6):
        valid = mcnt > k
        if not np.any(valid):
            continue
        non_win = valid & (child_win[:, k] == 0)
        pred_q[valid & (child_win[:, k] == 1), k] = 1.0
        if np.any(non_win):
            opp_v = teacher.predict_probs_bridge(
                bridge, child_pos[non_win, k], child_stm[non_win, k], device=device
            )
            pred_q[non_win, k] = 1.0 - opp_v
    best_o = np.max(np.where(np.arange(6)[None, :] < mcnt[:, None], oracle_q, -1.0), axis=1)
    chosen_o = oracle_q[np.arange(n), np.argmax(pred_q, axis=1)]
    regret = np.maximum(0.0, best_o - chosen_o)

    return {
        "val_mid_bce": mid_bce,
        "val_mid_mae": mid_mae,
        "val_tb4_bce": tb_bce,
        "val_tb4_mae": tb_mae,
        "replay_1ply_regret": float(np.mean(regret)),
        "replay_1ply_gt005": float(np.mean(regret > 0.05)),
        "w_race": float(teacher.w_race.item()),
    }


def train_steps_from_pool(
    teacher: TeacherV2Net,
    optimizer: torch.optim.Optimizer,
    scheduler: torch.optim.lr_scheduler.LRScheduler,
    bridge: EwnBridge,
    pool: OrbitReplayPool,
    device: torch.device,
    num_steps: int,
    batch_size: int,
    rng: np.random.Generator,
    chunk_extract: int = 65536,
) -> float:
    """Samples `num_steps * batch_size` positions from the orbit pool and updates Teacher V2 in BF16."""
    teacher.train()
    total_samples = num_steps * batch_size
    dummy_stm = np.zeros((chunk_extract,), dtype=np.uint8)
    amp_enabled = device.type == "cuda"

    loss_sum = 0.0
    steps_done = 0
    remaining = total_samples

    while remaining > 0:
        take = min(remaining, chunk_extract)
        idx = rng.integers(0, pool.size, size=take)
        sub_p = pool.pos[idx]
        sub_y = pool.target[idx]
        sub_w = pool.weight[idx]

        # Multi-threaded C++ feature extraction (~40ms for 65K positions!)
        sp, nsp, dense, lr = bridge.extract_features_v2_batch(sub_p, dummy_stm[:take])

        for s in range(0, take, batch_size):
            e = min(take, s + batch_size)
            if e - s < 64:
                continue
            sp_i, sp_o = pack_ragged_sparse(sp[s:e], nsp[s:e])
            t_idx = torch.from_numpy(sp_i).to(device, non_blocking=True)
            t_off = torch.from_numpy(sp_o).to(device, non_blocking=True)
            t_d = torch.from_numpy(dense[s:e]).to(device, non_blocking=True)
            t_lr = torch.from_numpy(lr[s:e]).to(device, non_blocking=True)
            t_y = torch.from_numpy(sub_y[s:e]).to(device, non_blocking=True)
            t_w = torch.from_numpy(sub_w[s:e]).to(device, non_blocking=True)

            optimizer.zero_grad(set_to_none=True)
            with torch.amp.autocast(device_type=device.type, dtype=torch.bfloat16, enabled=amp_enabled):
                logits, res_logit = teacher(t_idx, t_off, t_d, t_lr)
                loss = weighted_bce_loss(logits.float(), t_y, t_w) + 5e-5 * (res_logit.float() ** 2).mean()
            loss.backward()
            torch.nn.utils.clip_grad_norm_(teacher.parameters(), 2.0)
            optimizer.step()
            scheduler.step()
            loss_sum += float(loss.item())
            steps_done += 1

        remaining -= take

    return loss_sum / max(1, steps_done)


def main() -> None:
    parser = argparse.ArgumentParser(description="Train Teacher V2 (Design2.md Section 6.1)")
    parser.add_argument("--gens", type=int, default=16, help="Total self-play generations")
    parser.add_argument("--games-per-gen", type=int, default=8192, help="Self-play games per generation")
    parser.add_argument("--pool-cap", type=int, default=2_200_000, help="Rolling orbit-deduped pool capacity")
    parser.add_argument("--batch-size", type=int, default=4096)
    parser.add_argument("--steps-warmup", type=int, default=350, help="Bootstrap training steps on Gen 0")
    parser.add_argument("--steps-per-gen", type=int, default=220, help="Training steps per self-play gen")
    parser.add_argument("--lr", type=float, default=1.5e-3)
    parser.add_argument("--d3-start-gen", type=int, default=6, help="Switch self-play to exact d=3 at this gen")
    parser.add_argument("--out-dir", default=str(V2_DIR), help="Output directory for checkpoints & logs")
    parser.add_argument("--save-pool", action="store_true", help="Save final orbit replay pool for Phase 3 distill")
    args = parser.parse_args()

    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")
    print(f"[TeacherV2] Device={device}, gens={args.gens}, games/gen={args.games_per_gen}, pool_cap={args.pool_cap:,}, out={out_dir}")

    bridge = EwnBridge(DLL_PATH, TB_DIR, num_threads=16)

    # Load fixed orbit-disjoint validation sets from Phase 2
    p2_ds = np.load(PHASE2_DIR / "proto_dataset.npz")
    val_mid = (p2_ds["val_mid_pos"], p2_ds["val_mid_stm"], p2_ds["val_mid_val"])
    val_tb = (p2_ds["val_tb_pos"], p2_ds["val_tb_stm"], p2_ds["val_tb_val"])
    reg_data = dict(np.load(PHASE2_DIR / "replay_regret_2000.npz"))

    # Collect ALL validation orbit keys to strictly exclude them from training pool!
    val_keys_m = compute_orbit_keys(val_mid[0], val_mid[1], bridge=bridge)
    val_keys_t = compute_orbit_keys(val_tb[0], val_tb[1], bridge=bridge)
    val_keys_r = compute_orbit_keys(reg_data["pos"], reg_data["stm"], bridge=bridge)
    forbidden = set(val_keys_m.tobytes()[i : i + 12] for i in range(0, len(val_keys_m) * 12, 12))
    forbidden.update(val_keys_t.tobytes()[i : i + 12] for i in range(0, len(val_keys_t) * 12, 12))
    forbidden.update(val_keys_r.tobytes()[i : i + 12] for i in range(0, len(val_keys_r) * 12, 12))
    print(f"[TeacherV2] Reserved {len(forbidden):,} strictly orbit-disjoint validation keys")

    pool = OrbitReplayPool(capacity=args.pool_cap, forbidden_val_keys=forbidden)
    teacher = TeacherV2Net(embed_dim=384, hidden_dim=384, num_blocks=4).to(device)
    print(f"[TeacherV2] Model params: {teacher.count_parameters():,}")

    # SINGLE PERSISTENT AdamW + smooth single CosineAnnealingLR (Design2.md Section 6.1 iron rule!)
    total_steps = args.steps_warmup + args.gens * args.steps_per_gen
    optimizer = torch.optim.AdamW(teacher.parameters(), lr=args.lr, weight_decay=1e-4)
    warmup_steps = 80

    def lr_lambda(step: int) -> float:
        if step < warmup_steps:
            return float(step + 1) / float(warmup_steps)
        prog = min(1.0, float(step - warmup_steps) / max(1.0, float(total_steps - warmup_steps)))
        return 0.04 + 0.96 * 0.5 * (1.0 + np.cos(np.pi * prog))

    scheduler = torch.optim.lr_scheduler.LambdaLR(optimizer, lr_lambda)
    rng = np.random.default_rng(20260301)

    t_start = time.perf_counter()
    log_rows = []

    # ---- Gen 0: Bootstrap pool with V1 selfplay pool + exact k<=4 TB + 5-piece boundary ----
    print("\n[TeacherV2] Gen 0: Bootstrapping orbit-deduped replay pool...")
    raw_v1 = np.fromfile(V1_DISTILL_BIN, dtype=DISTILL_DTYPE)
    # Keep k>=5 from V1 pool with soft labels (down-weighted to 0.7 as initial bootstrap)
    k_v1 = (raw_v1["pos"] >= 0).sum(axis=1)
    m_v1 = k_v1 >= 5
    n_new, _ = pool.add_batch(
        bridge,
        raw_v1["pos"][m_v1],
        raw_v1["stm"][m_v1],
        np.clip(raw_v1["soft_v"][m_v1], EVAL_MIN, EVAL_MAX),
        np.full((int(m_v1.sum()),), 0.7, dtype=np.float32),
    )
    # Add 250K stratified exact k<=4 TB anchor positions
    tb_p, tb_s, tb_v = bridge.sample_tb_k4_batch(seed=20260300, count=250_000)
    n_tb, _ = pool.add_batch(bridge, tb_p, tb_s, tb_v, np.full((len(tb_v),), 1.5, dtype=np.float32))
    print(f"  Gen 0 pool: +{n_new:,} V1 mid orbits, +{n_tb:,} exact TB4 orbits => total {pool.size:,}")

    tr_loss = train_steps_from_pool(
        teacher, optimizer, scheduler, bridge, pool, device, args.steps_warmup, args.batch_size, rng
    )
    ev0 = evaluate_teacher_v2(teacher, bridge, val_mid, val_tb, reg_data, device)
    ev0.update({"gen": 0, "pool_size": pool.size, "train_loss": tr_loss, "elapsed_s": time.perf_counter() - t_start})
    log_rows.append(ev0)
    print(
        f"  [Gen  0] pool={pool.size:,} loss={tr_loss:.5f} | "
        f"val_mid_mae={ev0['val_mid_mae']:.5f} val_tb4_mae={ev0['val_tb4_mae']:.5f} | "
        f"replay_regret={ev0['replay_1ply_regret']:.5f} (>0.05={ev0['replay_1ply_gt005']*100:.2f}%) | "
        f"w_race={ev0['w_race']:.3f} ({ev0['elapsed_s']:.1f}s)"
    )

    best_score = ev0["val_tb4_mae"] + ev0["replay_1ply_regret"] * 2.0
    best_path = out_dir / "teacher_v2_best.pt"
    torch.save({"gen": 0, "model": teacher.state_dict(), "metrics": ev0}, best_path)

    # ---- Generations 1 .. args.gens: Self-Play + Exact Deep Search + TB4 Refresh ----
    for gen in range(1, args.gens + 1):
        tg0 = time.perf_counter()
        depth = 3 if gen >= args.d3_start_gen else 2
        # Play games (slightly fewer games at d=3 to keep wall-clock fast while labeling every state deeply)
        n_games = args.games_per_gen if depth == 2 else max(2048, args.games_per_gen // 2)
        sp_pos, sp_stm, sp_sv, sp_z = run_selfplay_batch_v2(
            bridge,
            teacher,
            device,
            num_games=n_games,
            search_depth=depth,
            seed=20260300 + gen * 101,
            temp_plies=10 if gen < args.gens - 2 else 6,
            temp_scale=0.06 if gen < args.gens - 2 else 0.03,
        )

        # Override any k<=4 positions with exact TB truth; blend 0.9*V_search + 0.1*z for k>=5
        tb_probe = bridge.probe_tb_batch(sp_pos, sp_stm)
        is_tb = tb_probe >= 0.0
        targets = np.where(is_tb, tb_probe, 0.9 * sp_sv + 0.1 * sp_z).astype(np.float32)
        weights = np.where(is_tb, 1.5, 1.0).astype(np.float32)

        added, updated = pool.add_batch(bridge, sp_pos, sp_stm, targets, weights)

        # Every generation also inject fresh exact k<=4 TB orbits + 5-piece exact-d2/d3 boundary orbits
        tb_p, tb_s, tb_v = bridge.sample_tb_k4_batch(seed=20265000 + gen * 37, count=30_000)
        a_tb, u_tb = pool.add_batch(bridge, tb_p, tb_s, tb_v, np.full((len(tb_v),), 1.5, dtype=np.float32))

        p5_p, p5_s = bridge.sample_5piece_batch(seed=20269000 + gen * 53, count=16_384)
        sess = bridge.create_session()
        try:
            lp, ls = bridge.expand_batch_canon8(sess, p5_p, p5_s, depth=depth, use_tb=True)
            lv = (
                teacher.predict_probs_bridge(bridge, lp, ls, device=device)
                if len(ls) > 0
                else np.empty((0,), dtype=np.float32)
            )
            p5_v, _, _, _ = bridge.backup_batch(sess, p5_p, p5_s, lv, np.zeros((len(p5_s),), dtype=np.uint8))
        finally:
            bridge.destroy_session(sess)
        a_5p, _ = pool.add_batch(
            bridge, p5_p, p5_s, np.clip(p5_v, EVAL_MIN, EVAL_MAX), np.full((len(p5_v),), 1.2, dtype=np.float32)
        )

        t_sp = time.perf_counter() - tg0
        tr_loss = train_steps_from_pool(
            teacher, optimizer, scheduler, bridge, pool, device, args.steps_per_gen, args.batch_size, rng
        )
        ev = evaluate_teacher_v2(teacher, bridge, val_mid, val_tb, reg_data, device)
        cur_lr = optimizer.param_groups[0]["lr"]
        ev.update(
            {
                "gen": gen,
                "depth": depth,
                "games": n_games,
                "raw_sp_pos": int(len(sp_stm)),
                "added_orbits": int(added + a_tb + a_5p),
                "updated_orbits": int(updated + u_tb),
                "pool_size": pool.size,
                "train_loss": tr_loss,
                "lr": cur_lr,
                "gen_s": time.perf_counter() - tg0,
                "sp_s": t_sp,
                "elapsed_s": time.perf_counter() - t_start,
            }
        )
        log_rows.append(ev)

        score = ev["val_tb4_mae"] + ev["replay_1ply_regret"] * 2.0
        mark = ""
        if score < best_score:
            best_score = score
            torch.save({"gen": gen, "model": teacher.state_dict(), "metrics": ev}, best_path)
            mark = " *BEST*"

        print(
            f"  [Gen {gen:2d} d={depth}] pool={pool.size:,} (+{added+a_tb+a_5p:,}/~{updated+u_tb:,}) "
            f"loss={tr_loss:.5f} lr={cur_lr:.2e} | "
            f"tb4_mae={ev['val_tb4_mae']:.5f} mid_mae={ev['val_mid_mae']:.5f} | "
            f"regret={ev['replay_1ply_regret']:.5f} (>0.05={ev['replay_1ply_gt005']*100:.2f}%) | "
            f"sp={t_sp:.1f}s tot={ev['gen_s']:.1f}s{mark}",
            flush=True,
        )

    final_path = out_dir / "teacher_v2_final.pt"
    torch.save({"gen": args.gens, "model": teacher.state_dict(), "metrics": log_rows[-1]}, final_path)
    (out_dir / "train_log_v2.json").write_text(json.dumps(log_rows, indent=2), encoding="utf-8")

    if args.save_pool:
        pool_path = out_dir / "teacher_v2_orbit_pool.npz"
        np.savez(
            pool_path,
            cpos=pool.pos[: pool.size],
            target=pool.target[: pool.size],
            weight=pool.weight[: pool.size],
        )
        print(f"[TeacherV2] Saved orbit pool ({pool.size:,} unique 8-way orbits) to {pool_path}")

    print(f"[TeacherV2] DONE in {time.perf_counter()-t_start:.1f}s. Best={best_path}, Final={final_path}")


if __name__ == "__main__":
    main()
