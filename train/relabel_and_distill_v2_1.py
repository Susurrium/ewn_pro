"""
Relabels the cached 3.52M multi-source 8-way orbit dataset + 466K ranking tuples using
lossless 3403-dim Teacher V2.1 (exact d=3 for k<=8, d=2 for k>=9, complete k<=4 TB, MPC OFF),
augments with +320K extra strictly orbit-disjoint k<=4 exact TB orbits (total ~3.84M unique orbits),
and distills Student V2.1 (H64 & H128) with multi-objective loss + T7 verification.
"""

from __future__ import annotations

import argparse
import json
import sys
import time
from pathlib import Path

import numpy as np
import torch

ROOT = Path(__file__).resolve().parent.parent  # ewn_pro
sys.path.insert(0, str(ROOT / "train"))

from bridge_wrapper import EwnBridge
from distill_student_v2 import (
    DISTILL_V2_DIR,
    DLL_PATH,
    PHASE2_DIR,
    TB_DIR,
    build_ranking_tuples,
    label_positions_exact,
    train_student_v2_distill,
)
from features_v2 import compute_orbit_keys
from teacher_v2 import TeacherV2Net

TEACHER_V21_CKPT = ROOT / "train" / "workspace" / "teacher_v2_1" / "teacher_v2_best.pt"
OUT_DIR = ROOT / "train" / "workspace" / "distill_v2_1"


def build_v21_relabeled_dataset(
    bridge: EwnBridge,
    teacher: TeacherV2Net,
    device: torch.device,
    extra_tb: int = 320_000,
    num_rank_tuples: int = 500_000,
) -> tuple[Path, Path]:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    ds_out = OUT_DIR / "distill_v21_dataset.npz"
    rk_out = OUT_DIR / "ranking_tuples_v21.npz"

    if ds_out.exists() and rk_out.exists():
        print(f"[V2.1] Reusing cached {ds_out} & {rk_out}")
        return ds_out, rk_out

    t0 = time.perf_counter()
    rng = np.random.default_rng(20260901)

    old_ds = np.load(DISTILL_V2_DIR / "distill_v2_dataset.npz")
    tr_cpos = old_ds["train_cpos"]
    tr_w = old_ds["train_w"].astype(np.float32)
    val_mid_pos = old_ds["val_mid_pos"]
    val_mid_stm = old_ds["val_mid_stm"]
    val_tb_pos = old_ds["val_tb_pos"]
    val_tb_stm = old_ds["val_tb_stm"]
    val_tb_val = old_ds["val_tb_val"]

    reg_data = dict(np.load(PHASE2_DIR / "replay_regret_2000.npz"))

    # 1. Relabel Gold Val (20,000 orbits) with lossless Teacher V2.1 at exact d=3 + TB4
    val_mid_v21 = label_positions_exact(
        bridge, teacher, device, val_mid_pos, val_mid_stm, depth_le8=3, depth_ge9=3, tag="GoldVal21"
    )

    # 2. Collect all existing & validation orbit keys to inject +320K strictly unique & val-disjoint k<=4 TB orbits
    seen = set()
    for arr_b in [
        np.ascontiguousarray(tr_cpos).tobytes(),
        compute_orbit_keys(val_mid_pos, val_mid_stm, bridge=bridge).tobytes(),
        compute_orbit_keys(val_tb_pos, val_tb_stm, bridge=bridge).tobytes(),
        compute_orbit_keys(reg_data["pos"], reg_data["stm"], bridge=bridge).tobytes(),
    ]:
        for i in range(0, len(arr_b), 12):
            seen.add(arr_b[i : i + 12])

    tb_p, tb_s, tb_v = bridge.sample_tb_k4_batch(seed=20260999, count=int(extra_tb * 1.5))
    tb_cpos, _ = bridge.canonicalize_8way_batch(tb_p, tb_s)
    tb_keys = np.ascontiguousarray(tb_cpos).view(np.dtype((np.void, 12))).ravel()
    _, u_idx = np.unique(tb_keys, return_index=True)
    u_idx = rng.permutation(u_idx)

    raw_b = np.ascontiguousarray(tb_cpos[u_idx]).tobytes()
    kept_slots = []
    for i in range(len(u_idx)):
        kb = raw_b[i * 12 : (i + 1) * 12]
        if kb not in seen:
            seen.add(kb)
            kept_slots.append(u_idx[i])
            if len(kept_slots) >= extra_tb:
                break
    kept_idx = np.asarray(kept_slots, dtype=np.int64)
    extra_cpos = np.ascontiguousarray(tb_cpos[kept_idx], dtype=np.int8)
    extra_vals = tb_v[kept_idx].astype(np.float32)
    extra_w = np.full((len(extra_vals),), 1.75, dtype=np.float32)
    print(f"[V2.1] Added +{len(extra_vals):,} fresh strictly orbit-disjoint k<=4 exact TB orbits", flush=True)

    all_cpos = np.concatenate([tr_cpos, extra_cpos], axis=0)
    all_w = np.concatenate([tr_w, extra_w], axis=0)
    all_stm = np.zeros((len(all_cpos),), dtype=np.uint8)

    # 3. Relabel all non-TB orbits with Teacher V2.1 (d=3 for k=5..8, d=2 for k>=9, exact TB for k<=4)
    all_v = np.empty((len(all_cpos),), dtype=np.float32)
    k_all = (all_cpos >= 0).sum(axis=1)
    m_tb = k_all <= 4
    # Fill existing TB4 + extra TB4 with exact TB probe
    all_v[m_tb] = bridge.probe_tb_batch(all_cpos[m_tb], all_stm[m_tb])
    m_mid = ~m_tb
    print(
        f"[V2.1] Total unique 8-way orbits={len(all_cpos):,} "
        f"(exact TB4={int(m_tb.sum()):,}, to-relabel={int(m_mid.sum()):,})",
        flush=True,
    )
    all_v[m_mid] = label_positions_exact(
        bridge, teacher, device, all_cpos[m_mid], all_stm[m_mid], depth_le8=3, depth_ge9=2, tag="RelabelV21"
    )

    perm = rng.permutation(len(all_cpos))
    all_cpos = all_cpos[perm]
    all_v = all_v[perm]
    all_w = all_w[perm]

    np.savez(
        ds_out,
        train_cpos=all_cpos,
        train_val=all_v,
        train_w=all_w,
        val_mid_pos=val_mid_pos,
        val_mid_stm=val_mid_stm,
        val_mid_val=val_mid_v21,
        val_tb_pos=val_tb_pos,
        val_tb_stm=val_tb_stm,
        val_tb_val=val_tb_val,
    )
    print(f"[V2.1] Saved {ds_out} ({len(all_cpos):,} unique 8-way orbits) in {time.perf_counter()-t0:.1f}s")

    # 4. Build 500K same-root counterfactual ranking tuples with Teacher V2.1!
    m_k5 = (all_cpos >= 0).sum(axis=1) >= 5
    rk_cands = all_cpos[m_k5]
    rk_stm = np.zeros((len(rk_cands),), dtype=np.uint8)
    # Temporarily point DISTILL_V2_DIR output path cleanly
    import distill_student_v2 as dsv2
    orig_dir = dsv2.DISTILL_V2_DIR
    dsv2.DISTILL_V2_DIR = OUT_DIR
    try:
        built_rk = build_ranking_tuples(
            bridge, teacher, device, rk_cands, rk_stm, num_tuples=num_rank_tuples, seed=20260955, depth_le8=3, depth_ge9=2
        )
        if built_rk != rk_out:
            built_rk.replace(rk_out)
    finally:
        dsv2.DISTILL_V2_DIR = orig_dir

    return ds_out, rk_out


def main() -> None:
    parser = argparse.ArgumentParser(description="Relabel & Distill Student V2.1 (3403-dim lossless)")
    parser.add_argument("--teacher-ckpt", default=str(TEACHER_V21_CKPT))
    parser.add_argument("--extra-tb", type=int, default=320_000)
    parser.add_argument("--rank-tuples", type=int, default=500_000)
    parser.add_argument("--epochs", type=int, default=36)
    parser.add_argument("--train-only", action="store_true")
    args = parser.parse_args()

    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")
    bridge = EwnBridge(DLL_PATH, TB_DIR, num_threads=16)

    if not args.train_only:
        ck = torch.load(args.teacher_ckpt, map_location=device, weights_only=False)
        teacher = TeacherV2Net(embed_dim=384, hidden_dim=384, num_blocks=4).to(device)
        teacher.load_state_dict(ck["model"])
        teacher.eval()
        print(f"[V2.1] Loaded Teacher V2.1 from {args.teacher_ckpt} (gen={ck.get('gen', '?')})")
        ds_out, rk_out = build_v21_relabeled_dataset(
            bridge, teacher, device, extra_tb=args.extra_tb, num_rank_tuples=args.rank_tuples
        )
    else:
        ds_out = OUT_DIR / "distill_v21_dataset.npz"
        rk_out = OUT_DIR / "ranking_tuples_v21.npz"

    import distill_student_v2 as dsv2
    dsv2.DISTILL_V2_DIR = OUT_DIR

    # Distill BOTH H64 and H128 on the 3.84M lossless dataset + 500K ranking tuples!
    for h1 in (64, 128):
        train_student_v2_distill(
            ds_path=ds_out,
            rank_path=rk_out,
            arch="proto_b",
            h1=h1,
            w1_bits=16,
            epochs=args.epochs,
            batch_size=4096,
            rank_batch=512,
            lambda_rank=0.45,
            lambda_reg=2e-5,
            lr=3e-3,
            write_embed=False,
            tb_weight_mult=1.6,
            out_suffix="_v21",
        )


if __name__ == "__main__":
    main()
