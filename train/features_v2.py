"""
Bit-exact Python/NumPy 8-way canonical feature extractor & orbit key generator
matching src/core/nn_features_v2.cpp and src/core/race_table.cpp.

Provides:
  - build_race_table_np(): exact 5^6 x 26 Horizon-Optimal Race-CDF table
  - canonicalize_pos_8way_np(): exact 8-way canonicalization matching board.cpp
  - compute_orbit_keys(): unique 12-byte orbit keys for global 8-way deduplication
  - extract_features_v2_py(): standalone bit-exact Prototype B / Teacher V2 features
  - extract_proto_a_py(): standalone bit-exact Prototype A features
  - pack_ragged_sparse(): converts (sparse [N, S], num_sp [N]) to EmbeddingBag (indices, offsets)
"""

from __future__ import annotations

import math
from typing import Tuple

import numpy as np

EVAL_MIN = 1e-5
EVAL_MAX = 1.0 - 1e-5

FEAT_V2_PROFILE_OFF   = 0
FEAT_V2_ECONE_OFF     = 800
FEAT_V2_FCONE_OFF     = 1000
FEAT_V2_CONTACT_OFF   = 1400
FEAT_V2_GAP_OFF       = 1700
FEAT_V2_COUNT_OFF     = 2300
FEAT_V2_LEAD_OFF      = 2336
FEAT_V2_DECOUPLED_OFF = 2352
FEAT_V2_PIECE_OFF     = 2353
FEAT_V2_TIER_OFF      = 2653
FEAT_V2_ADJ_OFF       = 2803

NUM_SPARSE_V2        = 3403
NUM_SPARSE_V2_PROTOA = 800
MAX_ACTIVE_SPARSE_V2 = 256
NUM_DENSE_V2         = 24
NUM_DENSE_V2_PROTOA  = 32

POW5 = (1, 5, 25, 125, 625, 3125)
PROFILE_OFFSET = (0, 0, 5, 9, 12, 14, 15)


class _V2Tables:
    """Lazy-initialized exact LUTs matching dice_table.cpp, race_table.cpp, nn_features_v2.cpp."""

    def __init__(self) -> None:
        self.inited = False
        self.movable = np.full((64, 6, 2), -1, dtype=np.int8)
        self.profile_id = np.full((64, 6), 255, dtype=np.uint8)
        self.forced_cnt = np.zeros((64, 6), dtype=np.uint8)
        self.choice_cnt = np.zeros((64, 6), dtype=np.uint8)
        self.race_cdf = np.zeros((15625, 26), dtype=np.float32)
        self.race_eturns = np.zeros((15625,), dtype=np.float32)

        self.red_cone_all = np.zeros((25,), dtype=np.uint32)
        self.blue_cone_all = np.zeros((25,), dtype=np.uint32)
        self.red_cone_dist = np.zeros((25, 4), dtype=np.uint32)
        self.blue_cone_dist = np.zeros((25, 4), dtype=np.uint32)
        self.red_step_mask = np.zeros((25,), dtype=np.uint32)
        self.blue_step_mask = np.zeros((25,), dtype=np.uint32)
        self.red_step_sq = np.full((25, 3), -1, dtype=np.int8)
        self.blue_step_sq = np.full((25, 3), -1, dtype=np.int8)
        self.cheb_red = np.zeros((25,), dtype=np.int32)
        self.cheb_blue = np.zeros((25,), dtype=np.int32)
        self.pair_lut = np.zeros((25, 25), dtype=np.uint16)

    def ensure(self) -> None:
        if self.inited:
            return
        # 1. Dice table + profiles
        groups_by_mask = [[] for _ in range(64)]
        for m in range(1, 64):
            forced = [0] * 6
            choice = [0] * 6
            grp_map: dict[tuple[int, int], int] = {}
            for d in range(6):
                p1, p2 = -1, -1
                if (m >> d) & 1:
                    p1 = d
                else:
                    lo = -1
                    for i in range(d - 1, -1, -1):
                        if (m >> i) & 1:
                            lo = i
                            break
                    hi = -1
                    for i in range(d + 1, 6):
                        if (m >> i) & 1:
                            hi = i
                            break
                    if lo >= 0 and hi >= 0:
                        p1, p2 = lo, hi
                    elif lo >= 0:
                        p1 = lo
                    elif hi >= 0:
                        p1 = hi
                self.movable[m, d, 0] = p1
                self.movable[m, d, 1] = p2
                if p1 >= 0 and p2 >= 0:
                    choice[p1] += 1
                    choice[p2] += 1
                elif p1 >= 0:
                    forced[p1] += 1
                grp_map[(p1, p2)] = grp_map.get((p1, p2), 0) + 1
            groups_by_mask[m] = sorted(grp_map.items(), key=lambda kv: (-kv[1], kv[0][0], kv[0][1]))
            for i in range(6):
                if (m >> i) & 1:
                    f, c = forced[i], choice[i]
                    self.forced_cnt[m, i] = f
                    self.choice_cnt[m, i] = c
                    self.profile_id[m, i] = PROFILE_OFFSET[f] + c

        # 2. Exact 5^6 x 26 Race-CDF DP in double precision + reversal symmetrization
        v_all = np.arange(15625, dtype=np.int32)
        digits = np.zeros((15625, 6), dtype=np.int32)
        tmp = v_all.copy()
        masks = np.zeros((15625,), dtype=np.int32)
        rev_idx = np.zeros((15625,), dtype=np.int32)
        for i in range(6):
            d = tmp % 5
            tmp //= 5
            digits[:, i] = d
            masks |= ((d > 0).astype(np.int32) << i)
            rev_idx += d * POW5[5 - i]

        prev = np.zeros((15625,), dtype=np.float64)
        eturns_d = np.zeros((15625,), dtype=np.float64)
        eturns_d[1:] = 1.0

        # Group states by alive mask for fast vectorized DP over 63 masks
        mask_buckets = [np.where(masks == m)[0] for m in range(64)]
        for t in range(1, 26):
            cur = np.zeros((15625,), dtype=np.float64)
            for m in range(1, 64):
                vs = mask_buckets[m]
                if len(vs) == 0:
                    continue
                s = np.zeros((len(vs),), dtype=np.float64)
                for (p1, p2), w in groups_by_mask[m]:
                    d1 = digits[vs, p1]
                    v1 = np.where(d1 == 1, 1.0, prev[vs - POW5[p1]])
                    if p2 >= 0:
                        d2 = digits[vs, p2]
                        v2 = np.where(d2 == 1, 1.0, prev[vs - POW5[p2]])
                        best = np.maximum(v1, v2)
                    else:
                        best = v1
                    s += w * best
                cur[vs] = s / 6.0
            sym = 0.5 * (cur + cur[rev_idx])
            sym[0] = 0.0
            self.race_cdf[:, t] = sym.astype(np.float32)
            if t < 25:
                eturns_d[1:] += (1.0 - sym[1:])
            prev = sym

        self.race_eturns[1:] = eturns_d[1:].astype(np.float32)

        # 3. Geometry masks & pair LUT
        for sq in range(25):
            r, c = divmod(sq, 5)
            self.cheb_red[sq] = max(4 - r, 4 - c)
            self.cheb_blue[sq] = max(r, c)
            if c + 1 < 5:
                to = r * 5 + (c + 1)
                self.red_step_sq[sq, 0] = to
                self.red_step_mask[sq] |= (1 << to)
            if r + 1 < 5:
                to = (r + 1) * 5 + c
                self.red_step_sq[sq, 1] = to
                self.red_step_mask[sq] |= (1 << to)
            if r + 1 < 5 and c + 1 < 5:
                to = (r + 1) * 5 + (c + 1)
                self.red_step_sq[sq, 2] = to
                self.red_step_mask[sq] |= (1 << to)

            if c > 0:
                to = r * 5 + (c - 1)
                self.blue_step_sq[sq, 0] = to
                self.blue_step_mask[sq] |= (1 << to)
            if r > 0:
                to = (r - 1) * 5 + c
                self.blue_step_sq[sq, 1] = to
                self.blue_step_mask[sq] |= (1 << to)
            if r > 0 and c > 0:
                to = (r - 1) * 5 + (c - 1)
                self.blue_step_sq[sq, 2] = to
                self.blue_step_mask[sq] |= (1 << to)

            for sq2 in range(25):
                if sq2 == sq:
                    continue
                r2, c2 = divmod(sq2, 5)
                d = max(abs(r2 - r), abs(c2 - c))
                db = min(3, d - 1)
                if r2 >= r and c2 >= c:
                    self.red_cone_all[sq] |= (1 << sq2)
                    self.red_cone_dist[sq, db] |= (1 << sq2)
                if r2 <= r and c2 <= c:
                    self.blue_cone_all[sq] |= (1 << sq2)
                    self.blue_cone_dist[sq, db] |= (1 << sq2)

        for a in range(25):
            for b in range(25):
                if a != b:
                    lo, hi = (a, b) if a < b else (b, a)
                    self.pair_lut[a, b] = lo * (49 - lo) // 2 + (hi - lo - 1)

        self.inited = True


_TABLES = _V2Tables()


def get_v2_tables() -> _V2Tables:
    _TABLES.ensure()
    return _TABLES


def _lex_rev_6(arr: np.ndarray) -> np.ndarray:
    """
    Matches C++ signed int8 comparison in canonicalize_pos_8way:
      for i in 0..5: if arr[5-i] != arr[i]: rev = (arr[5-i] < arr[i]); break
    arr: [N, 6] int8 -> returns [N, 6] int8.
    """
    rev = arr[:, ::-1]
    diff = (rev != arr)
    has_diff = diff.any(axis=1)
    first_idx = np.argmax(diff, axis=1)
    n_idx = np.arange(len(arr))
    take_rev = has_diff & (rev[n_idx, first_idx] < arr[n_idx, first_idx])
    return np.where(take_rev[:, None], rev, arr)


def canonicalize_pos_8way_np(pos: np.ndarray, stm: np.ndarray) -> Tuple[np.ndarray, np.ndarray]:
    """
    Exact bit-for-bit match to ewn::canonicalize_pos_8way() in src/core/board.cpp.
    pos: [N, 12] int8, stm: [N] uint8 -> (cpos [N, 12] int8, canon_diag [N] uint8).
    """
    p = np.asarray(pos, dtype=np.int8)
    s = np.asarray(stm, dtype=np.uint8)
    is_blue = (s == 1)[:, None]

    swapped = np.concatenate([p[:, 6:12], p[:, 0:6]], axis=1)
    rot = np.where(swapped >= 0, (24 - swapped).astype(np.int8), swapped)
    base = np.where(is_blue, rot, p)

    base_r = base[:, 0:6]
    base_b = base[:, 6:12]

    # diag = 0
    cand0 = np.concatenate([_lex_rev_6(base_r), _lex_rev_6(base_b)], axis=1)

    # diag = 1: mirror (r, c) -> (c, r)
    r_r = np.where(base_r >= 0, base_r // 5, 0)
    c_r = np.where(base_r >= 0, base_r % 5, 0)
    mr_r = np.where(base_r >= 0, (c_r * 5 + r_r).astype(np.int8), np.int8(-1))

    r_b = np.where(base_b >= 0, base_b // 5, 0)
    c_b = np.where(base_b >= 0, base_b % 5, 0)
    mr_b = np.where(base_b >= 0, (c_b * 5 + r_b).astype(np.int8), np.int8(-1))

    cand1 = np.concatenate([_lex_rev_6(mr_r), _lex_rev_6(mr_b)], axis=1)

    # Exact match to C++ std::memcmp(cand1, cand0, 12) < 0 (unsigned byte comparison!)
    u0 = cand0.view(np.uint8)
    u1 = cand1.view(np.uint8)
    diff = (u1 != u0)
    has_diff = diff.any(axis=1)
    first_idx = np.argmax(diff, axis=1)
    n_idx = np.arange(len(p))
    take_diag1 = has_diff & (u1[n_idx, first_idx] < u0[n_idx, first_idx])

    cpos = np.where(take_diag1[:, None], cand1, cand0).astype(np.int8)
    return cpos, take_diag1.astype(np.uint8)


def compute_orbit_keys(pos: np.ndarray, stm: np.ndarray, bridge=None) -> np.ndarray:
    """
    Returns [N] structured void(12) array of exact 12-byte 8-way canonical orbit keys,
    suitable for zero-collision np.unique / orbit-disjoint train-val splitting.
    """
    if bridge is not None:
        cpos, _ = bridge.canonicalize_8way_batch(pos, stm)
    else:
        cpos, _ = canonicalize_pos_8way_np(pos, stm)
    return np.ascontiguousarray(cpos, dtype=np.int8).view(np.dtype((np.void, 12))).ravel()


def race_win_prob_idx_py(race_r: int, race_b: int) -> float:
    T = get_v2_tables()
    if race_r <= 0:
        return 0.0
    if race_b <= 0:
        return 1.0
    fa = T.race_cdf[race_r].astype(np.float64)
    fb = T.race_cdf[race_b].astype(np.float64)
    p = float(np.sum((fa[1:] - fa[:-1]) * (1.0 - fb[:-1])))
    return float(np.float32(min(1.0, max(0.0, p))))


def extract_features_v2_py(
    pos: np.ndarray, stm: np.ndarray
) -> Tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray]:
    """
    Standalone pure-Python/NumPy reference matching extract_features_v2() in src/core/nn_features_v2.cpp.
    Returns (sparse [N, 256] uint16, num_sp [N] int32, dense [N, 24] float32, logit_race [N] float32).
    """
    T = get_v2_tables()
    cpos, _ = canonicalize_pos_8way_np(pos, stm)
    n = len(cpos)

    sparse = np.zeros((n, MAX_ACTIVE_SPARSE_V2), dtype=np.uint16)
    num_sp = np.zeros((n,), dtype=np.int32)
    dense = np.zeros((n, NUM_DENSE_V2), dtype=np.float32)
    logit_r = np.zeros((n,), dtype=np.float32)

    for idx in range(n):
        cp = cpos[idx]
        mr = 0
        mb = 0
        red_occ = 0
        blue_occ = 0
        red_fwd_union = 0
        nr = 0
        nb = 0
        min_dr = 4
        min_db = 4
        race_r = 0
        race_b = 0

        for i in range(6):
            sq = int(cp[i])
            if sq >= 0:
                mr |= (1 << i)
                red_occ |= (1 << sq)
                red_fwd_union |= int(T.red_cone_all[sq])
                nr += 1
                d = int(T.cheb_red[sq])
                if d < min_dr:
                    min_dr = d
                race_r += d * POW5[i]
            sqb = int(cp[6 + i])
            if sqb >= 0:
                mb |= (1 << i)
                blue_occ |= (1 << sqb)
                nb += 1
                d = int(T.cheb_blue[sqb])
                if d < min_db:
                    min_db = d
                race_b += d * POW5[i]

        sp = sparse[idx]
        nsp = 0

        # 1. Position x Dice Profile + Canonical Piece Slot + Number Tier
        for i in range(6):
            if (mr >> i) & 1:
                sq = int(cp[i])
                pid = int(T.profile_id[mr, i])
                sp[nsp] = FEAT_V2_PROFILE_OFF + sq * 16 + pid
                nsp += 1
                sp[nsp] = FEAT_V2_PIECE_OFF + i * 25 + sq
                nsp += 1
                tier = i if i < 5 - i else (5 - i)
                sp[nsp] = FEAT_V2_TIER_OFF + sq * 3 + tier
                nsp += 1
        for i in range(6):
            if (mb >> i) & 1:
                sq = int(cp[6 + i])
                pid = int(T.profile_id[mb, i])
                sp[nsp] = FEAT_V2_PROFILE_OFF + 400 + sq * 16 + pid
                nsp += 1
                sp[nsp] = FEAT_V2_PIECE_OFF + 150 + i * 25 + sq
                nsp += 1
                tier = i if i < 5 - i else (5 - i)
                sp[nsp] = FEAT_V2_TIER_OFF + 75 + sq * 3 + tier
                nsp += 1

        red_key_mask = 0
        blue_key_mask = 0
        for i in range(6):
            if (mr >> i) & 1 and int(T.cheb_red[int(cp[i])]) == min_dr:
                red_key_mask |= (1 << int(cp[i]))
            if (mb >> i) & 1 and int(T.cheb_blue[int(cp[6 + i])]) == min_db:
                blue_key_mask |= (1 << int(cp[6 + i]))

        r_can_win = r_can_cap_e = r_can_self = r_can_cap_key = 0
        b_can_win = b_can_cap_e = b_can_self = b_can_cap_key = 0

        # 2. Cones & Contacts (Red)
        for i in range(6):
            if not ((mr >> i) & 1):
                continue
            sq = int(cp[i])
            for db in range(4):
                if blue_occ & int(T.red_cone_dist[sq, db]):
                    sp[nsp] = FEAT_V2_ECONE_OFF + sq * 4 + db
                    nsp += 1
            for db in range(4):
                if red_occ & int(T.red_cone_dist[sq, db]):
                    sp[nsp] = FEAT_V2_FCONE_OFF + sq * 8 + db
                    nsp += 1
                if red_occ & int(T.blue_cone_dist[sq, db]):
                    sp[nsp] = FEAT_V2_FCONE_OFF + sq * 8 + 4 + db
                    nsp += 1
            for d_dir in range(3):
                to = int(T.red_step_sq[sq, d_dir])
                if to < 0:
                    continue
                bit = 1 << to
                if blue_occ & bit:
                    sp[nsp] = FEAT_V2_CONTACT_OFF + sq * 12 + d_dir * 4 + 0
                    nsp += 1
                if red_occ & bit:
                    sp[nsp] = FEAT_V2_CONTACT_OFF + sq * 12 + d_dir * 4 + 2
                    nsp += 1
            sm = int(T.red_step_mask[sq])
            if (sm & (1 << 24)) or (nb == 1 and (sm & blue_occ)):
                r_can_win |= (1 << i)
            if sm & blue_occ:
                r_can_cap_e |= (1 << i)
            if sm & red_occ:
                r_can_self |= (1 << i)
            if sm & blue_key_mask:
                r_can_cap_key |= (1 << i)

        # 2b. Cones & Contacts (Blue)
        for i in range(6):
            if not ((mb >> i) & 1):
                continue
            sq = int(cp[6 + i])
            for db in range(4):
                if red_occ & int(T.blue_cone_dist[sq, db]):
                    sp[nsp] = FEAT_V2_ECONE_OFF + 100 + sq * 4 + db
                    nsp += 1
            for db in range(4):
                if blue_occ & int(T.blue_cone_dist[sq, db]):
                    sp[nsp] = FEAT_V2_FCONE_OFF + 200 + sq * 8 + db
                    nsp += 1
                if blue_occ & int(T.red_cone_dist[sq, db]):
                    sp[nsp] = FEAT_V2_FCONE_OFF + 200 + sq * 8 + 4 + db
                    nsp += 1
            for d_dir in range(3):
                to = int(T.blue_step_sq[sq, d_dir])
                if to < 0:
                    continue
                bit = 1 << to
                if red_occ & bit:
                    sp[nsp] = FEAT_V2_CONTACT_OFF + sq * 12 + d_dir * 4 + 1
                    nsp += 1
                if blue_occ & bit:
                    sp[nsp] = FEAT_V2_CONTACT_OFF + sq * 12 + d_dir * 4 + 3
                    nsp += 1
            sm = int(T.blue_step_mask[sq])
            if (sm & (1 << 0)) or (nr == 1 and (sm & red_occ)):
                b_can_win |= (1 << i)
            if sm & red_occ:
                b_can_cap_e |= (1 << i)
            if sm & blue_occ:
                b_can_self |= (1 << i)
            if sm & red_key_mask:
                b_can_cap_key |= (1 << i)

        # 3. Shared-Choice Gap Edges (gap > 0) & Immediate Adjacent-Number Edges (gap == 0)
        prev = -1
        for i in range(6):
            if (mr >> i) & 1:
                if prev >= 0:
                    gap = i - prev - 1
                    pidx = int(T.pair_lut[int(cp[prev]), int(cp[i])])
                    if gap > 0:
                        f_idx = FEAT_V2_GAP_OFF + pidx
                        for _ in range(gap):
                            sp[nsp] = f_idx
                            nsp += 1
                    else:
                        sp[nsp] = FEAT_V2_ADJ_OFF + pidx
                        nsp += 1
                prev = i
        prev = -1
        for i in range(6):
            if (mb >> i) & 1:
                if prev >= 0:
                    gap = i - prev - 1
                    pidx = int(T.pair_lut[int(cp[6 + prev]), int(cp[6 + i])])
                    if gap > 0:
                        f_idx = FEAT_V2_GAP_OFF + 300 + pidx
                        for _ in range(gap):
                            sp[nsp] = f_idx
                            nsp += 1
                    else:
                        sp[nsp] = FEAT_V2_ADJ_OFF + 300 + pidx
                        nsp += 1
                prev = i

        # 4. Global Sparse
        decoupled = (red_fwd_union & blue_occ) == 0
        if nr >= 1 and nb >= 1:
            sp[nsp] = FEAT_V2_COUNT_OFF + (nr - 1) * 6 + (nb - 1)
            nsp += 1
            dr_c = max(1, min(4, min_dr))
            db_c = max(1, min(4, min_db))
            sp[nsp] = FEAT_V2_LEAD_OFF + (dr_c - 1) * 4 + (db_c - 1)
            nsp += 1
        if decoupled:
            sp[nsp] = FEAT_V2_DECOUPLED_OFF
            nsp += 1
        num_sp[idx] = nsp

        # 5. Threat Dice Aggregates
        d_r_win = d_r_cap = d_r_self = d_r_key = 0
        d_b_win = d_b_cap = d_b_self = d_b_key = 0
        for d in range(6):
            p1, p2 = int(T.movable[mr, d, 0]), int(T.movable[mr, d, 1])
            pm_r = (1 << p1 if p1 >= 0 else 0) | (1 << p2 if p2 >= 0 else 0)
            if pm_r & r_can_win:
                d_r_win += 1
            if pm_r & r_can_cap_e:
                d_r_cap += 1
            if pm_r & r_can_self:
                d_r_self += 1
            if pm_r & r_can_cap_key:
                d_r_key += 1

            p1, p2 = int(T.movable[mb, d, 0]), int(T.movable[mb, d, 1])
            pm_b = (1 << p1 if p1 >= 0 else 0) | (1 << p2 if p2 >= 0 else 0)
            if pm_b & b_can_win:
                d_b_win += 1
            if pm_b & b_can_cap_e:
                d_b_cap += 1
            if pm_b & b_can_self:
                d_b_self += 1
            if pm_b & b_can_cap_key:
                d_b_key += 1

        # 6. Dense 24
        p_race = race_win_prob_idx_py(race_r, race_b)
        pc = max(EVAL_MIN, min(EVAL_MAX, p_race))
        l_race = math.log(pc / (1.0 - pc))
        fr = T.race_cdf[race_r]
        fb = T.race_cdf[race_b]
        er = float(T.race_eturns[race_r])
        eb = float(T.race_eturns[race_b])

        logit_r[idx] = np.float32(l_race)
        dv = dense[idx]
        dv[0] = p_race
        dv[1] = l_race * 0.1
        dv[2:6] = fr[1:5]
        dv[6:10] = fb[1:5]
        dv[10] = (eb - er) * 0.125
        dv[11] = d_r_win / 6.0
        dv[12] = d_b_win / 6.0
        dv[13] = d_r_cap / 6.0
        dv[14] = d_b_cap / 6.0
        dv[15] = d_r_self / 6.0
        dv[16] = d_b_self / 6.0
        dv[17] = d_b_key / 6.0
        dv[18] = d_r_key / 6.0
        dv[19] = 1.0 if decoupled else 0.0
        dv[20] = nr / 6.0
        dv[21] = nb / 6.0
        dv[22] = (nr - nb) / 6.0
        dv[23] = (min_db - min_dr) * 0.25

    return sparse, num_sp, dense, logit_r


def pack_ragged_sparse(
    sparse_2d: np.ndarray, num_sp: np.ndarray
) -> Tuple[np.ndarray, np.ndarray]:
    """
    Packs [N, S] padded uint16 sparse indices + [N] int32 lengths into flat
    (indices [total_nnz] int64, offsets [N] int64) for nn.EmbeddingBag(..., mode='sum').
    """
    n, s = sparse_2d.shape
    mask = np.arange(s, dtype=np.int32)[None, :] < num_sp[:, None]
    indices = sparse_2d[mask].astype(np.int64, copy=False)
    offsets = np.empty((n,), dtype=np.int64)
    offsets[0] = 0
    if n > 1:
        np.cumsum(num_sp[:-1], out=offsets[1:])
    return indices, offsets
