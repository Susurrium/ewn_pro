#pragma once

#include "core/types.h"

namespace ewn {

// Evaluates Afterstate `st` from `st.stm` perspective (expected win probability).
// Return value is strictly clamped to [EVAL_MIN, EVAL_MAX] = [0.001f, 0.999f].
float eval_heuristic_stm(const State& st);

} // namespace ewn
