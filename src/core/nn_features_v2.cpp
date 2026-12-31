#include "core/nn_features_v2.h"
#include "core/board.h"
#include "core/dice_table.h"
#include "core/race_table.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ewn {

namespace {

bool     g_feat_v2_inited = false;
uint32_t g_red_cone_all[NUM_SQUARES];      // all sq' != sq with r' >= r && c' >= c
uint32_t g_blue_cone_all[NUM_SQUARES];     // all sq' != sq with r' <= r && c' <= c
uint32_t g_red_cone_dist[NUM_SQUARES][4];  // dist bucket 0..3 => cheb_dist(sq, sq') in {1, 2, 3, 4}
uint32_t g_blue_cone_dist[NUM_SQUARES][4]; // dist bucket 0..3 => cheb_dist(sq, sq') in {1, 2, 3, 4}
uint32_t g_red_step_mask[NUM_SQUARES];     // 1-step forward moves for Red from sq
uint32_t g_blue_step_mask[NUM_SQUARES];    // 1-step forward moves for Blue from sq
int8_t   g_red_step_sq[NUM_SQUARES][3];    // dir 0:+col, 1:+row, 2:+row+col (-1 if OOB)
int8_t   g_blue_step_sq[NUM_SQUARES][3];   // dir 0:-col, 1:-row, 2:-row-col (-1 if OOB)
int      g_cheb_red[NUM_SQUARES];          // max(4-r, 4-c)
int      g_cheb_blue[NUM_SQUARES];         // max(r, c)
uint16_t g_pair_lut[NUM_SQUARES][NUM_SQUARES];
uint8_t  g_threat_dice_cnt[64][64]; // [alive_mask][flag_mask] -> count of dice faces in [0..6]

constexpr int FEAT_POW5[6] = {1, 5, 25, 125, 625, 3125};

inline int popcount32(uint32_t x) {
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_popcount(x);
#else
    int c = 0;
    while (x) {
        x &= (x - 1u);
        ++c;
    }
    return c;
#endif
}

inline int ctz8_feat(uint8_t m) {
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_ctz(static_cast<unsigned int>(m));
#else
    int i = 0;
    while (!((m >> i) & 1u)) ++i;
    return i;
#endif
}

inline float safe_logit(float p) {
    double pc = std::max(1e-5, std::min(1.0 - 1e-5, static_cast<double>(p)));
    return static_cast<float>(std::log(pc / (1.0 - pc)));
}

// Performs exact 8-way canonicalization identical to canonicalize_pos_8way(),
// also returning which diagonal (0 or 1) won.
inline uint8_t canonicalize_with_diag(const State& st, int8_t out_pos[NUM_PIECES],
                                      uint8_t& out_mask_r, uint8_t& out_mask_b) {
    int8_t base_r[6], base_b[6];
    const bool is_blue = (st.stm == BLUE);
    const int my_base  = is_blue ? PIECES_SIDE : 0;
    const int opp_base = is_blue ? 0 : PIECES_SIDE;
    for (int i = 0; i < 6; ++i) {
        int sr = st.pos[my_base + i];
        int sb = st.pos[opp_base + i];
        base_r[i] = (sr >= 0) ? static_cast<int8_t>(is_blue ? rotate_sq_180(sr) : sr) : -1;
        base_b[i] = (sb >= 0) ? static_cast<int8_t>(is_blue ? rotate_sq_180(sb) : sb) : -1;
    }

    int8_t cand0[12], cand1[12];
    for (int diag = 0; diag < 2; ++diag) {
        int8_t tr[6], tb[6];
        for (int i = 0; i < 6; ++i) {
            tr[i] = (diag && base_r[i] >= 0) ? static_cast<int8_t>(mirror_sq_diag(base_r[i])) : base_r[i];
            tb[i] = (diag && base_b[i] >= 0) ? static_cast<int8_t>(mirror_sq_diag(base_b[i])) : base_b[i];
        }
        bool rev_r = false;
        for (int i = 0; i < 6; ++i) {
            if (tr[5 - i] != tr[i]) { rev_r = (tr[5 - i] < tr[i]); break; }
        }
        bool rev_b = false;
        for (int i = 0; i < 6; ++i) {
            if (tb[5 - i] != tb[i]) { rev_b = (tb[5 - i] < tb[i]); break; }
        }
        int8_t* dst = (diag == 0) ? cand0 : cand1;
        for (int i = 0; i < 6; ++i) {
            dst[i]     = rev_r ? tr[5 - i] : tr[i];
            dst[6 + i] = rev_b ? tb[5 - i] : tb[i];
        }
    }

    uint8_t diag_choice = (std::memcmp(cand1, cand0, 12) < 0) ? 1u : 0u;
    const int8_t* best = diag_choice ? cand1 : cand0;
    std::memcpy(out_pos, best, 12);
    uint8_t mr = 0, mb = 0;
    for (int i = 0; i < 6; ++i) {
        if (best[i] >= 0)     mr |= static_cast<uint8_t>(1u << i);
        if (best[6 + i] >= 0) mb |= static_cast<uint8_t>(1u << i);
    }
    out_mask_r = mr;
    out_mask_b = mb;
    return diag_choice;
}

} // namespace

void init_features_v2_tables() {
    if (g_feat_v2_inited) return;
    init_dice_table();
    init_race_table();

    std::memset(g_red_cone_all, 0, sizeof(g_red_cone_all));
    std::memset(g_blue_cone_all, 0, sizeof(g_blue_cone_all));
    std::memset(g_red_cone_dist, 0, sizeof(g_red_cone_dist));
    std::memset(g_blue_cone_dist, 0, sizeof(g_blue_cone_dist));
    std::memset(g_red_step_mask, 0, sizeof(g_red_step_mask));
    std::memset(g_blue_step_mask, 0, sizeof(g_blue_step_mask));
    std::memset(g_red_step_sq, -1, sizeof(g_red_step_sq));
    std::memset(g_blue_step_sq, -1, sizeof(g_blue_step_sq));
    std::memset(g_pair_lut, 0, sizeof(g_pair_lut));

    for (int sq = 0; sq < NUM_SQUARES; ++sq) {
        int r = sq_row(sq);
        int c = sq_col(sq);
        g_cheb_red[sq]  = std::max(4 - r, 4 - c);
        g_cheb_blue[sq] = std::max(r, c);

        // 1-step forward moves
        if (c + 1 < BOARD_SIZE) {
            int to = make_sq(r, c + 1);
            g_red_step_sq[sq][0] = static_cast<int8_t>(to);
            g_red_step_mask[sq] |= (1u << to);
        }
        if (r + 1 < BOARD_SIZE) {
            int to = make_sq(r + 1, c);
            g_red_step_sq[sq][1] = static_cast<int8_t>(to);
            g_red_step_mask[sq] |= (1u << to);
        }
        if (r + 1 < BOARD_SIZE && c + 1 < BOARD_SIZE) {
            int to = make_sq(r + 1, c + 1);
            g_red_step_sq[sq][2] = static_cast<int8_t>(to);
            g_red_step_mask[sq] |= (1u << to);
        }

        if (c > 0) {
            int to = make_sq(r, c - 1);
            g_blue_step_sq[sq][0] = static_cast<int8_t>(to);
            g_blue_step_mask[sq] |= (1u << to);
        }
        if (r > 0) {
            int to = make_sq(r - 1, c);
            g_blue_step_sq[sq][1] = static_cast<int8_t>(to);
            g_blue_step_mask[sq] |= (1u << to);
        }
        if (r > 0 && c > 0) {
            int to = make_sq(r - 1, c - 1);
            g_blue_step_sq[sq][2] = static_cast<int8_t>(to);
            g_blue_step_mask[sq] |= (1u << to);
        }

        // Collision cones
        for (int sq2 = 0; sq2 < NUM_SQUARES; ++sq2) {
            if (sq2 == sq) continue;
            int r2 = sq_row(sq2);
            int c2 = sq_col(sq2);
            int d  = std::max(std::abs(r2 - r), std::abs(c2 - c));
            int db = std::min(3, d - 1); // 0..3 for d in {1,2,3,4}

            if (r2 >= r && c2 >= c) {
                g_red_cone_all[sq] |= (1u << sq2);
                g_red_cone_dist[sq][db] |= (1u << sq2);
            }
            if (r2 <= r && c2 <= c) {
                g_blue_cone_all[sq] |= (1u << sq2);
                g_blue_cone_dist[sq][db] |= (1u << sq2);
            }
        }
    }

    for (int a = 0; a < NUM_SQUARES; ++a) {
        for (int b = 0; b < NUM_SQUARES; ++b) {
            if (a == b) {
                g_pair_lut[a][b] = 0;
            } else {
                int lo = (a < b) ? a : b;
                int hi = (a < b) ? b : a;
                g_pair_lut[a][b] = static_cast<uint16_t>(lo * (49 - lo) / 2 + (hi - lo - 1));
            }
        }
    }

    for (int am = 0; am < 64; ++am) {
        uint8_t dice_pm[6];
        for (int d = 1; d <= 6; ++d) {
            PiecePair pr = get_movable_pieces(static_cast<uint8_t>(am), d);
            uint8_t pm = 0u;
            if (pr.p1 >= 0) pm |= static_cast<uint8_t>(1u << pr.p1);
            if (pr.p2 >= 0) pm |= static_cast<uint8_t>(1u << pr.p2);
            dice_pm[d - 1] = pm;
        }
        for (int fm = 0; fm < 64; ++fm) {
            uint8_t cnt = 0;
            for (int d = 0; d < 6; ++d) {
                if (dice_pm[d] & static_cast<uint8_t>(fm)) ++cnt;
            }
            g_threat_dice_cnt[am][fm] = cnt;
        }
    }

    g_feat_v2_inited = true;
}

int square_pair_index(int sq_a, int sq_b) {
    if (!g_feat_v2_inited) init_features_v2_tables();
    return static_cast<int>(g_pair_lut[sq_a][sq_b]);
}

uint8_t canonical_diag_choice(const State& st) {
    int8_t cpos[NUM_PIECES];
    uint8_t mr = 0, mb = 0;
    return canonicalize_with_diag(st, cpos, mr, mb);
}

uint8_t canonicalize_pos_8way_with_diag(const State& st, int8_t out_pos[NUM_PIECES],
                                        uint8_t& out_mask_r, uint8_t& out_mask_b) {
    return canonicalize_with_diag(st, out_pos, out_mask_r, out_mask_b);
}

void extract_features_v2(const State& st, FeaturesV2& out) {
    int8_t cpos[NUM_PIECES];
    uint8_t mr = 0, mb = 0;
    uint8_t diag = canonicalize_with_diag(st, cpos, mr, mb);
    extract_features_v2_from_canon(cpos, mr, mb, diag, out);
}

void extract_features_v2_from_canon(const int8_t cpos[NUM_PIECES], uint8_t mr, uint8_t mb,
                                    uint8_t canon_diag, FeaturesV2& out) {
    if (!g_feat_v2_inited) init_features_v2_tables();
    out.canon_diag = canon_diag;

    uint32_t red_occ  = 0u;
    uint32_t blue_occ = 0u;
    uint32_t red_by_dist[5]  = {0u, 0u, 0u, 0u, 0u};
    uint32_t blue_by_dist[5] = {0u, 0u, 0u, 0u, 0u};
    int nr = 0, nb = 0;
    int min_dr = 4, min_db = 4;
    int race_r = 0, race_b = 0;
    uint32_t red_fwd_union = 0u;

    uint16_t* sp = out.sparse_idx;
    int nsp = 0;

    // 1. Scan alive Red (stm) & Blue (opp) pieces: build bitboards, race indices, profiles, piece slots & tiers
    {
        uint8_t m = mr;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            int sq = cpos[i];
            uint32_t sq_bit = (1u << sq);
            red_occ |= sq_bit;
            red_fwd_union |= g_red_cone_all[sq];
            ++nr;
            int d = g_cheb_red[sq];
            red_by_dist[d] |= sq_bit;
            if (d < min_dr) min_dr = d;
            race_r += d * FEAT_POW5[i];
            uint8_t pid = get_piece_dice_profile(mr, i).profile_id;
            sp[nsp++] = static_cast<uint16_t>(FEAT_V2_PROFILE_OFF + sq * 16 + pid);
            sp[nsp++] = static_cast<uint16_t>(FEAT_V2_PIECE_OFF + i * 25 + sq);
            int tier = (i < 5 - i) ? i : (5 - i); // 0:{1,6}, 1:{2,5}, 2:{3,4}
            sp[nsp++] = static_cast<uint16_t>(FEAT_V2_TIER_OFF + sq * 3 + tier);
        }
    }
    {
        uint8_t m = mb;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            int sq = cpos[6 + i];
            uint32_t sq_bit = (1u << sq);
            blue_occ |= sq_bit;
            ++nb;
            int d = g_cheb_blue[sq];
            blue_by_dist[d] |= sq_bit;
            if (d < min_db) min_db = d;
            race_b += d * FEAT_POW5[i];
            uint8_t pid = get_piece_dice_profile(mb, i).profile_id;
            sp[nsp++] = static_cast<uint16_t>(FEAT_V2_PROFILE_OFF + 400 + sq * 16 + pid);
            sp[nsp++] = static_cast<uint16_t>(FEAT_V2_PIECE_OFF + 150 + i * 25 + sq);
            int tier = (i < 5 - i) ? i : (5 - i);
            sp[nsp++] = static_cast<uint16_t>(FEAT_V2_TIER_OFF + 75 + sq * 3 + tier);
        }
    }

    // 2. Enemy & Friendly Collision Cones + 1-Step Tactical Contacts (O(1) bitmask ops)
    //    Also track per-piece flags for Threat Dice Aggregates
    const uint32_t all_occ       = red_occ | blue_occ;
    const uint32_t red_key_mask  = red_by_dist[min_dr];
    const uint32_t blue_key_mask = blue_by_dist[min_db];
    uint8_t  r_can_win     = 0u;
    uint8_t  r_can_cap_e   = 0u;
    uint8_t  r_can_self    = 0u;
    uint8_t  r_can_cap_key = 0u;
    uint8_t  b_can_win     = 0u;
    uint8_t  b_can_cap_e   = 0u;
    uint8_t  b_can_self    = 0u;
    uint8_t  b_can_cap_key = 0u;

    // Red pieces: cones + contacts + per-piece threat flags
    {
        uint8_t m = mr;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            int sq = cpos[i];

            // Enemy collision cones (Red -> Blue) with O(1) empty-cone skip
            if (blue_occ & g_red_cone_all[sq]) {
                for (int db = 0; db < 4; ++db) {
                    if (blue_occ & g_red_cone_dist[sq][db]) {
                        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_ECONE_OFF + sq * 4 + db);
                    }
                }
            }
            // Friendly cones (Red fwd 0..3, bwd 4..7) with O(1) empty-cone skip
            if (red_occ & g_red_cone_all[sq]) {
                for (int db = 0; db < 4; ++db) {
                    if (red_occ & g_red_cone_dist[sq][db]) {
                        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_FCONE_OFF + sq * 8 + db);
                    }
                }
            }
            if (red_occ & g_blue_cone_all[sq]) {
                for (int db = 0; db < 4; ++db) {
                    if (red_occ & g_blue_cone_dist[sq][db]) {
                        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_FCONE_OFF + sq * 8 + 4 + db);
                    }
                }
            }
            // 1-step contacts (types 0: R->B, 2: R->R) with O(1) empty-contact skip
            const uint32_t sm = g_red_step_mask[sq];
            if (sm & all_occ) {
                for (int dir = 0; dir < 3; ++dir) {
                    int to = g_red_step_sq[sq][dir];
                    if (to < 0) continue;
                    uint32_t bit = (1u << to);
                    if (blue_occ & bit) {
                        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_CONTACT_OFF + sq * 12 + dir * 4 + 0);
                    }
                    if (red_occ & bit) {
                        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_CONTACT_OFF + sq * 12 + dir * 4 + 2);
                    }
                }
            }

            if ((sm & (1u << RED_GOAL_SQ)) || (nb == 1 && (sm & blue_occ))) {
                r_can_win |= static_cast<uint8_t>(1u << i);
            }
            if (sm & blue_occ)      r_can_cap_e   |= static_cast<uint8_t>(1u << i);
            if (sm & red_occ)       r_can_self    |= static_cast<uint8_t>(1u << i);
            if (sm & blue_key_mask) r_can_cap_key |= static_cast<uint8_t>(1u << i);
        }
    }

    // Blue pieces: cones + contacts + per-piece threat flags
    {
        uint8_t m = mb;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            int sq = cpos[6 + i];

            // Enemy collision cones (Blue -> Red) with O(1) empty-cone skip
            if (red_occ & g_blue_cone_all[sq]) {
                for (int db = 0; db < 4; ++db) {
                    if (red_occ & g_blue_cone_dist[sq][db]) {
                        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_ECONE_OFF + 100 + sq * 4 + db);
                    }
                }
            }
            // Friendly cones (Blue fwd 0..3, bwd 4..7) with O(1) empty-cone skip
            if (blue_occ & g_blue_cone_all[sq]) {
                for (int db = 0; db < 4; ++db) {
                    if (blue_occ & g_blue_cone_dist[sq][db]) {
                        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_FCONE_OFF + 200 + sq * 8 + db);
                    }
                }
            }
            if (blue_occ & g_red_cone_all[sq]) {
                for (int db = 0; db < 4; ++db) {
                    if (blue_occ & g_red_cone_dist[sq][db]) {
                        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_FCONE_OFF + 200 + sq * 8 + 4 + db);
                    }
                }
            }
            // 1-step contacts (types 1: B->R, 3: B->B) with O(1) empty-contact skip
            const uint32_t sm = g_blue_step_mask[sq];
            if (sm & all_occ) {
                for (int dir = 0; dir < 3; ++dir) {
                    int to = g_blue_step_sq[sq][dir];
                    if (to < 0) continue;
                    uint32_t bit = (1u << to);
                    if (red_occ & bit) {
                        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_CONTACT_OFF + sq * 12 + dir * 4 + 1);
                    }
                    if (blue_occ & bit) {
                        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_CONTACT_OFF + sq * 12 + dir * 4 + 3);
                    }
                }
            }

            if ((sm & (1u << BLUE_GOAL_SQ)) || (nr == 1 && (sm & red_occ))) {
                b_can_win |= static_cast<uint8_t>(1u << i);
            }
            if (sm & red_occ)      b_can_cap_e   |= static_cast<uint8_t>(1u << i);
            if (sm & blue_occ)     b_can_self    |= static_cast<uint8_t>(1u << i);
            if (sm & red_key_mask) b_can_cap_key |= static_cast<uint8_t>(1u << i);
        }
    }

    // 3. Shared-Choice Gap Edges (gap > 0) & Immediate Adjacent-Number Edges (gap == 0)
    //    Both strictly reversal-invariant unordered square pairs!
    {
        int prev = -1;
        uint8_t m = mr;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            if (prev >= 0) {
                int gap = i - prev - 1;
                uint16_t pidx = g_pair_lut[cpos[prev]][cpos[i]];
                if (gap > 0) {
                    uint16_t idx = static_cast<uint16_t>(FEAT_V2_GAP_OFF + pidx);
                    for (int g = 0; g < gap; ++g) sp[nsp++] = idx;
                } else {
                    sp[nsp++] = static_cast<uint16_t>(FEAT_V2_ADJ_OFF + pidx);
                }
            }
            prev = i;
        }
    }
    {
        int prev = -1;
        uint8_t m = mb;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            if (prev >= 0) {
                int gap = i - prev - 1;
                uint16_t pidx = g_pair_lut[cpos[6 + prev]][cpos[6 + i]];
                if (gap > 0) {
                    uint16_t idx = static_cast<uint16_t>(FEAT_V2_GAP_OFF + 300 + pidx);
                    for (int g = 0; g < gap; ++g) sp[nsp++] = idx;
                } else {
                    sp[nsp++] = static_cast<uint16_t>(FEAT_V2_ADJ_OFF + 300 + pidx);
                }
            }
            prev = i;
        }
    }

    // 4. Global Sparse Features
    const bool decoupled = ((red_fwd_union & blue_occ) == 0u);
    if (nr >= 1 && nb >= 1) {
        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_COUNT_OFF + (nr - 1) * 6 + (nb - 1));
        int dr_c = std::max(1, std::min(4, min_dr));
        int db_c = std::max(1, std::min(4, min_db));
        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_LEAD_OFF + (dr_c - 1) * 4 + (db_c - 1));
    }
    if (decoupled) {
        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_DECOUPLED_OFF);
    }
    out.num_sparse = nsp;

    // 5. Threat Dice Aggregates via O(1) 4 KB LUT (8-way invariant, bit-exact)
    const int d_r_win  = g_threat_dice_cnt[mr][r_can_win];
    const int d_r_cap  = g_threat_dice_cnt[mr][r_can_cap_e];
    const int d_r_self = g_threat_dice_cnt[mr][r_can_self];
    const int d_r_key  = g_threat_dice_cnt[mr][r_can_cap_key];
    const int d_b_win  = g_threat_dice_cnt[mb][b_can_win];
    const int d_b_cap  = g_threat_dice_cnt[mb][b_can_cap_e];
    const int d_b_self = g_threat_dice_cnt[mb][b_can_self];
    const int d_b_key  = g_threat_dice_cnt[mb][b_can_cap_key];

    // 6. Dense 24 Features + Unscaled logit_race
    const float p_race = race_win_prob_idx(race_r, race_b);
    const float l_race = safe_logit(p_race);
    const float* fr = race_cdf_row(race_r);
    const float* fb = race_cdf_row(race_b);
    const float er  = race_expected_turns(race_r);
    const float eb  = race_expected_turns(race_b);

    out.logit_race = l_race;
    float* d = out.dense;
    d[0]  = p_race;
    d[1]  = l_race * 0.1f;
    d[2]  = fr[1];
    d[3]  = fr[2];
    d[4]  = fr[3];
    d[5]  = fr[4];
    d[6]  = fb[1];
    d[7]  = fb[2];
    d[8]  = fb[3];
    d[9]  = fb[4];
    d[10] = (eb - er) * 0.125f;
    d[11] = static_cast<float>(d_r_win)  * (1.0f / 6.0f);
    d[12] = static_cast<float>(d_b_win)  * (1.0f / 6.0f);
    d[13] = static_cast<float>(d_r_cap)  * (1.0f / 6.0f);
    d[14] = static_cast<float>(d_b_cap)  * (1.0f / 6.0f);
    d[15] = static_cast<float>(d_r_self) * (1.0f / 6.0f);
    d[16] = static_cast<float>(d_b_self) * (1.0f / 6.0f);
    d[17] = static_cast<float>(d_b_key)  * (1.0f / 6.0f); // Red's key piece threatened by Blue
    d[18] = static_cast<float>(d_r_key)  * (1.0f / 6.0f); // Blue's key piece threatened by Red
    d[19] = decoupled ? 1.0f : 0.0f;
    d[20] = static_cast<float>(nr) * (1.0f / 6.0f);
    d[21] = static_cast<float>(nb) * (1.0f / 6.0f);
    d[22] = static_cast<float>(nr - nb) * (1.0f / 6.0f);
    d[23] = static_cast<float>(min_db - min_dr) * 0.25f;
}

void extract_dense_proto_a(const State& st, float out_dense[NUM_DENSE_V2_PROTOA],
                           float& out_logit_race, uint8_t& out_canon_diag) {
    if (!g_feat_v2_inited) init_features_v2_tables();

    int8_t cpos[NUM_PIECES];
    uint8_t mr = 0, mb = 0;
    out_canon_diag = canonicalize_with_diag(st, cpos, mr, mb);

    uint32_t red_occ  = 0u;
    uint32_t blue_occ = 0u;
    int nr = 0, nb = 0;
    int min_dr = 4, min_db = 4;
    int race_r = 0, race_b = 0;
    uint32_t red_fwd_union = 0u;

    {
        uint8_t m = mr;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            int sq = cpos[i];
            red_occ |= (1u << sq);
            red_fwd_union |= g_red_cone_all[sq];
            ++nr;
            int d = g_cheb_red[sq];
            if (d < min_dr) min_dr = d;
            race_r += d * FEAT_POW5[i];
        }
    }
    {
        uint8_t m = mb;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            int sq = cpos[6 + i];
            blue_occ |= (1u << sq);
            ++nb;
            int d = g_cheb_blue[sq];
            if (d < min_db) min_db = d;
            race_b += d * FEAT_POW5[i];
        }
    }

    uint32_t red_key_mask = 0u, blue_key_mask = 0u;
    uint8_t r_can_win = 0u, r_can_cap_e = 0u, r_can_self = 0u, r_can_cap_key = 0u;
    uint8_t b_can_win = 0u, b_can_cap_e = 0u, b_can_self = 0u, b_can_cap_key = 0u;

    int r_econe_d1 = 0, r_econe_d2 = 0, b_econe_d1 = 0, b_econe_d2 = 0;
    int r_fcone_d1 = 0, b_fcone_d1 = 0, r_gap_sum = 0, b_gap_sum = 0;

    {
        uint8_t m = mr;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            if (g_cheb_red[cpos[i]] == min_dr) red_key_mask |= (1u << cpos[i]);
        }
    }
    {
        uint8_t m = mb;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            if (g_cheb_blue[cpos[6 + i]] == min_db) blue_key_mask |= (1u << cpos[6 + i]);
        }
    }

    {
        int prev = -1;
        uint8_t m = mr;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            int sq = cpos[i];
            if (prev >= 0 && i - prev > 1) r_gap_sum += (i - prev - 1);
            prev = i;

            r_econe_d1 += popcount32(blue_occ & g_red_cone_dist[sq][0]);
            r_econe_d2 += popcount32(blue_occ & g_red_cone_dist[sq][1]);
            r_fcone_d1 += popcount32(red_occ  & g_red_cone_dist[sq][0]);

            uint32_t sm = g_red_step_mask[sq];
            if ((sm & (1u << RED_GOAL_SQ)) || (nb == 1 && (sm & blue_occ))) r_can_win |= static_cast<uint8_t>(1u << i);
            if (sm & blue_occ)      r_can_cap_e   |= static_cast<uint8_t>(1u << i);
            if (sm & red_occ)       r_can_self    |= static_cast<uint8_t>(1u << i);
            if (sm & blue_key_mask) r_can_cap_key |= static_cast<uint8_t>(1u << i);
        }
    }
    {
        int prev = -1;
        uint8_t m = mb;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            int sq = cpos[6 + i];
            if (prev >= 0 && i - prev > 1) b_gap_sum += (i - prev - 1);
            prev = i;

            b_econe_d1 += popcount32(red_occ  & g_blue_cone_dist[sq][0]);
            b_econe_d2 += popcount32(red_occ  & g_blue_cone_dist[sq][1]);
            b_fcone_d1 += popcount32(blue_occ & g_blue_cone_dist[sq][0]);

            uint32_t sm = g_blue_step_mask[sq];
            if ((sm & (1u << BLUE_GOAL_SQ)) || (nr == 1 && (sm & red_occ))) b_can_win |= static_cast<uint8_t>(1u << i);
            if (sm & red_occ)      b_can_cap_e   |= static_cast<uint8_t>(1u << i);
            if (sm & blue_occ)     b_can_self    |= static_cast<uint8_t>(1u << i);
            if (sm & red_key_mask) b_can_cap_key |= static_cast<uint8_t>(1u << i);
        }
    }

    int d_r_win = 0, d_r_cap = 0, d_r_self = 0, d_r_key = 0;
    int d_b_win = 0, d_b_cap = 0, d_b_self = 0, d_b_key = 0;
    for (int dice = 1; dice <= 6; ++dice) {
        PiecePair pr = get_movable_pieces(mr, dice);
        uint8_t pm_r = 0u;
        if (pr.p1 >= 0) pm_r |= static_cast<uint8_t>(1u << pr.p1);
        if (pr.p2 >= 0) pm_r |= static_cast<uint8_t>(1u << pr.p2);
        if (pm_r & r_can_win)     ++d_r_win;
        if (pm_r & r_can_cap_e)   ++d_r_cap;
        if (pm_r & r_can_self)    ++d_r_self;
        if (pm_r & r_can_cap_key) ++d_r_key;

        PiecePair pb = get_movable_pieces(mb, dice);
        uint8_t pm_b = 0u;
        if (pb.p1 >= 0) pm_b |= static_cast<uint8_t>(1u << pb.p1);
        if (pb.p2 >= 0) pm_b |= static_cast<uint8_t>(1u << pb.p2);
        if (pm_b & b_can_win)     ++d_b_win;
        if (pm_b & b_can_cap_e)   ++d_b_cap;
        if (pm_b & b_can_self)    ++d_b_self;
        if (pm_b & b_can_cap_key) ++d_b_key;
    }

    const bool decoupled = ((red_fwd_union & blue_occ) == 0u);
    const float p_race = race_win_prob_idx(race_r, race_b);
    const float l_race = safe_logit(p_race);
    const float* fr = race_cdf_row(race_r);
    const float* fb = race_cdf_row(race_b);
    const float er  = race_expected_turns(race_r);
    const float eb  = race_expected_turns(race_b);

    out_logit_race = l_race;
    float* d = out_dense;
    d[0]  = p_race;
    d[1]  = l_race * 0.1f;
    d[2]  = fr[1];
    d[3]  = fr[2];
    d[4]  = fr[3];
    d[5]  = fr[4];
    d[6]  = fb[1];
    d[7]  = fb[2];
    d[8]  = fb[3];
    d[9]  = fb[4];
    d[10] = (eb - er) * 0.125f;
    d[11] = static_cast<float>(d_r_win)  * (1.0f / 6.0f);
    d[12] = static_cast<float>(d_b_win)  * (1.0f / 6.0f);
    d[13] = static_cast<float>(d_r_cap)  * (1.0f / 6.0f);
    d[14] = static_cast<float>(d_b_cap)  * (1.0f / 6.0f);
    d[15] = static_cast<float>(d_r_self) * (1.0f / 6.0f);
    d[16] = static_cast<float>(d_b_self) * (1.0f / 6.0f);
    d[17] = static_cast<float>(d_b_key)  * (1.0f / 6.0f);
    d[18] = static_cast<float>(d_r_key)  * (1.0f / 6.0f);
    d[19] = decoupled ? 1.0f : 0.0f;
    d[20] = static_cast<float>(nr) * (1.0f / 6.0f);
    d[21] = static_cast<float>(nb) * (1.0f / 6.0f);
    d[22] = static_cast<float>(nr - nb) * (1.0f / 6.0f);
    d[23] = static_cast<float>(min_db - min_dr) * 0.25f;
    // 8 lightweight tactical cone/gap summaries for Prototype A
    d[24] = static_cast<float>(r_econe_d1) * 0.25f;
    d[25] = static_cast<float>(r_econe_d2) * 0.25f;
    d[26] = static_cast<float>(b_econe_d1) * 0.25f;
    d[27] = static_cast<float>(b_econe_d2) * 0.25f;
    d[28] = static_cast<float>(r_fcone_d1) * 0.25f;
    d[29] = static_cast<float>(b_fcone_d1) * 0.25f;
    d[30] = static_cast<float>(r_gap_sum)  * 0.25f;
    d[31] = static_cast<float>(b_gap_sum)  * 0.25f;
}

} // namespace ewn
