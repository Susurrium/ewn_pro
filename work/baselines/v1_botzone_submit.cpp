// ============================================================
// Auto-generated single-file Botzone submission (EinStein C++17)
// Packed by tools/pack_botzone.py — DO NOT EDIT DIRECTLY
// ============================================================

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

// ---------- BEGIN src/core/types.h ----------
namespace ewn {

// Core strictly uses row in [0, 4] (downward), col in [0, 4] (rightward),
// and sq = row * 5 + col in [0, 24]. Never use x/y in src/core/.

constexpr int BOARD_SIZE   = 5;
constexpr int NUM_SQUARES  = 25;
constexpr int NUM_PIECES   = 12;
constexpr int PIECES_SIDE  = 6;

constexpr uint8_t RED  = 0;
constexpr uint8_t BLUE = 1;

constexpr int RED_GOAL_SQ  = 24; // row=4, col=4
constexpr int BLUE_GOAL_SQ = 0;  // row=0, col=0

// Starting squares in Botzone region order (also 180-degree symmetric):
// Red:  (0,0),(0,1),(0,2),(1,0),(1,1),(2,0) -> sq 0,1,2,5,6,10
// Blue: (4,4),(4,3),(4,2),(3,4),(3,3),(2,4) -> sq 24,23,22,19,18,14
constexpr int RED_START_SQ[6]  = {0, 1, 2, 5, 6, 10};
constexpr int BLUE_START_SQ[6] = {24, 23, 22, 19, 18, 14};

// Evaluation range isolation: non-terminal evals strictly in [EVAL_MIN, EVAL_MAX].
// Exact 0.0f / 1.0f are reserved exclusively for mathematically proven loss / win.
constexpr float EVAL_MIN = 0.001f;
constexpr float EVAL_MAX = 0.999f;

inline constexpr int sq_row(int sq) { return sq / BOARD_SIZE; }
inline constexpr int sq_col(int sq) { return sq % BOARD_SIZE; }
inline constexpr int make_sq(int row, int col) { return row * BOARD_SIZE + col; }
inline constexpr bool in_bounds(int row, int col) {
    return row >= 0 && row < BOARD_SIZE && col >= 0 && col < BOARD_SIZE;
}
inline constexpr int rotate_sq_180(int sq) { return (NUM_SQUARES - 1) - sq; }
inline constexpr int mirror_sq_diag(int sq) { return sq_col(sq) * BOARD_SIZE + sq_row(sq); }

inline constexpr uint8_t piece_side(int p) { return static_cast<uint8_t>(p / PIECES_SIDE); }
inline constexpr int piece_idx(int p) { return p % PIECES_SIDE; }       // 0..5
inline constexpr int piece_num(int p) { return (p % PIECES_SIDE) + 1; } // 1..6
inline constexpr int make_piece(uint8_t side, int idx0) {
    return static_cast<int>(side) * PIECES_SIDE + idx0;
}

struct State {
    int8_t   board[NUM_SQUARES]; // -1=empty, 0..5=Red 1..6, 6..11=Blue 1..6
    int8_t   pos[NUM_PIECES];    // square 0..24, -1=captured
    uint8_t  mask[2];            // 6-bit alive piece masks (bit i => piece i+1 alive)
    uint8_t  stm;                // side to move / roll: 0=Red, 1=Blue
    uint64_t hash;               // Zobrist hash of (piece positions, stm) ONLY (no dice)
};

struct Move {
    uint8_t piece; // 0..11
    uint8_t from;  // 0..24
    uint8_t to;    // 0..24

    constexpr bool operator==(const Move& rhs) const {
        return piece == rhs.piece && from == rhs.from && to == rhs.to;
    }
    constexpr bool operator!=(const Move& rhs) const {
        return !(*this == rhs);
    }
};

struct Undo {
    int8_t   captured;  // captured piece 0..11 (including friendly), -1 if empty
    uint64_t prev_hash;
};

struct PiecePair {
    int8_t p1; // 0..5 (within side), -1 if none
    int8_t p2; // 0..5 (within side), -1 if only one movable piece

    constexpr int count() const { return (p1 >= 0 ? 1 : 0) + (p2 >= 0 ? 1 : 0); }
};

struct DiceGroup {
    int8_t  p1;     // 0..5 (within side)
    int8_t  p2;     // 0..5 (within side), -1 if single piece
    uint8_t weight; // 1..6; sum of weights across groups equals 6
};

struct DiceGroups {
    DiceGroup groups[6];
    uint8_t   count; // 1..6
};

enum class Difficulty : int {
    EASY     = 1, // Greedy 1-ply heuristic
    MEDIUM   = 2, // Heuristic Expectiminimax depth 3
    HARD     = 3, // Deeper iterative heuristic + Star2 + 1v1 TB (NNUE slot for stage 4)
    ULTIMATE = 4  // Full iterative Expectiminimax + Star1/Star2 + TT + 1v1/2v1 TB
};

struct SearchConfig {
    int  max_depth     = 12;
    int  time_limit_ms = 850;
    bool use_nnue      = false;
    bool use_star2     = true;
    bool use_tb_1v1    = true;
    bool use_tb_2v1    = true;
    bool use_tt        = true;
};

struct SearchResult {
    Move     best_move{0, 0, 0};
    float    score           = 0.5f;
    int      completed_depth = 0;
    uint64_t nodes           = 0;
    double   elapsed_ms      = 0.0;
    bool     exact_proven    = false;
};

} // namespace ewn
// ---------- END src/core/types.h ----------

// ---------- BEGIN src/core/dice_table.h ----------
namespace ewn {

void init_dice_table();

// dice in [1, 6], mask in [1, 63]
PiecePair get_movable_pieces(uint8_t mask, int dice);

// mask in [1, 63]
const DiceGroups& get_chance_groups(uint8_t mask);

// Fraction of dice (0..1) that allow moving piece idx0 (0..5) under mask
float get_piece_coverage(uint8_t mask, int idx0);

} // namespace ewn
// ---------- END src/core/dice_table.h ----------

// ---------- BEGIN src/core/opening.h ----------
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
// ---------- END src/core/opening.h ----------

// ---------- BEGIN src/core/board.h ----------
namespace ewn {

void init_core();

void clear_state(State& st);
uint64_t compute_hash(const State& st);

// Sets up initial board using layouts (piece numbers 1..6 in start-square order)
bool setup_state(State& st, const int red_layout[6], const int blue_layout[6], uint8_t stm = RED);

// Builds State from raw board[25] (-1 empty, 0..5 Red 1..6, 6..11 Blue 1..6).
// Returns false if duplicate pieces or invalid values are found.
bool build_state_from_board(State& st, const int8_t board_25[NUM_SQUARES], uint8_t stm);

// Move generation (strictly preserves friendly self-captures)
int gen_piece_moves(const State& st, int piece, Move* out);
int gen_legal_moves(const State& st, int dice, Move out[6]);
int gen_group_moves(const State& st, const DiceGroup& grp, Move out[6]);

// Move legality validation with detailed human-readable reason on failure
bool is_legal_move(const State& st, int dice, Move m, std::string& err_reason);
bool is_legal_move_squares(const State& st, int dice, int from_sq, int to_sq,
                           Move& out_move, std::string& err_reason);

// Incremental make / unmake with O(1) Zobrist hash updates
void make_move(State& st, Move m, Undo& u);
void unmake_move(State& st, Move m, const Undo& u);

// Returns -1 (ongoing), 0 (Red wins), 1 (Blue wins)
int check_winner(const State& st);

// Exact symmetry transforms
State rotate_state_180(const State& st);
State mirror_state_diag(const State& st);

// Utility: popcount for 6-bit mask
inline int popcount6(uint8_t mask) {
    int c = 0;
    while (mask) {
        mask &= static_cast<uint8_t>(mask - 1);
        ++c;
    }
    return c;
}

} // namespace ewn
// ---------- END src/core/board.h ----------

// ---------- BEGIN src/core/tb_common.h ----------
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
constexpr uint32_t TB_MAGIC_2V2 = 0x344E5745u; // "EWN4"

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
// ---------- END src/core/tb_common.h ----------

// ---------- BEGIN src/core/tb_1v1_embed.h ----------
// Auto-generated by src/offline/endgame_solver.cpp
// Exact 1v1 deterministic win/loss table: 553 states = 553 bits (72 bytes), zero error.

namespace ewn {

constexpr uint64_t TB_1V1_BITS[TB_1V1_WORDS] = {
    0x88735d98b5dd513dULL,
    0xb987c0101f80313fULL,
    0x19fbf333fbb765d9ULL,
    0x3fb9847df88cfff1ULL,
    0xfffceffff9dfbf63ULL,
    0xe319b98421fffe77ULL,
    0xffffffffffffceffULL,
    0x75ff18c584211fffULL,
    0x000001fffffdfffeULL
};

// Query exact 1v1 outcome for stm (returns 1.0f if stm wins, 0.0f if stm loses)
inline float tb_1v1_lookup(int stm_sq, int opp_sq, uint8_t stm) {
    int r_sq = (stm == RED) ? stm_sq : rotate_sq_180(stm_sq);
    int b_sq = (stm == RED) ? opp_sq : rotate_sq_180(opp_sq);
    int idx = tb_1v1_index(r_sq, b_sq);
    return ((TB_1V1_BITS[idx >> 6] >> (idx & 63)) & 1ULL) ? 1.0f : 0.0f;
}

} // namespace ewn
// ---------- END src/core/tb_1v1_embed.h ----------

// ---------- BEGIN src/core/nn_weights_embed.h ----------
// Auto-generated by train/export_student.py
// Student NNUE int8 weights: H1=64, H2=16, act=screlu, buckets=1, params=20753, raw=42996 B, base85=53745 B

namespace ewn {

constexpr bool     NNUE_EMBED_AVAILABLE = true;
constexpr int      NNUE_EMBED_H1        = 64;
constexpr int      NNUE_EMBED_H2        = 16;
constexpr int      NNUE_EMBED_ACT       = 2;
constexpr int      NNUE_EMBED_BUCKETS   = 1;
constexpr uint32_t NNUE_EMBED_B85_LEN   = 53745u;
constexpr uint32_t NNUE_EMBED_RAW_LEN   = 42996u;

constexpr char NNUE_EMBED_B85[] =
    "78?TX!WW3#5QD>q!W`i4!!!!!!!!!!!!!!!!!!!!O#!gr'7$`>G3*U#62$a+3+&(4$3m\"Z/kB)'hVsYVnJtUgZf$Wud-l`KUWK2g"
    "ec_C\"TLugTHC<>CkORUklp=K,Z<Xjt5eHMEi,JiYDDU-.<s\"C@cpY,tTT\\OuEubKE_#O6iq/O81E?<(X?!?2Gm&.ZY4<1afB1Ts\""
    "@W^*Y%N*qZr)C]qXEqiEF'QsKoXXiX\"U,Z$\\ci<uS'BqOi&f^QHQ<n^/_VF/afR3U>Sc0T<KGuqi6LmP,ulTX5tEmm_&(]^CXqN*"
    "NJumV>oi;kFp%e)6O1OgPMatN,RhsWVmlCZbL>H0IJqJNJJQ<c5RQC-:.-*^,(05GP`GDqZJ4h,YmL1aOJrCC/#rn7`)$4gFb/@-"
    "8L=*i:`0KtFFO$D]bC9%m7uCpZ*i[P`qU-*IPqs$;gdI]%@HuNC_55XXYnTe-e%cJ1PP9Vq^TiL&uR<@;MGE9#.tp8.6\\8%#@\"r%"
    "/U$P@0OuRkE>oWP!f7=F[/&rFk3!\"0[V?I8Wcnn2W;$3KY7Si8aqW_l2DFVZk>obbcjnD]iN:fm4_+URZX!SkUu(5m49X\"ilui%]"
    "3^sfCr[\\44phq'1Q<Wu?b:3TRelr#2><jVsdFLNAJ][+7r!W]fU!4$+#iI0l+J^GF`9!sWH_R`'FmaN6c23bb2ER6aE@%284_.AJ"
    "JK'M+j7Yeu+]+C^=c%qno`h'Jn<YaeGB9'/@!L-Z!up&TPbCl3R_G.J;UG\"ojbr[g@=66W0?B,3\\<+ZgBfG!0h_QK9fF]bqc*eWP"
    "^.IWL8A'O5PJ9%8-&EO\"mU-ei[ajb(L\\JJ@SuW,UdW>1BS2&JO4D0U3'0)@<-u!i`F/Z9$9E!0q6fOIl9lji(K?'H?#_sohj8B]O"
    "`k>&)1+nAA`gF_('[ABklIQ_0HJ[dC/dB`_gaofk6Z*Z!WY?\"(,LuEFT.gR2=IuHM`.%SB).DJ_^<57je]+7@o;SNE=BEC!APLT3"
    "4uefd<SETpJ)n$s3QnWc\\pgnC(F5h98Tgmhi]Z*Veu:/Y>Y?>%<AsG-6]^(_1A]0QA?6n5A=Q.LDeo;1SIu8hFI9!cjphANAteuY"
    "/!'TeN%V:m2S#qKKZ1G[!moa^LR>J.1/!lk7?5VO\\lQg0[uu_0?N?]W-pXspKt-Y3HTN<.)hAY^M&bh?;\\%&2iM!P9X%k3*Y#dYD"
    "Xl97<k8jjfIbqUo.LlJ=S>c*><d\"a.mes(C*;6ZsNW-XN'W]_BVG4<S9gk7*i\\J8-`Yb1(C>P=:TM2.?1Ddhc*uF?(;3hhRE?mP("
    "cR[C%c1Jq53IS+jMqUZ\\3@?@;9SE'tA/4br!>`@-G;oL['b/JJb@Trt\"H]$1mFf!.GI>IMXl@hh.1Vn--eXhFj>jD&^')//6]e?-"
    "jqXRKiD$X;'.DHk4'2SD73YMeOI>Vt]8_D$e#Q>)n.'\"h,1m\\k.cBDIXXgS66R=cPp:CVj5U`Wk_'bL,?]^d:\\`eB!`06fP6\\<WC"
    "R?O+!aOs]TJ;K^R/TaTDPG(,u>GbR_Nou*Tn)(l=:B\\brOpY.ji!-I)I1725F77fZ4VOq*g[0:KE]<Xa^\"dE.Scbu3<qF?.-7s!3"
    "_<!,iEZ\"h+0BS_Xp_\\sn4knM\"7f\\ml>0A2Q./seXbiQt9Z,n*[?Nu)^JaptY*s;ne*p.X9;<@BR[*2:@WToTS+hJ$f:6I[@=odjp"
    "rVE8BL'fCIncf?kb4>th'bK\")T_]H6)rH\\Q8bV?H>p2K@?O\"sg<:Kp;qD1\\\\=8Mj?GS&BaiTYUOF7Faqou8(WK)E(!ledNgmJ!(B"
    "[]X6>6(VE^V$dYZl1SEG#6JGNlK^/60GE^XUuXSZMr'1%WRfMq>K-L>[FQE2c24b=EXOBS!u8B?SERrJbR7#@N#iHJi9&qhU@6Rm"
    ">niD1U\\k;MA*nj6eN_B&./WtP\\.1Y2!;XS4)\"<$LqO<$b(Aoc3^$B_8q$H<j-+\\FH1#1OqI44#,W;>N<;Xe^mSg-34I.m[SfBpkr"
    "V93?U`P?.?!J$C1[Gt.2?hc5t*Y?j7g]shIOQ^KioaLcmmh,+1eG-N>!V[i0:%k:e[eQEZ7J:KsE%ePCXo/C;JdguC_[LSg9(:':"
    "K!`!%%K!Tc5lCc]7.gs%J&@3`Vu;neZlXZ-K)W(A%dWDW4Sf)/8b')!fAZ>_TCun!,ih\\s+3isDaT;Gd*;%Y]!#<a(]F4B)IbM:+"
    "NuQ^?.2[CY,N4U9XS?f%TB$+^9CN;<'+]`qq'qOsB(PB'!t3l]*!CBf\\`Q>n+h@7n>P^t$GO;L/I'XS,42mp-S+ao61`fC(1&H:V"
    "5i)Nlf^CSl,O#CMU\\Yqa*;n@n_Vhm:Zc1)`T`r:SaoXiUbR-c\\B*(Kc)=lt>f+0\\4F#3J$s*o%_,P,%=g!Zo.mhj%9DX](2\"#9-G"
    "%.^pITGa0X2tTl/3VW$Rftn8+blMCf=OMch.M(qQ+PglEh2U@k,S2R7b4U,HL\"rcIC>(P\\H<>CtlKpXSE<B/b'%lU?2S?m+3n)ap"
    "_ZFUKj:*>'m1H;k!TtZMjVSm5ed36/6La.#1]I/7I'tI1d0:Pl.*Ql4/5H1JX9m=V\\I4r/rr3qpjS*>Wh5\"d9^Bok[B^*_A72aYg"
    "WPaN]2J[m^+<RC(0*?b'n,o8j3T=0fN\"+>UBCp,hM#cQ3!J&-^ps5Q09@RH<B`\\Ap3XjU@&JB0\\'D1k^[4Tu+\\dfS_NUjXKWr66f"
    "]-5u7VujQm*pMSc1G-@ODZ^NoB+&en`sW7d1ACRD,dkc;QNiZI\\a=#:Ijk\"\"1XX*+$kdq*o,:(6nHSO]5lt!/@hGr-&-_n?D^Is["
    ";$D[I!J$d`DXc]`Es[\"I$2kSK()!h8SLh2I[f<;5d9`LOM?O(hHL4o%n,eUN;=f_N2Z0BHed/;VYpoZ^mLpPYYm9t=^FtBR\"S)SD"
    "K;:aNZ3<ne<rfiG/et92h%Bj,J]:2Cpbg\\[)%$EAPPBF:]cg=adgiSlC\"YKM'FNFom41Bk#.AUSOs`@T1A,ttA/,C.hA498+qF^)"
    "3)\\K7V>YHL?J5&1K+2DgZ3.lCmK$e]')#3**uiL!l4M\"KSHL58C`92]TBB(Q6G651:Ai#`]DEW[JJ<AJ+>l\\TA%)q\"1*Fm^Pm<*E"
    "Ms-GB\\GSt+M?rV_C[WJH6OO+p$6P)fC<DD6$75p*;#W`<f*ar/RM?q8e*7Y,Ad[o#W!T+7!uH4XlK<Ka[b^Q_4:k`Oo'Yo<90ARU"
    "K`V4hfbNrYNY&,X61JKg@]Oc!_#k1od-mJ\"U[e[9][moeM+P8l[3LqE2u`$u$g*MPg#*GKf&+j_bh,S-edjG=aOct8!J#%bSB54["
    "LBL6_*t*3&JK#g2anG69==6lDJI^!0XSe1KanjIL6g8%^L&`:NL=*73YUD^IC^XFp;[?M;p(XA6/,c-I7(rU;n-50N&HQSSRMi.@"
    "ETR.(]fka)0-#$H,R,e3HMXfDXUS@&0F%\"V,L&\"N9FAQ,!J!oP?1o3:qT3S/'*CZ8\\ck7c4!4t8a<D,1;BSU4p)Xk7#lYe]2u)Jh"
    "rrXSF7ci:bWY0pfg+?&WI00FuRfAES5pKh=i\"i3'm+.@!_#YAWQk]62TXIr7%8%L5%(uim2]f42<<n,4mJl2V-j]IoGm7%Oj;-JZ"
    "\"T4/e.,U1&ncJ:RcCDruE!(@j4UhVZVC%9,=:NL.^bJ(P4nR)\"Q2/!*\"UG):_u@CBoCOfoC02bZ_&(EZ\\Hr4b7M_p%#:AaA:&jn8"
    ":$B=h6j\",0.j31`bebY4b30s/+RZ9cY9MR09+*Nr4;?!C0,B-54q5L*`RZa^B+Sr+o_fR8jS]_krZ'Q$I/l&.C^4q7jWB`p#o![,"
    "^abB:&,(_P\\+Wu<jU`F:BC%tW\"p\">Q@8aW<mgX7an-#\"j[jCD:!>Z[cA-AsY3pn<k!Wd->`Z`5A!J#.j`\".YZ0(DdlPT0f%K*k]t"
    "U`KpFa:F:9r<bITMp<Rp5m[B;+8aRag$)K2+WqC+MYr1ph[\"QIUBS!q-LP=0Zj?p3:_&R&Eq9##chGid%+d6=h#_'es6P1-5Tr<+"
    "#lh-ZGR5r#NXF,6jRQm/n&g4pAc9g/`qIRR*rXOg2qgJRp_^.A^_9ibb5WRJRe7<n//4`43VJ^Fq\"m\\G)=KfkrnY0f!J&#aj6ge#"
    "HjK6C!u!f^lR)6!YkQKdXB\\Zu&Id:u2='l%=S1>N)tF:@TFjs8+8&J5J2af@oaG65`XZ8kj#UZ]Jc14O/\"q\\8?jDhcGkscEc4Ihb"
    ";Yg?BjPMLPCc7t'T+Q/TPQLsXkT9K>('*t8dJts3=V2qZ\"$3\"_]Rh%!eW^(uV>^f*XU1-`==Ml/OVd7&C,+QCV\"d@]Xn8Y0:C=rG"
    "hZQ7>Gk7NjIU[Npi>SpWXU5#WH4M(m+=)jQ#QKV.f'-rF_#O]EgBu(Jg<;DXlKuVZ;=,,TX!O5>LC@TSi\"+<>KcE_djU3a8:BR4)"
    "'G!/E#5a;e3qQVS8Z)1l(B%_DIh)R1\\2CksV?KEM$.T@\\'F4.3^^^f;V$p0,\\d=i'+S73,p]<\\f>pntL+S89F0I)u3/fO?a]a.A<"
    "+t?Iu_?8$lQoH`3C^U^oB_PI@0`jEXob7kqH2)_KQQ+!m'*i=`+;9XpD#d`87df,]e,A\"nc4I2UAH=3cT`h\"sAI^;j9d#c5#qTle"
    "?ir=ZjmV%(>RAG'Or&6MOSgU.e-e_[f)L^ApCrH!`:H03.RUj&]c'*Nbmlg2F\"+^2I0=Ze`@P\"+9):=?^%a`#WX\\&9\"q3<U[K3*Y"
    "^)`F[\\d*p>7N)QXjU_=kBbkW!c3>Bt[h2mDRMGpScMX42`=%kOE=%a\"Q0g[7^_DOpGm[^ol3;+j@J/%H@dTHg_Z%X=L$,`8\\KaZ^"
    "BE;Di\\cdoiNWAnXp@!(MJ'9>]k4sJZDYF_@7a_8&[(0Wm&-Sa:hA\"HSBE10[qWj.3LCmAH..TJ3.-qf?M!W4a9]9[l!J\"JOV!geg"
    "\\-/W\"Gnd%<lOc8Y2>I7s\\k$r9\":F6%5j>uFVtu8Mq=$ZO3tkieRaa:tHm)$4jTdNaXUrtW\"rE(&Gks1smD*rZ#QDX)B`SYR.hOPg"
    "U_UI8IbArn\"<C#Gmh\"7O@L/G)>R;+g/c1M91@l[e#5NK=$8_tan?_?T!J%R&1AWd(+:?ucV_*f?Q7H>hHT(KhqtT.KGkc_!ruma7"
    "\"Q5sEp\\/dgQu,n\"Ae@!X#7(9Yg)=#_HQ%#>iqdfA<UHmZmJd%Y:C^e\\pOo.DN!!9E9Cp@f\"!TZ)isXg+<uFF/H5g9'9+Ms7!s[I&"
    "ap>d5h>]5'$15M'l'5TdZN,+SHP,n6a<QNS67_@<.1/$1N:]:7X99+qNZ_C8apD_Xkmb`EVZ4^I_@hM1OS8^(5\"o]HnJ=P#gCB`U"
    "b:r8sB`faYOu\"d3rr[QP!V'G3X:rl.C(BLsli3kHd2S`\"r\"/]F@NPBa'd(U$:)O=`@K)2b:`Q>3[M69(fbSl?VlJ\"<o,k1Io$At7"
    "+jKiUFQTb\"@LA+kgF4kM9FsehdK>\"M9.2[Q:!\"7J#>G;:h%#V:mrSD+cb`0[[1nl5<)M<40f>`NnA\\=[eCaK0\\OC?=+on&1!J!!E"
    "UB9O`Z/biZP5)i#K$Hn_LVL\"S3;eWj?iYB`G/YZ\"('87!Rg<F4#4#X?ZN$d+!<W]*#S\"udM!#liY9@0>Q0X;9)tACql/^7b5pH(\""
    "?fU+Aq$[[<IH1k\"%M/Yk/$K.UMY[Lo=jOtAdcu\\^qX]\"\"Ur6d.aPXE*n*d%J(A3g0inA.NA*MkKe^4AjYil0@\"fImICT\"oI\\G!`?"
    "bk^,C.gr6p7-sL$2\"F;Ep_\\Ydp%#p7q8N1Q9DRu:mOEJp>4b;rT$mXgi@MJh_XCQeIh@pii7i,6Yjp>)<JKO57/!.TG2$Zj:#J/'"
    "30ELlH_&7O%H'Dm^$sM)#5[Y^YiL'8!XZF/VrmoK[Ga(m?*]1ZUp;'>SA0[b1\\qtGp^CCK631<_'C[4'YmqlJo+32bV<*OX(\\L5P"
    ".hW4'&a]e4qRt2D)C<a2C%l>&!!SttOmuQRkjeb)l&`=qT(bXqW9d=M]F+B0QEsC'fYtN1DX0n<@eJ=8*q0oE.jJ:<B_n.e61peA"
    "1t\"$!=1aVE0W!OtqX\"Y2\\Fq?bWXt[6-jJo)C[Ae@.NCqSM[V]h^B#2mS+Da(1]@%ZT^<$:J[nJMr#$2TF9&k/,RI3FV#rm_#PA+J"
    "MN@<GVtfc6'Dm^[nc=aV4PYW-dIhPe^#^ODnc+.14mB#B8H__iVYKo`f'68bFRt1sqUJI;8`/S&'bHQUV=4HfJelfVbm'm13S2pI"
    "c87NR+UpX\\*:Ab3`UbhFA*%D90&Kao_u]u>+rY2ZHL_St\\-,D#klB<;9CDn3n:4IYoCiZjd-G*1's)<i\"ispoHhlD0]]E`/(AU>P"
    "@+EDO/+_SsMX-!%<<7ruGQ\\U,bh+ECO5*M*QNkAOQiRi<ZjUCp`ouX9[IB0W<#&9ugGOg-rdUR^#PaJGHILa`\"UD$u8CSO$M'la*"
    "`8o:\",T3r:c0)7nAG?1U>D5mXG5>%/%+W&OBE.>rF4u!^<1Aa;c/<@:lL7^,=jr1tR+n[O1f<W0Gi_Z#hYO-,;8?8t<RL(-B!B)\\"
    "\"p\"T[4UnVATE!X<'^iunIfBHGe,M6>5j4XPaTf@2#-m+nJ,ENgE7$K:\\hG0e:'-*6jT[=:4SGB3:]BL5)MjLliW)mB0CG_3VZb6B"
    "Id`@QP\">loD>/ht^Ar?I\\,YNrLt,iBZk%E\\Er,gFCAMu]!J&?IGh1[J@c;kgL];`FQOTtg;umR.54JR;MA^((kmp,k2Y6SYp]V<c"
    "QQKH>!;l5uhUOFcc6+u@0EB=c5QcuP3sc3*')M][R%:/kNr\\J;kO\\0EWYO\"bA'*1L5p%m):&eH31'5V]K)1JT;@P.FK*7eI7j.Th"
    ",P`_i)P.?F'B]5l/.O-Z!WEH-B+`/?S.?#,nFYV\\o.iZ;@0Y*r:[CCc&Hu\\=1(J++8Gr;5)sgH$jUSjUYQuY4Du``Dh\\r3qqY1)A"
    "opQR&\"9I3L'`rXd6Of_!*Wnqj>M0WC,QT&-Wrsg:K('5qf,(<uXTcWIeaZ]-RKe?W$m=*h5ferg?R$:3b4Gi-^CrEJZOsMF_Y$0]"
    "\\N3Uo63GFS@E_Ug_@ZM965AVfSGe,tC#;/Z;%7/'&J\"nm:&ErLRi'<[r9hUhG)B'%oDR_0])e-'KE`tD\"u*k@-IFt;%0]'<cNhtc"
    "2Vtm^rq#!N:&aAeQf>^G+pn/]>m+Tr8%,o3IkTJ&DZ(HqW\"73);?7a*OmhGpd1WYO*rcH`65K_NWU(#Ue(#KQM#H,)m_Te4i?pJd"
    "p\\g88.h!Et.LXGkIIdJiBp#/2%0)d<J*o\\pMYSP8p>\"Oj-9J4;8aRf(OnVi2pZ)LN\"6.uCmHQOuB&D.5*\"Q$dCtF%kCpNg/O3c]\""
    "ncGcqJe+mcWsZiC\\aebq>T5Er1(o0O1&LMZ=oYifGk_IOp&>W7:s0UW)^Cpjp]Mh+@0Eb@jqB!Pnc&W?WgI30_ueT_7KRf<]GAEn"
    "_;9]:><KAD\\cP;*GQ`*`+n,s9=of(rT*3%97F!(;J-imi#)WclRHd0?l,Q\"=&-A.)1^Z_4>7+:4<X9&ZhtTkM)&[_pSc8^@KE2<%"
    "V^#F`ec;;)+QN.sEt9oG@fIOoXmn1I\"W.7Ch\\#s?iOR&'_#a9::_%pdGH2#YBKX?h=OA-62%7n8G6V]hYl'mrM#?]%@/^Qt'cX\"S"
    "+8p6f\"MP$X\"7)EWgqlf$V$8d[&dk&QVBK.J^&F;JD\\$Ica8\\7*@JTI>6O+2)('emgG7A`:#ZC!bk5,K3$O6]_+n1'X\\JgG6%0t4l"
    "n'UP(,mJ/mp`\\c;3m%O-#0E_e2\"_q@o+1g.-ORs&Op,1uOqk>&9E<j%!:Q!_#SB9/jRd!YQentRBd'>ZdfJh9BaI);;B*+W,R4=k"
    "F:?S![/`AqW;ND<',%_OG4$pjBGYR4F(%cBPPl%1FTQiS..g\")B,!QHhZF=[Xio8nU'#]C4X2['!J%TX9DaqrRe!(.V[fO*-4.*t"
    "N\"'\"eILsC-g&5GC3T&m<8I7Br*9foM51j9Kru]ho>5aTI.hC)U^'OW).-o.FW>t^)FppDQT]s99K^nO!1YN!E;tq4,:qiauJKF=p"
    "B)b)Z:^DCJ^'5#JF7F.%p6N30qtdSI\"nn5T!WWZ&eC0:>_AUW3J`7.OnGX<c!pNtj<uQ,9'C_([0)]7tna)VSdaN(6!J%oZF6',A"
    "D?\\eeG7b);i<s2pK']Z[B/8oRCC7oqTD*II*rX\"Q'*cql4pY-M(=!0agD3I,e,kefq#fjkb94\\0`W#sh8X`3Z6iojQWW($Ir;W5T"
    "-0^%DjR90'\"T^^pE!W?;o(WmgKG?u'@f4mYq>a^pAI8DLLFV]kT9Uc)TXC+3>m\"13+UJ51+s>,9ncfIB?4i#\"703JuKDN8+D$jGJ"
    "HNTcJ@h#WoHqSha]Dh4>ZN^G\\r92JreJWQ<hum2tVq)UcC]q3RV[MT(/D)i\\-fnAZ*q?uoa:BX%V$l<2W;]p)*?.EOqtm'G*\"s.t"
    "Xq<>rFS;^6`npOu3k?+76i_N:*s\"3h?SH9k\\_X^EE7\\1sn-I5B3!O\"G1_03]mh%MdP6e0-T(ZCmrt]8Tq>(&?[KK/A71YOnC]R*q"
    "KFn_-e-9t.p.HbK4Q12q[fa#QB`cm,C+TP]S,.[k:^Ng956B[E,mlP$l4;qM'_L8tReK)A>PTBHj7\\qm/-Hn(XocVG&Jqkb*ZDoj"
    "]`9A`KCgu!B*O;<W><)PG6XcT5oK,+KE1!7b6l5tIf]S!XhKW*VA)H4/HD,&HPs2#3s5Ha8h:SsrpM'+4TlQ-8dn$44=k[]l378O"
    ":'p_-'aXL_Y7BJV:_pJ>iu,3IqsH-:jnU/2RhPkN%K2XiXV'J7(^/dbfBB75FYCi$$j0<Ge-[6@\"maA$^#6R8<r95]%D$oYfcgSL"
    "Q2u>lg'KY>o)M#XJEhEHS;)P>\"8A/(#Poh@;S?M]F0tTjq$0S,<oP;=l2I.;*TK!P0+DsiQ0%H7=m@$fq;J1iNmSmN!ItdO[,iqb"
    "f)s@l3=u>I#6rNProj_4#q^5nN='kJ^Zmj!k5(84lMBfP5SIYka3Ar#L)]V$$NL3XYm:C7`##Zi%Jml.%Zh51V>XKa9)cm=$k],J"
    "L^1=NFklmIecCa@((IYMf_dZ+HiS<@JG0ob'DM@jMtqB0oH8PY?(0aPac^ll^Ae02.LF&'GT6c\"&/1HNk7[XqOor9'H20TO5oYOT"
    "E:ft=iYW!P!bq'!KDb0TD$9rj.Hn>/TGPQ`Yl?tXS&ast3<ID+V@(Zmh1-mO*r26VM>+56C(Zs:M[PM\"o`UQX,o,t^U%uDlQPkPm"
    "+:6L=Fm+#3o?W-sq3\"tfXoMu?h#m,KW\"XOg^_QV]4p(Tgr:pO!!s8?D5oB>'mfpB;*ZEK=+9J&;OpJ5nhZEh-\"kFM&5nu]o)ZF&."
    "k8>=J=98R.)_qgDGkFf3-j)RDquoM6N@[I#&-Zr049gNOrWd<jgC:b]'c]^CN\"cXH-hR?5kPtYo%0:q+\"T.NR-8GHINR[%%B'qAI"
    "is!EdK]uhRhTjm;VqLeYU_fS%$Qthp1`IY$UZj%&''D5+^#ua<5iIXMfF#,?`KQUhhBuA%D_^K+);l4b]>!:c4:L@5Z`n3GQZ\"bH"
    "6rjg&g0U^RS&gQB^MHHpEBl3'!J$dqJ)\"WSo]cTKG5jVJ%g5oB#Ne[t!@j-4k6FoK3;X-Sc0PQZgacdq$0!B6pWmUm(u2Rh;?CJ2"
    "%bj1jk83)qLYmL98J^.0+co?)4Rh%IDp_q?](9b%S`q`]Q+(bm)1`(Q[H\\)#JH9&tU=Sn0IH\\;D+hBCg,jlX6!J%Z7%%Fj#>j>Pq"
    "^A>e&Xoh9/KBt#MAepT7<\"pbU:#mPk0Zk%]?3\"'lRiB6He(ngLiQuF`N!3W1,3jp/-5gIF<nuEpDu%`6du=)nhXH0?$K^a:H.BIb"
    "!J#s]9;<<s]T7=F#P-=)%g\\&W^Ze]%oF,3)bin>hk4#f1i32kO35U:>Dn-Gk+Sp(8J-b3I\"p&Q?W=R>'gC&f)Z3=+u_X6V?^%cm-"
    "*\"bgGXP&HHq4Iugh>q=e@J0`J\\Is5j]^IHSO7t'^]T0]Go($&>>jc\"ecis:<UU\"\\:s1q25m>PE^*r\"LdkkbC2*A$ssIfSi%!;@@j"
    "d,(TIN3+EKCq5r&,3=D#d.M)ge-ab0cN_\\m\\I'2]'c;;c)[G*tfDe&b?1u/!NURS^#1qD]/[<4h2Z)oDM#AgMQl=9NaT.%sI.r6S"
    "!J%cs`q4-/L]<\\/c2LoNZJPNk\\a&MnKqK.U,lg++AF:##kms5cK))O:jlcWS1&?)G0\",Qd<Ss>:C),)GT^\\QO1D:cF=:g,a%KNKm"
    "Hn-'('FSRXRIAEOZ1tp#f'7GQZ-^;BKcWqgAbZ?s(@nNT.MhRP3W5$A2Z$/9!J!EQeF^i.!;.B'18`5,#M3T&h>%'kn[!5q_>05W"
    "@,q-X!sk@URJ%T&lMeH?4T9XXP2.#M@cQ25Ig[A@RfL:AKa(EuioUF#TH&]bY7]mS/1QbSJ:28fo_s^1b`*eJ8*c]'jNp]K!WMKL"
    "<Sj+bE$N$L6KCJq8cYI5!J#Z(]^g3`*7k#B\\G-9uN4ToFd>KpTJV#30,OcN;+lIF5S_A_<>#h5_QJChiP6]Yt$I=psdbCMdd%:LS"
    "o)54;f+0SRYmJDJ^(D4\"TC[^(%J3p%/+&uI!!e`GB\"7$s%->OV,h]g+pCYM\"./ZEU64f7W'_FEW.f[0FQ&(nEXnnLaL@:]-a8s'N"
    "/aEE\\X[\\cprKOA^_#F*):C<o4R+=;0f+lr(L&fP[aTI25!J'\\l%G3i9H./iGlMQ8]JJ]QoiXC;>mM3=roaOgfrW^UJ<pDa\\/d*sf"
    "*#!PcWo8HAFOTIV9a\\$sLArpGq\\!!6#R^YJ#5k7h\"c-n4\\bVBgj7]GR1`>-I0\"J_<S/bl]P+\"cF_uMj_E!A)@,8?]@AdAEfKdAJ!"
    "](h6dOd0G_pZOm7B+>&\"RJWTXSJSNQmN-WV>8hA(].1YnGlEU2+72<'\"T\\YsiU^LI\"5mP7<mC77_#Cef%1-UZ$5=cm>8tEeS,#;N"
    "Z(M[BV#(&e/d15@(_h$#A-i/a>i;\\<LpkJ:&-YVu<W!Tg4<2br57.FA'Ce$GR0S6MpCMf:C=.A(Ypf>n3q?kTZPd>d66:X`THij\""
    "D(Ej-Oo!cK.E'+1g'P1X_u#GX-/gPr-/Z620DmmkrsVZ<MA8\\_rt^Y*WU9*W-BeW:E;%QAKEO(=Qjc7qShf(:$HdZS=/mn_]*%Hk"
    "Y3GYs3X#PomK<Q@0',7Of*]k;/.(Rq_RfpH^bW/@a8I.%<\"1H+)Zq,W?4^Gpp^r_Ne+ARn734EG7IEG'j/W@ddcma>%^nFm1'XW="
    "(]XHV.ie6[$4C533V`m;O,!WQch`IHK^Unh`qH5EdI>.?!'tcCjG+''9)>%JU?d_m8)oO7..a'g0&$DW.id1b0??@6BX\\`G*jnoh"
    "c2Z)oYo5k\"cP??[\\/_Rak7#W&GmXf^!UrYm8GoYSZHb2laQ%$FGKUj-0+HkKM?CN)]+hs_W>0drK*/COn;A2(CA]IXL'FRZef2I6"
    "XlHu^%R>k$0qtB3]*$La>PZ)%edN^if*MJ.FjPum<\"S[$G(M1D`TkP:/$V5n=o=TpGq(eaNY_-fehPL^a4;[1NYD1&Z2//+p\\SAJ"
    "mk&4cdG0nA'&&NJ>o$Hes7r*J')EF<K,_u>'bUuQG(>G9LA?r>U)8@u.Z2\"RN_Xa[^s;s/7C7[:blIiq,7*lS<;YG82$1\\cCa\\?J"
    "7eoXVm\\jGQR+KsZOJ`g+Gl\\W_/K8lB!$/BD>9E^mf(>U2oDhi@./M]cFSiuT)YSa,ht]F<5uE%-!Y55TM#iU@\\G`)qY8OYRMZ[-0"
    "3lrlPkPtnrPpk'!p;[ILLt$)_0Dg>MT]Y/:JHf-WQk_C[FWB!4kl:a7-h`iB63X1lP4Q?i8Cg'(Y8Y^lR/Oi%Y9G!H-P]hg`%Y]>"
    "f'npr$j2qX@e8g>L&Ta\"m-618(]n9!e8DSiOqXr=K)W]Sjp<d:fbDpWhuDjk<3]QrCAq0.Y:rfs\\UupXf`/l:DYBb\\C>?,o[K^=R"
    "+s>b7NZF8]IJj1sbL&'f>lB9u.`[M6[E9omjW=X,g\\^p-%1<\"N)%+pjL'h>br>:sem0<jt4R6B./b5q1pVi3pd-?em-a?87^&[s8"
    "S,4D\\6lX&GTEma`E:TL[l%J:@cM\"0rh>El:./G@`CZ8GZFrVD=B:Z1-c2\\mK[.,@<Ynp9uYjG;TErAS?0DV@jXMK_p!J\"PJ6fP@!"
    "B`q$\"BG[el>o8_,0c\"@AodJqj`W3X`>jDS*&GH>(m-=W=h!+Ch\"geC6G6Xifjoa_S4W0jt6QiK;FTP/8V4hE5Wr/7aC&^I,S-rik"
    "]*cn?*V=#\"6G',lapJLaXTSLeMB.H*^]4CcN!-ZUeIKb0![E?t_RLET%^5p\\L&5um4s?T(&fp]I`%AkP]C_3_&Hqkmnae0k48rdi"
    "Xp('+-huDL7q0O8e.bP+YQK'=_Y)mQ&0LHO;Zsfe6bQ\\&>lUZ/7N5JRHbkURXQGC\"63G4^T]%!eM?qEXBbJ>`8gHe\"0E2''$m(9>"
    "LBK\"7g>)N2$-F\"[A!D9H>klACU*]nkq))\"GCd08[+14<33Wd?'BF8A8D<pQk)^%h_'ET*gWq[D6l5K=&@f!'(o-U^iM%uBh9a)\\?"
    "?3B1\"aT9<ni*i9\"@IF[NC^'/3jo#`=WACX<YkuX?,U!4'GQkYQ*=WZ[a!,'l9B%)r-fak!\\FIW13q/!>`s9-iDAiP+8/Im\"MEeBB"
    "[J)TOg?Da;3rj6:&bdU[d//^$$kdb$Zh,:C\"WnBc]DIUi[rhNrP88rg0EY9PL'[QiZN>g_T0S)[T^e-Adef=7$3,i8fJ_4a)$)^<"
    "s!5c+p_\\B,eeJ]s!@b8V\\/;[h\"6#(L$g:amS2'cKU&5c'NXqC\"d1*)OEt:5:[OkbEg]/u3FUV>(K^$YUo&[4V'(Fl2fp9JF<WbQ!"
    "<rNES(EXh$nbkKOX7JOA!J'8KIdp\"]0E*$`$,F3r)QMjUBaFtb6E0SS567GLFR\\5YNZX8S7cOK<!p>Kf8EuH\\8'e[G&Z4UR#Nt4q"
    "W<-Ps-lS&YD\\1+rW>bacmO!SMR0:#:)t<\"u1%FDur99j?K(RF;9r_4f+U`N,2Z=u0V]q-*M]3rTZhcum%$KHU\\b8VhirK>nDAYX>"
    "]b-i%%b`d!\"f[=W]F93$SdH,)cP%_`MY7($X7Lbm/H$e.&0=F?.'rd@I$l?0^\\=i,)'THNA.Uj1mPfV?o^frn&dY6q6hh,MmffN["
    "60Ht3aT*uoH>K5O`#%5LqYlD9g%s+bfbUMAV>ZB+_QemlpA@8Q3tg0h,E@6ik4OlinF?B3a5#hM^BG'\"()i_@&fR,>i;;u\"Fr8I<"
    "XRp-P=P<cJBYY>X!J$%/YQDE?-lG'uN<42..6lN=q=n_%Id=::SGdQJ,6<r9DZDPkGnI1mX813Ci#\\`o$3&IZs*n)tV&'\"?h#/9l"
    "q[%F[K)folLGKSn%.aW)GlBB+h>3]o$TZ64f`'3)Af_Hg2A@)`//N>,r'6AD()9joNS-9&AbF^V,m-QC;`<,=O@f`'q@S8Bs*pgJ"
    "^cpd&[,W&ki=ON!K_PmY52Z8tMtjX91]s<JfM^Z&GU4%HE@E]5Asa;ZLs!]_X`7ta/agRSF`L\"9i1Q;_V^`nE7JaZ%<8IDebhb<Y"
    "Mb1e]l0Z86Xk3m<Vqu$[+!,%+:/jp>BN4\"#X?..n:Au3cs3WD)%-W,eM&0h.M$.YcM>Q&C$gf;e67^+?]&IfHOnebobhuXo<8&Ps"
    "oA,T2Jb<P[biP/M\":tD3gTAe\"G4c1#Ggo4>Ons[q8F1EZf=U20'<*A6M==[OgC(L7mb\\ec*TZS2p9t'QiUPDV99DZmg8)%SEq5\"g"
    "qY0O3im3l$;<_TUCCEkD<tpGhOPZ5,VT$V3[0.iB],=Tc?iEJ1V9WXu-/T4[*9\\+;IenfD;q[/r/bIU%$^liGh=F@rS)h*>R+jLY"
    "6BaId3MCcp!J&i&C%KO7()*!jaRGW)Rg>4dbM=>4Aac$=r0WB//AJ%ZBX_:[_>!a_2:g\"\\qYeeCIKW<n0FV.XKEA0]5OY^-J,Maf"
    "4p6o`PkU$^o;]_)ro9YGn+6P\\G4WoWZ1#[4L%P*K>G_!11%j5`D=UQmWXjsWj1p*Iq8$eR.Y;10A,&OqPQO!t\\hI.t>5bS3U$2T."
    "O5DcAX1CD1p:LD$Pj8o*p@WVB8)PKl=p/@9(B6H&6kL@5a9-Y'h#;OC.fCaZ!Uh`W,l,1AGej^b_reHu,Q'q5')8'si;[HmrUoso"
    "#JRJX[eV$9;ZHsmB)WhSXQIn>aR!:F!J&>X;u^80c1o;`.h^4GjnHs?%-YF37/VNYoY];E$K[`RF;$;QJFG5kgZA)<l3TZVEUYIM"
    ":++ur\":\"&3%d_XijoDCQpZpuXL%KNP%KX'@0]<NuMt;H*;\"1I]+8f4Dp\\H*ICWI&%a7t;Fo(6qog:q#*MqACTi;Y5A!Ita3C];6G"
    "9^q/A!!`,]nb\"Ka[Ilbt#QT,t[c4+O@I=0q2\\8=qIK%U<g<_Dk:$3e`:CNN\"r=::BTH`g76>b%#liYT\"ifEsPW=I&D&)Qp,[b0F&"
    "Gi>V&DuYdL46Q8#1&I:DUS-UDhY1pAin`bW](m9944Or]-(l+M!IuoXa7I+=T(%B+!U#runO7-$g\"nu]Hj==>q9Ybe,N@\\Zm^RNP"
    "`VqtR>N1\\RH4&.&OT(Ki]Cc!rKCsT+&+<75J.7Yp*k\\Bi&HmC?-/A\"g2YX[*HMuJ&^@gL`@IuSPK)`:igp\\pE)$\"4NWUIIq'a&=I"
    "1[R:G%m!2n'q.J_:'02R?4H_Lg\"lK5h[k7YE:j6^i!$G#9ou%p\\_(0ekhi?cn,D/lN8k9+ed\\)Q@eAmVI1;;6Jd7\"8oBnd`:_-8W"
    "YR\"ScGm%j0qU7V4U[\\(JdJrJL:\\jP_=pY?InbUEE'#+YeJH25GUA6GGl5<CqS&Bdtg_FWM!Iu[$ciR/9/I$LDZPo:*oE0r_![(.L"
    "#l\\N>ELD.QVs'fT2%gZY6iG12r9(f.[33$`/bB=p\">d:d`Vq?elft;d>7F*q=m6&Gc2^N\"\"PTXPBBb4++:XATZMe_IQQU;Zs7R*E"
    "A]isDTE-/>Z33,sjVB-OrX8TY1YcD%!J!cOHjF-\\QM+nB-6qd!Ba7&78aDknfa=Ga2ASO5m))U)iA;T,d.V8Pp?V+Y7N1q(?M'er"
    "(b2-]1\\r?;9$2>m>8;V\\?1IM=L]]I'g%7K/hW=YrJ.:ihFoKJ\\5o,aqiTh$l@*@p=kl&j-ncc3,AdMTPD(F?XN7C0S!J((XU'4?j"
    "$g'[sf*MGpL&c_ADs:<L3\":?W-4#:Te%*[.jYaLjE;U3mMqU*3ZN(^=63FRM;A&0]q=(#f,TE4,5kX(#TsZZpHjDUP!5hG)XlsZk"
    "8H,CeK)4-s4pW\\4g\\(XWa/A>>hYg:3FRnM`U&*OV0Cis<9fRM5I?iO;2uI@d@/#8'A+*b5>4Q43?.o=0S/GQPZ-n4H@D];F7Dh_;"
    "@faFQWT/X\"o+i>Oo(LWNXq\"J.H4+)Z[Iqugap9=WA'3a_=p[(8Doih$<:Nci1'ROm-MhK]eeIB`Yl]4erP3aj:BPSAC'DHZVAk^("
    "YhZ]Ql9$mR!J!W(`s\"X9\\+\\kN8J!kNQ382?jNJOY8//c@NJMEH^u`<4'>1A$I/mR^bRU6!3\"Hf10b'-!>OEg9C((,nc2L6=#7\"cY"
    "J0%B?oD7:Shs8qsQ2so#1B'6bkjmC$[h<W`G78!kdd-Ju3WMYYa:@hShnnU^[P'ule_IGO!OC8G]E91an,uPo1AktV-it2*!#\"#a"
    "ec-cq\\&VDjL[4+%PL1H\\\\d7+!\"VjA0\\/U%ua3Te(C^\"_]Wr`0miVV1(i=.16Eq]0'\"VCgI-<`S2nc_!%fESECj8!*ST,u2a3WWk*"
    "g\\)'^m0KR#k:ur[:rBUCA]i=KZLua'!J&]2<!t;ljU7+JRO.k+j8J''Aa%,GHk9*jC%+sgqpr4b!$XZ763QNSgCS2!cOnP*N5_@<"
    "qZ,\"E,m)f2_>6Ut6kQs+C%7HZ.MDj(hGSn'D[0,[ZN210Z3][iOqXf4<;gkLf(=:e9*TeFV^N<&`hBaF9)ZXK(&4OV!It@\\EsZb&"
    "3Y4+B4VqN-\\bi&`0%Y1[q?[*Gg\"sp6Vp'8iq&+M[$2Yn.^YX)DV?0ftY5b!_;&)gs`WI*q+n#^dHMF$\"L;s'(Ns0G-\"2uAVgZd)i"
    "IerF7]_OhmD[0qXp@2Q\",.U5Z'`5`6=8rR#3;p_d'^0Emp`&T9!J$@)%00#rWVa!q<>i:.rU1ZB8b_PZNV[lD2p7H]<guVV7H4Xt"
    "o`]($XQA`VGTT$O9B\\\\r`]*Ga2$W$8e*!,CNs)$KU\"(AN1_HMYU:+80g[>k3FpBTC9`nu2gF'H?iVnEKr51<*eH<5dqZ$1!W\"t9L"
    ",R_\"@2Y#3[!J'/%:(MF]df!J5PUF8mo(RR7K)VP!K+l3;,:e?>a/ZHJ^n5U$g&^C=C^W>K3[;BIQ/-%7HOMA)]E3[\")\"T$P()[\\`"
    "\"U=\"\"Oq)'(JR6Iq3Wp$FTEX^U/,'h;RNQ/IWW'XHAFf[-M$1O(lm!H$<R&/Ocf:<Lj9,NH!J%9G\"Uo$'mfJ:=0.3gp+T<i7%3:01"
    "0GR1rHLh.9`R$UOgo:/V-2ZO#4@-3<1FQi5s*nD.^=!/mecf87;[+<UCC&hu;&H`El56W@T_\\3]I1$8cSbSmJ]>BsSdLMELAcVZ2"
    "1F4+VRfpP??UXN$s7)3do`s1Xq[;X2*<]@2;u<@9@h@8s`rY2uOp8rc!tU4a'^UV_^\\t(ua8&:3[dsF:Qj'Q))+I/QmK&=Fs*nJS"
    "mJ0B[nFBgH^&_R1)%K.HDZ-);U)m\\]>lXd-h\\*.\"X8.';?=kQ/P7q.5WrOOFV(DFY'aEP!ZTBogqYfXRdJs+Kd0m00)[9:KYlh6t"
    "jq8sJ_%:H(Se3n<\"92s6c4[5tdcod\"WVN7s;_-_.PPK(j!TUL/-OMm6a8f'F:aZnFnbXoO3\"V0$2t8<rkNJ'MC(%T0'skIEOQU6i"
    "Q2Usmh>48PNVj^uAFhPd,/A41+8(<KTDX33gWZkM^;\"tBc3?9K!J&;Wp&QiIWVS17)]\\&5''*9><9R?#ZgAnVb0dct4fH*fDXC4C"
    "]EAE/#3puZJ.(HB+6)6*PUiL'IgEQrAaK(-bQ)&H.G!K8RhslL?-LXhZ1B^]3W\\\"X*=DTCne^a)`q_;,:<9:>AH0[RhZ9niq%9[%"
    "6OZ7@-.\\&4!J%-GJI\\pu;?MCD^DE*sN:<aU#P-Hm8H+8_MB&hkftcPI]9jrkh>W0+1DrWl',HE5)!jjGNX%*3YPnQQV\"TH9O;u%2"
    "pZ<SuG6e)lkZpLP)@;?AZN5eBWXk*Uo,#7jF8#GGZggfk\\H3QI9+tna5br#j'(l/Ph\"VR@I\"u&-eHr66M[TX]#TY2r;ZE@Ckn6Sq"
    "Ig[DOe)A47n'T#VM44,@hZLe%b\"<8)!sCF^s*q1)#P:+i.J\\!J6N7hd:E.an;>^N5cQmKG[e=M>j;-,H[ed7,W:%D?\\.X<$=oiL="
    "at,&VW!H9&lRZ?dHi$kIDZ;a2qZ0>>R0IR:=ofa6HOkH$n.`,Q9+\\!ZDC_4SH4f^-mI1>[=pRM/@JTf+<$Q/emP2TY-PWuuhsl$9"
    "/D-6J=lkuk!J&\\!o%+ommGH>E!,^4,Gemu8X9#EAln1;.7`5#+P,K9'2b<-/!)JLj;#P6&!;D?.RaY[\"Hg*[.$;[V\\$3l!u6)HRS"
    "\"sV(@AH.fM[PSHrE#M#0nS=J3!W1EgYjWKG;^%SN3WZ23!Iu^2;X#sj`#^68g\\[<65Q]rf*9HT!2'J%I=QG.Z+rUA!nF$GSb1)pU"
    "R,M3ZSa$Aa-foI2j:K<:L#aFWaSim?ouM.1Wpg2j$i'8X>/:pAgUbel.J&u2'd;,Fmc5n.OR)`FY/N,a\\`ri;=0;bPWh8b^;#Hjb"
    "aS6q3!J'PUqrjaB/emlj!=fqN2<5aaU;7!YZMC]f^`RaD,pF-?ioqS8>LWg+=R)q%!U2GfZIb$\"DtIQMK'(lal1uafl/!BA:\\L:P"
    "Z_:dsG+BcRgR+N0FnBJ;<@[=!#kfY\\QOUt9infB`^uR[-qU!%BW4;s/>K&l76Mg.)!J'2L$i^M5_@5;_Glf,b;Zk[N6KcE6cLlMB"
    "rr^9j*u.)e1$W9C45>Zg5kS+lqW=4KbOIFiZh<)^g@e>ZV#6&?\"S88Wlk[A<VUB)p#1C['bb?B`T(sl;1Dd6aKIr)q,lUdF:[ko["
    "$eriFOjF1SK!^U8I-pA=YkA)2!J%$[O96Bu`!5$($kQJ=mJj&n\\,L[r-M3#Z^Z2]D.hAQ?amX`\\?JH`1bl4RX/F-mGqYcia&bo03"
    "E:[f`JGj<[#Q:+_-jSE6&b@\"V@J(lSW23JTrrBn?nd5Mg\\/Y\"H1&H\\4n)2m:3r8pdl/IQqlJl+Fe-j>@%.:Y2!J&-3!s]qI](VHP"
    "/L?PUSbGLU!q-sOrUR&Rhr\".2BaJPIN>2d%'ZYShi9e8sU>b23gACOFV\";SAYjagsbl#<6SFcIF7D=!b$em6d#5h((l&mID^&/*B"
    "56tkO:CK.hNVFP5.J[r,M[lj2Qe[,g4PT,r8dYtJG5nnp!J&rNh<EVW!u6C*#n;^`U`_A%l>IL]0).g&_hXAtfe7%6H11O[Mp=H^"
    "J`]uI=7G#!G36*qYk_i=%dFm.QN#+edb6kI,7g+CM=]I:R@tJq>FE%XV\"J9ldL.n!8+T$dlpsMFkhmkiM#L'te(+TV`7?I<,K\"7'"
    "')s+0!J$=VkQ6hG.goY>0)!Ba(%OAtiT,P)q>rE)A#pNg<Z5Jfg#P3kU?i.E[/fY)o^JmZ0_Dd=h#/6!\\,QL@o)i;)7e(a!BF;$K"
    "eFXD)#X/;,ad:WQ\\c_R.q]e&;+6OCO<=r@D:&2,deGYO@?C@B;-.YojNp/8F!WQUM!J',&I0GN1&I9]YS.'<5J-!I)BCb7%Foc2)"
    "\"V20hrX<YhZg;r>4RX1Sh#=nokkZD+>m+7?Nr,j_eHJDT3!)VZReS95D&ATDeED?/rtB;iQ*D>08cs#)X;&>&6P^<<k61&^#9\"W9"
    "B)KsYI^$X\"(?pPOo*u?Vs8<c9!J'[qe.OV>]`bCchB_Lm>lCY5M!H#sT)_=WC]E\\8V$&F+H2LnHiU;m\\0F.dmXT,F0g_1A-a8'!L"
    "@0dANYQEtl56d)O\\d?4`dM#\\3!o-0k%BX^^56fa=$O1Fu7NGCCjTZP:`pn!+,m]5<-6\"9&lH0;4E#W%)MtXp]!J%K'E#BSu&dN<N"
    ")_@$To(B9DK$kGP,mn5]7Kr[f=9T`-H19#\\W9#*\\^('NEjT\"BA^_2Y9-1Ppb\\d=9#A,o-s*<iMM\":'AlU,$('=k(JGDNlIXYQeV6"
    "@JJa(P6E8DW<AS37d>rjN=M6aJ-c_LrMT,c1+O@i_u!T`_LR@k(BG$D@1;Vo'*\\[5%J'.gMA8W/C@.,K*5:dd\"XV^6%Hq6sQ/7r@"
    "\\GMF)8*`D<rrt@P9_E$,hY%j*fE11(G4Y.nM?UU6ipS-WdPs9%jdk8\\[ekOKn.,PM+8E&K2srU)b1AY:H5!Lsq;:m!e?Un,in%WS"
    "*<FOl!J#h)&.[Y#%103P+q>IgK*=?RI/*%D[f\"K+m-A$#k7D^QrT29,<q0N5Glp,9^A<loGRPE![/g+2,7&c3qu\\DV/-I$uF;BiG"
    "D\"q:&r%^kg#d>WHC'Dif@1.th\"V9.X.g>)O[+#]?jU'35]V-_Z:@?C+/^u6qhuEugeAp4u_[jK_AJ`)1Aam#/ljj,IHN$nh+o9J&"
    "T,\\HNWq_(\\I.24XP6NW\\!!'\\5:&XDZc4\\2#\\dp1j3t>s#+orYued]>&po>&;#!*q\\Gi/]D`Q?s:8-Oajj98fo<!,eTD#kV3QlNU:"
    "_>XZEcH^_Q_s9Vd506&%aU\"RGb*DS/3\\5RW5Q[P$bmCTUAGbd'@K*qhVu@kCH3aP%F7A29/6fX\\^^46uTF.^t//8*_\"!62(Ws7\\j"
    ";\\V:l7L$F:O\"5f'T#>RO^WY.X;>SNj$*,TlU'm@r)$DGoM].-Alia[S/Gn3<',U9LM<YKFlcS`!1+?'/&I&18:6o+k-lDIWNrQE5"
    "GQi9iZMs(jNVTS!R0Cn9;t9s>W:u)%8lQi1Kb)6?&dI+eQ62Flc4O\\#R0:S6'+\\aO3s=FC/L/=TY*n2KP5\\9%%f/19hSFXM70a56"
    "%0nifn.-rU]`O-IC%Z`g[L64Wo'VM+9@o\"\"_ApGs)#Od/!ItV'Ylbm@ZNlT^N\"&VY8ciJ0E:$sWEq1%AMTTDQgDRm=>N.:2\\)1!r"
    "/H3F%dHm1nDumu[,kSJQ_=;sm%02jmMYo(\"0*&'LXPdt^&KIng&\"n4>L&kla.Le`>@4GmF&G)\\'(A>8L48!e.pXa0cdtjt!9^0#."
    "I0>H$!J$NoXp`;NEW5SK]d&[<MZHVgAG(6d]_UmmK^[.#>S!k(%.9;Z$22Rf*Wg3haT?ns1)Q,Zd/^6ToE[VhmfUrD[f@QXf)Qrc"
    "3X[Vu8+LjO>-pKm0F<sM]F=)oEusDf2uOX-@KP3LNXJ;h3[>CCqMp^;Do=XW(BrY%a,sBQ0J'O4)@$Tn1C_/%#QGMc2uYB]9*7B^"
    "Q4<qG<;5.p-<f%!P76%imL%YN?4IJ<)'23VV$5HT2&7tGpB8DHKb!r%rQLH+([Et=Hh9T[C:\\s!kmYZh[J[T<)Bc3[)#df*80iQk"
    "5o2Ek#4-+,!mWP'Z)eoR./OARbt-?Q4XqfX\\IrE7A]4oRU\\WAaHNpc+@KO^UL(=<8]DLe+6M8h/cOAG5H2Bqq%g.1pKacKBL&Y0Q"
    "N?k5'[J_?k-;?]A^>)g+3<E_'ZMo_\"&0dA+ZMJ#TN>DU5HO7js4V(j\\)Zt$Lc17eJNr5UCDZb^l_XrZ5rrmu`=?aI*YRus\"+sp7b"
    "7Je)%*:o\\9)@!2b\"U=K%'*A8cI/TcT@fFIQ*Z\"GWV#V8):`Y`7ee#+p]E4;sG9Fj]4ojmQ>rT;95Oc>[;[;Im4:%W%![3[46Nkma"
    "&.@8'1CdS&g(L,5KG>I$^D;;@-i@?Sm/B'Ka;B-I8,C:-hk()u#6`cXD$FhW5U9(o=7EGkS-lnT''WH_UYe;MU`OpIU#D(,:YJMm"
    "f`82l2![\"\"?MkuL_X9u,8G/)eR/8c/e,A%oNm\"*@h8O.^GRR1ZS=`=@p]PjQ$PYYp0-#!!\\a;6e:$1*\\PNl0cn]hgO!J!H*B&pcK"
    "]*$1J&X1#cjTuM\"-iTq__'\"7&1B7d4>jp&W;t`i]0)&&L'c47@52OZZ0_C,>C]]8\"9FDjBC_;X9h##\\3lNa'g;#qgBi;`6Ndgl?)"
    "/e\\jRMVB7$!MPPP0F\\X)57p6X=:W.$>l'd,eapZ<2ZdG&+<-sT!J#Ln%ADGp1B5Ssh4,:cGRl2/1_0!nr!17A\\cSN2q#%HD!X_Er"
    "$24INZM1T]H!#t\".MMdt;?gq7^)f*)<tmh6h>TeFjprm=*s&&:eI)Btesk\\\"K)GWt)>U<ccb.^59aR\"8%Ki0sWt/8<-N-Fs`ZO+J"
    "SI/+4?hS1#f[<=jN3%4-*s,7FN^`-1fb;O5gFKBH,PqiK=7Rtb0a*F]!XeN)BEeKf-2ir;]_q4%/f6POYQ(Qs2'\\\\2l4VGOo)R>B"
    "mj&6!L&XaL9K13?XmQ,d<rPZ(3;f]u^a,rb1'JFQOTuX.A.St_OqerobTeb5T,9I5Z2>gN`<g8^6N%VA6d8s(nK9:D*Z1k*Zgk$H"
    "S)Q!3X\"\\bqMT:o(`>sm/q\"j+)d\\\"NNh>3KDk8N^f-Tqsf/dsK)Mu&PIaSL&?mLX+SJ$/;0e`hYc)r.;,$14NX#;THc$i9mQ$`AR2"
    "9d+_iMc2BRkR&QnDY1k#+<,$+Oq:$XITL[uEpsi0_uso6U8mqh2?BN\"!A8g;am6Y8NsIMuC$os'q)8NS!S?`1U`5XA:A<rMZ.Y'4"
    "UZ?t+JGK4p(ZPhUKc=J1)$EuXq#Q$<-,Y>s%KY&]CuuN'-c=U0k2?a4(A0BQ]e2akXn,;S`9=cBF2,,JT^S`qk.[5eWLG4:C&K\"["
    ")uEmr)8G,IU&LkhQ5&0#1(6GSDXF:MET6Td*;'@81`MkQSK-Ju7.^G.+6>?s\"o&f87e22giT>^Viq!rq`X)WHBE&/..c7c,FSM[/"
    "o=Q+=c(&8EA]]'(MYhqpl7>fFB_b10&f4[bQfN21YiVf*#Mjh$ZG`F8kL=PbRJ@mud\\]\\nC'c9p]Gac*P6Z=/C'=jL_WY+o^?[B:"
    ";?T>G>9/4U8+X(U!SF2iOS2KTT]1A.[.gBp,P14/pE3NZL]0mGK(=cs*tFDENm28_:\"V35Su7GH9`21%?Rn41C,IjY`;i\"E;<WqJ"
    "n'mO8lc;LM!J'5)ZfW__!V%`hf!7RWp\\pNYrXnT%D@9hK_t67=8bQES8ai,DV;CD\"-l2sSDu1XX1u/+\\/,Y\\Am-?q9\":\"E!Vt=O0"
    "1`k-SB)gra@K0U2an:i:W8<XR\"S.'MNk(J3A,^BG\"<Ud@q^$6@Y4iPRf@sZ]9E9YLB'*Xq/BF+KJHJXmqX)N4gUI;4Ba9:qgBmKA"
    "?lUQgL%KW2']AW=(@.mgY1H\\2*>*#63#Y$b1X9)r>kFL&jPg@?\\,(d]`9ra!@2N\\srqm,W1$sGdK\"6%J]$<MRo^C-;\\A=Ebg&-I$"
    "2&64C!#Sk8MYI6%[.jmRq[kLj>2OQ9$H3\\SL]tsD_?0;R@^ZpnU\\e9ki\"b.r4q*2?6R/#Hs*mf=$h;IF9YFHoR4pSq9),XL\"53qa"
    "!:RK#\"ns\"t#4[*)[e[$88.:/Zq#i\\GQd2JuO:#G-0(\"5uDi$@Rpr>P`48JUCaq&s3qX?__)I-P^]'077b6TOJ(>q^Kl+p!k&^f2E"
    "5Q^(BoookJLDFh:_%f_e3Xr_!e+'-8o'JU(:Am^Q3g(cQi$T\\NQIW#3n*G=.qZj8,\"QPIA0`02QMu7K+Zl7I84UrhOc/KoJ5SW8r"
    "pW^*<MKJ_4&?R/V&.%q66pHC4-MG>%\"W,H7g$ub^K*4%5!J\"c[BZc80Dqm?>K)jR]@B:1B(D\\8$Y7`eU1+&mm`s2Fs](>gh1]E4u"
    ">ps7`ZPK\"jOQe_0O6S0.S,qdPN:`tZA.+e9TDA!cTGo^)W<[,PSa4`5IifmIWRN7f65U\"J?G:4VH3l8%&gk`Od2;t8PR1t>g*q+8"
    "Z3JJJk(MbBbjE7C3XbsE&c/R?!J%977kj39P9TIgF^tRWb4V&.8+._lRKN$^na&URi=AlT8,j2,cd9=A?P>?sD\"e_c-S`IK.Io>/"
    "JN=&G)[E\\V5l?0NXq-gOaqU%b5/,K3^T!5.\\IG5&67AbRO>g=B1)@DC;:E)3iX[(?!AC>F[^qb'%Ob4=Sapb)26j4BA.bLAmN)CZ"
    "VaaPcht,t8`RY1WD@Ac1;[Db\"E=eu0.I@?B_r/Bs:_7@E[f>7_aVa.K2!PJ_GTSXG!W[B:.fecC+qaMh>UmWY\"huQ:\\Ak]O(C2_d"
    "5m'g)N<9BsOUOAn<9@!IHOcJM66Z6onBDC?YU#ha62SX`mBY\\8[gP8!HP\\Bk)$_bh'(IQ_bSM2p]AlWZ=3eD9`\\/LmJFI\"B\"lZHl"
    "r;W)e>jqCgh[Sc:GOqF3-6Ip[@0We08b.`:iV@OHK&rgsV+)7:T<Vh`_>oep)&hqNqY/;:>3Gl%/(J(GOVV[B!Smf3!J'M39[Ot("
    "klFcrX0mlp\\f9Q3l4G0K5p-I4?O<^nrqTgiD>TP`QJqN:ob.Pm44l=qA*jdD6O?0\\_\"B)bE>1tT(B3t6O;aQ\"]Ea<*cN>s5kS.8A"
    "K'*bS\"$8OdQ,dqEPR%@#eelX;3tr6oAdH3iFj.hs>R7D+!J#V5[.Ld)gr_o9Q2fD>E!cX9?P?EC//US0jU+BTlNdNAkPm@?.fLh1"
    "'G9+INW+@t(]l#b5ld>gP5ua#2>LYb=;!1b*=66\\(^YEali1W,_$>o.=5/lD71l+;OQV`=rV'n#70GC$&Il5X;?&HB-3^pi.1Uq8"
    "M>N;5$2YtUb68m`WnToOH2kD^R+g$R.5\"d0`Ze3t]L,<en+23FPkW?)U'[P*=9nkU@eD5#S6d'0B)V0o!X\\MfHPh\\D+tfJn70=PF"
    "ZmS38;$$\\?cmls`Z)b5DfAj59L$t'`.-)TTZOJtS#:tQBJe=XR#n]W1):aTgeda;T:&\\c<;ZHamAgYA-<W34*g>-2p]b_h!58#[("
    "FYaO!Q2B<%B(rq?k7XQqB_=`)S,F8`LIW-]=U;)V/-4c$Ca^S/dhh<ZTEGl6V]\"4`k5V%YH6_Vo!J\"tj?3Ug!;X\\!CWU-DSIKo/u"
    "*?s5D:Be?IGRI@P$J]YLkQJgVa7P\\rg$?*?o,,d_Nr#UD,0X[>p])uIh@)R6fa76Ed/I2%C@O+RT(A`ZU<M*W`tn@K0CLmpXQTEn"
    "C&dH+/Fri=*X?-Tp@Q9.8.u490E;CNDY\\b]3;jm%PN!NCfG8rDp<?\\3mf4j7oG2KHfHn;dX8+FcAGOI*nFas,ZJ^ZB!J&Dh3:.Iu"
    "mfjC2.#Cmkb9nP@;]&=Lg0Hf32Z+.\"9'g6aqsdDh.-gmK67!<V<V8E[DrF)m5RFst1&j6SQSf9b-i];;CcHVL(^WMC8,A&^1^Imo"
    "r!!+MB@bs+ZDSo=m1o!j2_j=r*@\\+u\"pkYYMYpQFh%p;'))Q=LLP5[$,a.:L=o,o>2:URWX\"2-u1FA\\9gHt3$EVb6$Y4EtHFUkJ`"
    "Rg8tCh\"uH^4_idH+9\\?.EX&f<bRG9`+\"BYe`raTs:+%sr@0\"Fc;\\0lsj1\\k3%,/Etm,H8L4Q]0'U'buV`?YO!b9dT\"pC*nuRhJO="
    "\\I&KYhY'DL6MOsa7Zkn+hthU\">?li8Uc+2<+rVNnlccX3rW+0K:^k9(Kb3/L_$%;I^'k2dBE3noLBFdj8+KRS[L3$]W#'4P<XM5,"
    "C_iobo)J(o9g?l7f+PJ2=SQ\\El2(Z*e10J4?MG<A$n>p>D[ON-6kME?'CV7\\AFKPJhW(0uK+(?N?N@!td04Y&\"^hCcD'^/53\\A>@"
    "D\\$RU'`Oh3V?Yd0Or_FPUAgTgKG9%T,6%]Y\\eOoMS+Tk^QTQWIhAb;]QOq1L&.bTgC]jG6q)8s,;Z]qn+T=J2>7HWCW%NPp?NRqP"
    "D]*jK]FP?-N>=b=kQAR\"2AdQM!;J8N\\J2LST+h<V&c3IF9?47`PQ^d`\\d`ZZ():!ESb*fL((!=l>O?50NTTs!U)$>UmcY/ZkhdL\""
    "0``\"$#3p:0YPNtUP4BIsq@^+K$iPnL'Dhb-ldCIS6cgN,\\-5P7`Qj>3bQA+Pc4q&`DBnr<+SrSimbeH8..KV)P2>R8!J$s:U@-8B"
    "R0$LdUT,'r:CL5/:CdmVBgsQBMZe_B]^+#7jS\\rTp?_>]W#a.J^>,Xl)sPs,Wrih7)[]%.`>Kg-F8SrLF!-)DB`@N'm/IY0V\\OO9"
    "#8C*;IbFBC&BVf^lOpT'?QsIu9c)*rT)TH;-guQQlhM>$g+T<$.BXol!IupMmeF'b2Uk@_r#I-spE6dR,<.OQ\"9N4,iV[cuOW5YP"
    "'C>U4+nm_UQs3YfFpas#?ipT&N#snQ<>GiOQ2Pk1p)Fb@:]1h-faJ?4!J#\"r:]JKs*qAnUmH^GBbQU96lPeUb^(kH\"TF,`@8eZ%_"
    "^&S'YXS!q7!:dPn]pN.9j8aQ=$#&^dO!HLqn1O>=,8]251]Pg8#mJR0U*TLLZN?\\/ckDW[.KIg19GK#b&,G;fBM#Za3Z3k`p^S5U"
    "ed`*O*<WVJB/,\\oh>WQBg[qEXL(32q4#@04eH#7_B+gUW%MtT_66-KmpE:md`uFepXmb?Rk8=I,`tnc,D]*ZH*<R3K9\\g;q6iRPQ"
    "_qg7cB/A&5:Bj2H,ge94/.Hk/(tD\"i<l9\\4)a,@>a]^+=%3<Y5p8l:,VB:*DcKjrF[J/92s*rH&B(Fj*^YjghJC#H5ANTWfQm?09"
    "Np8:R,K<=/nLA`DH4_Uoe(^3#I_+JY>q?[To*t=<&,1VU&%aFR4VIe7)Y7b)U\\i1;JaWiu7gg,1f_mh7'ciO\"Sg8Unh;pru/`cX\""
    "TuPUBpX+s)H-pCB@EDV\"IhI^U\\^Z6-PgI5Fkf$n$'H7tPnf<&.`me8snDqp<;WXP=IQ6?nNZQ1N\\`G'\\JcSqK2?$T\"aO?Iss*n&A"
    "=7]OO.gHk6U&Y4E]*R-Zg%)Zr]-!IC29S/cfB@=Ko#[g/^XE'(qpn4M%*h*]Ij3>B$0i6Hntl12\"7gC5C(-3NWTPk1YS_WpMr_^L"
    "aj'ArKWkM**XfaR(83o/!X@'Rops_1(;P5'BFjA?iT&quD#)s-Nt92D.1@OFE\"KR?2[b!TSdqUT!t?O`M$YCNV&:?Z8YYPRl0AA#"
    "^\\da0\"Rc<a8d*TFd-l5lg*[436MuA_be&?WFVNU<1(Ce^WWLr/CcL_SJEpk>](P(ki2@t$#7SZXR*i8JYSJ,l^@&faT])=KYn_-s"
    "HN65;Aapocjo<+'f*d6FP8+c-@0s+gQnl5cY8Ni\\6Q.4:UD,6a$\\/]h=mqT9#P_7.YPoC1<<=N,+U?0P!\\C\\Zg(/`AXj[6!#oS4\""
    "irIj>XUi\\8`(%9.',cf$UFNeP-*cV-NWp@:1@d=MMBS!+;u)45%gqY;+tC51n-P$l/g6PliY!d1lkd5NMB@i[*=765s*lF9^^;YJ"
    "^B`k46j39*4pmqKi$<X%j\"l8b\"VbDP//.L[D\\qm#ef<ZVa>,j!4TP(/-S]ZF%0R7E)^<iBT0\"mn!g7<fkq#4<#p[FW#7)@5i;FVt"
    "r#$pu+WdmD6j>L[Kb`OR-S/1g`;G&*s#EBZ*WGp<JFt(GmKP<f1]%3')[j.AHh$bIk:O[Vp'_9/Np,,]l_Ml+/_@`^S_bL*:sA>I"
    "p`b:kS*E?^<hmV_-M(4?bRKueK]fSC?5IDee)*<c-Fn:D\"0_,AJIAdJWgZNqrVG%F/XnN^IG?.WgD0\\qi9V<`M\"q>s-kjoBAd<,o"
    "2u:4J%0Z5-5m.4=V@S[CO9-jQ<AFd]:(q@80(Se$/@C$)U%hqOSASDENQqM;q&gFN*sj7uR$-YQ9_'A-;%$V&aQtO?<>%4t^[?`X"
    "e[tf#Z(kPN#R]qiU78b*Q2MX(e;n>8?Oq_l#8D4n7I2K?9_GRV<\"7t(F9%gMCCOGFpBf7Y=pB'@Q3g(EC_DFCZOe)[&<\\dU7J[%8"
    "9_u1!WVFs1rrAnnDYY.1!@+3?blFKcKp]7q$OtGhg^>V\"!s+DC2_DH2DYmDt3o(nnA%/rK*=A>M`7V=%r>@4$3:FO:(?qOr&M'Uc"
    "^[.m-chj7F)ZgNSEW7EqJI$T*T*E+T7NLq#Ae2co7g?%F8Ie)qD7em/49GV7-MjeK&dA'k]_`Q7`Wrs24WE&X-k\"8`\"Pdp5q@8Dg"
    "1Bt2iR0j5e0Ja\",f+T>,U(=g;Uta`#\\-@<YbP(0'!u8WkL(!\\D'*34e?5\"%P('[h^C(+5.;@Dp`,o:(u+X9qGEWecigM^%6D^D+-"
    "&g@:)?J^)K=TOZG0IGE:1+jRNcm.:!L(4\"`%jq,L=\"Ogh\\1HCq<=QT)9IkAmM$3YM;_'Tq\\kPWV7?LBo\\hFR/QoT'V2Ztf>jT:JS"
    "^GY[aRMl/n%i2h_OY7F*F\"=#\"aof`5^+;FNG/pK\\.hO[rOp]YWXpci=_@:\\o`X8F[M\\d$2^EJXAeER'bC>W5#/+m?;D$==g`p[%D"
    "[O'H-RK(%V%EQ78XUh]DgC)-kO98),4>Vrk'^CSVB)o%/riEL.#RX90i7<nlfFd?^JD!NqN:!2DF<06P+;2?o#lLP>&,nX!QjFE?"
    "E=J\\NTa[\"kV$4p)\\dW$5q\\?ab<W\\<d/1nL>,5'uJNKug6fEGaOGR\"en8,I3E!&NjA0+&T0q7O]pmgaRN9+/8rncti?\"Z%LtRcm*I"
    "M??`AQ3?^WWX:9H'%iEQ.LqgF!J##.'C7O\\,9-an&KG6dh?@j9!!t\"Uo_72MgC)NY?k#4;3>5*T/JPbYP7i!l+Ucs1=cq,EQNG_i"
    "o8nk8oELuU$OR0m;$r$H]0*G'`r[=6!Iu)\"2\\$Q82%I(m*!J>$i'jC*6foBTm\\CKco]_nS`=,$<PN;KTg`d1Kr/m,Q#Q2XMPX!S4"
    "\"T((sPT0#'T,I_1_[MM(^BYUZZ3\\,u0-:T0<YBEoGO?,&%K4*URfgD#jp#b=<#]cV$4+`Ue.e_MkR!so9ddXY64a4d`9>KCC^j&E"
    "]a+NCQOGkCj!(Ac>4Ea4If]fN!J')'7gSqpXS/7ll4gW]-OhNi.Jjhk)=?,XLCAPtCFcjho`mbK#8Ddn\"UNEB+UH[!>88.n,Rk7D"
    "D\"atj/,S]?7j\\<1r=ePleEClM9GYe/,NEqUYT)pE>m/OTKGS%d-3+!pll)o-_?2_%jUf0\"E=ljKMVV+Uh@d9g?Ne(/HNt\\B1&USQ"
    "iYDkkV\\/GpY5>+)UD),=hZD\\1<Y+m:_sR]T?J8BZ.2)`4*sXJ2o,T@i(_?fM]+WaHiscV+G.W>,B(QAK-16Ts;@)\"]jns8N*!K4M"
    "i?T9C,78_lTBS+$58WMdnGop$!=ta_TdcN%X6p,okTocaH6('$L]K79]CZ1=fG&9Ug>qtqMuq?0Gp_GG58N]%rZAEfg&C('*uZmH"
    "]F\"[iVZie,4qdSj0G0rQD$be?`sLK,5hYc1$3HX/q;ZK#)$j@=%0Dd[;[3^F%i\\USWX0[0jmcqpU'eO<4p:9UjU8Wc2'jjG*>5.I"
    "h&`<UnJKmSM?Fgu5kqnock%';HiMRs2>Vk4d2/eTH4G*>!WP4[Zj$d-Yn-X7nH]SZnchl@+<%Him16]CU[K9Ync\":V$NT\\o@L)\\D"
    "h\\6CupC7<@iYf;l,RcLInKW2Y%M@+LD!_=!mL;Sk^BM%L$k4$A3?#?hp%-l.`t^o0!J'5*@0U`J)>4(4\";I@<is9YbT_GMq,:G>H"
    "8.YhjlmIr1Z3RZ\"n0E5\\IKN!V,Qp4W-4PV;C^c`h6J1!Q'E:*:*t=(t)'\"XB2WW!V>8&+B`uX1+-O\\N7fdI./iYmg/?fm#F5Q-HG"
    "-4gLgL(&Rj@jGsOL#0T/KFIGB_i0K;*t88Lg@3<8b8'U6\\bk,s'D9-?Xo9(3fakJos*qQsD5-7PBa@B8i:kChh\"#1JS.Ap<\\G@\"R"
    "OO3V_+7ikN:;/mH9,r6>\"H/!\"\\H7!Q,9$.Eh#$C0IN+j@SdVIb./eTVF9'G_U'[S%\\-&>[60mV!9[ijc!J&J_U)sBsY6J)*WV-cD"
    "7/261!=)?S1^KK-@194,e/L>DU%CJVB&?q[$*GBZd3\\D5>Qk*'s*s;H7i6sGQOu2n0+&XBTFgqhXsf5(rtQg\\a!cZV0cj'O+W(Y>"
    "VBc*H3%XsQXTeth+X`Z^<sGQ.T-c2kh(oB#;25e?eSl]2+!-[.,nDa71]\\uu?Q>(E+uS'l-jB#6h*Q\\%pb&XEF7H$bjuFKo2%C`6"
    "d2#7B/dI=VfjTa[Zl&?04;n0K8b]t9#r/UBPq]cB)b@sMn-pHW0b)V!BcBYu3ZS/\"n07YcAd.BNIkE\\e)$cH#K.B+_Cb@!p?]mnY"
    "-miTfj7rB?$ji*g!;Qm;C`UC;2'>I&GoNF^Ji2BO&NNm;<t+cQ*`N'QB-U4TD#<i-((1TSk9\\Om//OVXVtNVXZ2)';b6.;(?Ra\"]"
    "AeL=)Tb$&!WY!>JG7^e72A*G'!ub;*49>J3TFRFmSI\"6a?kZH'BGn;5qol,R!\"iWA[G@eE7gqK@<UnK,JHc5$L%%5I@gSqA\\K;mG"
    "2]!cUf,.a$(.*>okU8t'cNiq6a7CAC=r5Ho61#T&*6LT.a6RXLTYWA;7h@E<`28:Na:,rM3[G4$(&`C/p`\"/2TGWX`'`/h;`siIV"
    "BF;cco*ERnX9FLE\\%MXD6`H:A//>5DNX0(dUA.mmh$4JSPR5RF$3q<p;:3qk'.9th*S;\\KYLYhqs*q-\\bk,!(H2EX\"8M*1=a4K:Q"
    "p!&p^KDY950)*Z?<tWL@PLL].K_Gfo!Iuorf'o'^i>SQOo+g'Pn+0]uZj6p9'FTX&<WCA/;ZVdCW*'Vk8\",;49$F<sL't?FoC(et"
    "H2gV$W9fh_SbFhoXmEI`rWHdir=#/<=l\";fJ^W!Vs%ELLDS]`^bQZl)Y4$$8Z1BFiC;1P+OWhsCW^VQmh:3b9_u,30b3m=2[.st9"
    "L#<FKOlkgF2@`@BHKS>^!J%6r/1i]]\\C%Z2JFZ5H0`a<W8n;Q9hDU<A4Vts(/HL5&%,:>'%L7[Tk3lBs,qVgZ3<)e\\+89*h-QgbN"
    "g[oQO\":6@iHia>!NWoFOM%',4fFtCjN4469@c#h&[FFFA%FC@Zma-;$WQ&HiliX9i!V>OqKTWDbp@Tm<&eFBROR0i]9HcA)ZM4<d"
    "JB*BgEMCQ.L^jX\\'9hSlWs/,+Z]pph!2FWC.i[\"-f)PIEVXC\"7pC<&N\"U[:2Rh,UNa:47R-P(R]T,0!P,T.g`]cAg5'rc!M7,67M"
    "Y5Et[No_/N1BBcD>4%dfHmd)F55i[U;NtiG8K/HSJe.qF[/7#a]1=RFDW$uFOQ9p_H^Tp#Gn%RoI(B.gMA\"n[N7CrXS(!W4k9H6O"
    "Ba%HG2s\\']Eq3H`Rf5_hc3X\"+&IS(IP:*:@XVn)TZQ\"E9$5c/:Q^Q7sd-(L\\[b_]'Dt7JjGNkCaM[;K)><HR+r=*fU+14+(h&2\"T"
    "g&82UjR])Fg0LE=X;d2i6Q,q.G.13@e,.DhWoNXciu%\\-r;$-bFTO<,ZmN+9Dt_6c)&TFsn,hBC(D$l^,Ro#*+T_]Kf1G3Ocjf@U"
    "is]r(iZX6gqYXpq`;j9#3>Hl:](;i`[eSJh]anNI(gBB6M(4W'nFp6UM&ud!bPd^jDtjk:6ofnb>b0.;1E'.!aqKp6Rf@*:\\E</\\"
    "hCDP1Es;S3Ri3CY&MM?63rOUihYRsYg)C!@=:+'cV#'VU<sT*J<WLBpG6g\"Wf*_!p'eS\\T[LY=rMrBbcK<g.0$fB/I3n2-SP/FgU"
    ".fi<F&+b&cadC@!Qhk(mck)MkGjk.!N#eQ!g@/11%EUOOFKu$%J.I4nhNU&8kO;Lb)4b..@B-jCmN?$13X;Da9C`+6Tad.O^'SQq"
    "Xo\"Tqq#o^`Z3LD\\Rh:S2O:V(96nK/TPS7'dS`iM4I*+qQ?Mdkj`KmS=C:lVL,OFjpBbE$\"]S>DaY5\"akmL\".+Wptt-V%r\"ol/+LY"
    ":8hJFQC)kI>RG0;k`mG.%.>nT++UWnOUI$Jr#*BQ^])C^.IVV_&JY->RfQ)$-4H@=]*a?0SI:,C)\\9.29-.Xnp(iJiIZJ4HMsAuR"
    "AcR#ZGk/$$=S96)1\\QFPjVsctI0Bi-!J$(SE\"eEB-k7ruN;7,LLG[HLSFR?N;U*r1IBLX!*t*&t#0]7D!#bJ>e^o^3B'Bp71bdE,"
    "2=un=-h=heJHD;g5kmqZh$=nqncpW[\"rV1\\4;(=%TFd7sM%$Eh0#`8:?2\"AMY5N\\NbPTWI`pId8O9Ug*pG-+\\\\dbS*6Ha+Aa:\\1P"
    "3WdP&3r3:_+%,ViN<p'k0aWpGZKEt?2?=B_^ZiE=PS1D:Nr5@'?iWb)8K(_Xl2![bAe;3XRg:T18dEuOD%UCPJG\\d>(-R6c_&e^%"
    "Jem85n,pT2]ch[bXT+jW&e'!aA-j\"PR.@Tk!>ujf;.b+ZROCZBFS*L$QPFcC[/</Y(%`sW83DLaEQofiPkr]7.4jua0)mck=6%d\""
    "Rkg]tSHbrYeIo+aIj(R!'_0L7>np$o5SF*HL<_7BkmmfFnI+Y\"7gq]CDA@]pdh]kRFWs'Y[3V[O$Jg&i2rBu/?L[mYjTRBRL[Qu8"
    "?m&b_YQ\"@M40s\\kaVc*,S.;^aM#DVUks+>$.,Y0qQ1]b)_5cQ#JIDGN`P3Q3d0_B.5,aG3-g\"/2PU%V/h\\5Jhn+>KDmJND!3<[kE"
    "r!][4Ka]@@_%)Up3u#ZcD'E:6:(;:OX\"!TA[,j61Jsn+p^AQ=<eG?qmP5>V99eNCOOpAM=P)NQf<>j6oJdn^HVu@=g3Be2C%cCXk"
    "JbqRgiWh\"?^C5DRA]P8j'+\"R:!J\"/h9(9h/3\"W_N(E>1;L]*8Na9OpXn+D/:4U7k>Y6Z?c>RqA<PnH:9Hk&dj,n*3LU6=aDTC\\*^"
    "h4fu:2>T!%gAk:8*X6f\\6R9SR?Nck_!J'o.dLo7`WXI5TT(g;.E&1nd1%]AMs1X3fl1Pl\"!X[QX'\\s98]Gu_1(S,<J=TCet>q5ao"
    "m.t9-K+X@,\\dso\\%fVLcZjV2^A-iu(+\"@I*fG4B-1A#i%Fp83ekQKl;g%2;N@3#RQkOr9k'*QALiX'uQhc0R[RMW!tf=84ciYW=;"
    "(^;D`-h4546W>2\\GMhrjMu-HD!Iu6bd0\"7YPM^utR3/XX1(EC%J-+=4r32J83s.H3ffa0jr<(;^;@9/uU_&sMMZl96TI!kd$OgY#"
    "/d,Y4],j$8XrSDN](n/[;!eqqAHN%u2Vso9+;u:5S4CX(h^AI&4neo*3?r2:jSr`bm-j-,MAg3`nD'GcN;N5<1'^kKR/ui_a5I%0"
    "G<'\"iV@--lMZFq']e`7g,N'n6POR<jbO[!(VSEZ9j:23@/dXfSPp$eMH5rCQM&bpu71,%[R)B[8IGjjem+L\\3!s,I^*VFs7$4R[W"
    "ZV+^8\\J!X(e\\g*6SK>*Edf./ap%e@WDILKI^'QOs`uPoX,ngpb)uL!+=Q@X6Z4sAXmD;-RK`aFBb;9>SS.gbrmNl9mHhJU_'Fi@r"
    "W=ArZjpL8_k8MkS',b-Gf,*QX'bTg=Lsf2uRe\"+[-.B=,D>sY\"ORY9q*sqHI'154qW=_AXS^KH/)&DWI&HSR&!rMZaAPJf_5Rq-!"
    "bT7;Y9bftk\"9JYp!p8AC%MlE#A+7:kVYU/uPV-5aQ3\\0ORL;A.\\cV+pLCnb6apeB%[0Wrl$7Y<O?P=M%$1sShC^Xbe=:?hXQ1DDb"
    "\\J^2'GlBuK\\I;*sp^kXah,75ZAf7-.jh:q)TGbEOFTo>VC[_&o4#t%%7e$fVO:L%@c]n7trre)=HeK;2Agk4`^]EQI[/;`geOsO)"
    "OpbenAjqV40D/@jE?X-9@0K09LAX(IT,c2i70Rhcb0';>Ig6f98d\"ADiW=A?\\a5:KhuNQIFq2R`.1Ma\\;G7Mqi#rs'OhUim4Sh#G"
    "QNt801?icL#!.LcT#sb(#m`6h:7PVHR0*NR4kFjA1F`OQ=oMi>.fTD@2#3LHao0F]^Na?T?DdaPqu38gqu;'2N:@&.@3W]8fFV(t"
    "Y03O)0aJ*kD;84<Q3pd]9Uc[[QMURWIgu_eUBHe]4[bq(<uIG,6M\"PmN<?$T'aU]?CusF7$e?`iaghu1!J\"JK[O5DE70UKh(uN(I"
    "dKND;+U-Nand0Bi2_[eg1C<M.6Jam`H.*URhP!48RMXE3c2d>\"6omg]fb6sOAdadi=sOjii</`Hm.Zn7_[9fIb60TsK`XF<M\\@rY"
    "P?jme1asLnbP`/:N#?:2<Va/sGkm?dM)/B\"P.,#fQm!=P\"=,Jfh\"dDl#3Ym<ZRkPT?Ocll<u65aFA,XAJb]:8edXuC7ihVZ[Ki,t"
    "1C(SeWr?`5F#L3?=:aie!YWHOjr$,aqZV<,[0OqAq%@04)\"dh.0a_b%q@.oZU/;j2j!K]sL%Z`@p(eGAI/gYC\\+Nr%7iYXigV7MB"
    "<s&j:F;f#iEW69tmGKAfa=9$^I.sl[Po\"QC!'AX>@g2[&pCbn<i^<`qDZJ5Z\\,=nYm0+R'?nbJ$^)=l-SHlFj!u9ep`rs`W:(Ha\\"
    "&cP])G5#;+&dQ/VQOM[678kE9S06_aNVH>!`=6nh\"Te2mg[=Il9Gkh\"XOY0>\"q2OM9]\"gtfE2K5mFCOfF<#t93ou\\B&.[_'QSGZB"
    "de8\\i&ai=CmQUZ#kS0'PYRAhS!q@f*AMRO7f*A.T)9Laib5\\dD'@iAi\\,IfDEiE(!aT1>\\2].JR=9B5hoh)gV2CAtEeFHjX<XSs("
    "'a]<f?g#qq7LCd,q3hE,ii1f2Go<sL0F6@p`S3$3C_I2^%K?XWdL<h-dGJ+6hA6no9#,U-Id$f]\"+1IY)u.)/F8)^$%QYXT,O4U'"
    "9t__F[0.3:H14)-M$4aiMVMXerpV'D!J&5g)YAa4E]O]e*@ftK;>'&q\\IQdXXU0\"PFQ.0%?i&aF>ZrrD;5I4cai-p7BF4(M^ta%\\"
    "1^ptRQg.5S_Z\"#lqXaF;EVA<>oD(U4\"QK5e+3>c5psR/B7OQ8#5YKQHj!#qf@S1&_%K>o_7H=4p-OL:DX\"O[kjVKo4;_GorFjUm2"
    "nM?6>nfH!1[Z!HF;TF\\-/GCP1mGJWAOmmbjrl4XHT.9%H6-qu[/#0I-J01[4h=]&9iZRgnAt1)t8C!Wj)`pY5e%$aNal?7a63I=>"
    "7K`%BZN^(;QisXiFq=N?Ig9a.gRnKKYddU.CZK?3HeLU^)rp$!!J%]o^sX,I*O$C_?h=dG^n\"mTjpEsK+q;lL`;oDCXWGpt+QO'M"
    "%F3lO8\"^_L!\"?C1$'h)#f?LK.aLQO$\\$gqsR1teXhU]FA2ti<B&e_8Ucj,INCD+[N!\"5,;E!tRabo.&YjV3S,0]`9>K<=_I)r4kX"
    "Zhl$XFRi,s%g09DFRoD='rLs:iq.3B!J&ZNcmH(-JeA:SD#R&oLe[@$nE6J;8F$L\"(9-O'X:?fsg7cY2Fnh1:cIUf'1YoqZaX2p\""
    "!W6\",T]-XaMt8e8#l<Bj&JGiG9FI(\"kU;<&dgZKkgCLYG-kUk.Cn[L(VXX\\;Pk$mF/H0hX`UTSj0F6k(/*=VOd/Q3+,H9Ek+YM4S"
    "JH.M4O6C`q\\7UEE3uL!chAe'WE3>W!@0-Ta:\"8hm6k';T#jWJkkkUAL@3@cJf*@?K2\\=FNAH)>r*taM?Kb?0FAdZobYY\"X@^C%jp"
    "is+oq-QO]HLZoKVH4qaYbUkFWI1Xm4>O2\"j5T:..M?6*NljlbR0';FTL-0>`Hhk0(C<sX8s*mklMR6.uB,/l-Ad=gq2>ffT=QgYb"
    "pCtIr>ku]#T*SU2J-CV62E8nrZ1IE-W!QPP0c810PQb*\\]EEZt5lr[@M[r)8QN^_2Y,_p8m1Eb'%chW3'=o%[N9ieI!J&J!L!h1l"
    "1p6-D<VD@l=.@\\]#Rou#jpf2Rg&`)073'&JEot?Qi7GXa9:2t7edPU=.$f<\"<k-`qr3`O\"r3FTSi\"n<GdFsQ^WV\"W@,S\">pBFI<N"
    "YQ4d/pAoF<4U0065Rp!>d0H]b.-M]SOVD9uL[W]q$/\"V?*Wr5g!J#q8Fkc7!%^m/OjU*.4I\\o^L7Ka_2WX%tf`W/c<;%YVfIc?@$"
    "#Jqc+G+h2BQ3XD]a/a(daNc=A\\uQ_D/.elbJJ\"1DZI?&cGk8,P6kFkVXT/S?kRJ=(!t30a-jnAq;%d$hQQqJ:\"SM*bifY#`8*p>-"
    "hYq$mJ,XcKe+>BofCjR8b.1U]MZC-/YCUjBp`*6?$P9H5a7p><Y;r-8p\\-i=UXk,:n$[EI3t<,TbHb%de,nY:+lJ&1Vrsl_paZXg"
    "jQU1Wip*fI\\HCCh](Jo,%M6JRU^=FHUDVbm_%5B=!=J67D[iTK)TSWS@Jp4W>ks-^>6TW5POA)0,m>UQ&+8fhdKQT,Gebn'`?KC3"
    "?3Bs/WpIe2##*q/Yn:@R6O8n_'&0\\eHirIO3Se6idKrtujS$\"Dg\\D-be.:dI%Mchp@Lq]&nIES5^^Tu?)]NVG)@&b>2_aA99c5be"
    "Y66X%rtZ=Q_ZIgP^(uOI3#^'M=<dS,./%6V\\JtVWE!=YqX;)cJC@Bn(1Gg3YgAgOZH,[]Es*p9P@NR'2?3oU5Td(uQ5Q?g0QKHdS"
    "1F_<caRNb0!>(Ut,0\\rTE&4%7ioV9]h$D'GPhIn`&ek@sfF#P6C^1%(3?=\"G#8`:GMu8nHh(%Cd/);.qgXu?2j8>e8*X@h861D0\""
    "]qmdtGklaCL6\"MIIjJe9ILsrkJcA=,^dM\\sRd#k8VtO'l2R9q!j:'?D[\\H,+,4=\"jf\"#YqmHf`>4=pggK+2H$=7(/)O8@E7K`9R8"
    "%M1P.ZO9bA[0g./*#>6uT-EhM=6ju8jsoHt,N`^&jdZql+U<,Eg\\3G3F8Ns(Yf%Ui*s/=[!J#bGn/qK6`Xg,]\"TBM.)*EQ/Rd36F"
    "q>Mu,5QjR^C(B\\2/%2/mU%74H%\"hV%f^SSA@1W,JDB]DgOn3bqD[.-d$hEooX:/ClP6Z7F579jP]G-L]@M&G[gA7]P?DJYQXnH*;"
    "D7;b=2@$V]Sbn$$eH?`_q;Apj-3!r-!J$.gkoR_LWsb3rIe8a19JE[,fCo4A.^UW)!r8`#h[-q2Qdj7s:C6RuM4Y6c;uZCt\\L4ou"
    "^\\mF/`!(hK$5DM$%fEd1.2%'3]FM\\.lQsI\\\\.)ml&_pe>f*Ju#<rVOfq>a6hc6\"J?a9buVVZ(9#WWm2XOQliPY6`246*@+Tasrbl"
    "D$@`dLu+3t>$KUjliCK60_lURG(gh!XoWW#^\"*o>D\\;1i55f$A0)U,.!J\"b__(VNBN'+!?;>>P0Ka%>L58aIMD[Q1%`ZSD/+TQ<C"
    "9'K=VlmOFb9-()6/IYnQIIZV0?QNP7:\"YI?iZ0'F5i[:s]bHV(_Xd_V;a9URSc4$AB@9!W[:3FYG59YZXnbB`bkYW(I0&@.)!>lb"
    "dk,o:jUM\\o>5k-\"JI4uunePds3mEU>n^V!llahB3:`TRe8.RQf`?r&)MAM<P.M?VNO9lm0R'RA,L$-F3]?Sb8h@`ZTd,ma=XU?0`"
    "kOXcB&dNCK$E_6:OZ)J8r;`f\"DsdK2c$r.(Ie@\"s+=C(RD\"PC21][V!ZHEn7=9321iiV:]QM<9CAN^,\"^,[8R^`9m,.-sk!<tVSC"
    "\";Lrf<=J()KG\\M3g_<`Z,n'ntL^?$I!lJCKc29\\_IFWNN+Uq<8D\"\\%sc3QiQ:$eY]$O02N5K?u)JgQZk3<HDuDsAtZ6!#ni]c#*0"
    "SJC)BSeP#omfK:-N7PTX6OH^LA)mgVQh'DQZm.[,:b':#>m[#8q?2ZJU(naN((gRt@1)-O!@IUP=UB`q:u5k*V[$cE`!NdQR/u`X"
    "$67\\)*Y[cV6OPR6.h%(:I,s2kg'Gs`8\\;W&]-s'Zq>jt7>N;jfD,C#>578>>\\Hl\"0gn(V2K)eakdb6M`0,/:@jnr<!c1a\"%Mam:;"
    "9f(!SN]YB+pZjj/KHEqb>n#Gss8Q+8AKl(*XnLQ\"]:O-P#81)^/FM*hmha-NV!Z\"tW#V`9S-S*?9+3W_c.Mjc8e>7]H)jA18drHP"
    "V@'IKkg9,,W`?0tAD[5'4TYig/X\\*6%gOdH'$r\"23uqMO5l&$\"R.X_W@*:+VH8RiTs*s_o&<N%;,PStJ-4#h*-M:-g@kETaHk%Q;"
    ";m3G7b7.,JA(!9t,o_d/&Y]@%jqQSJ<;j!)SdAd\"TD(/,_#Qt*KC%;mf,&-*]`k5I9[JCgf$ChXV9,_'!J'(uQmWI$!!G2.`9/$o"
    "eF`A29E>=O7g`>NYqD'Al8RNR<oTo5$d1s!+f=/kDAeST@gZc5r(?B/bmrFem1!;?>9i>@PQfeHp_G^M_$j'H%NYW[K)B0MRMVM/"
    "3!q;G3!j3g)t-HV=uZ']eb[99!mn^ms*lZH?*Nr83^#eBr\\Yb`:ADm\\;<9&O5nV=).h?gt>RB*fPpGM&4?3<R?fU#u[MnqhPn+#r"
    "(_#NLpB'X[>Y6\\&Zj@BYqZR-ZMD4&rK)jWl+\"UC9)(ls8ZjOn<m0B`or>B2m$0p+HRh$G%=6i+)kXn_U1BH&`Up\"VXs*s\"8%l(Xk"
    "N$&K8(A$)9Y6)HmbhL9%[ON!KpYtaAXWQd0'eIb1r`Ga[-0A([^,9iV+tD(47fHKfrsVlnQ88aq+V@AX;=%R1SL=11;?QFcN$f+j"
    "4U\\e)^'pjnpB#mSY7>m1b4=g**=\\n;)>=)[6RZLP:]18+!QQAe\"&#/oaU+PB+;'kAYLC\\L#QPtg:\"%Q'#n>(T*od_GcOHBS*%Vr:"
    "JiF*2d_p/+cSpm=M'/M]:DF]KHhD.9\"\\PO9'*V!nqQJWWdg?'C\"4O@0',#EO#bc2,\"Wp>!lkSpiap0TW.ee&Eq%)p+RdPZ::F$>L"
    "Ws3YYPK<au>V(WQ09/oqkGbTM4ruf=R05B):ZGmiT`G,.Ie[fk'FlFuT=ARd6Vpc?[@`+$.bXLKs*ql^_ZWZumJ3L4GXH'id-8Wb"
    "@B+bf_[]]=F7:R)CDkLpp!au<h@.UF!J$jIanF*,ch(E!/ejQO;#+9@e0s)PnH7)Pn]_.4bQ-eXoNdga7$j2/1W;6.qZ;oo6f!4U"
    "[Iul=B(22(h>`5TOQ2qBQQa3[=o]'tBASd+FO\"4jH.o_)3sqQI<ULLsL:_bK^\\VT_7,c_bTtdkecng%P1oK@\"3;'3>7n&]u,#t*F"
    "s*kpebOU>n<qUb09_q@E#8c\\(:%?S;/f92SoE^Z&g'O_76LYELf&&Y&$4%=oDtUjT'`kcud.Gr1j!8M#`m\"ko+h\"-3f+ht6`VEaS"
    "1Cl%'M?](^Jd#M]%1TN@JI787pPK@_R]TQhFliCh-I;_l-L57`s+=Po<l3!(AYm]S0^:J7)iZ`ui\"Zk.Yn\"k(9G\"eM+s]tngYher"
    "<4/hOiLB!a57Ntn&u=>#\\rg)&P-N%4ijBU2.iQ%r\\UfD3'DDNXb7g?I3!>$\\CCpStJ.1Td$46guclse)neXS28]A\"B6FKbq)rWQ-"
    "D>I0?@J=R(S-5Af<pZ[o6FD:Nlg?sq\\q)XjgF9uJLCmVRYq$mdW_Y,/Q0cKm:[(1d7]&-N3t3,QLVH+p51TZE/(hipPMadtq'ILK"
    "\"O)i88E;]=)>./E2>b]5;=!W8\\ICtJl7O1pef\\0;8ejN4#N9+oqOBGErU9i<-1^40')\"*?542#0G6l\"J2V!?bkQ0!30;ibf]-cAE"
    "bQ(cM4[lR`j`YCnV]fsY,9sW(^p2qm-icgdL_POmRJ9Anjm+kb8HpsZi?Jgba5#kg1_Om?@/`Y772'bOWQ.1,7Lb=\\!aFS;i?TLK"
    "U()_s4l\\pA\\+O#,$k],Ui?gSn\"T8l=NqG==F<E==\"l8JR`Z3V$L$-EQXWQ^5B)A2lk\\b5[s*m5d:9V5?pE\"Vo(a1I)'`90KD_eEl"
    "N!U7!r!l1WoGJ,KiqZsNB`&&O;>U&8MBAH3$P`=/4:OQU!sNZ\\LB)M(D$m?<lirsV1T7\\c*t@iAKBHR@DRrgICA&DZ=Mes_A]bW."
    "e$HUe\\aUg_<M(TZ-5(P*_[IpFD%<nk&K9F2n*7je6eSCX25X5\"ljF\"%'=+>HEgO6H,.\"iTs6&JJHl-qsfVh1=OS8d+RL\\fg&.,<R"
    ".g?Wh*WkC'@0KWB?k2qq!\"FM_1?<'L>8:TBWpk20D9bHD`!<@s!J&Z2ma(#4n$-m2`s=I(a,sjE)@?!6i!4]+/IPmfSJ8./BB)/D"
    "NlZqpNi-\\:j9GGhR^7ANDmo*=:Sf]?kRq/'?56uK8?4*Gf^N=2/JC>PN;r>\\A.CZra9mq@cj13YV\\c]\"<[BI1Qdp`o0U.A$0_0C>"
    "6iDrMhu7rNq=XmnU[qF09#Cf?,l>7'!J!*SD]LS@4qJq2!@ds=s#:2H')KTA8_&5.0=Q?9L(%iF`RL%eC?P'f8)l0Um-@7Jn2%s*"
    "GJ2o:9^=nG*s.]:Nq:s1[J%02>R<A/WuK[uAK'JH#8(/Qf'd\\b2qE?U&cVl^]Cc:6TE\"*4I-n!&3!I%STB1k5CBp?l6,I/%;\\fHB"
    "pAn%nQonLUE)ZVn8J3TYj:1beNT&IcpAfgY&IW:e4Sd#-Nr44[2ZW7RrXgV((%?MalO6/[j::ViPQudD''#A5SI,'![PF<njXX4W"
    "(CUfhc/BE=CCt1Nr\"&JWRLYekeddB\"\\*KXe1)cVml14NP_\\e=@L%3kC&J;)Jb5kcX0518(s*m)a#cW78(D.Jo*%)<nL&l<B!%d@*"
    "?k3)f<r_,A#TSp$F/40V:[aYrVY\"Wmg_<*m:X6rSYRpnd/.+uhn-0<cIj!V>e.kXje)M2O\"=f-0L#[',O4=dMg\\rDV+U2)Y1@GPf"
    "^:0F9p$u#:kDr:cr[\"]RaUV>99ImpFq*W9gjQL:d%ei$gM7.L2-4B&MPfZ!'R+&&?$-4h!cL^i<0e:<sOQ_o:i:!EFJGCo0GQ(VU"
    "eIM&Ub6iS,jpJ0]gDPV\"81!g8XO+$U0J+m`C$]#]duZ6k;?mQa8bpE;!r73kTZd*:;uCIN!Ith-\\0+!Dq@04m(,<SiPsGf:Aa*5,"
    "i;*!(63e&,eI+;<6JL0/A(c#)_hT0P+85jD[1?gk,5`J[-i!E<cNY<tL%HVqNWS;\"g'(n!Gmh=\\J/VYQFq^DX#NnV_TseD<KD??\""
    "la^O5I01\\a[JFe,Wra%2nDFQVRf$db!Iug[:)MppL'j=L$83G,*%_W\\PkjJ?-+ZhQgA%*C.1'5k/+q=%]Cq-d/?0Q#_#hO\\r?LPB"
    ";r:7\\?3^JiZ4aAMU\\n$e[-g,Wk6rmrSLQi:Nu]Do^#t4kHg,J]O9B:qklQ41hB&Eo!<%re;uoYbjTRahak1tG@LX@D=12!uXVE`)"
    "+9R?)8S#./X'DsN9E-jZT_cRnLluNAPQ7j-3Yj[]>l.JNOU#(Be,h$*!J$FS9)1_:n3RWd\"8g[f;[<@%\\aEtXdKmJLQRVkW`Xrd\\"
    "Z1_c,dg9\"T=!4%1rsD!\\NUn4q[g]h02qhdT#9GZ/H-YCP<Ys]iEqKB]oHaG9;?#GV?YH2G5?^k3ZKss2IJbG_=9-\\7:&t4J_Bj^="
    "XW!cn)\\!WXZNi>hd0>[)45I\\8+k4F[4On-QVSc(\"=72i;FUp>@:a*O_9I\"E^`\"Zi(a4OJu/'8)\"A*UFQ6dq,,Esru]r9=X9Esi<^"
    "cemO`B*VoG<Ot=aD^[g]]DY;/OAG<Os*mAciqW'hINI#2TG,05,lQX3knEt3nE>E_P-WZX56;T(+>/9iMZW&R:)pDSRI+T)N\"^gM"
    "Q1k<0+UsGDru,2MO<I[%c4i\\ZU#nuSe'ark;#Y6dMp6,IBE\\D%d.V2;U^;_g$f9G@UB_jk@F!h0PT\"QOnGkul*)@7NE*Vkb7NR!b"
    "/KXrR<Yp2Z8HHmDoFXh$6M@!)Uua`'7/7E(=!osA>6\"[E_[,cF%0%dnD\\nQ=JF<MhILD>o'IP[JVAYC6_rr3V#jZ\"40*k>Ql2hs*"
    "=;3t'gB`*F=U8p3;[a9G*7(Ddh[J9&fYMMqq%HsB>Q?\\oCgO1DV*k^5i!1.uP7H(:ka^GrHi>/tV\\dhMoD[SI)#t;ekPSip91!8-"
    "XTN9$r]n=AFn(&!TcpoEAE6n,-2iW;4Y+\\ge-OOYL9I?Sn)b*)!XYXs6l4[`MXR;9;$jH$V$C8nh[5/J$HUiiA/5g6^U=VJ7I`k\\"
    ">RBO/<HOB&r_%UN[,T%28-kC\\7&=2@JHj[=#8it)RgPt#62be.WW7tEs337kYk.6Ss*pOlgQnoX/bg@f/)crgmIM=M4uFl>+!HG^"
    ";mqSi@daa/S(57/=rL0&NK[K9B*E)L56'7<N!_`E^YfgdZ3OD05k.KS-j4>d/-\\0GQsF;\"5.Bn7[^/cV!J'.rg+%\"&<<Q8/diS!("
    "@-+-WirMs&`\";.W#qh[g-jg)@ptc!6?cBMi]q@@_[*$%m2@PW,Q!i3,K.[rXn.McFY4?oQ3\"'j0$5Qq++7jgh$Ouk8<VRg.\\0k2o"
    "=PhaC\\IK)K,4BhNbo/JL?hh9O[XXhcs*k7\"XcNhYoim^bX#Y:hFR`HKQp2;JnG1lDNZU1s$lYrB*&\">OaS.V,eaSDD'g0Yh^DH8="
    "i6%8>E<H.H>>CnB],f`i-kP>\\2>6>@NsHEb$mR4WI3*_9)Y\\d5<V7%/7hau,^srVn;&b)i_X`4-fcPJ9i;lUjs*n_urdUfgk+$og"
    "V`%-D<XN.'!<mfWi$rpESe)R$SF7aPE%>)d%5^iJ4T5aPa8:kG2`lR8Td\".F,gQ>gBF:!l'/VKp66s1j<;TQ/f`SMZ0a_1ZZ6[NG"
    "r!!f8d/$;abmBO@oa\\djL\"d.DRM+fR3;NT(?jX7@j8F?8flg!g01Dq\\\"oKl>$m$GljP\"_=@KCfK[hO2Z_YCp4)rkiB*>]+g/L@4F"
    "8FPt?>L#G;q_S6g(*[kp>jTu>[.H6@G=_<LWY>N9,/?JGM<AL@fAI(oYR`5O\\#-(mn-a!u^_ERE8dM9NF5WAAe.XDF;Y(l5;$^\"r"
    "+U2<^nR00-HQLJc!J%2tB\"#SA)&liC\\-*rgkonsB8Fd2&4T!O@K+kc!e@MsSIM?NZK<:\"`DV`hV[<%c:9]ZZA@elVO:dmo'6MZYb"
    "P-f39M!_87R.>7<B,IfKld]1k^\\_UW!J!rJr:LEC$fPaT]c)P'f_c[6E>Han!<cj=EDjpTf^brs'40bdA?G4b`kka?*!Df*OqVib"
    "3pG>F5jUkO1C\"0/b2S8tip!6eM#bUb+5r@jdab;s2GmCj!J&H_B\"-n/q2#j)[.=nQqAh-Ih\"dm9C>\"pq>m:Z@\\Eud08Q0E_atb=c"
    "O/+,`c4X@O8d,AV!M4c9'cdT4\\@Iq_IO?Hp7EF]b4o@ACGUgZPi?uhX%%'<@6eh\"4kUIDF7lmmBVnm0I-4[)fPg^dA&Jej+kJ9\\>"
    "7+Q\"Lrri-0V?'DZ-jke8BEsd@gnh:Z)pAcnHL&2K>hR'rXRJ4`<L>oecHoc4*6L,@8+!Jp:T5BU'+Jm`0ah@AQ2t+0<Z;#HgAR00"
    "-ImS_J[`uO$47IUEtU\\JR_l-)(;T5A(<3ZgZk`iPV6;NQ3:d0$Ad`2N]E`6klp:`'Y73]BD\\#n-?6A2%*ZsVtGIGa&X.ic'p#e`\""
    "](?F@POpI#O9O)<i9mN\\!lk0JL@`I87#%a!m2,:'itBE#q\"0C+l;G[s&`*s9-0-fu17=^<'FmPIW]9,RPhh!2IGXoYLu^r7&1JVZ"
    "3PV^)1ubA<lLX`aWr6oP*++TgTa;DYb:SVdP9&NtnfCCbUs$pd$'&-gD>jQdQ.ORo%fJQBO7#p7$k0Q0l/\"3'[0CjbGHt7Kq\"G=."
    "J,[Os0$S26P@*,3mi=qH*>U[?VRT=m=T(>bQ;=an*q_N-:BO)d1CLJu]I^9E/^8SR:`7[bGR[4]dgkLIs*nMRM?>gH;,#pn2@o'r"
    "$jVPV1!ET,nH!M)\"X>kYUDWM!B*5$ug@lj'JJE5)JDJ9M&g'sbC%+PWg?\"(nhtljT4cpHL5:b[S'\".U22\\7>CW==CRec'0l8oIT#"
    "OoZI-OX1]/=r`e;eif)c[c)3_r:i)GJ0,RJ_#[a2IKF8iN<H^'HiN3%D[@6[I0PbL['n0^L_UU*o^*m1)pJTgWqBU*[]@lgIaNH\\"
    "VoRg!C$o1@<NNMF5mt4*_[=07cN,6:9Glaq55qGY!7gr^m(o_FLC'IQ5nL40E4f3T8][\\#>OFfamhcN;)TP#?47rW)A.9daNsXe]"
    "quT6gYlU3uL^'`?57[ASi!_d-<9\\o6aqcc,g$j]j^<'=OM?^7>9SFQ$(s/?g\\?IC[k64ig*h2+%'F>NTcj)c2D?KC!OVQXU?0aZF"
    "6,r(.\"0]fk1^B-Q((+4S!l-u\"^SO^'_\\QGZQ5GGad]a_r[.=<Kfak=hGlX9LjZ1!R^'T?*;[KN!YS%$#=!3PBV8q'i/W2(a9D1`2"
    "J,>$-\"9?*r+SRhsHM:dtqUVMN-3(^4!J\"f/1Cki@$P$/.iUdWK8ND\\$9CV0L9%0[VMQJ31bmRSh*[q4'Aaur1E8?d3\\+D!RoekVO"
    "LU^@nO7?B^;ZkkbGP!a\"Ptt!M\":/rch]+*Q!#61bd1c@,Rbo\\&8%eZsS-8qD621Qe'Ef`=1[Q4OP6o@i3UGQ+49e7BQ,cd,jSl7e"
    "GleQ]3S)1H-V%_<%L44&Wt3M[*oCl3-3MKaj$4:\\qt:@0I0=EO%L-/F\\/n*`ADW.]?4JOQ[gd!`g';Hts*oOe1B(to9f7,2ru#nM"
    "_@j%1VnVF$C`cFBZPf\\9Q3\\Z7b8#$pWqV,NV\\_$\"C\\Cp6Yn]bDAb'%R[-!/DiVj#dFJVS0T.A\"J>gFiD:]'2XF<3^E&c^/B%q#h0"
    "8cqmAoc#>EW\"sm[)(08*0\\iBRHO)q.;%]',Qd50p\\i'S>[g>qPPRPjud2L\"!]bbc253B]i#q3Uo4R2C%qq3/#PQ7B<:'c3Y?1D#:"
    "]ZNVMiqYdnGGgfXI2+jP!\"M3XEqsP7@m`?Q;<Pb6JbsosDQ]i=ljC0)LG6:M-JOXfJC8$.-hXtUf-XcR_Vu+5JFC&KfDTe'blLBK"
    "T0n73UC5<Z#n@=3#oA`^=!e%l43,8Jc7kprddWE^!J'2:W=%S;b5LJ14T+M!hU]gU8--B6G_sQh2&.qXmLE[uf_82$j[HTDNSJG#"
    "huAJo#mD1KaplAXPr6Jhf\\%/E=,VnZ\"8g1KHkJ4]hXfn;:AU^r+:GLd61q5akWhr'i!,ke6OSA<(`!)/d1Ha.Q.9%F.?m@/[fH+?"
    "@@WPg0*E<j<rq=A4U+^UId\"?Iir2@4!J\"N>O9JSk;@C\\PEq%K[a\"jFXcgsL4DT90j2\"l.t,mfG.O\";gmAc$9J%AoH#Pm4r1]df3b"
    "7G-E0LCIJ8oa`,Q;u1V5s*qh^c3G1EmOPm`2&X@]Onj5h,/s0hB`<_^LC:c#p([T2(B_P^%L4raapk3nnDtMng'l'rc+?DC7I_3&"
    "bluW!9YX[&^J>m&I,&Bn1&pP2W.OX1Q376U(1MgoBD*8kV&^T7B*sh10\"^0eIFe9bTKd#f3=9I<W!XF@s*qH33X#<LlQ_N7cO1<P"
    "=TaO)L[0Wq`>R>'bnXgmjm0/OT+(>]YNU9C]Gb8j(#L8>3tl3(Jb4kCOo(1?6i`Y\\6+sJlKGT=$o&$2MAH/\"hWWGc`Hin>s[T<P<"
    "8.FQ3[i68S'+3Cmq_4fH[EMW1JF:r*j7)^HF3.ATmU?3Ijp8O1>pE#RhAm+5k8X[c*Qol<)9Xr;qY0l_:<R5V?4CT5q=UfD?4H95"
    "0BbA)b6WA$\\&ESjTD=i[qu.cE\\(1KUQ<$'4/d1]\"@NZ9I<tOik2>q.P$rVTOV<^8b+5FO\"%LO'Yh_=mPjR*a$d3C(Y#m0u>i![:,"
    "@p]7e@L3>R,oO?$SJXcc:De=,^XK7kf?c#I?j0,sOj.VGp]rP8D=i&=q$WK%8*]1@4pU63@+F+Gd/G'oY6#FE?ImKr>Xj,-\"UeK_"
    "%O81BaqVnl+TiJJDbGKXHM#?/$N<us^B*=%))(+c\\*^:ANWeGF^BSWk;A,/ps*pAgq?.cqX!\\Gk8epG3:&*s6o>D^dYmT%\\R1!T5"
    "o+3qc)%?-NRLL\\3%h^?1`o\"H7S.-)!A\\o`np@8b%ecT[pYJc4k-SFo>d-TpE6P_`\\\"cXr\"ci`(\\SR/,\\!W!6!Jeb<H_?E+/(J#kr"
    "jkeHU_*)*@./Xu!DBjc3s*m_VlM5N?XW0bE(^GoINm>Hl[`QH2TEL&@+s0\\!6KuGa*t<Ac'+Oj/M%HBq,1[S-C(_$@AATHcM9U5P"
    "U'2\\T\"1i:<].kAVIaPh_7g%QMQCg4oqZFsqXBS.RfDDDn!tqSC#mUM*-MpgFS_0,r%sF*Tf:mj44TP$O(O:f$.IY:7X!Dj:N\"a3M"
    ",g'[P.F*2H-f4[JALHX/JW5iZ\\d&B>_@0EGSI,&n-KHrDD@2:&Jagrrp\"*pX>m9='2m32?pW<BprNZY0!J&_j]e>u>C^$Ne-<2Z;"
    "M:uh?%i-Y\\L(\\sg-SM.Q-LAl2?JcA?K[3[3XdUd?s*k['PlPLp[Q5*ETaqD4BFCCgT\\r6Khut2\"HPSs?K*%qNp(eS94o[>;-PY2F"
    "_r)sG65p7K0_[:XQfD!IEVk(p%%he9SgY99hlq#XnfJDBGo!m]!WPFB^h#Xk)#gcK=\"SbT]GV4]TLp!lQ.qKZnGPTUg`A<kjop80"
    "s*t\";\\b`rA,s5$HS.<?lHkA#$:>2ZT=9Jlr^*T!.aq*M/56LrbGR7FQ#80W4WnRd[YS76SB(5^III;[ehu#bC8Y:b1Wt;\\qJ@Tc+"
    "OpVd*.Lq[7OT3/IY[QDYq>BR(^)Og*fcO&jN(af]n*4FK<=Su`!^]s0#Q6mYO+0q%EX(4k3AM*l[2S/MM[&*'SDfJ0.0M'm]IY?$"
    ";?9Jib5to+4qME5*\"b9lLusp,@hEk[-M@Cg\\(nUtP5jAJ\\#b5B^)0MjYLi\\\\]b[sU[G=OEn,q([<*,4?h=$oABD4A+QkjcHH8;&X"
    "hV*BJp[DJdJj,D6Yo%-Hs*n_W)=k6(\\h_VU/I-Wt8^K[JeAid4bhV%'G8_.f/u\"]u#nHmn2&SXZJ-GAoo&[mNN>?(7#kG<0s5W,:"
    "dg\"bCjgYBM?N\\\"#e#SW8?)p]tjV6_:1BuIj7oPK7Vs!-\\DAL(AoFh_V7-*D(,l79rUptIfroi&GMff7+UL^@_>P@=I-p:oa?Kgpi"
    "2ng^h[Ek'0=7VchjW2bGVU?:0Vu:'=!It@P;Xu6i(Z7F4`uc)t@.[qTp%\"+>H3[jk:UB3EORqu%-\"1U-pn1%O\"N=[.Ka8%4RRsp5"
    "&`P_,p&()c70SFo!V`/=1s4/o6iI]MU>SZNn]E6bV+u6tfq9,nFGljt_$+aBr3IHeQ7pI6MOfD,Z,(h-7\"5mlJ^KtjDAVbf0Gi%B"
    "m4o%kq#[>t5PHQXEpH-u>aZAI+2&u-`#<(!HK4#+0^u.EC:A=aL$3dPR5K4*S&4%1XU=ab<ROqS?Uh6Ydg6s)e@A0Ns*lWkQNS3%"
    "KF_h\"ecKe(*<:P]8-VT`T)Ncp;7AUjB%GT6ORS.=+iGl35jT$uR]e=Yq:L*/IDOtFoB0X\"qm@(ZfFI`Z7L<2`Gl=eRKbFUrlh9'2"
    "8`-olmaiEq;[@%>gDe!;Q.OOY>1Y>1g<gWB-kgh9-b&UD2#%*%+q)p!q?1+AA-`3d$4=cmZ4#.A_@(hq9F:.qES+Y(qQ'#g\\ajg\""
    "s8Ac!$i49+>6Tc_$2!*gJC#):^@i)d,e.\\GO=?;\"`=\"?ea8bA`P;cVB;s$j_S,'o3P-D+`D[HX`p`OSa$2KPk>me4k..5:g!Yi*a"
    "Gh#Fkf'kC3+p7!8rre/h:\"P3q#718[6oER3mM9CX#TsWjbhcJ3;hT<\"#kAY0[JYUk>7Z2G#m2L6,R`Vp2XfB(UC/X_hUDLSKi)t&"
    "gB%fd>kA*`X?n-,)[n,\"+uA3_8@N*u^BAI)9dKQeTa=%8(_CHETGCfN^aCf=0'8fE(FdlFXqiH#iY,0(kFrUh=U>KQ$XgLVgC@m4"
    "bR<tG\"5UC#64Q`\\@hbEjNCR%NRkJ7\\Pn%=2D]CLrfF)R$o-^QZd06U$s*n8Z^'SoabNJX1+Yr'N[ZlCG%h9-`bp=5!PQ\\!%`?.f%"
    "\"qDn(aW:-c]aGJiQQ2=8#oa:?.0B_3@OtM$KG&D&j:/W+PQT_TmJ\\<,TEa9Qr;AP=U<V3kfaHm?U[a\\hCr876=7LqWhqB@,W8(eq"
    "B#C5BQ0YC`_79I`*\"IQ%i!<*EMZ+j3cjgs\"_YEX'4QOs*2q?Ut6jUj3f,,nCK\\!@(Zdsd+;t$jp9GKYp41oP3)Z'PcM[KdhGm6_P"
    "Gn**$566rUEWuPp?Ojs8)$Z`%%-?[V>S\\(Kde-M(#.41%Rg(,r2SgCN\\'9jJg7*`o*!_0\"LlYCQ!>$g_/d^M:Jb^IJ9+\\N<FR``5"
    "CrSmaii1TR_?ch?%jXpZL;^Osbe/&m\"<6h9!?!=!C6i`Hb4Aegi=SH[`qf9G_?0o>0+(\\i=U)J2jp*?n*u'nAp<EmJl]j.3q\"t/C"
    "VZ.G:ciBL)gB\")HjSRNk$.fXj1B%L%IZA=r(aA)M2[cMN[J_T?j=V_TNq?`W[GA&*Ts_r<pB^aA//he&Fp>ht<rX^,^\\\"$%Cah.K"
    "E5RtKMYYU0.L'r$&cI%_J)iut`s1QK?67&h3=U$D[136=#jo,1>JjPF1'6-i*WNYV2%_P(X881OIgPu0!V_fa&IV.f/)pSYI6,7O"
    "<sJ[-!r)Z`%6:ckWX:Kl[M*Qg[-5X%UBY!>#o2G6YQu<mN>Ke%?3]L)XVTIoAFMH!Pn@9^G7:DX-5;.:_6Qo!-O+9;\\krJAEu*Ne"
    "VAcN6ahY(qWX&@jBFZihT-5Bdgc&pfkl=!RaVkZ\\:`bf0%4@8'XpGOfs*mlO;ZZsmqVVYe<&QH$Up(C#[i8]`#<09h/-<FJ,oh.O"
    "mM)*G/0M8bjqQ&N+<kRfLD0bYOT\"1h2CaFq`n:1cU^7'P>mM2]HOO<A`sZ\\_&-tu65O]TrG93F]1%Yj?ZebcgMZ7hfQ3`Srb4GoP"
    "X4TlF,Pj1NDT<PEllcT@U'^8TF9C(RZ7J9>lKSNb*X@Z+pV+68(C41OclNW$2=T3/-iR*D=nlnAiu'rm8bRiA%/L,AEWY5-8cuI3"
    "K`ScAh@<*iS./ZdiXW`bi>XNUlGb4Z5<IF)>kRuE!J$\"4*=rP?,73>,F8jf>G1&8Rj9?m&'!7o`OY89s?k);YGm(\"t3'Q^&hqi?\""
    "<=I.98IYIj^'pG*2CnG)SF@Ks.B>3OMt4ChSK.#*]+<X*8,sYX/eD%nl1M\"`d.X'ZFp^2G&JIM$-P/H&cP-BcIb/6CNfJ`*f)aVZ"
    "8Xg\\->Rq5:<seu_%gukB(?0iKRfU%I!J!.>h([@j0FV+]9`)I-RQS%L7-9=2!i9u9'(EL6R0qshI3lcLSdSL<pUd`Bh?%[-ZT0KM"
    ":[E-BR2*EHjW1c?L^A.uB\\`3[GR#-@O<E0_5miu$aRo<5mFmmAY6?`^P6+Lrp(e\\Prt?ph7M`0\"0+-eOAGb!``=CMaGOE1?lTQd*"
    "D[2j::%*&r(*PX-NUMo=eHt18!ItUOSH`.;mLtQo1^Mqj,8f+nd/e>#ZL$iWq>IQa6n0JP9F2.;0,!4BGf38D\\-FhjL)/VY56\\CN"
    "B)7GVVr7.P>U\\P+p^&qS`9+i:<[IM--Kf:V=W1$N=98X0U)5TQ)?g(i6Y.hP6j-s#:ucHnBG%iE8(nmF^(1/8=ogAF=pAO<Gmq8-"
    "W\";isC`$PWN<)re`YIe&3;km/3X3q?POu6b4kE4&jk^#g>mI/:-Qo;p\"VV4@Af@o^'%[6n+MeBjo(@gRe``&(U)*5&p&5][0+A:&"
    "LAL`M]Eh.(h<=]/)Ff5_)uo@.=8GVUjt<b/hru!k%k_DV.N[O?Muf4W+!>YDnGb'toCBf`71<0*TdjOMQjU,2CF.%;^A0l&9-/6c"
    "46lotPQo2=_%PB$C^bFX8dq$cDs)l`]&'7cJcPAXA_Kc_E\"ON!8cQ0dB*a5,Jbn:/6O8)\",4o8Y6nqsQN<ADFXnoQuCa7I)P7&?<"
    "X!FA(6Q9\"uBESMPRM5`6kl]-Oo*iq?i;FZ,<Z5cMeH\\tn+oqB7YQae0$kAO*_V^H51'OC$YSqBceHaJ9`q:>Q5i-5jdfm_j<!',<"
    "S.F$NDAjc;)B!/T\\I;a\\2\"b\\hc401#mI<>7e3UeT+9k.7IIO3-/Jq:Q1%'Gqp_j_=!J&DdZ3<N.Fql_B,7([j_\\G5kq>QE_A1KeG"
    "r<MdXJ0q)jX9<t[l68k\"H,(B;;$*I@]aW!lZNF:b'&3-UJB0VpobAqNdMA(RESJM4pa$O;HP_P-Fq)G%-0NYZoGN5/#4&m0@Ri']"
    "+VB)*1?(plegT\\FRF7K0l4t*15D\\^d0+U#d+rPJ\\E!^:EXq9-!!WZa53;t0*M[$.hs*lL)bbjM8DZenqr5MS)`:MLK<\"[dpp%,V\""
    ";pm?'!Q/=X]>'ooWY?96d\"JCeBb=eWg)I9h*;re,L\\k*:>RV>:\"9=lMBKN'n#RRsJPi@&MJ*OK2cHk&/!J\">>PT3<X6jAJe,o5/d"
    "G4&?6Gnf&\\jUOE6\"qTGT[hea5'D>E8r8@,Sm&D!2ri%$iP63H?5%bB>Adu'3&/Q_r3q;bc;\\kJs!Yr'1n.78SpHCn[+;B(l<ZLEJ"
    "+p[<>js%=WiWfK8s*kIb`Wjii%d:Y8bU29<gQ&T3?s9AqSK*7PT`p2sdN3!A'*q#PUb8J1i;r0O:cQV>(EB#4k3j/V:cbO#`>'Hp"
    "AYV`\\Fp'6,ZUoQ\\mL\"I3M&KP*kM1.rJ0^?K+rP4fHo!qgSg!##iWT#OmMF(n3=5Khi>e0Gr<.<ns*m$60``j\"Y2iC`D'3idd(3U/"
    "WZHEEp_jq?%g@M/SeG6[L_*5:K,M9!pDq<^$7\\gC]H912I1,Yg4%<g$clM!<TWRqg_$GYrOX9f;KF\\$nj88HGJ(SiKJ-TT[ko/XJ"
    "R10)pd37Pr0ap)@%1tn]g'AQ)TGZeRB`e<aN+%MG=U1N$Vr'u7'HE=pA^;bOEXqgBpu?AXXpM3EXoaC]&-$\"Tg%@i[f+4km$Qcq>"
    "1(gfpAf+#;Sj%r==XWq?FO=FgEq9t;X;8)NbN)Qs>0LaW6afi\"j1^?,jTfhgLS@3&(*3bLbp`ASDYu9;cM3slq&20cWW#7Q9i4ml"
    ":^VUX)WSKe%KE9i*kCRbPH#\\qO;Hm7H3e=+ef]ha-iC[@S/%p.h@4&I*n1f$E$*S4>L?X[;;!o8s*pIE6drg<@/=X=+>?h-,gaNC"
    "L!QXrGL+J*b4oVu\\I7NdSB2`)oE/eO!J\"8CMXA%+[.84r+;tCOHM>o+8Nd7Xo*\\G*Mr^c'[Ji\\b9jT@RH_9HrUs1%DN=30!_A`:6"
    "rpsaY*VKrN)Z6_o?LS?lZLPX_0agJh>1k##T?>apc\\'][C,EglZ#N=JUbngZo1A=4P),,^<e\\,uj0Wbh>WjW$HgC[E<UbQ'%pZ>$"
    "`^bqM#qf;nNI!HGhmNYO!dk#5ETWTN0S1K4Jeg+*9>,((/P.V/O7D-k0&PKuO=>oI!;^iNSP4]\"Wtk@kiJbE5Kb>@i/W-.5*K^`C"
    "dn`e((BQ?T2k#4[dIf:[ZN2kr6#g!j-)%(tFb2A4UO1?O=?0!eWL!fRMum+p!/E6l9Mg@*hHiU`0P4`V>(P?iFnsNNoLGE8](`a!"
    "qBT0*cR-dtbA\\F`bYa-ZUn`W-1T15a!k^'J<r?2dT(Eja2[0N$gG:cPK\"IDaNKIR-1@_/\"jq(6HJo8[hGdeYP(833:a'+*RBi$6<"
    "&6jN?Q'k!!WebILea7W?MKB1b[EB\"=SW/sp?5e8NL]S.,=kI[j=rY6XdgA^a&5DR-*<$oE>di8hD&i<#35*K!.2NG\\'\"UL#>5Ru/"
    "#PD]d/c^^WRB[>QV]*2+d]MUV;?#G./.:PX`R#Y2.'rr'_pR:-=N(1Be,%_]9`kF6dG!KoJd+@]r7QA+*:uWAmENu\\2l2HC%_L1Z"
    "`t:Z6$hbnD;?:JKQkVsqGn)85E!C%kg)`9mOYPW?-l[[N,8K/Vg(*6S[hNfo)g2$*iDGgSQ;ml(*qeM8n*EgeeKC@X7MPY\"Y8&3;"
    "edP1%\\Mp<1g^9q`Ig;)IPV.:K&-!s\\,7MNeH8Bq/0&<*U9Fg%b?QD-9D<duk!Iu@8;A^Mk(]ORg!s\"5dJ-3[sRi9?GZl`TtiYpV_"
    "HkWe9ebU<s'd:U]R1Z&0_@OO.e`+^^m1'U65RbR=d126<[erJdK(Js9Vu?N$l5+\"Zfd/`qW=\"jeeGDW1:Al%-lMN7bS/GfZ`Waf2"
    "jR>)l(`Dc;qtdhKdOr-=h>O88MnO9SEu%'b6H+'-C(;ehLTM<S7I;(.&+>VC<ri0FP,VY8C(VNY&BKPPo_W%TC]Zsa2U%ilY.4L]"
    "Ct1aV^Xf.V\\b5:F\"Sg`dnC0bMJbJX:o&TSqjRPkRakD[V1SoF.qo$QD'FeLF*qe+[3<(09aWMoF2]]CIj:^>nE<;4*(`ZWu$j,r!"
    "V%(K_$P#K52%am7k=!]N+>Y>OA1'eb@cR4FPQ<'9g`HOW<YP0E4W1gB[MI$d@QUh/R1XEU[N@=TG8pr4@eR)V>T\\\"hW=hB>5P9d:"
    "-Od4T1@:;8LCQi_!It7[bRfdONV_EBFm<U@654Jt_$`=8eH38t2$iId<Z/(J&/[P=*oL$G56R&aj9leLm?6-o@q\"_9_I=?c91k9A"
    "&,TH/HMEQun+^2i:]XfBL'\\2\"hu7-R+S8:t7f1m8*VVAgK'$t/Ig!\\/ir4nWPjE8fT`[RoIHDaXOV7-m`tV8-IJnaVlO`+[D@$+W"
    "C`UeEK-BUG@ijV=S,*$r`B;!($2sbqFY_D<>RFsW+p<5,FqfHAKGH'#.LOq[kUe7oY9?\";:(\\HX0,UMndNG\\&!XX5ik71GTrXohN"
    "%iY`U^DI!%i>MJ3dj40$<YgE,[K=MK=8UGEkQ&<p[KWB#0_(@rJ,Tl`Wq^!)W<pcPgB/f&V;I:#%d,lXeCOOn:AP,4l$e\"<0B&u?"
    "%P-obHjj-LJNS0enBVRCN@1kj^t!8Rh%@_*E!n*_Bb/oI,kh7fmMf+Yb>Hh*rr>J_?:mch5/-sLm2`Rp3<pY]0pc>VmiW/jSH,3C"
    "p\\d\\eX6guG>n4sG9,=?S;BK6!q\"b5kdUqb%<=7_WDJOc9U2C9DRlpJc:T+tZQA/2+2n(\"?jTg/Gi9N?>r:grMpXA]\\Wm\\#qr5#DB"
    "9'hc.bh=T>!W(%RN!==4A]N)R]VRd;!IuL!/=issKcND>ESA[l)($]+9u^2RA)7&/c^Xp2X/7Vp\"U-]V7cWk47HK0-;^9$G>1\"<$"
    ",:k-p`;YGlOoc5H?Ig#2N1^=X;U\\\\$%Er&kVAHuj)R15%0I/*,HdF%Vm53]K.Gab\"*#gMi5lBuWJ(>_jdis7ZTCL%+mI6b(XQ*Q`"
    "`9tr&9;O&WoS'F^`t+oF9ou784PhtW-Gp$+9hL'YZgg<c#V1'6*$Hs(=;68u)]Kn@^_*778kE5*K*hAXC'HO+N$UFQJG)2GOW(qE"
    "D^f?c(\"VI_=TedM-6]8uin%Qb!ItRsJJU3P)\"G-\\B+*9@dfl-bRi\\+)?60t\"I1aR>\"pi*e]GWU6b5G$iF:P#a9+i]t:[.X!g,&sk"
    "D)n^SPU..KpB?W]Era#TErX&iC`Q\"oZn938KbY*ds7:I-&bis3U%DkIjoO-Sa>'1Ge,jcOQJ:^'.k>1rZ+GScY;+@f%,HAp#,b8_"
    "r96r'483PAaQq6p5.jYO.[`7&5/sCnAt^6^JK&M6^chr]B,#m[/1;MO)*DBa4Sj!!q;ek!`@DqD=dtnADNEK[$*td048'ZJ6Q3ka"
    "2S#%$1+NBUl+Nbj_\":t<:V942hZ=SUOM[tE?8PNc\"n;inbi;-F*eOEH.'b!I`rD.BWPhGnA+#0g(4bO*h)KD3R&b31E5OO5N<O(s"
    ")u5$b.ffYP`rI+g_u3rqY5m/Icb9,Pf_o.Q8ak@1I*=5L5QKm:\"T_-pI+m`2T+%M(>5T`C_tjT94VsO\\:C&NR!qKaoQ2<o6f)2NB"
    "q$g(a[/SP\\4TT<_<Vr6=5lW\\:j8T&h%/<4$J,(;g!IuU%)AK\"P@LP4)*\"LF*PQZpr_AAGqBps58T]pb+/H]tm8H;Qe7L8u)jWC2K"
    "43d)UFf\\sCT^ms-hrFMG>aXc5VD=OA5-e],R/?*+T16MFbRFj9W0h)_UVWe,6LlR`^8D@FjWCudb2A/a6*o9&mkB`ihhj1n]^-3\\"
    "!V\\>fUVZl?,i&D0ksZuF!J(3`Q]`=@'!lto`ei_5[O)CTBV3a)'cDN?T:_Vl-,Xliq>^#S2N:>LF;(X(814#;YWk)&/A$b#&HG!3"
    "\"4bgX(\\Zpb)j#_(g?QJTUVLdKH:N&SYqj(i)E*qmcjk@QeY6'T*\\h`&Jflb1pFLPU(AFIZ!Q\"`s;trfPjRO7]B+*W:eYh\\#]$XX="
    "U\"'1e`#^f5MF.:N)r($%1u[nh_7B(c7lOh-*o@Zfg*BK^aTl,[N1Wrf#\"-M9e>qVf2Eu2H!J':#dQ!&\\at,-Y53Kf42#D_YV?.\"0"
    "<WYr!E&S76#iOD\\9^[$L#PkBqTSZDG(;MtcYH1g(A0d9G\"/:OLLYS;]_=SAH`pLju3]MWj$3%^]eM?:bMu<VSGR+$Xp\\IYj_?SC%"
    "&IV_OWr4\"PYRBh\"UBWOq?kbL.E;lX0=:as?4;\\bG[1Ai!:&nW00cuDYqYo[_pB1MIQP.OEg(Jl35o?p/=Y#jCeHQWpo)9d;a9iUf"
    "nHQH5edIr]2#a!:+sEZZ*>jY2YT)!MB/*sh6V?H:lq!C\"jm?LFVX;n$n*bMgQk_(s8N-N&YorlXm.Lq[M=UE3HhH\\$TFCYmL]V?("
    "-mp>NJe]ui.-U<q#Rq=\\#6\\':r8<#;-3cR,cR6gPCs84.%g^etC)`TMP5mNm/@Lo#*>U=j)BQ<ro`B4ZIL\"[??3;P_!J&;qh$gFs"
    "E<!ZbK`b*\\Ns?CYTE:epj7QC\\pAG+$Mt*A<%1\"?q:(*fb-O@ZU]);g:dMG[HWnpk,[FWjV>N;%a9-\\p/;&\\^:8Ij\\*&A@;EK\\3EK"
    "eE($LV\\TL\\j<!h-@LuN9o)!b0'XO(cEksF14TSHWa6k;^p'W.h0'-R;,kX=_S[AKKWWU!!m,2^[m2#ZJM986f9@Hu<hYVHX)jkMF"
    ")oB(s>e2HQ::jgG)=lGYV?SL5apqMWU'p5m#/:N-\\Z<15k1)To\"oL4_%F<i!c2Pl_YM,TBKI1$o9HREKisr%0Np7kV[cD5flLgV5"
    "3qkW6f`JJtHQ?r1;u9W-_uoiU^A\\WI9GHUs]FmL=4:\"7kSH/$EC[chGfdHlO&bQRR8([kf2_4o#e!jni.GC2c3=:SuTY9e/Ga8rD"
    "$J&Z+MBF7n,.!/oX?;oZ46G3(,-\\?!n/G^UhM9hkc0R\"-Zp53_5EatM%RkaG(Z5XdP1,Va5!%9s4>:0L%&h7n<2$Ss6Lh\"D6)OoG"
    "+ndIW;\"uaB@GYt!d*.ZY)%nYKlb7`*C\\H*hndZJ\\G;r+OFkC^CjtV\"^LA,tQf.Z,ST-aLDI_*nl_)MSt-jR@H97[2[a=;*l#+[S7"
    "lZ9EsZ`aQs,d@Y=;S]TO3CajudeP=Uq$;\\ff@Sil/.bfFiSQIU;0*I:So0@t+opB4i)/2m\"&QhK'NC2ZZ#C\"7dTGQp(8)\\^;J_mg"
    "T$/@lhsZH;oF]6ZNl*Ze$d3i\\RXg(+_\\*TtQk2Kr6U)C%"
;

} // namespace ewn
// ---------- END src/core/nn_weights_embed.h ----------

// ---------- BEGIN src/core/eval_heuristic.h ----------
namespace ewn {

// Evaluates Afterstate `st` from `st.stm` perspective (expected win probability).
// Return value is strictly clamped to [EVAL_MIN, EVAL_MAX] = [0.001f, 0.999f].
float eval_heuristic_stm(const State& st);

} // namespace ewn
// ---------- END src/core/eval_heuristic.h ----------

// ---------- BEGIN src/core/eval_nnue.h ----------
namespace ewn {

// Max supported Layer-1 width (runtime supports H1 in {64, 128} cleanly)
constexpr int NNUE_MAX_H1   = 128;
constexpr int NNUE_MAX_H2   = 16;
constexpr int NNUE_DENSE_IN = 27;
constexpr int NNUE_SPARSE_IN = 300; // 12 pieces * 25 squares

enum NNUEAct : uint8_t {
    NNUE_ACT_RELU   = 0,
    NNUE_ACT_CRELU  = 1,
    NNUE_ACT_SCRELU = 2
};

// Binary .nnue weight file header (v2: per-row int8/int16 W1 + per-row int16 W2 + exact f32 W3)
// Layout in file / embedded binary blob:
//   NNUEHeader (32 bytes, version = 2)
//   float   scale_w1[300]        (per-row scale for W1)
//   int8_t/int16_t w1[300 * h1]  (w1_bits == 8 or 16; 0 treated as 8 for backwards compat)
//   float   b1[h1]
//   float   scale_w2[h2]         (per-row int16 scale for W2)
//   int16_t w2[h2 * (h1 + 27)]
//   float   b2[h2]
//   float   w3[buckets * h2]
//   float   b3[buckets]
struct NNUEHeader {
    uint32_t magic;       // "ENNU" = 0x554E4E45
    uint32_t version;     // 2
    uint16_t h1;          // 64 or 128
    uint16_t h2;          // 16
    uint8_t  act;         // 0=ReLU, 1=CReLU, 2=SCReLU
    uint8_t  num_buckets; // 1 or 4
    uint16_t w1_bits;     // 8 (or 0) = int8_t W1, 16 = int16_t W1
    uint32_t reserved_pad[4];
};

constexpr uint32_t NNUE_MAGIC = 0x554E4E45u; // "ENNU"

struct NNUEAcc {
    float v[NNUE_MAX_H1];
};

struct NNUENetwork {
    bool    loaded      = false;
    int     h1          = 128;
    int     h2          = 16;
    uint8_t act         = NNUE_ACT_CRELU;
    int     num_buckets = 1;

    // Decompressed float weights for fast single-core inference
    float w1[NNUE_SPARSE_IN * NNUE_MAX_H1]; // [300][h1] row-major
    float b1[NNUE_MAX_H1];
    float w2[NNUE_MAX_H2 * (NNUE_MAX_H1 + NNUE_DENSE_IN)]; // [h2][h1 + 27]
    float b2[NNUE_MAX_H2];
    float w3[4 * NNUE_MAX_H2]; // [num_buckets][h2]
    float b3[4];
};

// Global active NNUE network (used by search.cpp when cfg.use_nnue == true)
bool nnue_init_from_embedded();
bool nnue_load_from_file(const char* path);
bool nnue_load_from_memory(const uint8_t* data, size_t size);
bool nnue_is_loaded();
const NNUENetwork& nnue_global();

// Load into an explicit NNUENetwork instance (used by B1 head-to-head Arena ablations)
bool nnue_load_file_into(const char* path, NNUENetwork& net);
bool nnue_load_mem_into(const uint8_t* data, size_t size, NNUENetwork& net);

// Pure sparse Layer-1 accumulator refresh & O(1) incremental update
void nnue_refresh_acc_net(const NNUENetwork& net, const State& st,
                          NNUEAcc& acc_red, NNUEAcc& acc_blue);
void nnue_update_acc_net(const NNUENetwork& net, NNUEAcc& acc_red, NNUEAcc& acc_blue,
                         Move m, int8_t captured);

// Evaluate Afterstate `st` from `st.stm` perspective (strictly clamped in [0.001f, 0.999f])
float nnue_eval_stm_net(const NNUENetwork& net, const State& st,
                        const NNUEAcc& acc_red, const NNUEAcc& acc_blue);

// Convenience wrappers using the global active network (matching Design.md Section 3.4)
void  nnue_refresh_acc(const State& st, NNUEAcc& acc_red, NNUEAcc& acc_blue);
void  nnue_update_acc(NNUEAcc& acc_red, NNUEAcc& acc_blue, Move m, int8_t captured);
float nnue_eval_stm(const State& st, const NNUEAcc& acc_red, const NNUEAcc& acc_blue);

} // namespace ewn
// ---------- END src/core/eval_nnue.h ----------

// ---------- BEGIN src/core/search.h ----------
namespace ewn {

// Transposition table management (Afterstate / Chance nodes only)
void clear_search_tt();
void new_search_generation();

// Optional runtime loader for 2v1/1v2 endgame table (e.g., "data/tb_2v1_u16.tb")
// Automatically falls back to embedded 1v1 table when not loaded.
bool tb_2v1_load(const std::string& path);
bool tb_2v1_is_loaded();
bool tb_2v1_probe(const State& st, float& out_val);

// Main online iterative-deepening Expectiminimax + Star1/Star2 + TT search
// If `override_net != nullptr` and `cfg.use_nnue == true`, evaluates leaves using `override_net`;
// otherwise uses the global NNUE network when `cfg.use_nnue && nnue_is_loaded()`.
SearchResult search_best_move(const State& st, int dice, const SearchConfig& cfg,
                              const NNUENetwork* override_net = nullptr);

// Convenience helper for CLI 4-level difficulty selection
SearchResult search_by_difficulty(const State& st, int dice, Difficulty diff,
                                  int time_limit_ms = 850);

// Deterministic fixed-depth helpers (used by T5 equivalence tests & benchmarks)
float search_chance_fixed_depth(const State& st, int depth,
                                bool use_pruning, bool use_star2,
                                bool use_tt, bool use_tb_1v1,
                                uint64_t* out_nodes = nullptr);

float search_root_fixed_depth(const State& st, int dice, int depth,
                              bool use_pruning, bool use_star2,
                              bool use_tt, bool use_tb_1v1,
                              Move& out_best,
                              uint64_t* out_nodes = nullptr);

} // namespace ewn
// ---------- END src/core/search.h ----------

// ---------- BEGIN src/botzone/protocol.h ----------
namespace ewn {
namespace botzone {

// Botzone 0-based coordinates: x_bz = row in [0,4], y_bz = col in [0,4]
inline constexpr bool bz_coords_valid(int x_bz, int y_bz) {
    return x_bz >= 0 && x_bz < BOARD_SIZE && y_bz >= 0 && y_bz < BOARD_SIZE;
}

inline constexpr int bz_to_sq(int x_bz, int y_bz) {
    return make_sq(x_bz, y_bz);
}

inline constexpr void sq_to_bz(int sq, int& x_bz, int& y_bz) {
    x_bz = sq_row(sq);
    y_bz = sq_col(sq);
}

// Botzone board value: 0=empty, 1..6=Red 1..6, -1..-6=Blue 1..6
inline constexpr int8_t bz_cell_to_piece(int v) {
    if (v == 0) return -1;
    if (v >= 1 && v <= 6) return static_cast<int8_t>(v - 1);
    if (v >= -6 && v <= -1) return static_cast<int8_t>(PIECES_SIDE + (-v - 1));
    return -2; // invalid
}

inline constexpr int piece_to_bz_cell(int8_t p) {
    if (p < 0) return 0;
    if (p < PIECES_SIDE) return static_cast<int>(p) + 1;
    return -(static_cast<int>(p - PIECES_SIDE) + 1);
}

enum class RequestPhase {
    UNKNOWN = 0,
    LAYOUT,
    MOVE
};

struct BotzoneRequest {
    RequestPhase phase           = RequestPhase::UNKNOWN;
    uint8_t      color           = RED;   // 0=Red, 1=Blue
    int          dice            = 0;     // 1..6 for MOVE phase
    State        state{};                 // built directly from board[x][y] for MOVE phase
    int          time_limit_ms   = 1000;  // parsed dynamically from JSON time_limit
    int          memory_limit_mb = 256;   // parsed dynamically from JSON memory_limit
    int          turn_index      = 0;     // responses.size()
    int          opp_code        = -1;
    int          red_code        = -1;
    int          blue_code       = -1;
};

// Parses Botzone single-line JSON input into BotzoneRequest.
bool parse_botzone_input(const std::string& json_line, BotzoneRequest& out_req,
                         std::string& err_msg);

// Formats compact single-line JSON response for layout phase (using code in [0,719])
std::string format_layout_response(int code);

// Formats compact single-line JSON response for layout phase (using 1..6 layout array)
std::string format_layout_array_response(const int layout[6]);

// Formats compact single-line JSON response for move phase (0-based x=row, y=col)
std::string format_move_response(Move m);

// End-to-end handler: parses one JSON request line, computes layout or best move, returns JSON line.
std::string handle_botzone_line(const std::string& json_line, uint64_t opening_seed = 0);

} // namespace botzone
} // namespace ewn
// ---------- END src/botzone/protocol.h ----------

// ---------- BEGIN src/core/dice_table.cpp ----------
namespace ewn {

namespace {

bool       g_dice_inited = false;
PiecePair  g_movable[64][6];
DiceGroups g_groups[64];
float      g_cover[64][6];

} // namespace

void init_dice_table() {
    if (g_dice_inited) return;

    std::memset(g_movable, -1, sizeof(g_movable));
    std::memset(g_groups, 0, sizeof(g_groups));
    std::memset(g_cover, 0, sizeof(g_cover));

    for (int m = 1; m < 64; ++m) {
        int cover_cnt[6] = {0, 0, 0, 0, 0, 0};
        DiceGroups& dg = g_groups[m];
        dg.count = 0;

        for (int d = 0; d < 6; ++d) {
            PiecePair pp{-1, -1};
            if ((m >> d) & 1) {
                pp.p1 = static_cast<int8_t>(d);
                pp.p2 = -1;
            } else {
                int lo = -1;
                for (int i = d - 1; i >= 0; --i) {
                    if ((m >> i) & 1) {
                        lo = i;
                        break;
                    }
                }
                int hi = -1;
                for (int i = d + 1; i < 6; ++i) {
                    if ((m >> i) & 1) {
                        hi = i;
                        break;
                    }
                }
                if (lo >= 0 && hi >= 0) {
                    pp.p1 = static_cast<int8_t>(lo);
                    pp.p2 = static_cast<int8_t>(hi);
                } else if (lo >= 0) {
                    pp.p1 = static_cast<int8_t>(lo);
                    pp.p2 = -1;
                } else if (hi >= 0) {
                    pp.p1 = static_cast<int8_t>(hi);
                    pp.p2 = -1;
                }
            }

            g_movable[m][d] = pp;
            if (pp.p1 >= 0) cover_cnt[pp.p1]++;
            if (pp.p2 >= 0) cover_cnt[pp.p2]++;

            bool merged = false;
            for (uint8_t g = 0; g < dg.count; ++g) {
                if (dg.groups[g].p1 == pp.p1 && dg.groups[g].p2 == pp.p2) {
                    dg.groups[g].weight++;
                    merged = true;
                    break;
                }
            }
            if (!merged) {
                dg.groups[dg.count] = DiceGroup{pp.p1, pp.p2, 1};
                dg.count++;
            }
        }

        for (int i = 0; i < 6; ++i) {
            g_cover[m][i] = static_cast<float>(cover_cnt[i]) / 6.0f;
        }
    }

    g_dice_inited = true;
}

PiecePair get_movable_pieces(uint8_t mask, int dice) {
    if (!g_dice_inited) init_dice_table();
    if (mask == 0 || mask >= 64 || dice < 1 || dice > 6) {
        return PiecePair{-1, -1};
    }
    return g_movable[mask][dice - 1];
}

const DiceGroups& get_chance_groups(uint8_t mask) {
    if (!g_dice_inited) init_dice_table();
    if (mask >= 64) {
        return g_groups[0];
    }
    return g_groups[mask];
}

float get_piece_coverage(uint8_t mask, int idx0) {
    if (!g_dice_inited) init_dice_table();
    if (mask >= 64 || idx0 < 0 || idx0 >= 6) return 0.0f;
    return g_cover[mask][idx0];
}

} // namespace ewn
// ---------- END src/core/dice_table.cpp ----------

// ---------- BEGIN src/core/opening.cpp ----------
namespace ewn {

namespace {

constexpr int FACT[6] = {120, 24, 6, 2, 1, 1};

// Blind opening Top-K mixed Nash equilibrium pools solved via 360x360 matrix evaluation
// with 12-Token 4-layer Transformer Teacher + depth=2 Expectiminimax (mirror-paired
// to eliminate diagonal exploitation via opp_code).
// Nash equilibrium Red winrate: 55.14% | Red Top-6 vs uniform: 59.60% | Blue Top-6 vs uniform: 49.82%.
constexpr OpeningEntry RED_OPENING_POOL[] = {
    {635, 0.1546f}, {697, 0.1546f}, // {6,2,3,5,4,1} vs_unif=59.60%
    {611, 0.1385f}, {703, 0.1385f}, // {6,1,3,5,4,2} vs_unif=59.58%
    {  2, 0.0615f}, { 91, 0.0615f}, // {1,2,3,5,4,6} vs_unif=59.43%
    {606, 0.0533f}, {643, 0.0533f}, // {6,1,3,2,4,5} vs_unif=59.25%
    {  4, 0.0493f}, {115, 0.0493f}, // {1,2,3,6,4,5} vs_unif=59.31%
    {653, 0.0428f}, {705, 0.0428f}  // {6,3,1,5,4,2} vs_unif=59.27%
};

constexpr OpeningEntry BLUE_OPENING_POOL[] = {
    {  2, 0.1760f}, { 91, 0.1760f}, // {1,2,3,5,4,6} vs_unif=49.82%
    {628, 0.0869f}, {717, 0.0869f}, // {6,2,1,5,3,4} vs_unif=49.62%
    {635, 0.0733f}, {697, 0.0733f}, // {6,2,3,5,4,1} vs_unif=49.55%
    { 77, 0.0690f}, {107, 0.0690f}, // {1,5,2,6,4,3} vs_unif=49.63%
    { 23, 0.0519f}, { 78, 0.0519f}, // {1,2,6,5,4,3} vs_unif=49.53%
    { 22, 0.0429f}, { 84, 0.0429f}  // {1,2,6,5,3,4} vs_unif=49.52%
};

} // namespace

bool is_valid_layout(const int layout[6]) {
    uint8_t seen = 0;
    for (int i = 0; i < 6; ++i) {
        if (layout[i] < 1 || layout[i] > 6) return false;
        uint8_t bit = static_cast<uint8_t>(1u << (layout[i] - 1));
        if (seen & bit) return false;
        seen |= bit;
    }
    return seen == 0x3Fu;
}

bool decode_layout_code(int code, int layout[6]) {
    if (code < 0 || code >= 720) return false;
    int avail[6] = {1, 2, 3, 4, 5, 6};
    int rem = code;
    for (int i = 0; i < 6; ++i) {
        int f = FACT[i];
        int idx = rem / f;
        rem %= f;
        layout[i] = avail[idx];
        for (int j = idx; j < 5 - i; ++j) {
            avail[j] = avail[j + 1];
        }
    }
    return true;
}

int encode_layout_code(const int layout[6]) {
    if (!is_valid_layout(layout)) return -1;
    int code = 0;
    for (int i = 0; i < 6; ++i) {
        int smaller_right = 0;
        for (int j = i + 1; j < 6; ++j) {
            if (layout[j] < layout[i]) ++smaller_right;
        }
        code += smaller_right * FACT[i];
    }
    return code;
}

int sample_opening_code(uint8_t side, uint64_t seed) {
    const OpeningEntry* pool = (side == RED) ? RED_OPENING_POOL : BLUE_OPENING_POOL;
    size_t count = (side == RED) ? (sizeof(RED_OPENING_POOL) / sizeof(OpeningEntry))
                                 : (sizeof(BLUE_OPENING_POOL) / sizeof(OpeningEntry));

    uint64_t s = seed;
    if (s == 0) {
        std::random_device rd;
        auto now = static_cast<uint64_t>(
            std::chrono::high_resolution_clock::now().time_since_epoch().count());
        s = (static_cast<uint64_t>(rd()) << 32) ^ rd() ^ now ^ (static_cast<uint64_t>(side) * 0x9E3779B97F4A7C15ULL);
    }
    std::mt19937_64 rng(s);

    float total = 0.0f;
    for (size_t i = 0; i < count; ++i) total += pool[i].weight;

    std::uniform_real_distribution<float> dist(0.0f, total);
    float r = dist(rng);
    float acc = 0.0f;
    for (size_t i = 0; i < count; ++i) {
        acc += pool[i].weight;
        if (r <= acc) return pool[i].code;
    }
    return pool[count - 1].code;
}

void get_default_layout(uint8_t side, int layout[6]) {
    int code = (side == RED) ? RED_OPENING_POOL[0].code : BLUE_OPENING_POOL[0].code;
    decode_layout_code(code, layout);
}

} // namespace ewn
// ---------- END src/core/opening.cpp ----------

// ---------- BEGIN src/core/board.cpp ----------
namespace ewn {

namespace {

bool     g_zobrist_inited = false;
uint64_t g_zobrist_piece[NUM_PIECES][NUM_SQUARES];
uint64_t g_zobrist_stm = 0;

uint64_t splitmix64(uint64_t& x) {
    uint64_t z = (x += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

void init_zobrist() {
    if (g_zobrist_inited) return;
    uint64_t seed = 0xE157E14C0FFEE123ULL;
    for (int p = 0; p < NUM_PIECES; ++p) {
        for (int sq = 0; sq < NUM_SQUARES; ++sq) {
            g_zobrist_piece[p][sq] = splitmix64(seed);
        }
    }
    g_zobrist_stm = splitmix64(seed);
    g_zobrist_inited = true;
}

} // namespace

void init_core() {
    init_dice_table();
    init_zobrist();
}

void clear_state(State& st) {
    std::memset(st.board, -1, sizeof(st.board));
    std::memset(st.pos, -1, sizeof(st.pos));
    st.mask[0] = 0;
    st.mask[1] = 0;
    st.stm = RED;
    st.hash = 0;
}

uint64_t compute_hash(const State& st) {
    if (!g_zobrist_inited) init_zobrist();
    uint64_t h = 0;
    for (int p = 0; p < NUM_PIECES; ++p) {
        if (st.pos[p] >= 0 && st.pos[p] < NUM_SQUARES) {
            h ^= g_zobrist_piece[p][st.pos[p]];
        }
    }
    if (st.stm == BLUE) {
        h ^= g_zobrist_stm;
    }
    return h;
}

bool setup_state(State& st, const int red_layout[6], const int blue_layout[6], uint8_t stm) {
    init_core();
    if (!is_valid_layout(red_layout) || !is_valid_layout(blue_layout)) {
        return false;
    }
    if (stm != RED && stm != BLUE) {
        return false;
    }

    clear_state(st);
    for (int i = 0; i < 6; ++i) {
        int r_piece = red_layout[i] - 1;       // 0..5
        int r_sq    = RED_START_SQ[i];
        st.board[r_sq]   = static_cast<int8_t>(r_piece);
        st.pos[r_piece]  = static_cast<int8_t>(r_sq);
        st.mask[RED]    |= static_cast<uint8_t>(1u << r_piece);

        int b_idx   = blue_layout[i] - 1;      // 0..5
        int b_piece = PIECES_SIDE + b_idx;     // 6..11
        int b_sq    = BLUE_START_SQ[i];
        st.board[b_sq]   = static_cast<int8_t>(b_piece);
        st.pos[b_piece]  = static_cast<int8_t>(b_sq);
        st.mask[BLUE]   |= static_cast<uint8_t>(1u << b_idx);
    }
    st.stm  = stm;
    st.hash = compute_hash(st);
    return true;
}

bool build_state_from_board(State& st, const int8_t board_25[NUM_SQUARES], uint8_t stm) {
    init_core();
    if (stm != RED && stm != BLUE) return false;

    clear_state(st);
    bool seen[NUM_PIECES] = {};
    for (int sq = 0; sq < NUM_SQUARES; ++sq) {
        int8_t val = board_25[sq];
        if (val == -1) continue;
        if (val < 0 || val >= NUM_PIECES) return false;
        if (seen[val]) return false;
        seen[val] = true;
        st.board[sq] = val;
        st.pos[val]  = static_cast<int8_t>(sq);
        st.mask[piece_side(val)] |= static_cast<uint8_t>(1u << piece_idx(val));
    }
    st.stm  = stm;
    st.hash = compute_hash(st);
    return true;
}

int gen_piece_moves(const State& st, int piece, Move* out) {
    int sq = st.pos[piece];
    if (sq < 0) return 0;

    int row = sq_row(sq);
    int col = sq_col(sq);
    int cnt = 0;

    if (piece_side(piece) == RED) {
        // Red moves right (+col), down (+row), down-right (+row,+col)
        if (col + 1 < BOARD_SIZE) {
            out[cnt++] = Move{static_cast<uint8_t>(piece),
                              static_cast<uint8_t>(sq),
                              static_cast<uint8_t>(sq + 1)};
        }
        if (row + 1 < BOARD_SIZE) {
            out[cnt++] = Move{static_cast<uint8_t>(piece),
                              static_cast<uint8_t>(sq),
                              static_cast<uint8_t>(sq + BOARD_SIZE)};
        }
        if (row + 1 < BOARD_SIZE && col + 1 < BOARD_SIZE) {
            out[cnt++] = Move{static_cast<uint8_t>(piece),
                              static_cast<uint8_t>(sq),
                              static_cast<uint8_t>(sq + BOARD_SIZE + 1)};
        }
    } else {
        // Blue moves left (-col), up (-row), up-left (-row,-col)
        if (col > 0) {
            out[cnt++] = Move{static_cast<uint8_t>(piece),
                              static_cast<uint8_t>(sq),
                              static_cast<uint8_t>(sq - 1)};
        }
        if (row > 0) {
            out[cnt++] = Move{static_cast<uint8_t>(piece),
                              static_cast<uint8_t>(sq),
                              static_cast<uint8_t>(sq - BOARD_SIZE)};
        }
        if (row > 0 && col > 0) {
            out[cnt++] = Move{static_cast<uint8_t>(piece),
                              static_cast<uint8_t>(sq),
                              static_cast<uint8_t>(sq - BOARD_SIZE - 1)};
        }
    }
    return cnt;
}

int gen_legal_moves(const State& st, int dice, Move out[6]) {
    uint8_t side = st.stm;
    PiecePair pp = get_movable_pieces(st.mask[side], dice);
    int cnt = 0;
    if (pp.p1 >= 0) {
        cnt += gen_piece_moves(st, make_piece(side, pp.p1), out + cnt);
    }
    if (pp.p2 >= 0) {
        cnt += gen_piece_moves(st, make_piece(side, pp.p2), out + cnt);
    }
    return cnt;
}

int gen_group_moves(const State& st, const DiceGroup& grp, Move out[6]) {
    uint8_t side = st.stm;
    int cnt = 0;
    if (grp.p1 >= 0) {
        cnt += gen_piece_moves(st, make_piece(side, grp.p1), out + cnt);
    }
    if (grp.p2 >= 0) {
        cnt += gen_piece_moves(st, make_piece(side, grp.p2), out + cnt);
    }
    return cnt;
}

bool is_legal_move_squares(const State& st, int dice, int from_sq, int to_sq,
                           Move& out_move, std::string& err_reason) {
    if (dice < 1 || dice > 6) {
        err_reason = "骰点非法（必须为 1-6）。";
        return false;
    }
    if (from_sq < 0 || from_sq >= NUM_SQUARES || to_sq < 0 || to_sq >= NUM_SQUARES) {
        err_reason = "起点或终点超出棋盘范围。";
        return false;
    }

    int8_t piece = st.board[from_sq];
    if (piece < 0) {
        err_reason = "起点位置没有棋子。";
        return false;
    }
    if (piece_side(piece) != st.stm) {
        err_reason = (st.stm == RED) ? "起点棋子不是红方棋子。" : "起点棋子不是蓝方棋子。";
        return false;
    }

    PiecePair pp = get_movable_pieces(st.mask[st.stm], dice);
    int idx0 = piece_idx(piece);
    if (idx0 != pp.p1 && idx0 != pp.p2) {
        std::ostringstream oss;
        oss << "该棋子（" << (st.stm == RED ? "R" : "B") << (idx0 + 1)
            << "）不符合当前骰点 " << dice << " 的选子规则，本回合只可移动：";
        if (pp.p1 >= 0) oss << (st.stm == RED ? "R" : "B") << (pp.p1 + 1);
        if (pp.p2 >= 0) oss << " 或 " << (st.stm == RED ? "R" : "B") << (pp.p2 + 1);
        oss << "。";
        err_reason = oss.str();
        return false;
    }

    int drow = sq_row(to_sq) - sq_row(from_sq);
    int dcol = sq_col(to_sq) - sq_col(from_sq);
    if (drow == 0 && dcol == 0) {
        err_reason = "终点不能与起点相同（不允许原地不动或跳过回合）。";
        return false;
    }

    if (st.stm == RED) {
        if (!((drow == 0 || drow == 1) && (dcol == 0 || dcol == 1))) {
            err_reason = "移动方向或步长非法：红方只能向右、向下或向右下移动一格。";
            return false;
        }
    } else {
        if (!((drow == 0 || drow == -1) && (dcol == 0 || dcol == -1))) {
            err_reason = "移动方向或步长非法：蓝方只能向左、向上或向左上移动一格。";
            return false;
        }
    }

    out_move = Move{static_cast<uint8_t>(piece),
                    static_cast<uint8_t>(from_sq),
                    static_cast<uint8_t>(to_sq)};
    err_reason.clear();
    return true;
}

bool is_legal_move(const State& st, int dice, Move m, std::string& err_reason) {
    Move checked{0, 0, 0};
    if (!is_legal_move_squares(st, dice, m.from, m.to, checked, err_reason)) {
        return false;
    }
    if (checked.piece != m.piece) {
        err_reason = "指定的棋子编号与起点格上的棋子不匹配。";
        return false;
    }
    return true;
}

void make_move(State& st, Move m, Undo& u) {
    if (!g_zobrist_inited) init_zobrist();

    u.prev_hash = st.hash;
    int8_t cap  = st.board[m.to];
    u.captured  = cap;

    uint64_t h = st.hash;
    h ^= g_zobrist_piece[m.piece][m.from];
    st.board[m.from] = -1;

    if (cap >= 0) {
        h ^= g_zobrist_piece[cap][m.to];
        st.pos[cap] = -1;
        st.mask[piece_side(cap)] &= static_cast<uint8_t>(~(1u << piece_idx(cap)));
    }

    st.board[m.to]   = static_cast<int8_t>(m.piece);
    st.pos[m.piece]  = static_cast<int8_t>(m.to);
    h ^= g_zobrist_piece[m.piece][m.to];

    st.stm ^= 1u;
    h ^= g_zobrist_stm;
    st.hash = h;
}

void unmake_move(State& st, Move m, const Undo& u) {
    st.stm ^= 1u;
    st.hash = u.prev_hash;

    st.board[m.from] = static_cast<int8_t>(m.piece);
    st.pos[m.piece]  = static_cast<int8_t>(m.from);

    st.board[m.to] = u.captured;
    if (u.captured >= 0) {
        st.pos[u.captured] = static_cast<int8_t>(m.to);
        st.mask[piece_side(u.captured)] |= static_cast<uint8_t>(1u << piece_idx(u.captured));
    }
}

int check_winner(const State& st) {
    if (st.mask[BLUE] == 0) return RED;
    if (st.board[RED_GOAL_SQ] >= 0 && piece_side(st.board[RED_GOAL_SQ]) == RED) {
        return RED;
    }
    if (st.mask[RED] == 0) return BLUE;
    if (st.board[BLUE_GOAL_SQ] >= 0 && piece_side(st.board[BLUE_GOAL_SQ]) == BLUE) {
        return BLUE;
    }
    return -1;
}

State rotate_state_180(const State& st) {
    init_core();
    State res;
    clear_state(res);
    for (int p = 0; p < NUM_PIECES; ++p) {
        if (st.pos[p] >= 0) {
            int np  = (p < PIECES_SIDE) ? (p + PIECES_SIDE) : (p - PIECES_SIDE);
            int nsq = rotate_sq_180(st.pos[p]);
            res.board[nsq] = static_cast<int8_t>(np);
            res.pos[np]    = static_cast<int8_t>(nsq);
            res.mask[piece_side(np)] |= static_cast<uint8_t>(1u << piece_idx(np));
        }
    }
    res.stm  = static_cast<uint8_t>(st.stm ^ 1u);
    res.hash = compute_hash(res);
    return res;
}

State mirror_state_diag(const State& st) {
    init_core();
    State res;
    clear_state(res);
    for (int p = 0; p < NUM_PIECES; ++p) {
        if (st.pos[p] >= 0) {
            int nsq = mirror_sq_diag(st.pos[p]);
            res.board[nsq] = static_cast<int8_t>(p);
            res.pos[p]     = static_cast<int8_t>(nsq);
            res.mask[piece_side(p)] |= static_cast<uint8_t>(1u << piece_idx(p));
        }
    }
    res.stm  = st.stm;
    res.hash = compute_hash(res);
    return res;
}

} // namespace ewn
// ---------- END src/core/board.cpp ----------

// ---------- BEGIN src/core/eval_heuristic.cpp ----------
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
            out_progress += p_val;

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
            out_capture += cov * best_cap;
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
// ---------- END src/core/eval_heuristic.cpp ----------

// ---------- BEGIN src/core/eval_nnue.cpp ----------
namespace ewn {

namespace {

NNUENetwork g_nnue_net{};

// Canonical piece-square feature indices for Red & Blue perspectives
// Red perspective:  piece p (0..11) at sq -> p * 25 + sq
// Blue perspective: piece p swapped (p < 6 ? p+6 : p-6) at rot180(sq) = 24 - sq
inline int feat_idx_red(int piece, int sq) {
    return piece * NUM_SQUARES + sq;
}

inline int feat_idx_blue(int piece, int sq) {
    int p_swap = (piece < PIECES_SIDE) ? (piece + PIECES_SIDE) : (piece - PIECES_SIDE);
    return p_swap * NUM_SQUARES + rotate_sq_180(sq);
}

inline float apply_act(float x, uint8_t act) {
    if (act == NNUE_ACT_RELU) {
        return x > 0.0f ? x : 0.0f;
    }
    float c = (x < 0.0f) ? 0.0f : (x > 1.0f ? 1.0f : x);
    return (act == NNUE_ACT_SCRELU) ? (c * c) : c;
}

inline int total_cnt_bucket(int total_cnt) {
    if (total_cnt >= 10) return 0;
    if (total_cnt >= 7)  return 1;
    if (total_cnt >= 5)  return 2;
    return 3;
}

// Minimal RFC-1924 / ASCII85-style Base85 decoder (alphabet '!' (33) .. 'u' (117))
// Encodes 4 bytes -> 5 chars (big-endian uint32), final partial block k bytes -> k+1 chars.
bool decode_base85(const char* src, size_t src_len, size_t expected_raw_len,
                   std::vector<uint8_t>& out) {
    out.clear();
    out.reserve(expected_raw_len);
    size_t i = 0;
    while (i < src_len) {
        size_t rem = src_len - i;
        size_t chunk = (rem >= 5) ? 5 : rem;
        if (chunk == 1) return false;
        uint64_t val = 0;
        for (size_t k = 0; k < chunk; ++k) {
            unsigned char ch = static_cast<unsigned char>(src[i + k]);
            if (ch < 33 || ch > 117) return false;
            val = val * 85ULL + static_cast<uint64_t>(ch - 33);
        }
        // Pad partial chunk with 'u' (84)
        for (size_t k = chunk; k < 5; ++k) {
            val = val * 85ULL + 84ULL;
        }
        size_t nbytes = chunk - 1;
        for (size_t b = 0; b < nbytes; ++b) {
            out.push_back(static_cast<uint8_t>((val >> (24 - 8 * b)) & 0xFFu));
        }
        i += chunk;
    }
    return out.size() == expected_raw_len;
}

} // namespace

bool nnue_load_mem_into(const uint8_t* data, size_t size, NNUENetwork& net) {
    net.loaded = false;
    if (!data || size < sizeof(NNUEHeader)) return false;

    NNUEHeader hdr{};
    std::memcpy(&hdr, data, sizeof(NNUEHeader));
    if (hdr.magic != NNUE_MAGIC || hdr.version != 2) return false;
    if ((hdr.h1 != 64 && hdr.h1 != 128) || hdr.h2 != 16) return false;
    if (hdr.act > NNUE_ACT_SCRELU) return false;
    if (hdr.num_buckets != 1 && hdr.num_buckets != 4) return false;

    const size_t h1    = hdr.h1;
    const size_t h2    = hdr.h2;
    const size_t l2_in = h1 + NNUE_DENSE_IN;
    const size_t nb    = hdr.num_buckets;

    const size_t w1_cnt = NNUE_SPARSE_IN * h1;
    const size_t w2_cnt = h2 * l2_in;
    const size_t w3_cnt = nb * h2;
    const size_t w1_elem_bytes = (hdr.w1_bits == 16) ? sizeof(int16_t) : sizeof(int8_t);
    if (hdr.w1_bits != 0 && hdr.w1_bits != 8 && hdr.w1_bits != 16) return false;

    const size_t needed = sizeof(NNUEHeader) +
                          NNUE_SPARSE_IN * sizeof(float) + w1_cnt * w1_elem_bytes +
                          h1 * sizeof(float) +
                          h2 * sizeof(float) + w2_cnt * sizeof(int16_t) +
                          h2 * sizeof(float) +
                          w3_cnt * sizeof(float) + nb * sizeof(float);
    if (size < needed) return false;

    const uint8_t* ptr = data + sizeof(NNUEHeader);

    auto read_f32 = [&](float* dst, size_t cnt) {
        std::memcpy(dst, ptr, cnt * sizeof(float));
        ptr += cnt * sizeof(float);
    };

    net.h1          = static_cast<int>(h1);
    net.h2          = static_cast<int>(h2);
    net.act         = hdr.act;
    net.num_buckets = static_cast<int>(nb);

    // W1: per-row int8 or int16
    float scale_w1[NNUE_SPARSE_IN];
    read_f32(scale_w1, NNUE_SPARSE_IN);
    if (hdr.w1_bits == 16) {
        std::vector<int16_t> qw1(w1_cnt);
        std::memcpy(qw1.data(), ptr, w1_cnt * sizeof(int16_t));
        for (size_t r = 0; r < NNUE_SPARSE_IN; ++r) {
            float sc = scale_w1[r];
            for (size_t c = 0; c < h1; ++c) {
                net.w1[r * h1 + c] = static_cast<float>(qw1[r * h1 + c]) * sc;
            }
        }
        ptr += w1_cnt * sizeof(int16_t);
    } else {
        const auto* qw1 = reinterpret_cast<const int8_t*>(ptr);
        for (size_t r = 0; r < NNUE_SPARSE_IN; ++r) {
            float sc = scale_w1[r];
            for (size_t c = 0; c < h1; ++c) {
                net.w1[r * h1 + c] = static_cast<float>(qw1[r * h1 + c]) * sc;
            }
        }
        ptr += w1_cnt * sizeof(int8_t);
    }
    read_f32(net.b1, h1);

    // W2: per-row int16
    float scale_w2[NNUE_MAX_H2];
    read_f32(scale_w2, h2);
    std::vector<int16_t> qw2(w2_cnt);
    std::memcpy(qw2.data(), ptr, w2_cnt * sizeof(int16_t));
    for (size_t r = 0; r < h2; ++r) {
        float sc = scale_w2[r];
        for (size_t c = 0; c < l2_in; ++c) {
            net.w2[r * l2_in + c] = static_cast<float>(qw2[r * l2_in + c]) * sc;
        }
    }
    ptr += w2_cnt * sizeof(int16_t);
    read_f32(net.b2, h2);

    // W3 & b3: exact float32 (<= 272 bytes)
    read_f32(net.w3, w3_cnt);
    read_f32(net.b3, nb);

    net.loaded = true;
    return true;
}

bool nnue_load_file_into(const char* path, NNUENetwork& net) {
    net.loaded = false;
    if (!path) return false;
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) return false;
    std::streamsize sz = ifs.tellg();
    if (sz < static_cast<std::streamsize>(sizeof(NNUEHeader))) return false;
    ifs.seekg(0, std::ios::beg);
    std::vector<uint8_t> buf(static_cast<size_t>(sz));
    if (!ifs.read(reinterpret_cast<char*>(buf.data()), sz)) return false;
    return nnue_load_mem_into(buf.data(), buf.size(), net);
}

bool nnue_init_from_embedded() {
    if (!NNUE_EMBED_AVAILABLE || NNUE_EMBED_B85_LEN == 0 || NNUE_EMBED_RAW_LEN == 0) {
        g_nnue_net.loaded = false;
        return false;
    }
    std::vector<uint8_t> raw;
    if (!decode_base85(NNUE_EMBED_B85, NNUE_EMBED_B85_LEN, NNUE_EMBED_RAW_LEN, raw)) {
        g_nnue_net.loaded = false;
        return false;
    }
    return nnue_load_mem_into(raw.data(), raw.size(), g_nnue_net);
}

bool nnue_load_from_file(const char* path) {
    return nnue_load_file_into(path, g_nnue_net);
}

bool nnue_load_from_memory(const uint8_t* data, size_t size) {
    return nnue_load_mem_into(data, size, g_nnue_net);
}

bool nnue_is_loaded() {
    return g_nnue_net.loaded;
}

const NNUENetwork& nnue_global() {
    return g_nnue_net;
}

void nnue_refresh_acc_net(const NNUENetwork& net, const State& st,
                          NNUEAcc& acc_red, NNUEAcc& acc_blue) {
    const int H1 = net.h1;
    std::memcpy(acc_red.v,  net.b1, static_cast<size_t>(H1) * sizeof(float));
    std::memcpy(acc_blue.v, net.b1, static_cast<size_t>(H1) * sizeof(float));

    for (int p = 0; p < NUM_PIECES; ++p) {
        int sq = st.pos[p];
        if (sq < 0) continue;
        const float* wr = net.w1 + static_cast<size_t>(feat_idx_red(p, sq)) * H1;
        const float* wb = net.w1 + static_cast<size_t>(feat_idx_blue(p, sq)) * H1;
        for (int i = 0; i < H1; ++i) {
            acc_red.v[i]  += wr[i];
            acc_blue.v[i] += wb[i];
        }
    }
}

void nnue_update_acc_net(const NNUENetwork& net, NNUEAcc& acc_red, NNUEAcc& acc_blue,
                         Move m, int8_t captured) {
    const int H1 = net.h1;
    const float* wr_sub = net.w1 + static_cast<size_t>(feat_idx_red(m.piece, m.from)) * H1;
    const float* wr_add = net.w1 + static_cast<size_t>(feat_idx_red(m.piece, m.to)) * H1;
    const float* wb_sub = net.w1 + static_cast<size_t>(feat_idx_blue(m.piece, m.from)) * H1;
    const float* wb_add = net.w1 + static_cast<size_t>(feat_idx_blue(m.piece, m.to)) * H1;

    if (H1 == 64) {
        if (captured >= 0) {
            const float* wr_cap = net.w1 + static_cast<size_t>(feat_idx_red(captured, m.to)) * 64;
            const float* wb_cap = net.w1 + static_cast<size_t>(feat_idx_blue(captured, m.to)) * 64;
            for (int i = 0; i < 64; ++i) {
                acc_red.v[i]  += wr_add[i] - wr_sub[i] - wr_cap[i];
                acc_blue.v[i] += wb_add[i] - wb_sub[i] - wb_cap[i];
            }
        } else {
            for (int i = 0; i < 64; ++i) {
                acc_red.v[i]  += wr_add[i] - wr_sub[i];
                acc_blue.v[i] += wb_add[i] - wb_sub[i];
            }
        }
        return;
    }

    if (captured >= 0) {
        const float* wr_cap = net.w1 + static_cast<size_t>(feat_idx_red(captured, m.to)) * H1;
        const float* wb_cap = net.w1 + static_cast<size_t>(feat_idx_blue(captured, m.to)) * H1;
        for (int i = 0; i < H1; ++i) {
            acc_red.v[i]  += wr_add[i] - wr_sub[i] - wr_cap[i];
            acc_blue.v[i] += wb_add[i] - wb_sub[i] - wb_cap[i];
        }
    } else {
        for (int i = 0; i < H1; ++i) {
            acc_red.v[i]  += wr_add[i] - wr_sub[i];
            acc_blue.v[i] += wb_add[i] - wb_sub[i];
        }
    }
}

namespace {

// Pure standard C++17 compile-time specialized fast path for winning H1=64, SCReLU, single-head
inline float eval_h64_screlu_b1(const NNUENetwork& net, const State& st,
                                const float* acc) {
    constexpr int H1    = 64;
    constexpr int H2    = 16;
    constexpr int L2_IN = H1 + NNUE_DENSE_IN; // 91

    float x2[L2_IN];
    for (int i = 0; i < H1; ++i) {
        float c = acc[i];
        c = (c < 0.0f) ? 0.0f : (c > 1.0f ? 1.0f : c);
        x2[i] = c * c;
    }

    const uint8_t me  = st.stm;
    const uint8_t opp = static_cast<uint8_t>(me ^ 1u);
    const uint8_t my_mask = st.mask[me];
    const uint8_t op_mask = st.mask[opp];
    const int base_me  = static_cast<int>(me) * PIECES_SIDE;
    const int base_opp = static_cast<int>(opp) * PIECES_SIDE;

    float* d = x2 + H1;
    int my_cnt = 0;
    int op_cnt = 0;

    for (int i = 0; i < PIECES_SIDE; ++i) {
        if ((my_mask >> i) & 1) {
            ++my_cnt;
            int sq = st.pos[base_me + i];
            if (me == BLUE) sq = rotate_sq_180(sq);
            int r = sq_row(sq);
            int c = sq_col(sq);
            d[i]      = get_piece_coverage(my_mask, i);
            d[12 + i] = static_cast<float>(r < c ? r : c) * 0.25f;
        } else {
            d[i]      = 0.0f;
            d[12 + i] = 0.0f;
        }

        if ((op_mask >> i) & 1) {
            ++op_cnt;
            int sq = st.pos[base_opp + i];
            if (me == BLUE) sq = rotate_sq_180(sq);
            int r = sq_row(sq);
            int c = sq_col(sq);
            d[6 + i]  = get_piece_coverage(op_mask, i);
            d[18 + i] = static_cast<float>(4 - (r > c ? r : c)) * 0.25f;
        } else {
            d[6 + i]  = 0.0f;
            d[18 + i] = 0.0f;
        }
    }
    d[24] = static_cast<float>(my_cnt) * (1.0f / 6.0f);
    d[25] = static_cast<float>(op_cnt) * (1.0f / 6.0f);
    d[26] = static_cast<float>(my_cnt + op_cnt) * (1.0f / 12.0f);

    float logit = net.b3[0];
    for (int j = 0; j < H2; ++j) {
        const float* w2_row = net.w2 + j * L2_IN;
        float sum = net.b2[j];
        for (int i = 0; i < L2_IN; ++i) {
            sum += w2_row[i] * x2[i];
        }
        float c = (sum < 0.0f) ? 0.0f : (sum > 1.0f ? 1.0f : sum);
        logit += net.w3[j] * (c * c);
    }

    float prob = 1.0f / (1.0f + std::exp(-logit));
    return std::max(EVAL_MIN, std::min(EVAL_MAX, prob));
}

} // namespace

float nnue_eval_stm_net(const NNUENetwork& net, const State& st,
                        const NNUEAcc& acc_red, const NNUEAcc& acc_blue) {
    const float* acc = (st.stm == RED) ? acc_red.v : acc_blue.v;
    if (net.h1 == 64 && net.h2 == 16 && net.act == NNUE_ACT_SCRELU && net.num_buckets == 1) {
        return eval_h64_screlu_b1(net, st, acc);
    }

    const int H1    = net.h1;
    const int H2    = net.h2;
    const int l2_in = H1 + NNUE_DENSE_IN;
    const uint8_t act = net.act;

    // 1. Build Layer-2 input: [act(acc[H1]), dense_27]
    float x2[NNUE_MAX_H1 + NNUE_DENSE_IN];
    for (int i = 0; i < H1; ++i) {
        x2[i] = apply_act(acc[i], act);
    }

    // 2. Build 27 dense features in canonical stm=RED view
    const uint8_t me  = st.stm;
    const uint8_t opp = static_cast<uint8_t>(me ^ 1u);
    const uint8_t my_mask = st.mask[me];
    const uint8_t op_mask = st.mask[opp];
    const int base_me  = static_cast<int>(me) * PIECES_SIDE;
    const int base_opp = static_cast<int>(opp) * PIECES_SIDE;

    float* d = x2 + H1;
    int my_cnt = 0;
    int op_cnt = 0;

    for (int i = 0; i < PIECES_SIDE; ++i) {
        if ((my_mask >> i) & 1) {
            ++my_cnt;
            int sq = st.pos[base_me + i];
            if (me == BLUE) sq = rotate_sq_180(sq);
            int r = sq_row(sq);
            int c = sq_col(sq);
            d[i]      = get_piece_coverage(my_mask, i);
            d[12 + i] = static_cast<float>(r < c ? r : c) * 0.25f;
        } else {
            d[i]      = 0.0f;
            d[12 + i] = 0.0f;
        }

        if ((op_mask >> i) & 1) {
            ++op_cnt;
            int sq = st.pos[base_opp + i];
            if (me == BLUE) sq = rotate_sq_180(sq);
            int r = sq_row(sq);
            int c = sq_col(sq);
            d[6 + i]  = get_piece_coverage(op_mask, i);
            d[18 + i] = static_cast<float>(4 - (r > c ? r : c)) * 0.25f;
        } else {
            d[6 + i]  = 0.0f;
            d[18 + i] = 0.0f;
        }
    }
    d[24] = static_cast<float>(my_cnt) / 6.0f;
    d[25] = static_cast<float>(op_cnt) / 6.0f;
    d[26] = static_cast<float>(my_cnt + op_cnt) / 12.0f;

    // 3. Layer 2: (H1 + 27) -> H2 (16) + Layer 3: H2 -> 1 (selected bucket)
    const int bucket = (net.num_buckets == 1) ? 0 : total_cnt_bucket(my_cnt + op_cnt);
    const float* w3_row = net.w3 + static_cast<size_t>(bucket) * H2;
    float logit = net.b3[bucket];

    for (int j = 0; j < H2; ++j) {
        const float* w2_row = net.w2 + static_cast<size_t>(j) * l2_in;
        float sum = net.b2[j];
        for (int i = 0; i < l2_in; ++i) {
            sum += w2_row[i] * x2[i];
        }
        logit += w3_row[j] * apply_act(sum, act);
    }

    float prob = 1.0f / (1.0f + std::exp(-logit));
    return std::max(EVAL_MIN, std::min(EVAL_MAX, prob));
}

void nnue_refresh_acc(const State& st, NNUEAcc& acc_red, NNUEAcc& acc_blue) {
    nnue_refresh_acc_net(g_nnue_net, st, acc_red, acc_blue);
}

void nnue_update_acc(NNUEAcc& acc_red, NNUEAcc& acc_blue, Move m, int8_t captured) {
    nnue_update_acc_net(g_nnue_net, acc_red, acc_blue, m, captured);
}

float nnue_eval_stm(const State& st, const NNUEAcc& acc_red, const NNUEAcc& acc_blue) {
    return nnue_eval_stm_net(g_nnue_net, st, acc_red, acc_blue);
}

} // namespace ewn
// ---------- END src/core/eval_nnue.cpp ----------

// ---------- BEGIN src/core/search.cpp ----------
namespace ewn {

namespace {

// ============================================================
// Optional 2v1/1v2 Runtime Table Loader (float32 or endpoint-preserving uint16)
// ============================================================
struct Tb2v1Runtime {
    bool                  loaded = false;
    uint32_t              format = 0; // 0=f32, 1=u16
    uint32_t              diag_count = 0;
    std::vector<int>      full_to_diag; // size 12190
    std::vector<float>    f32_2v1;      // 9 * diag_count
    std::vector<float>    f32_1v2;      // 9 * diag_count
    std::vector<uint16_t> u16_2v1;      // 9 * diag_count
    std::vector<uint16_t> u16_1v2;      // 9 * diag_count

    void init_diag_map() {
        if (!full_to_diag.empty()) return;
        build_spatial_3_diag_map(full_to_diag);
    }
};

Tb2v1Runtime g_tb21;

// ============================================================
// Chance-node (Afterstate) Transposition Table
// Keyed ONLY by State::hash (no dice). Never accessed by Decision nodes.
// ============================================================
constexpr size_t TT_BITS = 20; // 1,048,576 entries (~16 MB)
constexpr size_t TT_SIZE = 1ULL << TT_BITS;
constexpr size_t TT_MASK = TT_SIZE - 1;

enum TTFlag : uint8_t {
    TT_EMPTY = 0,
    TT_EXACT = 1,
    TT_LOWER = 2,
    TT_UPPER = 3
};

struct TTEntry {
    uint64_t key;
    float    val;
    int8_t   depth;
    uint8_t  flag;
    uint16_t gen;
};

std::vector<TTEntry> g_tt;
uint16_t             g_tt_gen = 1;

void ensure_tt() {
    if (g_tt.empty()) {
        g_tt.resize(TT_SIZE, TTEntry{0, 0.0f, -1, TT_EMPTY, 0});
    }
}

inline void tt_store(uint64_t key, int depth, float val, uint8_t flag) {
    TTEntry& e = g_tt[key & TT_MASK];
    if (e.flag == TT_EMPTY || e.gen != g_tt_gen || e.key == key || depth >= e.depth) {
        e.key   = key;
        e.val   = val;
        e.depth = static_cast<int8_t>(depth);
        e.flag  = flag;
        e.gen   = g_tt_gen;
    }
}

// ============================================================
// Move Ordering
// Priority:
//   1. Immediate winning move (handled directly in decision node)
//   2. Capturing opponent piece near opponent's goal
//   3. Capturing other opponent piece
//   4. Diagonal advance
//   5. Orthogonal advance
//   6. Friendly self-capture
// ============================================================
inline int cheb_dist(int sq, uint8_t side) {
    int r = sq_row(sq);
    int c = sq_col(sq);
    return (side == RED) ? std::max(4 - r, 4 - c) : std::max(r, c);
}

inline int score_move_order(const State& st, Move m) {
    const uint8_t me  = st.stm;
    const uint8_t opp = static_cast<uint8_t>(me ^ 1u);
    const int goal_sq = (me == RED) ? RED_GOAL_SQ : BLUE_GOAL_SQ;

    if (m.to == goal_sq) return 100000;

    int8_t cap = st.board[m.to];
    if (cap >= 0) {
        if (piece_side(cap) == opp) {
            if (popcount6(st.mask[opp]) == 1) return 100000; // captures last enemy
            int opp_d = cheb_dist(m.to, opp);
            // Closer enemy piece to enemy's goal => much higher capture priority
            return 20000 + (5 - opp_d) * 3000;
        }
        // Friendly self-capture: useful when sacrificing a trailing piece
        int my_d  = cheb_dist(m.from, me);
        int cap_d = cheb_dist(m.to, me);
        return (cap_d >= my_d) ? 2000 : 1000;
    }

    int diff = std::abs(static_cast<int>(m.to) - static_cast<int>(m.from));
    int my_new_d = cheb_dist(m.to, me);
    int base = (diff == 6) ? 10000 : 5000;
    return base + (5 - my_new_d) * 400;
}

inline void sort_moves(const State& st, Move moves[6], int count) {
    int scores[6];
    for (int i = 0; i < count; ++i) {
        scores[i] = score_move_order(st, moves[i]);
    }
    for (int i = 1; i < count; ++i) {
        Move km = moves[i];
        int  ks = scores[i];
        int j = i - 1;
        while (j >= 0 && scores[j] < ks) {
            moves[j + 1]  = moves[j];
            scores[j + 1] = scores[j];
            --j;
        }
        moves[j + 1]  = km;
        scores[j + 1] = ks;
    }
}

// ============================================================
// Search Context & Core Expectiminimax / Star1 / Star2 Engine
// ============================================================
constexpr int MAX_SEARCH_PLY = 32;

struct SearchCtx {
    bool use_pruning = true;
    bool use_star2   = true;
    bool use_tt      = true;
    bool use_tb_1v1  = true;
    bool use_tb_2v1  = true;

    const NNUENetwork* nnue = nullptr;
    NNUEAcc            acc_red[MAX_SEARCH_PLY];
    NNUEAcc            acc_blue[MAX_SEARCH_PLY];

    bool has_deadline = false;
    std::chrono::steady_clock::time_point deadline;
    bool     aborted = false;
    uint64_t nodes   = 0;

    inline void init_root_acc(const State& st) {
        if (nnue != nullptr) {
            nnue_refresh_acc_net(*nnue, st, acc_red[0], acc_blue[0]);
        }
    }

    inline void push_move_acc(int ply, Move m, int8_t captured) {
        if (nnue != nullptr && ply + 1 < MAX_SEARCH_PLY) {
            const size_t bytes = static_cast<size_t>(nnue->h1) * sizeof(float);
            std::memcpy(acc_red[ply + 1].v, acc_red[ply].v, bytes);
            std::memcpy(acc_blue[ply + 1].v, acc_blue[ply].v, bytes);
            nnue_update_acc_net(*nnue, acc_red[ply + 1], acc_blue[ply + 1], m, captured);
        }
    }

    inline float eval_leaf(const State& st, int ply) const {
        if (nnue != nullptr) {
            return nnue_eval_stm_net(*nnue, st, acc_red[ply], acc_blue[ply]);
        }
        return eval_heuristic_stm(st);
    }

    inline bool check_timeout() {
        ++nodes;
        if (has_deadline && (nodes & 2047ULL) == 0) {
            if (std::chrono::steady_clock::now() >= deadline) {
                aborted = true;
            }
        }
        return aborted;
    }

    inline bool probe_endgame_tb(const State& st, float& out_val) const {
        int c0 = popcount6(st.mask[0]);
        int c1 = popcount6(st.mask[1]);
        if (use_tb_1v1 && c0 == 1 && c1 == 1) {
            int p_stm = -1, p_opp = -1;
            int b_stm = static_cast<int>(st.stm) * PIECES_SIDE;
            int b_opp = static_cast<int>(st.stm ^ 1u) * PIECES_SIDE;
            for (int i = 0; i < PIECES_SIDE; ++i) {
                if ((st.mask[st.stm] >> i) & 1) { p_stm = b_stm + i; break; }
            }
            for (int i = 0; i < PIECES_SIDE; ++i) {
                if ((st.mask[st.stm ^ 1u] >> i) & 1) { p_opp = b_opp + i; break; }
            }
            out_val = tb_1v1_lookup(st.pos[p_stm], st.pos[p_opp], st.stm);
            return true;
        }
        if (use_tb_2v1 && g_tb21.loaded && ((c0 == 2 && c1 == 1) || (c0 == 1 && c1 == 2))) {
            return tb_2v1_probe(st, out_val);
        }
        return false;
    }

    // Pure unpruned Expectiminimax (for T5 ground-truth verification)
    float search_chance_unpruned(State& st, int depth, int ply) {
        if (check_timeout()) return 0.5f;

        float tb_val = 0.0f;
        if (probe_endgame_tb(st, tb_val)) return tb_val;
        if (depth <= 0) return eval_leaf(st, ply);

        const DiceGroups& dg = get_chance_groups(st.mask[st.stm]);
        double sum_v = 0.0;
        for (uint8_t i = 0; i < dg.count; ++i) {
            double v = static_cast<double>(search_decision_unpruned(st, dg.groups[i], depth, ply));
            if (aborted) return 0.5f;
            sum_v += static_cast<double>(dg.groups[i].weight) * v;
        }
        return static_cast<float>(sum_v / 6.0);
    }

    float search_decision_unpruned(State& st, const DiceGroup& grp, int depth, int ply) {
        Move moves[6];
        int cnt = gen_group_moves(st, grp, moves);
        const uint8_t me  = st.stm;
        const uint8_t opp = static_cast<uint8_t>(me ^ 1u);
        const int goal_sq = (me == RED) ? RED_GOAL_SQ : BLUE_GOAL_SQ;

        float best = 0.0f;
        for (int i = 0; i < cnt; ++i) {
            Move m = moves[i];
            if (m.to == goal_sq) return 1.0f;
            int8_t cap = st.board[m.to];
            if (cap >= 0 && piece_side(cap) == opp && popcount6(st.mask[opp]) == 1) {
                return 1.0f;
            }
            Undo u;
            make_move(st, m, u);
            push_move_acc(ply, m, u.captured);
            float val = 1.0f - search_chance_unpruned(st, depth - 1, ply + 1);
            unmake_move(st, m, u);
            if (aborted) return 0.5f;
            if (val > best) best = val;
        }
        return best;
    }

    // Pruned Negamax Expectiminimax + Star1 + Star2 + Afterstate TT
    float search_chance(State& st, int depth, float alpha, float beta, int ply) {
        if (check_timeout()) return 0.5f;

        // 1. Exact endgame table lookup (1v1 lossless / optional 2v1)
        float tb_val = 0.0f;
        if (probe_endgame_tb(st, tb_val)) return tb_val;

        // 2. Leaf evaluation (strictly in [0.001f, 0.999f])
        if (depth <= 0) return eval_leaf(st, ply);

        // 3. Afterstate TT lookup (keyed ONLY by st.hash, never dice)
        if (use_tt) {
            const TTEntry& e = g_tt[st.hash & TT_MASK];
            if (e.flag != TT_EMPTY && e.key == st.hash && e.depth >= depth) {
                if (e.flag == TT_EXACT) {
                    return e.val;
                }
                if (e.flag == TT_LOWER) {
                    if (e.val >= beta) return e.val;
                    if (e.val > alpha) alpha = e.val;
                } else if (e.flag == TT_UPPER) {
                    if (e.val <= alpha) return e.val;
                    if (e.val < beta) beta = e.val;
                }
                if (alpha >= beta) {
                    return e.val;
                }
            }
        }

        const float alpha_0 = alpha;
        const float beta_0  = beta;
        const DiceGroups& dg = get_chance_groups(st.mask[st.stm]);

        constexpr double EPS_WIN = 1e-6;
        constexpr double TT_EPS  = 1e-5;

        // 4. Star2 probing (depth >= 3): probe ONLY the best-ordered move of each group
        if (use_star2 && depth >= 3 && beta_0 > 0.0f) {
            double sum_probe = 0.0;
            int    rem_w     = 6;
            bool   star2_ok  = true;

            const uint8_t me  = st.stm;
            const uint8_t opp = static_cast<uint8_t>(me ^ 1u);
            const int goal_sq = (me == RED) ? RED_GOAL_SQ : BLUE_GOAL_SQ;

            for (uint8_t i = 0; i < dg.count; ++i) {
                const auto& grp = dg.groups[i];
                const int w = grp.weight;
                rem_w -= w;

                Move moves[6];
                int cnt = gen_group_moves(st, grp, moves);
                sort_moves(st, moves, cnt);
                Move m = moves[0];

                float pv = 0.0f;
                if (m.to == goal_sq ||
                    (st.board[m.to] >= 0 && piece_side(st.board[m.to]) == opp &&
                     popcount6(st.mask[opp]) == 1)) {
                    pv = 1.0f;
                } else {
                    double raw_pA = (6.0 * static_cast<double>(beta_0) - sum_probe - static_cast<double>(rem_w)) / w;
                    double raw_pB = (6.0 * static_cast<double>(beta_0) - sum_probe) / w;
                    float pA = static_cast<float>(std::max(0.0, raw_pA - EPS_WIN));
                    float pB = static_cast<float>(std::min(1.0, raw_pB + EPS_WIN));
                    if (pB <= pA) pB = std::min(1.0f, pA + 1e-6f);

                    Undo u;
                    make_move(st, m, u);
                    push_move_acc(ply, m, u.captured);
                    float opp_v = search_chance(st, depth - 1, 1.0f - pB, 1.0f - pA, ply + 1);
                    unmake_move(st, m, u);
                    if (aborted) return 0.5f;
                    pv = 1.0f - opp_v;

                    if (pv <= pA && raw_pA > 0.0) {
                        star2_ok = false;
                        break;
                    }
                }

                sum_probe += static_cast<double>(w) * static_cast<double>(pv);
                if (sum_probe >= 6.0 * static_cast<double>(beta_0)) {
                    float lb = static_cast<float>(sum_probe / 6.0);
                    if (use_tt) tt_store(st.hash, depth, lb, TT_LOWER);
                    return lb;
                }
                if (sum_probe + static_cast<double>(rem_w) < 6.0 * static_cast<double>(beta_0)) {
                    star2_ok = false;
                    break;
                }
            }
            (void)star2_ok;
        }

        // 5. Star1 loop over equivalent dice groups
        double sum_v = 0.0;
        int    rem_w = 6;
        for (uint8_t i = 0; i < dg.count; ++i) {
            const auto& grp = dg.groups[i];
            const int w = grp.weight;
            rem_w -= w;

            double raw_A = (6.0 * static_cast<double>(alpha_0) - sum_v - static_cast<double>(rem_w)) / w;
            double raw_B = (6.0 * static_cast<double>(beta_0) - sum_v) / w;

            float A_i = static_cast<float>(std::max(0.0, raw_A - EPS_WIN));
            float B_i = static_cast<float>(std::min(1.0, raw_B + EPS_WIN));
            if (B_i <= A_i) B_i = std::min(1.0f, A_i + 1e-6f);

            float v_i = search_decision(st, grp, depth, A_i, B_i, ply);
            if (aborted) return 0.5f;

            sum_v += static_cast<double>(w) * static_cast<double>(v_i);

            if (sum_v + static_cast<double>(rem_w) <= 6.0 * static_cast<double>(alpha_0)) {
                float ub = static_cast<float>((sum_v + static_cast<double>(rem_w)) / 6.0);
                if (use_tt) tt_store(st.hash, depth, ub, TT_UPPER);
                return ub;
            }
            if (sum_v >= 6.0 * static_cast<double>(beta_0)) {
                float lb = static_cast<float>(sum_v / 6.0);
                if (use_tt) tt_store(st.hash, depth, lb, TT_LOWER);
                return lb;
            }
        }

        float E = static_cast<float>(sum_v / 6.0);
        if (use_tt) {
            uint8_t flag = TT_EXACT;
            if (E <= alpha_0 + static_cast<float>(TT_EPS) && alpha_0 > 0.0f) {
                flag = TT_UPPER;
            } else if (E >= beta_0 - static_cast<float>(TT_EPS) && beta_0 < 1.0f) {
                flag = TT_LOWER;
            }
            tt_store(st.hash, depth, E, flag);
        }
        return E;
    }

    // Decision node (NEVER reads or writes TT)
    float search_decision(State& st, const DiceGroup& grp, int depth, float alpha, float beta, int ply) {
        Move moves[6];
        int cnt = gen_group_moves(st, grp, moves);
        if (cnt <= 0) return 0.0f;

        const uint8_t me  = st.stm;
        const uint8_t opp = static_cast<uint8_t>(me ^ 1u);
        const int goal_sq = (me == RED) ? RED_GOAL_SQ : BLUE_GOAL_SQ;

        for (int i = 0; i < cnt; ++i) {
            Move m = moves[i];
            if (m.to == goal_sq) return 1.0f;
            int8_t cap = st.board[m.to];
            if (cap >= 0 && piece_side(cap) == opp && popcount6(st.mask[opp]) == 1) {
                return 1.0f;
            }
        }

        if (cnt > 1) sort_moves(st, moves, cnt);

        float best = -1.0f;
        float cur_alpha = alpha;

        for (int i = 0; i < cnt; ++i) {
            Move m = moves[i];
            Undo u;
            make_move(st, m, u);
            push_move_acc(ply, m, u.captured);
            float opp_v = search_chance(st, depth - 1, 1.0f - beta, 1.0f - cur_alpha, ply + 1);
            unmake_move(st, m, u);
            if (aborted) return 0.5f;

            float val = 1.0f - opp_v;
            if (val > best) {
                best = val;
                if (val > cur_alpha) {
                    cur_alpha = val;
                }
                if (val >= beta) {
                    return val;
                }
            }
        }
        return best;
    }
};

} // namespace

void clear_search_tt() {
    ensure_tt();
    std::fill(g_tt.begin(), g_tt.end(), TTEntry{0, 0.0f, -1, TT_EMPTY, 0});
    g_tt_gen = 1;
}

void new_search_generation() {
    ensure_tt();
    ++g_tt_gen;
    if (g_tt_gen == 0) {
        clear_search_tt();
    }
}

bool tb_2v1_load(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return false;

    TbFileHeader hdr{};
    ifs.read(reinterpret_cast<char*>(&hdr), sizeof(hdr));
    if (!ifs.good()) return false;
    if (hdr.magic != TB_MAGIC_2V1 || hdr.version != 1 || hdr.num_groups != TB_NUM_PAIR_GROUPS) {
        return false;
    }
    if (hdr.format != 0 && hdr.format != 1) return false;

    g_tb21.init_diag_map();
    size_t total = static_cast<size_t>(hdr.num_groups) * static_cast<size_t>(hdr.states_per_group);
    g_tb21.format     = hdr.format;
    g_tb21.diag_count = hdr.states_per_group;

    if (hdr.format == 0) {
        g_tb21.f32_2v1.resize(total);
        g_tb21.f32_1v2.resize(total);
        g_tb21.u16_2v1.clear();
        g_tb21.u16_1v2.clear();
        ifs.read(reinterpret_cast<char*>(g_tb21.f32_2v1.data()),
                 static_cast<std::streamsize>(total * sizeof(float)));
        ifs.read(reinterpret_cast<char*>(g_tb21.f32_1v2.data()),
                 static_cast<std::streamsize>(total * sizeof(float)));
    } else {
        g_tb21.u16_2v1.resize(total);
        g_tb21.u16_1v2.resize(total);
        g_tb21.f32_2v1.clear();
        g_tb21.f32_1v2.clear();
        ifs.read(reinterpret_cast<char*>(g_tb21.u16_2v1.data()),
                 static_cast<std::streamsize>(total * sizeof(uint16_t)));
        ifs.read(reinterpret_cast<char*>(g_tb21.u16_1v2.data()),
                 static_cast<std::streamsize>(total * sizeof(uint16_t)));
    }

    if (!ifs.good()) {
        g_tb21.loaded = false;
        return false;
    }
    g_tb21.loaded = true;
    return true;
}

bool tb_2v1_is_loaded() {
    return g_tb21.loaded;
}

bool tb_2v1_probe(const State& st, float& out_val) {
    if (!g_tb21.loaded) return false;

    const uint8_t me  = st.stm;
    const uint8_t opp = static_cast<uint8_t>(me ^ 1u);
    int c_me  = popcount6(st.mask[me]);
    int c_opp = popcount6(st.mask[opp]);

    auto get_sq = [&](int p) -> int {
        int sq = st.pos[p];
        return (me == RED) ? sq : rotate_sq_180(sq);
    };

    if (c_me == 2 && c_opp == 1) {
        int a = -1, b = -1, opp_p = -1;
        int bm = static_cast<int>(me) * PIECES_SIDE;
        int bo = static_cast<int>(opp) * PIECES_SIDE;
        for (int i = 0; i < PIECES_SIDE; ++i) {
            if ((st.mask[me] >> i) & 1) {
                if (a < 0) a = i;
                else b = i;
            }
            if ((st.mask[opp] >> i) & 1) opp_p = bo + i;
        }
        int r1 = get_sq(bm + a);
        int r2 = get_sq(bm + b);
        int bs = get_sq(opp_p);
        PairCanon pc = canonicalize_pair(a, b);
        if (pc.swapped) std::swap(r1, r2);
        int full = tb_spatial_2v1_index(r1, r2, bs);
        size_t off = static_cast<size_t>(pc.group) * g_tb21.diag_count +
                     static_cast<size_t>(g_tb21.full_to_diag[full]);
        out_val = (g_tb21.format == 0) ? g_tb21.f32_2v1[off]
                                       : dequantize_prob_u16(g_tb21.u16_2v1[off]);
        return true;
    }

    if (c_me == 1 && c_opp == 2) {
        int a = -1, b = -1, me_p = -1;
        int bm = static_cast<int>(me) * PIECES_SIDE;
        int bo = static_cast<int>(opp) * PIECES_SIDE;
        for (int i = 0; i < PIECES_SIDE; ++i) {
            if ((st.mask[me] >> i) & 1) me_p = bm + i;
            if ((st.mask[opp] >> i) & 1) {
                if (a < 0) a = i;
                else b = i;
            }
        }
        int rs = get_sq(me_p);
        int b1 = get_sq(bo + a);
        int b2 = get_sq(bo + b);
        PairCanon pc = canonicalize_pair(a, b);
        if (pc.swapped) std::swap(b1, b2);
        int full = tb_spatial_1v2_index(rs, b1, b2);
        size_t off = static_cast<size_t>(pc.group) * g_tb21.diag_count +
                     static_cast<size_t>(g_tb21.full_to_diag[full]);
        out_val = (g_tb21.format == 0) ? g_tb21.f32_1v2[off]
                                       : dequantize_prob_u16(g_tb21.u16_1v2[off]);
        return true;
    }
    return false;
}

float search_chance_fixed_depth(const State& st, int depth,
                                bool use_pruning, bool use_star2,
                                bool use_tt, bool use_tb_1v1,
                                uint64_t* out_nodes) {
    init_core();
    if (use_tt) ensure_tt();

    SearchCtx ctx;
    ctx.use_pruning = use_pruning;
    ctx.use_star2   = use_star2;
    ctx.use_tt      = use_tt;
    ctx.use_tb_1v1  = use_tb_1v1;
    ctx.use_tb_2v1  = false;

    State work = st;
    float v = use_pruning ? ctx.search_chance(work, depth, 0.0f, 1.0f, 0)
                          : ctx.search_chance_unpruned(work, depth, 0);
    if (out_nodes) *out_nodes = ctx.nodes;
    return v;
}

float search_root_fixed_depth(const State& st, int dice, int depth,
                              bool use_pruning, bool use_star2,
                              bool use_tt, bool use_tb_1v1,
                              Move& out_best,
                              uint64_t* out_nodes) {
    init_core();
    if (use_tt) ensure_tt();

    Move moves[6];
    int cnt = gen_legal_moves(st, dice, moves);
    if (cnt <= 0) {
        out_best = Move{0, 0, 0};
        return 0.0f;
    }

    const uint8_t me  = st.stm;
    const uint8_t opp = static_cast<uint8_t>(me ^ 1u);
    const int goal_sq = (me == RED) ? RED_GOAL_SQ : BLUE_GOAL_SQ;

    for (int i = 0; i < cnt; ++i) {
        Move m = moves[i];
        if (m.to == goal_sq ||
            (st.board[m.to] >= 0 && piece_side(st.board[m.to]) == opp &&
             popcount6(st.mask[opp]) == 1)) {
            out_best = m;
            if (out_nodes) *out_nodes = 1;
            return 1.0f;
        }
    }

    if (use_pruning && cnt > 1) sort_moves(st, moves, cnt);

    SearchCtx ctx;
    ctx.use_pruning = use_pruning;
    ctx.use_star2   = use_star2;
    ctx.use_tt      = use_tt;
    ctx.use_tb_1v1  = use_tb_1v1;
    ctx.use_tb_2v1  = false;

    State work = st;
    float best_v = -1.0f;
    float alpha  = 0.0f;
    out_best = moves[0];

    for (int i = 0; i < cnt; ++i) {
        Move m = moves[i];
        Undo u;
        make_move(work, m, u);
        float opp_v = use_pruning
                          ? ctx.search_chance(work, depth - 1, 0.0f, 1.0f - alpha, 1)
                          : ctx.search_chance_unpruned(work, depth - 1, 1);
        unmake_move(work, m, u);

        float val = 1.0f - opp_v;
        if (val > best_v) {
            best_v   = val;
            out_best = m;
            if (use_pruning && val > alpha) {
                alpha = val;
            }
        }
    }
    if (out_nodes) *out_nodes = ctx.nodes;
    return best_v;
}

SearchResult search_best_move(const State& st, int dice, const SearchConfig& cfg,
                              const NNUENetwork* override_net) {
    init_core();
    auto t0 = std::chrono::steady_clock::now();

    const NNUENetwork* active_nnue = nullptr;
    if (cfg.use_nnue) {
        if (override_net && override_net->loaded) {
            active_nnue = override_net;
        } else if (nnue_is_loaded()) {
            active_nnue = &nnue_global();
        }
    }

    SearchResult res{};
    Move moves[6];
    int cnt = gen_legal_moves(st, dice, moves);
    if (cnt <= 0) {
        return res;
    }

    const uint8_t me  = st.stm;
    const uint8_t opp = static_cast<uint8_t>(me ^ 1u);
    const int goal_sq = (me == RED) ? RED_GOAL_SQ : BLUE_GOAL_SQ;

    // Early exit 1: only 1 legal move
    if (cnt == 1) {
        res.best_move       = moves[0];
        res.completed_depth = 1;
        res.nodes           = 1;
        if (moves[0].to == goal_sq ||
            (st.board[moves[0].to] >= 0 && piece_side(st.board[moves[0].to]) == opp &&
             popcount6(st.mask[opp]) == 1)) {
            res.score        = 1.0f;
            res.exact_proven = true;
        } else {
            State tmp = st;
            Undo u;
            make_move(tmp, moves[0], u);
            float tb_v = 0.0f;
            if (cfg.use_tb_1v1 && popcount6(tmp.mask[0]) == 1 && popcount6(tmp.mask[1]) == 1) {
                SearchCtx dummy;
                dummy.use_tb_1v1 = true;
                dummy.use_tb_2v1 = false;
                dummy.probe_endgame_tb(tmp, tb_v);
                res.score = 1.0f - tb_v;
                res.exact_proven = (res.score == 0.0f || res.score == 1.0f);
            } else if (active_nnue != nullptr) {
                NNUEAcc ar{}, ab{};
                nnue_refresh_acc_net(*active_nnue, tmp, ar, ab);
                res.score = 1.0f - nnue_eval_stm_net(*active_nnue, tmp, ar, ab);
            } else {
                res.score = 1.0f - eval_heuristic_stm(tmp);
            }
        }
        res.elapsed_ms = std::chrono::duration<double, std::milli>(
                             std::chrono::steady_clock::now() - t0).count();
        return res;
    }

    // Early exit 2: immediate 1-step winning move at root
    for (int i = 0; i < cnt; ++i) {
        Move m = moves[i];
        if (m.to == goal_sq ||
            (st.board[m.to] >= 0 && piece_side(st.board[m.to]) == opp &&
             popcount6(st.mask[opp]) == 1)) {
            res.best_move       = m;
            res.score           = 1.0f;
            res.completed_depth = 1;
            res.nodes           = 1;
            res.exact_proven    = true;
            res.elapsed_ms      = std::chrono::duration<double, std::milli>(
                                      std::chrono::steady_clock::now() - t0).count();
            return res;
        }
    }

    if (cfg.use_tt) {
        new_search_generation();
    }

    sort_moves(st, moves, cnt);

    SearchCtx ctx;
    ctx.use_pruning = true;
    ctx.use_star2   = cfg.use_star2;
    ctx.use_tt      = cfg.use_tt;
    ctx.use_tb_1v1  = cfg.use_tb_1v1;
    ctx.use_tb_2v1  = cfg.use_tb_2v1;
    ctx.nnue        = active_nnue;

    if (cfg.time_limit_ms > 0) {
        int budget_ms = (cfg.time_limit_ms >= 300)
                            ? std::min(cfg.time_limit_ms - 150,
                                       static_cast<int>(cfg.time_limit_ms * 0.85))
                            : std::max(1, static_cast<int>(cfg.time_limit_ms * 0.85));
        ctx.has_deadline = true;
        ctx.deadline     = t0 + std::chrono::milliseconds(budget_ms);
    }

    Move  best_move_overall  = moves[0];
    float best_score_overall = 0.0f;
    int   completed_depth    = 0;

    int max_d = std::max(1, std::min(cfg.max_depth, MAX_SEARCH_PLY - 2));
    State work = st;
    ctx.init_root_acc(work);

    for (int depth = 1; depth <= max_d; ++depth) {
        if (completed_depth > 0) {
            for (int i = 1; i < cnt; ++i) {
                if (moves[i] == best_move_overall) {
                    std::swap(moves[0], moves[i]);
                    break;
                }
            }
        }

        bool saved_deadline = ctx.has_deadline;
        if (depth == 1) ctx.has_deadline = false;

        float iter_best_val  = -1.0f;
        Move  iter_best_move = moves[0];
        float alpha          = 0.0f;
        ctx.aborted          = false;

        for (int i = 0; i < cnt; ++i) {
            Move m = moves[i];
            Undo u;
            make_move(work, m, u);
            ctx.push_move_acc(0, m, u.captured);
            float opp_v = ctx.search_chance(work, depth - 1, 0.0f, 1.0f - alpha, 1);
            unmake_move(work, m, u);

            if (ctx.aborted) break;

            float val = 1.0f - opp_v;
            if (val > iter_best_val) {
                iter_best_val  = val;
                iter_best_move = m;
                if (val > alpha) alpha = val;
            }
            if (val == 1.0f) {
                break;
            }
        }

        ctx.has_deadline = saved_deadline;

        if (ctx.aborted) {
            break;
        }

        best_move_overall  = iter_best_move;
        best_score_overall = iter_best_val;
        completed_depth    = depth;

        if (best_score_overall == 1.0f) {
            res.exact_proven = true;
            break;
        }

        if (ctx.has_deadline && std::chrono::steady_clock::now() >= ctx.deadline) {
            break;
        }
    }

    res.best_move       = best_move_overall;
    res.score           = best_score_overall;
    res.completed_depth = completed_depth;
    res.nodes           = ctx.nodes;
    res.exact_proven    = (best_score_overall == 1.0f || best_score_overall == 0.0f);
    res.elapsed_ms      = std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - t0).count();
    return res;
}

SearchResult search_by_difficulty(const State& st, int dice, Difficulty diff,
                                  int time_limit_ms) {
    SearchConfig cfg{};
    switch (diff) {
        case Difficulty::EASY:
            cfg.max_depth     = 1;
            cfg.time_limit_ms = 0;
            cfg.use_star2     = false;
            cfg.use_tt        = false;
            cfg.use_tb_1v1    = false;
            cfg.use_tb_2v1    = false;
            break;
        case Difficulty::MEDIUM:
            cfg.max_depth     = 3;
            cfg.time_limit_ms = std::min(time_limit_ms, 300);
            cfg.use_star2     = false;
            cfg.use_tt        = true;
            cfg.use_tb_1v1    = true;
            cfg.use_tb_2v1    = false;
            break;
        case Difficulty::HARD:
            cfg.max_depth     = 5;
            cfg.time_limit_ms = std::min(time_limit_ms, 500);
            cfg.use_nnue      = nnue_is_loaded();
            cfg.use_star2     = true;
            cfg.use_tt        = true;
            cfg.use_tb_1v1    = true;
            cfg.use_tb_2v1    = false;
            break;
        case Difficulty::ULTIMATE:
        default:
            cfg.max_depth     = 16;
            cfg.time_limit_ms = time_limit_ms;
            cfg.use_nnue      = nnue_is_loaded();
            cfg.use_star2     = true;
            cfg.use_tt        = true;
            cfg.use_tb_1v1    = true;
            cfg.use_tb_2v1    = true;
            break;
    }
    return search_best_move(st, dice, cfg);
}

} // namespace ewn
// ---------- END src/core/search.cpp ----------

// ---------- BEGIN src/botzone/protocol.cpp ----------
namespace ewn {
namespace botzone {

namespace {

// ============================================================
// Lightweight RFC-8259 compliant pure C++17 JSON DOM parser
// Zero external dependencies; identical behavior locally and on Botzone.
// ============================================================
struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };

    Type                              type = Type::Null;
    bool                              bval = false;
    double                            nval = 0.0;
    std::string                       sval;
    std::vector<JsonValue>            aval;
    std::map<std::string, JsonValue>  oval;

    bool is_null()   const { return type == Type::Null; }
    bool is_bool()   const { return type == Type::Bool; }
    bool is_number() const { return type == Type::Number; }
    bool is_string() const { return type == Type::String; }
    bool is_array()  const { return type == Type::Array; }
    bool is_object() const { return type == Type::Object; }

    const JsonValue* get(const std::string& key) const {
        if (type != Type::Object) return nullptr;
        auto it = oval.find(key);
        return (it != oval.end()) ? &it->second : nullptr;
    }

    int as_int(int fallback = 0) const {
        if (type == Type::Number) return static_cast<int>(std::llround(nval));
        if (type == Type::String) {
            try { return std::stoi(sval); } catch (...) {}
        }
        return fallback;
    }

    double as_double(double fallback = 0.0) const {
        if (type == Type::Number) return nval;
        if (type == Type::String) {
            try { return std::stod(sval); } catch (...) {}
        }
        return fallback;
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& s) : str_(s), pos_(0) {}

    bool parse(JsonValue& out, std::string& err) {
        skip_ws();
        if (!parse_value(out, err)) return false;
        skip_ws();
        if (pos_ != str_.size()) {
            err = "Unexpected trailing characters in JSON.";
            return false;
        }
        return true;
    }

private:
    const std::string& str_;
    size_t             pos_;

    void skip_ws() {
        while (pos_ < str_.size() &&
               std::isspace(static_cast<unsigned char>(str_[pos_]))) {
            ++pos_;
        }
    }

    bool parse_value(JsonValue& out, std::string& err) {
        skip_ws();
        if (pos_ >= str_.size()) {
            err = "Unexpected end of JSON input.";
            return false;
        }
        char c = str_[pos_];
        if (c == '{') return parse_object(out, err);
        if (c == '[') return parse_array(out, err);
        if (c == '"') {
            out.type = JsonValue::Type::String;
            return parse_string(out.sval, err);
        }
        if (c == 't') return parse_literal("true", JsonValue::Type::Bool, true, out, err);
        if (c == 'f') return parse_literal("false", JsonValue::Type::Bool, false, out, err);
        if (c == 'n') return parse_literal("null", JsonValue::Type::Null, false, out, err);
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            return parse_number(out, err);
        }
        err = std::string("Unexpected JSON token: ") + c;
        return false;
    }

    bool parse_literal(const char* lit, JsonValue::Type t, bool bv,
                       JsonValue& out, std::string& err) {
        size_t len = std::strlen(lit);
        if (str_.compare(pos_, len, lit) != 0) {
            err = std::string("Expected literal: ") + lit;
            return false;
        }
        pos_ += len;
        out.type = t;
        out.bval = bv;
        return true;
    }

    bool parse_number(JsonValue& out, std::string& err) {
        size_t start = pos_;
        if (str_[pos_] == '-') ++pos_;
        if (pos_ >= str_.size() || !std::isdigit(static_cast<unsigned char>(str_[pos_]))) {
            err = "Invalid JSON number.";
            return false;
        }
        while (pos_ < str_.size() && std::isdigit(static_cast<unsigned char>(str_[pos_]))) ++pos_;
        if (pos_ < str_.size() && str_[pos_] == '.') {
            ++pos_;
            while (pos_ < str_.size() && std::isdigit(static_cast<unsigned char>(str_[pos_]))) ++pos_;
        }
        if (pos_ < str_.size() && (str_[pos_] == 'e' || str_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < str_.size() && (str_[pos_] == '+' || str_[pos_] == '-')) ++pos_;
            while (pos_ < str_.size() && std::isdigit(static_cast<unsigned char>(str_[pos_]))) ++pos_;
        }
        char* endptr = nullptr;
        double v = std::strtod(str_.c_str() + start, &endptr);
        if (endptr != str_.c_str() + pos_) {
            err = "Failed to parse JSON number.";
            return false;
        }
        out.type = JsonValue::Type::Number;
        out.nval = v;
        return true;
    }

    bool parse_string(std::string& out, std::string& err) {
        if (pos_ >= str_.size() || str_[pos_] != '"') {
            err = "Expected '\"' at start of string.";
            return false;
        }
        ++pos_;
        out.clear();
        while (pos_ < str_.size()) {
            char c = str_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= str_.size()) {
                    err = "Unterminated escape sequence in string.";
                    return false;
                }
                char esc = str_[pos_++];
                switch (esc) {
                    case '"':  out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/':  out.push_back('/'); break;
                    case 'b':  out.push_back('\b'); break;
                    case 'f':  out.push_back('\f'); break;
                    case 'n':  out.push_back('\n'); break;
                    case 'r':  out.push_back('\r'); break;
                    case 't':  out.push_back('\t'); break;
                    case 'u': {
                        if (pos_ + 4 > str_.size()) {
                            err = "Invalid \\u escape.";
                            return false;
                        }
                        unsigned int cp = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = str_[pos_++];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= static_cast<unsigned int>(h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned int>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned int>(h - 'A' + 10);
                            else { err = "Invalid hex in \\u escape."; return false; }
                        }
                        if (cp < 0x80) {
                            out.push_back(static_cast<char>(cp));
                        } else if (cp < 0x800) {
                            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        } else {
                            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        }
                        break;
                    }
                    default:
                        err = "Unknown escape sequence.";
                        return false;
                }
            } else {
                out.push_back(c);
            }
        }
        err = "Unterminated JSON string.";
        return false;
    }

    bool parse_array(JsonValue& out, std::string& err) {
        ++pos_; // skip '['
        out.type = JsonValue::Type::Array;
        out.aval.clear();
        skip_ws();
        if (pos_ < str_.size() && str_[pos_] == ']') {
            ++pos_;
            return true;
        }
        while (true) {
            JsonValue elem;
            if (!parse_value(elem, err)) return false;
            out.aval.push_back(std::move(elem));
            skip_ws();
            if (pos_ >= str_.size()) {
                err = "Unterminated JSON array.";
                return false;
            }
            if (str_[pos_] == ']') {
                ++pos_;
                return true;
            }
            if (str_[pos_] != ',') {
                err = "Expected ',' or ']' in JSON array.";
                return false;
            }
            ++pos_;
        }
    }

    bool parse_object(JsonValue& out, std::string& err) {
        ++pos_; // skip '{'
        out.type = JsonValue::Type::Object;
        out.oval.clear();
        skip_ws();
        if (pos_ < str_.size() && str_[pos_] == '}') {
            ++pos_;
            return true;
        }
        while (true) {
            skip_ws();
            std::string key;
            if (!parse_string(key, err)) return false;
            skip_ws();
            if (pos_ >= str_.size() || str_[pos_] != ':') {
                err = "Expected ':' after JSON object key.";
                return false;
            }
            ++pos_;
            JsonValue val;
            if (!parse_value(val, err)) return false;
            out.oval[std::move(key)] = std::move(val);
            skip_ws();
            if (pos_ >= str_.size()) {
                err = "Unterminated JSON object.";
                return false;
            }
            if (str_[pos_] == '}') {
                ++pos_;
                return true;
            }
            if (str_[pos_] != ',') {
                err = "Expected ',' or '}' in JSON object.";
                return false;
            }
            ++pos_;
        }
    }
};

int parse_time_limit_ms(const JsonValue* val, int default_ms) {
    if (!val || val->is_null()) return default_ms;
    double raw = val->as_double(-1.0);
    if (raw <= 0.0) return default_ms;
    // Botzone normally reports time_limit in seconds (e.g., 1, 2, 1.0).
    // If a test harness passes milliseconds (> 60), honor it directly.
    if (raw <= 60.0) {
        return std::max(50, static_cast<int>(std::llround(raw * 1000.0)));
    }
    return std::max(50, static_cast<int>(std::llround(raw)));
}

} // namespace

bool parse_botzone_input(const std::string& json_line, BotzoneRequest& out_req,
                         std::string& err_msg) {
    init_core();
    JsonValue root;
    JsonParser parser(json_line);
    if (!parser.parse(root, err_msg)) {
        return false;
    }
    if (!root.is_object()) {
        err_msg = "Root JSON value must be an object.";
        return false;
    }

    out_req = BotzoneRequest{};

    // Extract current request object:
    // Standard Botzone mode: {"requests":[...], "responses":[...], "time_limit":..., "memory_limit":...}
    // Keep-running subsequent turn mode: direct request object {"phase":...}
    const JsonValue* req_ptr = nullptr;
    JsonValue parsed_string_req;

    const JsonValue* reqs = root.get("requests");
    if (reqs && reqs->is_array() && !reqs->aval.empty()) {
        size_t turn_idx = 0;
        const JsonValue* resps = root.get("responses");
        if (resps && resps->is_array()) {
            turn_idx = resps->aval.size();
        }
        if (turn_idx >= reqs->aval.size()) {
            turn_idx = reqs->aval.size() - 1;
        }
        out_req.turn_index = static_cast<int>(turn_idx);
        req_ptr = &reqs->aval[turn_idx];
    } else if (root.get("phase") != nullptr) {
        req_ptr = &root;
    } else {
        err_msg = "Missing 'requests' array or direct 'phase' object in Botzone input.";
        return false;
    }

    // Handle stringified JSON request if present
    if (req_ptr->is_string()) {
        JsonParser sub_parser(req_ptr->sval);
        if (!sub_parser.parse(parsed_string_req, err_msg)) {
            return false;
        }
        req_ptr = &parsed_string_req;
    }

    if (!req_ptr->is_object()) {
        err_msg = "Active request entry is not a JSON object.";
        return false;
    }

    const JsonValue* phase_v = req_ptr->get("phase");
    if (!phase_v || !phase_v->is_string()) {
        err_msg = "Missing string 'phase' field in request.";
        return false;
    }

    const JsonValue* color_v = req_ptr->get("color");
    if (!color_v) {
        err_msg = "Missing 'color' field in request.";
        return false;
    }
    int color = color_v->as_int(-1);
    if (color != 0 && color != 1) {
        err_msg = "Invalid 'color' field (must be 0 or 1).";
        return false;
    }
    out_req.color = static_cast<uint8_t>(color);

    // Dynamic time_limit & memory_limit
    int default_ms = (phase_v->sval == "layout" && out_req.turn_index == 0) ? 2000 : 1000;
    const JsonValue* tl = root.get("time_limit");
    if (!tl) tl = req_ptr->get("time_limit");
    out_req.time_limit_ms = parse_time_limit_ms(tl, default_ms);

    const JsonValue* ml = root.get("memory_limit");
    if (!ml) ml = req_ptr->get("memory_limit");
    if (ml && !ml->is_null()) {
        int mem = ml->as_int(256);
        if (mem > 0) out_req.memory_limit_mb = mem;
    }

    if (phase_v->sval == "layout") {
        out_req.phase = RequestPhase::LAYOUT;
        return true;
    }

    if (phase_v->sval == "move") {
        out_req.phase = RequestPhase::MOVE;

        const JsonValue* dice_v = req_ptr->get("dice");
        if (!dice_v) {
            err_msg = "Missing 'dice' field in move request.";
            return false;
        }
        int dice = dice_v->as_int(0);
        if (dice < 1 || dice > 6) {
            err_msg = "Invalid 'dice' value (must be 1..6).";
            return false;
        }
        out_req.dice = dice;

        if (const JsonValue* oc = req_ptr->get("opp_code")) out_req.opp_code = oc->as_int(-1);
        if (const JsonValue* rc = req_ptr->get("red_code")) out_req.red_code = rc->as_int(-1);
        if (const JsonValue* bc = req_ptr->get("blue_code")) out_req.blue_code = bc->as_int(-1);

        const JsonValue* board_v = req_ptr->get("board");
        if (!board_v || !board_v->is_array() || board_v->aval.size() != BOARD_SIZE) {
            err_msg = "Invalid or missing 5x5 'board' matrix.";
            return false;
        }

        int8_t board_25[NUM_SQUARES];
        std::memset(board_25, -1, sizeof(board_25));

        for (int x_bz = 0; x_bz < BOARD_SIZE; ++x_bz) {
            const JsonValue& row_v = board_v->aval[x_bz];
            if (!row_v.is_array() || row_v.aval.size() != BOARD_SIZE) {
                err_msg = "Invalid row in 5x5 'board' matrix.";
                return false;
            }
            for (int y_bz = 0; y_bz < BOARD_SIZE; ++y_bz) {
                int cell = row_v.aval[y_bz].as_int(99);
                int8_t p = bz_cell_to_piece(cell);
                if (p == -2) {
                    err_msg = "Invalid piece value in Botzone board matrix.";
                    return false;
                }
                board_25[bz_to_sq(x_bz, y_bz)] = p;
            }
        }

        if (!build_state_from_board(out_req.state, board_25, out_req.color)) {
            err_msg = "Duplicate or invalid pieces while constructing State from board.";
            return false;
        }
        return true;
    }

    err_msg = "Unknown phase: " + phase_v->sval;
    return false;
}

std::string format_layout_response(int code) {
    std::ostringstream oss;
    oss << "{\"response\":{\"code\":" << code << "}}";
    return oss.str();
}

std::string format_layout_array_response(const int layout[6]) {
    std::ostringstream oss;
    oss << "{\"response\":{\"layout\":[";
    for (int i = 0; i < 6; ++i) {
        if (i > 0) oss << ",";
        oss << layout[i];
    }
    oss << "]}}";
    return oss.str();
}

std::string format_move_response(Move m) {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    sq_to_bz(m.from, x0, y0);
    sq_to_bz(m.to, x1, y1);
    std::ostringstream oss;
    oss << "{\"response\":{\"x0\":" << x0
        << ",\"y0\":" << y0
        << ",\"x1\":" << x1
        << ",\"y1\":" << y1 << "}}";
    return oss.str();
}

std::string handle_botzone_line(const std::string& json_line, uint64_t opening_seed) {
    BotzoneRequest req{};
    std::string err;
    if (!parse_botzone_input(json_line, req, err)) {
        return "{\"response\":{},\"debug\":\"" + err + "\"}";
    }

    if (req.phase == RequestPhase::LAYOUT) {
        int code = sample_opening_code(req.color, opening_seed);
        return format_layout_response(code);
    }

    SearchConfig cfg{};
    cfg.max_depth     = 16;
    cfg.time_limit_ms = req.time_limit_ms;
    cfg.use_nnue      = nnue_is_loaded();
    cfg.use_star2     = true;
    cfg.use_tb_1v1    = true;
    cfg.use_tb_2v1    = true;
    cfg.use_tt        = true;

    SearchResult sr = search_best_move(req.state, req.dice, cfg);
    return format_move_response(sr.best_move);
}

} // namespace botzone
} // namespace ewn
// ---------- END src/botzone/protocol.cpp ----------

// ---------- BEGIN src/botzone/main_botzone.cpp ----------
int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);

    ewn::init_core();
    ewn::nnue_init_from_embedded();

    // Optional Botzone data/ 2v1 endgame table (gracefully falls back to embedded 1v1 table)
    ewn::tb_2v1_load("data/tb_2v1_u16.tb");

    std::string line;
#ifdef EWN_BOTZONE_KEEP_RUNNING
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        std::cout << ewn::botzone::handle_botzone_line(line) << "\n"
                  << ">>>BOTZONE_REQUEST_KEEP_RUNNING<<<\n"
                  << std::flush;
    }
#else
    // Standard single-turn Botzone JSON execution mode
    std::string input;
    while (std::getline(std::cin, line)) {
        if (!line.empty()) {
            input = line;
            break;
        }
    }
    if (!input.empty()) {
        std::cout << ewn::botzone::handle_botzone_line(input) << "\n" << std::flush;
    }
#endif
    return 0;
}
// ---------- END src/botzone/main_botzone.cpp ----------

