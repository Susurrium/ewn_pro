#pragma once

#include "core/types.h"
#include <cmath>
#include <cstdint>
#include <vector>

namespace ewn {

// ============================================================
// 1v1 exact indexing (553 states, stm = RED, r in [0,23], b in [1,24], r != b)
// ============================================================
constexpr int TB_1V1_STATES = 553;
constexpr int TB_1V1_WORDS  = 9; // 9 * 64 = 576 bits >= 553 bits (72 bytes)

inline constexpr int tb_1v1_index(int r_sq, int b_sq) {
    if (r_sq == 0) {
        return b_sq - 1; // 0..23
    }
    int b_idx = (b_sq < r_sq) ? (b_sq - 1) : (b_sq - 2); // 0..22
    return 24 + (r_sq - 1) * 23 + b_idx;                 // 24..552
}

// ============================================================
// 2-piece number-pair canonicalization: 15 pairs -> 9 canonical groups
// Under number reversal i -> 5 - i: {a, b} <-> {5-b, 5-a}
// ============================================================
constexpr int TB_NUM_PAIR_GROUPS = 9;

struct PairCanon {
    uint8_t group;   // 0..8
    bool    swapped; // if true, swap (sq_lo, sq_hi) when canonicalizing
};

// The 9 canonical pairs {a, b} with 0 <= a < b <= 5
constexpr int8_t TB_CANON_PAIRS[TB_NUM_PAIR_GROUPS][2] = {
    {0, 1}, // group 0 (dual: {4,5})
    {0, 2}, // group 1 (dual: {3,5})
    {0, 3}, // group 2 (dual: {2,5})
    {0, 4}, // group 3 (dual: {1,5})
    {0, 5}, // group 4 (self-dual)
    {1, 2}, // group 5 (dual: {3,4})
    {1, 3}, // group 6 (dual: {2,4})
    {1, 4}, // group 7 (self-dual)
    {2, 3}  // group 8 (self-dual)
};

inline PairCanon canonicalize_pair(int a, int b) {
    // Assumes 0 <= a < b <= 5
    for (int g = 0; g < TB_NUM_PAIR_GROUPS; ++g) {
        if (TB_CANON_PAIRS[g][0] == a && TB_CANON_PAIRS[g][1] == b) {
            return PairCanon{static_cast<uint8_t>(g), false};
        }
    }
    int ra = 5 - b;
    int rb = 5 - a;
    for (int g = 0; g < TB_NUM_PAIR_GROUPS; ++g) {
        if (TB_CANON_PAIRS[g][0] == ra && TB_CANON_PAIRS[g][1] == rb) {
            return PairCanon{static_cast<uint8_t>(g), true};
        }
    }
    return PairCanon{0, false};
}

inline uint8_t canon_pair_mask(int group) {
    return static_cast<uint8_t>((1u << TB_CANON_PAIRS[group][0]) |
                                (1u << TB_CANON_PAIRS[group][1]));
}

// ============================================================
// Spatial indexing for 2v1 / 1v2 (12,190 spatial triples per group)
// For 2v1: r1, r2 in [0,23] distinct; b in [1,24] distinct from r1, r2.
// For 1v2: b1, b2 in [1,24] distinct; r in [0,23] distinct from b1, b2.
// Note: 1v2(r, b1, b2) maps identically via 180-deg rotation to
//       spatial_3_index(24-b1, 24-b2, 24-r).
// ============================================================
constexpr int TB_SPATIAL_3_COUNT = 12190;

// Maps valid (r1, r2, b) with r1,r2 in [0,23], r1!=r2, b in [1,24], b!=r1, b!=r2
// to compact index in [0, 12189].
inline int tb_spatial_2v1_index(int r1, int r2, int b) {
    if (r1 == 0) {
        // r2 in [1,23], b in [1,24]\{r2} -> 23 * 23 = 529 states [0..528]
        int b_idx = (b < r2) ? (b - 1) : (b - 2);
        return (r2 - 1) * 23 + b_idx;
    }
    if (r2 == 0) {
        // r1 in [1,23], b in [1,24]\{r1} -> 23 * 23 = 529 states [529..1057]
        int b_idx = (b < r1) ? (b - 1) : (b - 2);
        return 529 + (r1 - 1) * 23 + b_idx;
    }
    // r1, r2 in [1,23], r1 != r2; b in [1,24]\{r1,r2} -> 506 * 22 = 11132 states [1058..12189]
    int r1_idx = r1 - 1;                                    // 0..22
    int r2_idx = (r2 < r1) ? (r2 - 1) : (r2 - 2);           // 0..21
    int lo = (r1 < r2) ? r1 : r2;
    int hi = (r1 < r2) ? r2 : r1;
    int b_idx = b - 1 - (b > lo ? 1 : 0) - (b > hi ? 1 : 0); // 0..21
    return 1058 + (r1_idx * 22 + r2_idx) * 22 + b_idx;
}

inline int tb_spatial_1v2_index(int r, int b1, int b2) {
    return tb_spatial_2v1_index(rotate_sq_180(b1), rotate_sq_180(b2), rotate_sq_180(r));
}

// Canonicalize (s1, s2, s3) under diagonal mirror (row,col)<->(col,row)
inline void canonicalize_diag_3(int& s1, int& s2, int& s3) {
    int m1 = mirror_sq_diag(s1);
    int m2 = mirror_sq_diag(s2);
    int m3 = mirror_sq_diag(s3);
    if (m1 < s1 || (m1 == s1 && (m2 < s2 || (m2 == s2 && m3 < s3)))) {
        s1 = m1;
        s2 = m2;
        s3 = m3;
    }
}

// ============================================================
// 3-piece number-triple canonicalization: 20 triples -> 10 canonical groups
// Under number reversal i -> 5 - i: {a, b, c} <-> {5-c, 5-b, 5-a}
// ============================================================
constexpr int TB_NUM_TRIPLE_GROUPS = 10;

struct TripleCanon {
    uint8_t group;    // 0..9
    bool    reversed; // if true, reverse (sq0, sq1, sq2) -> (sq2, sq1, sq0)
};

// The 10 canonical triples {a, b, c} with 0 <= a < b < c <= 5
constexpr int8_t TB_CANON_TRIPLES[TB_NUM_TRIPLE_GROUPS][3] = {
    {0, 1, 2}, // group 0 (dual: {3,4,5})
    {0, 1, 3}, // group 1 (dual: {2,4,5})
    {0, 1, 4}, // group 2 (dual: {1,4,5})
    {0, 1, 5}, // group 3 (dual: {0,4,5})
    {0, 2, 3}, // group 4 (dual: {2,3,5})
    {0, 2, 4}, // group 5 (dual: {1,3,5})
    {0, 2, 5}, // group 6 (dual: {0,3,5})
    {0, 3, 4}, // group 7 (dual: {1,2,5})
    {1, 2, 3}, // group 8 (dual: {2,3,4})
    {1, 2, 4}  // group 9 (dual: {1,3,4})
};

inline TripleCanon canonicalize_triple(int a, int b, int c) {
    // Assumes 0 <= a < b < c <= 5
    for (int g = 0; g < TB_NUM_TRIPLE_GROUPS; ++g) {
        if (TB_CANON_TRIPLES[g][0] == a &&
            TB_CANON_TRIPLES[g][1] == b &&
            TB_CANON_TRIPLES[g][2] == c) {
            return TripleCanon{static_cast<uint8_t>(g), false};
        }
    }
    int ra = 5 - c;
    int rb = 5 - b;
    int rc = 5 - a;
    for (int g = 0; g < TB_NUM_TRIPLE_GROUPS; ++g) {
        if (TB_CANON_TRIPLES[g][0] == ra &&
            TB_CANON_TRIPLES[g][1] == rb &&
            TB_CANON_TRIPLES[g][2] == rc) {
            return TripleCanon{static_cast<uint8_t>(g), true};
        }
    }
    return TripleCanon{0, false};
}

inline uint8_t canon_triple_mask(int group) {
    return static_cast<uint8_t>((1u << TB_CANON_TRIPLES[group][0]) |
                                (1u << TB_CANON_TRIPLES[group][1]) |
                                (1u << TB_CANON_TRIPLES[group][2]));
}

// ============================================================
// Spatial indexing for 3v1 / 1v3 (256,542 spatial quadruples per group)
// For 3v1: r1, r2, r3 in [0,23] distinct; b in [1,24] distinct from r1, r2, r3.
// For 1v3: b1, b2, b3 in [1,24] distinct; r in [0,23] distinct from b1, b2, b3.
// ============================================================
constexpr int TB_SPATIAL_3V1_COUNT = 256542;

inline int tb_spatial_3v1_index(int r1, int r2, int r3, int b) {
    if (r1 == 0) {
        // r2, r3 in [1..23] distinct, b in [1..24]\{r2,r3} -> 23*22*22 = 11132 [0..11131]
        int xi = r2 - 1;
        int yi = (r3 - 1) - (r3 > r2 ? 1 : 0);
        int bi = (b - 1) - (b > r2 ? 1 : 0) - (b > r3 ? 1 : 0);
        return (xi * 22 + yi) * 22 + bi;
    }
    if (r2 == 0) {
        // [11132..22263]
        int xi = r1 - 1;
        int yi = (r3 - 1) - (r3 > r1 ? 1 : 0);
        int bi = (b - 1) - (b > r1 ? 1 : 0) - (b > r3 ? 1 : 0);
        return 11132 + (xi * 22 + yi) * 22 + bi;
    }
    if (r3 == 0) {
        // [22264..33395]
        int xi = r1 - 1;
        int yi = (r2 - 1) - (r2 > r1 ? 1 : 0);
        int bi = (b - 1) - (b > r1 ? 1 : 0) - (b > r2 ? 1 : 0);
        return 22264 + (xi * 22 + yi) * 22 + bi;
    }
    // r1, r2, r3 in [1..23] distinct, b in [1..24]\{r1,r2,r3} -> 23*22*21*21 = 223146 [33396..256541]
    int i1 = r1 - 1;
    int i2 = (r2 - 1) - (r2 > r1 ? 1 : 0);
    int i3 = (r3 - 1) - (r3 > r1 ? 1 : 0) - (r3 > r2 ? 1 : 0);
    int bi = (b - 1) - (b > r1 ? 1 : 0) - (b > r2 ? 1 : 0) - (b > r3 ? 1 : 0);
    return 33396 + ((i1 * 22 + i2) * 21 + i3) * 21 + bi;
}

inline int tb_spatial_1v3_index(int r, int b1, int b2, int b3) {
    return tb_spatial_3v1_index(rotate_sq_180(b1), rotate_sq_180(b2),
                                rotate_sq_180(b3), rotate_sq_180(r));
}

// ============================================================
// Spatial indexing for 2v2 (257,048 spatial quadruples per (g_r, g_b))
// r1, r2 in [0,23] distinct; b1, b2 in [1,24] distinct; all 4 distinct.
// ============================================================
constexpr int TB_SPATIAL_4_COUNT = 257048;

inline int tb_spatial_2v2_index(int r1, int r2, int b1, int b2) {
    // 4 disjoint cases based on whether 0 in {r1,r2} and whether 24 in {b1,b2}
    bool r_has0  = (r1 == 0 || r2 == 0);
    bool b_has24 = (b1 == 24 || b2 == 24);

    if (r_has0 && b_has24) {
        // 4 * 23 * 22 = 2024 states [0..2023]
        int sub = (r2 == 0 ? 2 : 0) + (b2 == 24 ? 1 : 0);
        int x = (r1 == 0) ? r2 : r1; // 1..23
        int y = (b1 == 24) ? b2 : b1; // 1..23, != x
        int xi = x - 1;
        int yi = (y < x) ? (y - 1) : (y - 2);
        return sub * 506 + xi * 22 + yi;
    }
    if (r_has0 && !b_has24) {
        // 2 * 23 * 22 * 21 = 21252 states [2024..23275]
        int sub = (r2 == 0) ? 1 : 0;
        int x = (r1 == 0) ? r2 : r1; // 1..23
        int y = b1;                  // 1..23, != x
        int z = b2;                  // 1..23, != x, != y
        int xi = x - 1;
        int yi = (y < x) ? (y - 1) : (y - 2);
        int lo = (x < y) ? x : y;
        int hi = (x < y) ? y : x;
        int zi = z - 1 - (z > lo ? 1 : 0) - (z > hi ? 1 : 0);
        return 2024 + sub * 10626 + (xi * 22 + yi) * 21 + zi;
    }
    if (!r_has0 && b_has24) {
        // 2 * 23 * 22 * 21 = 21252 states [23276..44527]
        int sub = (b2 == 24) ? 1 : 0;
        int x = r1;                  // 1..23
        int y = r2;                  // 1..23, != x
        int z = (b1 == 24) ? b2 : b1; // 1..23, != x, != y
        int xi = x - 1;
        int yi = (y < x) ? (y - 1) : (y - 2);
        int lo = (x < y) ? x : y;
        int hi = (x < y) ? y : x;
        int zi = z - 1 - (z > lo ? 1 : 0) - (z > hi ? 1 : 0);
        return 23276 + sub * 10626 + (xi * 22 + yi) * 21 + zi;
    }
    // All 4 in 1..23 distinct: 23 * 22 * 21 * 20 = 212520 states [44528..257047]
    int xi = r1 - 1;
    int yi = (r2 < r1) ? (r2 - 1) : (r2 - 2);
    int a1 = (r1 < r2) ? r1 : r2;
    int a2 = (r1 < r2) ? r2 : r1;
    int zi = b1 - 1 - (b1 > a1 ? 1 : 0) - (b1 > a2 ? 1 : 0);
    int wi = b2 - 1 - (b2 > r1 ? 1 : 0) - (b2 > r2 ? 1 : 0) - (b2 > b1 ? 1 : 0);
    return 44528 + ((xi * 22 + yi) * 21 + zi) * 20 + wi;
}

inline void canonicalize_diag_4(int& s1, int& s2, int& s3, int& s4) {
    int m1 = mirror_sq_diag(s1);
    int m2 = mirror_sq_diag(s2);
    int m3 = mirror_sq_diag(s3);
    int m4 = mirror_sq_diag(s4);
    if (m1 < s1 ||
        (m1 == s1 && (m2 < s2 ||
        (m2 == s2 && (m3 < s3 ||
        (m3 == s3 && m4 < s4)))))) {
        s1 = m1;
        s2 = m2;
        s3 = m3;
        s4 = m4;
    }
}

// ============================================================
// Endpoint-preserving uint16_t quantization:
//   0      <=> exact 0.0 (mathematically proven loss)
//   65535  <=> exact 1.0 (mathematically proven win)
//   1..65534 <=> strictly in (0, 1); max error <= 1/65535 (~1.526e-5)
// ============================================================
inline uint16_t quantize_prob_u16(double p) {
    if (p <= 0.0) return 0u;
    if (p >= 1.0) return 65535u;
    long long q = std::llround(p * 65535.0);
    if (q < 1) q = 1;
    if (q > 65534) q = 65534;
    return static_cast<uint16_t>(q);
}

inline float dequantize_prob_u16(uint16_t q) {
    if (q == 0u) return 0.0f;
    if (q == 65535u) return 1.0f;
    return static_cast<float>(q) / 65535.0f;
}

// ============================================================
// Binary table file headers
// ============================================================
struct TbFileHeader {
    uint32_t magic;      // 'EWN1', 'EWN2', 'EWN4'
    uint32_t version;    // 1
    uint32_t format;     // 0=float32, 1=uint16_endpoint_preserving
    uint32_t num_groups; // 9 for 2v1/1v2, 81 for 2v2
    uint32_t states_per_group; // compressed diagonal-canonical states per group
    uint32_t reserved;
};

constexpr uint32_t TB_MAGIC_2V1 = 0x324E5745u; // "EWN2"
constexpr uint32_t TB_MAGIC_3V1 = 0x334E5745u; // "EWN3"
constexpr uint32_t TB_MAGIC_2V2 = 0x344E5745u; // "EWN4"
constexpr uint32_t TB_MAGIC_K4  = 0x344B5745u; // "EWK4"

// Unified k <= 4 endpoint-preserving uint16_t tablebase binary header (tb_k4.bin)
struct TbK4Header {
    uint32_t magic;         // TB_MAGIC_K4 ("EWK4")
    uint32_t version;       // 1
    uint32_t format;        // 1 = endpoint-preserving uint16_t
    uint32_t diag3_count;   // diagonal-canonical states per 2v1/1v2 group
    uint32_t diag3v1_count; // diagonal-canonical states per 3v1/1v3 group
    uint32_t diag2v2_count; // diagonal-canonical states per 2v2 group
    uint64_t off_2v1;       // byte offset of uint16_t[9 * diag3_count]
    uint64_t off_1v2;       // byte offset of uint16_t[9 * diag3_count]
    uint64_t off_3v1;       // byte offset of uint16_t[10 * diag3v1_count]
    uint64_t off_1v3;       // byte offset of uint16_t[10 * diag3v1_count]
    uint64_t off_2v2;       // byte offset of uint16_t[81 * diag2v2_count]
    uint64_t total_bytes;   // exact expected file size
};

// Shared canonical diagonal-mirror map builders (lexicographical square order)
inline int build_spatial_3_diag_map(std::vector<int>& full_to_diag) {
    full_to_diag.assign(TB_SPATIAL_3_COUNT, -1);
    int diag_count = 0;
    for (int r1 = 0; r1 < 24; ++r1) {
        for (int r2 = 0; r2 < 24; ++r2) {
            if (r1 == r2) continue;
            for (int b = 1; b < 25; ++b) {
                if (b == r1 || b == r2) continue;
                int full = tb_spatial_2v1_index(r1, r2, b);
                int c1 = r1, c2 = r2, c3 = b;
                canonicalize_diag_3(c1, c2, c3);
                if (tb_spatial_2v1_index(c1, c2, c3) == full) {
                    full_to_diag[full] = diag_count++;
                }
            }
        }
    }
    for (int r1 = 0; r1 < 24; ++r1) {
        for (int r2 = 0; r2 < 24; ++r2) {
            if (r1 == r2) continue;
            for (int b = 1; b < 25; ++b) {
                if (b == r1 || b == r2) continue;
                int full = tb_spatial_2v1_index(r1, r2, b);
                int c1 = r1, c2 = r2, c3 = b;
                canonicalize_diag_3(c1, c2, c3);
                full_to_diag[full] = full_to_diag[tb_spatial_2v1_index(c1, c2, c3)];
            }
        }
    }
    return diag_count;
}

inline int build_spatial_3v1_diag_map(std::vector<int>& full_to_diag) {
    full_to_diag.assign(TB_SPATIAL_3V1_COUNT, -1);
    int diag_count = 0;
    for (int r1 = 0; r1 < 24; ++r1) {
        for (int r2 = 0; r2 < 24; ++r2) {
            if (r2 == r1) continue;
            for (int r3 = 0; r3 < 24; ++r3) {
                if (r3 == r1 || r3 == r2) continue;
                for (int b = 1; b < 25; ++b) {
                    if (b == r1 || b == r2 || b == r3) continue;
                    int full = tb_spatial_3v1_index(r1, r2, r3, b);
                    int c1 = r1, c2 = r2, c3 = r3, c4 = b;
                    canonicalize_diag_4(c1, c2, c3, c4);
                    if (tb_spatial_3v1_index(c1, c2, c3, c4) == full) {
                        full_to_diag[full] = diag_count++;
                    }
                }
            }
        }
    }
    for (int r1 = 0; r1 < 24; ++r1) {
        for (int r2 = 0; r2 < 24; ++r2) {
            if (r2 == r1) continue;
            for (int r3 = 0; r3 < 24; ++r3) {
                if (r3 == r1 || r3 == r2) continue;
                for (int b = 1; b < 25; ++b) {
                    if (b == r1 || b == r2 || b == r3) continue;
                    int full = tb_spatial_3v1_index(r1, r2, r3, b);
                    int c1 = r1, c2 = r2, c3 = r3, c4 = b;
                    canonicalize_diag_4(c1, c2, c3, c4);
                    full_to_diag[full] = full_to_diag[tb_spatial_3v1_index(c1, c2, c3, c4)];
                }
            }
        }
    }
    return diag_count;
}

inline int build_spatial_4_diag_map(std::vector<int>& full_to_diag) {
    full_to_diag.assign(TB_SPATIAL_4_COUNT, -1);
    int diag_count = 0;
    for (int r1 = 0; r1 < 24; ++r1) {
        for (int r2 = 0; r2 < 24; ++r2) {
            if (r1 == r2) continue;
            for (int b1 = 1; b1 < 25; ++b1) {
                if (b1 == r1 || b1 == r2) continue;
                for (int b2 = 1; b2 < 25; ++b2) {
                    if (b2 == r1 || b2 == r2 || b2 == b1) continue;
                    int full = tb_spatial_2v2_index(r1, r2, b1, b2);
                    int c1 = r1, c2 = r2, c3 = b1, c4 = b2;
                    canonicalize_diag_4(c1, c2, c3, c4);
                    if (tb_spatial_2v2_index(c1, c2, c3, c4) == full) {
                        full_to_diag[full] = diag_count++;
                    }
                }
            }
        }
    }
    for (int r1 = 0; r1 < 24; ++r1) {
        for (int r2 = 0; r2 < 24; ++r2) {
            if (r1 == r2) continue;
            for (int b1 = 1; b1 < 25; ++b1) {
                if (b1 == r1 || b1 == r2) continue;
                for (int b2 = 1; b2 < 25; ++b2) {
                    if (b2 == r1 || b2 == r2 || b2 == b1) continue;
                    int full = tb_spatial_2v2_index(r1, r2, b1, b2);
                    int c1 = r1, c2 = r2, c3 = b1, c4 = b2;
                    canonicalize_diag_4(c1, c2, c3, c4);
                    full_to_diag[full] = full_to_diag[tb_spatial_2v2_index(c1, c2, c3, c4)];
                }
            }
        }
    }
    return diag_count;
}

} // namespace ewn
