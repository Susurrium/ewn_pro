#include "core/eval_heuristic.h"
#include "core/board.h"
#include "core/dice_table.h"

#include <algorithm>
#include <cmath>

namespace ewn {

namespace {

// Chebyshev distance to goal (exact minimum moves to win)
inline int dist_to_goal(int sq, uint8_t side) {
    int r = sq_row(sq);
    int c = sq_col(sq);
    if (side == RED) {
        return std::max(4 - r, 4 - c);
    }
    return std::max(r, c);
}

// Manhattan distance to goal (secondary tie-breaker)
inline int manhattan_to_goal(int sq, uint8_t side) {
    int r = sq_row(sq);
    int c = sq_col(sq);
    if (side == RED) {
        return (4 - r) + (4 - c);
    }
    return r + c;
}

// Progress score by Chebyshev distance (1..4)
constexpr float DIST_VALUE[5] = {
    0.0f,   // d=0 (terminal, never evaluated here)
    18.0f,  // d=1: one step from winning corner
    6.2f,   // d=2
    2.2f,   // d=3
    0.75f   // d=4
};

// Threat value of capturing an enemy piece at Chebyshev distance d
constexpr float CAPTURE_VALUE[5] = {
    0.0f,
    12.0f,
    4.5f,
    1.8f,
    0.7f
};

} // namespace

float eval_heuristic_stm(const State& st) {
    const uint8_t me  = st.stm;
    const uint8_t opp = static_cast<uint8_t>(me ^ 1u);

    const uint8_t my_mask  = st.mask[me];
    const uint8_t opp_mask = st.mask[opp];

    // 1. Exact immediate-win probability on next roll (if any piece is at d == 1)
    auto calc_win_now_prob = [&](uint8_t side, uint8_t mask) -> float {
        const DiceGroups& dg = get_chance_groups(mask);
        int win_w = 0;
        for (uint8_t i = 0; i < dg.count; ++i) {
            const auto& g = dg.groups[i];
            bool can_win = false;
            if (g.p1 >= 0) {
                int sq = st.pos[make_piece(side, g.p1)];
                if (sq >= 0 && dist_to_goal(sq, side) == 1) can_win = true;
            }
            if (!can_win && g.p2 >= 0) {
                int sq = st.pos[make_piece(side, g.p2)];
                if (sq >= 0 && dist_to_goal(sq, side) == 1) can_win = true;
            }
            if (can_win) win_w += g.weight;
        }
        return static_cast<float>(win_w) / 6.0f;
    };

    float my_win_now  = calc_win_now_prob(me, my_mask);
    float opp_win_now = calc_win_now_prob(opp, opp_mask);

    // 2. Race progress, minimum expected turns (d / cov), and tactical capture threats
    auto eval_side = [&](uint8_t side, uint8_t mask,
                         float& out_min_eturns,
                         float& out_progress,
                         float& out_capture) {
        out_min_eturns = 100.0f;
        out_progress   = 0.0f;
        out_capture    = 0.0f;

        int base_p = static_cast<int>(side) * PIECES_SIDE;
        int dr = (side == RED) ? 1 : -1;
        int dc = (side == RED) ? 1 : -1;

        float prog_terms[6];
        float cap_terms[6];
        int n_terms = 0;

        for (int i = 0; i < PIECES_SIDE; ++i) {
            if (!((mask >> i) & 1)) continue;
            int sq = st.pos[base_p + i];
            int d  = dist_to_goal(sq, side);
            int md = manhattan_to_goal(sq, side);
            float cov = get_piece_coverage(mask, i);

            // Expected turns to goal for this piece
            float eturns = static_cast<float>(d) / cov;
            if (eturns < out_min_eturns) out_min_eturns = eturns;

            // Mobility / flexibility: diagonal pieces have more escape & capture squares
            int r = sq_row(sq);
            int c = sq_col(sq);
            int diag_diff = std::abs(r - c);
            float flex = 1.0f + 0.06f * static_cast<float>(4 - diag_diff);

            // Progress contribution weighted by dice coverage
            float p_val = cov * DIST_VALUE[d] * flex - 0.05f * static_cast<float>(md - d) * cov;
            prog_terms[n_terms] = p_val;

            // Immediate capture threats against enemy pieces
            float best_cap = 0.0f;
            const int offs[3][2] = {{0, dc}, {dr, 0}, {dr, dc}};
            for (int k = 0; k < 3; ++k) {
                int nr = r + offs[k][0];
                int nc = c + offs[k][1];
                if (!in_bounds(nr, nc)) continue;
                int8_t occ = st.board[make_sq(nr, nc)];
                if (occ >= 0 && piece_side(occ) != side) {
                    int opp_d = dist_to_goal(make_sq(nr, nc), static_cast<uint8_t>(side ^ 1u));
                    float opp_cov = get_piece_coverage(st.mask[side ^ 1u], piece_idx(occ));
                    float cval = CAPTURE_VALUE[opp_d] * (0.6f + 0.8f * opp_cov);
                    if (cval > best_cap) best_cap = cval;
                }
            }
            cap_terms[n_terms] = cov * best_cap;
            ++n_terms;
        }
        // Order-independent summation via tiny insertion sort guarantees bit-exact 8-way symmetry
        auto sort_small = [](float* arr, int n) {
            for (int a = 1; a < n; ++a) {
                float v = arr[a];
                int b = a - 1;
                while (b >= 0 && arr[b] > v) {
                    arr[b + 1] = arr[b];
                    --b;
                }
                arr[b + 1] = v;
            }
        };
        sort_small(prog_terms, n_terms);
        sort_small(cap_terms, n_terms);
        for (int k = 0; k < n_terms; ++k) {
            out_progress += prog_terms[k];
            out_capture  += cap_terms[k];
        }
    };

    float my_eturns = 0.0f, my_prog = 0.0f, my_cap = 0.0f;
    float op_eturns = 0.0f, op_prog = 0.0f, op_cap = 0.0f;
    eval_side(me, my_mask, my_eturns, my_prog, my_cap);
    eval_side(opp, opp_mask, op_eturns, op_prog, op_cap);

    // 3. Combine into calibrated logit from stm perspective
    // Note: stm gets to roll first (significant tempo advantage).
    float race_diff = (op_eturns - my_eturns);
    // Cap extreme race_diff to keep logit smooth
    race_diff = std::max(-15.0f, std::min(15.0f, race_diff));

    float score = 0.0f;
    score += 0.30f;                                 // stm tempo advantage
    score += 3.20f * my_win_now - 2.15f * opp_win_now; // immediate 1-step win threat (stm acts first!)
    score += 0.24f * (my_prog - op_prog);           // weighted progress across pieces
    score += 0.30f * race_diff;                     // lead-piece expected-turn race
    score += 0.14f * my_cap - 0.09f * op_cap;       // tactical capture pressure (stm moves first)

    // Material tie-breaker (small: fewer pieces can be good for mobility, but 1 piece is vulnerable)
    int my_cnt = popcount6(my_mask);
    int op_cnt = popcount6(opp_mask);
    if (my_cnt == 1 && op_cnt >= 2) score -= 0.15f;
    if (op_cnt == 1 && my_cnt >= 2) score += 0.15f;

    float prob = 1.0f / (1.0f + std::exp(-score));
    return std::max(EVAL_MIN, std::min(EVAL_MAX, prob));
}

} // namespace ewn
