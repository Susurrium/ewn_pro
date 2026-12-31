#include "core/race_table.h"
#include "core/dice_table.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace ewn {

namespace {

constexpr int POW5[6] = {1, 5, 25, 125, 625, 3125};

bool  g_race_inited = false;
// 15,625 * 26 * 4 B = 1,625,000 B (~1.63 MB)
float g_race_cdf[RACE_NUM_STATES][RACE_CDF_STRIDE];
float g_race_eturns[RACE_NUM_STATES];

inline int cheb_dist_side(int sq, uint8_t side) {
    int r = sq_row(sq);
    int c = sq_col(sq);
    return (side == RED) ? std::max(4 - r, 4 - c) : std::max(r, c);
}

} // namespace

void init_race_table() {
    if (g_race_inited) return;
    init_dice_table();

    std::memset(g_race_cdf, 0, sizeof(g_race_cdf));
    std::memset(g_race_eturns, 0, sizeof(g_race_eturns));

    // Precompute digits, alive mask, and reversed-number index for every state v in [0, 15624]
    std::vector<std::array<uint8_t, 6>> digits(RACE_NUM_STATES);
    std::vector<uint8_t> masks(RACE_NUM_STATES, 0);
    std::vector<int> rev_idx(RACE_NUM_STATES, 0);

    for (int v = 0; v < RACE_NUM_STATES; ++v) {
        int tmp = v;
        uint8_t m = 0;
        int rv = 0;
        for (int i = 0; i < 6; ++i) {
            uint8_t d = static_cast<uint8_t>(tmp % 5);
            tmp /= 5;
            digits[v][i] = d;
            if (d > 0) m |= static_cast<uint8_t>(1u << i);
            rv += static_cast<int>(d) * POW5[5 - i];
        }
        masks[v] = m;
        rev_idx[v] = rv;
    }

    // Ping-pong DP in double precision for exactness, then symmetrize v <-> rev(v)
    // so F[v][t] == F[rev(v)][t] bit-for-bit across number reversal symmetry.
    std::vector<double> prev(RACE_NUM_STATES, 0.0);
    std::vector<double> cur(RACE_NUM_STATES, 0.0);
    std::vector<double> eturns_d(RACE_NUM_STATES, 0.0);

    // t = 0: F[v][0] = 0.0 => (1 - F[v][0]) = 1.0 for all v > 0
    for (int v = 1; v < RACE_NUM_STATES; ++v) {
        eturns_d[v] = 1.0;
    }

    for (int t = 1; t <= RACE_MAX_STEPS; ++t) {
        cur[0] = 0.0;
        for (int v = 1; v < RACE_NUM_STATES; ++v) {
            const auto& dig = digits[v];
            const DiceGroups& dg = get_chance_groups(masks[v]);
            double sum = 0.0;
            for (uint8_t gi = 0; gi < dg.count; ++gi) {
                const auto& grp = dg.groups[gi];
                int p1 = grp.p1;
                double v1 = (dig[p1] == 1) ? 1.0 : prev[v - POW5[p1]];
                double best = v1;
                if (grp.p2 >= 0) {
                    int p2 = grp.p2;
                    double v2 = (dig[p2] == 1) ? 1.0 : prev[v - POW5[p2]];
                    if (v2 > best) best = v2;
                }
                sum += static_cast<double>(grp.weight) * best;
            }
            cur[v] = sum / 6.0;
        }

        // Exact number-reversal symmetrization & float32 storage
        for (int v = 1; v < RACE_NUM_STATES; ++v) {
            int rv = rev_idx[v];
            if (v <= rv) {
                double sym = (v == rv) ? cur[v] : 0.5 * (cur[v] + cur[rv]);
                cur[v]  = sym;
                cur[rv] = sym;
                float f = static_cast<float>(sym);
                g_race_cdf[v][t]  = f;
                g_race_cdf[rv][t] = f;
                if (t < RACE_MAX_STEPS) {
                    double rem = 1.0 - sym;
                    eturns_d[v]  += rem;
                    if (v != rv) eturns_d[rv] += rem;
                }
            }
        }
        prev.swap(cur);
    }

    for (int v = 1; v < RACE_NUM_STATES; ++v) {
        g_race_eturns[v] = static_cast<float>(eturns_d[v]);
    }

    g_race_inited = true;
}

bool race_table_is_inited() {
    return g_race_inited;
}

int race_encode_side(const State& st, uint8_t side) {
    const uint8_t mask = st.mask[side];
    const int base = static_cast<int>(side) * PIECES_SIDE;
    int idx = 0;
    for (int i = 0; i < PIECES_SIDE; ++i) {
        if ((mask >> i) & 1) {
            int d = cheb_dist_side(st.pos[base + i], side);
            if (d > 4) d = 4;
            idx += d * POW5[i];
        }
    }
    return idx;
}

float race_cdf(int v, int t) {
    if (!g_race_inited) init_race_table();
    if (v <= 0 || v >= RACE_NUM_STATES || t <= 0) return 0.0f;
    if (t >= RACE_MAX_STEPS) return 1.0f;
    return g_race_cdf[v][t];
}

float race_expected_turns(int v) {
    if (!g_race_inited) init_race_table();
    if (v <= 0 || v >= RACE_NUM_STATES) return 0.0f;
    return g_race_eturns[v];
}

const float* race_cdf_row(int v) {
    if (!g_race_inited) init_race_table();
    if (v < 0 || v >= RACE_NUM_STATES) return g_race_cdf[0];
    return g_race_cdf[v];
}

float race_win_prob_idx(int idx_me, int idx_opp) {
    if (!g_race_inited) init_race_table();
    if (idx_me <= 0) return 0.0f;
    if (idx_opp <= 0) return 1.0f;

    const float* fa = g_race_cdf[idx_me];
    const float* fb = g_race_cdf[idx_opp];
    double p = 0.0;
    for (int t = 1; t <= RACE_MAX_STEPS; ++t) {
        double dfa = static_cast<double>(fa[t]) - static_cast<double>(fa[t - 1]);
        double sfb = 1.0 - static_cast<double>(fb[t - 1]);
        p += dfa * sfb;
    }
    if (p < 0.0) p = 0.0;
    if (p > 1.0) p = 1.0;
    return static_cast<float>(p);
}

float race_win_prob(const State& st) {
    const uint8_t me  = st.stm;
    const uint8_t opp = static_cast<uint8_t>(me ^ 1u);
    return race_win_prob_idx(race_encode_side(st, me), race_encode_side(st, opp));
}

float eval_race_stm(const State& st) {
    float p = race_win_prob(st);
    return std::max(EVAL_MIN, std::min(EVAL_MAX, p));
}

} // namespace ewn
