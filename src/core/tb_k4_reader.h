#pragma once

#include "core/types.h"
#include <string>

namespace ewn {

// Zero-copy mmap reader for complete k <= 4 exact endgame tablebase (data/tb_k4.bin).
// Covers 1v1 (embedded 72B), 2v1/1v2, 3v1/1v3, and 2v2 with endpoint-preserving uint16 quantization.
// Gracefully returns false when file is absent (zero errors, falls back to embedded 1v1).
bool tb_k4_load(const std::string& path);
void tb_k4_unload();
bool tb_k4_is_loaded();

// Probe exact k <= 4 win probability for st.stm.
// Returns true if st is a 2v1/1v2/3v1/1v3/2v2 state and tb_k4 is loaded (1v1 handled directly via tb_1v1_embed.h).
bool tb_k4_probe(const State& st, float& out_val);

// Also returns raw quantized uint16 value (for T6 endpoint-preservation verification).
bool tb_k4_probe_raw_u16(const State& st, uint16_t& out_q);

} // namespace ewn
