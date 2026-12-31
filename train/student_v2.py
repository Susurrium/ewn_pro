"""
Student NNUE V2 (Design2.md Section 5.1, 5.3 & 6.3):
  - Unified Race-CDF residual skip connection:
      logit(s) = w_r * logit(clamp(P_race(s), 1e-5, 1-1e-5)) + f_theta(Phi_canon8(s))
  - Supports both Phase 2 online architecture prototypes:
      * proto_a (arch=1): 800 sparse (pos x profile) -> H1 + 32 dense -> H2(32) -> H3(16) -> 1
      * proto_b (arch=2): 2353 sparse (full 8-way tactical) -> H1 + 24 dense -> H2(32) -> H3(16) -> 1
  - CReLU activation throughout (matches exact int16 W1 + int8 W2/W3 C++ scalar/AVX2 kernels)
  - Multi-objective loss: weighted BCE + same-root counterfactual Q ranking/KL loss + residual L2 reg
"""

from __future__ import annotations

import torch
import torch.nn as nn
import torch.nn.functional as F

from features_v2 import (
    NUM_DENSE_V2,
    NUM_DENSE_V2_PROTOA,
    NUM_SPARSE_V2,
    NUM_SPARSE_V2_PROTOA,
)

ARCH_NAME_TO_ID = {"proto_a": 1, "proto_b": 2}
ARCH_ID_TO_NAME = {1: "proto_a", 2: "proto_b"}


class StudentNNUEV2(nn.Module):
    def __init__(
        self,
        arch: str = "proto_b",
        h1: int = 128,
        h2: int = 32,
        h3: int = 16,
    ):
        super().__init__()
        assert arch in ("proto_a", "proto_b"), f"Unknown arch: {arch}"
        assert h1 in (64, 128), f"h1 must be 64 or 128, got {h1}"
        assert h2 == 32 and h3 == 16

        self.arch = arch
        self.arch_id = ARCH_NAME_TO_ID[arch]
        self.h1 = h1
        self.h2 = h2
        self.h3 = h3
        self.num_sparse = NUM_SPARSE_V2_PROTOA if arch == "proto_a" else NUM_SPARSE_V2
        self.num_dense = NUM_DENSE_V2_PROTOA if arch == "proto_a" else NUM_DENSE_V2

        # Residual skip weight initialized to 1.0 (exact Race-CDF prior at step 0)
        self.w_race = nn.Parameter(torch.tensor(1.0, dtype=torch.float32))

        # Layer 1: Sparse EmbeddingBag (num_sparse -> H1) + bias
        self.l1_emb = nn.EmbeddingBag(self.num_sparse, h1, mode="sum", sparse=False)
        self.l1_bias = nn.Parameter(torch.zeros(h1))
        # Moderate init so sum of ~35 active features starts near (0, 1) active CReLU regime
        nn.init.normal_(self.l1_emb.weight, mean=0.0, std=0.06 if arch == "proto_b" else 0.12)
        nn.init.constant_(self.l1_bias, 0.25)

        # Layer 2: split H1 + Dense -> H2 (32), matching C++ quantized split exactly
        self.l2_h1 = nn.Linear(h1, h2, bias=False)
        self.l2_d = nn.Linear(self.num_dense, h2, bias=False)
        self.l2_bias = nn.Parameter(torch.zeros(h2))
        nn.init.kaiming_uniform_(self.l2_h1.weight, a=1.0)
        nn.init.kaiming_uniform_(self.l2_d.weight, a=1.0)
        nn.init.constant_(self.l2_bias, 0.2)

        # Layer 3: H2 (32) -> H3 (16)
        self.l3 = nn.Linear(h2, h3)
        nn.init.kaiming_uniform_(self.l3.weight, a=1.0)
        nn.init.constant_(self.l3.bias, 0.2)

        # Output Layer: H3 (16) -> 1 (near-zero init so step 0 reproduces exact Race-CDF)
        self.l4 = nn.Linear(h3, 1)
        nn.init.normal_(self.l4.weight, mean=0.0, std=1e-3)
        nn.init.zeros_(self.l4.bias)

    def forward_residual(
        self,
        sp_indices: torch.Tensor,
        sp_offsets: torch.Tensor,
        dense: torch.Tensor,
    ) -> tuple[torch.Tensor, torch.Tensor, torch.Tensor]:
        """Returns (res_logit [B], l1_pre [B, H1], l2_pre [B, H2])."""
        l1_pre = self.l1_emb(sp_indices, sp_offsets) + self.l1_bias
        l1_act = torch.clamp(l1_pre, 0.0, 1.0)

        l2_pre = self.l2_h1(l1_act) + self.l2_d(dense.to(l1_act.dtype)) + self.l2_bias
        l2_act = torch.clamp(l2_pre, 0.0, 1.0)

        l3_pre = self.l3(l2_act)
        l3_act = torch.clamp(l3_pre, 0.0, 1.0)

        res_logit = self.l4(l3_act).squeeze(-1)
        return res_logit, l1_pre, l2_pre

    def forward(
        self,
        sp_indices: torch.Tensor,
        sp_offsets: torch.Tensor,
        dense: torch.Tensor,
        logit_race: torch.Tensor,
    ) -> tuple[torch.Tensor, torch.Tensor]:
        """Returns (total_logit [B], res_logit [B])."""
        res_logit, _, _ = self.forward_residual(sp_indices, sp_offsets, dense)
        total_logit = self.w_race * logit_race.to(res_logit.dtype) + res_logit
        return total_logit, res_logit

    def count_parameters(self) -> int:
        return sum(p.numel() for p in self.parameters())

    def clamp_weights_for_quantization_(self) -> None:
        """
        Optional gentle weight clamp during training so W1 stays safely within int16 QA=254
        accumulator bounds (|w1| <= 4.0 => 200 features * 4.0 * 254 still well below overflow,
        and typically |w1| < 1.5 in practice).
        """
        with torch.no_grad():
            self.l1_emb.weight.clamp_(-4.0, 4.0)
            self.l1_bias.clamp_(-16.0, 16.0)


def weighted_bce_loss(
    logits: torch.Tensor, targets: torch.Tensor, weights: torch.Tensor | None = None
) -> torch.Tensor:
    loss = F.binary_cross_entropy_with_logits(logits, targets, reduction="none")
    if weights is not None:
        return (loss * weights).sum() / weights.sum().clamp_min(1e-6)
    return loss.mean()


def same_root_ranking_loss(
    pred_q: torch.Tensor,
    target_q: torch.Tensor,
    valid_mask: torch.Tensor,
    kl_temp: float = 0.04,
) -> torch.Tensor:
    """
    Strictly intra-root counterfactual ranking + probability-gap loss (Design2.md Section 6.3).
      pred_q:     [B, 6] predicted move win probs in [0, 1] (immediate wins set to 1.0)
      target_q:   [B, 6] teacher/oracle move Q* values in [0, 1]
      valid_mask: [B, 6] bool mask of legal moves for (s, dice)
    Combines:
      1. Softmax-KL (temperature kl_temp): focuses sharply on ranking the best move(s) highest
      2. Pairwise Huber difference loss on (pred_q_i - pred_q_j) vs (target_q_i - target_q_j)
         strictly within each root's legal moves.
    """
    # Only roots with >= 2 legal moves contribute to ranking
    num_valid = valid_mask.sum(dim=1)  # [B]
    multi = num_valid >= 2
    if not bool(multi.any()):
        return pred_q.new_zeros(())

    pq = pred_q[multi]
    tq = target_q[multi]
    vm = valid_mask[multi]

    # 1. Softmax-KL strictly over valid moves
    neg_inf = torch.tensor(-1e4, dtype=pq.dtype, device=pq.device)
    p_scaled = torch.where(vm, pq / kl_temp, neg_inf)
    t_scaled = torch.where(vm, tq / kl_temp, neg_inf)
    log_p = F.log_softmax(p_scaled, dim=1)
    prob_t = F.softmax(t_scaled, dim=1)
    # Zero out masked entries before sum to avoid 0 * (-inf)
    kl = torch.where(vm, prob_t * (torch.log(prob_t.clamp_min(1e-8)) - log_p), torch.zeros_like(pq)).sum(dim=1)

    # 2. Intra-root pairwise gap loss (all valid pairs i != j in same root)
    p_diff = pq.unsqueeze(2) - pq.unsqueeze(1)  # [M, 6, 6]
    t_diff = tq.unsqueeze(2) - tq.unsqueeze(1)  # [M, 6, 6]
    pair_mask = vm.unsqueeze(2) & vm.unsqueeze(1)  # [M, 6, 6]
    eye = torch.eye(6, dtype=torch.bool, device=pq.device).unsqueeze(0)
    pair_mask = pair_mask & (~eye)

    # Extra weight on pairs involving the optimal move(s)
    best_t = torch.where(vm, tq, torch.full_like(tq, -1.0)).max(dim=1, keepdim=True).values
    is_best = vm & ((best_t - tq) <= 1e-4)
    pair_w = torch.where(is_best.unsqueeze(2) | is_best.unsqueeze(1), 2.0, 1.0)
    pair_w = torch.where(pair_mask, pair_w, torch.zeros_like(pair_w))

    pair_err = F.smooth_l1_loss(p_diff, t_diff, beta=0.05, reduction="none")
    pair_loss = (pair_err * pair_w).sum() / pair_w.sum().clamp_min(1.0)

    return 0.15 * kl.mean() + 2.0 * pair_loss
