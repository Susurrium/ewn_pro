#pragma once

#include "core/types.h"
#include <cstdint>
#include <string>

namespace ewn {

// Optional k >= 10 deep opening book reader (Design2.md Section 7.2).
// Stores sorted 8-way canonical child keys (compute_canon8_hash) and endpoint-preserving
// uint16 quantized win probabilities for side-to-move.
// Gracefully returns false when file is absent (zero errors, seamless fallback to search).
bool     opening_book_load(const std::string& path);
void     opening_book_unload();
bool     opening_book_is_loaded();
int      opening_book_depth();
uint32_t opening_book_size();

// Probe exact/deep precomputed win probability for st.stm via 8-way canonical key.
bool opening_book_probe(const State& st, float& out_val);

// Write a sorted opening book binary file (used by offline opening_opt --build-book).
bool opening_book_save(const std::string& path, int search_depth,
                       const uint64_t* sorted_keys, const uint16_t* vals_q,
                       uint32_t count);

} // namespace ewn
