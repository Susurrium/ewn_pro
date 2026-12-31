"""
Teacher V2 Network (Design2.md Section 6.1):
  - Shares exact Race-CDF residual skip connection:
      logit(s) = w_r * logit(clamp(P_race(s), 1e-5, 1 - 1e-5)) + f_teacher(Phi_canon8(s))
  - Uses exact 8-way canonical FeaturesV2 (2353 sparse + 24 dense) — inherently 100% 8-way invariant
    (zero symmetry error without needing 8x TTA at inference!).
  - High-capacity Pre-LN Residual MLP (~1.8M-2.3M parameters) optimized for RTX 5070 Ti BF16 throughput.
"""

from __future__ import annotations

import numpy as np
import torch
import torch.nn as nn

from features_v2 import EVAL_MAX, EVAL_MIN, NUM_DENSE_V2, NUM_SPARSE_V2, pack_ragged_sparse


class PreLNResBlock(nn.Module):
    def __init__(self, dim: int, dropout: float = 0.0):
        super().__init__()
        self.norm = nn.LayerNorm(dim)
        self.fc1 = nn.Linear(dim, dim)
        self.act = nn.GELU()
        self.fc2 = nn.Linear(dim, dim)
        self.drop = nn.Dropout(dropout) if dropout > 0.0 else nn.Identity()

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        h = self.norm(x)
        h = self.fc1(h)
        h = self.act(h)
        h = self.drop(h)
        h = self.fc2(h)
        return x + h


class TeacherV2Net(nn.Module):
    """
    ~1.9M-parameter Race-CDF Residual Pre-LN ResMLP Teacher V2.
    Input: ragged sparse (indices, offsets) from FeaturesV2 + dense [B, 24] + logit_race [B].
    Output: (total_logit [B], res_logit [B]).
    """

    def __init__(
        self,
        embed_dim: int = 384,
        hidden_dim: int = 384,
        num_blocks: int = 4,
        dropout: float = 0.0,
    ):
        super().__init__()
        self.embed_dim = embed_dim
        self.hidden_dim = hidden_dim
        self.num_blocks = num_blocks

        self.w_race = nn.Parameter(torch.tensor(1.0, dtype=torch.float32))
        self.sparse_emb = nn.EmbeddingBag(NUM_SPARSE_V2, embed_dim, mode="sum", sparse=False)
        nn.init.normal_(self.sparse_emb.weight, mean=0.0, std=0.05)

        self.in_norm = nn.LayerNorm(embed_dim + NUM_DENSE_V2)
        self.in_proj = nn.Linear(embed_dim + NUM_DENSE_V2, hidden_dim)
        self.blocks = nn.ModuleList([PreLNResBlock(hidden_dim, dropout=dropout) for _ in range(num_blocks)])
        self.final_norm = nn.LayerNorm(hidden_dim)
        self.head = nn.Sequential(
            nn.Linear(hidden_dim, hidden_dim // 3),
            nn.GELU(),
            nn.Linear(hidden_dim // 3, 1),
        )
        # Near-zero output init so step 0 reproduces exact Race-CDF baseline
        nn.init.normal_(self.head[-1].weight, mean=0.0, std=1e-3)
        nn.init.zeros_(self.head[-1].bias)

    def forward(
        self,
        sp_indices: torch.Tensor,
        sp_offsets: torch.Tensor,
        dense: torch.Tensor,
        logit_race: torch.Tensor,
    ) -> tuple[torch.Tensor, torch.Tensor]:
        sp_emb = self.sparse_emb(sp_indices, sp_offsets)
        x = torch.cat([sp_emb, dense.to(sp_emb.dtype)], dim=1)
        x = self.in_proj(self.in_norm(x))
        for blk in self.blocks:
            x = blk(x)
        res_logit = self.head(self.final_norm(x)).squeeze(-1)
        total_logit = self.w_race * logit_race.to(res_logit.dtype) + res_logit
        return total_logit, res_logit

    def count_parameters(self) -> int:
        return sum(p.numel() for p in self.parameters())

    @torch.inference_mode()
    def predict_probs_bridge(
        self,
        bridge,
        pos_np: np.ndarray,
        stm_np: np.ndarray,
        device: torch.device,
        batch_size: int = 32768,
        use_bf16: bool = True,
    ) -> np.ndarray:
        n = len(stm_np)
        if n == 0:
            return np.empty((0,), dtype=np.float32)
        out = np.empty((n,), dtype=np.float32)
        amp_enabled = use_bf16 and (device.type == "cuda")
        for start in range(0, n, batch_size):
            end = min(n, start + batch_size)
            sp, nsp, dense, lr = bridge.extract_features_v2_batch(pos_np[start:end], stm_np[start:end])
            idx_np, off_np = pack_ragged_sparse(sp, nsp)
            t_idx = torch.from_numpy(idx_np).to(device, non_blocking=True)
            t_off = torch.from_numpy(off_np).to(device, non_blocking=True)
            t_d = torch.from_numpy(dense).to(device, non_blocking=True)
            t_lr = torch.from_numpy(lr).to(device, non_blocking=True)
            with torch.amp.autocast(device_type=device.type, dtype=torch.bfloat16, enabled=amp_enabled):
                logits, _ = self.forward(t_idx, t_off, t_d, t_lr)
                probs = torch.sigmoid(logits).clamp_(EVAL_MIN, EVAL_MAX)
            out[start:end] = probs.float().cpu().numpy()
        return out
