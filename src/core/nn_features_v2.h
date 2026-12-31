#pragma once

#include "core/types.h"
#include <cstdint>

namespace ewn {

// ============================================================
// V2 8-Way Symmetric Canonical Feature Representation (Design2.md Section 5.2)
//
// All features are extracted on the unique 8-way canonicalized stm=RED board
// produced by canonicalize_pos_8way(), guaranteeing strictly 0.0 symmetry error
// across all 8 symmetry transforms and 180-degree perspective rotation.
// ============================================================

constexpr int FEAT_V2_PROFILE_OFF   = 0;    // 2 * 25 * 16 = 800
constexpr int FEAT_V2_ECONE_OFF     = 800;  // 2 * 25 * 4  = 200 (enemy collision cones by dist 1..4)
constexpr int FEAT_V2_FCONE_OFF     = 1000; // 2 * 25 * 8  = 400 (friendly fwd[0..3] & bwd[4..7] cones)
constexpr int FEAT_V2_CONTACT_OFF   = 1400; // 25 * 3 * 4  = 300 (1-step contacts: R->B, B->R, R->R, B->B)
constexpr int FEAT_V2_GAP_OFF       = 1700; // 2 * 300     = 600 (shared-choice gap edges, gap in 1..4)
constexpr int FEAT_V2_COUNT_OFF     = 2300; // 6 * 6       = 36  (joint nr, nb)
constexpr int FEAT_V2_LEAD_OFF      = 2336; // 4 * 4       = 16  (joint min_cheb_r, min_cheb_b)
constexpr int FEAT_V2_DECOUPLED_OFF = 2352; // 1                 (no enemy collision cones)
// Lossless 8-way canonical piece-number & dice-inheritance topology (critical for k=6..12!)
constexpr int FEAT_V2_PIECE_OFF     = 2353; // 12 * 25     = 300 (canonical piece slot 0..11 x sq)
constexpr int FEAT_V2_TIER_OFF      = 2653; // 2 * 25 * 3  = 150 (reversal-inv number tier {1/6,2/5,3/4} x sq)
constexpr int FEAT_V2_ADJ_OFF       = 2803; // 2 * 300     = 600 (adjacent alive number pairs, gap == 0)

constexpr int NUM_SPARSE_V2        = 3403;
constexpr int NUM_SPARSE_V2_PROTOA = 800;  // Only position x dice profile (incremental Layer-1)
constexpr int MAX_ACTIVE_SPARSE_V2 = 256;

constexpr int NUM_DENSE_V2         = 24;   // Race-CDF(11) + ThreatDice(8) + Global(5)
constexpr int NUM_DENSE_V2_PROTOA  = 32;   // Dense(24) + 8 lightweight cone/gap summaries

struct FeaturesV2 {
    uint16_t sparse_idx[MAX_ACTIVE_SPARSE_V2];
    int      num_sparse;
    float    dense[NUM_DENSE_V2];
    float    logit_race; // Unscaled logit(clamp(P_race, 1e-5, 1 - 1e-5)) for residual skip
    uint8_t  canon_diag; // 0 or 1: diagonal choice selected by canonicalize_pos_8way
};

// Precomputes 25-bit cone masks, step masks, and unordered pair index LUTs (idempotent).
void init_features_v2_tables();

// Returns which diagonal (0 = original, 1 = transposed) is chosen by canonicalize_pos_8way
// for the normalized stm=RED perspective of `st`.
uint8_t canonical_diag_choice(const State& st);

// Computes exact 8-way canonicalized positions (stm=RED), alive masks, and chosen diagonal (0 or 1).
// Exposed so evalCache + feature extraction can canonicalize ONCE instead of twice.
uint8_t canonicalize_pos_8way_with_diag(const State& st, int8_t out_pos[NUM_PIECES],
                                        uint8_t& out_mask_r, uint8_t& out_mask_b);

// Full 8-way canonical feature extraction from ALREADY canonicalized (cpos, mr, mb, canon_diag).
void extract_features_v2_from_canon(const int8_t cpos[NUM_PIECES], uint8_t mr, uint8_t mb,
                                    uint8_t canon_diag, FeaturesV2& out);

// Full 8-way canonical feature extraction (Prototype B & Teacher V2).
void extract_features_v2(const State& st, FeaturesV2& out);

// Lightweight leaf feature extraction for Prototype A (32 dense features + logit_race + canon_diag).
void extract_dense_proto_a(const State& st, float out_dense[NUM_DENSE_V2_PROTOA],
                           float& out_logit_race, uint8_t& out_canon_diag);

// Helper: computes exact unordered square pair index in [0..299] for a != b in [0..24].
int square_pair_index(int sq_a, int sq_b);

} // namespace ewn
