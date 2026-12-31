#pragma once

#include "core/types.h"
#include <cstdint>

namespace ewn {

// Exact 5^6 x 26 Horizon-Optimal Race-CDF Table (Design2.md Section 3.3)
// Single-side unobstructed race state: 6 pieces each with Chebyshev distance d_i in {0(dead),1,2,3,4}
// Total states = 5^6 = 15,625; max steps T = 25 (zero truncation, F[v][25] == 1.0 for all v > 0).
constexpr int RACE_NUM_STATES = 15625; // 5^6
constexpr int RACE_MAX_STEPS  = 25;
constexpr int RACE_CDF_STRIDE = RACE_MAX_STEPS + 1; // 26

// Builds the exact 15,625 x 26 table in ~5 ms (idempotent).
void init_race_table();
bool race_table_is_inited();

// Encodes one side's Chebyshev distances into base-5 state index in [0, 15624].
// Piece i (0..5) contributes d_i * 5^i where d_i = 0 if dead, else Chebyshev dist in [1..4].
int race_encode_side(const State& st, uint8_t side);

// Exact horizon-optimal CDF F[v][t] = max prob of reaching goal within <= t own turns.
float race_cdf(int v, int t);

// Exact expected turns to reach goal for single-side race state v.
float race_expected_turns(int v);

// Exact unobstructed race win probability for side-to-move (a = stm, b = opp, ties go to stm):
//   P_race(a, b) = sum_{t=1}^{25} (F[a][t] - F[a][t-1]) * (1 - F[b][t-1])
float race_win_prob_idx(int idx_me, int idx_opp);
float race_win_prob(const State& st);

// Clamped non-terminal race evaluation in [EVAL_MIN, EVAL_MAX] (strictly 8-way invariant).
float eval_race_stm(const State& st);

// Direct read-only pointer to CDF row F[v][0..25] (size 26).
const float* race_cdf_row(int v);

} // namespace ewn
