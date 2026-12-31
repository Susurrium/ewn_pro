#pragma once

#include "core/types.h"
#include <cstdint>

namespace ewn {

struct OpeningEntry {
    int   code;   // 0..719 lexicographical permutation code of {1..6}
    float weight; // sampling probability weight
};

// Validates that layout contains each integer 1..6 exactly once
bool is_valid_layout(const int layout[6]);

// Lexicographical permutation code [0, 719] <-> layout[6] (values 1..6)
bool decode_layout_code(int code, int layout[6]);
int  encode_layout_code(const int layout[6]);

// Blind opening Top-K mixed pool sampling for Red (0) or Blue (1)
// Pass seed == 0 for non-deterministic sampling; non-zero for deterministic sampling.
int sample_opening_code(uint8_t side, uint64_t seed = 0);

// Default deterministic strong layout (for reproducible local games if desired)
void get_default_layout(uint8_t side, int layout[6]);

} // namespace ewn
