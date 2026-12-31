// ============================================================
// Auto-generated single-file Botzone submission (EinStein V2 C++17)
// Packed by tools/pack_botzone.py — DO NOT EDIT DIRECTLY
// ============================================================

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("O3")
#endif

#include <algorithm>
#include <array>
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

// Evaluation range isolation (Design2.md Section 4.1):
// Non-terminal static/NNUE evals strictly clamped in [1e-5, 1 - 1e-5].
// Exact 0.0f / 1.0f are reserved exclusively for mathematically proven loss / win.
constexpr float EVAL_MIN = 1e-5f;
constexpr float EVAL_MAX = 1.0f - 1e-5f;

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
    uint8_t   count; // 1..6 (sorted by descending weight)
};

// Per-piece dice profile under a 6-bit alive mask (Design2.md Section 5.2):
//   forced in [1..6]: dice outcomes where this piece is the ONLY movable piece
//   choice in [0..4]: dice outcomes where this piece is one of TWO movable pieces
//   profile_id in [0..15]: exact bijective index over the 16 valid (forced, choice) pairs
//   (0..15 for alive piece; 255 for dead piece)
struct PieceDiceProfile {
    uint8_t forced;
    uint8_t choice;
    uint8_t profile_id;
};

constexpr int NUM_DICE_PROFILES = 16;

enum class Difficulty : int {
    EASY     = 1, // Greedy 1-ply heuristic
    MEDIUM   = 2, // Heuristic Expectiminimax depth 3
    HARD     = 3, // Deeper iterative heuristic + Star2 + 1v1 TB (NNUE slot for stage 4)
    ULTIMATE = 4  // Full iterative Expectiminimax + Star1/Star2 + TT + 1v1/2v1 TB
};

struct SearchConfig {
    int   max_depth             = 12;
    int   time_limit_ms         = 850;
    bool  use_nnue              = false;
    bool  use_race_eval         = false; // Optional pure Race-CDF leaf eval (fallback / ablation)
    bool  use_star2             = true;
    bool  use_per_piece         = true;  // Depth-1 per-piece factoring (bit-exact)
    bool  use_tb_1v1            = true;
    bool  use_tb_2v1            = true;
    bool  use_tb_k4             = true;  // Complete k<=4 endgame table (1v1/2v1/1v2/3v1/1v3/2v2)
    bool  use_opening_book      = false; // Optional k>=10 deep opening book (online Botzone/CLI only)
    bool  use_tt                = true;
    bool  use_canon8_tt         = false; // False = O(1) incremental Zobrist TT (faster in single search tree)
    bool  use_canon8_eval_cache = false; // False = O(1) incremental Zobrist evalCache (single-pass canon8 on miss)
    bool  use_eval_cache        = true;  // 16 MB direct-mapped leaf evalCache
    bool  use_mpc               = false; // Online-only approximate pruning (disabled in Phase 1-3 & offline)
    int   mpc_preset            = 0;     // 0=FAST_P005, 1=BAL_P005, 2=FAST_P002 (Phase 4D calibrated tables)
    float mpc_margin_scale      = 1.0f;  // Margin multiplier for heavy-tail quantile safety ablation
    bool  strict_exact_depth_tt = false; // If true, TT cutoff requires e.depth == depth (offline/MPC calibration)

    // Phase 4B exact search & clock controls (all keep strict T5 == 0.0)
    bool  use_aspiration        = true;  // Root aspiration window for depth >= 4
    float aspiration_delta      = 0.06f; // Initial half-window delta (best in Phase 4B d=5 ablation)
    bool  use_root_pvs          = true;  // Root PVS/Scout narrow probe + full re-search on i >= 1
    bool  use_internal_pvs      = false; // Disabled: Expectiminimax window dilation adds ~1.1% re-search overhead
    bool  use_eval_cache_order  = true;  // Probe evalCache (0 extra NNUE evals) for move ordering
    bool  use_history_order     = true;  // Per-piece history heuristic for move ordering
    int   hard_budget_ms_1s     = 840;   // Safe 1s hard budget (160 ms jitter margin on Botzone)
    int   soft_cutoff_mode      = 3;     // 0=fixed 65%, 1=balanced EBF, 2=sprint EBF, 3=strict waste-cutting EBF
};

enum class SearchStopReason : uint8_t {
    NONE          = 0,
    SINGLE_MOVE   = 1,
    IMMEDIATE_WIN = 2,
    ALL_TB_EXACT  = 3,
    EXACT_PROVEN  = 4,
    MAX_DEPTH     = 5,
    SOFT_BUDGET   = 6,
    HARD_TIMEOUT  = 7,
    OPENING_BOOK  = 8
};

struct SearchResult {
    Move             best_move{0, 0, 0};
    float            score           = 0.5f;
    int              completed_depth = 0;
    int              attempted_depth = 0;
    uint64_t         nodes           = 0;
    uint64_t         leaf_evals      = 0;
    uint64_t         tt_hits         = 0;
    uint64_t         eval_cache_hits = 0;
    uint64_t         tb_hits         = 0;
    uint64_t         star2_cutoffs   = 0;
    uint64_t         mpc_probes      = 0;
    uint64_t         mpc_cutoffs     = 0;
    uint64_t         aborted_nodes   = 0;
    double           elapsed_ms      = 0.0;
    bool             exact_proven    = false;
    SearchStopReason stop_reason     = SearchStopReason::NONE;
    uint8_t          root_move_count = 0;
    Move             root_moves[6]{};
    float            root_move_q[6]{};
};

} // namespace ewn
// ---------- END src/core/types.h ----------

// ---------- BEGIN src/core/dice_table.h ----------
namespace ewn {

void init_dice_table();

// dice in [1, 6], mask in [1, 63]
PiecePair get_movable_pieces(uint8_t mask, int dice);

// mask in [1, 63]; groups are sorted in descending order of weight (e.g. w=3,2,1)
const DiceGroups& get_chance_groups(uint8_t mask);

// Fraction of dice (0..1) that allow moving piece idx0 (0..5) under mask
float get_piece_coverage(uint8_t mask, int idx0);

// Exact (forced_dice in [1..6], choice_dice in [0..4], profile_id in [0..15])
// for alive piece idx0 under 6-bit mask. Returns {0, 0, 255} if dead.
PieceDiceProfile get_piece_dice_profile(uint8_t mask, int idx0);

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

// ---------- BEGIN src/core/race_table.h ----------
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
// ---------- END src/core/race_table.h ----------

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
State flip_state_numbers(const State& st, uint8_t side);

// 8-way exact canonicalization for Chance Afterstate nodes (Design2.md Section 3.2 & 4.1):
//   - Perspective normalization to stm=RED (180-deg rotation when stm==BLUE)
//   - Invariant under: diag mirror x Red number flip x Blue number flip (order-8 group)
//   - NEVER use for Decision nodes with a fixed dice!
uint64_t compute_canon8_hash(const State& st);
State    canonicalize_state_8way(const State& st);
void     canonicalize_pos_8way(const State& st, int8_t out_pos[NUM_PIECES],
                               uint8_t& out_mask_r, uint8_t& out_mask_b);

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

// ---------- BEGIN src/core/tb_k4_reader.h ----------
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
// ---------- END src/core/tb_k4_reader.h ----------

// ---------- BEGIN src/core/opening_book.h ----------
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
// ---------- END src/core/opening_book.h ----------

// ---------- BEGIN src/core/nn_features_v2.h ----------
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
// ---------- END src/core/nn_features_v2.h ----------

// ---------- BEGIN src/core/nn_weights_embed.h ----------
// Auto-generated by train/export_student_v2.py
// Student NNUE V2 (proto_b, version=3): H1=64, H2=32, H3=16, sparse=3403, dense=24, w1_bits=16, w_race=0.3453, params=221250, raw=442984 B, base85=553730 B

namespace ewn {

constexpr bool     NNUE_EMBED_AVAILABLE = true;
constexpr int      NNUE_EMBED_H1        = 64;
constexpr int      NNUE_EMBED_H2        = 32;
constexpr int      NNUE_EMBED_ACT       = 1;
constexpr int      NNUE_EMBED_BUCKETS   = 1;
constexpr uint32_t NNUE_EMBED_B85_LEN   = 553730u;
constexpr uint32_t NNUE_EMBED_RAW_LEN   = 442984u;

constexpr char NNUE_EMBED_B85[] =
    "78?TX!rr<$5QDo,!<E`3!WW3#&-)\\19+:k$(]XO9EQ,.G$NSo\\WrV5\\493>\"li1Mr$32OU^Aq45qZ\"J4,62ldr;Qs\"/HRj2g&R`E"
    "m/N+H,62`a,lfCppAa[_fDebK0E?e+&HGf1&ceC#CB421$34B4Z2ah'C]I'-;?0/dec.T/li0oaU&U,P(B>!Hdf@&\\PQ*WCec.H+"
    "('#T[aoD&6;ZJ$B\\c5e4>Q>H<p&>U(%0-_8g\\s&0/HGJCYlBph9EP\"hXT=^e!!&ep^].%/.0*6GC]O811]X$FG6!?s]DjD]6NBOS"
    "H2t>PHN8-eaT&4=M?$!D=ob#lf)SbMOT.lPE<#8'56/V$W;jX44oe=X*rmD`!rrN**rrtRHiQqBj8ZgnVZ6u&kPl%m8H<9#C]C^?"
    "\"TSl/cMf6o%07ROoDhkjgAeGYGQ7mI9*\"\\c2?53,?3#f]@fXaQ[/[Q6r;Ug;56.2Q=obE!p&?WDq#=@p?i^'(U&b&iN;nP2Z2Zue"
    "JH/.?K`A+Q]`9D[ci=(H+93/Wb5^Z)GlSfa1B3.1?3&IS`rA@*ir>>E_>aoD'*,69\"TP4sOT<#nX8d8@G5k,6T)]o4l2N^C,QKq,"
    "_>b,J8c[-:9`WT@/cWrm;ul@dW;i:ca8[Ic&-/p6-3+5Nli5N7nc.eQM>uZ:DZ@`XQiEcZgAi;qa8kZ.!<@lSh>cC4ci7GR>5hn0"
    "0ECbFDZD-ciVj/aIK(Ah<reupd/Wh>'*)5:?2t62;uhmV/HFB%>6(>sTE5&lD#Y:O+9+b0HN5u)S,Xi8_uHA/&cceLFoThg:]U%d"
    "`rE(>,61C:kPlq15ldb\\_Z+TWdf.Sm0`n`^]`3-TPQ+\\aL&WV%0*1hIIK7OkI/qju5QJ@qn,@##OT4#62upGe;uXB2PQGt-B`a7n"
    "nc'.$p]&24aoKK^#QXDp]Dn5rf)M0=NW6Nf-NMWqAcVf0df<nX=TAd0d/^NRpA]%1+oj(m'EDnK*<4=a=9*%8M>q5gE;qishZ#80"
    "iW&fTi;_R3,QTFr#QUq+d/`&'8H98%hYr<16iSA2)?@;HGlDCZQN:[u%fp&;dJngu;?0f!^];7Or;X&%_Z(2I'`[Y%KE%&6;#mg\""
    "6NH`X=oL/U)ur)$QN0ARcMuc$Q2h^$])N0>Y5aR`1B@RXQN,D5GQ6Ft$3@@2.0.<dcN%8N*!$KK0E>2TJcI_/p]\"=qT`&^,f)J8@"
    "\"oo;:M#ZH7jo>bhhuEWRH2j94G5t_F4TM5V)umSNQ2_s+EW;(\"`r8s<p]!GX*WTdPVu=R6-ido[D?*')V#LMrC]Ml_)?8%`Q2cL<"
    "[K&;g,lm30B`OJ!OTG\"Prr;!W^]4Q=S,b#<m/U)bWrP'X2uo3B:&UU^]E$I]AH/8%hZ*0Hqu:d<A,u<&>lV&.&cj!Pdf=dqs8T2\""
    "Y5c?;5laFVlMmXZ2ZLAhkPlM&pAQB=%KOEGci?E5rr,Xmc2]j(]Dk1sE<%6bSc@jQq>Xe%\"oobFFT@g0/-&BEh>a/JZ2L-lB)i2<"
    "m/X-cScL8?S,TkreGg6amf10(kl&d/ZiYRR7fWPi4oc`*p&Jt1A,sCE,629TcMn1Ml2N(26iVZ9T)d:=q>YjCS,g\\1`;g;H\"ouR@"
    "#6=f'^]6(g=9+ci`W%grp&HQBec*MelMfB7C&i8Sm/I@lpA`D;M#Uc\\(BA^\\l2U_]=T@^eL&UoJ)?3#(q>\\51-iW3/ZiN>hhZ#b="
    "<rfH(JH.2#^&R^(#QNf`g&G[bU&PZ)gAb@WAH:roZi>d\\)uUNOPQ5P\"1&nZ]ec1$r0E<L#I/s0EU&T69D?-.)+TNP`Rf4c99`IZa"
    ";u`Nj.KK&>+TCF$A,u#s>l]i`*<?'<OoOtOS,b,?m/KER56('O4TH<!!<6(\"[K$:,ao?hh<WMgmN;g6c_uG)aFoVUF1]R=O7/rGN"
    "GQ6Fu?iEb\"?NA.H^]\"<7FT4Z,nc3>&J,lnT`rM2%5QIea9`OM[_#E!cRK+3+QiENSG5n*4[Jae>p&C*Qo`3_F#Q\\]>&H3%;rVjY5"
    "p]#L>nc#![])c:=h#:OY0E?:r`W+<b:B5)/S,ZjrH2hOZ3<.>*\\,NE.NrUd4TDl+rlhed'O8t@B3WNCaAH1$UT)J$T('%/1b5flh"
    "P5gI?`r<.Ai;N*DSc=`M&-/C(ZiE/f-2`2kYlM`BWrIbP@0*b8If=!\\+oak.iW$dqb5W[dJcOL(49)/VFTMC>;uaW3li7.g56\"4T"
    ";u`NlMu\\Y7W;cSm(]R#+mJb$(S,GSPK`R24g]*cChYs&D;uQt#g\\quhI/jr^mf+p>6NFUsli*^Z3rUQ.G5k_GXoK1:62kNs%043D"
    "UB\"j(70/tZAcC`i[/Pp_*WU-[QMlU;kl?861&cM\"^&PSAec/kRW;trX1B2OuiVs\\r9`H\"4FT:%p^&M+6!W<o;9`8i/T)k,S=oXZb"
    "`rG-!DZ6a:70(s=633_[blB6oBE#@@p]$*LOo?R)j8V^Pf)I3!h#G+g8,cuu2#rsBi<(e5WrIJFF8cXMD?)Bk3!#iU,QB.j^At/3"
    "0*&!O1]@LW5QGKt:B2\".GQ<^)quE;g\\,b4_W;j:+*W7Jg')jNaU]?q_J,Pl9lMk/ioDs=>Q2ioF[/cp%l2X-NUAp__Q2R`]:B/fB"
    "ci4j_-NH7/?3%S:)?9d;>l_S=bl>W]MuO[qp]'mc(BA%Hd/TX9T`Dq/1B=$HAH9LG[/XA2qYuKSEr`?B\"TY.ofDfmkQN%m(.KKMK"
    "OT7<?!!%0A!<?^3J,g8`5QJFrh#@W[iVtk<%fjlSi;^XngAa88OoH!n!W[';63-`ZT`7C[A,t]j&-,r7mf5-D-NF\\XQ2`oFS,_4B"
    "+9:0q%KLnWkQ&L\"L&e:SN<&YPnGb9E$ikSRY5mkfQiOAj(B?AoZ2Z'K<rgGDGlSre#6<T[p\\uQ?1B8p*;ZKDi7K=A-h>b:ki;[Nk"
    "f`*H%Sc:2?qu6`uQN17j2uj6bY5^`e0`W-moDd;>oDn7X)ZVYoT)U#7\\,Vrt'EGK=3<4@*WrP*Z9*!cIMu\\n=)#to^W;d\\7T)\\uo"
    "]E#8;'`_VAe,MZ42upbo2?4Nna8^Pe$37\"(1B@%H2ulYQnGaF-3rh>BaT'$TPlFAV;ZHRm!<<]3#6?LY;ud.'\\c3fQ.KE$?df2-("
    "/c\\9>*WVE(WrJ:_;ZEp\"ci47M2uk]6p&B:;jo=KCG5umg*<7_mj8WTh?N:iA9`S8p2unC-h#FDS>6)eF.00>HX8bfl&-.dknc7>B"
    "m/N1J!<ASg,64A9('(T=IK+WoFT8B@3WS.=[K+PO1'$nF`rGc4$37sC%0'`9:B7TuM?!e[aT&RG0E>_c+onA<$i`!_T)UeN*rlZK"
    "DZE!%D?!W9&-/O+U]?SYo`(Zdir@g6f)O_/p]$HW_>ac@?N:Z<I/n$_rr6%!QiA'+8c[HA[f76G5le(foDZ3!li.(eS,fhob5Y6;"
    "0*'8s/c\\cLT`=`cC]L=4<rbnoDZEf<_Z)1emJg/d,62KYF9$(V*!(Tj^&ZU]?N@b>ci8OrNr\\SI;?30c)ZXUPhu>Y91B5]\"5lgQW"
    "+93G_9)u3rEr`ZLS,dp:lMh1k70#OPqu8AO('(rGf)I)tK`CB<h#AZ#ZiHHnBE6]bq#@2k;#e3.OT7lOVZ1Z9@K=sYY5\\h.g]\"kd"
    "(]__YRfGYQqZ)l]G5uje/c`TchZ#nBL&h,N@K;&\\;#laY?N<b\"I/a3H6i[2e'`\\L>gAf1mAH4dlHiPMo5QG?qF8r<Ahu<i[3WLW0"
    "('&IWT)[RFli0`[P5o=t8,sY1>6#rLRK!]r>QC8nN;uBH-NH:0D#cZu_>cFopA`S@9)tgg?iXa<\"TVR&70$Bhqu?6eo`'4:3WSUI"
    "`;`+'ir?psY5c?<0*\"9<KE(oM2?-PR+98eKC&i8S.fb2%!W\\,X8cTJ(/cZ[fA,nIe=T>o2l2Ub_fDg!o2urUN.0(OlpAitIK`Guj"
    "#QXSu7f].\\q#=@pgAp\"/#lpt*-NKn@UAp)MU]8U=m/PE3IfF<cHN,Gpir>bPhuA]9jo@XH(B?#e!s!iOf)HfliVlpZZMuESeGh'!"
    ";#af$WrS4\\2ZWLM3<22BmJgo$8c[lNMZ:s$_#Pk`nc-o7jT#\\h(&n44^]61lh>a2K@K:fVU&Z;8huE3G)ZV)_PQ2p.%06q=F9\"o5"
    "=oaT`0`\\BV#QP&//c\\uQg]&`'GQ;@V!<DimTE+oiU&QD=d/X.F@0\"\"ASc>DaEW;p:k5Ws25lZN<BE5(4`;`I1nG`If.KJQ0TE#)p"
    "aT'Zf?2tuG])KMFT)c4uiW\"B,#667Sq>bF5C]9+i.0+r\"SH/Nd<rdOHg]&>q,lh-LMZC?g&cbo3#6;gDSc;sqd/Od[;uiirCB+>7"
    "B`BI\\NW/_Q3WLo8e,O^n7K;WPp]'mc3WECbiW%7(&HF*W:B+>p_#IdB\"ol^E`;d\"?0E>he7fVZO\\,[*A<WJEc2ZPW6Q2k1j9E+M^"
    "nGeaRD?-j>Zi@Z;ao5'9'`_S?SH+3?DuUmZi;[9d1&lk+@fK\"\"mJf!Cq#>^A/H>SHYl>:8>6$#M*rfUJDZ;`tqu>dWAH+Cb*<9LI"
    ",QLI;XT,7\"ZN$6j.0!3F?2q82560.31]I(IP5p48F8s5Zn,N(\\f)VKDS,Z^nh#CIWoDg9>'*.+n!rm3>m/K?OU&]ZB/-$dmK)^2t"
    "8cTD's8PdnJH4j4f`3r2L]8\\$OoNT)V>tf>]`)OD0)mj1*<<JH!WRTI;?2US,lkd][/M?O6i\\/+MZ-6JX8g?B])^OaE;kt\"#QU@p"
    "T)]<\"8H;rpD#df@])N0=*WUEcg]2j(rVu<b3r`ppQN&B5KE)G\\cMt$IGQ64n;#eZ<p\\n_(^]5,N\\Gp=E$3)d]^]5#JV#VS:<;uao"
    "/H@[/q>g'b)Zfp:a8]<A9E=tiU]3\"Jh#APu&cXH_0`Ht0/HF)r@Jr1dDuW`9T)YA]7fXb6H2ue$!WWc4p\\tR%k5b2Tr;RH2Pl@]`"
    "7fT+\\ciBI57K=8*Rf6XnU]8mFFT7p4QiU\"`4of'm$N:2/rr8&[U&e*jO8b.>`;X*D'*.n.c2l5hE<(CdD?-4,CB'Cro`'==@/oNk"
    "n,6Mlec4h3%/YPR%K:kXJ,_D,`rO0[WW#9c)$!P7`;d+Cl2UkdI/^eZrVs&#aT&+9>6%S%:]ODnL]8=pZi5%IUAm[_8H@TI/-!lo"
    "')mL^bPW=[rrJYf^]3X\"8,rek\"9G7t^Aq(0!WHs9j8b;=2#q=i:B4/i\\c<*;?N7D4\"9?dJ@fX:Dl2NO>H2r[\"qZ\"k@_Z)XrqYpg$"
    ",lk^Z3WKEc&c`%7W;n\"?q#=LtcMr%f.fc%=U]8X>IfE+BXoGU)T)Y)V:]N3MaT\"C'*!#7'560mH=o^M^M#ba!^&J'4)?>$_nGcGf"
    "0`]i**ro(:fDZ6[c2^H:jSsW.%fkems8N?)$ip)&BE0gg561KYf`.<;gA_EY+98)6$ii*a.KD%#m/SO7+ojY('EDA<aoCr3[f=nX"
    "Zi;KT,65jc>Q9uh4ocQ&XT)E'.f]bR,QQEq/c^n2*WYL*Duf>+!s!oQci56j&cht3g]&,kg&@ZE4omqLrr5[m])OD`#66R\\o`)c-"
    "%KJot/-$4]ZiB=iUAp5QqYt.,!rum4\"TV@!560C:0ECD<,QK.kMZ9m[h>d*H&-2.u2uj*^QN+St8cT;#Rf>DKe,OCf%04lWL&h#K"
    "l2Mt.<WMjna8]?D!!\";F$NNBkaoD>>/cW*UqZ$m%)?;,bnc/(X&-,#smf2MO$NM4J_#I@6j8W*YT)WC%s8SVh+9:m1#QPbC2uj3a"
    ";#h%*('#-N62qGq-3,+f7f_3A!WZL+n,J\"?p&D/oV>h81pAaLZk5UG@AH:Hac2UiF+93qm%KJ9b2?<dWc2S7RT`=cd=9$VH^AeQ@"
    "gA_ccec4n6B`AeIGlTT\"K`LWB<WJ`k#ln61o`$'7kl5`)?N7P8kl997EW<uW2?8C1492hiIK3pYVZ.2-?N?&b?3'm%Q2d9PqYqB4"
    "m/I4hi;X)`$NNg\"&ccMD7K?![aT&LEp&C-RQiC:i!!\"bSnGe\"<dJjCN$NPt^QN%-h:]MO:bQ,*OGQ<<p%fg>EH2s*.!!&YjYQ%E!"
    "-30#)<rh\"T$NMFP/ce?\?'`de)\\c7clh>_9kXoFO`VuOd:s8O5Ap&A.o?iWh\"YQ$!N\"9EQC:]T8M2urpWYQ$3TE<%Tk0*',p!rt@]"
    "6NHl\\X8a%;bQ!V'qZ'Fm.0(Ch_#J]\\1B@CReGq'!!<7oUIfM)$a8_Y.m/Kua#QXPt5lg9O_#FiDZN0%cir@I-T)XQGec5FEX8fX."
    "'EB-Rp&D5qK`Ba*@/r=giVshs@0#Bg?i]*b_uTc9:&bM\"UAtu.df5=-i;YM2ScA`j.0)7+o`+pjs8QI,0*()5;ZQ%^)$0%&5l`nF"
    "o)E(s'EBoh@K=(@M>mPVb5]Q_J,l#;RK)4F;uk_R]DlmO<WJfnf`1aH,lj20=o[gf!!&#YaoDD>jo8'Up&F4TV>n.,6i`k[BE6BY"
    ",QI$.rr;3^*WW);_Z3%(B)k'p0ED.Qq>a1hi;XAhn,MhU=oYo1:&p1Obl99r>lam(2?9!Aec-9`R/jVp(BE.g'EPWA'*.b+%K@XQ"
    "1B>o(_Z&d!c2XsIlMl>5DZ;<h55u)l+92WG^AkqIkl7me'*,NA_uBrBd/_>h&cbo3BE#^HN<\">+K)_eMC&dc(`;c&%i;d3bM#a(G"
    "[/Zm#63--JZ2Zufec>RH!!$g84TJ+T?NA4I!<Bn6lMoE8CB0Y\"ZiAe[$NLA23<5NJ&cW.;8H7-=*rqK(C&m>pI/eKl[/d9-R/l[T"
    "\\c:C`9EDEtmf,EN&ceL&Xo9sRpAZTBrVpO3BE8#1rVtdTN;j:dFTD+8B`Q-PM#Yg$C]K(f^]#S\\p&Du1f)IE($iip#F9%@$ciDc!"
    "0E?:s70'.`?N3_!R/k2*%KQ/$d/VPo7K7r>MZ>d;CB3]#C]O818H=bMGQ7dF5lfF7W;ipu+95RG.0'nZ;u[X6VuOU6EW?sWGl[./"
    "#6:q-ao<:[PQ6L=Zi=P8AcIG`;#mNp49+UG7fUm9561EW!!(sW#QSiE^&QR]f`)Tb+96`fGlMpe9`KbF)?\?*'6iXUp2#le?ScE-t"
    "q>VoEmf*t#;#uUU4TO(5B)m,T%f_\"X?i\\ORo`#$ohYmc\\.0'GN)ZMGj])O)VcN!nDR/m!]J,u8BhuCt$iW#bRB)pWcbl2\\aIfM_6"
    "iVt,&nGcAdf)TI`3rn\"8b5WplQ2i<4%f]6&\"94Yd>6'HZ`W)#!X8i8%%01;Gb5fW`L];,ic2]j(:B1S!?iZ,bm/OQq$ikJPp])N="
    "?2e[@)#n%F,QKP!MuiYO;ukqXXT)T,]E%O&D>uNoao7.s#m&<O!rjYK`W,0%OT<u3q#Bpb.ff#<2#fE4dJpl[9E9_FrVl*^7K;iV"
    "C]JASnc/Ic9`NK?\\c<fPS,bhTe,Oms.KR!X561NZ<rh7[IfBiXdJlT9q#6HWbP`mj\"9@E]C&ah*_uKB.MuQ$A)#uAkjT$\"qOoJ#Q"
    "1]RFQ'EIP$/cQaiJH*Oe\"TUgerVuZlquE\\rQiQFPm/QMT$33Np./tRnB`I#j'EHng@K0C.HN9`>?iV8KpAgHX!WT8%@fR8CCB-!f"
    "0*',oI/g)E63,(-:]Lb%/cG_M\"92[.2#q@iqYlZW2ZR[o_#Mj_\"9>h/Zi:pC#llFS'`a6m)>n=LOT$j1O9!B\"ZN!8l/HCG'6NAqC"
    "QiA61)?<5+!<<Q.gA\\baL&WIuD?*6.S,i'XWW,Nh_>aQ:f_t%6&-,`1;u_^Sp]#sH*rq`0li00KWW2_l0E=QAnGhqU2#q(c@K01&"
    "('!Ip0*,V^k5SN`#lpq(h#=e]WW'a6M?)-*ir:V2ir@U0_uIURAcP!p+okF=8H9q7SH%OI8c[0:KE'0q[/V9Mo)D;^ci?B5XoB\"6"
    ";ZA3Hf`3`,2$!XUec/SKX8cu9;#o2I:]Rj%ZN&#H&HLPb%fi$t&-.^i1&r9o9E5M$&HH2=D?'5-b5b-7JH/OI[JjA15laX[:]Tb["
    "q#:Ks+opR$ec0Id%fjTKB`OS%U&P;s)?=+Dec5^N&-*mT2#np&p]0X\\ci4d]SGujp\\H$mT)$!J5f`,dg=8tGa=od[bB)pQ``rFfn"
    "1B=`\\qZ*l#k5Scgbl7tL;?1M4@/qPQ6N=InmJoBM5QF7R3re+;]`0qk,6/,Pk5QV))$'U7kl3%2.fef5%fg/@:&c15m/LVra8gnn"
    "qYs4hkl4Q]8c^[I#65>9VZ.)*IK2A.'`d_&'*'WbGlJ?UNrV?Cmf*^r#QTPYZ2Y753rtQFC&`_`dJjXU;?/u_.f^Ujo)FpR3rgc2"
    ")us7E7/o:J1B?hBb5[q1[f<u>aT%A&(]Yf]BE-$Ph>^^[`r@.]QiH@NT)XBA-NM3fHiQG4U]5!-PQ,.nmf/FMMZEJNE<%ls.0')B"
    "X8`V/IK'r[(BECnL]DZ\"1'\"ia>6\"s/3WNdm('%)0ZN+\\>)uqquRfBu!:&k:p'`_hG_Z'Z;/cPkP1B<X=!s'YI(B>WZ^AkV@,QC\"/"
    "V>jp&g&J&Oo`+R`,657R2ub6)qu=G2rVp@-V#^;j^AqC9^]-=pr;ZZoAcQQG$NL\\;=oU;YA,n(Z>lg;lAcVE&!<?d50`[\"0=o`pL"
    "=9!dM1]Rj_L]F=Qmf/gWpA`>9jo/fkDu^XR<raZLUAp;S-30P9@K>otdf6r[0E<6rTE):tX8gTH-3%9OhZ(@kpAY^*2ukf9kPlb,"
    "-3$X=Z2b.1HiFKSGQ7aED#Z*f$itDKr;Rl>mJe%(!s!QF!<B\\19E7ihPQ6.3I/o'%3WK6^AH,[0Z2cue9E>%kNW8hS0*(hJ>QFR!"
    "ci:c[VuQl!IfIFfXoQTD#lp\\!aT+=$nc.eOXoGU)S,ZCe6ic$C#67!h!rt:\\*rkX-rVlit'E:H#PQ2*lF8m<^PlTG88cTP+M#[JS"
    "#66da&-+HclMmOXg&SecdK#:,3rgT-494jMjo@+94ojUBq#1EsP5fk./HF`/^Am?q;ZIC0joArm]`;IAmJlALn,H8b;?+Z9h>aJT"
    "MZE#A_#LG8=T8'p[/OY:aoCi03WKTh`rA(#%fi^2h>[NVC&hH<DZEW6HN3X;@/uMkDuW?-g]7BS^As&hAH.A`AH2o7?3&:Nmf*Ll"
    "`;c)%O8q?B;#pLn#6:=qnc,6^r;WAg`W'oW;uhjW'*&UCFTC1r*<=.[df-fX)$'O5ir8lVU&OccG5m<sZ2YU>j8\\0>K`@YE\"TY\\)"
    "Du_Nk)ZQu@#lq(-O8jM+_#Md]*WKsV.0\"\\qZN)?QQN(IqpAaaakl5N\"7fX&\"@K1*BIK,f;EW92Bqu>p\\ir>JIG5j]*@K7eUM?\"k$"
    "=T=0VPQ3H<56'=8dJo+)L]?`@#QOr,.0!HN@fTR0;u\\r[SH,Sf.fbe6+9;WG.KIBdJ,g5_jo9T,FT<WdQ2e2j>lG<8WrJ4_Z2i2M"
    "&cghh_>f&d]DilOhuAi=$3/'Ga8`RJ7fG(AeGkF,49#Wf$im('<rddNWW3,%^]/Z\\f`-@!>Q='i\"9@6W)#tcZ492nm.f];D`W$,A"
    "BE-6V!<6^3&HK*9r;[K2=odU_C]H0i^&KVbW;mM2VZ$o';Z?e!D#h0JK`LE=/H<Wfci6*-Yl=t/-32Tr&HFTd\"T_-o-i^%CqZ\"J5"
    "T`=WaXT'sSRK1,&1]iI5bPuDX0)umi$ikt]`W+'\\hu>\\:?iZ8gC]4>7R/\\?0ec/8Aa8SO-Wr<V2A,rY0>QEmcB`8bIR/ai!3rfKc"
    "ir=K.B`;TE@K?$\"/HA'9L]=pc:B6CS>5pYajT)C^^&Fl-aT&sS-ND?k(BNk%(&uSZao@k3l2U#J(]b9NPlLFU+p#md\"914XM>n(e"
    "bPtN@EWB>F@/let_#R=3_#J$HEVq*]c2@hHj8]5]aoJF@GQ>DVbPt`HB)t*p#64u.@K5*_R/a>j'*..pO8pO,Z2e539`SQ$<rYMd"
    "fD_6=e,YF-li5c?8-'M*E;j)B8-\"/>ci9X;quD'F70&eU[/_u_3WBKgg]!36*WLrqli/\",9E(4Vec#jS#lo>PZMrb\\Z2Ka_L&f<p"
    "3rk<@GlH4m7K;fVh#C4O,QN#g/cGVJCB483+onM?;#]e[#lnH7a8[1\\blA1PZi>=NJH93Z[f-a:\\cFVdN;gQlnc*q8AH:Zg)ZTs@"
    "X8f0ub5b9:!WR!:3WCr;AcESH,lkLVXo<hMN;cZRdf2!#VYs-dFoOB\"8-.`MjT*$pBE)?>MuV3*JH.P-O8cZir;D]X!s\"nn/ca/r"
    "+oXk1bQ)J[S,\\KK:B2U=U])54%foQ,ci7q]8cK>$,lo\\\"0*\"69f)IB%])e,p'`]KW:&sGVW;RM4k5[R@$iR4.T_fE&Xo6TGI/\\Nm"
    "`W/.$Ac>j2n,+1+0)ldff)WJ_mf&s],6Mufe,LNibl)5UK)\\FC.07]m9`M?r)ZRbT568FrnGbTN\\,<E/ZN$-f(B5*L;ZPYRYQ':V"
    "D#eVV/H>kQ'`bH<XT)].o`3,6U]5-0,62BV%KO'>&HF'XpAaX^R/h+*9E5q1pAb*k3WZhl@0!S43WRP-rVqfV1]`R9'`dn+('&[^"
    "+p!K!9)tmi9E6pMd/QH5WW*P1`;dpY'E?J[RfFH/mf+s@hZ!QTbl96p#QSK;nc*G)/-(,!I/iO4CB+;4quH'_AH0IFAH7qoGlIdF"
    "mf,BM^AerKVZ;ST^]-n+=oUVbE<4Abnc,`k@fO+A`;bAgF9'_gEWFqq?i^6,3!$,\\JH3XgY5et2+96$RkQ&-ljo;C]')sii.07Hg"
    "M>r80[/T%a5l_Jsl2QP=491uPh>^@P^]0r+:]INr[fE0'/cWol#lpb#iVu(A:]P518cUaLCB,mdWrJdnIfI7b_#V1Lq>^0gaT\"1!"
    "^&L7ro)MA_!W\\A_nGo6_T)c4t:&qX\"\\cAN+&-*aOq#<b^iVuCJli0ZZli>'*2uacr6N>[;HiV%`('*\"eW;t$=o)BU.li.@no`$QD"
    "r;Xk<g],n*'`\\UAWW:iTWW2epo)FUJU&a3QPQ(X`M#O.L7/u3G(BB?ma8[4]aT'QcN;k:+qZ$?jl2WF:L]G3j2ZWRO)uqksh>fM8"
    ".fdHbli65L=TP2rT)d1:bPqSCR/]h[!!#\"X2$),)NW5(?70)<HaoD,8p]+n**WSM+,lh-LhZ(Fl$NWEjX8d&;e,OmsUB$qdEW<NK"
    "UApnd?N?Gn6NA\\<U]?;P-NK2,@/op\"j8U,\"n,O%\"kPl.pY5^ojVZ03fXoDH&'E;58c2UW@eGiVN$NMIQ_>dg@^]2RYkl2J\"NW1=*"
    "ZN$3i@K75F\"TYV'.0-7F*WWbN'`\\I<LAur,;#ktDjSpG*kPrd-V>t!)QN,2/=9\"fjli?h\\.K?jVi;^@g?iQSq%0?)#AH;]/>QD&0"
    "+or,P+TUg-d/SUr2um^n+95jLVuY3FMZ;<..fg=`k5RXGA,u0\"Q2b=o?iUE33WM\\M\\Go\\3)?:-FlMqY#c2SU\\&HE+;@fP'[@fM2`"
    ")?@VR&cd7YL]BpFM>rh?AcJY-8cK\"p+o][bC]G4N=T8F'49:<=iVuROquE5e3WQhlTDu\\+g&L:9`W0fSjSsu8qu;3I$30,e1'%+L"
    "s8N*\"NW6ip_#HFq$NM7K?iY<L4TK0r*WTUK8cX,;CB\"tJK`Hu0@K1*BB`C$lU]:5k<<\"]S[f%3HOoQ$n@fHi:K)js3V>o-HTE'KB"
    "g](7R'`cqc3rm+s%01eVS,kqVVZ0d!M>sg[O8o@^6N>R8=TDD#+TUC!'EA[E>6&+4\\,[9E:B5,07f^!ur;SGNQ2_NuoD^'9M?,pA"
    "X8a.=p]$]^%KF`S%0&`q#QVF8:B+Jt48rFaAH:-Xdf;!$mf:$#q#6fa`W,-$>QB9R*WT7A*WUfmg].*L<;qaTa8QGHI/mRRnGa\"!"
    "p&@5W?3%e@VZ7Y90`W^)n,Eq!>6+BsPlK23o)Nh2C&aY&W;fcr8c\\A\\-34DPAcF[hp&FI[I/afYIK-JM`r?&>=o`RD/HI=%li3FQ"
    "cMjL:K`.59ZMh`B>6*jdqYrMT2?7@h<<*X4<rff3o`%ki$NCY;;?'Aka8f*;%06>+8H9P-H2jK:Erc%99)t\"P>QC#g>Q.(lB)k$o"
    "h>a2M0EBH!`rAm9SGt>E6iRAkBE/\\G2?/I3(BG!GNW1@+?i]No>Q/@;B)ho3('&%I!<42Bjo&oo499L&B`R5o&HN(9o)E\\1eGikU"
    "g]!$/2#oT:3<'Hhj8eNG;#bP8U]A42JH*[h@fZ3%:B9YZblBm,D?%ZV<WDsq5QD#ig&H?t%KJ$[QN3f^(]]6hmJk-)SH%\";KE'9t"
    "_#NHp<re?_!r`6$.0#n=S,gD*-3)QrM>r&*mf37cPlNiE)#sa<)Z[#?s8K2%mJW^X;ZLM3mJki=2?8O53<#rYe,\\S05QKI:@fJ7b"
    "C]NVtHN?M7fDZTe>QF^%l2K'1W;jX4IfO?dJ,jNi&-'*;\\H\"Dc5lXmb(BCK9g&D<W1]STtnbuen7K3ks'*'3VK)BWgebpTkD#gmA"
    "B`MiHG5teF\"TWiK.fcUMNVsXnWrItX2ZI+b;uk;F>Q7Ct7K?EgN<#=F!rq!SdJp0Fec?'W5Q4.QUB!IWT`/m4,lZ6l])ZsR)$9@0"
    "8cZI$OT5ml*WIDce,S/%-NK5-1'(/N7fHHg'E4j.SH+]LXSdeNL]47S1&t>SiW$an4TKj/m/I:j[/^((@Jq_WG6!3oNW6-\\JGu>C"
    "PPla,aT0olJH+4#U]4j)eGomUHNDq%_#9Z#lN!p_<W+TQK)bWF1B;+hr;Zcuf`.99j8d7$+TF\"nrVr,^DZ9b;7K>(A2ZCDg*rk:#"
    "o`-NAG5Qgf.ffSMDZSYnFTCt2>l^#dQN&cB(B=10;u=f>f)Il1T)LhPnbu\\jM?*#D\\,g%=*<6fR%f^YNC&m`&F9!]j0E2+S$32\"D"
    "i;]bU1B9uEh>cR:M?-NM?N5EOHiWj>kl6\\C%fcn6Xo91>$2j/ho)9p7iVkD.nGeaTV>^Pq*<5!t-2f+il2[[\\&GphUGQ;CX'*,K>"
    ";>a)ff`/\\c!Wj,;[fL:FO9#=ZXoM#mj8\\6@BE\"1r.KCCe+oi)Q'`bE:oD_Sc1]R^[:]U.f`r@Oh#QUe&/c^V*G5eB=q>bpCErb5\""
    "$io\\pY5]sO7fYXOiVsJibPqYEdJqo\"c2YBTLAr1ms8N]3q#<nc9`RBX8H>mnnGgl8>6\"s0-NIi\\+ol?W6i](E70!\\q:B1S!\"op%O"
    "b5WpkN;qZ3[/Z*b`W'-AJH,`OHiP,dKE$5t>5tE!(B@&,e,F^pW;s:)L]G0h)Z[\\R3rhDDqu:g>\"TUO_9`H\"2ao>HC-ifq?0E:hI"
    "\"T\\T&#QQ\"J,QJGW&-+Ne\"ooJ?Fo^\"kPQ/&kb5[(n5QFCV?iLH5S,iThU]1Gsf`)6Xec.`2kl9Q?r;W&^*WX^i0`Y,PH2hRY=9%(U"
    "q#AV<\"TMR(LB(?T[/[f=cMo'f0`^M=k5V(SDZEf<GQ/!Mc2YfaQiF\\tK`CB<[f>Oj-3-I670't\"df9+B\"9:Ucc2Z,i:&j>TRfD=G"
    "_>eKT;?,;KZN.K7U]9rcmf19+63,=2/H@=%`W&R2<WJWh8,sh6'E:f-\\c3ZM*<<2@8cJtp]`3oj=o\\?uCB$9ne,SY3RK!To%KMms"
    "FoSuOp&CH\\V#MtGAH)r9^AeWBPQ,=sEr^FaHiPPopA^9UiW\"9*eGmkpdJp<JGlO*1ZN!i&:]Tq`'**adeGk.#o`.P_e,S&#FT+&r"
    ")?;Dj1]\\'cX8^?C\\c1%WTE!:>LAik,`rFlq`;b,_kl7CX?2uh^rr<K/=TAj0!ru's-if)'9`OY_R/bV7JGunU:B4>nL&p03QiE]X"
    "q>QrbgAn)M])O>]#QR<oq#:m*U]8.26N4Lp8H@`N*rsRcYQ%]'^&JQBo`&h0q>[i%SH)gn9E/;uL&ZK\"<r`[/6iEYX\\H!]Og]-C8"
    "qYuWWbl>9Tp&BF?(]^*,_#I^@Du^IMI/o3,@/i@i)Z]I/ec=D'aT0Zf>lUDrB)`YIm/V)*XT+UdK)a*q#6<lcJ,d+[2ZT`T70+&%"
    "oD_Pc<rg;?B*$`dh#CXZLB,[#JcFL)HN1JT62ojClMkDn=oL;[+onSAI/cM5_uEU73WR2\"kl<R@<rdmRC]F20]`?%NOoO\\HgA]7q"
    "MuVf:E<!*?L&dD;@/hSSI/bi#JcXa/h>``?LAu;or;R3+JcCW-_>kVWPQ.N\\o`*G@ScE'sL&bW`HN:PU$i^P61]Rsa>lKNYU&^hb"
    "XT*kMTDa<?49*.sb5Om2nGd,$NrBdo?2o<RX8dYK%f`$u2un+'RfF$#(&qeDnc(KI<re0Yao;ABci<eAPlN96'EE@VM#SFodf6NM"
    "1]\\j%*romQd/Vi!`;`s@oD`+s#66sg0ECG=f`118i;X5djo5Yf('#QZ$31M8/HG_K\"TS]+\"oo,5li.:l\"9?sO%KJNi!<DHco)J[g"
    "$NM+G!W`&r!rs#8li5uE#QX#elMpe^$32UW,lf:mcMuPso)Bj5!W_Zg\"p!6S,ldoF!s$4<jT\"iO)?BC/!<=>EU]6qa$NG;MM?#g>"
    "D#f=kk5N9u)ujLLYlC0l!WbRd[f6\"\"&cYK&jo>)UXoIqj('&d`+oa7tL]*J<p&638Y5h`+kPof,U&Chf\\Gfn:c2LE:f`-L'oDpWG"
    "/H8WJ[K#(a_#A0M^],qdpAZK?R/lRQ:&d9T<!(AGAH;6!&HECCp\\uT@b5_28%06>+&HMS*m/QJQnc))Z('#HWr;Zfs-33B3!!)Bc"
    "jo<$oli.Y!q#=%gci<e?p\\ucEa8ZPJn,FX5oD]7\"!!\",A*WQKHlMhLt(BE=l-33]<li.n(#lk83!!#1_b5_MAe,R\\mqu7E3nc-c3"
    "+9:O'kPkkhp]&M<lMpe^iVtA-#QXSu\"p!fcd/Og\\g&E;tc2T*j*!#.$q#BXZ.f_!urVu<c-NM*bg]%HX)#tQT!rsqR$ip5*&HE7?"
    "\"p!Z_-NM`tlMpMVk5PbgnG`sunGgi70)uaf(B>6OcMui&)Z]\"\"!WWN,mf*q#m/J1.)$'.*!s%9Z&HE(:,lmT;-3,1h$NM\"Dj8T_l"
    "n,N.^r;S/Fm/R(bk5Wd-o`#m2n,MDIbQ$o.*!#R03<8OJs8V-Z'EI_(/H?4[fDj%orVs,%p&FR^\\GuF*(BE4i$NS]V`;ct>&-2%r"
    "&-*1?;ZPVQ#QW6Onc&RhmJdRp$ih@L2#oE4qu?Bi_uJ3c-NNrAli-tcqu?*a)$'4,qu>dX&HMh1*WXmnq>]j^qYpa\"hZ*0H)Z\\Oj"
    "rr;9`6NB@O)Z]R2%fd:D'`d@q'*.7r.fdWiqu?]rf)P.;l2UPY]`79s,QQ*h!!!K/.KJQ0!<D*Y5QLZ\\&c`LD&HE=Ar;ZEh)uqnt"
    "'*'cf$39,d&-0lQ*ru!6bPr\"Or;RE10)uXco)JOc%fdXN;#obYeGoRKpAYR%\"ou77,66R\"\"9A5skl:AV#QW`]1]Ze?hZ*NR%feBc"
    "&c`7=]DiBA!!)ipg&LmJ3<8.?%KKQ1$NTo#'EIS$nGa%\"s8Nc5!!#%[\"T\\/o!<<Q/.0/3(qZ#IQ&-*gQ0*)%Pnc&dn$NTSomJdau"
    "ZMtC7!!!H.\"oo27)#tBO2ujEgm/Op%*<>$teGo:C#QQd`!s&/s('#!Jmf+:-n,MqXci4j_-33rC-NN</!W^CCrr5(\\-3+VXdf8,&"
    ")$'1+JH1Q,f)EPd1&s*1Fo\\9;&cb<\"ao=:\"9)p4;2#n6h70\"5+>6(u/:]SK7,QL[AlMoB6!rr`1'*,iJ\"TX#OGlN9oi;^.`kl1kf"
    "UAueEli.Or7KIN0])Y8\"R/^@jjo=uQ!<?j73WRV-qu9(b[/\\hZ)?<e<q#:g(L]Cuc?3$f$_uS]p!!#CeVZ:rA`rFZk2?53,1B>8k"
    "!<@rVQiJ$))ZW)&5l_,i?2t<463+=kdJqu%#QWrc#QSB7o)G`jn,M,@o`#!nY5mY`rVmB-CB9Coec60[>Q;/4Y5\\h/\\,XAH]`8!1"
    "aT%M*2#cY;/-&iR8-&GbS,d[2GQ>tfW;uep$ii]r5QG'i!<E-\",QIrIh>^UXr;T.bH2nQX(B?2j\"TU(RG6#DXoDagMW;j=,%fl>'"
    "pA]aEec1'u;ZIU5l2M=qM?)6-0E@jIF9&HCGlW?oN;o+B^Ae`EQN'&IQN%Bo`W*dTd/NM6\\,RTODZK,';ZOQ3p&FL\\JH-emir;CH"
    ".KD:*(][&+<<*^5k5VafjSono<<,&[Q2_*iZi?Ko6NFCk#lpRsQiE<Ni;Wo[\\GoY1,lgF8AH9jP'`cb`*<==`cMq5NpAYF!huD1*"
    "p]!S\\qZ!/eHiMh\"jSp/!bPr^cV#TKTRK*$]1'-52&cfoNmJh))2uo!>fDbgN_#U>3m/K-I8cTh2hZ)1,qYuBOo_oL(p\\uH;CB%T?"
    "eGh?*_>i?k[f<?-(',?S(BD_[p]#I;fDgj1e,LWmf`*Z+D#gX:)?;Gk2$!UT+TUI#mJi:J@fT%\"h>\\o(9`UU^M?$0IT)cb.5QEeE"
    "rr;He?NA:L9E:7Up]\"S#\"TTqN?3%&,,65dab5X[,1B@FS+TMoN0`YqfpAiM=2un4(56.JZ.0+8dbQ#K['*'0UXoC`gDZ>Ll\"oqp/"
    "D#dB4df?ZQd/XIQM?%GmVuN@hg&NK#SH$J+U&RR][K(7HpAYs0FT<E^\"9D3sLB%nd-iiW6ScGSdli/C68,s>(-3/Ssf)Hooq#=.j"
    "q>Xq(XT07>#llj`ZiC^=7fYFIQ2a)Lbl?r-`W,$!rr4AH9`WcErr8Yk491TG,leh`/-'Vh*<>[1g&FPBEr_L+a8\\^2OoI9<>lWjb"
    "PQ4hcp&>a,\"99kN,lg\",*<75_1&sH;Zi<u(#64o-(B@,.o)En3;#g4go)Dbk&cfKBiW\"$\"9E5b,('&galMo?5PQ4bbS,]&ZPlJZ$"
    "fDcZfs8Semr;Uj=g](.ODuWW6mf0Qm<WDjorr5^nbPt07nGhJJQ2gma^AlX^GlQFro)D8]>Q5-4H2jrFZMuKV'E:r1MZ7Gl_Z(&G"
    "ci7#FFTBqjjoA!RD?-F3.0.0^VuI&'D#hEPg](jcNW5[OjSj0\"OoURCN;r2Cc2UlGDu^\"?nGaX3!W^LFNrF&!>5o9:>Q:Z&\"onZ("
    "D#bsa%0/ltPQ4P\\FoPPD>Q>lGHiO0J>6*R\\D?';/XT+ai\\,\\hqpAi55_>c:k2uqA+k5VL\\=o\\!k2?49g4oc5pRK$dt;#m9h8,t@E"
    "9`V[')uuB,aT!4Z,le#I(BAd^@K3b8HiKuD-NG7hYQ&&3;ujl::]J61NrR-\"kl8I!gAaA;&HJX,V>gf%'*+d,9)i`.rVpX4\\,dTM"
    ":&gdb1]KQ;UAu\\Bh>]hBb5XL%R/cUQq#BLV/H<oo0E=68nGhqVM?#g?4TC*7.f`]OPQ9_C?3'!am/JR9?3!\"d0`YGXp&Fgf2#uY9"
    "]`)[H+96-U/H=,tir:2'Q2e,hp&@efec/SKZ2YC:2ZS\"#0)lXdkPktk^&M79bPg2rf_i&TjT!=$H2j`AIfKEHC]H?lP5iN$EW;:'"
    "49-`/nGhbQL&a@:490X,W;]Kk;#O;l0`\\oeJH&+>mf/CLEWCXi('+=5e,PF-IJmaXVZ2DO)un\"Z.0).(4oc8s\"9DI$@fLKL_uKf<"
    "C&hZANrPXMVuI&'FTC1r3WIM-l2RIXK)kTEaT()qFoYbG*rtF#o)B*uf)@N,/c\\ZF@fMepo`*#3a8[al*<==`'`MbGiW\"W3&cckN"
    "[/_0H70$$].0,J1#lm<mkl$qML&gQ?XT$?A2#kc!*WUWg2ZW(A@/sp?YQ(p0$36n%gAaSAO8kgOQN+)e+8cEGL&LlK-NH\"((]\\m`"
    "$NPbXNW9[i!WS\\j7K6]n2ulnW;ZA<K:]EWZHiI%F2#jc[Q2ZU>1]YGnao;>@m/O*dUB$qd,QQ?ojo;F^K`Ajg9`N04&H=oo])VO)"
    "\"9:ghGQ;X](BDb\\f)GgQ:B7^\"1'$G:#QXc%IK&(&?i;JUaSrLGP5qBYgA_Z^QN+\\t.f_7$_>c@nOoME[2ZS[4lMbT#,l_0Nh#@Z\\"
    "q#<b_:&X/Q-33K6_>bqaC]IK9OoV]c^Ao)N4oi@t<W2jrG5irkDZ2j\"5Q@>ThZ!]X,QMKW*WXC`HN7g]?iUo@YlL9pec4A'KE'^+"
    "F8fGG#QL4lQ2_Es*WIhm!<ASfa8bK)X8adNgAX,5H2n<Q&c[Xdp&AG#NrL$uN;r\\QP5hN_L]KC5?2qG8_#M1M('-2kC&\\qK-ifh<"
    "1&VF[%0.1E7/mGjhYtatUB%1iJ,hV0MuJY7)?2Vq[/cp\"li9ub(]HDoq#>73o_fC'<r`R-li+[!/c`-U.fcsV<rc>&J,f9C+96<["
    "#QUt,7KD]Qf)HimpA]XC/-)FFnG`FecMrOtNW7`4W;hPN#lkkDY5a+R,lgO;f)L'skPor0ec9Fb>QOEq3rX1#4TG]ek5XNBjStnQ"
    "M#[>OQN,kBq#:j*;ZGMOfDq3:q>aFoT`E47.f`?FJH44\"pA]:9,67<7!ruO*f`.]H@/qSRcMr7lP5j281B7d_H2lt*N;k.'?N1Q:"
    "#QOu,>Q>'1mf._7!!\"_R$ilXp#loVXWW59ae,ZZOmJ`OSPlDm,c2TR\"PlE97=8t#UB)`/;&-/.!\\,X>F_#T2hOoRNCUB'-M-NFMS"
    ">6(K!hZ$LSq#AtG'`_S@^]33l=9*\"7o)BF)(B6o*=9+K`fDj7u2?0cYBE':Y/-$dlkPmgJec.)ufDcZf/c]8Z*WVu8!s#\\-7f].\\"
    "`;a3F.0(arkPn$PErQFHfDd)rIfJR1j8Z%XOT3#oP5rH!6ibm>3<8^O.KINh1]VXu+944u'`cV\\j8\\';b5\\dJ^].\".a8]?D0`X`E"
    "(]]'dqZ\"A2d/Qf?iVrrZo`+F\\'ECf,7KE#YL]<_@*rt-s$NLh>\"9A&nA,sOI<re0Z1'$V>$34?2[/XV9dJk0dq>VN:%04NMI/iL3"
    "-32KoP5c$m:]NZZbl@551B8EqpA^EY+TMKBa8`mR\\,U@G:&mEWh>Yq(p&F:V%fgYN'EI_(fDd6!Y5^!Pkl7FX,ll-g)Z^-C#6:P!"
    "3<3Rh#6=W\"2#tSp('&a^+93>\\3<7n8GlNR\"k5XKA5lWbCFT9M`l2[d_$io;eX8fR,C&i,O)ZZ*%9`X_`RfKPi!!#Ce6i\\8.nGfKg"
    "&HJI'JH,`O_#MXY^]6\"fqu>=L]`/iL%fij6b5^>u2#tPo/cZsn2ZTQO(B@#,!<D-Zmf3Ij+otXC<WEa41]JHqUAto,#6<$LK)_2;"
    "-NM<hnGc>ce,[)\\EW6RM=9'3=r;Z-`a8i+;>Q=m,>l[:n_uG2c*rnY.GlUbCkl3C<JH-AaWrJamEW9DHdf2W6aSutTa8[^kXoI2V"
    "-33*+Z2\\)/9`WT@lMi=68-\"YLi;aGifDcTd.0'hX6i_uA56,Btm/Kr`ao>0;h#H41]`/uP)$!P74TG3V3WLi6EW8N/Mu\\>,9*\"&Q"
    "nc,rrg]%Q[a8h/!1B8*hh#F/K62pudDu^sZS,Wir_Z+6J-NNuBqYrb[#QVR<j8UV0ec0FbDu_Wnmf-Sn1B:DSrr4JK`;eit`rFcm"
    "@K:9F`;`a98cY%SW;fcr^]0u,?iWk#IfJO0rr3?+SGsr:M#JLs\"98Z,!<>Rh;ZCD1\\Glp:V>l_Z<re`ihu?1G=8t2Z2?3gZ!<LdO"
    "^Ai<UnGgB*lMoT<,64,2df8t>3WJsUE<+VkS,XE-r;T%]9*\")R9`Rog]Dk_.qu?Eip]&hFErQpU`;c/'!WX&;BE16sIK0]Sr;bOO"
    "&cXZf;#lFQ]`?CY@0#it8H?-u+oq98/caE$&HFfk2ung80EBK\"ci8:jY5^rk\"T\\5qQiQUTdf7u\"ec.#tOT>=ZZN&h^1B>]\"%fd:D"
    "L&e7QL&a.4D>tOU/H@4\"ScG&UZiCmB/-'YiWrKL,W;iUlZiCa>;ZQ=eWW*M0VZ'Ws(]UB53WK6^:]Tb[;?.\"'ZN#IT&-,E);#k5."
    "&HGW,CB/)K&-,o7eGglr!WX;A0*(YE[f?C-?NAaY8-$d3\\c4&XUB#-2s8Vrq8-$U-HiQ5.TE\"`e,6.`EOoT\\)@0\"RP'`]N[$igG2"
    "U&ald1B?D6<rcP+63#40ebsCde,0m[)?<M4a8^\\iU]:>n7fZos\\c30?_#J3M/cb,7DZ61+.fe<'AcVQ)Zi<)eXoK4;+9:d.g&R37"
    "#lpXu^Ae35mJg8gD?)9h/cZC\\bl8[`s8NZ3\"T[riK)h_HrVreqVZ8@N?2tQ;$NJEOA,u?'eGjOgnc1'<ebplr`W$_S%KQt<T)ZP)"
    "1&uh)c2Y!I;ZKGjp]#+1e,O4`:]RZumf+g;7KE,]i;_[6mJeX9!<?O.Fo_RB!!#[mW;d\\7?3#$Hn,ECgs8OqT.KFksnc#or]DnZ,"
    "/cgh.+TEPa*WW5@jT\"BCU]37P\"9@liaT#oPYlM-14oK:!jngA(Q2jtdcMsC68c[uQ!s%*U-ii-)8,t\":n,MbS^&Kbc>QE@T]Dq6t"
    "1&r'inGfZkf`6[*&HQ#7<rY)YYlDiF*rm;]NW=;'e,R;`_Z(#E56#$kKE'@\"OoT_*WrJ@b6NB.JIfNFJK`@27Zi@lAVZ16-KE*M&"
    "c2DDXrVjk;8H=VJ8H8)WHN3L7QiA!)ZiKb!\\Go\"t!s!`Jli#-/?2t]?2uo<F^Ah%1>QD,1(B@S<IK3+CAH1Tfl2MP\"*!%/^^&T>V"
    "m/Mq@f)GpS4TC`I:]IBmjT$h1EW>h6])\\#qAcPp563*>O-326h\"TVg,/cj8t&H@^i^].jF\"TU\"Q49/smD#Vc\\G5kA;)?2\\q/cVjN"
    ",65jaoDPlm\"onAs\\,\\Ac#6',P\"p%-mBE29:K)jI#?N>BPci4\"G/H7C&]_i3<$NTDi!W`3!?2mRtY5_l0:]PqE/-&<B*WYs8^]:bA"
    "&ce$oT`D4piW\"T05QN85?iG0J@fEJ/QiH=Mo`(li^AjAr#QSN<Fo\\9:TE'-8%06D-;ul:b!WZF)M?)i>\\Gr3%iVu(A3<3LgL&[_D"
    "AcHEDMu_f93WJ\":,67?8Yl;H=?i]Qo_uI%C<W>hpli.4jf`0k/1B>#d*rpB_8c\\_fEr\\0\"^Aifb-NM-coDWS,C]4S>VuIk>%KPMg"
    ".fcXM?N6,f(BE:ko`4sk_uCAMp]'^^f`)cg+opX'oDeUc1]Yf#]Dnr3jT\"QGd/Pj$d/Xp^MZ<,E3<7\\2V#Q;PDZCRSqu9q&H2j?6"
    "W;n.CNW@i6mJleX%feorl2T02T`@R_^&M^EN;pir!WQp8G5m9shu>2,8cU+:*WS>'>Q7P#kPm%4K)eUH_#N[!r;S5H/HBSe.fVR2"
    ")Z[eUF9&?@7fS,@q#:R!)$!G4g]/&h?3#!G-32'c$iiNm%02[oq>[&e&cb5uf`1UDaT0ij$ikeW.f_m9li4p'g&FG?jo9B$[/fgu"
    "fDe8>_#O92O8gm6#lnH80*\"HAHiJ-eg]0;62ZV5)_Z*L5HN7LT6NH?ME<\"8b(BFI7f)O.t;?%=1)upuZ56+4S/-)mRdJm;K$NRF2"
    "&HJ:\"qu=5,ao>rP?3#WY+op-m5lcfBoDd#6/c^S*kl3=:\\c4_k\\Gru:/-4?%\"TT)6S,XQ1q#AhC>lPW@AcE/=,lir*VuQ/ah>b+e"
    "fDc3XL]>p)T`=K\\^Aiof6N@;j8cM$UTE&p2rVfLjT`=T^PlD-l8H;6\\E<!iV-NM!_.K8W4*rrYJ-3.r`dJn+bJc>WJ.00#@;ZQjt"
    "[K)m!BE2WDo)PTeh#EZ>hZ!i]F8m6\\HN4'H?N=U9kPs99BE/\\Gec3knV>r(HfDhcKV#UStB)`#7?iUH4QN):3SH!+\"C&\\J>`r?bR"
    "T`;J#\\,['?0`XlHAH2c3lMo'-*<B1@+960V0`Sfc=oS^,h>e/gr;YFN#lon`*<>s9`W'!>=o\\$lm/Oj#$30`!F9\"o5mf<1`_Z8Kl"
    "!<D0\\*WMo7WW-r<VZ:T7gAd$0HiV4edJpo[\"TTbJ!WXVKPQ/o-C]=hDdJs4GTE\"`e$3<9i>6*7S2ujQk>l__@PlS]#rr4eTU&PH\""
    "iW.m9<<68'VZ6>h(]Z;k\"ougGh#CRYT`6tOo`*&5_Z8?hfDqNC*<<,>NWAMI)Z\\Fh[JuNl>lR.kn,O@-$igG2V#THS_Z'c=bl/1T"
    "WW*8)P5c3r_>i0f/-#tVI/g#B2?3dY<<,qt+93Ye2ZP`8PQ4#K?3!OsXT*bMV#SC6U]3LX<</lr_>gb>B)nh/<<!I/ErT>DYlBmd"
    "\"TaheB`A><S,\\cRIfKBHd/QH5lMijE)?;Mm('$Z$HiO9L\"TKA?^&MUBg]-dCMZ>%(IK)S5.0$7H^&NT_(][G4d/S[sW;i7b/H>AB"
    "qZ!l#_uFfXj8]/[-38i#h#Fe^rr4_RhZ0PRB`DK?LAjF<<WJBak5V.U:&o)1c2`Ru@/s%&1'##f=TJC\"XT,U,<<)@c%05Dfl2Pl+"
    "qu:\"'F9$%T^Ak/3%00H1_Z*R8'*(;tJc@/!b5_/7^Ae66I/kAi4oeddmJi[UMZE#@FoW*QT)Tr6eGl0@nc)Yir;SALM#aa[1B8-h"
    ")#tu`62sLV3WE:`>lVP<!WgFCc2c,hV>gl&RK2.Co)JOch>\\>mkl2J\">6*dbmf,9J0*$+oec2`N+ohZEf)Nhkp&B\"3m/JpCFo^V'"
    "Y5^E\\aoAODF9')U]E!H]HiWs@%fkGb@fH]6mJjKm^]3d&q#?iaNW?Ec*ro@BkPmjKli-VXHN-kCDu[BJcN)l%8cZ!lFT3$T4TH<!"
    "+92cLMu`2D]Dq*pDu]A,=9.\"Rao=a.E<(4_PlD9pg&I38fDj.r>l[t,+okI>Z2[8mNW1+#HN.%G:&hX$GlZOs-ND$`/cSECpAa+P"
    ";?6Ij,6)?W,QNGsY5kO#R/a/d=TFQ`YlKCV^&M48[fDZlQiL\"a:&bFu_#S<Ph>bXu.0+nu9E5M%&HK6=hZ)pA:B5&-G5ktM!W_-Y"
    "_uHq?#QQOYd/QlA\"9?gKec-6]B)c'7GlW3k_uG2cL&bNY.f`oScMui&\\,]e8B)k^,V#C>p4TJ=Z;ZHgtcMfNuOoMlici53iQN2sD"
    "hZ*fZ[fE'#%f[aRRfMIJ#lm-hbQ%57bQ$)lZMpBog&FkKg],t,NrOM-D?#+dA,i2%p\\s+O,l_-Mqu=5,AcGj3q#8/1'ELo.!<>.\\"
    "B`La(_Z+-FiW#AH&-50\"Fodp/Y5_H$W;tHJ*<<SK7K7r=49'U+r;VBL49-#pC&eqIXT0dMW;j4(o)Qr6_#@dCE<&`7]`@['eGhl8"
    "kl2G\"QiH:LeGnk76NEh[XoE\\HHiGf#`;a6F62q/ibPjj-p\\omGFTDC?8H7ZK@K81`-ie#[#m![!mf;bUY5g<XTDor5^&YYChZ1@i"
    "&cg>Z8cMikAH6<BHN8!a_>q4I,66'h*<:9_2Z]0B_uA-b'`Xj+S,ZOhIK31B=TAa.$igh=G5`3UhuL(_Gl/'P:]D^?FoU(nMuL*^"
    "*<7Ga;Z.1*ebp!Zs8IWMl2^8Ne,Iu\"R0*6a70+8)0`8?Z'EAsMDZK>.WW7hP!rseNM#h,cNrS2@C]L=4G5s)jqu4e=&--;A)$%/G"
    "mJjWp:]PS:4TPH\\5QJt._Z0?0a8aEaPlD'jIK.t\"QiCFnc2Tj*V#^GoHiKrBX8e4\\2un^5T`;n/\\c5>'L]2u-<ri7#bQ\"^F!<UaN"
    "E<%Tkq>\\J7g&O;:DueGh8-#Fb0*$(ohu>5,0*$D\"!WQs9YQ\"k.1B6nEcMo9mIfF']U&QSB>lY64E<+YmB)apm\"91%T63#X<HN5Jq"
    "(]Z8jn,EgsPQ*`Fd/U!CI/ch=)Z[kWkPfl/li.+gmf'j!K`FI?$NSWU\"TqI\"V?#!CEW=DcF9\"l4+ohuOir=Q/B`KFZ&cdghF9$I`"
    ")um>H-iYFlrr?(\"C]IiC\\c3NI8cR]J'`\\O?\\cBYKC]C10W;gu>Yl=k,=8u+t%fj*=]`1V)c2A.Q3WLK,jo65!4TH`-!s!3=*!\"^m"
    "D#Ym`H2rp)kl5K\"hZ0k\\]E$F\\TDrI%rVnYRo`%ql+TT@Y5QLZ\\rVsG.+omZ'!!&8a?N@M7=THhKOT3Z,VuZktW;b!?=9-A@Zi?Ws"
    "I/bJmAcDu863'7N+93nl;ZQ[o<<0E+L]1QY!!'G,B`BXa`rE:C;ZMXRf`0t2o`)l0r;ZHiqZ$6h,lkFSi;aMk#QQ(L,l`l(IK0BL"
    "[JhZVO8oUfn,LN0c2Zi(!<>:`*<9UM>l\\pF494aJ1B<F7L&VM[QN,,-K`J\"Ml2SX#<rXrU1B:#IpAXR^ErR6^!!'n9\\cA)tO8g.!"
    ":B6\"H`W&[5)?B1(<rYqq>lZGUQN,/.n,GTP;ZQLj:]I9k0`\\BW>6!:V/HG_K$i^\\:/cZjj#QQFV@fJ^oGQ8Q\\IK65FaoC&oOoLgK"
    "OoJA\\pAa^`#QT;ROoVBZgAc<q,lkITPlG@r/ca`-V#T6NYlCd)_#F]@_#N$dec&#;3<=4%]DumM.KCRknbrst=oi+3&-.:^$ikhZ"
    "U&U5S49.8>[/[-++9+k4mf-\\p>Q:GudJb0df)MiO(]R20lMsETRK-7d+ok.6h#@reW;l_oa8\\7%1'*C8MuW_Sh#P%d]DilOZiEf#"
    ")ur)$=TFN`nc,KdjSp;%R/d$^EW?IINW:7((]^?25QDo,_Z9<,:]Ol(YQ&89NW<Vici6Z>PQ-^EQ2a;QQN4Mp=9)\\/@fO1CM>q8h"
    "?3%b?/c[0t<W@OKj8Z[id/U3I>Q6JZf`*r3&cg5X4TLZF(B>udq>Yd@5l\\(h`W(PjQN(7k@K=7Ff)POFnc.nSZN#\"G'E8C>C&ekG"
    "!<A5]<WKZ/[f>=eD#bXYX8bopjSq(:qu?EjOoJbf!WZO,BE'1Vi;[]qlMn9l$j\"lW&cc5;*<7MgH2gbBT`<L@[K'P40EA'O6N8J7"
    "8H>1Z.0-:HBE'(R;?49-490@#%ffB)CB3i(WW0p:WW$!!M?%8h$35k^49/.W4od27A,op663'+J567hbo)=LGAcEACc2`+h#lrNV"
    "HN3@4ec/&<r;^a9NW<eo_>pJ4\\cA<$eG^]nZiAYWb5\\+7`;a$Akl5f+TE$A>GlQk)RK/KMbl;2R`W34BgAd$1&cf'7+TS;;rVn2E"
    "q#B+JEWF2\\T`D(m5QCfbs8P(Y/cg\"mR/kk=4o`(n?N7tEj8e-=df88*6NG%(IfLVl[Ju!^;?,5ICB)oc+9?K^IK6SOJ,^Mh8cWW+"
    "WW66()ZWh<j8VRK;ZNith#C^]=TDM&bQ!k-*rs\"Sh#C[\\QiQjZ`;`s?4od&4U&U2R,l\\e_Y5`PBFTBM_6NHKP4ojgGR/^h!-NGLo"
    "B`P[DZi;'IJcB6\\.KJ?*p&GX'QN*-JnG_#=\"9@0UScG2XAcQrQ`W'9F&-3CDScJHaYQ.`)lMm%IEW=Gd,lh`\\$33TsTDsWFF8rQG"
    "@K9U4C]8ATGQ0`)mf/LOmf/XSkPg_D&-&!rnGdn9WW6]3?iQ&`3<6/[9`T;9p&FL\\l2M%j`W(Mhf)L-sX8asU\"998<c2^fD`rH>E"
    "MZ:fuoDiJ&3<*XlOTAG^rr4JLU&UDYYlF.kquA_WRf?7cfDs\\+O8i#VmJgf!7fZ*[rr;*Z0`X35s8T/\"&-2>$(B=C6FoRp2b5^2q"
    "\\,^.>s8N]18HAhm1]A6k.f_+\"GlO35bPrXaF9$La%KK`5U]4Qu'`T-Q8H9J*\\,Z+![fBq;\\Gtam=ogYaR/dQp\\c70\\WrNV0h>jGQ"
    "`W1,]FoZ4UnG`dp=T?GA^]2jbI/XWUjo;L`k5To2D#]Rs)ZYfq[f;Bg2#i^=Z2hE762tWu3!#fT*rh)s<<)[lIfDq=@/uMk!W[iP"
    "hYrZ<(]P?PP5fh.jT'&qpA[2QXoR2TQiHOTUB#N;&H=0[g&DrkC&]7T_Z8EjHN9K6\\H%inlMhn)Y5lQCUB\"^&^&PM>F8q-t@K1<H"
    "+TR/p>lN[\\ao@_._>hOTe,\\>(@/lo\"(B?YuRJs)`@fQf75lV&f)#t?MNrKjoHN,Gp!WOkRP5eP_&--8@8c\\P_BE,%5FT;@>!WZ0u"
    "9`A])\\,VWkQ2gg`\\H&`.df?<G&H<:A@fQ9$W;igrjnjB)KE!.rjo=oN!rud/\\,Skr55m#1g\\mrJq>Pa@o`4dc?2[_&3rqMEecF\\+"
    "o)<A'FT;FBMZJk=7g\"PEZN$TuT)aB@,QQ?p3WPfS@0,Wlr;Rf;<WImSj8[R-(BF1/-NF/I8H;<^=o`I@,66m+495B\\)$#!_l2TQ="
    "d/O.IMZ8G3&-/j5aoCB#5QC!JOoM0U]`/NC0E=H?rr4&?,QKS\"<<*m:)ZZ3)\"ou%1oDdqPr;YRQ/caH%70*/`7fZ6`\\,XYOP5cX)"
    "jo6q5r;X_7_uI@Kb5]K]l2Mt.4TH?\"U]4$g\"98i1)$&h!,6.cFpA\\Fu#lsDni;^t\"PQ+ed_Z+QTec-'YTDo#oL&[A:fDcuoGQ0u0"
    "/-,_M+ol]bo)FIF)?\?Q5jT!R+ci;`!H2m.0a8[sq+93&T+oj1pV#QJTpAYF!bl9L\"WW2hog]-:5f`-U(hZ(au:&snc2ul#?^]+N>"
    "(BERs\"oo/6e,MN1Du_crkPo/oec4M+!rr<#r;RZ8nc*D*ci:HRlMkf'DZ:@Mkl9WA\"TTVE-3,e$IK3.D%KHY4.KK)?OoOMBQN)[="
    "\\c4SgK)bHBM#W2/C&eYBmJde!kPnifhuD^9_>bqa)up6E5QDGt3WLf5IfD2'$NPJOa8[4]FT4f1_>dd@RK(V570&AJ9`M-m[Jr>h"
    "@/kHNNrUI*\\c;L*dJiJ3_Z..G4TNt22?:YpHN680lMku,bQ!M$q>^3hGlKi*rVe;I'*,lKPlUUZ1'$;5hZ&`<2ugGhq#;Z@L&WS%"
    "HN<=0@fYWl7fO;*DZK;,pAR\\bR/j&]G5m^*$3\"'-2ugAe>6%q0f`5(Rir3`oErTtVL&glGQ2pa\\;ubqYB)h]-df5[6L&g`DB`OS%"
    "8HA_h5lZ94k5VsjYQ.f+(B?`#&-/U.!W\\nn`rO0[fD`;[fDk@>;ug##-33Z;YQ-?V<rcD((B:T=YlFS#&c`CAL&Z&j=8s*:1]_Lp"
    ",ld01Sc:)<1]]?4eGoLIGQ3Hu9`X&Mp&A.p_#A0NiVru[>lc2N.0-:H<WE^3Y5crNi;dQl9`Gh-_>f>lF8sSdC]M'H8H@ZJ%KR+@"
    "Z2`GUD?,athuJ-)\\,Voto)GE`_uSBg\\H%ThQiEQV-ii`8RfD1BaoB3Wp]\"h*X8fj5YlC6oOT<r4!<4>F('#QZ!Wc1!)#smBhu4Ys"
    "E<!ZPqZ$-cFoYSEkl>;q;un$@mJkK5ci;u(@0!P4aT/dMF8q0u3<;,?hZ\"Yt%fk;_\"p+T#%fdCHmJr^Wec3Sf-ig:J-ifA/_#G>R"
    "5Q@JWbl<h*/H9)X70)0E;#r3K?2r.L;#io`cMmD8X8meN*W\\+u?iItB5lf:4BDt3t;#f8MErY,!)upiVlMb#hDZNl<9)n,TQN45f"
    ",6425Q2e,iEW;4&X8lu7a8gDbq#A_@pA`,3'*->X&cbB$r;RB0!!!N0qu?0c.f_%!r;ZHi#6<W\\rr9b5o`+7Wc2Sgb&HLD^_#G5O"
    "'*&XF\"9?mMp]!#L$igG20EC\\DrVuls!W_on,QJ)Ml2M@rs8U^N&chD#o`+1Ukl9WAq>^6i3rf`jqu>LP#661QAH26#i;OYqYlP%/"
    "4THH$2uouYP5l-p3WF(\"M#U$F[/g('q>g$bf`/5XmJcbXr;kXP>lXKumJVb>Hih+_ciJ+cp\\cQBeGQ`S6iSY:M?&qAd/S1dQN<TU"
    "9)eSbh#QgClM`%.>lXd&/cQdjMZ9%Dh>T213rgi5(B7b@rr;He!<<0$*rmGa/HFE&+92lO&ch.q!rs#8j8[R-%fch7$3:#(hZ*NR"
    "$31\\=iVtb8rVm!#\"TSu3&ch4s8H?L)g&Kb*r;S,Err:\"<'`]T]ci5$daoBZd\"9@9XBE6cdp]'OY/caH%!!\"JK+9:R(('#*Mo)Bm6"
    "nc'O.n,FR3hZ*$D1B7FU#lk52)ZU3Fp]&G:irAfR%KHb70EChH+oqTA&c`FBeGg*\\a8ZJH%05Dfo`+\"PrVufqf)H0Zo`*MB#ls`\""
    "$io#](]a4.!!)utm/PK5l2N@9!WX#:m/Iq'nG`Oibl8+P*<72^[K#ar560I<!rr<$p&G'l$igG2o`*nM$NLY:pAY6qmJl;Jp](!f"
    "m/QGPf)O8\"*WQlS)#tu`%fdCGiW&3C.0'_Uq>VE7'EICtkl:8So)IJEjo5;\\'EHnf$NMXVrVuot0E<O%qu8q^oDe=[`W$SOj8US/"
    "iW&ZPq#:p+/H@F(+95pPfDcH`#6<W\\p&@J]-33T9&HMM(%00W5&ca'TkPk_dm/I1g/cbeK/HGAA-3,Or%fe3^\"T\\5qli6q`!<<-#"
    "f)I#r\"98l2e,TIJn,FF/hZ!]Yrr5\"Z56*VB$31qD2urpW$igG2+ojV'%05#[d/W\\:#QP_B-ib+bn,FC.j8\\uU56)T%rr<#ukPscG"
    "rVls\"f`0M%j8TMf%feWj.0/3(p\\uB:-3,.g'`]6S+TVNA$NMUUli.UuZiBt'2?4Nn\"TSl0n,F^7kl2%k'`dt-li6;Nqu88K$NLqB"
    "\"T[W`*<7hpq>]+I$NMUUqu=S61B8*h!W_'V*WR,Zmf1f:+TV!2'EA17!rrc1lMh.jhu>M5:B2.1,QIrI-32s'mf-_rrr;Hee,KUP"
    "nGi7_rr3f8%fjKH*rl]Lk5Pqlh>]Y=huE3G,lmc@mJe\"'f)J5?s8O,?lMh=olMo'-h>[rbli._#-NN3,p\\tU$p&>0q*<8&!%fcb5"
    "'*&LB5QD,kV>hS:_#O-.hZ\"/f&-*pT&-+cl1B@+Jnc-<&2#o*+T`5]*h>]tF'`]N[rVuNi7f^s;]`/'6W;ejW<<!F.iW#\\Q!WXJG"
    "63-BP=o]H?;ZPeW<<+iUo`$KC.0(XoW;fWn%KKf7_Z0W8^Agh+jo8'U^]3Ks+94Y,q#;?7blIG:dJs1FmJgDkhZ(Ur-3-:2>6'lf"
    "(]_&FGl[I9\"ouC<QiGtD5QH!-=9-VGM>n7j[f>punG`jqBE7])rr4GInGiLfAH9jP2uj<c7f['\"RK2XQ\"TV6s2uj*^7K6Qlkl6eF"
    "?2lGUhZ#h@N;tL08,q6Air;UNdJlc<+9<&S`W+Ee('%A8j8W!W`r@@c%fgbQrVoUm:B2[@Z2`b_C]C[?7f\\#<nGfWjA,it;rVu'\\"
    "p&>F\"F9((qrr8Ph#6<ibqu>:J#QR-jkPlG#S,h+>.KBMM#QP54X8h5[fDj\"oM#T\"+WrMbl2uq_5XoI)SNrOq8>6!R]?iW@j.0*QO"
    "kPs*4#6;dD%fkbl6i^`t;ua9*C]FS<qu>(EO8o%U.f^If[Jus#+THH^/-*Wg_>i'c6NH9K-ihQms8N-#PlK,1gAh3Q^]1P<fDf@]"
    "(]a=1BE*J]HiH,,ec2<Cjo9<#`;eltGlY2N)Z]4(C]A&I:&j/On,GWQ$NQRpU]7q*c2Z2k1B9lE9`O&M!<6@)7/^]ss8W)u.KN'?"
    "iVtG/TDq1W7KD*?:B-+M?3$JqGlY5O@/jsACB&Y\\;#b,-A,t`kWrEn84odYEq#5U>AcIhk=9&^/hZ*6J'**%P<<24]R/[p$c2_te"
    "li%n(('%_A?NBd!s8TP,U&Y](SGu4](]d#)p\\t<q.0.<d493t4Z2]\"JA,o4%[/XP8o)CfPGlLtIWW4\"=>l\\%.3<93^)#tHQ(]a7/"
    "f)OP*I/nEhmf@8*-ie_sSH)^k(BH#dkl2G\"jo6t5ir8uYmf/^U#65\\BHN4ra_#Nd$ec/&<HiQM5`;d1C561*Oec0OfirDjT2?>$&"
    "?N;PT[K%NPaT'!UT`9rNb5YlNr;Zfs.KCpu0`^,2j8aQ,;#ke?d/X+F.feZ1)ZM5dB)pE]mf*Ci.fdcnp&Itig&BV&i;QRQ)us1D"
    "%KLhUoD^0<[f@BIiW*6aN;pKg2#`U;f)PmQ_>g,+9`KkI*<=(Yir9krh>bLpK)^,rk5XcIci<\\<nGa%\"&HK3>U]@UukPlG#0`X67"
    "FT>hLGl[11Q2kq)d/S:g=T=B]49===IK9?ILB#HsaoC;u&H=flq#;02@/n@KGQ714:&uL;KDu&R1]W=3<W?J,`;f0''*.:s!s%`g"
    "e,KpYl2MS#p&D`*%0.XRg&D<X?i]Binc('=-NFMS'`\\mI0ECA;m/Q2Iir:>*[f8PlkPmXE-3-L89`Y.lir:)#o)Agmi;WlZ2#oQ8"
    "!WXGF-ic4,^Al^_cN!#+oD]*sk5X'5g]%camJd1e(][e@&-)P,>l]!I\\c6.=DZ<f=*roOFJH2PIXT,*rg]'Y@@K2GgB`If,T)bM`"
    "/c^(qd/_/c2#r%)UB%_$Fo_L@,lp[=V>l\\YLArS\"bl5W_s8NZ3MuSb9o)X.:k5UGAY5U3Whu?gYKE2tlW;l2`Rf@O21B>o([K$F1"
    "X8`%q#65/4!W_Qdn,E^p!rrE'0)ttPqYq*,%KPhp&HLbh('*\\#o)Ba2rVufq#QWlas8NT0(BEe$\\,R0C3rnjO,67342?;\\8\"T\\Au"
    "%0.gW0ED\"M/-#\\Nq>UNs*<>L,-ib:g,ldrG!s%`gkl2\\(+oi;Wo`$EApAYp/\"9A#m%KP>b-33W:'`ckc^Ah\"0p&>U(&-*CEk5Phi"
    "-iak[q>V62\"9A#m&HELF'*-qi\"TTMBj8T8_(B=pFr;RH2)?:0G0)u\"Q('*Irk5Q+q,lePX!<Drqec-ThirAcQ!WWK+q#A/0%KJNi"
    "^&KAY\"p!KZq#Bd^-iiW6\"TU+S%flD)-3+5M'`dk*m/J.-\"p\"T$kPmI@mf25Fp]'CUrr33'o)B!rr;ZHiqu>XTf)I,umf2hW*WQ?D"
    "4TOLAmJdRph#GFpo`#m2%fddR#QPV?nc'C*\"TSW)+92NE1&ra''`e\".hu<o]rVu6ap\\u]Cn,EUm5l_u,('$,j/cau4qZ#dZ%fdjT"
    "-ia\\Vq#B=QfDcH`!rs,;$ip,'nc'a4'EBN]$ioAg!rs&9oDe.V5lfjC]DiZIo`+4Vq#BUYj8TSh'`dq,/HFN)p\\ta(b5WL_$31S:"
    "nc&^l/H?\"U('\"gE2ZVJ0&c_t5)#t]XgA_rh!<<*\"*WXpohuENPn,ECg$inZSkPrd+-iiK2g&M!M&-+KdlMhCq'EAsMl2UMX('\"L<"
    "df91DlMp\\[l2M\"hh>\\,gmJeI4/cbMCrr;Heec5=BpA`bEn,MJKqYr2KrVmE/%feQh(B>$I*WQ]Ng]-L;r;Z'^o`#^-,lmB5#QWla"
    "l2N\"/&cht3o`#m2/-#kSf`1F?n,N\"ZjT!^/!WW6$/H?Farr;6_hZ(^tWrE)\")$&[r%KPkq)upQN5QLZ\\(]`b!5QEbDkPs`FjT\"]K"
    "s8W)u,QOV>'EA=;rVu`ol2T02pAaU]*!\"=bhu=Gl!<=YN\"T\\/o!<CdPfDdf1p&>U(kl?hGU]<UZ`W$\\R;ug,&VuX(%DZBq@L]HQ:"
    "R/bn?h>\\,gs8T/\"*!#(#:B4Ap[/LF52#n$bdJmGO^&X#i<rZ(u!!&Mf3<4d5dK%8dnGdb6_>j<2NrH!Wjo/lmh>Z1/q#>:5p&D;t"
    "m/MS9OoM?ZgAd031B0rG'`[\\&%0:YQh#A`%`W&1'9E<<:SH\"]OZ2b\"-\\c9,=VZ22IXoJ%n+op*loDe(U/HGGC<<!.&'*.7r%feip"
    "?3\"..RK&KOD?+AM9)taeHiOf[+TR&mDuZ=-ErR!WfDcB^W;d>-iW#/B^&Qjgp&CQ_B)g$RWW.&?632]<$32UWh>a2LqYp<jl2O3Q"
    "4916<>5tZ(aT),:dK&2*\\,S&\\r;UF1Fo]/S$ilUo(B>*KmJdImNrR)u7fZlr5l`G8_Z)=j.0+/a3WP$:?2tQ;'`]idRf=0)a8Z>D"
    "%KILL&caE^Y5]=<V>go'XT(E`_Z']<ec0Fc,6El)\"9:.V0*!L&H2dU=7fY^Q`;d[RJ,ea5Q2_3l70&\\T]`7g-]Do5<[/]@iP5kL\\"
    "*<8t;IK5K0TDgVHFoZ@Z\"os2R!<>dm:&mQ[NW7<(5QLf`U&augpAYU'q#IJqRK30`8,u?aF8u7>cMo9l*<>F*E;p%@.f_p:qZ,UU"
    "#65VA$NGYUYQ205\\cKqQ)utWlj8Y&;7fY=EEr_s78-\"AD56*&2'`f?U>laQt!W^^LfDp'o(BLZ<2u_h9\\H\"8_>lYH:A,lo9[K#=g"
    "e,EbT>6!U^*WS\"sZiTLmrr3r<GQ3X&UAmabK)imi9`Jr0#lo5Nkl4lfjSfAb!WWc3+92fM`;]-'3ripnVZ4%&h>]kCDZBG1?N3t)"
    "-NMEk%ffu:s8R<BPlDX%]DnH&AcR;\\#QUFq(]Pl`W;f!\\AcL<\\[Jrl!o)J%UQN&93%05YlAcK4=@fQ9(\"95>\"JH/dP^&KAYrr4,@"
    "(]`n%nc'1$@/jm?)ZW&%LB)/kfDd)rk5QS)('&jaQ2gd\\a8]9CTDpPEo)IJE!rsJE^AgCtPlLIWpA_](ErQ4A_Z4EO&cd.UgA_ie"
    "huB5HY5^H\\$NP5J3rnXIF8f,=\"9@-T9`NZDErifOo`)o0KE,3Vo`1BZfDhQD,60t.;ueWQf`#ag8-*W/@fTL/0E@46*<,p:s8Tn7"
    "q#202V>l2Jf)J8@d/WM6/c`TcJ,mpqp\\tBsT)YnlI/ddZY5g6Vo)<e30E3p1^&K8WhZ2p?KE&^e5QCNYg\\p14+oq-47fR]4mf8.D"
    "s8PalVZ8:KAcT%7m/IFmL&f<p%KLhUA,]L/%KNF.8cWT+&-\"Zg0*#8X631*d$ii0b0)u1WXT.D]OoR!3Gl[O;D#g1,:]L1hGlRF9"
    "ZN#ITeGp'Z!s\";\\8H5OdmJf-GJ,mLcAH*hR.fVd7A,NA,GlTZ%m/Oj#@fUQL1][LS4oit0RfI.&:]O/gMZ+t%g&UC;T`@U`HN,5l"
    "qYs_!NrFq9l2:V_W;tTN\\,U(=Z2]mc+TJeJ6NDN7?N?Gm8cZI&]`3$Qr;X2(mJjToEr\\&t#lqO9s8Q!t.fYS0jStnOF8q7\"o)J\"T"
    "NrE5_%02=d=T<^IXoNtOMu`2CZ2gm)0*%^GFT>&6cMs(-(BG!Gc2WV#-ipUS[K(+D[Jon\"jo4-:jo:eL,leYZmJe[:/-(k6/-+f3"
    "D#i\\t(BDAQPlI$L4obK\\,62]_+9?cg%KO*?BE,dIao>$79)ppML]Gg%GlNBr?iEn&e,Ml<WW*J/bl?]&AcV/rk5]H$ScI4=UB$>S"
    "C&f1QScC8@ci9\"*ZN([@8H:mRs8E#t)uspX@fO=F.K?RO3rm5!$NNElpA^fbT)_ml8-$m5ErUpq*<H';P5i2ofDnbK9)s)7i;[lt"
    "KE1H>^]9/h1]Na?@K'a:&,hIeec:O+0E@[D*W_o5p&At0\"9>>\",63r.OT8njqu=V61]TfA?N193@K0+(c2VqebPmJ#AcB[KK`HZ("
    "A,i%tf`,^e;ZAl['EDkHOT5I`eGo^PWrH`4jo/?]B`NGYM#guag&?[)ZiBClE;pdVS,e-=r;VlZrVg[7^&:k0I/cq@DZ=PQScQ(q"
    "*ruuPDumEJ*<>p8;ZK#\\Xo9.;+TQ!PG5n]F/H@!tC]Jk`>Q-tgr;T\"^D?(4IU&Z>;cMuc$eGhH.V#R_\"FoYPBJcK-W8,q!:XT++V"
    "2#ku(`<\"fqd/U<KP5r)k;uhmXPlUFU2uj-`Ac?oS%/i-cJc9EajSuspn,TNh4oiS%A,q_k!W]2\"F9\"r4:]<`]L]974WrVDbX8dnU"
    "mJhk?62inEXT'%9UB$DU`;a]TJ,foV2#mOS%KL5ChZ.$aGlT/jnc(KIMuQHMq#AD8g&^XAZ2n&,ZiGUUM?)`;bQ(65&chJ%ZMXV#"
    "')q>!`rDq;NW4&!KELoJHiQb<_#Q\"c'``FX%fr:#NW5OIXT+Oc\"p*rg3<.A-&HKHD3;qM.!!1sVp&OR]U]Htc`W+`o`;]l:HN+HS"
    "?3$u*huBAJ6iO1f#m0u'bl-Ar@fb9_4TDtnY5i/4W;[J1`W1>bOoH3t$30VsoDXXI1]Yi\"qZ#=L<<GVh5ld&JhZ**GQiC@k9EU:R"
    "mK'6b3<3Rib5s0q62q;n[/Y[W\"99eL('%_Bh#@`^j8T>`df7ht6i]LQ70!etQ2_'h63-0Jqu7T98,jP0!rri38,sq8o_s7<^Af,P"
    "h>b(d^&W'OGQ8Q[('++/r;OtA5lcN:1]Q514obEZ<;o\\oMu`)ADu``8a8`=B/,pssnc/+Ya8]]NHN0iAMuL]rF9#eN:&eo-%fhRh"
    ".0+JkTE\"E\\;#hmBZiEu(H2eBT+TO%nAH2o7I/c/,-3/,e3WQ#VEW=>ae,M'$Q2feAOoSSa)Z`e94oege_Z(VV&HL>[%KFuYciCcZ"
    "g\\t1Q#QQ\"J3<6Shp]!&NQi@3h0E2jhJ,eU0+98YG!!.`Q>6'6TGQ0`)qZ!2gnGgB+`rCJf*rlfOquD!BV#RCo70#CLY5jU`@/mV8"
    "2uofTc2]*hV>mRqci6?4jo<F%_uONPl2Q24AcR&T`W$_S+9;*7_#O30r;R!%M?\"7heGg9a!rt%T\\,XeT'`]!L^&Ra)FT4Z-!<CRJ"
    "QiQaX6i[DkN<\",$XoO.UEWGD)PQ/2okPs`FVZ>cXZ2`Y[QiKt`+ol$O%fd=EU&\\^';ZQ\"\\WW2&Z[/aD2YQ)$0!<BJ+W;d,&/cb5;"
    "_>eZW#QUCp5l_`%;ugG/dK#('L];5l\"97cg[K!Z8DZJkuV#LW!;u]ht0)p%n8c\\\\e8cY=Y5QBO=hu=>i5QF%Lk5J'TY5]I@j8[R-"
    "=T=?\\@/p-(<WC;B8-+2>0E<F#lMnQtec0Idp\\t<pq#D32RK$UnRf=!##6,D</ccL_^AgCtF9-=]cN\"m`8cVfh-3.l^EW70^q#;H9"
    "JcA:@r;XJ1U&jT\\)$,?il2OW[QiIZtbl@;7'ED270`[mJbQ$Dt-3,h%KE'j0mf,QQ%fjWLSc:qS_Z)@k0E<U'`r?;EKE'@!MZ5()"
    "C]?Eqd/RMS3<*.]V#SO9kPoE!\"9?7:[f=_T8cRlO,lcBoK)idgDu^OO/-*uq[/\\n\\bPrCZjSoqpT)[UGcN&1iGQ;%M1'%.M;ZM:H"
    "dJnt'$ioer\"TTSD<WI(=lMiI:j8V^O'`cDW,lc-iAcUolNrOJ+A,n:`C]=qG(BBj&+TS5:m/MV:RK(,'+oi#NqYtX<SH\"ZMZi@<2"
    "GlN6m8cKb15Q;/mKE)#Qjo<a.HN3d?rVp($M#ZuE5QUQW%fk8]MuGg=mf10(>QA=88cX_Jci5j%MZBRR)ZUfW56,Bt\\c8T-,ll<l"
    "kl9ZCaoC)p5QHQ>gAa88.f`0@$352J6iZcX!<4AG+oqN>lMmpcrr7cS+TV?=jT(tR<rW:&E;ri:h#@ocHN<F4.feo8k5W0qVZ:Q6"
    "OT;oje,R;anGcnr9EF,O*<2Q/'*'ul0EBN#%feioI/mFMl2Oug*rg]i$38EPFoEH`q>Q0M56*57VZ0j#4orh+o_qD^63\"t)H2^kF"
    "&-;b.0E;R_gAj56XoCWd2uoEH\\c8H)9E'tP%fg/?'*\"m00ECtLg&NQ&b5brN&HM(qp]\"%hiVtJ0$inZS\"9@ok6N9^ZVZ3k\"@/rds"
    ".0'DKo)J.X.KG,%])Z[I)ZU<I*WX4[7K=\\6VZ/aY+TT+RIK.IijSt5?!rrr6'ECf*,QR95*<8\"tU&QtMM?#=1ZMu3NM>qo%3rhYK"
    "J,`FIYQ3kdV>qh@2Z`IKErcXKTDoE%%fct;PQ*<9Gl^J:+olcc^]).N491WG1&tY],lls)L]974T`CP^p\\u!/-ii'&1&u7n/c\\HC"
    "!!$p;LB-*/_Z*%)@fJXmOoS/Ur;U^9ErRrq?3#6NWW4RL4oco0HiI\"D#lkP;-30&+J,dRh:]Si@aoS[F*W]UI3r]E`X8qbi\"ot_("
    "N;r>G,QM$KhZ)@1P5f\"kH2sE6rVfgs?N1rDjT)1X6iJtD(B6DsH3)4hmJi7I8H>\"SoD^WI63)oA3<%#\"kl=ugX8`S.P5pmJg]/8o"
    "S,fDc=8u(r/-#hSiW&rX&-.sqKE.nLo)GWge,NtZC&eM=jSq@B5QACq9)iN'+95RGf)N/Yk5RC?OoV3T2ZQ5GUAphb_>gP8FT;CA"
    "9*\"M^GQ5P\\PQ956qu8k\\!<CaOdf6<G?2n[>+9-Kaq#>sF])QpR49.8=(B@M:8-.cNO8iqo4ob3T.0-UQb5_YF:]L4i0EEg,+T^-n"
    ",6=;57fYjT=9.XcTE!XFgAbab7f]:aDufS1p&NhH1]Rd]_#DOW*WOjnM#cH57f=;,=8t>_HN<1-ec-Ke_>k>NY5eM!ir:_3?N(00"
    "L]IPVir=K-cN&\\!QN+,gL&h5Rg&L@:GlUV?WrG3^p]$KY(]eCOp]1-iMufgUR/gLjV#RIn\\c7Zgq#>@5T`C)Rc2U]BM#aUUUAt;o"
    "X8eReA,hblAcH9?U];52B)gH^`rBEIr;bdV/cZ\"S;?/r^8,d3#]`1n0[/JbZDZO;F\\c7upa8c;A\\,\\2]eH\"S.bl?Mt%f_4_0*%C?"
    "%f`7'7/i#Bnc1`P,QQNt_>s$&+9)oOR/g^s7K=q<+oO4t#llj`T`BoJ_>g#%(BGBPSc/onq>Wk]Z2aq*l255qWW$-&VZ0g#)uqbm"
    "OoNW*O8VNG9)[HCf)9[j)?U`R&c`XEeH*A_,ln8L<WK?(+TKaf6N=^t\"p/35Ac@qoZ2^a%3<-)_62ufBnc4=@!<<E+-NI*G.0/i:"
    "VuPZR9E+8XE<$IKqYsk%/H9Mdqu>[U$NN-dcN!/0$NM7KC]J>P%f_%Y`;dgVK`CiIM?#U9p&LZa5l_u,g&>L^3WNCbKE!.sh#AGr"
    "KDltn)ZVMkH2knbdf6TPfDcrnq#;33_#GY[<rdRH+ogd,/-%[11'!@8/HDCCQ2g4OT`0<=+94+r7f[K.0E3I%'`e\".0EBH!;uaH0"
    "o`\"sm7f[u;Yl8D;$NU5,rr3?*KE22Ua8l/<-ig%B?iN=j;?6=gir4W31&rHtNrKmq!rk.YPlGY%g]*B9!!#Ig9`G_*U&R%OW;gu>"
    "T)_1Xs8Tq9+okgI!<@'=bl:cGY5X(S[Jr>hP5r2pA,dGJ5l`#--33rCg])Es.0)[7[K)s\"Q2g=Qp]'jb0*\"rOXT81s1&qmd=TFfg"
    "hu=o#;ZKo!:]EBS<rj$9NW:p:*<?->ec/kR/cbkOJH1#sIfB`T2#ooBQiG&).KJc6('(T<dJp3F9)tI^g&Eo0OT14=_uFlZ:]Tq`"
    "O8g=&+94(qDZG\"^1&k2QFoYtOG6\"!0W;j%#9`RK[b5]]c\\,bdn'*-5Trr9q:T`@=V=oc88FoOB#l2R:S7f[<)K)g?#^&F)m*!!8D"
    "@fZ#u\"of,6li4$cj8Z^jmJk<.'`]'MEWGV0GQ8ccC&_]CC]H$e6iV9./cb/9^]2\"Inc,'Y?N8=N$NOuC$NSBL0)r*SYl?cbUAs-N"
    "LArV$G5nrLMZ9gY;uWlu$NVLP^Aiuhp&GR&TE$YFMZ:]r&cffK/HAZKYlOh(6N//.d/H0-n,GiWb5h58$ilju\\c?(;%fl\"sdJs4G"
    "FoZ4W)?9+(g&D<XGQ:G<_Z.:KiW&BH#lm*f5QCoe$ip,'qu;iZq>U'e-i^RR)uui8,lg:4&HE\"8VZ=4+o_u],E<,G,Sc:VK;#g@l"
    "h>XJU<raBDdf6QPkPlP&'EAI?^AfV^YlAA:'``das8V*YY5m&PPQ)*m#QV+0KE+mNg]&2mV>h),'**C[aT!jmjo5MbHiRg[!<;'Z"
    "]DlpP@/rXp#63ldCB$*jbPtWCf)Xt5B`EG[RfF$#,63c(]Do,7?N7e?j8bVKXT8(p]`1+p!!#ms/HGGDYQ\"e,2?>-)N;o+B0EA!M"
    "PQ:7R0*\"QC0)lplI/g&D*Wa@`BE-lhNrNbm&cflN&-0':2ZW^S%06D-;ufu\"'`\\UBli0`\\DZFPQGQ/$N,QOnEQiNcYD#_3Jbl?]&"
    "VuXC-kl8I!^B\"02+95@@^&Z=Unc*)!@fQ'\"\"ooVCd/]+)l2O!K\\,SPj?3\"R:0*(&3DZB#$8,o\"XJH2tSZ2f=QrVo(^bQ\"mI49<J$"
    ",lmH6&cdmk;?'o$`rPl6nGbiS)uhhsqu<_tYQ'=V`W(DcDZA)`A,m;AO8dK+cN%)IgAb:S4TV\\cjSq(;70\"V6>lUr+h#H736ic]T"
    "ao=3t/H:(s&HLVdM#[8N)urY31&r0lLB,Hr]`7O%0`Wa*PlEfEI/cb<QiD\")]`.s3%KQ\"uSGt_NpA\\_);?-e!AcQfMa8bT-GlNR\""
    "FoZF[ir02`PlLFV\\Gn#Yl2YT\"\\Gs_O8H>dj9`G4qao;kO;?2IP!WX#:)ZVVnkl7X^&ch>!B)p0U\\,[rX(BN=i3WPBC1&nufdK%&]"
    "70.l=Rf>5GgAaqKHN5f#2?9`V8H?g2*WIkp/c`]f7KC.&g&K@tAcO4Zci8OrO8uup560(1XT*bLN;mMjkl5,m\\,Su!jSusoX8brp"
    ";?<`s`rE^OAcQ?@^],>Te,P[5JH*:^%fgeR*WSP-8c_6WL&X@9V#SgA63(-fci>Ho:B7Hq0*&*QbQ!@u70\"D/h#ADp:&m6R,m\")I"
    "2#lA2l2A*k^&TAXec,XMdf2T5m/D80)$'.*j8IC*XT7\\d@/i%`Mua+_Rf=E/!W[WJ]`.'nM?(EkAcO@^o`&S)lMoW=6ib\"%56\"dd"
    "ec8;A4obT^3;s0^9E=S\\huKJP\\Gt@aQN&62-3/5if)MBBD#f+dK)]Qb]Dtq33rg<%ZN#RX63(Kq6NF4gTE&[+3<\"4'[f<*&.fM4("
    "[K,jrqYlZW^]0Gr$ii?jpAd5S3WG9AG6$(j=9*1<#QOi)QiFVrV#[UsFoZXbIfSa3NW8PIX8gBCfDqoLcN)/hL]8Ls<WLDE<</?a"
    "a8^kn;u]Yn\"olXCVZ8XUGlM+M7/jn#SH/-Y%01MN]E$@ZC]C73?N5KRf_neME<1([4TDP`&cns2(B==43<=1\"bPt05g&=eIaT\"C'"
    "[K&VoW;r:b`Vs<GD?,OoJcM;>,li&cN;dDgNrM]LY5ibIF8usSXT+snI/s*@f)Oe/IfH#>!s#M'0``a(VZ&.IP5iQ%/HHRd\\GppV"
    "bQ(fGQi830T)Q.r%fO$>%fq=_QiG;.L]C3MQiKPTmf6Yn56&b(NW3hp3!#lV*WNGEo)BR,q>Ro)_uMn\"RK3Bd4T@eK)?,3d!WXVH"
    "nc#TiHiVRp<!%dRhu>,&*<C0Y!WN&sdf6u[b5VkMb5M8<)>kBRli7Oth#UdXchqneMu6lZ-2`#fC]7Z@)?RhUEWKYLG6?Ot$3I\"$"
    "BE5\"0-3.-K;#h\"(ncV2WlhjKTW;m&#V#T!H,lmfE!!-^1/-$\"W#695QgAebaf`0\\*)Z]7)s8OqV-3-[=0*%F?$383Jh>_?l5l`\\@"
    "hZ$LS[f6m=GQ;O[0)u+T8cKb1NW6<a*<8k8p]$]_mf+^9('$,j=TIae$NRO6jo=ZHT`=cd:&oS?;ujT2p&CujAH44\\8-%cO\"98E%"
    "-ib7f#QTSYKE'<u8H?X-(]Z8iX8gfOnc(HHV>hG6<r`F(ir9/^P5fP%!WXqToD_klPlH768-\"hRfDk[Hli09OJ,dam+ojn/)?:o\\"
    ")#u)cC]M<Os8N0%jo8We5l[8PQiMR7/cZC^e,NDI=TEF@lMht,-iak[#64f*j8VIHm/O!`[K#ju9`QdG70%T40EBT%I/f$'`W-&?"
    "=odI[gA`&kTE![Gq>W)J/HGbL\\c8u9g]&u.jo>2WPQ)[(l2MFt3riIa#QPhElMmLV;ZIL3$ino[M#_c#,lmW<kl1\\a>6+^'Q2p\"G"
    "+oi8VpAZQAnGejTV>n^<*<6HIf`0.pT)V%U9)p1:?iVGOXT1?]$ih%CCB3f&>l]?R0*'K$k5Q7uYQ&27!rtai+oo(PGQ7^DYlD]B"
    "!s!'8Eratp6iWGPTDu+pnGeOKnG`LhiW\"Q2FoYVER/`TS.faAc<WCqUK)jX*.f\\o9L]ED6VZ-_un,In;cN!#+%0,>e<WVspUAfB:"
    "[f;HjpAhN!T)cG%li7Rtl2JKu@fMYl)uu'$k5\\Zd('\"%.%fp&;dJm8JV#X!bN;n>,f)P\"7g&LgHM>qi$5l`54;?%a<-NM*bJcWdg"
    "bQ/siD#R94s8S&Ya8Q&=mJhV7&-)D(9E6sNp]/S>pAZ98hZ#80]`<cd;?5/F]`1t26NF+d%KP>b_uV4bmJf-GH2o;l_>arEK)b6<"
    "h#I-K)ZW/(;#bS:q#BIU[K#ar?N<4g:B#M>g&U78jo61u\"p$pgir?gqiW%O1`r6DFli3(H\\,I$@kl>u/0`UkG@0!8+B)gfh^]=62"
    "p]%DrC]D-LN;rnV8c^1:TDoH&?iU?15lek'\"TU(SDZ:m\\_Z'i?-NLFQb5Xa-p&A(n)urh9=oZqMPl:+NU]4g)S,a'\"B)Xjl%fg\\O"
    "a8ZJH$iso=oD\\soq>]7N!s#A$3<16%p&H`GA-$rU_u>/ch#@Z\\WrMqq3<3Rinc+\":-NIcZh#B#-0E7aF`rEdR#lda$kl6\\D]`;[C"
    "^&A*6>61MuK)\\7?.KEQLgAm$0aSslnRJrWSJGmRg;#j8hZN/)H.K0_T:&m0P=oZnMA,rh7B`G17\\c:Lemf,3F/-*-[`rKrU/HOW,"
    "_uD.eo`#O'\"99A@632*+MuI#\\oD^WI-NM-ckPt>W!WWf4h>\\>m!<DNes8V?`!s%lkb5W1Vnc.tUrVmK1li6MT#6=>p)up0Cn,I##"
    "mJm1c*rlTIi;`?I1B?b@$38<M7K<Pk\"99PEgA`r/'EC&ls8O&=r;SVS+92iN('*+hir?jp#65\\Cr;S5He,RAdp]\".l5lojC$j):c"
    "ZiDi]7K@l9L&i+kf`4qM1]GJqL&\\LZZi7]>XT#C'>QD54:'!$M^A];Vl2H/2c2grE5Q\\4hqYb71[fBV3e,OCg_uDatg],+iAc]@@"
    "qYkI4i;VI2QiKe[#lu@R1B9fB:B4/j?N,KU6NBXW:]Eo`,6146&chn11]Zh@]`5tNnc'^3p]&S>s8W-!(BEXuhuE]U!<<9'(BF.."
    "!<=JIiVtA-,lf7l*<>[1!<DNe%KIXPj8U2$m/Iq'&HEsS+ohTC*<?*=j8Tqrli62K.KK/A-NH\"(,6/DX2uj]oo`#=\"&HKTG&HKNE"
    "oD]U,li.Os('\"L<_>jN7nc.PIir9Mhi;Wr\\-NNT7ir?ss-ih0bnGbHJq>[l&f`118-NM0d#QQ4PoD]@%fDj>\"h>\\Gpi;Z7H)ZUlY"
    "f)I9$q#:U\"'EC/oq#;N<!<<`4lMpMV&-2S,$398h%05qug]&r-7fXG-s8N-##QW]\\ci=%F!W^pRmJlDMp&>@!g],h($ihFN!rrH("
    "\"9@<Y1B86l(B=O;Zi:O9o)BC(('+(.&c`CAm/R(bdJk0d$ioes#QVsGU]2#.q#AtGfDcQcli6)H\"T\\>t7f_-?p&>3r'`d(iir;OL"
    ",QJ__nc/(XjSp\"rl2TiE)?Bg;#65D;mJl,Eci4pa!<AhnnG`Xlqu6s&)ZU*C#65G<qYq?30*(A=jSo8])uqPjir@[2o`+@ZrVu9b"
    "+TU!k#lqsE<<2am$NM=M%fjuV\"98E%70)<H!WWl6!!(aQ\"op^b*rlZK'*']d2ur\"=+TM`Im/JL7n,NFfp&>3r*rloR$igM4\"TU+S"
    ",6796ec4Y/%fd.@(]XgA0EC26X8bKd2?4Qonc/\"VjT\"BB0E;mhdf2H1#QPG:!WX)<+TTI\\qZ#+G'*&sOmf+1*m/I@lrVtdT!<>7_"
    "63-]YpAY3pp&>*ojo=fLnG`Oi!!)!X(]Yi^s8W-!!WWB(s8VBajSoDanGa4'-NFn^!<=>Ei;X;f,llTt&-1Vfn,F4)o`\"mk&HEpR"
    ")ZUTQg]%ld&ca`g*<=pq3WKBb$ioo!dJs7H;?6:fq>\\Y<j8U\"t('#?T2#n!alMpGToD]O*&ch(oqYrq`!<<-#&HLA]%KQ5&5lgi_"
    "_Z0*)7fWephuBn[560F;_#M+J'`^5op]'a_$irNlF9&?@OoXVDOT.<>#loe^mf+1*P5eS`\"9=tm?2rsbIK-JNJ,cVMOT.<@pAY[("
    "+9:a-DZBh='*+p1f)N>^5QCiciVrlXiW\"W4q>W&I`rFio(B>HULB!J;q#AbAaT\"1!/ca&oiW%p;0`^J<o)GTf_>f]!/-%I+K`L`F"
    "V>n\"(9E=bcNrS)<h>`Z=$32@P)?@kY\"91%TWW+\">^]3[#!<C.>l2U;Snc/Ld.KJ0%FT=2t-NFMT1')b&L]G'e)Z^'Adf2H1)?<,)"
    "\\c9eOUB!.O)ZZ`7k5XQCX8binM?!,Gb5VYG2?<OPRK*3cao5-;_Z0?0HiVLn2ui.BFT<?\\!W_ln;?(,+)ZUoZ&-/s7ErQpUec.<'"
    "k5XNBPQ2Eu!!\"VO!s$[I`rFus)$%PR?N>]Y^Af,P\"p!idScBl5WrHB):&rZ@X8fL*E<$jVp&D])AHDf1K`IbFoDe(T,QJS[:&t=o"
    "'EI_($if,a0*'W(_#H(gN;aUnVZ9-c+99[e7/u9H2?4Zr`;iR3[/]Xq0*!a-1B<C6XT7_fV#S[=jSo2[NW8\\O5leCo%03F.V#V20"
    "%KIgUa8Y)ug]'kG$33^!_uCt^8H@3=*<4pr,6@-1OT8A\\bPjI%f)H'W,lb.K\"Tb7q)?0g?C]I31.KF_m=8c%t>Q3db)$'X8C&qE:"
    "SH\"!:!!\")@nGe%=\"TOtkhu?CM8cTh2bQ#'N?N<[uCB(sICB\">8i;i$Ao`2Z*Rf5#A\"9$RGJ,r@EB`NthM#kZt?2o6NEW?CHJGq5&"
    "MuZ`SD#j>1g]+8QjSuaiB)i5<`;g&A+on58Q2kk)8,r&W7f\\_PV>m+eRfN!YoD_JbAcGX.$NQt&ao=j1huBPRQiM%)T`BlJErZ(;"
    "0*\"oNgAj)1V>hnCoDcc0CArAU:BCIpLB&q,;ueBIgA`Z'2ZO<fDu]b8\\c<`N,lVlbC]M9NEW:\"Y1'\"BT'**.TIf9NOI/a6J1'!jF"
    "qYfLTh>b4h3<7_4l2Leb('*e'XoI)SQ2o834o]O%U]2>7/HLe1dJaIQDZ?[8cMnIWaoGB@oDasROT=/:h#Gq)?iYTT7fQTk#m&o_"
    "9)lp20*)dfqu8h[,QL%/0`ghE^].=79)uC#X8a@CY5nY'\"TSf-fDd6!#6<faJ,d7^,QCC:4o_hhi;X8eErR6]K`K!iXoC-W.0*EL"
    "f`/)Qc2W4kC&^I!q#AS<C&]L\\c2RhEB`LX']E\"H$FTA*7B`7T&QiO#aL]FITcMrIqWVqbTr;Qct_>rZsc2c2jiW&9Eh>bh$'EBK\\"
    ".fe6%q>]7Mmf3%]&-)\\1qZ#m]rr<#u%fcb5$32CQ4TI2:qZ$?jbPrI\\%fck8\"p!$M_uK<-k5PVc$NM%E!WWB(!W_Wfnc'@)r;YpZ"
    "s8OhS!<Dcla8Z\\N\"TTVE\\GnAckl2.n(B?Dpl2N45f)PdMYlF.k`rAp:ZN,XXo)J=^O8Us;U&e<qb5S@?$id1*JH3.YMuL`t@/lVo"
    "\"ouI=rW!T3<<,5`WrR8@:&gOXMu_r>4TG'Q$ip5*&cSI)Era2XL&bKY*!%kq4on\"KO8bOJV>h81Q2otF'`c/N3r_nSD?/2dpA^EY"
    "ScNs4)#sX:d/P9inc.SJ.KJf7Z2Y:6+9:j0)up!>-3+DRZ2Z<S$31/.+9:^,!s%E^eGhf70E<X(\"99SFkPscG'`]N[bQ\"C<pAYp/"
    "%0/<e)#sX:p\\tHun,MhU_uD\"_)$'I3p&FjfnG`Rj(]YBQ\"TTG@\"99\\I*!#s;qu=M4$NSiZmJm1c#ls2h&HMb/-3+qa!<<c5q#:[$"
    "+TMQDqYq?3!s&B$c2T9olMp/L.0.ltrVtXPp&F4T!!\"eT+ohuNo)B'tqZ!l$%fkemkl2P$#ls,fq>VH8h#APu!!(+?<WEs:kPn!O"
    "g]-\"-%05Ae*WZ!8p&>R')ZU6GlMouG(]_n^7fXJ.mf+.)q>V!+kl:S\\h>dHRaT(6!\"TU+S!!!*$!s%!R+oi5U\"onc+k5XrN-iir?"
    "kPslJ$NLtC('\"gEmJln[p\\ta(.KBMM$32:Np\\ta(b5_&4mf2SP!!)$Ym/ICmqu8ST!<<<(p&>R'!<<6&q#B=Q!WX)<jo6P*n,G$@"
    "('$W#m/Ib\"j8TShoD__h!rr`0%fk2\\ci4CRp]'se!<<-#4TH/r#lk83!W`9##6<ibjT\"]K/H>eOq>U[\"n,F4))$&[r$39Jnrr:sW"
    "*!#:(kPra*(]Y3Lbl7hHn,N:bhZ)+*2?;Y7\"TVm0r;ShY$in<I,QRT=gAg:7<WN$s%KIOMdf0XSg]-C856)`)#lk&-o`+F\\'`e%/"
    "*<>m7oD]$q(BEh%&c`LDgAg76+99jirVls\"l2O!K$NT5es8VHc1B7d_q#;95nc/1[(B?Z\"&c_t5%068)(BECnoD^-;\"998=$NLS8"
    "p&Fac$ii9fr;R9-2#n-e,lg+/g&D3U]`.s3n,FC.W;lAe$31V;%0/0a$igb;\"TSo1'`\\pJs8W&t)?:NQ&HG6\"&-)k6p&Fsi'`]*O"
    "jT#5Z\"98r4lMpDS!W_-X'`dP!)$'F2(B>QXir@U0!W_Kb4ok*P!rs_L('+\",#6=f(ScCSID#aV;?iVAN_Z-Y8O8hEE,lmiBr;XV5"
    "FTC7t)$%PRc2Vha_uGMm#QQ\"JEr]AC)ug<Hq>VE7&HEgOQiHaY63*ta*WW>BRK0Pk4oe1T!s!NFg&DceaoCT)2uj6b)?1WU\"9:(S"
    "8cK\\/LArt.jo8rnLB+RYh>`61HN<sC'`^/m\"TST(@0$0*<<$J/`W%@e1]Xi^>lQGW;?4]9%00$$e,T4Dn,G'A&-1;]B`H<Vnc'p9"
    "$NNWqT`>5rI/kr$rVqoXci;VshZ#J6V>h\\=!WZp7IfGc76N?\?NVuOm=\"oqL$HiGJop\\t0l%fgPKR/jo\"g]2R!AH*/?\\Gn;a('\"dD"
    "MZ@u&_uGu%qYqE5,60\\'EW<'>+95@@l2Sa'\\Gn/^/HDaM(')/M8,qHGhZ$.I3rn4=PQ:^_=oUM^f)NMbLAqY^'EHAVlMl#-WWDko"
    ",6/_a/H8iQJcALFIfSd7/H@-u,QHHsGlMLY_uUVR^AqjFC&dDs0`_4Qe,VK/4ojUDjSq+<W;gB-2ukr=h#<94/c]/WHN9!)3!!Ig"
    "p]!bap&D;sQN0#G$NPGOZiD3J9`Vj+%06)#^&OQ$HN,Pso)H?$(]jX9(][V;FT:\"nK)]<\\`rH&<\\,RoXUB'EUQiQCNR/cp\\;#cRU"
    "^At22i;Z1E0E;^b9EY1kCB'@qD?$4.ScB)s-NHg>\"9-aL$ilLl_u?_;AcOF_M>s%DoD^$8NW:!u70%]7M#\\:jlMnNtj8BGgXT*,;"
    "XoA4t+TPsN2?GE/(BCc@+T]\"O>lXj(cN'd@8HA/XZN)!FaoG9<\"TY7s/-$Of-31dYT`CV_jo;4YXT'1=\\c=5]cN!V<jo;dhk5T2s"
    "A,dnVk5TN&-3(\"F0ELbE_#K;mV#H2M+TVNBU&U\\`Jc7b2ZiIE3XoC!R$ii$_WW8.\\nc,0[IfPQ2[f8)_.K<fV2uqD,rrCIHK`EY'"
    "cMp93dJa:LfDekN@fUHJ&clqN_uA0dRfC&#!rtIa4928[OT8\\egAh]`XoT%5D>b7N9)us2%f\\9aSc8loir<Nh!<6g7!W]t8cMqSY"
    "cMr%e'E=!j$NCP83rgl5)#s\"'fDd2uD#h<L>lf9PJH0<^]Di3<^]7[?(''0k*!\"=b#62^C\"osM[g&V3SB)oaHkPs*4If0*C0``-k"
    "+TD3;e,T1B?3'-dU]8gBIK1GiNWAVJ]`>59&-.:^nGgQ.^]&6RQN0GT+95jN=9\"om>lfWYfDb=@ZN$^#V>qY<_Z-e=k5W*n!<CFE"
    "56/Cq2ZFfu6NOh!irBDbh>[l_$il@gTE&g.3rtKDYQ2!.iVsJih>cjAbl?c(%fdsW'`d@q\\c:dko)J:\\!!\"AHnGi4^r;W\\p!<DKd"
    "iVrrZeGfpWp&?oMs8VEbm/PN6bl8O\\$iohtl2UPYq>VN:'*&[G/-$Fc!WWu9a8auqrr9\\3!<DEb\"TT29'*.P%mJm(`e,Sh8+TN/U"
    "li/(-$NE6fB)aOb<<5Demf.#'%fia3aT*Uf]DrB?Q2f,0M#\\b\"3WEOh<WDLe9`V^'gAh0Q!<MrqWrGfn$NR=0QiEWV]Di0;UAp)N"
    "jo1):$NN3ee,Litc2XdCL&`Iu#lZX[*W]CDOoTV(M#Xa[d/HoB8H?^01'6eAYlUs+#lr]Zo)JUeg&L(3$NM:Lp&E;:oD]4!$NM\"D"
    "(]^<1li6VW_uK`9rr;oriVs/`)ZUfWd/OIRg&KP$*rm)W)#t0I'*'0Uli6h]e,KpYp\\urJoDd\\I/-$IdqYq'+jSpY/b5^f-&chD#"
    "$NTeuf)Il5)up]R%05u!nc/Fbe,S#!,QR94+935Y#lsf$$ioku'*&@>i;XAhg&LI>_>ip&'*,uN\"ooYDYl>jH-33lAirAQKo)D)X"
    ".KBGK4TH/rl2T]A\"9A;u1B7CT_Z09.p&>a,o`#*q!W_B_mJl>K)$&Fknc(NJ)$&h!\"ooG>qZ$Elao<F_$39l$f`1=<nc/Oe%0-\\7"
    "li.\"drr;or&cht3&cfiLc2RbD\"T[-Rh#Gq)+ohoLkPs68rr;9`1&qsf\"9AH$!!\">G&HK`K\"9@fg%065(,67*1p\\u-3-ib[r1&sE:"
    ",leDTi;`WQ&ca*U#6;^B!!!'#lMh1kirAWMf)GgP0`VX_('#'L\"op+QrVnDK,QRH9kl1bcp\\tX%#ls#cn,FU4mf*Xp/-,VJ('\"gE"
    ",67K<mJlYT1&qR[j8Tts*<=pq`W%t!/H>hP#QXGq0EBDu_#Mm`$31/.#6587aSuSI+93&T+oh]Fd/P0fmJl_Vnc(<Drr39)l2U5P"
    "pAYp/'*.4q/H@C')$$`;lMnKrYQ#L@\"9A;uk5PSbhu<r^#ls/g-ij#A\"p!KZs8V`k$ig8-k5PhiaoC&omJeU8+948!'EI4oj8Ten"
    "#QPD9o`+pjg&K\\(n,EUm2ZO6d\"ougGj8U5%ZN'n'n,M_Rm/QYVmJl\\U\"995<*rsgjmJko?o`+[coD\\mmo)I8?p\\uK=qZ$?j)ZU`U"
    "hZ*!C+93A]p]'%KlMh1kkPqX`%fkMe#lr0Krr30&bQ%)3h>\\#d$NTr$jT\"cMV#T`[+93&T#6<`_+TV-6!!!!!jo<[,o)IkPnGaj9"
    "2?<@Ki;_L1h>\\Mr'*->X!!!r<S,beSfDp:!q#;64cMrS!&H4KddJkm#nGoNfJH'<`)?>BhkPm(5AcTCBq>\\/.i;aktU]2236id&_"
    "IfMq;ci=+IR/h7,;#ktCJcJCBCB#sfE<!6D_Z.%D:&qNu?iI8/+94>#ScAKbq>]FRk5Jum5la^])ui8*=TGo18-\"SJ$NJZV9E5(n"
    "CB'CqX8WA)nGi4^&HH/<QN,#*!<@!:%KKc8V#CMu6i[>iL]E51#65G<\"99MDM#as`2uj9cbPuheE<'&>hZ(Xro`)/qTE!sOF9'&T"
    "VZ.G3,l]S!mf2YQ0*\"uPd/WS7,QJAUIfR[m^]Em';ZM+Cqu>gY0`U_D\"99VFp]'mcNrOP.ZN*DnK)e[J\\,XDHSH+3?SH%%;rr*'%"
    "[f;WncMkla8cLaM\"ooVC1&r?p4odSBI/nEj#QV42WrM5]>6\"X'ec4Y0q#?<R8,p'u(B62kK)^Q*o)Ho5rVl<d#63ic8-%$;G6\"uL"
    "0`_.N49%kPDuY[o%05_nE;uL0:]M:34TOF?C]M6M_Z*[:d/Se!5lgf^!Wl[.NrO%tKE&@ZU&O<VX8`;&_uScqrW'>)F9%U+MuLHj"
    "VZ2SS*<AD*KE-T)A-!SLbQ%&1=T:Sdbl<e,TDqslEW@*ZO8^m7F8l@CDu^:E6NE&E9)g+:MuF(_l2WU<?2rUXY5bm/qZ+5-^]/$L"
    "YPq/pRf?^p1]T91\"Tf/7j8[F+DubmtjoOKA)Z^<Fir0Pj.fbV0g&KG!DuBS8X8\\OeK`<4p*!*VM.K\\Q/%fcV/U]9$JJ,Z>F>63CU"
    "$ijl<*<,C*@/_)FH3!^@B`JVC,QDZ]=T?D?MuSt?RK/fVZ2^s+\"TNrO.f`oV`;bbq(]^Q8>lQha(&p,kj8\\0?bl'[(WW6Q/:&j__"
    "#6;F:F8e3#^&N<WAcNbMec5.=XoBpPlN)hB;u_\"?MZ,X;@K.SQ[K-%#aT(r5^]0l)]`;F?)#p`>H2ma@>l]0N0`W0maSu/=U]A[>"
    "l2WI;OoI]H>Q@Fs:&r<6,QM-NW;l2`X8[hP>lG?::B/W>Zi0t*7fWboAcGI((]T!c5QA%h%fi7&#ls)f)ZV>f`;]i<&cr%4Q2ei&"
    "l2Q&0mf++(AcUlk:&q$hc2S[^3WLi63WFL-cN3D4=odO]\\c;'qk5QV*XT81rjo=]I\"9@`e`;bu!J,b]3I/kbt(]]Tra8ackMZ57-"
    "GlO*0XT)9$1]SBnm/Ht`bPuS^DZI9G\\Gp4AkPn!P%KP2^l2P#hI/nTnb5[\\*nGf*[bQ!t1rVq$?Y5e1o])S<\"H2p\\?bl8O\\;ZSuZ"
    "+TPaI!<;Wg.K>V263)H4J-(&t<<#Vl&-77ZErY/!>lSgE.01ap#liZY3!&@EkPbhj%fsNInc-f4%09'$U&LqgNWK1[@/g!$h#:+N"
    "\\,a,@5l?]CliE.Gli>H4&cb9!!!#Lh8,mE+mK%b9Rf@I.D$$[81B*(.blMV\\@fTd5RfDUNmJ[q'(]Xa?kPc(o?iY!DH3!\")2ZOcs"
    "*rtC%*rlcN$il(_h>Z[=jo;gib5GfM$NPbXT)U8?*rlKGU&V\"ioD]$pG5pP%3r`Xh`r?/BaT/OFqu.`=l2LtgDZHU6C];l`)Z[;H"
    "c2Z2k1B>r*1B'`Dn,Npu`rK*>)?@8HHiPc#_#G#I-NM!`h#I?QV>lk[f`$$n>Q>$0-3+\\YC&i5Q)$$rA1]X?Oec%*#[f<l;jo7XI"
    "EW=\\lrr2Be#ld'g@/iauK`L'2'`b'0h>i]<kl(be4o\\I\\jSh+=q>E;RN;qH.U&L\\aaoI7u=TJ*pjT*I&B`Ru0'ECW%mJk!&;?,bX"
    "7fVfTOoNc.q>_rDWrH#sIfD/&V>kuERK'5cC]S&FC&ekH-iYRpYQ(m-56+7T2?.at+obRBq>]XW1]:_`4osgFg](:S@/tZSZN#4M"
    "blB*k&-+fm`Vk/`lMma_+oh]E)$-W7'ERM!70%N5a8`=DB)gE\\P5eM_kQ)1o2ZZPN'*8(5[fA\\llMi@7TDoB$A,j^Nq>_rDHi?V;"
    "+ooa`2uV\\7Z2[Mu<W<s<B`R2nb5ZtkCAo\"LJGoQM`VslX\\,RrV[K-g;4p(]`rqsA.RfC>+If;)&ZN7B31]Q\\<oDnRaX8\\\"W&c_1r"
    "K`J+PMuHoZ$NAr`OoU.8*rs7[0EBf,aT#cL$i_RR$ib)DgAebbb5fW_$Nc(_X9&1s;u`<gD#sJ4-34k_-3#k)9E4AYL&N\"kVu*e$"
    "+9,7<.0#n?rrAYl\\,huuirI:)%KJirs8IcQB)hu6@/kiX#6Lt+K`:iK#6=Gu3rlhlB`2]H^&OZ(/cdO*&che-JH7q8@/pi8h>Rc]"
    "o)8dmr;JMP3W\\UHPm!BQKE!>\"'`iOZ>6<FVA,eao'`X^(iW\"$#q#232')VV.Xo>X)*rpWe)#uVrHia<LAH0CE561KZ/cXH(df=4`"
    ",6'k-0`bAURfA*@PlG=sOoS2U&HE+?]`G&3Oo^XJ_u?5,$3#AWErLI`<<'!'ScGVjf_PdUb5P`L8,G.JeH#FIr!2Ng=T-_N/I'u."
    "HiZe;56_W'>5j0S=S\\<cq$0+\\kPhmnL&o9ko)kZgMuOUt;Z461!;MTYK*))ZoD]%#ao\\L>B)]aL6NV*.Ws04<D#]h%DZ=AM[Jro#"
    "iW!s\"jo3I'nGc,]ZN'LpoDMJceGn_3;uiQkP5i8s,ldrGklA9n.0#5*.KHXO#QPeDIfN4DaT*%U;ZLS4>6/\"/JcGKE-NA,dGlJ<T"
    "e,[Mg=T55u49.YHLB$]A=TB*8F8s5ZC&mJu0E@@;[K',(lMp#H$ij6,f`1+6f`,=Y2ufTO5QFgb=T<mQH2jW?g&KS%\"oupKmf&CL"
    "f)H'W)$!\\:*WMZ12?4-c[/]dt*rnq6,li]\"d/Y<hkPr['$ih(DN;nY4@K5EgZ2ih_7K:F.UAlM=YQ&J?Z2^s+a8X9^K`H#lq>aFn"
    "!W``0jo<O(6NBUU3rk$8\\c7uqrr*r=SH\"QJB)nY+^Ae36k5VC[$38HQ;#n<1OoHC$8cM]g)ZPp\"1]WO8MZBXRGQ<!gp]#aC?iXm?"
    "G5k>;>6#ZC2ZVP2IfR:alMt,gO8hcOqu/MS9`GJ\"Q2]\\@7KDKK>Q5H?=9*+9?N;DP]`&HA<r`a10EA$MZN%lF+93bg>QJjE/-0A]"
    "_>hOR(BDe\\.fdNgYQ;'0k5Y8X2uqJ.WW0%!(]]$cMuZ?J0EH=r1B6kDWrD_l55uo.?i]Bgn,R\\4#QYG:%fe]jQ2eMtJ,P*'^]:J7"
    "rrB,\"e,Jn;])^=[JH'Hca8^Sf5QAq+62luI1'0Z=T`DV'O8gg3BE47qFTC:tir46&\\c:F_56'76rW@fQ_Z'uDOoB%p<s%Rb`rB$="
    "9E3H>+TVrM'`ltbhu1e#B)l3::AgL[;?6at0*8*Qq>Kg_6i`MQ(B81N\"9QC>9)if/>6\"<p1B@@QHiXc[B)l$6<WE^4[f=kWDZAAi"
    "df'^U>lY`CZN#FT#Qc[[;#m]u*<6cR7K45*3rVDGhu>>0AH/%s&ca$SM>nIo:&lL=?i]HkFo]5UH2qLVhYsAOEW;.\"+95sQ)?50d"
    "pA`eGD#d0.)?:u]<r\\0[_uI%B/cc\"Sb5^Q'_uC&D;uf&]3<1?*6iTOS>Q5rKc2eOX;#c7MD?$:0Q2iuIN;u9Fr;Z`q@/oEiNrCL."
    "WrFOJa8^hmh#Jl(MuT7Gqu;fZ+TS&4_Z*%)S,d:(rVf(_!rr`/mf1!%-31[YHN\"*Kf)L[//c\\ND2#nNqErL+Z63+=ll2S3l)#np^"
    "hZ(@j%fj0?HN+WYklGl)4ooU&70#FM!!$4&A,uH*f)UO)iVtP1#64#hE<\"Gg2#e'drr4\\Q!W[lQC]>@SZi;HT-3(4Lrr,[m])KhP"
    "'EIe*<<0r:dK\"=gGQ6\\'BE0@Yec5%;B`K@Y5lg*I_Z.1HO9(OFT)Y8ZhZ$%E%KJ<c\\GstU%KEd99EEuK&-/U,[fK/\"?i`+a4928Y"
    "Vu7b=2uqb5s8NN-UB6,K@K3h:8cYObFoT)R<WLMI^]-(i)?$W9\"TYe)DZ/Sr]Dq'p=9-hMVuYBJPlT#.K)SsQT)U&;0`[jHOTA5["
    "?2t*.rrB>&kl&R&&d#'8IK1&_huJl=/,r9C7K<nud/TI48H?7$V>h&+:]^Io#llFTWrHi7!W_E_ZMs%f5QHuI4T<b.s8N`44oagI"
    "9*\"S`iVnr=`Vr\"#df5=-4TF\"4@fPBdgAnbb6i`VS<W;ss=TH\\H]DcpO\"9I6WVZ,o]Dufq<X8Q'\"&H<[L\"9@!QGQ@F9c2Ylc.fe<'"
    "T)Z(rV>lJT4T>fghu@Kl;#h\")c2SsfEWC[k3<,-A-NJ&bPl@oe('#9Rh>\\`#h#BbC5l_>oQN/`>ci4sc9E1O^>6*%NCB0LteGkO."
    "Yl9@VG5jB!T`B?;ciC-HEr[!VAcM<#f)@<'M?&e=3WOI,)?:?KQN\"Z\"70-ZldfG%\"f`20UK`R#/9`WuKMu@Vq5QInc^]3s+W<1NJ"
    "?iHr&KE,cgRK6LiUAp/P\"ot\\%?iG6Krr5UiJGa]o&HNOG2unR2<<2[kQ3!TT+T>dMUAr14kl4HYPQ+,S[/X;0bQ.,1E<\"Gg=p!pi"
    "VuZGj/-%R-`W(,_h>fqC[/o4d#62C<<WJln[K,jt:&l.3Fo^k.8-%]MhZ;a:R/gFj^](G;UB!@T2uo$?)uuK/kQ%(OPQ#e+>5q4r"
    "#l^Ls2#mLR\"T\\c-bQ%bGB)Mf4])V4!$3(kCRfGhVAH._kli/O9MuP[9&-\"cmM#]O9pA[&NFT8lNQiYV7Z2Oh(/cPePNrM':$3Dm["
    "(AuDW^&\\*2RK3<d])jnko)R>?/-&`Q(]n[VOT>%S_>fl&`;Lk[>lT`^6N$]]-NK2,*WSM,\"9Fki3WWjlErI`m_Z00,;#ft`g&[38"
    "!<0h8R/hX5h>J2ljoJ`gXoQ]IRf@m;`V_7dJ,sHdD#`)cLAhV^_Z/`p'*6S]`VMFkl2R(MN;mbp)?]U2GlQ1j$N]8g'*>`DO8r&W"
    "/-&NJ+92!5a8X0XPPU7>-357iOoWu3\"TilKliM))Z2P^DbPlni'*3gh8-%uUF8]_Or;NVmci$34&HW7@dfA5'>Q5-99*)a)L'#Bt"
    "HiCJR'EM#6_\"pe&:AE09%fs$?AGZ!%)uhVrf_Up<!!')\"TEbK\"?2sBqY6:HqIK\"0`<s5`+;Z2dZQhfnEO9>R[H29&ohuD7,;Zrcs"
    "Q2m0Qr;'(hZMpI#7g#@gMuH'J.g@I&^AaAuMZ`n]=9B08MZ<_V]`1D\"FT;1:M>oR8YlMuI4TP'Q)?At#nc+7Amf2bUaT'6Z=oc;:"
    "p&?fJ8cL(:1&t>TkPs37$3(82HN&-gKE%_I7fY1Bs8Q.#DZC[UFT=`.PQ026Q2`lEJH1r78HAA_!!%NK!s!<?3<6AcWrL!:$31\\="
    "M?#F4V#MhC7fW)[63,4/_uI%B#Q[9mIK09G:]Q\"G-ih6dbl<n,\"9=J^HN:DPh#BS=49.kO*roIE>Q:/l\\GjJIW;l/_3WNOfnGgf7"
    "+om;s\"TWlL?3'<k!W[3?63(3idJlT6@K;Yn,ll^\"'`_86ec54?]DqI%o`+I]`;cP35ld;P9)t1U,QKIt.fYq:,lhKVrr9n9ZiEf\""
    "QN2I6jSs`1ci<e?-iaYU[Jq<KSc:MHGlW*i_Z(e[MuPm>Yl>[B.0-CJGlR.1g&D6VV>s$bg]'qJM?&2-\\,Z(\"iW\"B,!ru[.q#IZ!"
    "g&GU_#68iG_>eWX!WWc3qYqT:ec2NIC&gp,!!\"eT_Z8p#)#sX:9`X;Tj8TYj3rmt6E<+;aP5iH\"56.kd>Q5TA>Q@%j/HG_K)?<h<"
    "H2j32@K3e9h#Gt*TDpkNf`0.p`rAC+!rs>A0)rWcaT(9\",QJ#KG5nQAf)Io6V#N:PO8u!S5ldtc?N5QU3<68_a8ZSKb5^K%Mu\\t?"
    "63%Jq70$Nka8fEE*!\"OiHi;k$gAe>U*<7,\\9)cC%DZ8)bV#MkC+TG4;-NK#)PlMR\"OoY7WR/Th\\6NIbuBE,pMY5[hg#6AZA*!(*Z"
    "<rh1Yk5AH`FoYtOkPj-6>lG-3.K>)%dJhAje,\\b4pA_Z%'EHM[?N8g\\blF.2;ZDRReGn;&ao=^.>QH__kQ'oJ8cY%S$icRo8H1.?"
    "NrIu<K)emOH2s93Er^:\\C]FM:BE+G#0`[=:OT9.s]`5VD^&V46G6.U@huN'BU&Z\\C%faBH#QRBpV#[%cQN(@mVuOm=GlNd%huNcV"
    "TDuD#>lZ;R8cM'U,m!Q9#Q\\94MZ1EkKE0L%H3)Ip3<6;amJnO4@/kfYaT)/<WW5$ZQ2kb%?N62hnc!;&^Ao>TD?\"SSq#8kE*rs[f"
    "p]&M=Q2m`[\"9:sm2$15ebQ\"dF9`HgJ0`^)1:B;@7hZ#D3)Z^HLA,j1=C&hcE+oXM&('&[\\M#\\:k'*#lK!!1[NOSsq7<<&Kg`W2M."
    "8,ntVh>st_rVgX5RfK_p8-#^lKE%;=@/ko[;ub2EdJll?9`j>TW;Z\\pb5edHhZ(+e$j*^5L]2T\"8c\\\\fT)X9?2Z]9G:]F]#mK!%`"
    ")#oZuE<,\"tW;i\"\\&HSg16NAG4rr4/B'*.n/mf+F1r;Rr@)?B4*,lmZ=\"TTVE`W$&@q#AnE$32a[p]'%Kjo74=*!#g74TOgJh#@c_"
    ")?Ba9-3,.g3WS=Bo)Amorr3i9,QR`AlMhY#%0-k<%KHV3eGh6'qu>jZi;Xet!<DloqZ#g[rr3T23WKQg,lm-.*WT.>B`Q]b*W`qR"
    ",QIrI\"ostiW;k<GFoGhKhZ5h>GQ>2QIf;2(:]PtGh#M'gm/Kf[;Z.%)Rf8`SOT8Vce,kL+a8^)Y,lq<OdJa^X:'$+K\\,NW4Wr_kp"
    "n,@2'q#@]%GQ?e(i;o&ANre_MHNNa;6NBaW[/eq\\RK2.B*WRPf'*&:<p&Fac#QPP=!WWl6ec5[L%0-n=:B2O<q>\\qDmJdXr'EIY&"
    "qYpm&YQ+S$mJeF3n,F@-)?BF0o`+F\\*WYC'q#:d'%0-P3p\\tg*/H?^ic2RkG&-2>%m/ICmli6JS%05Ae,QJhb]`/fK$iiBi&HE:@"
    "rr;]lp&>-p'*-_cp]':R`;dgV\"p\"]'m/Qn]jT!I(f)H<^\"ouUAq#B^\\k5XfJk5QG%0`_%L#66db%KPhp!W_$Ur;Ri=oDdkNi;Wo["
    "pAa.P2ZWmXo)JOc63%r)\"op\"Nmf2t[q>]4Lir9Mh\"9A2rf)HQe$ih7Iec-Wi.KKDH2?;A/6NGR7nGam:)up9FoD]j3m/R+c&-2Y."
    "!!\"MLhZ)7.]`/TE+TNJ^nc'd5q#BOWjSo5\\li6;N(BEq(,601niW$sun,MhUp\\td)q>]^Z)$'C1%fcY2jSo_j7K=,&2uk0'\"T\\H\""
    "g].$J%KP,\\$NT>hn,Eq!\"opgeeGmVig&LsL(]`n%#QPtIkPkM^$327M'*-;WlMph_#QWi`/HGbLpAZ37r;RN4nc/Cah#Ac&*rsjk"
    "$NM:Ls8PRhn,G!?p&FO]j8U%uo`#p3r;R]9nc/1[rr:sW$ih=Kq>^6i,601ni;Y_9p&?6:+oinhe,KCJ$NLqBqZ\"M6f`)K_rr3o;"
    "lMp,K)ZUNO-NFq_h>\\f%\"p\"5oj8Tbm!!)?b)ZV/aaT!%V!WYIc*rl`M#lkJ9$ip&%*<>7%#6<re2$!RSpAY?tm/PN6rVmN2hZ\"Jo"
    "fDk4;('*.ic2YKW!!*'!$31qDiW&`R&cgegr;S&C-NG%b$NT\\rq#:U\"oD]-t-NNi>)uq5a!!!i9k5Qh0$NU5,#65)2#6<BU!!)]l"
    ")?9a;!s%un70#^UhuE*D'`]<U&HM\"oh#@ia(]XmC9E=J[#6=/k3rgQ,iW&QM.f]qW%fdCGq>U[\"qZ$El)up<G0ECYC$3:,+r;Ri="
    "kPsZD\"p\"As\\c9qS3WRP,J,_&\"3rp]/C&enIUB&C8`;e*^huB2Gbl=+2ec,[Nb5Z_eaoC2sjSt#9KE%)6[/WGmb5SUE8H=;Ali1St"
    "M#]mC:&n;pIK6VQ;uldpJ,l\\N49,ci'*.b,6i\\#'\"9:\"Qjo5ejZ2_oF7fXG-DZ=GO(');Q`W+os*rtL(JcALG)?32,*WWPHaoG?A"
    "\\c8?&dJpcWYl?idP5bL_\"9@K^2umpuU]1;o^&Qsh%02(^Q2b4lBE0.T9)o;!JcHGaC&fU]2ZVk<j8_7Ag&@K@mf;nXj8Z@`('%kE"
    "T`7F[IfSR0I/ghY0*%.7])OYgT)Y>\\.KB8E4TIA?mJg2fSGlpsr;R6,BE3/T2?,6.\\c5\"seGnJ-q#@8m\"TY(m3<7\\2ZN'1hXoAk2"
    "ZN$Wu$NQat$NN]t:B8W=oD]*s,6.rK?iVq_mf37c*<63B+TU<t('3b$BE/SD&cdghVZ?;f<<&Tir;X;,p&M/n;#b81h>a)H)usmW"
    "\"T\\,o%fi!tm/NOSB`O_'OT,ai*rs\"Sm/QST?3\"[>-32j$RK\"W6@K*D/'EI4o>5ooK!s6IAU&TfHSc?S,YQ$!NFTCM'(]ZDnp&Jq0"
    "JcGrSHi>Amd/SUqcMn%JSH\"oU;ucgrp&?*62#tDk-NLgZ-3(pacMsF8?iM5LAH+Fcec$Nf$ihp\\&cdI]q>W>PRfH%\\IK8(%o`$*8"
    ">lVkE?NAs^8H2`j\"TZ17[K\"YSNW;]Oli'!GmJi[V\\c*uW2#p/H<rd\"8dK//'k5_\"O#lgb$UAocEk5QY+9E:sj#lr-JQN=u(DunYm"
    "@/rFi2ur:E(BKa#k5]i.3<1r;M#ZoCiW&rXoDk*UY5_Q'TE%pjQN-FR.0(=fg&>@[W;e[SD#_ubhZ!WWnG_&>bQ&jf!!#:bY5nM#"
    "7/[,d\"p$CX[f<'%l2K`DJH0$W(B9KsS,YAH+oqT@i;U.am/K-IK`?;sZ2c6PRfGPMK)kNC3rl#T_uOcUDZPq#BE\"Y+oD`8\"GQ=66"
    "+oN\\ed/_\\rU&RpiBE(!lW;js>)$!G4p&;8tg&EQ&qu:g;LB'I;kl936quE;fTD_UeQiL\"aYQ$uj'*,'52?+Qp/H;7@8,nAE0E>5T"
    "r;WGi%KJfq)ZV_q])NHEr;ccp$31>3F91M'YQ.o-WW@>FrVk+B/,rEGQN-CQ(]\\4L*<75`JH(l7U&W[BD?%-Ja8^VhrW!*'@K-o<"
    "Mu_f80EI[C1B>,g/-%X/#lf\\\\:]Rd\")ZXIMdJlK5%0;Ig?N.V=CB1=5aoAmN<rgkPrr)0_*<<5B#QO5laoG6<+92ZIq>X(fp&?39"
    "p]'^^'*-tj)$&n#p]'+M*<?'<g]-X?f`)<Z$igD1#6<`_r;Ys[,lmiBrVmW5#QWobcMtl`/HG\\J,lf%fnc&jplMnX!fDkC@e,S>*"
    "Zi:X<1B?20#lk#,$ioMk_uKW6_Z0E2&c`FB#6<odbPrF[q#JP:nc7PHJH:]/J-+^0.K*lZ,6)9U8ceP__Z)^udf@kr?N6]\"qZ)r_"
    "TE'TF#lsf\"D#nbZK)g)oir1b663?BN62m5M2uq#!\"9!$9eH$NfIK-/DO8o\"T<WVaiZ2A\\D]Dnr4@fVnt/-2gPLAe%N0E?\\)Sc<I*"
    "gAVfdr;YgWg]&i*`W%\"[&HMM(%KI\">#6=>pir:S1mf2AJg]-jE%fd7CfDkXG+ops/!s&,r0`^eEY5e%l$31;2-3390hu<l\\p&>^+"
    "-ib[roDeC]0ECSA'`e+15l_`%q#Bscl2MS#qZ$-d!!\"/B&-1Jbs8V3\\[f6j<nc&Xj+TV'4$io2b3rmq5!<DBa!<D<_kl3gHjo6A%"
    "qZ$Bkn,Lr<3<1H-('*h'%fd:Ddf8n<cMuPs\"p\",lli53/ao;GCeGne5irA]O0E<-o%fiO-q>V`@\"9@Zce,Sb6&-1Ygkl2e+70\"t@"
    "oDe^f,QJea!WXADiVsDgo)B1\"fDkjM*WR;_r;RE1j8T\\ko)BC(!<<B*('+@61'$G9q>^?ls8VTg.KJ'\"kPslJ+TU*nrVtLL!<DNe"
    "qYp^!oD^HD&-*FFe,Sk93<6hor;ZZo$NS?L)$&[rn,EUmq>Ug&p\\t9po`#@#.f^%Zn,Edr(]Y`[q#B:P:&s\\](B=U=#65#0,QQ$f"
    "%fce6(]`+d('#<SXT&b1gA_`b)?AFioDe+U%fl(u*rr\\J!s$OE(]`.e4oc8sh#HpE('+11.0/*%$iobr49-6!i;`6Fp&>R'1B?kC"
    "n,F.'!WWc3%05\\np\\ufF%KPGe<WN!r(B>6O$NTJl/-%@(!WX8A\"TT29$38HQjo=cKZi;i^mf2>I+9:j0>l`7Om/Qq^l2U_^h#@Z\\"
    "0*!0r^AmU#df1!]#6;44/H@1!:&t:n%00E/(BE\\!q#:?pm/QPS#6=Q!huE0F!WZI*o`$0:eGnJ,e,T@Gec5OHk5Phi-NO,F#6=#g"
    "&c`+9`;^5GfDkLCaT)2<#lrER'EH,P'*-P^\"T\\AuqZ$3f$37mAaoCZ+o`*bI2#mp_kl2%ke,R_noDedhlMi\"-#lsSsq#:s,p&>[*"
    "'EG?:h#@BTq#:s,2uk$#q#<,M!<<-#)ZUZS%KQG,p]!/P)ZVVn&ch4sec5\"9iW&WO2ZP$%Sc?.u*rl]L&-*XKj8I=).0(=fmJd7g"
    "+oiV`*rqi2X8h;]M#X+J3WN:_lMn!dQN*0K&ca'TpA[ed)#t!D6NDT93<1$!=TAa.6ia%_f)LI)d/PZt\"99eLPlLgb/H@R,rVmi:"
    "6NG.+%fl2#hu?%C&HL)U/HA0=dJk`tmJf`X-ie#_nc-*\"2?,')8-%fPT)_jkO8i#Vdf7nu#lnW=ao<.X#QQ@T4oi\"jao2tSqYpg$"
    "491oOYQ4P\"C]LX<'*+I#%0$>.2?9iYd/Qi@])T>@A,uT.s8G\"YL]8Ou/c_RGb5^E\"\"ofPBc2XpGg]4PX/ce'6m/Qn]bl9X&%0-G0"
    ":]ULr%KGtu$iobrHiQA2hYo2/cMuu*N;sFge,Opu3WS%:rr7rW$3.sDfDcci@K;Sk%fkemkl49Ts8S8^BE7Z(2ZPc9mf-l!i;fAJ"
    ")ugfV/H-Le<rZ_12ZW[S,QJGWOoG.Uf)ND`3W[(sZiDNS3<,BG.KC[n,QM6QPlTG;cMrLsJcNC^hZ3'DSc6;&!<A#Xl2LqfU]<UZ"
    "3WK]k%KK]4jo:qPA,t`k7K?Tk,QLsHNW2NIYQ&SA2#pe[ci;u(^]:G9j8W*ZSc@^L;ZBhu3rkrSa8`OH63$ucW;j@,\\,X;HeGi\\O"
    "%02[m`;Z5*0`F$3>6@4l4o\\7W7f_KIDZ?g<bl;8Rm/A^=_#T/hAc?]NaoQbf3<1`3<rS0[7KESkL]<).`W1&Wk5\\!Pmf0fq+ofmg"
    "2ZF!^!<4MLd/\\.cRfG;F'*/18K`B[(cN\"g_;#oPS;?*Zq(]Zo&1'\"9QjT*g1/cZ[e[f:(AW;o<chu@*bZMt(/YPrA=560dE_>Z_#"
    "pAa1Q70$9dRK#5Hr;Ug<KE%hL+TI2se,AP3IK0-C9)k4XK)j-q8H=kP)ZZ!#li4ZugAbFX1B<+.S,Wlt_Z.LR?iCc?:B4JshuNNO"
    "rr::Dc2LcEqYt%*%0;t!O9*c.:B)75<WEa4qYt%)?3$u,(&oc`kPo;t_#Wa\",Q;!K\"9<-88,k^Onc(->T)VUen,M\\Q\\c36BX8bBb"
    "$32aZdK%r\"SH-q7/H@g3qZ\"&)[/a#&Sc@OF=oSp3=oa9V;#eT92?5W7QiJK6DuX;HIK*FL<rh(V-NWB1jSq%9(B?o)M#Xj^DugmW"
    "H3!I92uhA-e,T4BI/sEMD#d60<rd:@ci9+.rW$d6TE$/9hu<'D;?7F3FT4,sdf1$^_Z6)(4o`P&lM_S\"!!!0&#lrWU4TSgg5QO7P"
    "rW%rX!rgFD&-5&qh>gp`o`.G\\+TJ/8*s.Z,56,!jQiHdZ/H?\"U(]Yi^&-2J)q>\\V;jT\"?A/-$\"WiW%+$lMiR=+op-m#lkV=mf+('"
    "pAa(N#lk83i;`?Ijo5klo)IVIci=%FZMu'Js8UFF$NLJ5)up<Gc2[bBqZ#FPo)B*u%KP)[)?@/E!WWQ-e,NPN&HE+;1B?,.*WYd2"
    "ec4e3(B:!,_>XQ;b5XC\"Er^%Xo_oL'fDpF%f`/,S;ZHn\"I/o`9AcQrRG5m?us8RQK/,t2#KE7J@T)^/:b5W@\\q>XUt9E+beI/i+)"
    "jT*d1rr3*$3<+=*\\,[BGB)dkj<rXlSOT3o2=TH>>49&^fnc'+\"M?#@2$38c[<<4NI$NLe>0`WEuli/./5l^uebPrCZcMn^]rr;Ti"
    "h#A;n%fd\"<h#GIqq>^9jqu?WpdJjj[i;X/b-3+YYkPkbe[/U7/mJleXiVu%@eGnS/+93bh*WX%Vh>[l`0EAlfqu>jZYQ*AW5QD8o"
    "!rrl4kl2n.rr3T22?;P4+TUC!#lm-hmJd[spAY0o3<0?cli.\"do)HE'nG`Ukqu?Bio`$HBc2S[^\"9AE#'*-S_q>Uj'%0/?f%fcS0"
    "!!(1A'`\\:84oiV&eGgco]DpL_%06#\"df1s#&-)t9)$'4,*WYg3s8Vrq$NT>hp&>F#YQ*5S)#tcZjo5Mb!s&)q*rlZK#66.Pf`)?["
    ")ZU!@#65P?%KQA*+TVB=j8W3]nc(BF$ih(D$NSBMa8ZqU+TO\\+[K#ds.0'q[fDkjMhZ*TTp]'LXe,LZnpAY*m(]X[='*/\"2\"98r4"
    "oDegijT##Thu<o]-ibXq/HG#7$NMRT#QX>no`+gg56(uilMma]\"p\"5o/c[[-#QP#.+TUp0kl3.5'`c__-3+GSgAf_'o`#'p[K$7+"
    ")?:ENrVu!Z#ls>ls8U^N-3,7j*ru<?(')qc%058b_>c@mo)BO,h#AGr!<=8C,65sflMidCn,MVOc2T0loDe4X&HMM(\"T\\H\"rr3W3"
    "oDdYHg]-74huCas#6=8nqZ$BkgA_9U\"oobG*WXpo%KPAc#65&1q>^$ccMnd_.0(^qo`\"pl!WXMH*WZ0=]Di3<s8VWh)$'1+*ru'8"
    "lMpDS)$'@0qYrq`g]%rf,lfk(q#B=Q('*(g*<=7^qYpTsm/R%a%fkJd1]Yu(ci;8ik5YJ]+TO+p#65J=kPt5T+9;09fDj>\")$&k\""
    "%055a'EHAWhZ)j?l2M=q!!)*[!!\"/B-3+DR)ZW;,oDdSF\"98W+p&F@X-iio>o`#C$qu>USrVm'%h>\\&e+op?skPlP&#QR3l\"9@9X"
    "qYqE5mJej?[/U^<oD]*s\"TU+SRfIp<49,Td/-+f3QN&]@h>Y\"c!rskP!rt@]_#A<RY5apin,JsZeGoFHrr;NgW;oNi/HD\"7560F;"
    "?3(!)^&Uq/ZiE2gci;VsjSt&9b5^/pPlD3nXoFUb$33Bm>lW.M9E0_G]`0G]6i[o$2ZF9fZN!>o=T@@[EWC+[q#<GVF8l^Mrr;Bc"
    "c2^<6,l^12!W_lmT`=Q_&HBQH\\,Ymrq>Zf\\8,qHH&HL/W3WE.['`T6T0ECqK#69\\^PlCsgbQ\"47rr9>)6icBLh#HO9l2N@9XT&M*"
    "Q2dWZ.K4Smf)N,W_#M@Qq>Z<O,6-'j/c\\WI`;h+_NW<>aZN#OUErabj'`^`'+TFG%?2kQ<)$#g!S,gt;XT(cj3<1`4Y5e(m9E9>="
    "S,Wru+9-WeIfCSl#lqR:lMlG8_Z->07f^g5#66@V:]CIr<WFoTGQ=<8joER)*rs.WL]?$-3rb-=`W(ns_Z%=MM?*>K6i^j\"li0-K"
    "(BBNr<W;Riq#9a[0`f#fC&iGY!W[9@4oplHoDkQa!<A)X-NLUS+oosh!s5D#[f<o=ec/#;'*+L%oD`1uG6\"K>ZiD*GI/i(&hYtt("
    "OoM0U5laFTB)kU*U&_@s_Z'Q6#lb86rVbLPH3%.IO8l]gUAo$/\\Gn\\mhuKMN,liDo#lh^?fDs(nkQ3aCYlEGVI0'<F\\,h]j\"o^@W"
    "c2XL;,lne\\3rWajYln/0n,IP4V#P]@4T_5TIfU_mNrQrp:AnQ!^As`%OSp(!Y5YR&f`&;[('<b\"9`T;9aSm[gMu]mY?iD,J;ZMLP"
    "DuY7c[K'>+GlGV\\('4F7U&iaC*WIblhu;O5WW3_5U]A:48H;lnci87jY5jO^V#THSU];hDlMnd%s8L(=[K\"nZT`,B\"1BG5iM>pc["
    "0*#8Xr;Il>6N9(H<rh[hG6%.4>5p>Yo)IhP,l_ETc2Q)iO8s5!NrW>_%0/Hjli%\"d-3=#D/HIO*-3.QVFT4B$\\GqEc1B71N_>gV;"
    "\"TKMCYl7Q$!!\"eTblXR<VZ/=L[/d`:Zi<2gdJc0-M#Ys(@/p*'GlZ4kcMgT>gAjG<KE&I\\SGpb5+97i1?3!\"dScI4>\\,V6a4o]g,"
    ")ZH*(^At_CirElp3<0Tj;?,VT.fZ4CRK.g=WW8LfJH&LHL]:]\\+99C\\kl8s/nc0C)*<*YNB`@T&_Z2n$0E?h,1]Rg]hYeGp)$'U7"
    "a8`aMa8ZqUPlDg)KE$]+hZ$=NL]:rdYQ#=:P6%6U:]H@Q.fdorW;qAJ/c]A]rr,%Y/HF6!%KU)?mK)>H)?0@0U]%4m`;[=KRfL,\""
    "'*,K?+9:^,(]_)G#ll7O!s%6Y!rrc1kPt/R#QW<Qjo=3;)Z\\=d,65pe'*.(m-ii`9!!)rs!rt^hn,N7a#QXSupAa\"L(]XX<$32(H"
    "iVsGh,67B9g]-.1ir9&[+9:I%df91D*!#j8k5YG\\df3YS$NM7K\"9@!Prr4GJs8VTg>6\"!g`W-\\S\\H$FFLB'.2-2t7O7K=G0q#LBo"
    "T)aTF_Z7j[f`2`e$2oqd%KHV0V#G*0mJ[+c=T@dh?3#f^o)H#q;?*Wr.KM($G6'K\"@KC3DG6&uj[JtFK:B/31Ac>s8ao=d/[/LL8"
    "D#[i@a8jfl.K?CIGldpD,l_KV+93Vd3WSmRh#A;nqu?<g+oi\\bf)O_/!<DKd*<7\\lfDccir;RZ8rr9&!li.1i+opO#'`_>9*WQ3@"
    "%0.^TfDcWep]('hg]%NZ,6/P\\.0'AK_>jH5mJf*F\"99,9hZ\"8ic2Y`^$NTu%fDd2ujo=uQ$NLG4+93,Vk5QG%&HE%9pA`nIs8Nf6"
    "hZ)sB!!)Ngjo>/Vr;Qct-NMQoiW%U2$ig>/\"T[3T2#oZ;ci<2.&ch.q!W_E`_Z09.mJiRRnGhJIh>d-I\"TSW)#lkS<oD]4!j8TDc"
    "p\\tEtdJrn>h>]82#QP54jT\"]Kp\\t9po`++S$31S:'EHke-3+#G'`]Q\\jSoVgo)B*u+opm-oDe:Z1B?_?hZ)m@li6JSg]%]_cMo'g"
    "!s%9Zir9Mhk5PbgkPt8U%KJ$[kl2\\('*&%5jo>>[p]'@T\"oo&34TGN`5l_;nqu>:J[/V3J#lkV=-NNB1o)B4#i;_p=/cZsn1]Xl^"
    "('$`&!rr]/qu?$_q#:R!jo5Veli6SVrVlp!n,EXn*!\"Cd%fe<af`)Qa\"T[fe*ru<?p&>0qoDdGB3rfflp\\uT@,6//Qhu=Vq/cZml"
    "(]Yi^)#t3J\"9@ul(BDAQ)ZUQP7fWnskl:8S\"p!Z_&ch:u&ca<[\"oonK-NNl?+9:O''`dn+b5_D>,QJhbqu>7Irr3r<q>VE70*'K$"
    "\"T\\T&g],+ip&F1Ss8NN.63-<N#6<*Ms8V-ZkPrR%g&D?Y)#u)cmf3%]nGgQ/'*.Y(o`\"mk6i]\"C'*&@>l2Lne_Z'c>/c];[*WQ0?"
    "*WQ0?*<>O-iVt8*1B?M90`^D:&HFWfkl9H<li6SVp]'ga0*'r1,QLpHj8[@'\"T\\;s\"9A8tq>UKr%05Ym+92HCe,T(?\"98Q)kPlM%"
    "!!!9)&chM&/HGAA!WXSJdf97F*ru6=oDc`.-3+h^+TO.q'*-Ya%06>+rVm?-*<6NKo`\"mkqYpd#j8TYj!W_E`$ihIOpAZ*4m/IFn"
    "mf1Q3gAgaDm/QDOq>V'-i;X_r#QW$I\"on])c2[M;n,G?I&--,=,QK\\%$38ZW$39>jbQ%&2f`/M^a8bH)`W&a7hu<l\\$igA0/-#bP"
    "&HE(:o)B*u%fh^koD]X-fDj(ppAa^`'`]?Vn,NCemf28G'EI\"imJl#B)?Bg;c2T?q!<CIG!rs&9*ru-:ao<:[li6MTp\\ts.qu7i?"
    "p&?!3$39>j2ujs!\"p\"W%#lrQVn,N@d\"9?OCp\\u04o`*\\G&-1bj*!#[3!s%9Zjo6P*ci4\"G\"oo27p\\tEt!!(LJ0E;@Y+ojJ#/ca8u"
    "rVmo=%KPYk&HEIE'EHP\\mf*Ci('\"mG.008F$39AkcMmqGo)Bs83rnXI*<6fSmJkK3#QPP=,60_()?B4*])Vd0-ih6dmf+I2li6PU"
    "*rtg1rVt^R#6<odm/IFnkl7R\\\"op\"Nr;QfurVn2Ejo=QE*<7>bm/Ib\"-3,\"c/HGDB*!#4&h>\\>m3rfZhdJj@MZ2ZEVm/Qk\\nc&Xj"
    "kPl.pnc.\\M$NL\\;$3:)*'`cndoD]g2rr4ML+op9q.f]hTo`$fLnc'U0-iiN3('*Ot)#sd>r;Qj!o)J7[%KQ/$eGo1@#QWi`p&>@!"
    "/HGYI&c`LD+9:I%\"ooVCoD]*s2ZR7d&cht3-33K63<1W2)Z]\"\"mJki=&-1&V$NM1I#6;jF-NG%bi;Yk=('#6Q`;f!\"]`.s3#QPtI"
    "n,MqXpAY^)s8P1]!<<]3&caQbjSoYh*WZ*;'`d@qq>Us*'EIe*(BF(,+oi>X!rs&9#64l,rr;Zk7fXS1&c`OE%fch7#lsJps8No9"
    "%fl>'$31A4!s%]f,67<7mf,6Hd/WM5mJdUqp\\u97.KBhVqYq`>pAa=U!W`,t%KP_m(BE7jo`$cK%KPkq&HF]hoD]4!%KQ&!hu=)b"
    "$3:#(('+11g],4l\"998=g&LUB'*-tj%fk/[*rlKFirA6B%06;*#lk,/s8OnUh#A)h!<=8Ch#I0L%fce6)uq8bhZ!QUp]'CU+92NE"
    "9`QmJo`+.TlMo00s8P\"X%06>+!rrE'/-,;Aqu6m$)?:ZUqu?Nmm/Q2InG`jr#lr?P+oi5U&-+6]$NO!'m/I1g('#<S!rrQ+^]4*/"
    "g]%T\\%fl,!n,N@dbQ%G=n,ECg\"9@Wbk5Pkjq#C'fmf2,C$NLS8nc-`2aT(?$\"ooM@!<>\"X/-$(Y'*&%5mJm\"^'`d7n&che.('*q*"
    "jo=ZH0E<?ul2MCsY5].8,lekaqu7!'pAY3p561<TmJeR7qu79/nGc,]!W_0Y+op-m.KJi8/ca`--NF2Jq>]d\\g&DE[-NNK4rr;<a"
    "'`d4moDdhM(B?`$qZ$9hq#Bd^!s&<\"irA]O]Dqa-2?4s%f)IH)cN!;3mf1Q3<rh[g1][IRn,N.^rVuir]`0D\\!W_ZglMp_\\*!\"1^"
    "+oq672ZWLM!<CCE#lk;4q#<GV\"oupJn,Lo;2ZO$^b5W=Zrr:XN&-*pTdf0mZ(BF..f)Ot6&chb-p]'jbdf1iu,lmE6%KIRNeGmYj"
    "!WXbOlMi43\"p!Z_q#B7Oao;hN/HG;?rr9q:!W`6\"!WY[i0E<p0%fl2#h>d?O&HL8ZdJr/)oDd2;,QRfClMo<46NA,,'*&[Gjo5D_"
    "$NTVp`;f?,mJdCk!WW?'#QQOY\"T[T_qu>\"BcMn:QL]>p)mJd:hq#Bpb#6=8n(BDSWir:_5h>d?O.f]kUrVm0(\"opphq>V93)$&@i"
    "!W_Kbg]&u.*ru'8.0/u>!!!H.!<>Rh)#sd>'*&jL$38`Y!<Dlo'`c>T6i[Mnk5RFAnGiFd)$'@0'*.n/%0-M2\"T[0S!<=SL3rfoo"
    "\"T[9V)#t3J-3+>P3ro'U*rts5!!!!!70)cU^]401pAaO[pAY^)!rs):h>bk%#QQ1OrVu3`mf*RneGgTj%fcq:$NL5.kl1V_&HFE`"
    "&ch7tr;SYTiW&lVir:5'492D]'EAmK3WRq7mf37cq#C*gmJd[s*<=Fc#lkP;!<<0$p&F[amf,!A*WXmn+TUC!'EIM\"/HE'UqYr,I"
    "`W,`5\"9;m2'`d\\%n,E@fq>Ud%#6=Muhu<]W#lk/0,le/Mqu7<0lMoQ;1]S$d('++/!s&/s(BEe$ec4>&$ip#$&HEXJ$39_u\"p\"2n"
    "ci;,e!s&2t!!\"/BhZ(e!ir@m8\"p!HY$NN<i%KHJ/c2Sdarr;cnc2SX]jT\"KE'EAI?kPlA!iW&HJ,lmc@rr3'##ls/grVuWl2uqG-"
    "df1Qm!WYIcj8WHd,6/2R%KHn;!<=JI!W_9\\-iiB/(]a%)(BEe$#QP,1#lkY>'*.V'!<<o9h>d6LlMhq+3<0?c%flA(\"T[ujp\\uE;"
    "$395gf)O%q^&Q4So)Hr6dJjaXnc'4%%0.\"@li5$*494aJ2?5*)!W_<]o)IqR)Z\\Ojm/R+c\"99JC&-1tp('\"C9%fcV1*WZ6?s8U:B"
    "pAZK?hu<]W*<8,#!<<o9!WZ7$+9;-8q>[Ssc2SLYnc/7]!rr`0\"99;>a8Z5Ali0$H!<<f6%0-e:oD^KE%fch7p]&/2eGmen1B?M9"
    "rVtpX!rrN*-iaGO)#u#akPt;VcN!D6'`e%/#lk;4C]Ni%m/I%ck5PM`%fdsWgAg45*WY1!,6/Y_bQ$H!(B=F8rr3E-eGo=D%fl(u"
    "kl1kf.feu:&cg\\drVtXPk5Y>Y$NTbtq#;H:q>^Kp'`\\XB!rs;@!s%6YnGa=*m/I:jkPkS`\"99\\I$NL5.'*-\\b*ru3<o`*;<jo=HB"
    "_uJ$^o`#L'li6\\YgA`T%df0RQ%0.dVhuD%&'EB$O9*\"5V$31\\=l2Ltgs8VKdk5XWE%0-_8+TV38g]%fbq#AD7'EJ\"0\"98K'df2?."
    "hu=;h'EAdH)?:EN!<DrqhZ!QUrr;Wj\"T[ujdJrh<jSono\"ooJ?q>VlDj8]&WnGi1]&-*.>kl9rJli560bPqnL\"98N(#66+Ojo7\"7"
    "jT\"<@&HFTeg&D-S$ioPlnc'$uo)JLb3rf?_`r@.],QRW>jSpG)$NT#_h#@NX\"onW'494[H!<CpTr;ZEh`;`:,2?<[T&ch>!nc'4%"
    ">lYE9eGnJ,'EH8T^&J]F!WX8A)Z]1'o)Adlo`$0:nGg`4rr2rue,Sq;hZ)=0pAZ37'EB`c#6=c'jSpq7qZ#j\\kPr<snGgZ2m/L#b"
    "o`+.Th#A&gq#<SZkl:JYirA?Eli46ikPktk'EB*QkPtS^o`#=\"#65M>&caun\"TTD?j8[[0li0?Q!!!`6g]%6R-3,:k%058b%0-b9"
    "*<7Ac*<63Brr;6_!s%B].0'>JhuCIk,6734oD\\mm`;^>JrVu0__Z0*)*rl9@j8T2]h#I0Lo`#[,#QX]##lk21jSp\\0h>cU:mJd[s"
    "_>aN9#lk;4-NNi>h#HsFnc&jpj8TnqrVtaS$NU)(%05,^q#Bj`hZ!ua'`^f*pAZWC'`]cb)Z]X4k5QV*aT!gl561W]l2U#J\"op\"N"
    "f)PRG*!#.$hZ*WU)ZVSm(]Y!Fh>[f^huDR5q>Um(&ch:uo`\"pl'*.D!s8Ni7n,E@f.KC+^2uk'$+TO.q!!\"#>/HFN)#QW6O^]3[#"
    "+TVK@!<Bh5&c`^Jir:2&$NL>1-NFMS%KOHI'EIn-rVst=!WYRfqZ\"e>o)B!r)ZU$A0*(\\F[/U.,2urXO!s&#olMi+0%fk_kdJpcW"
    "kl966mf34b&chk0'EICtrr4kVdf88*\"99qPr;R6,%fk8^qYq--('#<Squ>.Fmf+O48c[oO-NNZ9li.h&&ca*U$39c!rVnJM'*/%3"
    "jT\"rRoD^<@!rr]/.KCRk$NS6I#QWTY&HF'Vir@[2%KPnr)?At#)uq/_*rliP0EC)3)$&h!hZ!uabl8jen,Li9o)Bd3!<<B*$NLb="
    "(B=aAkPt)P!<>4^\"T\\)m.f^=b!WXJG)Z\\Oj(BECnh#C=R)upcTo)J+WpAY6qdJqVo1'#]$nGiLf%flS.1]YJo_#G)Kkl:#L,lePX"
    "cN!kC#66%M3WT'Wp]'(Lec-Qg1B8Qu!<D<_-3+SW%0/$]'`]lel2TfDs8O8Crr4PM2?;,(.0'VR#lsJp!!)orc2SR[k5X`Hmf1u?"
    "mJl&C('\"L<%fl\"s/-$4]o)C<B\"ooSB$igY8p\\tX%`r?#=o)B[01B>r)gAgO>!<=eR&-1/YmJf?Ms8NW1*WQcP)?:cXoD]!p\"p!rg"
    ",lkLU$ip;,/cb>>hZ\"/f#lsl&i;``Tbl7nJir9hqo`#0sp]'4Pq#Bg_.f`*?kl1qh%06/&'`\\UA\"T\\Q%!<DNeh#@KWq#;T>-3+n`"
    "_#FE8bl8shqYq!)mJf9Kp&?TD!WXqTpAa[_\"9@fg1]Rm`r;YjXfDc9[mf2)B6NI#`bl8\"M*ru'80*\"'6\"992;!<CdP.KD=+\"T\\E!"
    "qu>IO;ZQOkp\\uQ?iW&!='*'cf-iif;(BFF6\"ouL>f)Ot6rVmN2p]'1Os8NZ2ci5-ga8ZDFrVtaSi;`-C.KJ]4*<69D'EIM\")$&Il"
    ".fdTh%0.aU,QQp*(B?Dp.KJ*#'EAXD_uI.E&c`1;#6=f(b5\\^GaT']g,6/AW&HM;\"nc'7&(BEb#$in]TkPs*4%fkhn%KJfqhu=r%"
    "9*\"J]!!!o;j8Tho!rr?%%fl/\"ao<=\\g&M$Np\\t^'dJs4G(]YBQ#6<BUqu6j#*<<nTh#HdAirA$<nGb?Gi;`iWkl9cE*rlcNnc/Ug"
    "%KO6CrVuKhqu7$()Z]m;'`\\O?nc.AD\"p!Z_jo=]I%fd%=/H>hPh#@QY%0/$]+9;B?rVu0_)$'[9)Z]+%+93qm)uq/_li7\"bi;_s>"
    "!<=MJ&-+!V3rgQ,p&@qjq#B4NmJko?!rsPG0ECA;'EAXDp&>C\"o)IMFo`$9=q#Bscq#<>S63&Y=!!)]lr;Z6co)BI*lMhb&&HL8Z"
    "nc.VKf)GsT#6<W\\#ll.L>6*:T('$#g]`/]H*ru?@)Z\\jspAb!hqu?9f\"onc+(]a.,-NM]s%fd\"<q#:Nu.KJ0%jo=ZHp](*i)upEJ"
    "kPsWCqYqN8hZ*BN$ihXTjo5\\grVt:F`W$GKrVmc9df8t>#lkA6\"T[uj%KI:F('*.i#QWHU)#t$Ejo6%q2ujNj(]__Y4oc`++TVB="
    "lMoW=bl?f))$%_W!!'h7bPr\"O;ZQOk$39;i'EAUC'*-8V)upKLm/I=k8c\\D]e,SV2q>VB6p&G$krVuEff)I?&l2T`BlMp_\\!!\")@"
    "h#AAp=TDG%L&^Q?P5eGZMZ9RRC]M'G?iU6/e,Pa6@fU'?L]JCmT)OiOFoSfJ>5nF#p]&55?iX7-_uO3D)ul-(2uj?edJd5Kq>`DQ"
    "[/XY:6ikO4NW0Ig])Va/YlEnd!rtmm?NBZt@fJ:b&cem0GlU&/Rf=N2&-+urh#HjC[K'k>p&9%41'%7O!rlO+,lg41,QPLY/-'Pf"
    "L&bcajoGAZNW.N/VuR)'=8ttp1B:/LIfN^R?i\\.E*WI8`q>^6hM>p9N\\c@fl_#LtGmf?bqY5^*Sf)P4=\"osAWIK7+_]`;489`]nH"
    "nc7&9?iW^teGf[P9E-LB&-*LHJH28An,4O4QiM(*6iSnA%KPkqh>]G7^AnWAYQ,R@h#L1LrVfOk!<?:'8,mf6rr:UM=THkMG5iif"
    "3WBKg\\c;!pN;s(]ciDc\"])R9\\_Z0l@o`&t5UAocFhu<u_49,ZgY5bF#XT8_-!W[HE8H:XKT)\\6Y('#0Oi;`6F$ijH1C]LC5lMs$H"
    "%KDms[f7-D49/^fhZ)\"'RfAfU)#sd>;ua]6BE-'Q5lWA8\\c5J,!<<Z2li$JU.fXqtiVkh:kl2(lJc?#WKE'p1cMr.hK`LZC7fX,%"
    "q#2!,hZ#P8I/s9HM#]F5C]DTX4of[)h>UFTJ,s$X9)gXHA,kcl!Wh-WA,qGcP5l0pCB(mF!<CRI70%uAU&LDYdJoC0/c\\HCe,KCJ"
    "j8ZFc?iN(d=TBrPb5QM`GlDR[JcLW-<W7.@>lV551]LYYqYi;N4Ta16ZN3;jRfAHKF9\"/tYlN\\](BL-.:&d*O&HHYIDu]A-I/hOn"
    "\\c5M+ec0Le2ZKiY1B/KsY5T^IAH+Oe^]4$.jo7pQ=TG#mXoO%Pp&=^c'EN7S)uiJ1X8`n8rr:LJk5a]E1&n`_('(iDb5YfKAc[5X"
    "0*!s3P5pF>QiFl$(][G6\"9<rOs8V3]+p%97j8ZdlU&`+2r;U(&i;XJkJcOR*#QU:m49-/tg]$X@^&Oo.^&QI[!W\\Yg!!'h9M>rJ6"
    "qYs:j1'*73gAVri4olW'S,`3_)urJ/U]>]@)ZU<He,L3aj8X-!L&^66:B<Z[-iaVTfDnhMLB#R!XT)E'qu>@L2uj0`huD.*ZN'Ut"
    "lMl_@)Z[>H#QV.1)Z[VP3<9!W6NC3g'`UDubQ#$N2ZUVm!<9;'IK-_S_Z6P4g](LYb5T$Qmf2AJ2ZHMPbPt9:%05eqM?)T7CAp0l"
    "nc'$u\\,VEeH2o]#:&l1463)60.0(Lk<rf9#Yl?$MpA_]'LAsF<G5i9Wg]3oGV>ou`Z2h93MuTs\\q#I]\"$36k$2ZNOOM#Uf]])WlP"
    "k5H1u])LaiV>oo\\iW4f6'E1r2kPqX`cMr.h;?-:hQN/W<4TEY*h#D6l\"97K`iW$OiAcIekGQ?n*D#[]>+94G%fDe2;1&u%gDudKL"
    "ci8%dU]/pG_uI(C<<\"EKmJ`OSfDj%o<WF3@+92*8jo?+q+TO+pHiWj>IK-\\S7fQNiV#PuFfDt%5)?1<K8H9q7=TI@Z$3*3i6ie,)"
    "IfJ(#K)^o4FoW6W9)sD?q#@`$Hi=ZY8HH[.f)VHC9E<!1B`N&OcMsX=nc7JGOoPXcPlH@9`rICc8H<W.n,GQN/HGJD[JpR6+92NE"
    "li12h@0#m!F8p%V>Q8L>XT.Sch#7Q[b5dY'V#Qe\\!rtOc<<*7(4T@&5P5nAYir4-%:&mre>6+!h?N6MpV#O!daSu5?&-![NoD_\\g"
    "3WQelf`*#n@fV>b!s)-sI/qds=8mFE49$l3NW=Y1\"9A&n^]3$f$36%cD>u-eU&P5qrr;Qhkl0uLG5tMAUB%b&^]3!dlMsQWGQC&/"
    "FT0&T4TK@\">lQJVjo<g18H@*:2ugMhcN!tG;ub)BD?+PR_Z.OSXSsFE-NL7K4TMJ[)ZTU4;ZT_q(BUoBD#g()j8[a2$NV\"Cp&C<X"
    "I/XQU8,jJ-\\cC[hY5d\\b*rt'q@fVJgFT52;nGq&<)$$oAjo/Qc7f_HHWrJ.\\-N?sDjT\"uSErR<`:'\"&ho)CEErr8kqSc8lo_Yp#)"
    "$ip&$fDjJ%U]1u-*s!,Xe,L6b[JqWT_>jT:p\\uT@rr<u<d/V#`YlLKu\\,a,@=9$VHL&YZ_h#DNtPlK>7o)=(;1]S'e70,LL]Di-:"
    "e,V*$VuK!]9)oe.-NWN42Z?\\V[/^I3&HB3=4oc)oi;`TP;uScW6iRJnFT9Ye!WbgjPQ9>9S,Wos.fcmV)?An!D>ppBbl?/lqZ)ZV"
    "jSr0Y-ia;JnGd2&ao=*r\"97-VHiSg!D?-+*T)[pP-NIcZ:&mZ^f)Ud0T)fB$\"TY4q^&P,3NrR-!A,t*Z2?%k#\\,TP1SGo5^G5kJA"
    "3rhhOW;aC/:&f,3-NK/,j8YPJ[fAnuHN.@PU]1Z&D#b.If`)ih/-=E&Oo_cb/HGYJkl2(kp]#\"/'*>uMU&NF>n,I/&Z2i>R*<2B*"
    "e,UQj]DP+s)>q_XZN,:O\"p4/l#6&cF496N'0`j$+U&GH\"%K.@LnGlboiVr*@q#AJ:!<5jr.KBDKX8fg2$30l!6391J&,tqp)#S(M"
    ")ue.\\Q2ioDPQ73RE<3lVci0=1g\\iH!#6):;JH+7%li!m^anm^f%K4]RdfVB+I0,u=\"9@<Z63(3iMuRr\"1B0?7!!)KfCB-0j%01\\R"
    "#66^`9)pFAd/\\@j3rfZhlMaT]63,O9OoUaH%0-P4?iK-e%KQ>*QN.a#LAqS\\'*'`e-i[NQ%fkVhdJq)a!ru=\"\\GnqsnGipsfE!N'"
    "PQ@]^LB'(01&_shYQ,C<rr5.^AH2]2ir9Vk'*'cepARAY70'+_;ue]T0`]>q%0.^T_Z-D1QiA91UB!%L'`T*Qf)IQ-q>Z3M;#dHn"
    "/H7a2oD`J(]`7$lcN$*.#66aa1'$G9b5^l/df7nu+TP+7W;i@g/ch(7!s'kO4TUTBEWK5AO8eVJq>\\nCkl4T^V>rXWcMkobo)SF^"
    "7K4q>o)IABAcRnm?iZ_s.KJN/bQ#'N[f5FhrW!`7UAlbE?iRe>jSs)tU&Utg?2m(gpAa+Omf(r?kl:nf'*(8tq#K:O\"9:C]nGbTN"
    "2?;h<h#DHrn,PQNYlO7mU]4[#W;p`7GlPte?N1-.oD_>]1]WL870'1`jT%pQ'`]BW)?@YSEW@foAcQfN%KOoUg](X\\_#Mg^9E5n0"
    "O8k@C?2pDpKE\"\"6mf/LL)$%k[cMrRtI/aKP1]V\"crVmf:=octMAcTOEX8dnS63#%+0E?%l('&1O560\"/EW9DGr;]n!l2R@TZi:.."
    "#QXJrYPnY)8-%$:DufA,\\GqQgR/h7,\\,YUjPQ)p/;ujr;JH(#s^Ac[^EW9,?Yl=n-p]\"b'_#S`[\"TY%l]`7@!MuTRO_>kMSbPsR&"
    "A,oX03WSLGDu`r>IK@Ff3rlhj\"os\\a_Z+r_?3+O9q>O_$%fe<`9)ppO/-'Jdmf/XRL]<#,nGbrX$il.aoD^NFf)NSdV#UMraT0<["
    "0`X<9qZ-Qo<<:MIL]J+g7K4q>jo<7!ScDOdBE7&j,lh!H5lbQuU]3se@0$l=rr5.^?N<Xs6N>X;,lh`]@0\"\"@YQ*DY_Z)+e!<E9&"
    "k5hgeOT=/9KE#N`*rql3mf/dV]DpC]!<DWhXoK[Gf)Bsq3<,NLK`Eh.\\c=Gb2#u5-^]3X\"mf(<-p&D>uIfCVn+93)UG5iceFT89="
    "FoP/9m/IXsLArt.T)dsPn,N.^.KCIgTE!+7[f7BKJ,isVi;`NO.f]&=KE-N%p&E26oDn1V`rC/]&-2%rc2[\\@R/`'Ehu=Dj=TC/V"
    "M#]40H2lCoPlPY$B`K7UG5nH>OT2`fOoAA\\kl8Bsi;^t#&-*\"92?8I2+TMQCDZEf;L]>'eY5[G]NrV<Cr;VcV8-\"tVNW<#Y8c[WG"
    "2#ph[\\GqWjgA[$1`;_Ol>6%J!L]HK8=8s0=+97i0;#m0e*WP4#^AcsgW;f`qX8`2\"IfD\\6kl+9UYlJ86n,D2DX8k$V?N@V9BE)<<"
    "2#uY8LB,'f9`EE>@K<>+qu1C2`W&F.jT(&9W;k*A9E;g,2ZUGhpA`YBU]:l(<rarT\\cAo5[Js)(7KD6Dao8.;&HDb/bl<t/NrSJH"
    "^Am0kP5j&3$ia*).fk>'ec.-\"ci9C4`r?VO('\"pGo`*D?/HAlQJ,]cS`;_[pOoJnlUAtu.-il%&HiG>hV>u&D('$o)K)Qqo?ig$%"
    "\"9@6W*<KUKT)\\ci63&,,g])s,\"9;U*FT95XZiA,H8,u$X=TH5:HN6V;XT'dN8H>:\\JH(-\"mJaEkWrUEEmJfKPV#Rt)[K,(_.0*WQ"
    "M>o%*_>mX:V>o9K<<$b7.0'_VB)q8tr;ZNjGlOZ?mf,$A*<;o8Rf-dtir:h8*rqi2?N@5/=T;V*MZ@;f,lgI8q#A,/hZ&-+1B8<m"
    ":B)758H@iO*!\"anE<,P/(]^6/FoUq1[/fOm)#tQTCB,g`>Q:,lUAkQ#L&Wt0G5o_b:]TGSf`,1V)uoa6X8mbLGQ=iDf)S&8Q2kOt"
    "2?4TpN<$'[7/td;ZN%-.9E:F[56))l.fV.&56:EV:]PG7HN<d>$iniXo)Asrnc+jS\\,YOh^]2X[0*(eJ@K6`7-igOPTE']F$3:kA"
    "RK(P3^Amg)!<Doqf)IK)ZN#7O]E!fgQMr'-=o[CZ^AlFW&HG,t;ZM1F9E;9q;u[.)p&@\\bC&UEuW;kBI=TI[cdK%r#!!',#XT3>@"
    "%01JLF8qX-QN*QWmJf<LK`9g,$3:#(H2siB492;[YQ4_&`W)&\"d/`J4IfIt!!s&B$rr:LK(]a(+-NNf=X8aIGGQ=E:[/]n\":B*'K"
    "3<7J,0)uC\\[Jr#_&HDn5O8kCDEW?1@aSjTgN;p?d/cbnNFTBG^QiCFl=omda(''0j.KG;)KE%\\GZN#=QZiA2J!!'\\3J,i^P/-2mR"
    "QN2++%KDmtT`74U:B8H80`dO>eGm/[l2K66N;kL1<<(JJh#IERFT:Y,ec'Rg5la[[IfOfoGQ?Cqdf9.B*ro+;#llm`d/=LV\\,^.@"
    ",64J<+p$6pnGYWP\"9I-T9*\">Y)?Dbr*<=[kb5Y*7qYtC2GQ?4mfDq0:WW:KJScAroD#RH6]Djei=9+rmBE=M#VYuGRh#D'gHiB?1"
    "]`(7t:&]_Di;J]8jS_^N*ruiP7KC.#M#c`<NW0Ui*ramkBE)iJ(BL0,#lC\"h#lkA2jSs`.9E1milMsEU!!)Ti;ui0`8H!B*56!qK"
    "q>SqD9`5n0jo=*8k5RXH7fWnp]Dnf0:]T)HV#R+ff)H`jm/KWW*rn_/:]PD6kPl\\*2urRM2ZPu@TDpPEpA^<Ti;`-Crr:.A'**=Y"
    "XoHuP'ECAu5lba$9`P7q'`]9TV>ja\"o`$-90*!0rpA]jI`rD/$OT4tQ/HNZe>5sT^kl4?V!<DQf\"9A2r%fcS0;ZD\"BMu`)Aqu?Wo"
    "6N9XX&-1hl(BD2Lec8PIp&AS'Er]ePCB0(h:&lU@M#S4i3WM&<]DlRFZ2_lF('!n*$NPn\\e,V]4ir9hqq>W\\[+onP@2ZRChL]9[A"
    ")?\?3)LB$ZANWAbPg]<]?G5sQ%f)NJa;?%C3Sc9`2_>i$b_>g,,[f?+%pAY6oAc=@`!s!ZI<<3$u%02Fh/-$srI/pGNI/e0diW\"!\""
    "W;iLiUAq(jFT4r5kPlG#5lWJ;ir:/%pA]jHAcNeN'EBujh#@QY)ZVAgU&RF[$ih+Ddf9.D3WSaO;?0Jlg].<S(B<b$:B8<4h>dNT"
    "hZ)\"'.K>D-V>m:inc5Kc&c_M'+TRE\"cMpiDP5l$lnc,?`_Z-nA:B9DSb5]'QZN'%dd/OLSOT8kkV>o`XdJmJP-3/Go)$'1+:B39Q"
    "i;Y&&s8Tt9E<$OM=TIjiBE0CZ)$$rB?i^c<1&t>T@fXdR8c\\SbkPs-53<3mrq#B[[j8O#ubl:*3XT/>$oD]0uNW1m:7/n#&'EAOA"
    "kl3R@K)i=Z2ugksjo9&qj8Y#<U&VCu_#OiC#ls#bkl9?9\\c73[4TCQEN;kX5qu=\\9YQ#mK)#s:/HiSWqo)GQd1'![A6iUp%l2ZM<"
    "MuP4+ec79%#6:q,;#b\\=IfHqX`W+0_Y5]C?ec,jSN<#OMN;n)%ci4XYTE)D\"(B>i``W'*A.KE$?rVmu?B)fIB\"TW?=3rdA'O8gR."
    "!s%?\\/HEH`X8oF'=od[a)ZUTQDu\\_po`$0:q#;02+TRAuS,W]o#QLk)?3+I7<rdOH\\Gj#<\\,U:F8,tsV9*!<<;ZOT5!!'8'IfM/%"
    "Sc?S-J,e(\"@K3t?i;\\u@f)Ob0p&>g.j8ZOeV>n1-\\c98@h>f),(B:E8qZ!Pp]`'_e)?:3H6i_f=mJde!!W_KbA,t?_mf-2cG6!j-"
    ":&kFsC&ab)f`.B?=TPi.ZiO5.^]2[\\bl<1nL]I,J&cg,T2uoHKfDf7ZT`DV&R/Y,+c2[_A0EIUBAH2]1%KHP1IK!aW?i^0)])Vs6"
    "Fo_L@aSu_MnGgN.ci5Nq/HC\"q/-&uUXoDc/0*'>u#QUb%JcOs5kl3.6:&qEs/-(n7'EI(l[K*u?3WP]MdJs\"A$31P9B`I2oHN6J7"
    "?2uSXl2S^%bl@,3])bS*hZ*u`8c[?\?jT\"cMD#cHn$38HPj8WBali,uFec-Nf?3%&,ci<D4C]D0L[f>^n2?6q\\<rh(Vf`,Ra*!!AG"
    ",65da^&W9Udf0IN[K$=-AcTpQ:&qa&XoJ>!DZK\\8s8S&X/cZ=\\D#]7j(')ka,66a'K)h;>*<@)ZR/g^s4T?/tJcGTGgA_3S7fZNh"
    "Zi>[X[f=nYNrC4&V#Y<2ErQ@Fj8_mSmJlYTli/jA5lg9P'EIFuH2iNt@fG3`l2QP=PQ7ic,lm?44oe4U-NGOo`;aZSZi@'+$32a["
    "70/VQ?iN7h3r^3#1B@LVo)H6\"<<.aQcMoX\"^&X,k\"or<:RfCD.GQ>AVkl6qJoD]R+.f[3^RfCP1Fo\\cHHN.ja\\cB\\KoDtli\\Gm<D"
    "U&U2SAH2]1'*#KB(BD5M#QW9PV#W:O8cW9\"E<58';#i-HoDaXIC]Q'e-ih?i0`YY_MZ:fu:&]25a8dUg!!'\"u\"TYk/&cb5u4oo-n"
    "li220IfKKKK`G]b&c^YdW;ipu55eI[N;i)A;uj-%AcU6ZF9)7<rr/Gf#65;7aT,BAEr[Wf])N?Ce,Se7ZMt%-e,S&\"S,^2%AcNGD"
    "qu6j\"(]XjBT)\\$Rmf4=-D?\";MFoX#mS,Z.^qYu?NB`JSAC&m;q,l`l)NWDcPQN)dA/c]G_?3$/i3WCu;JH$tr_>d+-'*#B>7K@N1"
    "PlIfd_uNC/KDq,8=odLZ+TV$48HAMb;ubbTH2W$g^&P/5HiOf[-NK5-df>@+3rf]h9)g\"6Pl8c**<F=`AH<kQ`;d[S\\,L=H70!Sn"
    "TE)J$_>k2L[fB&$%KZD+R/_@1irC/$gAi8q<r]u8%02suNVtg9B)e;!ZiA8N/c]#Tg&V'L;u[X6])b;!bQ2#Mc2\\7P+oj=uD?.3H"
    ".KFDeOoT(o(]PHS?i^T6NrNDbbPt'4!WgOF8-%<C!s.3WAH-'<Q2_U\"q>]+ID#fh#!!!'#ec<,Y>li:O@/o*`)$#0eg&UO@0`]Ju"
    "P5[09')gA\\')q>!+TKC\\6N@,g7f_ZNQN,V:bQ,0PRfFZ4\\H-aNW;bcUXo9\"7Er`NGHiOr`Sc>qn=T8F%Eraklf)Up4YlE#JXT.qn"
    ".KH\"=[fZO/h#(X^MuM`:VuR)&?N<7g7fe#<('%bC1]Ze>2?22,[fE9*./sYT49(<AA,Z6%OT:490E9&mp&@be^]0W!WrM#VrW#mq"
    "U&R=TR/cdW0`Vpfmet?/r;\\DI@K0+&,lcTu!roY/#QbtF-NPe!PQ1[_*;eRm<W<4%q\"tU%Q2\\8mPPrZ$H2\\rdlMmRXfDjn2LAq5S"
    "li560%fct;492A\\]E!?[o`(`eT`7@YKE0m/F8sbiVuLK2#lon`M>s\"ENW?He%fj!:q>YsFqZ#(EPQ0259`P.npA^-PZ2fd_&chq2"
    "g],_&0*'r1mJh8.UAsEVRK)s[_#IdA/cQso\"9>_,=o\\a,RK%I1494gLHiR7KAH:lmq#AJ9:]GhBEW;1%])S].L&^!/d/Om^:B8uG"
    "$33d\"'`bK<`;U2GTE)1r;u]Jj?3!+gZ2gg&dJj@M,QR-0rVqWPDua5F5QI8Qbl?;q!<E)uD#`Gn:B9/LFT5bL&HLMaD?\"bZT)[\"6"
    ":&lXAX8hek,lmW<ir<?cbPrU`/c[6ulMk5k%fh1]dJkp$!!$7(493Y+P5i#k9`R*O9`Q+4FT4E&F9$XfQ2a2O+TR#m%01MM^Ah[C"
    "'`^5op]%l*D?(FPS,gY1!W[6@nGam:rVufq\\,Y[lci6rEWW1WN,66m+mf/\"@dJq;fec4>&*<=XiIfGZ4)?8n\"2ujWmNW4>)_uH;."
    "q#Ba]+oq!0'*&^H%KP)[ZN\"b@Y5asjqZ$No>6%\"jrr8Mhnc'O.X8h&U9E-:<0*#Yc*WT1?bQ)tiG5niJ!!'M/WW,rtXSuT-hZ$^Y"
    "!s%*UO9#(UH2uq(-iehu9E<B<jSr*W@/hbX-if\\8pA_T$('#QYYlC!hN;k\"\"lMp\\Z5lV,jgA`c*a8ZMJ?N62hW;f![4TJ1WcMop*"
    "X8aFEQN1_!K`A=W:&bh+9`R?W!WZ:$>l_bAl2H\\B:B2sH3WS4?^]1J:/cdX+`W\"Qjg&>de_#GVZ!!#(\\9E4_c`rA:'D?,7g0`Y/P"
    "HN5]!AH1?_^];\"H/cZRcaSuSI+TDZHao;_K:&b_(JH&+=mf0Qm&-\"9_hu?UTo)ItS=9.^f>QAR>C&l3PnGf-\\/cZRbWW)u\"NrX5$"
    ",65\"L!s!]Kf`$[+VuOp?aT#0=+ol<V'*,?<<<-k9D?,atI/ck?dJp]U56*/5aoJ7<*rgQdY5jmgJH#rV^]4!,])\\)q`rMV0]DnK'"
    "O8hHE8,t1@l2Pi*rVq!?(]\\d[ci<>2)uprXcMn\"I9`U:T<rWC(ZMu9P2ZUDg9)u<uZN&#H[JtgXDuUCL8cTn4Q2bq*<WK`2=o`:;"
    "D#j#(7f]7`NrO/#l2dpbr;U+(9E3ZEF8o_MHN7@PYlBLYFT;(7VZ41,jT'i3B)aObrr3H.Z2f+LdJpfYrVu$[[fA#\\-NJ2f;#lg["
    "&caQaE<,_45Q@hbTE#o2<<-q:[/W2fdJiY8oD`P)8cSklK`AphaoHA[3<7t;B)jL`ao=3uK)iRbJcHkl0)uUb-N>_\"q>WVYb5\\F?"
    "O8rhkaT$/YKDpf./c`Qb9E:^c5lb*gT)\\?\\U&WaD1&t,M#QX2j4o_)QaoL?!2$!FOIfCAfa8[7^]E%<uVZ>u\\k5Sum+TV-6:&s5P"
    "2?7Fknc!8&%0+`T!<=SL`;`p>li2_@6i_c<\\c=Yg;ZYVQj8Xf4K)j9uMur\\P6N?f\\LB1ETR/Uq&EW:Oh#6Ch(I/d4HgA_if`W,$!"
    "h>a>O@/rarr;U.(j8Un8!WWr7K)Z8[V>iFRp]!V]*rmYenc&Cb;?0_t^].44ci7/K9)j\\I63.u)@0(iWcMto`TE(8W'E@_)RK/fU"
    "Z2aS!eG_E.8-#Ca)?@5HhZ((bh#Lg_p]!GX%fhUi?i`t%oDc,s^]<3jPQ4;U_>lIo3WNppPlJ8oH2f&g'`^&jAcV)ql2K]Cmf@S4"
    "9`R6RrVuTk\"976X?iN(c7fYgS:&\\N#W;l#[@0)Gi\"TV6rbQ*V%2ucDKTE'rNI/jZVOoG@[U]='g.00MM?N?Vs#6<re`rH/?0EBf+"
    "GlV[^.K?mXXT2/tf)F.tK`I>;,lenal2\\p*r;V3G4odJ>_Z.aX;uar=Y5ka,NW=/\"8,lKe;ZFZ6s8QL-'ENme8H&\\k(]]Nq2?4*c"
    "OoP(Q+on28QiULndfBaSA-\"%YN;bd<1BDt+FT>>?e,QrX3<5QLVZ%P8*<2c5&d/.6oDj+9/HM.:8,k%=RfM1B9`\\c([/Wu(\"9;O("
    "5QJOtjT$S,7/uo[A,j4B^AuOX5Q;,lc2S=R1]N=4U]9iaVZ*[snG\\LLV>s*d2?99J:&nN\"[fF5EQiMpA>QT-N7K:=-*!%SjH2siB"
    "#lmHq`;nKj[K!Q4]`:e,pAs\"L0`gtJd/f.)\"TThJRfL/&IfS^4b5VkM)ZT%$0E>qhM#`nCNrKprjoCYH70+t=DZ>Fh<<$S0)uj(A"
    "\"9>_-L]2&h<<$D-S,i6_;ZL_9df7>e493h1\"ot+m;#oAPIf0ZV#m$t*;ZKJkf`,dh0`OfJ>lE\"KMucTPF9>qR_uM[q4o]X(.fQ(="
    ">6#B<4TY<X')t/q$i_OR$32@OLB-oE#QLn+0)uUb2?=p\"2ubQ0I/f-(_>ct*3<+O02Z@%`\\,3K3%KCMMIK5*%JH50;IfKiWC]8nb"
    "&cffIF8t5!=o46]qYmi$>Q:o-F8iiPWr_Pd*WHiVLB-oGq>^KnL&e%K?3-;hUB+j%*;f%#p]264S,4H2b5[=s2ugPi`W'fSk5\\?Z"
    "9ENlH\"9>M$l2?;7Rf$@l!WDcjdenOpebq3&mf.P0RfAlV8cUUI(]Yi^IfC)\\l2J!g:]O;j3rjg44ojC</cZmlkl<L<@K+RP%KHe8"
    "D?!`>G6#M\\_uLhY;Z?n!AcCQf%000(G5N3Z<WVLbj8V+>)Zo+$W;d&%KE%_Hp&B(5GlWj)jT$M*W;o0_GQ/-O7K?`pUAchHf`+bJ"
    "aT!1ZLB)u.;Z8EOq#:EqM#P9k(BA.J$io&_ir=?*QN6^XlMqCo+9//:2?6>L/cWB^3rl)VIfQMKG5s&ka8j*Xmf.J10`E3qDueu!"
    "kl6)3=om@X`rBEHFoON')Z\\puA,q#XiW*ot8ca_I&cj!O-id3HQ2_'h%KK<*#QPG:TE()SPQ&i,L]@MV.fUIg/-*'V!<CUK_>rQp"
    "V?!:h/-&';%f_@b2?5H4F8no6jo;\"S493h1s8R->VZ*:i^]/9Qo`)8t.0*<IYQ%5qU&[me$38KSQ2eGrec4\\0kl3UC[K!!%[/aq@"
    "D#dW:OT:+9A,kQgn,GTPnc-c3CB0q*2ZU5bAcO:\\;#^t)MZ7;h;ZP#@+948!0`[76XT&8#K)^9!g],1lH2m=5ErVR.:B8<5C]@B6"
    "9`FDYQ2_s+rVt:G;ui-`GQ6Cs;#b/,U&]68huL1c?2buIiW\"l;eGnb5f)IQ+X8`8%!s#1uQ2h-i?NERqV>hJ7ir6do]E!BYkQ$SB"
    "VuKZps8L1@-ikXoAH9+;DZ/SoT`=BY!ru'qPQ.uh[f=&@=8t,Xb5]`ekl3.5+ojP%rVo+^*WWGEI/Xubq#9IU9`NiHQiS?0`raE_"
    "E;ot>%0*1(#6CV\"rW#Li:&k4mRfK_m.K7Bg\\c0_OGlUS>`rGZ2>Q6DX-3$@4kQ%I[#QV(.hu?:LgAdWA('$o+])W*9NW/hT#Q`oa"
    "LAu]%q#<5Q*Wa[g491$5GQ/N\\ci7DR;u[R5d/YKn;?0Aj<<+TOb5\\:<<<1_Q&cflM-igCMhZ',H0E@=;TE#o0T)[%7f`+\\HEr\\N+"
    "&HJ[-;ZETo.KFJhDZ?I3g]%?Vqu<8egAd'2DZKM29)tL^ci@_Y>5p)QQN2I7Rf9u\"h#DKr)?<2+c2LT?3<'6a[f8er3!$#Yq>]OU"
    "AcO=]0EGP]K)a0td/Rk]*rreL/c^q3?iL6.]E#MBXT1`f`;\\]pC]H<m=obc+(]Yl_)?3b;q>N,L%fdFGH2qRXEW;L.(BCZ=FoZpi"
    "ci7k_>l^f&ao6_gci4a\\9E>%k!!&ns.K>P1q>Q9O!WWN+(&p5n`W$hVfDl<[6NA>1+TRH$nc1`O*WitRA,jaP0E=9:@fUiS)Z[#@"
    "gAeAVP5t7T3<.G-PQ@6Qo`$E@JH%P-'*.n.\\,]t<lN#c@3r[J*VuOd:ec-opcMgN<IK,-'O8lil0`S0PNW<#X`r@Ri)?7n[56%)P"
    "Yl?fbbl>!Lf_u<Z9)moO8c\\>ZFT2@@f)H!TCB69l!s(I_M#[8L')u;=nc($=JcC6#QN1n%]DjD^hZ&'*AcJ5!XT*>@P5a&4s8TM+"
    "h#EQ;p\\urIl2M\\&#66^^!<<-#5QE#.>Q=*jErano_>[sFZN%lD=93\"5;#fGQ1]MLp-NFk]q#;94_Z6>08,s8&W;qAH9E;R$7f^g7"
    "*ru$7I/dp]4TO^GP5qQ]VZ9`tWW0U12upYlYlIc'+TM`Ibl7kJrr:%=]`&<>bl9R#l2KE97f]gpL]RPU_>fZ!Du[!?_Z!\"(aoE^f"
    "bPqVDX8a4?0E>M]^AjAs#63rf^]0)hJH'9]D#b[[B`PUAYQ1-m_#Q7kX8iP,gAkgb,Q@rJ-3(RW8,q->D>t@O6NR#_J,hV1DZ>=g"
    "b5^,os8Q^2`;^;I#lnE7#QR-iZN%Q;2ur7DSH2LbgAS)P=8tJbSH$>(>lQb__#JWZ;ZE*abl>rfd/HW;\\c<KGa8RCcLAmhFb5Wag"
    "8-%cN^A_.5f`3Z*FoX>u)?IPNr;SDL3<47'9)ud.%KFuZd/S(bq#H-K&HHnPDZBk=BE/>=7f`GdUB'`^,lm!*cMh\\\\*rt[.EW<lT"
    "<WI1@n,6Vo\"92p4nc6c2lMbi)]`7C\"bQ\"aGpAUcceG]mW)?:'DH2g)/\"T]2:F9&ZI(B@J9*<F.Yh#JMsY5lZD+TQQ_qZ$BjH3%4M"
    "pA^9USH/<^%f`j870#mZqZ!Ys<WF0@_>i3gHiV+b>lZVZAH:9\\3WK<`3<9Kehu.*dPlSr+0)n*5.KGM0Y5`8:]DicK9E0qO<;n<I"
    "[f;?f8-#OfpA_As-ica<^&V@:6i_*)-3;Zso`/%nR/u1DN</_O=9+B]ec.H,I/dm][/_3H!<FAFErYY/UAu,2mJn+(:&l45+p1\"/"
    "BE6!Nb5]$Odf8A-\"TZ+6!WM*Y7f`Jehu4Sr=9+rn/cU4uVZ6SpYl8qJ@K'O5[/VNPN;j=el2NmG1]G]%9E;m.2ZKu[8cY1X%fuV."
    "XoNqNQiCFl'ERV%b5e::MuN,EA-(Kc&cUA^*<B.?r;`AfOT$3u_>E[$TE*IA(BJ4PDZ4GP>QIFoL]Op\\*WE\\L62U`aquNPmMuV0%"
    "?N9m(ao53=cMq#JnbourBE,R@PQ=ATUAp)M=T1Gc`r>N*_Z4iY564R[Yl]1OlMc;3)#]-ghu8**aoG<?f)9F_^ANlcEW+ttr;jM/"
    "^BFQ7/HC+tWrOmT_>cb!q#9OX6i]US!WYal*rt*rQ2i'-ZN4\\;k5Kl1\\Gn&ZC]E5kci9:2cN'O:f)M'9s8LIHp]$Z\\PlE`DHiZ8-"
    "XoGL'NWIW/GQ.gHcMu,g`;f3'_Z.m]?NEOq_#NTsV#[e\"IfO'\\Mu[GiD#a#)`W,f7Er^Cahu\"Vt#QX;l>lOs-('(624TLlMoD`b0"
    "CB3c$qZ,CMi;Rp\"M#ib>3ri:]eGh0%<rcq7aT\"U,_u:&D=oYr1\"otY'WrS+ZaT&aM*s)0:hu?RS^Ak/4c2RqHec2BE%ftJch>kIn"
    "QiMg=V#W7Nc2ZW\"a8c,<f)H9]49/@]j8LD+2ZRaqI/d.G%KP;aeGhi8JcPBAGlX32?N=1-;#cOTV>trCWW/[m%fh7_QiKJRd/S=i"
    "Zi:mBrVkmX(]Z,f0`X!1WW/[mRK0&^qu:m@fDe5=\\c3<B^&M.6>6%k-%fr@'XT2)qV#Ze]_>b8NVuZYng&Ke+`rAj8rr;6_Ac_f/"
    "*</#!,6-?r:&kP\"EWEuVD?0&'=9.+UbQ\"^EE<$=H_#OB5g&JeeU&[dcp&EG>LAuDrNrLI,r;R0*P5ntkH2g&.p]#=7-3/>lOoPmk"
    "^&PA;)ZV2b;?.pAVZEFiC&_`D;?3m#&-2_0GlNd(2#l_<T)ZS**<:ZjAH;&r-iY4dQ2YOu_Z*()qu>7I0`M[ao)F@Cp]\"P!,65pe"
    "DuUURK`A.Srr76Do)DPe5lVr,3WL3$]`-1UFT5&9k5UeJNrKUho`,@\"AcP@%QiDa>XoR&QPQ6gGL]G9ldf47d\\GnVi\"9)p4pA`G="
    ":B3?Sp\\td)7fL^6nc+%;Q2jGUg&EN$1B<\",E<$gU-3+)I^]9DoVuPlY56/4n.0(^qr;Y.D(]^c>.f^OgX8aLG!!'Y2OT7rP.KGM/"
    "'ED89S,e9D#66LZ%01\\Sf)OV+o)H<%9)n/UFTD.849,unh>b.fL]8IsTDqF])$$l?ZN%iCU&NmJ1B.LXcMuDoJH22>HiQS8=o^qj"
    "^&L1p3WN:^8H7`Np](-jjT\"?A?i\\:J;#_L8lMh(gnGf$Z3r_hP3WEmp6N8V;;uk)@MZD!%&ceI&+TShJHN77LU&GW(9`K/6i;iQN"
    "IfIms\\c:ajJcE:]iW&BH4oedeTE\"H]lMkAp=9);#K)h#6o)<t9;ZIj=5QOUZ:]Fo)2ZQ\\S=o`@<dJpWTf)G^L4T@bJ.0#t?)?=s\\"
    "QiFSp^&S06g&K:rgAg\"/>6&mI0EBf+M?'p]PlST!PQ:FWEW7co9`Sr.OoPUbe,KjW#lkY>+TNG]<WJ<_B)p`e4TC$5WW69'ErWTK"
    "<<2jpq>TCR[/[*)'EFd*2Z;Y8GQ(#2U&\\Eul2E76nGaX38H1@DAH.qp\"ot\\(;#ls`HN62/_Z)\"aOoHp3_>gP7Y5^H\\I/p/E?3$Vt"
    "cMo9nl2^AS=9#T+LAuJt;ufbq[f8u!.fc(>W;t$>WW3M/hu@Km'E>TB.0&`8VZ2q^T`EaF*rllQ?iNRp]DqL&li3sa-3-^=lMi74"
    "Zi;9Nj8ZLd9)pC?'EEabR/[cuaT(f1L&[S@df7Ag4obff^&Z4S0*\"ZGTE*sNL]CoaT)V[gq#;Q=AcP0u(][2/T`5B\"H2gtHoDdGB"
    ")urP1RK-Ij*WIDb6NGC2hZ!r`JH#?D:]NES!<@oUWW2YkVuYNNE<\"8a=TCVbh#H:32#rL5lN!UX\\,XtXirCn9l2T?7LB!S>VZ3q%"
    "?3#c\\H2u@m2uj0`\"9<-8df9=I@K6T4ec/&<PlIof!rm-<h#HsFA,oO.qYqQ9+oopg49/.W!s$\"4h>^j_7f\\tX9`X,Oo)IkPYQ265"
    "g\\u?qGQ6M!'*4-n0)d[,M>ui?G5oP\\jSmI)>6#E=8-/;^hu@Kn[JrAiWW0+$8-\"hP-N>\"bU]5N<Z2eD73WOd4;#uORfD\\>A=T:Mb"
    "63#F7g\\ua'jSo>_OT,aiU&YAtrr;<bgAkCV&cc2;q>^'c_Z#)d?3)e]^AhUA`W'6E+TMoNnGf<b_>bMUT`9rN/-&WLIfC_p%KQ/$"
    "L&^iHL&^cEh#Au,:B2X@7K=k:)ZVMk*WZZL9`Gk-+98,9G5nQA$NL;0\"Tb_*E;sYQl2S^%H2t8ON;n8*@/g`;!<N#r.0(IgV>q;2"
    "OoUC?\"omui'*(5s-NK\\;2?37I=9)S+0`YJYdJrS59`O2RA,dYN\"97$Rrr+,BD?5LmV?-2d9E4)Q)ZY?gNWAGGN;`eWIK5N1#6;43"
    "S,TJh+9:[*AcU`gC]?R!%KGAeo)=4?GQ6FuZN*l'\\,`T0G6#DY`W3aOJ,mgoPQ.c`ErP\"s)?:TSmJgr$ec(s:[/[];KE.qLWW16C"
    "Zi;`ZeGibQh#H(-iVmBg`W59)?NGHQWW-0'=oZ&7fDd2tB`BXa.fdcn#lrTVdJas`/HAHDkPk)PEW9\\PF8mfm&HMS*a8gSfc2W\\%"
    "T`G#j>Q:c'XSkimB)n\"n:]_U<@/m2+%KT<'nGk]L@/d)&<rM@br;_ZT$NGhYW;hSR/cTSbQ2hNu_u>l!$NGbY0EQt/If>l8kl!XH"
    "T`;=qMZLQk;#j5hp]>U>HNL,EpAMN$\\Gb.]9)hWdbl/pe4oI&36N0.I\"9GM$E<@HcqYsXtC&tI;df7bqr;JDN+TUX(_#V4K>6&.4"
    ".KK>EV#V82)$*n@`rG3$oDX.<0`[15D?(.GG5ms0Y5_N'r;TdtDuXnZ3WLl7.KF\\nr;SAL-ij8HXT+jl(]]-eNW6fo_>k2LI/j9J"
    "_#PJWU]D,/h>S]#*rp$U(B?&f3WMMI/HB#U-NK#'L]8_%4oj16V#[.h;ZLS4;ujr<`W0lU;#h\"),lggCMuSt@HiK0-F9(4uL&^03"
    "j8V\";qZ!_u>5pJ\\T)^)9kl5](kQ\"$PhZ!]YaSubNmJeO5CB(+0kQ\"T_7K<bq\\,aGHEWIlpX8_)X)ZUKNp&@M^A,s7BHi5VuaT+L("
    "a8Z/?\"TY1pDueDg>6#QAM#`80AH5j4=oW.7B`QlfO8lNdU]5cC:&t\"fjo=$6('#'LTDu.qYQ&;:J,geodJmJPRfMCHAcQNF-ib=h"
    "BE)9;QN)L9G6#)PLB1HV+TV37!WY^jl2S^%ir:J.(B?Ao\"9=J_(]a@1VZ6bu#QWBSiVuFJ%ff6&\"op%OAcS1t;uh\">rr.?G.0-(A"
    "MZ3eZLAt'MdJqVo)ZWb8*<>!s\\GtRfKE&:X56,$jg]&;pnc+UJCB-0k>Q@%i%02js-3/c#ec:j5^]A$Ia8`[L?iUuCLB#X#2#n*d"
    "'`dY$HiG,eHN1GRblB6oqYlTWS,b&=!<E&t#llsc;>u:LW;e:HZN!Yubl?&hkl3+4<WN!rXoMo3gAd35/-$mpbl@#.f)I6#_uD\"_"
    "hZ';Ln,MAHe,H]R`;a$B]`1A!XT/k3L]84m_Z,&a(]^oB)Z\\Ojq>X\"dVuK-b6iS2,OT0A%1B/X#fDj7uHiMXrmJg_s?3,f]LB-Z?"
    "g])s,!<<c5df?oXSGt&=\\c2a43<9$Xg]*H;ec.f4+978u-3.6M$34<19`WlH,QLjFOT7fM`W*IK_uIXSB)lB?c2SIXTE!190E<<t"
    "=TG#m%05GgNrC4&,QM$K!rt4Zd/Pa!*rjOc^&O&k%03p<IK-hW'*03VM#dAOh>cmBq#:QuA,kfnUAp#LrVo[orr;Bc?2n./('#W\\"
    "bPqqL0E;1Sq#?\?R;?.1,s8NT0eH#%;XT.tnE;p:Go`+1Urr9)\"EWCXiPlF8Q9)qul^]+K<(]]Bmd/QrC%0/s\"49)J``;`d99)u9t"
    "S,``nhu=&a(B@bAC&h35MZ:m\"&cfE@_#HOtGlIgF1]Sm'IfQ#=ErX)X&-,&t\"9:afWrEn9%0.dVqYq--(]\\d[3riXfgAiT$S,^\"u"
    "jT!:#E;s,BD?.ZU,6796*rg`h*WPg4p&AJ$.0+Dh+97/r6N:ZtV#M_?ErW<B63.2hN;t=,@/jU6])VX-k5G2W<<%\">9E:mg<<#8a"
    "ec-?a!<J8\\O8linJH0<^f)N&UBE&JBhZ/uC^],__B`Nke^]30jkPhjhquMcV8H9\\0M?(*cD?'S7FoYnMlMnQuGlK>pHN<g?9E,+p"
    "Sc:tTD#Yd\\-N@$E-NK2,`W(AeaT$qnYlB+OYQ+k-`r@^mQN)mCc2N=pYlBsgnGag8@fTI.9)qrl*rtg0g]%NY&HHPDNW5IIM#\\+f"
    "g&DK]490I&AcPX,jo8!R+TJ)6YQ&G>\"9;F%0`]&i4TNt0c2[>6c2T3mH2m410`\\KYkPtAY(B9KrW;eFLY5^H]$inNPlMl532$!\"C"
    "KE%D?W;fis?iWImF8sJa2ukE.U&T?;AH-!97KA)A^&N6U9E=5T_Z+fZ.f_1%rr9M.AH8n6r;ZWn-icC0+onnJb5_)5,ljY=+98/9"
    "B`:s/lMht,C]H?n1&sZA*rq9\"B)eG%OoPsl9E1[cW;d>-FT58>9`Y.l&-+Zi2#W=4ZN&/L.KJi8dJks$AH5:&j8\\]MCB$Et70(7*"
    "jo7.:5ld#IciDYtSGuRg491!53r]EboD_&U-NHj@c2`@p])_U*1'$kE7K?\?d2ZI[qYQ\"t1[JqcX^&YeGgAh-M.0+)_U&OldMu^$\\"
    "&ceF$WW1$=*<:*[=8ttpT`3UDk5UJA?iO=0P5c9t+olK\\L&g*1PQ4,P:B67P*WYa1mJjHkB)qi/8cXJDpAZN?;ulXmjT'6\"#lr3L"
    "-NNE2(]R//bPuY`QN4Gn])G.uJH,-=O8tOG%KL\\Q+98tPIK00DPlPLs0*$D#m/Pi?;ZLn>1&soH`W)&#`r>E+3WT'WK)aC%lN$>P"
    "L&h)M8cUjOjoC;>+opBu(B@G7E<)X2cN.2KXoG3s`rEOJ)#tQToD]s6XT)9\"GQ>MZirHOf9`I<VOT/)TGlEX$a8`:Aec:.!(][tE"
    "f`0_)HiK<1)udeRP5p17kPmaHG5q(3Jc>lRC]OA5m/BBQ*rm5[MuP7+3<7P-9)sD?KE1`FRK+Q5&-0cO'EF*lf`-U(IK7[o%KOfS"
    "jo;+U2uhJ0&-0rS49:-8V>qe?d/_AiVuJOPN;l<F1&ni`pAa+OWW9%!!<>Ui:&rfC*ro7<U&J?t[f7ZSHN:VVDZ,7hdf2r?\"okb*"
    "W;\\:H]`)%6DZ1FOQN9\\W5QCuj*rpchjT+EBDZ=2Ejo9?#joCD?+9JYCDYu9iWrHc1?3'g#mJ^Ys@/pN4j8ai5irDRLf_e\\KI/eNn"
    "fD`YcP5SJ]B`If+q>ZWY]`1\\)-iZU8l2U;RgA\\)P!s%]f#lknEh#C\"H!rseNli5<29)ppO)ZVJjqYp<j[f8nu&-2\\/2#s-H*WW8A"
    "I/Xf[f`+GAC]IiBM#[PV%KPAcci9+,'*(;uXT-KDo`(0UU]7e'nGgT0T`Gl._uJ3c?3$PrXoB.:mJeU8qu>%CC&]1R-ii$%q#JJ8"
    "1&q+M+oqN?rVmW53WKio$inlXqYsUs0*\"NCRfEZnXoFL_$NMs_@0\"gXgAfFuR/Zm\\k5Tr3ZiG=M1B89m'EAmK(BDDQoDbE^[/\\SS"
    "$igG1`;e$]WrP?a_uNI2NWADFFoUe-C]>CTe,KROnc.,=I/h+a,QJPZOT6a.YlF_&\"99\\Ik5T)p9)r8u+onqK-NGk$8cU4=70+P3"
    "cN!,.Yl?'NU]?JV\"oni-B`J&2&HMM(@0$?-,QKP!(]Z5ihZ*'E\"998=Q2eGr0)u@Z`W*CIcN)/h2?5*)U]B'I%KJ*]&caZe6iRf\""
    "n,N\"Z%0'E0m/Ie#1]S*e9)gXH('(`A.KCgrDuf;**rnb1+941t%KK]4?N>0JdJp3HkPp)5I/rF0b5Zhg<reZhaoCK&'*-Ya#67?r"
    "hu=Aj)#tEP/-+W/)$%&Di;Y)&-ibFk@K7AK$33<kC&j\"gp]!DW0`V[`^Ah%1!!!<*h#F\\[62qW!4TL9;YlE/O5ldAR^&S'2VuP0E"
    "*WWGEB)a+VkPl+og&;?Z&HLJ`WW-6(JcG0<1B?#*`;^YSScJ]g;ZHChB)fUF2up>c&calkrr8bnOT5:[OoR*79)q-UC&baDn,S:E"
    "*WSM+9`R`apAa\"L'EN(OHiL\\WeGjXj\"9@-TZMu3O)?:l[`W%t![K'e:d/`A0nGfTh(][50QiFAk&HO<\\YQ(Btp\\t[&]Dk;\"8cX2<"
    "hu:h!K)fTc\\,ZL.qu6]t%KP)[bPrCYcMqGUHN-#+-32]u.0%$^df60FhZ,&)fDd#pLAqV]IfLbp])X2Y&-..Yp]&hE#64;p[/bdX"
    "mJ^2feGguuIfONiAcNJDc2Td(1]TN9e,X\"Z^]%I<h#DBp0*\"39\"TVm0VuKftFT7=\"U];)/lMh7k(B=pF+92lOci9%+nGh8Cc2S1P"
    "/H?C`0`N'mmJto?a8ZMJmJoWT*<($[Zi?9jD#[$+49,Td\\c:=^5l`84YQ#L?mJ_D3J,dLghuIQnmf8gVqYqoCci=\"EGlJ-O_uILO"
    "i;YM3U]1Dr*rtU+q>\\tE,60S#-31:Mqu6g#CB%W@nc._Nqu8eZAH5'tV#\\\"*;#j`!\\GpsW=od:U>6\"BtO8kIF)#k0JD#_]ZT)WL)"
    ".0/i:FoZCZn,Q_oBE?fcGlU54cMu8k&c`(84THi0W;g'%AcKpQmf%P4%0(MNKE*b-IK5E/L&Sshf)LF'qu;KP#lbkEO8]1]KE'F#"
    "rr8Ge\"TWB=h>]tFRK.X5%fk,[q#>=6T`=lgK`I_E!<Aen9)j)7o`':=q>ab#V#Tra>Q?eb\"T\\K#OT<#n0`XN?dJndtA,smTrVuQj"
    "lMgqdT`<XD8H:[LV>u#Eci:NUY5]+72uqt<Sc<p4Z2aY\"F9\"`/_>ig#B`:U(!<DWhoDbTc+9:6uklAd(9`Sr.3<);F?3\"4/HiJNo"
    "?3\"sFB)b3u%0*d9>l[7mAcVH&(]c#b49,NbJcHnnVZ1E3B`I]([/[!'8c`K'#QR<oqu<o#rVo^o.0-FLao='q0`^P>C]N,f\\Gkdk"
    "!<?d4gAfP\"^]0JtIfMP11B7RY#lmj'RfAHLl2T]A'EA[E*rm;]S,[+$U]5]B>QO6l<rXoT-3&Do;ZN!]U&`sJ_>nKST)[.:70&PQ"
    "V>qnB/HAQI=TD\"nci:]ZUArO<$NIL5hu>tAZi@uE>QC#hDu\\/`])OnnhZ'\\VF9'bgPQ3N>0E7@=('%85T)d@?/-)UK]`6=Xnc+=C"
    "oDiP)IK/p=9E,G\"mf25FeGmSh(BBg%YQ0[`*WY:%kPqL\\p&FO]V>r%F8-,(WJ,dOh*WUB`i;ahuXT))s_#MUXU]285KDnLCWrH6&"
    "ec//@RK(P3qYs.eTDk#PfDgX,RK9ksj8N$XSGn0Aci:uaVZ:f=`;_Lk[K&,a-31UVTDor3WW8anSc=9Bg&Q*leGWbT])NcN%fcS1"
    "QiO8glN$\\Z>ljQs9EEZD])NlRH2p_@L&h2Q\\c3`OH2kGU2Z@gu&-*aOl2Rpel2O?UL&Vqh#lhjChZ'\\V$iohtZ2bsHEW:alGl[.0"
    "<rf,t@K:!@e,F1`pAYp.lMqb%E<'_Qi;Z\"@;?4B/kl:5RPlK23#lhjCK`PieCB1+.V#WsbV#VhB.KG&\"`W'9Fq>Xn'+oiniT)hI_"
    "HN.IT9E1ad%fiO.U]@Ir2?6#DKE%5;qYpj$:]MC4eH#IG\\H-+<o_p0;W;fKj2#tJm8c\\5YQN270c2]g(UB'3PV>j9iS,`HdL]?rE"
    "G6$\"iHN/a\"XT-6>5QCuhVuZ>cWW5lok5GYgB`Xq-?iUc<G5]niaT%Y.pARM\\FoM@?VYh2/#lo_]#6:e*b5W@]eGrhOe,M?+WWDG`"
    "*rsF_q>bj@%Kk#U'E(<!IK(hs!<?[1C&S88A,oI,d/[eZZ2n#+)?)\\sL'._[0`J<V2?#Q8j8[X.hZ((_8cc^*k5H1t:B800#lq(-"
    "9E2p0kl7aabl?2lj8U\\2nGi%Yc2T!g)?A%^WrL?D,QQ3kP5ri,\\,V9b9E7ff%KMUj?N=g@2ul\\Q.KIQi#6=/k`;cb83rjd2#68oI"
    "%fg8C5QK(/jSpD(h>\\c$bPp#k!!%WN(&tW?f`.uOrr4MLc2[/1OT=&663)<3WW3V2nGc,]FoWcenc(`Po`#-rao<jk.fcUL,663m"
    "9)u$mciCi\\O9!K)\"op[aM#Z]=1B<(.UB#64/ca],g&M$N`r@[k*WY@&eGnt:,lggC$NRC1ir3KhiW&rXmJ]WV;#nK5?N@D3$36[t"
    "kPs68C&fLZAH3ePBE1O&Z2ih_4odbHs8S;_!ru'rli3XXnGb`R@/q)DhZ2%':B3<R(]Y3L('&+Mh#B84])Mj4ZN!i'Duc\"\"1'%@S"
    "eGg9aSGt#<56)u0Q2^se7fYgT+oo4S`r?#=W;cku*WS>'])V^.]`6=X#loh^%04?H56*\\C7f^O.:]S!)M?*DN8,t7BUAr44kl49U"
    "p&FI[('#]^ec4M+PlMU#$380IRfEEfJcJRHoD^]KoDaLEbQ%SA(BCrEd/P<jkPsiIeGi#=df9+B[/Y%F3WQVgci630V>j$cm/QVU"
    "#lk).cN!&,_>iNpJ,mId\"p!BWdf7,^GlKGtWrLlSGQ>GW0*\"uP:&didP5b^eq>WMUXoC-V/-$%X-i_9gg&F\\E\"ou=9O8f:^!rs,;"
    "3<.>)WW,ruRfD1D>6\"L\"YQ*AWrVp.&`;dpY(BO1.VuQ)_MZ>1+^]0`%X8guS6NH!CdJcl?#QH\"K%0/*_ir:h8MuO.b@/sI2@/ss@"
    "?N?Vs`W'oXcN#TuM?\"\"a&--kRYQ(a)/H7d3o`+I]9`VR#,QA8S4T?&p49-K(('&(L`W&R2D#fLo_#LS;nc.ADX8cT-huEKP[/cp#"
    "2uq&\">Q?8ST`0`H\"9;-rj8Xr9#lp@mdfB4D'EB6Ur;XV5^AhI=;#l7LSGsW1C]FG9\\,XhU+p%-3G5l@Xdf7r!C]Bb$=T>Z,fDcrn"
    ":B5/00`^24`;f?,mJj'a$ilXpaT-5Y'EEme494LC#lr6Mjo9H'^&RX&0)ttPoD_qn'`e45<rWd3e,M3(\"TJW*'EG-4*W^-Y-3-1/"
    "s8Q@)'EGoJ*rr\\K?N<\"ag&?!l#QIKu!<;]l5lf./7K4,'Z2\\hDc2VqepAfmIh#Dp*b5\\7:f)S/<1B6S<FTBtl`rO3\\TDrC#g]-O<"
    "'`chcNrNMep&AJ$f)H]h8,sk7k5V=Y;#b,,lMhCqRf@L1\"TZ17!s$OFd/O7L#lsSsR/[m$3WJRJ`;^5F\"94ScEW8u<J,_h8mf%5,"
    "Zi:40HN2.g6N;rCPl>Cs:]J`?g\\qfc[f14F_uHt@jo<$nqu7W8TE\"okF8n]/'`\\:8]`79s_Z-tBYlN8P>6);7AcI,W>lS+1$39>j"
    "PQ8Q\"r;O;-ErQFGoD`%q<WF<C%0.LN8H<o6RfNNh\\,W?+f)GdOOT:aKP5u6q[f>7c(]_/I%KQA*QN0MUk5XQBGlN[%`VpYRf)O;#"
    "h>\\c$8cY=[>l`padJqVoVZ2GOOoWN%Z2[&gL]DZ!VZ>fX,6+_EM>m;M:B9JU5QC0Pec8JGkPd[G,liSu9`QF=OT2K`,65.PVuTp!"
    "@K:oY&HDe2I/nZq!Wl!o!!&MgWrSgmQ2icB#lnlD_uOQQVuJUT5la^]>QCGtIK3.DS,i<_ci7b[gAbmfSH$P-5QK74pA[>ViW\"K0"
    "X8n@^$NGh\\+on>9!<FVMhYug?X8aLH_#]#c6NGU9D?(4Jd/IVVeGlKIUAofEBE7o0eGiSM\"9)X-k5W-pI/pMO&HD_/s8V`kir0Pk"
    "^]&EXC]8PXTDpeK$30f#HN<d?+p#.Nir9hr;ZE9e%ffo8pA[&Orr8_m]DsVbBE5%29E2I#l2\\g'>QF0lgB$R=-NNf=P5^XFEr\\c3"
    "0*'Z)A,meSOT2Zf!<G[hqYtmCGlL865QIMZkQ)G!nc),[`;dLN@fL<GPQ7*Ob5WXdZi<5i7/hc;_uEg=L&\\FY;uk2CMu_?,.KA'#"
    "G5j;sZ2d#fQiB_Y@K8XnK)klKOT+tS565j*`;^VR_Z9$'8H5mo`;_=fnc/\"WDZH^8_>cb$F9'#T\"ooSBNrMuX7f[3%$NV4IRfK&["
    "\"or68\"9>b.lN$VXV>jd#lMcbC`VtGhM?\"4g1'!43-io;-kQ$)3[/\\bX6iYC1NrPsTHiVq$kPp;:(]fs'c2dkCn,@&#QN/W<IfGK0"
    "8-$O-8cOqR@K:lXM?(Km?i]j!<rh:]5lRndf)Us5492hk^Ala_\"TV3sM$#L55le%fmJhqB9E3'42?1/dG5hXE@K/q!L]:'J62u<2"
    "AH=UgVZ@V7(',EVD#TCo6N=k\"f`/bfIf@=ckPlP%!s.6W#QHFV_uWR5)$$E3<!!s=0)q\"5?N:rD\\cCdj&HRXd@/aO4*ra=`?iQ&b"
    "$3PSQJc!7_s8H\"!<<'3'CA@r3dJdPSpAK=<3<A.>L]@kb493A!6iRVqd/^WQrrD`g<WT)sGQ)=XIJh:h1B0*-huC1aQiNl]!<CLG"
    "^]8c^:B0)IYl>%/p\\O%N/c]Ydi;A6/lhjW[YQAtIFoR3rpA_T$SH-G*2ug2aY5\\_,0`Y,OQiK;Mg&Doili6MTV#O'e_uO`V'EAUC"
    "=9+E_s8PUi>Q@P!q>a4hq>U'fp&BmLZN-d$YQ#mK!rro5]DoPD2uj0`)us(A$ip#!HiL,G9E9594olW'ScE7\"UAl;8\"op7U4ok9U"
    "qu>p\\<<,ksS,ZLhl2S?oB)XLb&HJ=#YlM]B.0-mX(]Y3L/HG,9m/A^>\\H(sq:B6[\\\\c4#X1B>r)=oZ_FjSiTh%KJfq]Dl@?ec7l6"
    "pA[2SciEb='EI7p$NU)(,QKLsj8[^2irEZk63'CR@fXaP,lp41ao*@_QN.j&r;SVS:]PnEWW2_mM#cc<cMfBqq>[/g2ZV>,1B7RY"
    "+olBXV#Y-->6!7T/-#bPLAq2QYlBgc'EEFZ`W'!=OoStl'*)8:IK(>fO9#(U\"TU@ZlMsrc0*\"E@lMhS!cMqYY!!&2_!!/MfN;smt"
    "JH-Pe)?G'_63%#d>l\\U>o`#g0!!\"8EV>mCl;uqOLYQ3kd)?@/E2?5T73<5!;8-\"nRZiEo%gA\\nf@0!e:bPbcJNW23Dj8XN-jo6\\."
    "L&VhddJom>`VrO27f[0%!WX)<6NGa=6i`8J@0\"dV-NH^;;#kJ6%04cThu=u&5Q?B9>QA\"/>QE+Md/V_u+omr/J,eU0'EAjIE<&$\""
    "qYka=\\Gu4$QN*ZY#lr'I8H:[K,6176G6\"35\\c4,ZYl3S]dJpEL)?3q@g\\shGMuNVQaT$,W;Z<KlB)ikNhu<ZVXT&q6q>Y40joF$5"
    "#lr-K0`X]D_uKE0*s&MDX8f[/_>gS9V>k60AcK:?1B=0L\\Gp@EgA`Z'&cem0g])-k1]Vt(OoTe-QN2F5$NRU8a8ZSLU&QM@4os(2"
    ":&f_C;#laZY5a+S$NO0+o)PWdo`%#R)ZQZ6NrTLe-3,Rs<rh=]5QJIsS,g;'56.qe&-,u:;?$n&p&O7T6NNt^,ldK9D#Z!cB`Q*O"
    "0`[.3_#IC7hu?4IF9$=[%f_.]ci:-IrW&Jh/-/':hZ'DOe,TdT!<4JI;ZM(C%KLbS:&ldF6i\\D2MuVW4`;L)EfDi,Uj8QRg@0$6*"
    "s8OMJ6NFRp&ch(o)Z]\"\"\"TZRA`;notOoHL'*<3JHb5d\\)^&\\!/U&K38%fj'<\\,YRiPQ-(3FT>kL/HF<#h>[`\\kl935O8kRH/H?1Z"
    "f)KaijSo8\\-3)g$n,N+^\\c,S/n,N=dhZ%$bA,o.\"DZ>t%H2of&9`?sNkl2G!3rhMGJcMJE56.JZAH9+<li4$c\\GpUL6ND6/)$#0e"
    "-NFh\\j8Y;BGlJHX2ZR%^2uptum/@4h3ra!qWW5Kga8aimD#i\\tFoOu3/-*!WpA]gF-32m&4TI#4T`FT]e,EDJ63*k^oDbK`>5isN"
    "('%P<\"9@oj?3#c\\]Dp4W70(p=4TJmjAH*2?GlZIrklA[&g]&Q#9E-+8P5lg-DZ@ZUYlC<phZ(CkJcKNd<rc.uYl@l,XT$KE-ij2E"
    "O8s%rJH+*uDZITQ63,g@<rb>^*W_i4AcM9!ec7N,1&l%h<rh%V`Voi;kl\"`cpAS%krr9_4N;dVna8i^L$ii?h=92Y,jSrooB`N>V"
    "2#uD2q>[2ir;FP51]XEQ\\,YCdjT,)U`VpMN.0)R43rjR+p]\"_&G5j2pGQ7^CSH)^j'`VYC<rgPHVuRk=70!u#)ZVr!Du\\ksB`Ok,"
    "?N7>3C&k=8iVsu\";u_7F!!$s:\\c3cOci,d$X8r+s.0'kYNWASLV#Oa$IK.Lj('$u-f)GjQX8][0[K#Xoh>[c]AH;i4^Am$hc2S.O"
    "-NH:/n,C9*(B?`$9`UIZ=9'rQ'E?>XJ,d\"Y]`33V%KN\"!i;\\B/bl@YAD#XnE*WRSgo`-rNC]LC6DZ2?jnGg9&dJt`rD?+8Hf`3u2"
    "$35AOJcHqnaT\"4!K)c&UUAuG;\\c5J*XT+RdVuO%%7fK=c>QBuf<WMdlFoHUcErbA&-3)j&bl)S]\\,_lqAcNJE.fTSN5l_#eG5l7V"
    "i;Z1E!s.3Vq#8eCDuXPP55aXE!rt7[2ue1()Z;Yr\"90nN\"oq^(pAMi.>6,rK,lkd]1'%IX\"99JBVZ4.*joE!mOT2H`lMh+jg&TP#"
    "=T8:!Xo[AYeH#IGr;S5HD#dT9K)X-s$37g>;?3'a!WZF'<W<d7fDebMJ,aKg5QGKu;#n9/H2fGrb5N(TR/VX9m/K6J_uMXqRJuLO"
    "D?%KPe,[bn_>e9OGl[gC3WKNfnc1<CU]7+hmf<=eV?%5.AcK7>^]*-l7fXb5F8oMG+oo\"MOT5Xd-NDp%YQ3qejo,5\\J,W^Pec3hm"
    "JH5cOhYp=OWrM,ZhuC\"`rVt=F/c_UFn,DqY%K@ILWW0=)Z2d2jPlOqe'E2tO0)eTE!WSbk/,c\"<YQ16orr:\"<63(QsMZ9:K702fV"
    "f`7fJ9`aAUMuTURmJk`:k5H%p*!$3C\"TXJ]ZN&MVVuZ#[YPoXDN<%N/3rgE($3?Ln2Z8+*lMl;2MZ4OnPlG.k?3'm&dJrk;ir*3a"
    "?iF70f)Hrm,6@Z@^APA<s8=tWZN.H6o`%#Q%0=BH6N=k\"mJ[:gq>LKs6NS80'*2qMOoOhKNrQ`lbPp,p_uGr\">Q)56>Q5WB\"96:;"
    "?iWk\"49.2=$3>\\Xc2_ea*re_1#llRW<<2gp%fe`m3rlbjZi<>lquDHN.KH^Q7KMiU;?58J7K@3'SH,2Z0)m0t\\Gnkq(]eOTp&BOB"
    "+ojG\"JcO:\",QP%Ja8_q8'EC&kS,]YkQN.6kHi]?/CB+A9CB5FU.K<rZ+TMrO\"TTVE>Q>98PQ,P$'*.%k&-\"?a0`Zb(YQ4\"i+TU$l"
    "5QG3mRfJ$>nc.kR=odO]K)h2;o`+%R[/f:fT)V7Z0`Macir9VkVuMALrr?+##QQsek5Z>\"$39Akj8U;'5lg'Hd/OFR%KYtt9*\"\\c"
    "ScF!7.fi'=f)?rq8cU+:q>YL9XT4(U^Amj*IK3OM8H2Ne!W^jP.0-%A&-22!9)r]+H2o>mK`?&l%05YmQ2^^]mf1r?!WXhR_Z+fZ"
    "MZ.,d%03d8c2P0Pe,W,Amf,`VFoX&o+TO>!'*&mMec-fmK)`1XFTD.8=9'!72uoEI@K:<HaT\"7#kPnce\"TVO&49.#7>l^8lFo[X("
    "-ij5G+oj(mQ2hj(7K@N0H2sW:;ZN<edJoC0R/aSo(B,6Qi;ZCL]Dk+r=T?#5JcALG)utBd9`O;U<WFHHaT)#7AH4^j7fYLK3<2\\P"
    "(]]Zt`rGQ.R/h1+(BEn'a8bK*GQ<9pV#U)eKE$H%&chn1DZ>Xpf`/kg@K78GW;i+^T)[CAi;^4bq>eJ7JcJmPY5c<;n,M_Qm/Lu'"
    "KDtHBXT*VGD?(dZp&=^c_#II9W;iUlaT%>$f`)?[cMn@Sj8Y;BUAraC])W?@1B=?RC]JGS;#`WXGl[C7)ZU$A1B:/Lnc,BaoDbik"
    "-ig\"ADu[<Hl2EjH:&lR>2ZPT5qu=5,&-5l4JcNRc%KP2^0*#\\daT,3<f`9k.@fZ?)&cf'6b5[M%RK2CJ`r9*?W;co!GlNs,irD:D"
    "q#;*0OT8hjBE/>=7KB1`rr:OJXT.qn2uq\\5AH4FbD#oFk8-&,YGlMLY0`Vmf$inBK\\c5J+H2^A8hZ!f[ao=g1aT(W,Q2i'.g],S!"
    "^&KDZEWGM+;Z?q$&HI\"T/cGbN\\,R?HD?\"e[8cR`KXoB1:n,N%[FT*QdX8jdO-3,4iPlQdC;#hjAQ2a#Jg].3N*!!DH9`Y.l-NJ#`"
    "6NM6-aT19!!WZC(<WF6BqYq60PQ*379)hB\\p]#.2MZE)C_#H+hciDDlq#C6kK`CrKJcI8#j8YGG?N<n&)uf^6VuKm\"XT(up;ZHds"
    "li'uc9)p@?0)f>[Er[0[q>UHq`rCMg.faqs*<EPIe,MZ53WD;CeGoXN!<=YNbl=[B_Z&6gpAYO$63%u*!s$+9HiK<0#l\\cB-if8-"
    "\\H&3\"M#TL9l2TH9K`IkJp]#O=dJk6f1B;@n_uHq?E<,q96NH3HUAp_`BE!Pamf,]TpAZ-5E<&u<gAfIu8H=>A9`MI!IK8m;`;bGi"
    "cMrLsiVu7FS,WQjmJjEjIfJI.D#`l$C]GIUS,e`QQiJW9mf+^9]DjG_>5tr.f)UR+r;Tdsmf1-'C]Kn'0*$n/ZN/2K\\c8K*]`:=u"
    "D#RiC2#t\\t[f>mu_u?k>%0&Hi'EF!iVYrISd/`q@0)uslPQ3N?nc+dQ3rlSdnc+aO&-,#tD?,e!g&Kb*_uGMlDu]V4\"9;$oS,b\\P"
    "1B>c$C]FM:p\\m>U3<3XjqZ!Gmdf8J0kPlV([f7KNQiHCNP5kU_56'C;;?2p]QN\"r)p]#C:UAl89XT$lP,lkITV#R_\"hYg\"G-iiu@"
    "2uqY3a8[[jp&@AZ1]cV9^&SK?_uG8e(][>33<3Xk6NGR7\"99SF*!#1%;#i]YEWGt9*WKFFn,MDI*rm\\h%KP_m:]Fo(I/bo#_uRs\\"
    "`;U;HcMnFUcMrh&P5s)2j8S0?C]Hm'QN1\"cJcALG<re`i/c_C@OT9S*g])Hs'EI=q[JtgXKE($3.ffnUf)WPcblHJt'EIV%.K>G-"
    "S,R(#b5[D\":B5_@L]943_>i$b!WX5@kPgA=ZN\"nDmJiUT@/o'_f`)Wcg&E`+U]4a\")$,?hE;s#?c2cJs[/I$)%0.dVZ2Z?UAH(Qf"
    "g&OqK#QTka%0\"*CPlP4mq>Um(G6$%jlMiC8HiUMQ-ii-(p&AY)UAq\"hiVu%@M#WV;K)ZYfYQ-9U2#eHoEr[]ig](ga6N8/,q#:Kt"
    "=TCbf[/\\DONrT(XL]ARu+9--U7K<nug&@<;RfDsZ:]F5j@fQQ/#69AX)?3S7@0\"=IT`<=;k5S<Y%KPYkmJjHk]Dn)p;?,JPqYsOq"
    "_Z46J?3\"^?kl)\\)TE\"$R2ug\\n&-8g2HN4NUXoBLC\"TdT^V>o$EAH8t6>lTZ\\70*)^.0\";fNW8,?$3ABO!W^UH<WMIch>SMr`W$qY"
    "qYjt(L&`S\"[/]Fklht>ojT\"*:%ffi6Pl3B:q>]+I)utWk,66<pJH.S-+9?]e1][:NI/h\"^V#Os)@K2u\"TDt#Q70!Ml8,s,\"h>e8j"
    "U];J9L&K9pp&?B=/HG\\JU]\\1,q#.8o$32^W/c[d/2?3UR$ip#%JH\"j4ao7\"o<;qsZ%feKd*<CZjebqQ0OoAJ`.g+Z,_Z)Xsb5chf"
    "j8UD(`W*^Qkl(eeaT$YjHN4WYP5kmg5QFU]n,A%@%KG/]HMl(eVZ.S7L&^cDB)ka,\"otP$FT0nlXoQTE2uj]o;?6LlXoQ6;2?5H3"
    ".00AJKE!.s[/U=1Zi:F6\\Gnkqec2!:Q2gmbR/cRRV#Ze\\[f;Tl0`OWC[f?d99)qTb56*\\C633AOnc'F+)ZWA.NW<>b$NUD1Y5e_*"
    "8H:FF#m\"N9%fk2\\$ilgup]$EW4TP6WK)aI&/--\"U`;fc8;ZO`81B>)g,QPOX1]TK8L]H$+[K\"_Ur;T\"^\\GrK,_>g,-6NA&*[f>(]"
    "OT-@%ZiA2Jk5XcJBE0+S,QK:o%fkViao=@$a8\\p8i;Wr\\/c^%p%KTZ3o`2f-GQ>>T4ooX'8cQL(1B<+/_#Jc^9`X&NMuO:fR/jGj"
    "df7nu5lf@52umOjH2tJT4TM)RM?&8.&HKHC?iVVUUAn0mPlFba5l`bBiW%O0XT+^h[/]Xqp](0k#ll\"H%KI\">-31FRao<@]hZ%Bl"
    "Z2^Eqs8P%Y>Q>35Y5kBu=TGE#G6!3p=9#c0*WWSJlMhV\"mJfTTFT3Td('*@nPQ)0oD#h]X#QR?p8H>Ia6NC!`B)oIA6NHl\\#QXMs"
    "TE!RD^]-Fs\"T[BY&-0TI9)iT*cMng`WW2\\lq>V`@g]-pG-iiB//caH%%00H0SH!^2kl1ng?N:`>:B3HUG5hpM)urD-KE'[*nc+IH"
    "(]`k$!!&Vj:B2\",Y5]LBBE':Y@fInXhYoJ7C]Kk'kl:GWq#B1M<WH\"s2ZS[6jo:kONr\\ABIK3IMD?/o#df4^p*WXgl('+:4s8P:`"
    "#QR$gZi=_=*s'Xd:B9SX;uhIKGlRpH8,rkq<WM+Y3<3do:]N'Hp\\tR##QUn)M?&S7\\,V'['`^K!M#^9MPQBkF!rrK)GlX63$NS<K"
    "#6=JsIfMJ/@/tr[B)i,9\"TX_cq>YO:ci:HS;ZI\"%^&SoJr;U4+C&m;p_#Ma\\+oiJ\\63*e\\'*)29i;^Unci5Bn*rqo5R/`cYJ,gVj"
    "C]N#cci<J6E<#;)('\"dD'``gb)?=s]kQ!sM<<0N,df0p[:&j&L,QLgD=oVM%+9;*6?iY-FH2pkC,QMfa!<B8%mf,ZT#lrc]*<=sr"
    "[f>+]a8]6A`W1Ph:B1\"ekPtP].KD+%f`/&Re,K[R9E<iIQiDI6#6;13QiLXsqYsIn70)$@D#``!T`CY`+99=Z1'%%JK`Eq00E=iI"
    "*WY^0)$%,F)ZVJiVZ1H3NW4V1@0!5*2#o`<*<6*@&-.1Z_>h4Kb5SC@NrTOfdJn%_rr6j9,ll'e+TDWG#6;\".&cf-8^].44;ZK;f"
    "HN,8k\\c;*tX8grSr;XP4OoKb-n,@8*.KEZQT)Sil:B6a]d/R,GVZ<q#_Z'i@Z2]d_`;`U5.fU+\\:B8?5GQ3-lo)D;^=od.R!<Dim"
    "P5nAYX8n=]q#2`CXoKjM0*!^+jT*-tfDsh.f)>XL)ut6a:B,\\@U];G9:B9/LGQ67oIfD8*4oZ,p`W)&#%KJ*]bl5NZNrV!;FT4o3"
    "bQ%56ZN0q'G5u%O\"9:7X#6F;n#6865n,N=bOoINCh#@ucSH,2[ScG/X9E029+TOe.@/r=g.fWoW=TCSbhZ&**3WN[j:]RNqn,Cc8"
    "1B8Eq/-+9$NrTXi9`TnI&c_V*3<(0%IK/%&T`@1T`;^\\S('\"43f`:(4VZ7e=6NF1e6NFOoSH(DFs8OSL=9*%8h>`uE&HGl3m/JC5"
    "_Z+-FIfN+@PQ6C:gAg142unF.BE-BZ-3,e$UB!a`?N<Rq^]0;ooDhMa>lU]$r;Y:H-ig:I\"TU7Wq#A>5q>W;P.0$UQX8b<_oDa@A"
    "d/RANf`'4smf+p?+TV*5g&J_bQ2bV!*ru*9B)h9!X8gQH0`MFZXoB.9WrIqV\\GkLfi;X)`GQ8KZ^&Lb)_>q%EPQ2^'ir?FdY5hc,"
    "IK1\\oLB*nGI/q%^2ZF$_%05DfFT6smN;tI/d/Zc</H9Da^A\\uMZ2_oF8cODC$NMCO3WFI*I/ltA2ulkVQ2aka4TNG#U];Y?PlL:Q"
    "/c]nl;ue6F.K>h9PlDj+bl:65QN2pCU&[1Q7K>dU3WSOI,QO&.k5Q4t^AqgF8cL.;c2XL<H3!\"*'`Z#L#lpe$rVp(%5QGg)kl6J="
    "/,u^Nbl5-P*WS\"t!W[-=;?+</T)L\\L])WWIC]LmC>6&C;%03I/FoV^Hl2IR[!W_-Yc2SgbGlOZ@ci?i@*rek54ojsL^]9l)df1?f"
    "S,e!<nGhJI8,k4A!WfM*lMj!H1&u@q-NQI3AH*VL\"oppgYQ(U&>6$DYT`DP$'*$AZ]`30T0`S-P/,tD)H3!jB(]Qc#qYq91IK43a"
    "8-%HFc2YW[[fE<*UAfoJ0EA*P_uD4e2ZI7d>Q?V^%0$M2rVnJMeGq-\"^]+T>MZE5GW;k6Dmf*k!/HO<#oD]0uM?)Z:df;$$<WE!s"
    "!WX/>R/]8Ko)G-YJH4C'9)k=[C]@H8U]9<Qn,AgW8cSA]\"92@#E<,e7nc1-=SH-V.`r@IeOT91r!W]S,UAbGurVrbp(BCK6jSm'r"
    "'`PlH0E=!22#mLU])OG`70$3dYQ886PlN66@fU?H.KH[P\\cCpo+o\\tL0)Z[f0`\\rf4oj+4aT4g1UB,33;u]Mkbl*S%lM`dEIK!aT"
    "D#]+fn,E@cZ2h*.O8kIDO8r)TUAlbEc2RqISH(5@#6=)i(')2N7KC\"!/-,GEfDdo3s8VrqA,koqrr;EdaT!(V[/W/eXT-HD3rlqn"
    "&HLbh%fd(>3<-hpEWA3%\"ouI=!<>pq=oaigQ2pj_l2=HZGQ5,P>QE%KQ2n`$&-2\"q7f_'=Rf>nY8HA)Vdf2r?CB*Js_>`*eYQ,^D"
    "S,Wot+om#j@/q)DnGf'ZqYt7/kl27qh>ca>A,tfm^&Nfd_#I.0;#hpD6NH?Mdf8P249,NbDuZ(&@/rIkoDdYH1&rX$<rarTdJlQ6"
    "q#7r+]Dm]fnc0I+]`:=uSH.UJIK0u\\FT4<#n,F+&q#;uISc@(:p\\r\\B!<?s9PlL[],63;p4oci.h>^d\\'EC](fDdT+li03M#Q`c]"
    "f`1gJf)K4[GQ<6o-NN*)ci<>2m/In&O8j\\06i]gZpAY*m6i]FO3WKusQN)X<.fY2%q#>I:[K%]U8-%6@GlZFq@/q;JRK#PQ-3-a?"
    "pAZK?RK!p#4TGB[!<DclO8gO,\"9<E@nc'O.nc-l6\"ougGC]=V>Yl>aE2?;q?%KIdTfDdu6F9$=]`W,?*i;_j;g],Ou]Dl[Iir;LK"
    "mJe=056+%N('&1NZ2_N;mJa`t'EB$OM#]R:4TN+o2#tl#9`P7qjSo\\iTDr*q%0.jXWW#NiYQ#mJmJjKl56.&Mci7AQF8laNrVsk:"
    "5QJ1kU&R4Tg&EE!<<!($1B83laoA7<MZ4k#qYqQ9qZ!/fYQ#UCnc+OITE\"H]0`]Ds`W&j:lMkPu<rZn7=T?VFWW*,%$NO?1\"oo\\D"
    ":]Lt*+93D^@K5Qkr;S>Kk5Slj&c]ZGA,e+\\T)e3Xk5Pbg]`6%P3WKHd1B;Coh>cj@AcFajE<!NLa8k<$ec0[ik5RXG6NBd[*WR)Y"
    "Mu_6)MZ=t%P5jPA/-$mp0*&N^_uEO4EWGJ+Y5_<!bl8+P\\c?^Mi;^(_p]%f(NrUI+63-6Lf)?<_$39_unc'.#4o`D!cMpH93WOX0"
    "mf*q#)ZV8d1]UVX$imC/o)B1\"JcFp52uqn:_Z*U9h#HC7-ic%'jo@XHdJk<h/H?FaScHA%'`_)2O8fRf'EIS$,QPX[B`J/6gAahG"
    "T`CJ[)$#-dXT&q77f^'u70#jYEW?jT/H@*tr;YXR:]LUu&ccJCrW$I/)?\?3+$33NqU&Rmg%0.[SdJp'C(')V[@/uGiL]9sH'EGN?"
    "#QT>Sci<S9X8a^ND?\"t_dJkTp?iWt&BE5OB=9$PF2?5l?q#<>S=od^b@K2hsXoRS`IfFZn/cY8>q#<2NWW*)$cMtuc6i\\>0@/q5H"
    "6N@SrgAc!h1]WC5N<#sY2ul\\RiW!ltHN&^\"ciDu'g&INAV#Uu*mJln[h#Gk'P5kpj[K,UmJ,cYO!!#FfScA$Ujo<R)I/qaqpAV8q"
    "&c_n3Rf@4(FT?mj0`WBt70\"#%k5S]ejo3U-PlGn+9)q`fI/iL3j8Z7]MZ97IgAif*[f>dpg]')1-NG\"b)ZVbr0EC_ED#gsDCB%<6"
    "#lr<O]`)mNV#Qk`K)c_g!<@uX8cJqoM#_8j!s$%7b5gN$j8Tnq.ff;CVuQ_qoD\\mm)ZZ6)g&D]cgAh*NF9&lOO8p4\"p\\plfT)\\Qa"
    "IK8F.MuY1)qu6g\")Z]C-O8rbj6ND0-2uo9Fj8[:&e,M$#4oiD!HiGDm\"99SE1B<^@EW1@c_uL/Fm/JI6)ZY!\\])V$p'EIFuq#(j+"
    "G6!*n#lrQV\"9DI%fDgR).f_4&;uhONWrHW0\\,W?*f)Q3Z<<2.\\O8n2=8,u'X)?A+`$31e@>5h1pkl3.5O8rekkQ$#21]Rm`)Z\\(^"
    "*rmA_HiS9haSuVJnc/%W]Do/:mJjNmo`'XFlMj$JG6$%j:]R$c<<)Fe#6,eG)?\?-)U]6b_rr>doYQ%W&9`R<Vd/Q<0QiN`XLAtBV"
    "dJtm\"3<3\"XR/Tn^VuJ:IA,rG*jSqOH63%c$cMo6ll2Xlc&HI[gV#O?nMZ9OR\\,WB,f)GpTYlM34D?&8fqu9(cmJOm$ZN.?4GQ0Z'"
    "\"ou::Zi@uDoDdYHiW&iUGlVCUH2kDSOT9\"n=8rd2!!!0&IK6VQScG;\\`;`^7DZFbVf)V]Jqu85J])VU*rVs>,9)qii@KDVkW;\\[T"
    "]`?=X8,se5&-2>%M>rJ6l2Orf`;fB.AcLfjoD_Sd4oc)o?iPWUp&Sq/g].'KcMn.NGlNs,[K-%$NW/kUn,P]R>5l/7cN))e2ui7E"
    "0*!F$CB2]\\C]O&+\"T[`c1B;7k5QFCUC&W#MrVsA+V>i%G6ibm>^]3<n7K4A.;#pXt`;`.(;u_sZ\"91[gRK&fW6N=b\"l2O!K*WSY0"
    "ir;FJ!!)ip+oq*3RK*<e;ZQ1a!s$LDMu_*%#lrl_,lp42(B<7k0*1A<'`VD;2ujKi$31,-h#SZ!K)bcKScI[JIK5?,W;iCf<r_sp"
    "(]VGR;ZI+(TE$)6-32-ei;`iYgAq9R^&VUAM#Z',+ob(7e,b=*LAt?UHiG_uB)Vu856%S^IK:hsjo43<T`E+6=o7jkdJbs&2?,`<"
    "=ob&jp\\s%Mdf4.`rV[r?%KYJcTDt/T>Q?)N@K2)^HiA'd!ranRR/btB?iYTT_#186P5oM$qu-]t(B?>mo)8gnq>T%Ho`#U*,lg42"
    "nGgN.&cc_Jq>\\81ci8n&)ZXUPZ2Z`_o)CHFH2fJs,QQ$fIK8X4WW/gqDZEB0eGoOJ.f_a5)?;u$k5X9;7K;uZQiF&b?N<k%5QG'i"
    "/cbbJ\"9?UEo)Bg44oe+Ra8b9$h>aVW'EI4o6icZT%fk#WiW\"u<2uk9*56-cEQiNQS)#tu`O8m?%li4En.KE!=W;g0('EBfeB)qr2"
    "*!!\\P.0/-&s8No9<rbtqYQ)K>:B3NXnc(NIq#B+K;ZG,DYlB(M)uos=)?:?LcMn7Pjo;dhXoCfi#lo2Mli7\"bOoNu363,[<jSo5\\"
    "q#AeB*WS\"r*rmbjlMgncEWEoT-NFk]AcI>]g]*W?,63c(!s!KE2?49g@K>'\\$NMLR('*.i5l_Z#mJf'EB`AD>/c`Qap]&#.!W_il"
    "p\\qo,h#@Z\\o)Ek43<2DHli53/9`X5RLB\"CV+TQZc+opg+QiGnAJH,9Ah>\\]\"r;ZKj!!)Kf3WK<`eGo:C;uiirDuf)$:B0td2un[4"
    "+ontL1B8Ks-ihm!PQ1dc*rm;]'`dq,C&m`&h>[rb)$!#(6NGL5Z2]a^e,L3ag&B7rp]&;7o`%>Z%KI@Hf`.oMl2U)LlMh(h#ljr*"
    ":]M72V#Tc\\f`0%m8H:[L4TORC\\c@ilUAs?TZiBh#.0,/'YlF_&56%V^:B6.M('%J;*<75_gA_`a&cchM1&qLY56(]amJpo#'**O_"
    "Qi@'dM#dPT?iZ#`NrMcQ&c\\$o$il+`bl8IZScIaLdJk`tPlD*kKE!>\"i;\\?-TDo<\"'E?_bSc>YgqYp$bk5YJ]Y5`#48cUFC!!!W3"
    "8H2oop&ED=qu7];2urmV&HI\"T9`N]D1&hR\\E;qNj%05/_>Q@+k-3#RtCB.!-?N?GnP5lp0o`#9umf1`8k5VXb+9)`K0`XH<U]4Ks"
    ";#hO8HiPSq$icdtp&EqMGQ/cc(B=sGAcS.s[/_*F/HC1ud/T%):&nW$=9.XdjSs&rn,JOMU&`jG,QJ,N)$\"s_LAqP[qYu!EQN)O:"
    "&-*IG`W%1`k5Q+qSGu%Y7f^g6YQ+k-kl7dbHN2q';#j8hQiH=MT`68:ZN&AQ3<8RKS,_.@CB,[]f)K\"Ug&DZbK)koNTE+BZ&-2D'"
    "%KP#Yi;])C('%A8LB$!-T`9H@)ZXROL&_M[%KI\">p]#R?`;aBKfDf^gn,N+^1'\"`_OT4;>ZiA/I_uCbXgAm`D%0-e9ZMt:4Z2`b^"
    "E<)F,@fK1'^]4?6ec3>_Du^(BXT'gOl2NL=6ib:-#ll4Na8]0?PQ.0QRK,kY;?-n$:B,52hu@j\"^]6q+0*#/UQ2e,hnbj.%*WW8A"
    "k5RaJQN&W=ec42\"kl*F?^&Rm.X8hbjYQ#%3mf0Hi9`R*PbQ#]abPrR_\"99hMK`GH[\"TYe-YlEnd.0!ELp&?iJp&D8rci;Vrk5Sok"
    "\\,SMiErabjI/kPnk5VO_h#H10VZ=C1MZ?u^HN:JQU&R4T63,d>HN7ISRfQCe<<-J.WrHo9+951;_Z4HPqu6WrVuJs][f2`q(]^c?"
    "AH;9#KE0m/XoF.U,QHErZN%Q9i;^+_GlO01a8]fQrr4kVZi<u)^&SZB6idl#;#lp_MuGj>qu=#&p&@\\c(BDYYIK4NkY5f[F,6>=R"
    "n,Ejt,66^&8-&,Zo`/Y*7fZ'[R/c1G]Di?@9`VEuF9&$8Sc@IEDu`T4MZ6QSL&_th;ZJlX?3\":4Du]D.0*\"fJ*<97CYQ&#1EW=kp"
    ":]P_?WrMVhf`*?\"^&YtL/-&WLZMmDq70!Di@fS7a:&sY\\&ch:t#QTb_QN5)+eGh-$V#L]#MuZ]S8,m3&@fS7aRK(\\8.fU=b[/Z3g"
    "fDclmj8V\";6N?!C*<3qTGlX?7N;l`Sh>aAR1&`O#*<9pV\"TZC>D#\\_[JH*^jhu=i\"[K$7*0E7+5R/cs]8-!]1PlXAT+og-n9E=;V"
    "1]ZM7c2_MY$3@O7@K<_5B`QZ_!<BJ+OoWB\"^]0GsZN.92J,m7^aT\"j4RfQ7bp&@hhHN;=jK`L!/W;ffsec=A',6795_>fYu>5u_E"
    "M#Z**GlT2k)ulr;_>h4KGQ;sgYlB+Oir;LI8,ml9#m'Mq<rYkoHi8ZuSH\"0@L]CQWIK2\\5_Z)4g?3%#+=T;.rhu=Mm3ro3YcMqnb"
    "HN:YXYlE2PIf<+COoP:Z/c_gMp&HB=cN#Nr\\c.0YQN4Dm^]+H;\\c9>CXoBIC('++/h#H@5Rf<$\\ci4UX\"9?(7(BFI6?iLlAC]I32"
    "/cTMbL&_)N_Z&p%,lkRWXo?ZHr;`Dgmf9Ql])S/tIfWsW49,Ka*WU<_p&53tQ3!*Jmf,$BdJne!8cSekec0@ablOmF^]7sFN<!Ph"
    ")$\"dZs8PFc*<9pW\"ohX(DZ:CN`W*1B5lNP=?N8OS+ojM$)$!Y9`Vq:cU]B-Kmf+:.f`\"5;C&a.l/-+0!s8RHGnG\\FF*rgH_8HF;A"
    "%KiR+>5q_)qu1\")4oN_-XoQQDaoAmN4TY6VF9/!48H>+[N;k.%MZ8D08cDWdMuY1)`Vq.aJHH2Zci.5N#6'S^<<\"!@;ub)@?ii[o"
    "]`3lj*<!;G^AZ4Tl2HP;9`TkJ,lL[@R/L@l7KA#:)?(-H]Dm`g8H<]0ci?--0*(VDl2U2O%fdmU0E>J\\bl8R]7/r,E;?0u&)#l5h"
    "MZC]rT)T6\"%KLJK^&S68gAq9R:B4&g*rm/X-N=PU1]Z#)5l`qG@/qeX9*\"/UmJhn@)?\?l=\"TW!2+T]@X1&msI*rq].rVnt[GQ3?r"
    "q>\\G6!WYjn<WG>a8HH^-g&CgIec1L+;ZKAhrr4AHh#BhD#QLb'\\c92?;ZKGjDuc7*ao;MEV>oBOJH2,<&-)5#+94(qG5tkI,QJV\\"
    "0`V7T.0)+&%05>d\"TVg-/-(_2!<<*#T)\\uo[K/,`^Aq45VuQ&^rVcft!rrl4li.Lr1B=9P*WXjml2]62(B7S=)ZW/'QiG;/*rp3Z"
    "mf3:dRfCS3S,cLgM#[_[-3-sEp\\u!/hZ%m%&HI:[`rAO/0*(hJQ2m<P)$'=/'EBW`9)seK.KE-BUAo35qu<Djq#:a(_uYMke,TsY"
    "(]fd\"G5i'Q#65)2gA`Z'iVsu\"%ffH,56.tg+TU!k(&q>8mf1]7DZC=Knc*J,jo5Ve_#N*fs8PRg3<AOI'*$beUAmFXh#P4j#lpRs"
    "<r`-ug&E`+XT.Sc.f`KJf`+2:3rnUH2ZW^SeGn5'5lciB!s#5\"&-0KG>6+$iJcLf1>lYcCUAkDt_Z)^u\"9@'R56%#M2ZNUQnGaC+"
    "=TGZ*5lamaZN)!Ep]0X[-iiT53ro-V:]U\"b)ZQZ6)#kl](]]g$j8Uq9qYsq'qu.?2-NDQo$ims?VZ;,F,65%LK)bBA4oe@YIK3+C"
    "bQ!:r1'\"NXSH!R0BE7])S,NHg'`YiG,lgC7m/N+H.0-.C!W]D'R/[WrmJnX81B2_%IfE%A$NRa<JH3.Y$NM:L4o^`Hjo<X++93kk"
    "7KDKKI/kVpbl<b))upiVB`A&4;ZM^TcN\"+JZN%iB6NGm@I/e9f/c^q4&HIUdaT$Pc7K4h;6iWSR9*$^H#6@'hCB1gCX8`h53WL6%"
    "kl3pJbQ%P@5Q<VAqZ%oA0`U,4huDm>BE2uP.ff2@\\c;C'('#-O;u]#]qYr_Z`r@(\\B)i\\Jk5Pkjqu88J/cQ[g&HH/<@K;8cnGq8B"
    "8-#ppC&f4RZN!JrGlW?o$iju?<;ut!OT>pl]`@'lDumuZGQ5qfn,Emu#6@!g`;fK0W;lMi5QG^%B`RT$`r=Ed;ZDLO$ijQ5`;ol:"
    "!W[fO=9&s65lc31NWAYM:B*T\\)$&h\"WrFII$38f[k5IIC0EBl*AcNPGG6#,P&cgD\\qu82H)$#0ep&EkJYQ/nH2ur(@K`<_+62t<m"
    "'`k34W;nsZ_uCGOEr[6]kl1tiRK&lY62mSX'*&^I(B?GphZ).+lMc#-%fh+ZV>l5L,6<Jsmf2PNSc?b16iT.G7f]dn5Q>9pcMrLs"
    "o_t0WC]EPq490F%f`1(51B>Gp^&PbEdf5s?c2_8PM?&M6ZN!,h70&&BSGttV2?3dXk5OuPE;p4EC]GUYF9')U9E7'Q\\c3lSDZ:CM"
    "m/;//eGlrWVuJ4IDuf_6mf/^TO8uTeMuT^T+ortir;L%&,66[&>Q877Y5b$lZMombK`IeGL&gE:K)iaf\"TYh-C]E2iXoFaf2uk*&"
    "SH,Yf-i]tBg]*'0:]QUXYlUj(oDaUH`W(eq$N\\cWCB,.NlMo'.pAYI!6NBXV0*%.8Ac@2[:&fYAh#E<4Y5a%QW;rXkoD\\mk.0/l;"
    "iVk5*@/iIl1]@LW1&p54YQ*ng)$&^sC&\\D=)$'U75QF\"Kj8VaPNW8GHK)eIDMu]\"?ZMu*K*WYd2IK5Q3[fAPkL]A=n`W-VO6NJh?"
    "CB2$I%0'i<c2Tm,K)a:\".KBkW3WFL-jo>;[bQ$i,cMr_#ec=\\.eG^lr6iXCjb5I\\,$NNs'dJq#^o_n(T#QNET2?-#DAcUrn?N90f"
    "l2M%iWrF[O#68K<Er^7]0`\\BVKE&dga8WFGSc/lp4o[YE?N>KSb5_><XoJ>!QN/B5>l[@pX8d&:S,YVM&cOlmL]B\"+&HS-sVZ/XV"
    "Sc9u8MZJ>,a8`OF]E+f.R/Xu&\\c>5$IfJ:)jo.4>Yl1<rXT.Vc@fLrXa8ki3BE38VE;p[R=T<pOD#jnBPQ7Z\\X8`G,=okf,3rgZ0"
    "LB)Z#E<&?+2uq,$V?%5.J,g_mr;UO57K8/DiVusY^Ac:ToD][.:&l%.V>o6K$3:#()$/jtSGqUK3WL-#*<&&\"m/L#d3<'Be7/hN5"
    "f)@Z0[f@0D:&dN\\GlX94?NA^X$32(H&H<%9?ifBg+TQulQ2b.k2#kbuAH8.uYQ-9TBE1^+0E6D\"$NC),m/Rh#7fOh9#QK__-NE0+"
    "ec+A);Z@C0*!(Ke63#R:&caK_IK:Ad_>iQpPlK)27/fXT!!&hqn,?AfXo<MEHMu4j1B:/L%f\\?d;#p^u,lkm`?iRD21B/^%>l[t,"
    "CB82Kb5XL',lkj_6NA#)6N8_>YlD'1?N:rDec'[j&HH,:Y5b^+;$4B0/c`6YI0/1'r;WDkMZG7*XoK^IO8g$t_u\\]n$NKMlVuJj["
    "3<%e78,s;#>5u\\CPQ%Q^U&L\\]@0*S370%`7SH5Ga#QRU#2ZNUP;u[p>`VsfYQ3#h@Duh6a;uTo!$i[%)rr)`o:]<'K(B<RuV>hb<"
    "A,klnf)HEa5lbHrr;\\bVF8u(9UAl87J,bH-/H@j4Yl?uh:&c[C#65S@kl2.n?iVDO,li)f#6;75F9'5Y<WM^j&--AD@K:NM#6,)3"
    ")?@q[&-*sU&-*sU1&ut-&-.UgaSu_M)$%YU+p(^D#lk_@)$$K4DZ9e=n,ECgfDj%omJe++[/`;h@f^-@ec#XNa8b`1s8RcQ<<,Sj"
    "m/LVsSH\"<D5lbp*?i^$&J,lJI(BA1L5QD/lG6!p.0)s;uP5gsNF9&EB2?4-cqZ#OS*rlZJrr54`;ul+^70$'^k5Q7u>ld\"eciIn^"
    "\\H)=&D?&bu:B)%/!!!6(f)Ok31&sN=,QK4m9`TD:B)h`-'EHke\"TU=Y@/q&C('#BU-icL4!!\"kV<rh(V1B;Fq(]a++3rjm59E:U_"
    "bl4dF]`0,TScB/u2#mp_\"p\",l5QF%Kp\\tR#$ihUT*rsjj_Z*mB,QSSZO8r&V*!$$>MuP\"%3WBNg:B2mFkl1tic2X=7@0\"LN/-):@"
    "<r^hP!rs2=1B9H8;ZQ7c-3,7j@K7nYK)_kN1]Xl^V>jm&dJmhZ#lp1h*!#1%m/@LqoDc9!>Q=s.Du_9dnc'U0\"98N(n,Koto`(`e"
    "-NF_X&HE+<)Z\\LiA,pEGHN6#)lMhFrM?!8K4TJ.Us8NQ/C&bmH2#lM6oDbch9)t\"Qao<Ud;#cm]WrE5&_uJ$^\"p\")kgAg:7@/it%"
    "\\Gj_P])UXhD#gO7h>]_?f)?Zi9`Xkc@/j:.<WF9Cec-use,T%?$35e\\PQ7BWO8i)X('$]%g&L16)$\"gZkPs99&-,0\"'EG98j8VFG"
    "d/SUqV#N\"Gn,N:bFTIm1Y5[khV#MG8L&_>V_>kk^\\GqKe3ra$s>QDS>d/Os`6i[>i2ZWjW7/mu%=9,B$XoKFA0*!'oKE)A[q>]:N"
    "/-)pS/c_UF'*)#4-id?M-ii-'S,_sWkPg/7?3+R:?iWk#S,i*ZWW4dS;#hg@df7Ghbl:ZCLAq5RCB.<6\"91ObqYt\")cMnFUMu\\Y6"
    "a8ZSK5QIS[FoXi/huC%`?3%S;+oq36ec-Ke>l^Aoqu3)bh#B;53WNOeaT12t1'%(K.KK#=kl4'O.0(\"^p&FL[ZN&VZ&cp2W,6;BV"
    "\\cDX.Z2aY\"FoNK_3<2AG#lsf$8H@6?PQ0P?!ru$qn,M)@j8VOJT)^&8U&Z;9\"op@W/-%L,1]UbZH2h4OC]Bq)5QJ+j_>ha[q#B+K"
    "5Q:-On,J:Frr8#Y/-*fl9)u3rs8N'!UAs`_KE-&nf`1sN_Z/Elh#R<P?3$Mq*<==`63%;lhZ#M7n,GBJ/-&6AE;u1&56.GXa8[Le"
    "?iYl[L]=4N\\,Y4]IfH)@PlJQ!,QRT=8-%KGoDcQ*ec.l6SGs*#7fG4EZN\"D7qYi\\[li1,fYQ*tij8[^1-3.raM#UWYWrGlq]E%d-"
    "!<?1#dJm)E,lfLs\\GpUKR/[9h7f`>a[f@KM!W[rT'EHAW9E9;;4TFXFlMo0/KE$T)_#JZZ2?4*bQiS')jo7@AaoA\"66ie)'hu4&b"
    "J,`RM)#u;j,6(O@ScA'V]_i3=FTC>!+95\"6WrVtqk5Y2U2?9]VKDu;Z3!%,#PlQ[=_Z+'IT)VaiRK\"l>3WV2?SGljq)ZWh;B`J,5"
    "8c\\Yd-33Z<bl=dE`W*jUPlCme]Di!6lMl_@?iWn$`rELHkPu(lEr\\Z0BE=\"kR/UUqnGb!=OoM`e&HC#T_Z/6f]E#JA%009*;ulRj"
    ",60\"i$33Kq8,jY3g&OA;R/dEjli0*Ko)GZfdf2u?^Afbb&-,K+-3.]ZGlM=TBE6ohEW8f6ErL(Y^]/BU6i^Zr[/\\>LQiG;/`rBlU"
    "RK(M3\\c=&V[JuHj?2uk`V#JC6.KF,_?N5BQkl!@=*!%SibQ,cbG5onhQ2a)Lci:uabQ!q1B)b*rY5_K%!WZF)FT;[Ici,3k-3$L6"
    "VuI5,$32@PY5j@YCB)QYMZ=@i\\,[<F7K@u>`W*mUk5X-8`r@Lg:&pa^-ijq]'*/%2FobeGM>o:/ZN,d]PQ((OA,re6f)N#U'E@n."
    "HN/g$R/e*()uiY5h#QX<\"TT;<B)jXeXoB(9RfRR0;ZK5b]`/ZK%fj$<HN/<ls8UdPFo`!O!!%TN3rgl5X8oj3;?3p$\"9)[-d/QN7"
    ";ukDJSH&3\\bl?Aq[f:^T*ru?\?*W]CC3WK<`I/dLQb5R%n&-*LH,l[Q<E;tpu1B<^?)?C'B0E@OA0EA!MBE2uOhu>;/IK/@-J,igQ"
    "T)[OEl2R=VQ2_<nb5]<Yci59kE<%!ZM#W//o)F7@=TF`eSGu:`i;]JMaT$G`'EC,n5Q>R\"bQ-r-W;u\\nU&WdG,68e`\"TTbHC&crg"
    "Z2W&K.KElV@K4XR`r<mV$3).K>ldn(,lTOtoDn4W6N@Jol2QhEg]'M>3<9rr)#u8g1B8'fPQ$sOUAolD[K*W5_#RjCQiD^=nGgB+"
    "#QQ+L_Z.FPmfD#?p&<27J-9*W.feQ.Z2rGQ1]RRW:B0,L5lmb[AcM#r!s%lmnbm8'B)prjJc?8\\7fAqZ@f28e3s#B\\eGd&W:]]h\\"
    "&-1,Y;u[=,hYrN83W>EI>637QV?!+bU&N(2FT&uRiqt8++T?`g(]\\(G$37mANW0anUAlM><WMOel2\\[#Y5d5Uj8\\WKA,plTm/OTq"
    "gAf=q#6=JtD?'/*5QE)1WW.)@4THT)mJm1dB`S25n,T'[^&K#O&cfKBP5dlL<WMOemf*t$K)c_gciB^=\\Gnbnhu>A1$ik>JC]Mc]"
    "hZ$LSKE'^+_Z)n%ScA$Uf)PaLPlE]C+TDuQkl;Ct)ZTO2)?\?]8[fH+$qu>^Vq#@u+(]YQV#QXJq?N;&G^]0T\"?iY-G=TG,qHN<\"("
    "DuTt@K`;\\c0`ZM\"f`+,8)up*A.fd$XDZKh;2#qClnGdJ-[/Z3fli7k&M?)$'9`Q:9SH'9&('%,1f`1I@mf1r>!s&9!*WH*>;ZOW5"
    "*rcfP0E>M\\8H@3=&cdpk)$!2-%0/Bg)ut?cPlL:RZMuc^5QFjcB`JVD;?4o?l2Mk+C]=qGAH9OH<<+BH*WQKH2#uV8E<,;([/UX:"
    "2#p\\WYlAeF;?/*F3WNCaA,tQfJ,hS0T`6tO$NM@N!<DKdlMp)JNW0%[`rC&Y?iM>Nr;W#]\\H&Q-(BF..3<3:aY5^!PPQ.rgqu=/*"
    "o)H`0.KDF.+onkJrr:.@s8LpU_uGVo-30tE/H@p6'EBT_.f`EH1]T91I/h\"^@fXUM]`1n1&-15[;ZNQl-ifJ2;?/!C=o[piMuRMl"
    "1B9K:p\\q;p?iO\"'e,N>G7f`Je=TH,8+TKmi8c[cL!<>pq])PM*s8RlS:&sAS&chq2KDu2Wh#BY?p]'FV2uhh9;?6^rX8fL*huEQQ"
    "!!\"VO&-/C(d/V,c(]Y$G_Z0Z970(a8<</`m$NOr@E<*NK`;e$\\df0LOcN&.hWrO@EZ2\\)/1B&O!aoL#mH2ff'\\Go2%f`9Y(561$L"
    "j8UV0^AefGk5W9t;ue?Ip]&542ultZK)_bLQiKbZTDoZ,XoCH_/-,PGq#;B87KCj9i;]&A=TBoO=TIsmIK)5+fDiD^7fX&\"$NQq$"
    "2ujTlSc@UID#d<2m/IOqnGgf6MuOOm55ul.JcO$pY5bF#bQ!(lI/j<K&chq2gAa\\D%KHe8dK!PQ=9)_/li3%GBE6]bq>]j^WrVno"
    "2ZM2),l\\2Oq>[>lZ2jUup&F1Sd/U!C,ll*g'EF9rX8d8@\"9=kj[/eDN;?.%'JcJmQScI[JV#N@R\"TT>=63%i&$NO**O8g*u+988<"
    "\"9;g0f)J#9('\"L<C]I!+h#A;nB)b$pa8_%t2?65Iao>WH`rD\"t&HIdi6i]+FQN*`\\^An'0UAkT$4TN7s+opBtX8brq\"TWZFgA_BX"
    "8,s\\2s8Q^3OoS5W8H?3u#lsVt2urjU2?*XVJH.\\1*WRYi])T\\J+93\\f\"9<E@(')/M63#L9!WK,!bQ#EYm/J\")1]Ipb[f=qZ-ib%`"
    "K)d4ubl>BVq>NVZA,k`l;?.\"'C]M3L#QSfC,lksb0*'c,fDfpmGlKc)0E2pk#QJiF!!)HeF9#VIh>cpC@fIDJFoM^HR/b#&l2\\?o"
    "1B<.0/-&->rr,1`%KO$=RfGGK/c\\uRU]@\\\"eGg!YqZ$6gYQ':V@fT\"!#lp7jiW\"K/TE''6q>]^[6N9m_J,art\\Gu'u@fUTN+9C$m"
    "2uj$\\:&t(g]`7I$56)o-C]I-.K`?E\"U&XHZnc/=]4TO[FQN/`?HiWC1'EQneR/f_WKE+RDf`*?\"7KA&@AH7Gbp&B=<qu7i?>Q?,O"
    "df7u\"XT/%p56+7TiW(/&&-/C'6NG:/Rf>5Fl2D%j#QI-kSc9f4QiR'aD#fXs3ri4[=9&p5huAE1LB#g'ec0(XaT!mnErb%tkl8<p"
    "p]$*Mjo6_/oDbch-3,e$JH22?DZK)&/HNolK)ad/SH/6\\[/Zj#H2aW>6NH$DjSqdO_>bYY*rl9AeGu<C=9(;[%KMOi4TD_eOSpL+"
    "0`SBWnc'=(FT11t.KI9a3<2&>gA_<V+om;srVsh9b5ZP`I/qds56/.nErRfmp]%5mI/phXs8R6AO8p-ua8i4?aT/aKYlDuJMuQ3F"
    "=TF`fp&DT'9*\"hfA,qYj!<B\\2cMdnF63++fI/lD1k5SihU]7t+M>o^=g&E]*)>uMqMuV!#D?&o%QN48i?N=sDN;jCfhuArAF9(D$"
    "%09B,1]S^\"<rfl6K)_YGm/MA2LB%hbJ,TNM7fYUNOoVE\\;uis!VuYiWF8stplN\"?n?iT'c8,tgQ<rb,YJH&FGaSr\"8OoY1URf<]p"
    "Du`c8_#H%f9`O_aIJt5eO8h->SH#tqc2a\"-%fcn98cY+VN;rkVI/jBMiVm<eZN%B5WrT7$8cUFC]`7R&+od2pnc.,=T)Ze0\\Gua4"
    "7f^X26NG:/'EA@<0)q(7mf4m=HiI[X$NS6HR/i6HHiI:MSc5AakPp><KE$>uB)k[+49%kPH2]&g^A`W_*WDQ0VuPTQ5lUld/HAQG"
    "AH:?_560L=!W`3!Mu`)Aa8jupqZ#.H`;iU4,QEMuFT9_f.KKDHP5diJJcK0YrrC(>%fgkT_Z5)af`)?\\p&H'5NWAkUec'^hhu@3f"
    "=T90;D#@*0\"9D*oY5n\"jTE'08,lJAWg&?a,M#X=P2?&:,g]*34?N2b\\QiL7g)Zc*$Y5amhL&`q-B)\\t50*!9uK)pr3r;\\_Tci@GR"
    "X8a:CK)h)85leLqMZNkY4o\\I]k5PJ_<<2Ie4oj:9f`2!O^&QO\\*ru$7L&eLY+957<2#u5-7/rkYJcF[.Z2aV!YQ*;Umf,'ClMp8O"
    "mf0`q)?@q[b5Z&Q[f6g;6NGj?_uICLhZ/$(_>rd!@K>3`7K@K0r;R0*3<8:CBE'O`Z2Z?TrVk^SirA6B!s!<@^]0f'_uAfuJ,kf5"
    "i;`HLq#AtG_>g\\<E<*9D2#qn$1'%:Q\\GpULp]&;6RK)\"@GlKi*1B8!e])U@]_>hs`2?:r#U]7@pkPmC>;ulgq\\c5>'Q2iK:-3+#G"
    "9`KD<.0)j<A,u3#*WV?&gA_BX8cV0Xs8N*\"%0-_8n,GoYhu?s^!WURI=9+H_%KIaSm/Op%JH+'t,lg729E<'3!WWW/&--_MrVt=G"
    "VuP3F9E.B[;#m*da8a*X`r@ps%05MiZi<Yumf,NP/H?aje,Ml;8cW#pk5WI$?N4F556*57.fbG+5QIha&HF!T9)pXG7K<_p9E57s"
    "o)D#VM#W2/;ZGDLjo7aKg]&T#!WX/>(BE:k,lic$9)uX)(]Y6M5lfX=WrLEF`;_@gAH2)teGssrh#H\"+iVt&$?iRJ4_uGSoj8Uk7"
    "qYqf@oDeRb8-!6$V#NIU!s$4<]Dqm1k5UA>,lla#+TTjg0*(kK#QPtIP5snJiVu7FpAT15O8m]/#lob\\])SQ+&c_t5[f:4E_uJ!]"
    "56.bbdJlo@h#EiD8,t\";)upBIZ2Z9R'EHY`#QR6mZi<f$)ugu[i;Z=Jg]-=6ci5g%a8]EFK)ja-^]3Ksf)GpSm/Q_Xg&FhJj8[p6"
    "8H9J*&-)V.3WT-Y[K\")C:B48m6N9LT&-\"$X)?A\"]/HE9[gA`H!`;dLM1&ue'#ln`?=T9ZIJ,fNI&-0iPci9g@&-2\"qbl?c)ZMuTY"
    "ZN.N8s8VfmbPs<s(]`e\"1'#i(D#^a>E<'5D[/YLRo)8alXoLWc,l\\GVmJd:gj8VIHi;_7*&H<1>[/fXp%0/<e<r`$r,Q@oIf`0P&"
    "pA_`(d/V5f\"TZsMec4q7#QW9PQ2bFrI/g/Fm/NOSq>[VtTE$2:9)o>\"li7\"b&cc5<8H8_jNW?KeUAraC63,X;QiBk^#66+PC]E]\""
    "OT%`L_>mO85lg<O%00u>i;`iWW;tuY.K:aqB`[f)9)p:=g&Hj-N;sUlc2WV\"FoZmh$NM1Ijo:_JHN.FSqu7];ErT_O(B?]#[K$\"$"
    "CB,mc+TU!ko`+R`g&F><$ij6,8,jb5W;tQMi;`$@p&Fddir?st@/t<JPlLIW)#fd\"0*!O'3<10$Mu\\S3.0'nZ<<.II]DjMaW;m;+"
    "nc8Lc-NM3fbQ.57OoJegCB/b^L]D>no`(rkFT-Oc=8t_i7K<>d!s!6>@fU'?#6@<p*!$9E,QIrIIK+iuoD`_/M>gi^UB#<6\\,TD,"
    "g].6P;ug>,,QMEV*<._nS,RC-'*'0U'*&RE(BB'eA,op9B`PR@q>Y=4+of4TnGiUj6ND]<b5N\"RiVsbq*rsjk('$Gt1][1J#lc4O"
    "('#KX2ua]p\"TbJ\"KE/(Qrr:^PDZHX6^]-Fs+95(8Du^@JSGtAGO9\"_JeGm_l-ij&Bn,M)A6NH!C<W<%!J,\\p:TE%C\\k5U&6oD^!7"
    "<r`d3D?/8fPlF,Onc5rp0*$%n3rfro*WYF(Z2Z`_;uhOM+98DA^&Oo.aSu_M4TMA[qu/&FD#eta#Q^h&9`U:UhZ&-+7K7Z6_uQV6"
    "f)PRHK)_bLbQ(B<[/Y+FnGbNLnGcepRK&oZ^]3p*<rY_ke,ME.<WH%u+97u4Y5fdIZN(gBSc:8AZN%K8XoM#nkPtqi:&oG;W;go="
    "JH2YJe,ZHIe,GC-]D_s61B=QX)?6E2DZJr#@fU0BOTE;ukQ&U%J,h,#_uR:IaT+U-\"ocC>XT4.W\"p\"&jP5fb,2uk$#?N;AP%00u?"
    "1B6nF`W&L/quD`Xrr64'a8eU.8-%-=p&8\"m;ue!=2Z^Vl7KD`S\\Gm3B6N7i%('\"=72ZT?JhZ2+)^A];V7f^C+@fI5E]E&WG^At54"
    "7K>dU])RH`6N3,I.fuCENW=e7P5a&5IK3%@<rdFDi;ZjY0*&9W>lYK:'EFO#,5hNB_>r$a6iRVq6N:?l]E%9t('4+.@/t]Un,JgU"
    "f)V-;IK8m9JcOI'=9#i2]Dp^c7K=n=aoA\"5B)^E_9`RQ]S,V[Q'EE[a@fR_R$N\\HNK`Hc*`;aQO`W>3%:B6U[C]>U[3WO^1nGe[O"
    "KE!V*LB)>o8cXMC[fFSN$iXE43WS1>c2\\[]Qi@$dDZI9I$38ZW_Z6V8&c__-XoLcgYlH``$36=k]`&lN,QOS=aoG0<('\"F:G5`9Y"
    "E<%Wm_uHh=OT6!p\"99kNGQC\\Bg&PacJcOX,.0@QjB)j.W*<:9aLB)o+p]!ndQiBq`4TN(m9`TA9K)gT)+o]L^V>p_uFoYD@df6EL"
    "jo=TF'*.S&5lm\\[<r_7\\^&YG=DZ:^VDuahTLB!87kl9Q@JH9B`U&Mh,+odK$?iQ/eJ,bZ39EWH<DZFt\\%KS<a1B2Cq9)oJ&;urir"
    "i;cs\\qu;*GA,htu4TMVaIf>r>ir=o9j8Tqq&-!\":PPtaf55qP\\NrZQe]Dt=u$3=0.!ru7!(BS+IN<#RL\"p+Gul2G]&mf0s\"!W[uU"
    ":]MO9+TOb-mJk!%VZ6r%#QW9PoD]g2('(]@X8hSe(B?f&9E=AXF8q@&c2T'iP5k:VpAb0m'``mdT)UPGaT(`/S,YeTSGumqQN,kB"
    ".0/f9hZ1(a\"TYb+.KGJ.]`7j.\"TT8;s8R<C=9&j3U]AR;rr;'YfDjA#ir<iqL&dYAOoRZGf)Lj3*<>p8/-$@a`r?kU;#n<0bQ#ie"
    "&-2Y.@/qSRLB!55fDe)9T`<mK%KI7ER/\\H3O8g=&PQ0qJg]+JWD#b^Z]Dn2sQN%Krp&MK\"[/W8h)?=.E\"on`*XT($U!!&,\\)uq5a"
    "mf2PO-idTR)ZU<I`;^,D`;mCIMZEJNWrK$tmJc&D;?-[snGaF-j8U5%@K=OM\"T\\/o3<)eT(]\\CQkPlD\"OT3/s&HFNc<r]9$l2MY%"
    "-i`0*ao?tmOT9h0!<Bh5>Q536QiO_tl2U/No`)W)5QLBTnGbNLeGn,\"#QQ4PJc?Sf'**:Wp]!baiVu=G@fS:bT)\\llM>o@3#QJlF"
    "GQ86Sc2Zu,9E5q18H?4!rVn)B=T9ZINWA>D_uI(C#65tK70)lX`W,l9\"98E%\"TQdIe,O:bBE5jJWW0:(o)C*<\\cB5>oDaFB.0'JN"
    ";#o_X%fd1A+omH!hZ!]Y3<-PiB)o.8_uE+)bQ#0R?N9Ws0E?7qDZ<Q5$NJQRJ,g#Y^AmO!MZ=Fk'*&(6?3#NV7fVTM!!!?+rr5+]"
    "#QSB7]DicLpA]47[f7NO9)gXH8H1^M7f^.#\\,X8D])N!8`W+conG`Ul('++/?2r@Qrr*r=F8qI(U]5<5+9.2uB`EM\\kl6)28H9>&"
    "X8a(;(]_e[Qi@0gO8gm6%KP&ZiVuXQ<r\\rpaoD2:)?<e;rr;ut(&pGudf1?g$NLnAK)c;[])P\\.OoHF%NW6$YV#OWt%KVdn]E\"r2"
    "IK/C..KJ]49`P1oA,cQ0c2T-kFT=9!aT\"X-c2SmdgA`AtH2eocaoCi0\"TS`,8-#(X>QEOYAH!GHb5^o02ZPN3oD`A%Era#U>Q;nH"
    "0E;=X_#Gh`FT5YI/,qF+]DqL&YQ/P@n,IJ/KE(rNE<!]QeGgTj3<E:^/c``fNrKdnPQ(jfJH0Eb<<$\\5gAgjG?2u_\\,QKS!k5RaJ"
    "r;Z?f<W?S06NG()ir>8DiVj\\o0`[O>D#`8i,lfq*?iXa<;#e?2j8[:%.KM^5!s\"bh/HG8>R/ls\\3WF$u(]`k$IK68FZN\",/T`:J\\"
    "1]PPr!W_3ZL&pB86icQQ;ZKAh%06&#FTCb-Z2_iE\"9@E\\P5mTCoDd>>*rlfOS,\\uYC&cc`Zi<c#hZ##(cMr=md/T\"'9E)$m$36(d"
    "(]^E4TE!C@,ldlC&c\\d0CB3u+<WBT/)$'R6Sc@%9^AjJu2ZTrZ>6(N#q#;lFG5m*m5leY\"huCFkK`?2qo)DMd2ZM_8WW:KIDub+_"
    "%fefogAiDt^]:A6\\Gf)\"i;]VREW?4CrVmT4CB2HUI/\\KmeGjdnj8[L+g&:dJCB,X\\M>oC3kPgVEli2_>0`]Z%XT/D&@/uAhf)MHD"
    "R/_()8cW9\"lMgtd]`8$3(B<.h'*%k/%KV[kC]H*gO8k:A)?B.(/,roUJcB'W3WQVg#m$Or\"T^FZgAg(1$3+-.^&Q7SjoA9ZpAa.P"
    "T)W:\"\"TZ^FXT$fN0`HJ#6NBOTaT*gj7fY@GWW7tW0`]Q\"g]!H;M#_)e0E3d-4TGWc8-%rT]`/KBXT+^gM>urBIfDP2>laNsWrL]N"
    "eGhl9FoP5;N<'\"YRf?gsS,f_m-ir*'gAetgj8[4#_#=fDRf@m;aT(o4K`C$1)$$?0q#>@6mJg,c1]V@mB)oLBJ,fuYd/J[u\\cD!p"
    "OT9M'!WKA)2?AI1XT)E$?iUuB0`Wg+nGWgsT`6D?%0$Y7k5GD_7fetX0`V%L%fh[k+91@#hZ&$(NW5=FXoJk1UAu>8FT@[+:]OYu"
    "\\c6LGjoDUb3!&7DdJp6HM>u**i;\\6*=T9BAf)DfO@0#0a&ce[,#6/<:JcOU+\"9=G^JcH&V]`8iJBE7])<re<^<ra*<dJq_tF9!$U"
    "7fVcRcMul'?if0b4TO=<9E9eI)ZXIMOT'+qZMt\"-c2]9o?ibKPf`5dfa8_5#YP]OD70%!#e,M<,B)fgLK`=LAg&IB<&HKlP5Q=OY"
    "q>]\"FL&_J[q>TpcN<&JJ!W\\2[MZ0\"CScPqmk5]/peH!Yh.KETO\"T[*RA,d8D$NMRTJcAsTScBZ/JH)eOQiQp^<<-8(cMll(9E57s"
    "GlXW@E<(suO9!H(PlKG:4oV_d*!*PIE<3NL;?(tAC&df)df<bTli03MEW:[jdf8q=K)fuo[f0P6f`)okEW?:Co)?c2huJH0p&K^E"
    "qZ+q@56,L#n,QVnp]\"(jd/W5-Rf7F03<8sV.K:(^-NMHmf)PpR:B$7PaT(Q*\\cAu8gAf4o[f@TQU]>!+J,Dt?d/c$%If[Cb&H;\"p"
    "!<drS2$*CM0`S`b:Att-2?='`?3%S9FT;@@.fB\\T+T^$jCAo+PGlG8Q1BP/fli;#,U&[[`K)j[-^Ac:S56*tL(]S7Nc2Qr+,6<#f"
    "gAV!NK`4mL:]:n-&HF6]bl=XC+o\\bHlN!4NbPolg_#.[A?N7V:)uuf7h#G+hgAfq-RK!ctN;q6(GlUJ;R/]bY[Jq*E=ockJP5cd-"
    "RK1_8gAg\"/7KA>HXT5U*;uj?+_Z(VVjo:#5j8[j5/H?mn>lUZ#Y5mY`>6(Z&Q2cU>kl:)ND#^[<OoN2rbl:!0]DmK_J,`\"=@/qt\\"
    "rr:pV@K-T5!s%chi;[3c^AnN>cMti`VuQJj8cNE'O8j%squ8_X8H8_j])UUdWrQ9&*rr&8^AjW%;ueEK7K<PkaT%t7%fk2[ScAQd"
    ")?:$C\"TZF>2$!=Lq>eh@!WX8A!W^4>^]#GXL&Zc*pASq0TDqpk`r@:a0*'>u#QXf&\"or$1]Dr`JqYsCm[f@oY]`6gg&HKHCkl4BX"
    "%KLtXaT\"7#JH,NHs8O,?O8s8#oDbolT)Yei,QN;o0`W'k('#EV)ZUKN:&cI=p]&,1?iXp@1'#]$q>a4i(''3k70't\"ao=0tV>h&+"
    "K)ZhkPQ.$MFoUh.=TJ$m(BEk&fDeSG%KMjqdJk3e6ic$Bmf*Fj&HLtn;?/QS5616Rdf7Af_>b;OB)o^H.f`3B!<@QJ495<Z)?:]V"
    "nGesW]`2RDSH)7]IK*:Iir>;E0E5AY4TNA!g](=UB`P:8qu7l?<<2@b5la\"I[fB5)T)[aKm/In&s8V9]%0/s!(B<n(rVs&#63%Jq"
    "M>q/e`rCDb-iX,EDuU.E3ridjGQ&uj)ur8(4ok6U;ul(\\4TLoNV>r%F:&e&js8N-#k5VXa?2lJV\\,X8DdJk6f8-\"JGeGgEeH2hRX"
    "T)VC_d/S.e])XbiK`>ifAH9[K!WFbPcMmkE0*!s3Zi?KopA^9T9)g=?.0.Zod/R5KPlDO\"^&\\]D\"9AH$WW+=G('%_Ar;LO5eGoFG"
    "IfKuZDufn;62p$H8H@*:r;`>fXoA_-L]H?4^Af5S'*'<X/HB/X!!$[4WrRDFPlMEsTDsKC+8u6>@K4LM:&p%KL]8h'nc.2?Q2i63"
    "ir<Zl'``O[9E,(o%05hqWr@#=&HJd1KE-/qQ2cjE_Z*.,QN(Lr)?<b;kl4W_nc4FE6NGI4<r[CEnGc>cW;t6DeGlrW<r`7$56#g,"
    "m/QhZU&Q26`W&j:L&h#LD?,RoTDqUcL].8PIK.RlXT%A^IfQ,@FT:h0ZiQ'bkPtDYh#D?oYl@>riW4i75Q=CW<WA]la8gYhq#=Cq"
    "0E@XCI/f9-^&TtiDZ9b<\"TX2U#lm-fo)9I+T`71UOoQO&6i`bW9)qii>QBNZ%KOWN7/mDjF8lXJ9E-[GR/jGici4j_@K-]8_#RX="
    "c2^!-,QJY]2ZQ_U3rgQ,G6$Y&A,qkoO8gU.?iXp@b5^H$HN.=OXoLiie,N\\R'EIt0F8rWIYlIr+h>`iBbl9p-&HMb0[f<?-,QIuI"
    "&-&j5?iNXrU]34Q-iggX%01tZZN-d$WrKa3D#d`>jo<O'lMiC8<WJinTE'WEpAjmd_>i]u63-ZX;#da\"p&Aq0i;h.'('#lcWW07%"
    "8HH$q@0!,(IfZ&>.0([p+TH<Z56.bak5U&6XoH?\?8c[cK.KC(\\*<'(@L&\\X^3rgB()?C$COT6X-!<DZihZ%QqH2soD]`4r2quAMR"
    "ScAlm#lq40j8J'=Zi:R;nc-N,=oU,Tbl7&2IK0BKBE(-qq>V`A<WDUhC&enH>QAC:i;ha7r;a)%Ooii-V>or_56/(kZi?s',QQ'h"
    "-N?%),lj2-+TM?>D?*?06i^s%kPrU&a8`%<[K)Zo%0-k<ao?)VYl?EX=obu2p&Mi+h#<*/bPeI@O8iGb?N9!`ci6<3O9!W-A,rG+"
    "$ih@LU&U&OI/a6K&--&:9`HmK)#t6J6ia@g;?0)bX8hqo!WW3#p],^?;#k;2D#W,eD?&8i*s$*V_uF]V0)tnMPlThDXoJ:u+T\\)5"
    "e,R>c.KHOM[f6m>CArAVA-!SL2?1i!h>]eA\\H#t9.098EI/bSpq>Z6Nf`.!4d/RYW(BA=R,6.!0AH;,s:'*?TRK(e:A-1ll5lk^#"
    "<WA<aD#gL7^].%/>6*\"MoDKO+1'#8lHN,Vup&=aeK)\\+9TDoK&5lkm)cN$N:r;SVS7/pcsj8WWj!rpsTTE%mj56$Q?A,Z<):B<?S"
    "p&@_ds8?F-,6!/o$31//(BACS:B6d^)uuW3p]#R@(BA@SZMkL9DZR9Fli:Al^A]he&-,Z1]`-adC&f%N=T-/:SH(bR>5`UDQN(=m"
    "JcA(;_>oDkP5dH?V#\\F5%04cTXoJ4sVZ4m@jT'6$:'#_?e,DQ0?N6Joh>lU9*Wdtos83f9!W@EHY5_],P5tO[mJ_80NrMWN!WWH*"
    "70(+('`U])BE?fc'ENgc%KC5EJcFU-(]>WX2?8a;^])7O\"9I3V[/d6,FT-ahc2GEV8-3?%irA?D+TYOAG6\"fHVuF:,<r^GGp]4h*"
    "9*%ig(]XL4oD[YG+om`+QiBDQ2#^2MG5Ou50`M@XZN+_>@K=1Ec2dA7NW4&!aTA4:6iT[VK)K-V\"otCuUB&I:JH=R)!s.`h)Z\\.b"
    "g&)!Q%06,#+Th]C!rY%Y,Q=S<a8^PeY5m5QP6%6R])V-t2#j-G&-!jR3rl\\hnGpZ0rVsV12u_G-B`>%5h#*Q>I/X'FP6,(k$NNKm"
    "$NS]T$ie`V;#p=i+TR,plMh1kRK#JO\"9AH$T)WR+d/Qi@\"TTMBOT5diH2lq)ZN*]\"aoJsO=T<OEA,mtW-31^Y+94M(ci<&*GlRI:"
    "9)tI]j8\\0>=9.^f#6:\\%\"9>A#n,L*$-31FQ!!'M.7K3esdJpTR>laEpeGlQKo)J^hHN-tFD#b[Y-iel\"E<,P/kl3=:GQ8?VE<!TN"
    "fDg[-_>e!FTE(&Rs8OAF?N<UsF9&6=N;mAf49/I`?i^*('`aEt!<=2@ZN'Ip(BC`?bPuedrr3c7#68K=,ljP;nc'4%@fF@H_>ia!"
    "rr2os$NI^;:&l%04934tp&G$k(]]a!,QK%hDudlW?NC$(\"p!]`ZiA2J[/XS8h#BM;TDp)8-if_:;#nc=9`Y%i>laBo(]\\4L)ZUu\\"
    "nc.GFfDeGCf)N/XfDcuo'*,cH!!\",A)?:WTGQ>S[:]S<3)$%PR_>bqaL&WS%3<06`5l]\",C&fLZA,q_kjo<p3W;d_8p]'mc*ru0:"
    "U&b/lqYtmA2#jBOdf7Dhi;Z%Bdf4[p56(og0*%mL)#ui#(B=sGXoRG\\,lf(go`$cKqZ$<i\"9=nj>Q71nk5Q(p.fbA)$ii6eEW@or"
    "1]X]YWrMDb\\,J&]`;aTQMuNq\\PQ0>9VuJp\\qu>FN&-28#;u^A.AcGU-p\\uWATE&0rR/a#_\\c21!I/oK3oD`A$RfDdT:B)sHRK+N3"
    "#ls8ji;[?f;ulao'*&^HmJlAK*<7Si#6=]%2ZO?g+93hjhu>e<l2RpdUAm:TZ2Z0NcMp?69)iH%V#VY=CB2BSI/aEO&-!@Eq#;64"
    "@K?9)3<7/#9`QF=q>UTuir7j8>lUu,Fo\\ZEB)n\"noD_&U#68cE\\Gj)>KDoNaDuaSOli0$H4TF%6AcN;@5lgoa0*\"!4`;_Ik@K5]o"
    "nGffo9`TG<e,N2D,6@fCX8nF`>Q6>V_>gb>K)[e1q#2iF)$#Ek3<2&>B)q,p:B6d^'*)PBk5Y&Qo`$]INr_TJH2f2k;?6as)?<5+"
    "VZ6\\rec4V.K)hkM;u\\KNDZHX68H?*s@/i:g!!\"\\Qq>Y[=5l_;n[fD]o<<1_P]`2sNq>]sa`;^hXYlS#/>QF3l^&BJ^BE9^bl2TB8"
    "g\\uj+V#SR:;ZDUS3WS4?(B?/iq>^m',QBe)&HF6[3<0KgS,YeTL&d,2+TM`Io`'19:&rT>aSuhO5QKO>(BCN9Zi=;1.0/?,ScA`i"
    "li.\"e)?:?KRfBnu2uipY!<Dlo_#Gnap\\q5o[Jt(DPlRc_Zi;$Gc2YHV-i[HPmf3%]Nr[H)l2\\*iir>DH$ihXTVZ/d[cN*G5(&o*N"
    "mf.n>#QU:mGQ4K=BE6!NhZ#Y;XT)#qErUaj@K2;eIfFWljo-8#]E\"&o<<\"uY$NOH4+TSJ?VZ:-)B)ibK!!!l:YQ3;TlMp5MhZ-:L"
    "NrXS-mJgVq*WfCCjo:GC0E;F[J,mLe)?InY[fH%\"D?&)bH3(h^%KNm:JH,lTRK'JkLAr%j&cqY(&d$\\bjSuXg&-1A_&HA'rao>fM"
    "L&\\X_qYj(eU&Xoff)N2ZX8lZ/YQ(Bt\"9:\"Sdf9IMnGh;D)?=FNjo=KDH2n3PZ2bL:EW<WNli591M>re?FoS]HXoJn2ec4\"sl2X]^"
    "d/Uo]li?bZQ2d?Sd/\\dtb5Kch4o^]GVuX%%hZ:Upq>X(fV#\\a>7ffmo`rCSi,lmc@\"95;\";ZGVRB`C6r\\Gs5BiW-.\\\\,ZR2)Z\\t!"
    "Z2^<o]E#59HN2Rs+99C^)?\?!#r;N)`#lUk*@/octl2S0m%f^_Q/H9Md])X8[MZB@Jl2SHso)<h4hZ#2/_>ia\"e,J#\"+T[N#!Wfb0"
    "/c`okf)H*Y7fY^PNW2WP[f4AJci+FU,QIrI*rfaMGQ?4mWrWM+1]SBn7fiDbp&F%Oe,C<e49(`L,6,:UP5g=;6iZ'CB)et3WW0%#"
    "(':',^AeuL3<00^BE518GQ)L[E<&'#`rGW1U&_q,Z2_]Ag&L79?NFU9lN3g]iW%j9PQ2'lf`\"YH/,s/]7fRK.2?,3-MZ%Dm8,p1#"
    "DZG=fFT6af;?2\"BT)dUF8-%lR#6-.PT`:AZi;_1+U&`mFCB&PY1];.i*<>:';ZS]T8H4\\M)unRk+T[Q&9*\"J]0`]Q#\\,K,&qu<#a"
    "HiYSq56+gd+T_<:li4p(%fl%tkl3%2d/Ml!])NKE4T;VbZi>+I$j#Dgo_s=>lN$_[DZR9F!rs;AZiCC42?:Di2uh,&S,ZmsjT'o7"
    "*<GR,HN-;3_Z8g!O8hiR#6JQ=2uep=E<(ptO9,1W_uM(_hYs)HkQ(&OVu`CgXT+^i<W?D+[K5OiW;rLhA,j+?`W2q<g](peErS0#"
    "`r;\"u9E=V_F8rrRqYj4i$NT;gf)cfhMugfpErk(sPQ4JZ4ojpIq#7i*df9m[RK*fr7K5sXCB(R=,QOP=HNKN6?34sDI/_.d1]L,K"
    "M>sIQNr$QlErJ9&VZ(T8(B^Z:DZ<K3)ZFaT561-O#QNiaJcY]EjSkAG)$%;J')ZtQ2?-,Eq>Z?O)ZHi=K)JFCeGuoSLB%k^6ij^p"
    "Zi</h1B24jQ2dEU!<[$:kQ!C;oDdVEF8WlR6iT1G55o6rNr8;Fk5RUFhZ08I'ED>:*<3nUh#IBRp&@J]&HGB&eGk:(h>b[u]`6(Q"
    "d/WM5X8a.>,66!g!!)ip4TH#nD?'_<PQ)0oJH/.>kl7U]\"TV'n1&u1ka8c2>=TAI&o)GE`(]`Cl/HCY-H2h=R70)u[j8[R-%fd:D"
    "VZ-u'_>g5/MuPX7I/s3F(]`\"a,lb+K1&qa`)#ui#YlG:7_Z(n^ao?nkW;idqnc'g6W;f*_,QLI:8c\\/V,67<7:]T,IKE\".98,t+>"
    "hu@0cP5duO?3!Ipd/WS7'*&7;pA^!L]`05W?i[#&^].F:g]-L;[K#.aq#=Ish#I-KZN%N95Q<)2\"p\"5o'`bQ>OoITEnGaR1,60n-"
    "\\,cR/q#AV=JH+a2S,Woto`)W)lMj9Qo)D,X+9:a-&HE@BDZKG0])V*r(]aC3g&LI>T`6_H>6()k_#OH7\"on])+98GAf`*T)'*+F\""
    "li.7k\\c3KHjo5nmq>Wh_5QEbD9`NQ@n,=L2FT2ID/ca2sD#\\DQ(BEn'jo>&SR/d3eq#AkDSH%@Do`#g0(')&J%fkJd('))KK)j$n"
    "*!#.$2ZW7F?3%2/'*.M$mJe@11&q(L#QRm*h#@lb)Z]j:)?:BM_uJftV#Trb&HIah])TbL4oaRB1]X3KlMh.jj8Tbmb5Y<=\\c>h4"
    "1B7IVC&]CX63$<Om/I%cV>uMRnGe%>E<!WOR/\\?12ulML('%G:b5\\F?\\Gqrs!<?X1L]=ma+p\"qJ%KIXPli2M8(]fHmmf/:Hec/AE"
    "\"98Q)ir@R/-30P8.0-RQU];tHoD[qQ\\,TJ./-(_06NHQS-iXt_&HLG_N;q`68cW].4obZb3WCu;\"p\"#iGlMLY?2kcBGlXQ<K)kQE"
    "f)IQ,ZN!&f.0!]T*WPa23WSFE_Z(_Yhu9t_(]Z2h3<25C/HANG'*-ngS,_@Fm/R(bO8neMc2Td(o)ED'cMti`bPrpi;#gh#6NC$b"
    "n,EFhXT-'8e,TsY6i[bu5QDDrZN(I8q#=_%%KPeod/UTUT)VsoSH,>_(]^--ci=%FgA_9Ud/YHlhu=Jm3rj^/hZ'#DT`:D[#66@V"
    "B`Lg,d/TpA%fff5XT.#ShZ(Im`;c/&hZ&K6/c[O(`;f*%p&B%44TOjKNW5\"=n,HAf-2s\\>M>oC4o`-*7kPqph0EDU_])YP*o`&k1"
    "g]#q,.KIWkV#WRVPQ>M!#65M>^Al\"L*rnP+]`3`e4TLB?gAduKo)CWKS,YhUAcO^hli*d]A,lE)Z2a_$l2TW?+978tVuPTQcMs42"
    "-ihcs\\,ahSDZJ\\pH2o,h\"TWTDq#K\"G`rIgo`rC2^<r`I*e,R2`5QD&i\"92=#kPe'R3WK!WXT/4uNra(t:]SoC\"p\")kmf1c9Y5e%m"
    "M>sFP)Z]4(=ol_F9)iu4*rnJ)M>ul?)#tQU9)seKec2rTAcLNcqZ#4JV>aU!'EA78c2YHV3<5fR63*PVL&\\L[aSf?C0`b2Q#QXo*"
    "+TPLB0EHq0\"oqs0/HC1uk5PSb_#IF7D?5(_=94E_bl9'jmJeL5,60Fsh>e;kR/j#^8cLaMJ,m\"Wl2M_'D?'Y;Zi>OTjo9,rK`Dkg"
    "*WSG*P5h]b*rgZhl2\\j(63%)f(]U92V#VA4&cd:Z!WZ*uCB\"V@Yl>L>#QZpc-ia>J*W^B`ci>p'CB.!+I/e!_GlY8P:]JoDeGu?E"
    "XT*&8'`aj*!s\"J_C]K\"d0`]/k[JuEiRf=H0nGa\"!a8bT.i;\\f9j8[I*?i\\aWrr4;FQN+o%<r^hQE<')BpAbd*.0-s[f`6'n=odpi"
    "/HBVfq>L[#f`/&RV#W=P+9:6tec3PfbPmb+2#t5ffDgm3_#JBROoTb,cN'sEqu=h=\"TRBZ])^:YZi>IS5QE#.HiGo&\"TZLAGlQt,"
    "\\c=#V@K3n;)?2/e/ce<>dJj7JB`N&OO8g$sN;ml#o`5!jir5tXAcKgN0E;:WC]J&I:B9;PXT1om(BD;O6i\\Y8@K7\\T\\H\"kpoD^<?"
    "GQ%jKrr4VNqZ3_rL&qne_uIgX0)lpl1'\"f_49*h1,62HXA,kZjB)nq3%KF<G[f6%$cMnXY^B+64@/puAB`JA<`W&[3dJpWT&HGN,"
    "ec>FDl2NL>,6;?T=9)k3J,leRmf/RQ?N>o_m/U#aW;pW3/HG>@$in0Emf3grOoW?!$37%)oDf@#EWIHekPmC>[f7*D\\Gq`m6NCp&"
    "`W.\"Y.KAQ18-!H*1B/-j[f6=.=TQ;;rVe;IYlM<7:B2[@jSoPd1]JHrgAok-iW*?cZi2ZZL]4[]1&slElMo-0=oK3;p&HiJ.0'JN"
    "dK%nuaoB6Z9`OJZr;b:EJH#HH+91g0Z2oXWbQ)bd\"ooA<o`$0;%fkPeHiGi%4otZ]8cPRc_Z6P5<W3a6EW3$>9*\"he-NTM2VuIk?"
    "SH(tVGQ6b'/cVsS$iqs_1'+KUL]:6O.K/$$*<8_13WKEdAcDc3(BG3M+TU^*l2bi'U\\bl/]`8]EP5`]+_#bYX5lYQuYP].6+9EVc"
    "QiDa=!WgaI?iS(HC&h!,9)TA$CB#1Qkl3aE]DHmSkQ'$2)?;u$U&T379)stPs8Q(!62r)-P5eM_]`WT_?2q2-3WOL+>lfHU?iL<-"
    "bQ!D!:]8iEFoc+RHN,i##6>kGE<\"\\m\\,W0%m/L\\u+93Sce,ORkdJoL35lb9mk5Qe/_uBl?,654Q!WW`2'`\\L>@fXdR])V-s)?;Jl"
    "f)JACh>dHR'*)kK`W,r;56)u0Yl>+3?iS1H#6=AqB`AYEF9!`i`rH)=0*$h.\\c4PfgAg@9Rf=$$)ZTs?LB*P<LB\"pdm/Os&o`'%6"
    "bQ&+Q%KJru`rAd5n,ID.(B=jDWW2Ge-iabWSc?h3*WWPH:]UCmK`<(nnG`gq_Z*(*V>pSq&HELE[f>ap/-&6AQN%<mB`RGuD?)Zs"
    "])Oqo-NF/I`;^8H\"TW07`W&+%l2M+kZ2\\&/T)T?%)?B@.HN0B4a8bN+RfA*BXT0(9'*.J#LAur,8cNH(+9;*7nc(cQ%fe3]=oari"
    "$38ZW-3,.gn,L0'ZiBe\"R/\\9/?2qtFD?,@i`;e`p.0+#]T`7R_UB!:S>6*me.KBSOnc.bOc2T[%,62oe'`]T]2ZP-(h>[ZZ=9&p5"
    "Sc9i5n,GQNkl:,Oe,NMM70\"5+qu=8-D#_$FOT1IC)?:iZlMo93]Dp=YB`MTA.KI<b9E,1rHiTi>\\Gs5Ao`*A>(B<(fT)[:>s8Vfm"
    ".KErY$inWRR/gXqMZ=@i3WLf5_uHD0\\c:C`%0/lu4TGcg`r?8Dli.@ni;`fVY5^?Z/-%=&6iY\"&0*%dI/-%'uaoC/rTDl;!MZ8k="
    "&caK`*WSY0aT#]KV>i(G0`YbbbQ%,463&nDUAm(Nq#CBo9`K)4V#PK9aoDD@>Q@:p5l^i_7fWVkEW=kp0`Y/Q6i[;h$NS3I)?;Gk"
    "AH9CC2#f<2l2ONZh>X/KIfG-&mJlDMIK,o=qYq<27fZNho)I;@9`WcEK`F^Fqu?BiK`<A!MuU0agAgI<%00l;1B7pcT)U>A6i]p]"
    "-ic4,JcG6>;?0AhM>uW9%fdgSPQ)0oZN2?QOoV*SIfDb8quE&`HiJm$U]9laiW&cSn,N1_pAYR%-ibXqZ2Y442?0KQK)ad/iVt_6"
    "('.M;'EG-59E6.7jT$;$l2NL=(BEOrXoQuN@fW/$&chJ$li6e\\SGuIdErTMIBE6feVZ.2-%03O1]`8!2&-+ZiXoGm1=TO*SqZ+n@"
    "[f6a9OT=nNs8OGG'EHGY;?,DN$NTYqKE1<;56*)3[f8\\p9`X5R\"TRBZo`#*q$N^#%!W`9#6iaq#o`*A>c2Zu,^]-Fs+TSkL!s%Na"
    "3WOp7JH$_lV>n=1NrS/>df2!$M>urB+odl.E;pXQ49-K(*rlQHMuder9)k(So`#I&l2N[BT)^\\I2#gAQSGtMJ$3BVq9`X2Q.0*EL"
    "qYib\\HiOcZ\\,QX4WrPTg-ig[TI/aTTeGi&>'EQMYhZ)\"&4o\\4VnGf$YV>q&*)?=^UEW/`6YQ3S\\-NL[Vs8N`4rr8_mNrV6Ae,SA,"
    "/HGGC,QKFsk5X?=GlLJ:VuPZS`W&p<Z2^s+;ukYP-N=>OAH:WfN;u9Fa8ej4@/l&_$34B5li8pD-32-f)#uMomJe\"'V#WXY:B3*K"
    "q>XFpnc&dnd/Uo]\"9:%ShuC:f+ol6U$iohtD#Z3ilMl>6q#6NY\\,YFe]Dq9u)$\"%E`;`m<>ll)Kc2c]#a8aNdc2X@8XoO:W^Ah77"
    "K)f?\\mJoo\\;ul@drVmW5O8hNH8H@6@?i[&(]Di'5?iZ>iao?ehQN6+F]DjD]dJnOm^]/!J/,rrTl2\\$f\"TW$35QA%h;#io^9)nSb"
    "pA\\k-49)8[f)IQ,_Z+i\\#lnW==T@pl8c\\;['`]N[dJn4e*WR5^^]=?3JcIG(\\,[`RX8gNH.01:d/-21=)?41GOoB5!EWA<(.KCgq"
    "Rf:##^Aj&j*<-0CeGr/>S,Z(Z\\,_Qi^]/EUli/(-2#oQ7S,Xl:r;k%?W;gK156+X_$NJ`X=oWIBf)Ok44TGum<<#Skl2\\6m#QM^A"
    "KE)qk/cTtoNr\\PIoDcT*VuVGMV>fQUErb5\"g&F;:MuMo=XoMH$JH/gQkl4Z_rr7$>4TI;;>QK0N)$(WSoD`h1=oVM&FoR^*L&XL?"
    "\"9@`d2ZUJiEr]8@T)KQ,Nr[]0!rWE+&HI^hmJm[rF9!fk_#IX>;#k2/l2^JV2up5a\\c5\\0RfHmqE<)p;U]<4Ob5YZGAcX[f&cqt2"
    "\"91@\\DuVZp`rMk7+TF:u(B7)/p&>X'.0AB(h>f))f`01o&-+oq1]bSp,lgjDHiSQnZ2ZW[CB+bDDZ3N6*W\\/!r;9CldJdn^G5u.R"
    "<<2\"XVuJ%BW;d&'mJ[UqT`;e-kl0*3)#qq^p]\"1lHiW%'%fSWla8foS^]494B)f@>%fe$YH2qUZ56\"a`G6.@9XT'+;Oo^45df1ls"
    "k5UqNgAb:Vq>S80Wr>Nh;ZOK0-j%$\\LB'@7h#EK9\\c4Yh3;cSR!rrH)-ij&CScJ6Z+ob[E&HFNdD?-U8HN0uG3<-#ZHiU_WK`Ade"
    "HN43Lp&>a,XT78YG5o8U(B4pE62t$ek5jlHp\\o46@fZ9(g]%ufA,YfnkPRIAMu[Pj\\GnAbEr`KI6ikX8CB,FT48npRSGh.@FTFl1"
    "LB/Iq'E)eK0)q%7irF3$aT#WJT`8^,M>kHrM#e1fGlG5Q'E4[)quLF2M#W&.N<!Dg-ic:.('.V>X8qM_bl/1TD?$\"'C]Bb#h>\\Do"
    "b5\\C='E=R&4ohP]+TZ*R*<6`Qs8N0$49,QcGlQq++oq*3`;eNj56#d+hu>2,K`AX`6i\\J4Z2[;oU&QhIf`1%4R/`6Ij8UY18H?'r"
    "FoON'huMC/2ZFct0E<C![f8;el2U_^<raHE>6#$2h#ZO8CB\"J;<<(bQSH$2$WW6Q/@/kENW;pQ1WW6o9/-%p8WrM_kD#df?T)Yqm"
    "+ok(4/c[$po):TKe,L6b)?:?L'*)&57K;ZQ])Onng&Kk-MuS&%(BFI7U]?&I\"93<?TE3OA<r_+Xo`(K^+ohTC\"9:mk;#iu_V#W.K"
    "IK'*CT`;7rYlBLYNrNYj3rk*:o)L3>M#WJ75Q>U#:B2aB:]L4i'`bZAf`+;<%0.\"@LAqeb?iPTUec-]klMl&.[JqHOKE\"F@jo5A^"
    "aT)2<`r@Cd8cT>$e,Z?FJH%/#(]hq^m/JsDq>X(e)$'L4nc*2$5lgoa-ibLmao:i1ZN'Ip)ZWk<k5QD$g&LpK/-5VH+THK^[f0S4"
    "7fYRMVZ5`Wp\\tL!8H::@qYr5L*r[,ZJH1H*f)NYfj8VLIOT/,WY5`8:mJh/*`W$PN$355K>l]0Mi;YP3XT)T,$36Lo(]^B3-NJbu"
    "S,]AcK)_/;T)ZY,ec.B)*WIkpblA[^+9)BA&-+`jMZ7)b#6EQXM>^l_qY_$,.ff2@\"9A&n0`Z\"hmf/dV'EC2ol2D+lao@>#[/[rA"
    "r;ZTm\"or*3W;g9*PlJMurr95'9`M3nK)hGA@fBR29)l=!7K?ls8cX5<=odgeV>ed?rr-L0/HBhl)$#s%KE+jL^].jEMZ+\"`>Q?/P"
    "&cnj.M>t-e#6:=p\\,`-#!!'J-L]><mMZ4t&[/IZ;#QT/M#QSQ=+TDE@Y5_B\",ll[!eGo@E\"99;>l2NR?kl7LZ,l^L:pAd/QAcO1X"
    "`W\"9b?i_t^P5l0pUArU?R/]_XKE5<XeGn_1f)I#r<W*I/DZ=PR4ob0S<WGJed/Pp%G6)%NmJc8JZMpTu!s%0WpAagcGQ7C:T`5#m"
    "\"otM!a8f!9o_hPb7/m\\rJcOa/PQ0P?;#j&bl2CY_$36OpIK0*BMua=e.KHmVBE&PDo`9aH9`P\\(IK/=,K)]uo)$\"IQ)#s=0mf*Fj"
    "')gkj^&QO]F8o):*<>L,49%kO564LYA,HN2(&rCV:&oS?@/n(Cq#>F87f]Ui\"99hM8,llq5QK42*rkL)(]Yc\\(]^T9G6!X%UAr.2"
    "p]&D9JcD8@i;`?IqZ!Pp&caK`)?:BMo`0[GC]=eBj8U8&IfS4';#gq&R/`'Di;4#bf)H]ffDk18<<*=*49,<Z2uk3'.K+5d,6,:U"
    "@fQf8f)LL)0E<^*OT5^gSc@1=;u^/(ZN!8k:]M72$NR(')ZM/aQ2oA4[/^\"%P5ir0G5t/6q#:[$jo3d/WrO=DYQ#17(BG0LKE%D?"
    "1B0T=AcT%7ZN$?nj8U(uf`+\\G/HDaLOT0n4U&Q89Dun>b`rYQ-7K$Nlo):0>q>XRtE<%irI/^>LF8dur%flP,FoYkLjo7^K2ZFWp"
    "i;]bV!!&Mg@K:TOdJk`t[/]UpWW2/]B**S`L]9pFRf<Hi%fgJI]`@$koDc)qMZ=e!!Wg4>eGrVJ5l^QXZ2A#0p]!2R'`eUA[/cp$"
    "7KK[kZ2n22T_jQGp&;)n9`SW%IfSa5dJhl\"6iZHOAH5@&M?7DjgAn&L)?:ZU%03C/C]FJ9V#T*I9)p:<G5otiNW66_IK2J0l2L_`"
    "h>`E6EWE!;nGtfR;ZA0FbQ!t11]Uk_MZ@DiXoAn3-N$pF_uG,a)Za4Cp&FX_3s\"XG:]Ol(_Ycq*r;JMQ,60_(g&S/QF8u@B>lf6O"
    "UAk5n&cZkN#Q`ZY,le#G@fVeok5E6u*WTgP\"9@!PQ2d<QrVebWJc>cNci3nB>lYlFKE#iigAkaaN;jjs:'&$.j8`ur0`e]]YlAhE"
    "iqa>h]`;aGf)kmO\"p\"Z'Hi`R4bQ4[CA,AFii;L^r8cZ$o,66s.ir/ZQ2ZU\\p1&rNtl2fiC8cdNCPlS)jFoZF\\(&pW$mf62b'``IX"
    "Q2`Q=GlY&K/c`-SAcIhk[f=)B'*+j/W;d8*0E;[bIf[OiV#Zb\\L]Mu)Zi3l&Z23>XN<$$Y1BJEqL]@2NKE4pKB)m)T/H-dm.K9t["
    "GQ?P!,66g*N;lWRC]Q^\"&HJF&3WX*sI0$kX0`ZS$b5oif:&Q@<i;c\"@rr:@DVZ5$C=9(2Y/,t;%2?1u%U&aKZQiNWVK`>ri\\Gs#;"
    "&-3RJT`FccZiShZV>kZ:$iGq`<WUABaT9'V'`NCZdfR2^V#`a\\EW(.^DZ4k[pA`nJY5lQC`r;n;XoGF%ci7AP[0\"&@HiWa;(]ZGo"
    "SH43>nc%DIZ2p*gU]:Ao\\,XbRmf2MMh>R-I2?+$aD#b1L<!\"`QM>uQ60EAT_f`:aIg&E;t/-1h3;uZFganp;_CB4J7MuaChH2euf"
    "g]6jC.KF_m?iF%'li-DQ=oidIPlPFrq>ZNVC]3Ap%KX3@;ZS9I;uc=dG69Js0**0qOo3Q,f)TC_OoAG]`W:/]3<-Yl1]NX:r;4P7"
    "HNLn]p\\n\\%6N2iAe,Q0BWrL$<3<7P-K`Nh-6N@)c[Jh]W#lsJp!ruL)nGqeRli>uC\\,N?,[f:CJm/B?PXoIVc-iXST3WNmpZ2\\M<"
    "g&]k*h>^FRp&DAt)?@\\VQN.Bm$NS3I]E$aeC&][\\\"9=tl'*\"O&9)pLC1BFNUL]9sG,6-Etq#Bg^,QH?q_uG_sCB0_$RfC8)`r?eS"
    "56/Iurr6I-&HM_.D#\\YZS,WNibl9^(DZ<6-,lk.Knc+FF8H:UJ2Z\\a8=TAF%7fZ!Yc2d52IfRUkGQ8rgEr[?`p]%Q!E;rN0,QRT="
    ".ff,>&cdpk!<@TKZ2[r-HN=!EcMu#d)$'7.hZ).+gAhN[g&L+4j8f/YM#[2K#6=/kec51>2?2_:c2Yrd!WWf4qu?Wp&cd7YlMpk`"
    "!!)!X5QKgDR/u\"@b5a3r'*-;W6NGg>2ZPf:r;RT6j8VOJ!rsPGYlA,349-B%pAa4RmJiCNa8]WL9`HjJoDd\\I\\c36A$33Nqq>[;k"
    ")upcTo`41Tm/L2grVtIKrr:UMW;f]pfDk1:h>d<N63-`Z3<72$q#BXZ.ff8Bp&@)Rc2W\"grr?7&+onnKlMk#f70(X5_Z-Y9a8bl5"
    "!s!ZJnc&mqM#a=O#QWud+TNYc*rlTII/rp>3WPuUo`'LB*<>X070)<HK`LQ@=oe<s6iI\\uRf?Ok4od)5*<>d4_#K>m2uWOO)?AIk"
    "HN7[X:]GeB62rY>Rf?%]SH!:'<<#Jh6i_K4@K8Rl0*'])9`W35!rt+V3rlYfn,TEe<<1nU]`:1qWW-?*q#AnEOT/klD>sV:+92iN"
    ";#jPqXoDT)j8[@'KE0L%EWE]NBE47raT1E%HiFQU!!')\"1&lFs?3'^!;#_1/%04TO*rlNG^]2X[rr6F-&HG,t2ul2D.fj/\\=o]B>"
    "BE0@[.0/6):&q$gK`Ee,AH;c1!!#Xl]Dhj24ok0R>la?nq>]@P'`]T\\*ro%9P5cF#)Z]:*?2tB6qu>m[<reuq2uiUOr;YjX])NuT"
    "rVmQ3EW?sW#QOo+q#>C8*<7,\\&-*LH,QIrImf,'CpAZiI&c`RF&HIdib5^W(OoGI_$ige<*!!,@%06)$q#<kbqu>7I70\"A/df8_7"
    "ec4t8.fb>(,lk^[hu=JmirA]On,F%$j8Tkpg]&,k*rs4Y=od^b9E8E\">6*[_$NM%E!<?g6m/I(d#66O[n,L0&lMhLti;]DK'`^8p"
    "kl3C<h#BY?!<B_2o)CQIeGo:C'*&sO*rlZK'`\\=9`rA%![/V0I/H@^0#6=Mu#6556:&o,2#lpt)qu8,G495$R)up3DA,fX2!WX)<"
    "-NM'abPr\"O\\GlU1_Z/s%mJk<.rVm!#gAgR?7KDuYM?*GOoD]*s-NM?jjo5hk\"9:Oa('\"R>3WK`lF9!'Vqu7oA-NNf=63'%GT)V\"T"
    "?NAg\\)$&1dhZ)a<'*-DZf)OJ(c2Zr+rVn_TkPlG#kQ#H\"nc-?'[K\"VRpA_`(o)B'tRfN'[IK7Rko)JUerVtUOPQ+hd_>b,J'EGTB"
    "#QXMsp&?fJbPqSCq#C'f\"98l2%05Vls8N'!fDj.rq#?i`XoJ7tV#O[!h>\\8k*!!SM`;^/EfDbjN])V:\"kl:,OoDa.;bPtZDXT+Ud"
    "#lsc#6ic]U8H9M*i;_X5hZ)7.m/J%*V#JgB\\c;$r!<C@Dq#B.L&-*\":<<2@b;ZNQlo`+mi8cYXd&cbl2rr5Rj63,C4,lk=PXT-NE"
    "nGcqtVuI)(r;R$&mJm%_lMpna&-1_is8URJp&G$k70)`T0`]Q\"8H@<Akl4*P&HERH_>aZ=[/YIQ'*&gK,6/ecr;YdVSH.7@YQ,47"
    "(B>NWm/J+,o)JF`SH,A`fDcijkl9!/a8`^MhZ#80l2PAr%fd[O*<7JfLAtld!<@'=oDbrmr;YUQ'*'0UaT&XIXT-QF<</<a%05u!"
    ":B:=m4oe1T%fkqqOT</ss8W)uPlN-2&HDh4\"TT>=!s#e0^]+rIli6JS?iUB2mJkc;li00LXoAA$A,d5C@fTR1XoCrmr;\\DK(]^E4"
    "9`R*PJcD>B_#O61f`*/r7KC(#56*/5IK/d8!s&,rD#sD21][4KpA_#iaoLH$4oi.n:]F&eZi;'H.07'\\9`SAtEW92B:]IWu!!!9)"
    "8cVZf&cd7X;#^OrlMnTu=9/*qJcQYf6i`kZ3<6kqTDu>\"9E5h.1]W=2BE7r.kPkef\"p\"W%K`?r0pAhGt2#tVq*ropQNW1F,i;]PO"
    "HN*@4XoAn34ok3S!!\">G8-#FbQN*]\\eGkF+2unU263&V<eGiDHGQ=K<)$#cu*WQ0?R/]/Hk5HV+JH,ZM!W`)sp&>[*$340.#Q`c]"
    "$NS]WbQ%/5p&@AZIK1bsb5_;:8cZ'prVmc9('.Y>3WLc4=oaif3riRf8HAMb&HBlPVZ6;gQ2cI9%fe9`!W_3Z7fZNfq#BLVAH6fO"
    "_#OE6OT9>#@/pW7!!)<a^&M+5\\H'#:&cbK'55u5qiVs>eQ2iH9QiB8MIfLYmDub(^Rf?js]Dnu5JH5$;h>b\"`I/l&'+ohrN>l[Lt"
    "l2Q,2)?\?$%OoL.83<2>F$39i#)ZRnY.KHOL+oq98#lsGo(BC?5,lgL:n,MPNE;us<*<7nr[K)iu%KPbndJo+)kPiI#/H86@R/\\c="
    "e,L<dpAbI!f`%uO])U+W1&siG>QFBqP5`f-493P'kQ+HZ2Z[._#QQmc+on)3]`7C!#QH.PcMnpb,60t/Mu]OO7K>UP,QQm*OoR6;"
    "nGdq:\"op(PlMo62-N=)GF9!Ha!rt^h;#WQU.0-LMGQ-CsD?,(bA,s7A%0&$^X8VPg49<G%*WTIF@/p$&\\H(dlAH4akC]JnacN!,/"
    "V#f!Dnc/.X[f/;f=9$;?JH.,!A,t6]\"oo/5b5[D#g\\r2n-i`-(jSu4[3<4O/<<+'>n,HJj/HE]g')srl1]WR:0ERR>K)jI$2uo-@"
    "p&OX^PlU@T8H'>(6N?'FRf8`U=T8p3[K)Qkf)O4u>6%1nec7T,i;Z7H\"9@B[\"TU+RSH+oS_>m^=TE$2:!Wfn4CB)rc=9)>$rV_TQ"
    "_>hm_J,_,$.f]qW)#uc\"4TItOhZ)=0oDbKac2LcDC&g[&3WT'W.07Bd.0,S4[fBY5PQ1IYaT%A&D#W;l8cL\"8bQ'0mOoK\"n)?F[S"
    "E;rB-`;^SO(BE:k3<.b5_uC;J'`aL!-ik7e^&K,SM#WV;/-$+ZB)h&nXo0(:8cS;[l2Jd(dJi>0^Ag7p]`5A=:B,P=I/eEj\"ogsk"
    "q#>^@m/XKm2Z^8b-NJ#a\"ohd-li43h493b,U&[(Ojo@.:li6\\Z7/sLkSc=*<p]*JW;ZA9J`;aHL=9$YJP5gsMFTHafpAee*NW=M."
    "aT2#6^&Z%MUAkN\"f)Hrpa8frSf)JMGmJfBM$itMN\\c9SICB$O!D?%$D%0.FL;ug&$=9$kO_Z)OoA,f=)1]W:2+opm-/-,5?o_pHC"
    "+TU^*<r[[LC&e56AH1ckL]ED6mf,TRS,cLg^&NBX$38$F?iN:i^]5GV$3B_t+97i0!rrT,KE.G?:B30Nmf%/)*rnY.g&Kq0OT=SE"
    ")upBIrr5([)$'^9#QRX#9E6.7iVsVmWW0+$ci<\\<_uEg=4okN\\i;b)&1][7L'*.b+_>d%+'EIP#o)H&rG5oti[K#dsf`0\\*qZ$Hm"
    "!WWW/CB*Z#n,K-^_#GGUcMn(K(]`^un,KotpA`_D0`Y2Rg]-pGf`*2sF8t\\.\"TTbI)ZY$\\'EHAW)ZWY6s8N-#'*.@ubl?i*nc,Qg"
    "hu=&a5l]jDHN3L7?2tB6oDe:Z7f_*>ci5j&9`WiGB`S/4q#:d'a8c2>iVt\\6nGhVM7fOV3huBeY^&L4q#6;\"/=9&C&o`%&SqZ#^X"
    "f`)?[*WQ]N[/[$(_uKW6/-#_O@0#it+omf+X8b6]_>d\"*<WF-?63-NT?N;SVhuE6HI/b5fGQ/N\\;ZI.)(BEt)U&WgG!s\"nlUAlqJ"
    "IfK!=!<E#sr;Rf<`W%=dnc-N,,6-a(%feTi<<,)\\q#@2jg&K:r>6'<U?iUf>`rQ/>eGhE+hZ%Zt!!)6_fDk[H\"T[if/c[!oci5$d"
    "YQ+Y&lMj0N4oih+JH,?CHiFWWHiWj>)?:!B[Jp4,s8SJd\"9?RDEW?FH_uHe<7K?Ef0`]f)li0!Gm/PoBrr5ao0E<d,)ZZ-'nc&Rh"
    "\"oqm-qu?\?hL]>^$T`<sMec<ekmJjfuj8WNfo)J=]63%Jq)up$?o`$fKRK%m=QiFSq#lp\"caT\"7$]`0kiU&R:VYQ+FuNW85B>Q>`D"
    "l2MP\"s8Te4OoY\"Oir=0$b5^u2`;_+`fDe)9`rB?F!s#S*qZ#[W#QVmE('$Jt('#!J$NM%E2ukN12ukB-SGs]3d/WY9'`cAU*WZ$9"
    "0*&ig6i[Sp!!)lqLB(lc7K>%@/c[3u\"TY@u=9(5ZN;r/B]Di9>M?'7JM?\"Fm%fi:&jSohmoDeI_\"p!<Uo)Amohu<u_gAa88nG`jr"
    "&-)h5nc)Abr;Z$]k5Pbgr;RH2ir:_5g]&/l,67cD$NL_<pAa=UjT\"`Lj8T\\kirA$<iW&cS!W_0Y!<<B*$32OUo)CEE+TMrO('*_$"
    "'*'iho`#^-*<7hpcMoHrnc._N-NGFm\"9A#mM>o^==8s*;$ip&%DueMid/Vl#.fcjSR/\\Z:PlL(LErc+;1B:;Q^Amm+mf31a`W,W2"
    "<WJ$Xp&EhIHN;Xs*!\"jq!WWQ-h>aqaq>Z3L%02dr?N?f\"aT!C`!<=#<])NBCl2R=Snc.VK9E;g,L]Ab%df6WQao:E&49.,:5lg-K"
    "-NLIPbl8gd^]3-i8H:pS&-/*ti;`NN:&mNZC]EVu)$&t%K`CfHpAYs0)Z]7)-ib\"_1B@=PZMui_ec.3$%04fU%00$$\\c;!qB`S)2"
    "ZiDc[qu?\?h,6424.KEZQ49.PFli6h]R/h1**<I>`dJqAh<<2mqe,KmX!rtLb1]ZY;kl3%29`Q78n,Fj;!<BJ+8c\\#RRK2dU8cRoP"
    "*<8P/PlMX$VuJUS8cTq58-!K+[/]n#]`3N^494LC+TV<;s8U\";8cW?$('&@TQiI9i7f_`PqYq?3^Ai!K=9&X-g&DT`Y5d2TGlT5m"
    "bQ#<Vg&D0Trr57a'EB0SqZ#^X.00AIb5W=ZnG`Lh4TO:;i;`WQ%0-b9mJkuA/H?Xg`W+!Y$io\\pp&@)R!rr<$0`V1Rqu>\"B-NO2H"
    "+9;$5\"T\\2pc2[\\@)Z\\Fgh>[oalMhCq)uqYmkPl7s+ohfI`;e<dnGhtWk5PJ_jT\"uS/-&QJ?2ra\\lMn'g+ohWD5lg9P(]^E4BE(a,"
    "m/MtD]`/ZGqu?KlFoUV(;#nrB9E:mg[/]\"_lMp_\\D#d60irD@F*roRHfDk7<)?<\\9RK%:,=TD4t@fS@cB`BF[%0-h;g&G+RM>sOS"
    "l2MFtIfI7a%0.=I4obig\"T\\;s!<L1>Z2ZHW8c[-9Y5e=u2?;S52ZO0b8cV!SpAY?s&HE:@l2NpINrNbl$NO];<WLbOci:HQ`;]f;"
    ")ZU!@1]PSsYQ1I!dJs1FK`J7T,QJ,Nl2TE:X9$fM^&Z@Vo`$ZH\"T[]b9)qN`])Mm59`Q:9Er`iQpAG!l-NG.e3rhPH^&X5p5QE/3"
    ">l^Z#]`7I#li0uc*<:fos8R0@63&;3>6)&1\\,W]5)ZZf9>QDY@A,h)Z&HG]/!!'5&`W$hV%KTf6lMh@pQiHaYk5V+R6i`hY$32\"F"
    "`rD>(9`H::iW!`pe,L`p!W_up;#eT9)ZRMO>6#QAhZ\"u('`^)k49,B^#QXPtd/V2er;QfuhZ)@1aoC,qp\\u`D('\"@8k5Y#P*<6NK"
    "f`1OB&HFTe)?:NQc2Zf'#66^`p&>F#)?A(_cMu#d%KI1C*ru?@o`$ND(]`7h.KJQ0q>]j^!rsqRpAa:Tci<qC*<=sr!s%6YnGiOg"
    ".f]kUXoNqO<rhUdOoITF\"oo,5$NNEkZ2Zlckl@1PDucC.DZF,D])TJCe,N;G0*(SC^],)MW;hPN2?4?i\"9<E@*<>d4cMop*8,uEc"
    "GQ7aEq#?KU;#io_\"TCsl)?3&(h#nVr:&nAqL]9@6;Z@m?b5XF$H2pM:jo7pQ'E6M]BE;37X8YBb<WDUhPQ+S]\\,cR.gAic)dJg9L"
    "T`;J#lMimF,660m6ND$',lm',h>`H6h#Qa?bQ#*Pi;^RlDu[BJ*s%f1jo6k4+TU<tjo=TGH2ch(O8kCCiW$RikQ\"lg,lj20Mu`_S"
    "f`-6t70)'A#m$Io.K@-^qYu-IYlKX\\PQ8]%FoY_Hjo=QE:]O#d>Q<1P:][*d'*.n0YlLR\".0.cq;ZOT4.KHjUhZ&?2ci;Mq<WIgR"
    "%flb5AH:9\\6i`2FU&WUBWW2nrNW5(=5l]L9<<$M.B`XFt>5oiJZN%'-RK,nYK)j$nI/kr$ErQUHc2d52X8r\"p%05ks4oiY'n,L`6"
    "ao=F&*<7&ZgAgsJ/-$%XnGbQM!WWB(o)Jai-32g#$ihdXoDeRb$ip8+\"onf,('\"R>!!$(#6NAY;#QQ@T$321Kjo65!'*.n/\"9@K^"
    "0`_+N6N@DmjT!s6&HL#S*<=Of\"99kN!<<E+b5^8sj8TPgEWF#YoD]j3BE,OB)ZW&%c2U03S,_aQ,QC14q>X4jS,ZptqYq?3XoC9Z"
    "\"98u5LB(3Pkl3mI$34B4XT/M)2ujfr*rp0XMZC`raT'E_\\,T>*%KMCd[/[6-&ch4s561T\\PlI`_4o^fI.0*!@7K<_p9`Vg*Zi;<O"
    "&-0fOTDu7sq>UHq3<3=b&-2V-$38<M%KHP1ci7e\\rVoXn#6<*Mc2ZDq>Q=-k)#uo$_uKE0'`]!K^Algb!<<*\"I/ln?s8QU/ao;VH"
    "Yl>(2`r?>Fec5RI3rl;\\56(ui,lmQ:0EA]aSc@7?rr3B,bl8.QScA`i_uT`8kl9uKoDedg]`/`I7fZ]lU&Uqgq#==olMgncAcQKE"
    "qYtR8,lf.i)uqnt_>lb\"p&@\\clMp&Ijo:\\J#6=W#XoAb/BE5I?R/[s&mJd1e`W$hVrVn2E8,uNfp\\tHuAH:!T)uq)]\"TXAY,62]`"
    "(BF1/p]'4PZN*#dT`>c,o`+^d('&UZ-ie/c:B5&-AcS>#lMgnc3<(?+NrS2@k5R[HHN5Yu)?:NQ#ll[[o`#g02?;e;0E<[)bl9^("
    "`;djWmf0NkNrOM-p&F1S/HG,:C&kgE(B?5k&HI%U$NN-d.KETO/-$Rg70\"#%.KJ3&X8hhl@/p$%U&Yl-gAfh*2ZWjWBE7u1L&Zl,"
    "\"or06hu>/+P5m-6NW3Vjr;XY6\\,S,^'EB-RlMr(.ci72Li;YJ2r;W&]YlES[lMlnF8,t4A3<3an+ohoL!W`3!qu<u&b5]3T9`Xeb"
    "H2oJrkl3dGS,cpsXoG$nC&gL!.KJZ3_Z/3e9*\"qj(''Eq/c\\!69)o+q.0-7GZi@H5*WZ*;eGh-$5ldMW&-0?C^]+K<)#uf\"\\,XVN"
    "q#?uddJj7Je,P=+o)B't0*!R(AH;6\"(]Z2hi;`0D$39f\"1'$V>h#I9O,QJ2P'*-J\\mf3\"\\li.Rt.KFPj1&s-22$!CN)Ze[mR/el?"
    "'EHS]mJg>i\"99,9\\,U^Q9)uU)\\c36Ao`$NDo)ISIg&IiJqu?3d3rfTfjT\"TH%03[5/H?[h7/tp>!WXVKc2Z,i*rnb1df4^q/cbJB"
    ")ZV/a0*(&4F9(S+V#WUX-NErBGQ9#iPlLRZ!!!<*;ul%[g&L16U&T98@f[qWfDhcK'*-\\b,QIfE/-%I+(BEq(aoCN'f`1(5qu6d!"
    "o)C!9p]'1O,6/2R$NL/,jT\"]KqYpp'`W,c6gAa88rr:aQ&-1bj!WWE)h>cF5%KPtt!rs/<jSu+Wm/QbYg]-F9#lqgA%055aoD\\gk"
    "kl1ng\"TZF>$NTbt(B>?R)#u_u4TL`HE<,5&AH4sqRJso\"-3,1hFT2jO]`2==q#AnE3<1T1(]_SUo`&(pq>V]?ci;Jo>5uP@4oguM"
    "U]4a&f)Ls7>6'3S'`]id494^I2?:)ah#H:3$37j@#ltV<n,Fs>!s*ND9E;s0huD^9.KK>Fqu:d<DZ:j[hZ'GP6iU'bjSgb3q>W)J"
    ",lmrE#lkV=\"9@6WWrK:'pAa7SQN,qDY5b*oh#I9O!!(+?[f;cqPQ+S^p&ED=m/LJn9E9271B8m)'EIh+)#s^<)$!#%m/Qk\\2?7.c"
    "/-$XibQ$#jT`>&lbPsp/0E;^co`+.T\\,a#=/-$Le`W&d81]Z#)l2M=q&-*1?#lsVth#Ha@2ZPl=gAaA;/cZ^gdJjj[hu>#'!rro5"
    "/cb2:s8N?)*WYL*nc&Xjmf*=gkl1ti&-1Ga'EBN]*<63B#65A:mJe:/%KJQjYQ*AW!WWN,[/]Cjjo6M)j8Ub4.0(.arr:UMhZ!l^"
    "*!\"@c.KJW2(B=pF(BE4inGhAFqu>p\\\"T\\,njT\"!7k5X-7f)P=@4obQ__Z/p$qu?To+TMlM#QP>70ECeG%fk8^iVt)%ZN'1hp&>j/"
    "rr3`6hZ\"8ir;ZNk$io8d&-)k6(]_>Nm/QYVdf2]8,leMW`;^DLoD\\mm^&R<r$igM41]TB4`rGo8:]O;kQN)pE`rFcm#QRa&FT:P("
    "T`@^c8-%6@r;W;eeGh!!nc/OfB`BXb?NJ7Jm/Pc=_#XK8SH&<_VuQu%mf34bgAc*k`rFKg\\GmEHY5_)oTE!UE$igS6AcM,s\\,\\hq"
    ".KMd7jo6>$GQ?%gQ2i*/d/P<j#6>P>iW(>+lMo`@h#D0l;ub/D4919=NrX(unc+XMV>go'7f^1%ir=E,\"9;[,$j!^756%2R/HG_K"
    "T)\\fiWW0.$1][4Jkl1ngNrQlop]&nGq#?`]B`GI>rW!H/KE(NBh#Cja[Jr,cTE!mMOoYF[&-$PF701s=O8u6Z,67N=!rr?%h>[i_"
    "\"9A#mi;`EK$igD1&c`@@bPqYE$NLk@!s&)q*!#j8r;YjX!!\"hUnc&Ui!rsPG!<E#s'*.n/nGb$>)$%5Ili6VW)#u/eq#BCSqu?$_"
    "\"9;*qec5\"9/-#eQ&chM&p&@AZ)Z]a7!rs/</cb2:fDk@?3WLQ.+9:!mi;`-C(]Y-Jl2M7o'`e.2n,M>G&HE7?'`c5Q.KKMK'`]$M"
    "b5Wsl#6=/k,lmH7jSp5#70!Sn('*1j+opX&jT\"<@('*k(&-2_0p&F(P%06/&+TMcJ3<1B+rr3r<d/X(E,lmiBq>Ua$&ca!Rn,NCe"
    "m/Qq^UB%q+Z2Y+0'*,!2;?/BN#QUb%F8mZh`r@:a(BD#G=oc_F`W(Ylao?G_'`\\[CpAa(N$igq@(B>ET\"9@<Y/H6[i2#o<1!rt%U"
    ")ZW)%\"9?RD-ido\\NW6cn2?4-cF9\"]/'EG36li6APkPkqj2?6DNjSoYeWrQ0#$io/alN#92JH+[/b5^>u9)gsR*W[el<<-h7<rb_i"
    "*!$NLL]<M;L]@DSV>ou_cMul'&HIXf`W1#YWrV_j\"TX)R?2tH82uk!\"_uHb:eGb7'L]:3O&chn1HN+c]HiCST/-\"i5rW!i:\\,S8b"
    "EW7lr])`0;8,q-=X8h8\\HN;In('*Irdf10bqu?Zq)$&Xq)up9FoD^WI)#sd>ir@O.jo=3;gAg^C(BD&Hg]'_C+ohuN*<>:&dJr,("
    "o)C-=fDc*V.0(=f)?B+'$NLY:&HDk4n,Egsec,[N56+dcm/I.f!W_up.0'nZnc'1$1]Rpam/I.frr;Bchu=f!*<6HI\"p\"K!63-r`"
    ")?BC/p]&P=!WW6$f`1XE+op-m!WXYLe,T=F6iclZ-33-,#QWf_f)H6\\.f^gp#lsJpr;Z3b!WXGFpAZ<:4od59b5XI%s8N'!j8UD*"
    "$31M8r;ZTm561KY/-#tV\"T[3T!rsJE5l_Z#rr5Uk.KIiqQN*-Jh>^LUmf(r?\?2utcq>Um(*WQ`O]Dpgg.0,>-2?,9/=9'NFT)\\9Z"
    "q>UQs;ui$[kPs05`rFusXT4L`-ihcs0E<*na8a'W+TRr1PlG7nXT'pRRK0nu]`/uP\\Gl[3`;e]o'`Ui,9`S;r70)ZRbl9U%s8VEb"
    "ci=%Fj8WBa!<=qV\\c6=C.0(%^s8Q+\"e,TIKdf38H,67!.irA9CV>kT9IK/=,N;q6(;#ds'HN+3M/H?+X'``O[E<%0_e,NVOg&L=:"
    "ec4q7dJpTRHiOl]@fW)#YlNkb:&nN!#6<3PX8bop-30>2q#;E9q>eM7H2n!Hkl9!/@0#$\\2#oZ;>6(Q#WW2Dd;ZId;q#BXZ+9:!n"
    "huBhYmJd1e(B>HU49-Q*+94+rSGtVMir@.%j8Uq9b5X[+df>@,+TIu3/HG,:b5V_I>l^5k1B>u*8c[lNPQ*!1!<>\"X%0/itTE\"Wb"
    "=9'lPBE/29qYr2K/cZ^g.feQ.K`<J#kl6SArW%HJWrL?Ep&?!3g&K%kY5c09kl3(3ScIUH!<<u;OT:UG7K>%@49,]g,leATrr4/B"
    "5Q@5QPlL%KJ,d%ZoD_hk*<>.\"nGfip2ulbUlN#uFZ2`\\\\+TX=uZN#CS\"p!KZ2?7@iD?0M4F8kM)o`)i/.KCgrh#FtcW;lbpIK+Kk"
    "/c[j2%0/TmDZE$&V#S%+$ige<o)IhOs8PXjN;jt\"560.3K`K$j]`8NA*rl?B3<56BX8j@C$NRj>\\c::])$'7-YQ\"V'[/W,cZ2]pc"
    "6i\\/+!<CgQhZ$s`;?'r&p&@,SRK)=IA,pQJ,lfFqg&Gad)ZZW4,lhNW=odL\\bPrjg5QG<pV?#fZH2r$ekPqX`Zi:=3qZ#aZbl@YA"
    "'EHth$3:#(G5i'QiW&NL7K?cq`;nHgjT\"oRo`\"mkXT'.<p&DN$kl5H$!s*rP%KP)[6iS&)ir9ep+99.U\\Gr`3]Dj,V<rh:]Wr=RM"
    "^AfS]WrM_k&HGc16i[Yr=THA@!WWo7kPl\"l#6=2m#66IYir;sX#QRNu7K5@J2ZT!?9)sSD7fPFJ\"oonKgAd!//-$gnH3!R:=TAd/"
    ",66s-rr7uYaoGiO*rmMc6iX:g,QKn+KE$W*/ca8u`r@Cdli,oD!rjSI=9.+Uli6b['*,E>;ulFfrr;ip&HM\\-rr;fo0ECJ>lMh+i"
    "#QX2jo`+^dnc/Icn,EFh)upuZ+TNG].f_7'hu<ZV*WQTK#64i+$igY8pAa^`$NM4Jp]&_Bli03M-3+b\\(]`^up&EnKmf*:fhu=8g"
    "$NL>1o)IhO%0-P3gAgpIqu6WrF8tJ([K\"YSF9$%T9E;9r7KHTjO8gX/1B:&J\\,SquQ2_j)ZN'.gP5jeI$ijZ7eGlNK*s(m2-iiT5"
    "2ujisK`K^(-NL.H56/IuC&j(j#ln`?kl9$0o`)N&GQ3X%8cLsSh>ps_%fdpUo`/e.\\H!$<560F;m/KQU/H83?SGr-['`_\\Cec/>D"
    "8c\\\\gjo15>rr9,#U&V.l])V$p^]/9R>6'HYV#R+fd/P9iT`DS%DZ;`sF8uXJG5knKg],+i\\cCI`dJlB1ZN'4i2ZTNM])QUIM#dJR"
    "'*&jL;?-+bZ2a=nh>c..aoBWc:]SK7L]9..Wr][/XT8\"nlMi(/kPs<:hZ\"Yt#lr!FoDedhnc-f4&c`sQ!!)'Zi;`]SrVu9b-33<1"
    "'*&OCV>h;2jo=-9h>dEQo)D>_'EGK>!WXJG!<<*\"&-)n7jSoSf\"p\"W%,QRlEm/I=k!rsDCoD]-t$iokun,EIi\"9A&n&-+3\\q>UTu"
    "%ffc5('#'L!!\"/Bir9Gf.f^:a*WSG*f`1C>%fd[Oj8T\\k)#u,d&c`UGec-Zjq#Bj`\"98`.pAa+O.feH+*rtp4!W`)sq#AtG2ZO'_"
    "e,Sh8f`0A!e,Ls!.f]hT+oq-4*<6<E#6=&h$ih\"Bj8\\QIhuDR5q>V-/)#sX:rr;<amf!gu56(NY@f`\\3Q2f51\"T_g*WrSgm2$)A/"
    "(BS1J;?*ZrqYr;Mg]-:5=oY>uZMt[B\\H$pT/c_\"5X8aIH]`)+8[Jq'FNW6uuo`3GAEr[-Z/cWTcV>qY;<WE='%09i:>m'Wt_>m^="
    "I0!pZ?idV8+TSbFl2ZbC\"TX#Ol2Ss,'`\\gGrr4&?h>[`\\ec5@CqYr>O(BE(e)$'[9rVmK1\"p\"Gul2UDU)$':.1]SQs%05Sk+TO+p"
    "&caijn,Egs\"p!EXlMpMV0`]r-p]'U[(]Y'Hn,NFf$inKNf)P7>rr;Bc#QQ:R*<>7%+TN8X1]Ze?'*.D!&-)_2k5XoM(B=sG#QXo)"
    "$39r&o)B7$iVt\\6mf25F%fe*[n,Eaq=TBQE!rrB&rVu3`jSpk5lMhn*49-H'63-3KiVt&$qZ\"b=jo<6unGa+$,QR32i;`3E4ok6T"
    "irAlT+99C\\.fdio%fcb5pAYa*k5Q(poD]m4nc/4\\9E>\"jqYqN8&-1tp/-$=`5QLNX/cZml)?@VRpAa=U%flP-&ca<[\"9@3V/c[m3"
    "!WWl6)#sX:mJe7.\"oo;:Zi:R:iW&<F,QJ2P'*.:srVu!Z'EHth)?BF0+92fMjT#&U.fe?(qYqZ<%KJQjl2M(je,L']YQ\"_*h>\\>m"
    ",lg[?CB-a&<rWO,%0/?f_>b&GS,g2#huBMPmJkl=R/m3bkl4?WbPs<ua8_D(k5RIBSc<a2_uOWR1B7CTB`MWC.KCpu-3+k_dJkQo"
    ")?8Upo`*eJ8H3o7H2h\"H9)u$lK`J=V9`SN#70\"M3Y5lK?+90F_;ZJ<G<W=EHYlK7Q(]ZPr\"99/:rr;9`$in?JpA`G<f`(pOg],Is"
    "!<=\\Orr3*$'EI%j)$'@0)$'X8.KCt!q#;T>%055amJlq\\kPkYb$NL2-i;Xet$ih[U'`cea\"9;*q'*.e,,QJ8Rnc&[kd/Ps'n,Egs"
    "'`]*Oq#BOW(]a:0.0(aroD]R+,lmB5\"99#6#QWBS%KPSio)B1\"hu=>imf,HN.KC7bg]-gD[f?%##65>9lMp5N-32$b/-%$t8H9;%"
    "oD\\djli6VW\"p\"As\"9@cf$NTSo%KHM0\"T[W`jT\"$8li.=ms8OMJnGi%Y\"9@ih#ll\"H&ca?\\q#AqF\"99nO-NNN5f`1jK0`^&0r;S&C"
    "<WHM-(]Y!F)Z]%#e,Lfrqu>jZjo>2Wq#:U\"cN!qEnG`aoqu7H4ir@I,s8V$Wrr;Ti!WWB(irB&YgAa&2!s%*U_>b,JpAa+O_uBi>"
    "#6;+1'EIq.jT!p56i[GlhZ)4-i;`QO%KPMg#QX5ko)C!9eH&hQ/H@=$AH1ZhC]Dl`f)O_.R/]5J?iJ%FC]Ld@ci=[Xq>Xq)!W^CC"
    "0EA`b1'#o+C&dZ$;#h(+oD_PcB)ZBB56/t.`;`a98H?m4ZiIl@p&B^FRK#&BhZ%m%C&`bb2udOjH2h(JW;ejWB)lKD?iMn^jSoVg"
    "@fLWPc2]s,WrPop$infWg&VidA,rM+lMoN:MZ;3+@K/7d0EA'Og&G^c<WF0>eGh6&4T?\?#UAm(OXoGR)o_o$qPl4J[JcMA@Erc%:"
    "nc-Q._uO3FUB&.0+oh98e,Z]Qr;bCKbl7_D$38$DP5Z'mR/cCLX8iP-TDh(U5lWqGL&`q.,QLsHZ2cocCB3Gq:&pd`h>fD5kPoQ&"
    "U&U,PJH(N,]`4W)7fgL,\\,R?GH2l7lrr@3CGlXcCO8c?`=oZkLk5^;;TE#u5YlEtf<WHP.gA`8sL]9aC8,pU/7KDKLf`*E$QN%0h"
    "Y5k^*j8dC'FT;OE_YtYX9)moNZ2ZW[)Z`t>_#^8/(]jO6nGf6_k5P,TiW#&?r;RW6IfL,^FTC4teGe;(M>o.-Y5jXb/cb_JUAk/l"
    "eG]mWa8jon=TH>>,66Esqu73-ao>uQK)_JD$3>,H9E7T`h>\\Z![K*f;Y5ajhbQ(uN?ie4G7KC=)A,sXLrVuEfC&tF9#6<c`YQ%&l"
    "rVot!0`S<UG5j;tI/fQ6.0/l;FT;^Jmf0<fqZ$Tqmf+X7^]3Ks\"9=P`!<=,?-NHa<gAXVCf)M*:1B8$fAH3bO@/u&^c2c5k=8iX/"
    "Y5QoNf)OS+5QKL;,lb[[2#ju`o)EJ*,lga@U&[%Nli/./+p\"88ErVL+KE1TCQ2i!)XSiD)MZ=7f?N7G6dfAS2#65\\CaT&@A'`^Ju"
    "lMlP;F9'D^c2TR\"T)Wd1Rf@I0^]/rdU&ZbFmf+s@q>\\b?(B@G8Y5ba,WW%\\SMuPd;*WO[ib5_eJ])N`LVuMt\\7/mYq$34rD<WG#X"
    "JH$bm0)iE]i;^t\"Y5kU&+97,rUAng)DZ;m#b5YHBbQ(36-NMd!=THeIbl9F!9E=DYjT#5Z;?4T8g&G\"OXSr\\/<W=iTO8o^iJH&4A"
    "o)JRdV#T0J*rplnMuj4`K)HDa*rdnof`/#QkPtGZ_uB`;M#YHo3WT!Sr;\\YS#67j+$39Sqhu=Vq,60=r$ih+Ep\\uQ?h>b(d\"TSu3"
    "$NMOSnc.SJpAY^)li6n_#lk).(B=jD&HF3Z$NS3H&HDk4m/J70r;ZNk\\,R*A,67'0)?\?c:rVu`o#QPJ;q>]:N&HLA]'EI7prr;0]"
    "*ru*9jSoVgf)On4#65_D(')DT=TJ$m#QT\\\\qu=h=+op<sF9$diDZ:[V&-0NHaoCr3&cht3dJrP5V#LW!+ojh-^]4<563'pa%05_o"
    "%KJ*]dJtBiS,\\6C$igJ3#64`'li5--DZCIOM>r_<o)9:&,67E:mJjfuh#F;PoD\\gkcMp-0dJjXRqYr;Np&=7V?2nL:D?&_t490O("
    "\\,Su\"l2aETYQ+7p!s%'Unc-)u`W)q<@/uVlD#^R9%KLnV_>hsbYQ\"V(8H9V.BE(9tao:2trr42CHN1PU_Z,&bK`AphQN)10OT70;"
    "hu:Rndf?EJp&BmKf`+JBlMpna70!o\"6NFLlPQ)O$WrT^1qu>1Gr;T.b)?:HO-NMs%o)ISHp\\u35&-+lo,QIoH4TOsNj8\\!9\"T[EZ"
    "k5Pkj2#u/+o)I&9kPt/R1]Ra\\8-&Mdli6MTn,L<*#6;aC,QJ2Pnc($<!<DWhj8TqrnGhqV&c`CA-ihTnc2S1PnG`Xlg]%``k5QD$"
    "hZ*3Iq#C!d+9;-8#QPJ;i;Y8,q>\\81\"onr0\"9@K^qu=\\91B@\"G#QPbCYlEqe,leb^df1Bh%fd%=$39)cpAYF!hZ\"Pq(]YTWjSoSf"
    "'`e%/lMiF9+TM]H\"99GB,QPsd)#t!Do`+dfoD]s6p]'1O(]aO7nGiFd4TNt2('+\",OT'.tOoN/plMo$,@K<)%LB%nc`;cb8X8njl"
    "YQ2?9f`+hL8cZa.\\,T>*$NQ[r7f_uXec=M*,lf_$&ch7t6N?o^[K#^q,QJDV?N4O9p&D>tH2fJs,QZp)@/o0bh>^=PV>sj$!W[EE"
    "3WL<'r;X&&'*,fGB`P47GlS<RhuD7,oD]j3eGnh6!!#+]pAYX'nc.&;b5VqOo`#=\"nc-l6)ZVDh]`6@Yo)ItS*rlKFgAfe)iW&$>"
    "ir9Pi,QKFsp&EYD&chJ%_#F`A$38l]%fe<arr:gS*!#C+_>aQ:fDiG^#64f*s8O_P3WLT/p]'+M2#uY9o`+C[&HLG_p&FO]*rsdi"
    "\"98K'&HF?^bl>3Qnc&go\"op\"NpAYg,-ij/Eq#B.Ll2U2O$ip/(+oqTA$NL/,hu=_t[f>^o<rfu7#65nIrr;rs'`]]`-ih?gqZ$3f"
    "!<<f6s8N-#*<78`!rrZ.$ii'`$32^Z!!\";F&HERH*WY[/%KHM0!W]D'0*'W(&-1kmhuEBLj8[U.\"p!Q\\('#ib,60:qh#AGrec,^O"
    "mf19+kPkYb3<2)?p\\tEtg&L16rVm*&m/IUsfDk@?'`dn+'*,`G/cbMCm/IIogAf%i\"98H&q#;'/l2TB8qu>gYnGh#<%06/&.0/o<"
    "#QXDp+TN,T%KQ/$('\"aC$ih4H!<<r:!<=&=+oq?:(')SYbl8%N#64f*%0.%Ad/WqA*rm)WnG`^n!W_<]hu<ZV$NT;gqZ#7Ks8VTg"
    "m/PN60E<0pmf+[8hZ*<L'*&sOrr3o;%KIOMq#BCS_#HLs3rhbN'EARB'`]!L+op'k+9;E@h>[f^+opL\"iVs5b\"TS`,$igh=#QW3N"
    "&-2_0oD]j3p&E&3li5f@q>VE7\"TT29\"TT/8e,KUPr;Z?fgA`i,rVnJMdJkj\"2?4Tp!<<E+p]'[]p&>6s&HGQ+#QPA8[/UC3'EJ%1"
    "$33QrjSp%soDdPEp&E_F$31\\=mJf0Hnc/=_*WQ<CoD\\djk5YAZaT()rn,GEKjSoDairAoU'*&F@=9'WI)?Aarli/dAk5X<<\"TU.T"
    "eGo(=fDc*Vhu=)bmf+F1!<C:Bkl2q/o`#p3'`\\465l`G9.0't\\'*-P^\"98E%gA`,mdJs%BgAgjGp&?*6#6=c'!WWK+0E;7V!rrW-"
    "o)JC_ZMt^@lMo31%flS.c2TR\"*!#=)#64i+]Djtn'EC;s\"99\\Io`+Xb&HM>#o`+L^!rs,;p&>j/o)B@'!s%?\\+TTmhli.Co*WQ9B"
    "#64r.%05;chuE*DfDcB^!!!c7j8[j5'*-\\bq#;$.MuV3)i;X&_lMp/L,60CtqYqW;2$!%D!s$7=&-*=ChZ!]Yq>^9j.00;GhZ*6J"
    ".f]VNo`$$6qu7];!<Dlo.KD7)'EJ.4kPt>W0*\"6;\"T\\5qqYrMTg]&f)nc&Ui&-1>^0*(eI7K>FK'EB$O,604okPt5T#QXZ\"%fl(u"
    ".ffJHg]-\"-g&LRAnGi=a#QXJr$32=OfDcH`!<=5B2$!4I1B?&,/H@4\"3rn^K%KJfqj8\\-=&-2J)eGo1@jT!p5qZ\"tCm/QbYf`)*T"
    ",QJ;S)up<G_uKE0+TV07k5Pkjqu>IO%fl8%2ujZnp&FR^nc'R/)ZTs?dJs+D&HECCoDcc/mJfNR$31_>)ZU?J)$&+bp]&tIj8\\`N"
    "h>[][p]&/21B7X[)uq&\\$ig_:r;SkZhZ*WUh>cpCmf2VQnc'X1jo<U*#65bE_#Mg^!!*#unc/:^hZ*!Cp&F@Xi;X,aXT-rQnGhJI"
    "\"98l2-ia\\V%05Ggdf1WomJk`:kl2V&h#A5l%KP>bk5Y/Tr;S)D3<8@Eir9;bbQ#`bg&DN^*WQ9B#65nIl2TiEnc/Ico)BI*jo6>$"
    "k5XTDhuE]UmJlYT(]Y?Pr;Y:H)#sd>m/QPS-33K6'`dY$eGnY1pAaO[qu=n?'*&.8bQ%&2pAZ?;%KPDd!WXqTPlOPZk5RIB`W34C"
    "cN%&H5l\\1k>Q7t.a8[srjo8<\\XT'@B.0'YS/H@d2o`.)Sdf29+GQ0i+JcE[hd/a4H[f76Gn,Q2`q#AJ8hu>n@<r_+Xk5T5tD?0>/"
    "LAs@9fDj\"nW;i%\\_uGeua8]ZME<,>).KHmVT)YPbn,N:bp\\tHuaT)5=\"p\";q!s%`gp&?*6\"T\\8r$31P9p]('h4oc>u0)uUbg]%Z^"
    ".f_j8rr4>Gi;`*B!s%-V('+(.%fcY2!rr]/`W+0^li.Uu(]`n%$ig\\9\"T\\8rgAgI<,QJ__+oibdg&IfH#6=#grVst=!WW3#bPqtN"
    "*WQfQ.KCt!j8\\TJir9#Z!s%Na%0-Y65QLHV!<D]jjo=ZH)ZU*C*WYU-*rtX,k5Y/To`+gg'EIV%0ECnJ3rn.;kl9H<\"p\"#inGhGH"
    "('\"U?kl9B:.ff8B*rlHEg]-.1h#IESo`#=\"kPrd+bl@/3$3150nG`jr4TH/rkPlM%j8\\$:63%Stqu7N6\"p!`apAa:T%fe$Y.f^an"
    "n,F@-r;R*()#tr_-NNuB.f^anm/J%*1]RRW%0.=I'`dFs.0(4caT(f1!s%9ZkPr-nirA3A\"9@H]\"TTMBh>be#!<DcleGnA)*ru<?"
    "[f?1'$io&^!<=\\O/-'/[9`Pt0r;Qj!mf(f;T)b>\\fDdi2+ooabC]G+Kc2Y*L70%H1B)agj494(7$N],aK)jU)?iUT8?i\\CMO8tCB"
    "6347i)Z[#?df2u@7K<Ji1'$\\@lMiL;rr:CG#lq[>/-+i4.KIuu$iou#=97slblGKXhuD+(AH3SJ[/g7,n,FF/GlU83&cjumTDsNC"
    "2uj-_JH-&X2?9r[8c\\G^eGg]mhZ/Q7Z2cZ\\F9&0;*rs4Zqu<2d9E;9r9E6C=`;dOMH2u@mG5t)2@fPos[/]4eE;p\">6NHWU+TMfL"
    "3WLo9EWH\"9<WGJf<;ums$3@[;0`MI[(BEUtF9!roq#CBokl:\\_jT\"ZJoD]p5'`ctfp&F7U*rta/o`+F\\('+@6f`/bepAZ!1_#Ng%"
    "oD^TH(B=mEdf2-(nG`Igl2Sj)&cgG]$31/.*rsgjpAYF!-3+GSkPt;Vkl2\"jpAZ-5c2[D8#65_D\"p!cbli6ta`;eoul2ToGdf1ft"
    "&-0uTrVtmW)?A=fbPr+Rq>VfB*WQBE3WKNf)#tu`!<=>E\"99kNq#Bg_a8[jo&cfuP#ll\"H3rfckn,F4)ir9\\ms8VWhhu<u_0`]W$"
    ")?B1)oDcu5qYps(-32EmhZ)X9(]Y!FiVrrZ$31;2qu>FN*WXUfrr:1A/-$jodJjRS8,o:_%fgeRFoWQ`hZ$OTec-3]*rqB&M>ul@"
    "!<Bq8g])*jbPqPBYlLU\"9*\",TKE1E>QN3i]c2Z5la8ej53WN(YhuC^rgAgU@(BEn'S,[4'j8V[N0E@+5a8b)t])QLE9`M!h9`VO#"
    ")urD-M#`A3j8VIH>QC2lk5Q+q'`W+NcN-oDU&b&iir>SLf`.$3r;Tq#V#OQs&ce@#])G(t.f^:a#6JB8#QV74A,uK+W;kcSZiAPT"
    "j8W`kq#;]AcN\"CS9E+AZ!WW]1H2lRuKE%59.01.`mf4%&*WYs649&dk2?.(b?2u\\[nc&jp*;qMjI0%mu'EA@<k5R.8?N:60'*)VF"
    "lMsESB`PO@^&_XAMu^ounc)8`h#EoEq#C[#q>T:O;?1D2O8nYJ1'!mF^&JWD>Q@k+*WXspN;q9)9)oD$pAZ<:,60=q!<=MJh>\\Jr"
    "2?4!_;u`![^]3d%%fh@bo_s:=f_oahZN&,J8-'b3'EBQ^/-%7%pAa4R&HFTe,lduH#65VA-NF,H.f_g7p&EVCjo>2W'`e(0rVuHg"
    "ir9Sjq#:j)&c_q4rVn/D4934tn,N@d(]a\"(pAaX^rr3H.s8O/@m/I[u!rtpn'`]]`nG`Oiq#C?n%06G.-iiB/#QX,hpA`YBeGoFG"
    "%fj<Ch>_Ts\\Gr*\"'`SmJ@fY3^2ZP`90*#)R;#m!`aoA+9U&=H\\ZN&\\Zo`+Uah#ErGaoH,T<<+*@K)^/s0`Y8TFo]kg8H<Q,2#r7."
    "s8N6&G5p4pbl=45_uDLl#lqpDoD_qnOoIiL1]X<N5leOs&ca$Sq>KOWao>rP?2trFNrFD(ci87j6iWSST)_@];ZO!%)Zd)AM#_Yt"
    "*WRtr/-!'Y@fU6DW;me9)ZUr\\o`<eHnc4+<,QE&h=ognhl2P8oli/\"*WrMDba8[dm&H<\"94o[G@NrPgP&-*7A#6:ItT)bVbMuWbU"
    "4TL!4F9'/Wkl#/p:B5eBmf1H0U&V%jQN<$FB)h#n[f<r=1'!mF3rcnnq#<nb$NQCk9)hTc2?7Cjqu:m@$NTSpB)iqPK`=@<L&Ved"
    "K`G'O)ZYlt7fY@FdJjs^g&J8V+95:>GQ0r.5lb-jWrES0iW!lsbPa=!H2pV=@fM5a1&mC9])QmQYlFe)(]Y9N[Jru%pA\\h,`rA(\""
    "`;cA-:B:.h56#[(=TL)SYlE,OQN)C6,lmrE[/ZTp\\,WH.*rrMEOT,soRK'&^g]*-2;udp=rrDQfqYqi@o`%hiY5b^*p&;>t#lu^Z"
    "kPtJ[[Jr\\rR/^k#PlSo+\\,WH..ff)>h>Ri`7KHfqo`#s4,QOM<+99afR/jbtZ2ih_+oj+o1B7%JbQ$f,,6/P\\ZiB.e+TP19i;`WR"
    ".fg+Zs8P+ZPlIQZg\\tmeVZ.,+j8U)!V>qkA<<'B*o)CTJI/bi\"6icNPqYs:j56'mI)#sa=<r_%U./sAL'*,$47fWtu:&ruIBE66U"
    "li.:l)$%JPn,MJKli46i(]`Cl2ujZn$ih7I$iou#4TPN^&c`4<`W%Ihmf2;H\"p\">r+93)UhZ(k#jT\"*:jo5Yf#6<T[+opEub5VJB"
    "rVmo=*WYC'56)W&,67]B2#nd\"m/PrB%KQJ-fDk4;$NT_s_uC>L,lkRW-NN</j8T\\k*!#C+o`*qN#QXf&m/KKS2$!=Lo`\"mk#6<*M"
    "jo7\"7'*&(6XT.nli;_j;jSotqf`*l1+92uR5QEYA.KDj:nc&ams8V`k(]a4.#lla]5QL`^jT\"-;o`#g0p&Fgeli.k'b5WL_l2Sm*"
    "n,M2Cl2UATk5X`Hs8Nf6h>c\")1'$_AmJe4-\"p!`a)Z]($qu7-+rr;Wjrr3Q1j8[g4!<<Q/cMnX[qu>^Vq#:^%n,N4`o`+pj0*(_G"
    "qYpQr(BE1hli6DQ\"9::ZbPr=X!WXqT'EA[Enc/+Y*!#a5!s%*U`rGB)rr;Ng\"op:V1&qX]%0-M2i;WiYpAZfH'`\\77$ib,FjT$q7"
    "f`6p0M>]U=?N4\"*cMos,T)V^hp&8V)rr@rWnc(`P[fVio!s#4tMuIJkLB*V?)ZX4D`rHeSP6&N\"kPp)1RK$(_L&R26BE0Ra$il@g"
    "LArV%)$\"IP/-\"W.B`E8W:]F&fF8q^/]`/WET)eH]nc/@`*!#C++TO%ngAgjGlMouGs8V]j&chn1mJd=ipAb'j*WQ?D$NU&'$39o%"
    "&-2J)2ZP!$(BEXu&-)b3q#C?ne,T%>#6<Z]qYpQr%flP-hZ\"Alnc.ADj8[C(c2S1P$39r&)upKL)uq&\\\"TTJAqu>dXkl1kf'EBN]"
    ")?AUnnc&[k!<<H,*WX@_-iic:\"T[N]*rqf1p](!fo`$rP&cht3&ch_,!!)or&HE:@li6tao)CWKp\\u!/`;d+B%05_o1&q=TlMhh("
    "nGhSL1B7FUq#:ErlMh+iqu7l@gAg\"/qu7T8\\,XbRkl2+mb5^T''`dFs(]aI5$3150huEBLo`%&Sli6)H,lm?4h#G:l_Z/Qo\"TTMB"
    "ec4S-s8V6]!!!Q1g]'&0+92BAkl:>Uo`\"mk+93>\\rr<#u.KJ-$\"p!uh%KH_6m/JO8fDkOD2ZW^Sb5Wmj*!#.$li5$*#QP#.kl:V]"
    "lMocA*!\"Oh+oqQ@o`#0snGi%YDuV9eq>Ld&\"p%?sQN5S98H?I(D?!H5\"9:C]^&L_+T)WF'g\\t[_rr7BH@KB\"!\"9>+p_Z)k#WrNh5"
    "_>o5g*<8>($N[m>8H;Te1B<R;EW?jTC&d>rVZ3:hZi>p_9E5J$^&NQ]h>i$*#64)i_>bqaT`>B!oD[AA_>ef]-NNc;TE%(S2Z`OL"
    "!!([O&-+NeQ2bCp!WY.Z*<=goYlD64[/Q<i_>jB3ZMt(/a8`mRD#]q(lMh1jWrH3%AH2o7YQ1!hPQ+J[ec5\"9Z2`td$ij<.TDtA\\"
    "!!$@+KE.hKC&g'k<<.@FZ2`2NAH2]1\\,V?cbl8gdo`#s4r;RH2r;Z?f'EARB1B7X[*<>^2!<<o9mJesBo`+1U\"TUUa.feZ1e,KaT"
    "e,Sb68-%lR$NU#&g]%W]$NS3Hci4j_$ig8-#QP&/$39l$jo5;\\lMpGT/HEZfrr;<ahZ$@O.0'GMjo6M)rr;6_iVser'`\\L>nc&mq"
    "oDe(T%KHq<q>VT<o`*VE;?55HfDkUFq>Up),lenbq#B7Oqu6g\"*ru6=#ljr*1'##f)?B=-)?;Vpm/P3-kl3jIqZ$*c+TNP`#QXW!"
    "f)OV,nc/.Zp&>p1#6556*<?$;kl2:r\"p\"5oj8TSh'EIn-li5rDq>]XX%fdpVr;ZZo/H@[/;#o)F@0#lt6N>C3.0.<dh>^7NQ2feB"
    "#6<?T56+%Nh#Dj'4oiP$+oo7T'`\\mI;#oq^492J_\"9AH$s8Q4%\\c:Od\\c39B_#G2N+98/:(]`\"aO8iYh%KFuZ[fEZ4)$$`<A,fm9"
    "kPqI[OoOtOIfBEKUAsuf\"oqL#SH)+Z_#R@52ZQ/DH2j31PlE*1Mu[r\"W;h/C!rtF^o);el8c\\8Y&cjWcmf*Lmli.FpSc?\\.\"p!T]"
    "$3-(d)?9g=8cW/t@/gH3iW%O0j8]#VU]842nc7qS&HF-W2ZW%@R/[TqQiL=j&cf$5=o\\O&)?-uBfDj(ps8U^NEr[*YXT.eiXT5F&"
    "+TTad560O>o)QT+X8n(Wqu9LnUApAU]Dn)pj8U/#$NOi@J,iLJn,K$[f)H0Z0*#&R5QL3OI/h=hb5Wsl!<<u;(B>9P)Z[JL-ihm\""
    "A,sLHeGmViDZJ&_WrFdR%fjBE1B/j)Mu_T3QiQ^W$32\"F\"TS]+1][(G$39u'kPm18*<7Simf1l<kl997$io5c$312/i;`]S#lk_@"
    "\"op%OmJlbW\"p\"2nnc/Ic'EB'P\"otn-[K#\"]*!!JJ(BE@m%flS.qu=tAlMi43('*b%p&?!3aSunR[K\"\\T&-)n77f`/\\rVmo=kl904"
    "#6<!JD#gO7J,lhRQ2gXZ/-(\\1)ZZ3()#t3KJ,k&taT#ECfDkmOVZ/j\\qZ\"/,-NJSpjSqsT$39l$li.Y!?N?8hJcP9>A,m/Am/J[<"
    "qZ#RT9E7BZFo^:squ.6/EW?gS?iVeZ/cb,8`;iF/])P_0\\,Z4&+oab,.fU4`XoI\\ea8ZqT!WWN,,QPRYq>^[!r;X;-=odsjq#B\"H"
    "4TH)pK`=XE+92TG8H<u8(B>6Po)SLa7K?`o(]`In!<C4@8,u*ZaT'-Wdf8h:S,`Ng\"TWoLi;_R2C&fLZ#loh^'*&4:)ulK/;ZHgu"
    "56'46\"9@ihA,WG-VZ6#_\"T[BYiVoSOm/I+elMpSXHiUDN^&RBtgAbpgqYpa\"(]`q&*WR#WIK5!#i;YP4mf,EMScBQ,TDoE$/H?7\\"
    "_uO-E\\,ZL.[f<3(aT!%VJH5-<0`Ws/QN(b$`;jWQhu=Mn1]RsbPQ-UB\"9=2WoDdqPAcEMGI/bu&)$(o]0*(bHB`H<Wf)HZhE<'tX"
    "2ZS4)AH4(XCB57PI/l5,kl5T%K)aj1VZ>]UPQ-%2fDdW,CB-Hsl2M4nli.(f@fHQ2NW@o81]WR8p&>s22ZOcs]`2LAYl>F<RK-Rm"
    "kl3+4=T9!6j8U8&;ZK_s>5oZEh#BV>kl/a)?iW\"`.0/3(\\c83#OT#dkkPsTB\"oo\\E.KDg9M?*&D'ED&3)?A:d+TW2U.fmNen,V\\P"
    "H2h.L,lg73XoR)Rp\\tHu]`2RD#6<EVP5cR'2ZU)^<<+cSZ2]:R$ilCh0`],l/cbVFIfC/`3<6Mf0)mF%B`O7q8,s)!/-$%X?2lka"
    "rVmi;$31e?])X;\\)#sd>c2\\LXi;WlZklC)MA,p3A$33$b4TH)pr;Z`qWW/Lgg&CgH*!#R0d/Wn@63*DR-iX>M$39i#fDdE&%0+oY"
    "dJrh<<<!7'kl8Et$ilCi0*\"QF-31g\\Y5c$5f`(==h>[l`M#K(.ScBB'/H?jmp&><u\"TU7W&-*pTm/Qt_&chA\"r;Z6crVtaSp&Df,"
    "+TU0p56/t.l2M1m'`d7n'EIh+qZ$Tq-3,%dj8\\lR'`\\sK'`\\pJdf0aVs8V]j&-0`Mm/PuCk5Q(p*rn+thZ!QUo)IGDirA!;('#0O"
    ".fd6^k5Y>Y!W`&rm/I.fp\\uK=l2M@rir?Ui%fl;&mJlALp]'=Se,L6brr;<a0EC#1!!(.@0EB2om/I4hf`0Y)n,G*Bnc'p9irAZN"
    "#6<`_%fcb5&HDk4i;XAh0*(28f`*E$a8_h4%05;c)?;Vp$NLnArr3$\"iW%@+jo<U*nGhYNkPsH>q>]CQ$NN9hg]',35Q<)2!s%K_"
    "li9-Jrr6g8+olW`GQ<O!l2Mh)H2o/i`rM\"t2uqP0mf!k!WrHu:YQ#mKIfCbr?i\\7I63+.fVZ09g>6&mI8cZm2[/]q#huC@h0`Vpg"
    "=TIF]0*$b._>[71GQ-k-nc*\\29*\"kh1&q[^0E:eH*WQcP/c_IB,lf_$\"9I`d\"ou[ClMo?54TK'n$336ioD^rQ2ZRmtY5T^H?NBg\""
    "j8SlR_Z+*GqZ!l%4oi7q7/]%DeGj=b('(E8OT.EC]`7m/ErW!9l2N+2,ljG7gAbjd-ic4-1'$tHec2TJ-3+k^mf*XpaoDA?nGhAF"
    "li4s(lMhCqmf+d;*<6BG2?3dY!s%QbpAZ$2i;^gs`rGl7lMpYZ,llQs+oi_chZ#b>p]%Z$l2M7o\"p\"#i%KQ2%jSqmR/cZ4Y,le;Q"
    ")upQNrr9Y2g]-I:!s&)qi;`EK2uj-_\"T[T_)#tr_'EB`c('*Lsp&>@!(]Y0K!W_KbpAa1QrVu9b%KOoV!W`&rf`)9YiVu=H!<Din"
    "'`d(i-iaVT;?.+*+92`K)#tZWnc.PI+94M(q#;]A1]ZS9m/J\")qYqc?oD]-t)#uSq'`_/4ir:/%qu6`ul2U,MkPl=ui;XPmp](0k"
    "g]'55p\\tL!i;Y;-f)P7>.0't\\PlJ2lF9-F_5l_u+'`S78ci5$dqYi;O56)Z'b5VkMZN'@mm/ICm>Q?kd70#:HSc@FD^Aj&i1'$nF"
    "9E=bd&c`1;%fs?D3<0Hf.feN-@K<J0JGt]3'`buKScE*sJcA%:nc&mph#E-0p&;N%\"TV'nec3)XFo^=t\\,V<c;ucq!Sc8loa8\\I)"
    "M#ZK7JH%/#@0#Zof`)um\"TS`,>QF*jRfElt/HF6!9E6pNQiHLRnc/%W70(X5LAl5opAajdL&[SAb5X'o1]Yr'^].\".JH19%^AfAW"
    "_uD=hAcVf0A,i/$.fV@+/HF`/2?:l!9E73UnGYZQ!<Be4m/P**%0.IMpAasghuCLl\"TT_H/cZ+V%KHS2$ih(DmJl/F%fe!Xjo6_/"
    ")?:QRkl:JYo`*A>0*![++94>#\"op@XqYq?3[/VTUaT!Lc('\"pH5lgrbdJk<hdJk9gr;Z-`o`+C[)?:BM0`^qI('#NY'*&+7s8VWh"
    "!<<l88H8tq$NTMm#66=Uo`$?\?nGhDG%KPhpm/I7i1&qLY('\"U?6N@)d('\"O=\"p!id*!\"+\\1&r3m-3+\\ZrVm0(!<=#<gA`/nn,EUm"
    "+TV9:s8Vfm(BEe$kPk_d%05PjlMp_\\\"T\\)mnGiIe$NLA2*rlZK\"p\"N\"rr;`m#QOi)hZ%9iVZ7_;#lqI7,6/&N\"9:OaRK!To<rgJF"
    "h>cR9,lg(.q#<e_eGhZ3p&A:t('+U>bl=+3s8VWhD>t:Me,S,$ZN/h]iVs,_NrS)<'*-,Rq>Uj'#lsVuklBT?e,KCJ:]QFS>6*me"
    "$igh=quA/G<<*d7#m&KSp&?$4L]=ma\"of#3:B1b%ec4J*s8O_PQ2b7mT)\\<['EHkd`W$\\RGl[dB1'%@Sq#;'/aoA^I-30qC2#nBl"
    "&-(_j$infWHN31.hZ)()%KQ>)]`0M_R/a/cQ2_s,^AlgbT`>H#'*'N_<<*1&-ig7H@K>EfJH\"+!XSqkm%040ChuE*Dp&FFZOT5jk"
    "pA_K!.0/6)FoZI]TE'<=p&At2`W$AIQN5;1XT(<])us.B*rm5[-if&&SH%FFQ2j#In,N.^$36Rrg]&Z%/cbeK*WQKG)utQi^&JQB"
    "-i`uA`W%Ul)ZUBK3rfrp?3'-fRK*-`0`UG<l2Mn,#64i+%06/&/H>tT#QWc^qZ#p^o)J.XpAb0mhZ*-G!s$RFh#Gn(2#nQqmf2VQ"
    "('$#go`$HB\"98W+q#AbAirAfRg&L47*rliPZ2_-0h#@ue%KJBeq#:<o^Alsf#ls8j)up-BbPqbHg]&#hk5Q.r=9.L`df6oYkPl:t"
    "rr;Wj`W%UljSujlo)J%UUAoWA-NGe!C]Ld@\"98c.f)J5?(]`4g,QRW>ScB&s\\GtUh490L(W;sp;!W]q6e,KON?2sBnU]4*iS,X<*"
    "9ECL[UAk5oa8ZJH)#sI4B)ogK\"9:@\\0`X<9'`b<7/-%C)&HK6=Sc8ZiQN,#*(B<Rt;ZN<e#QP85!<=hSec.Q-63,I6V#UGo`W$qY"
    "q>]%G7fWepL]B\",OoUmL(BB?nLB,Eq0E>&PX8ajR0)uL_8H9h4&cfuPqu7H4$NKi\"r;X8+Z2Y^A8H3`1GlOcC2?50+ZiB7h]`6%P"
    "ao;ME3rmb0\\c8r7=o\\^+4ocW(8H?*sp&Fjf%KQ2%D#gC3cMos+NW1=*C]F_@_>iHn3<'Kh\"op1Sa8ackaT\"=%!s&<\"^Am9okPt/R"
    "RfFc8m/OEl0E<-o,lf%fS,`Kf.KJE,V#N\"H5QJ:o[/YXVJc?Da$NLh?nGg3%;uk_RfDcom(B5?S'ER7o'*&C?_>f;jWW*J/E<+;a"
    "iW$.^m/J@3,lg%-jo=lN_uJNlci5Qs&cb?#nc($<$NOl?j8U\\2ec5[L2?<@KRf<it`rG3$$NQ^spAYm.^]4!,$33s(qYu]Y_Z(k]"
    "(]X+,L&X.5!<@TK70$Hj56(cc$ip>-%KIjVao;tR.KKDH-ihQnS,Z:b\"oicGCB.`Bbl:'2V?!ImC&]X]\"9;0sW;fHil2UV[\"TdBX"
    "ec0pprr3Q12#qIm^&J38:B*lc0)uafhZ&uCk5PYd%fc\\3nGfutW;eUQci5[\"$NU/)nc-E)mJlYSVuJjZH2pS<s8R'<C&_98&HKHC"
    "h#Af'Y5VK'bQ);V0E5;W>QILumf*q#%fkhma8ZAD\"9>G#3<9lqY6!;U6ig`sAH-uUo)S@].fdNeDZ<?08,odmir@[2IK8=*s8V!V"
    "'`\\R@_uK]7P5kFZJcECa'EGZDJcD>AZN*l'P5a5:<rXZM6i\\G349>3VklC__*<8S0lMn[\"l2N%0W;j^7aoDGB6i\\D2])aJ`gAlm+"
    "rVmB/0EAHZ)$$]:DZ2!`9`V<q9)uU(lMl\\?`W&F.\\c(.\\<<+]Qe,OdqRK\"0*qZ$Tq%03U2*<82%#lma%FT=W+/HC;%'*\"<u0`M^b"
    "qZ$Tq!W[QI!<E0\"kl>&j%0.FLrVt=Gc2T$h-ia;K.KCRk.0.`p$ip&%&-1Vf+TV69pAa[_&HM(qqZ!/ei;`ZR*rm2ZkPr6qqZ#[W"
    "li6_Zkl:S\\)Z]7).00#?%05Vlo`*bIp&F4T$NT>hcN!82.0'nZ&-2_0li/C6oDdA@g&D-Sh>d$F495E]+ohfI$ioo!huD4+&chb-"
    "N;qc7HN4c\\2uo0B#QSE8$NT5e3<9$XmJdh\"T`:P^\\c2j6ZN$6k[fAu\",60%j0*\"!4cMrh&c2Vtfjo>2W&HEaMJ,jEc]`/WF*<;3%"
    "B`R2n'EHke%0-h;bl7,3PQ)d+'EI+lm/PK50*)jhiVtM1f`0k0H2o5k-NJ,arr;]l`rF<`4odSBo`$B?r;V-DK`Jdc=9(/W>6+3n"
    "aoAOE$31V;[f=hU/-%R.O8llm$39Jn'*->X?i]p#rVm6*hZ'YVSc;dlkPl_,%flY/RK',`63)$*%fch7h#GLr_uK]8?NBNo\\,Z!u"
    "%05Pj&cg_f/H>,;mf-SnW;k<G&-1JbV>uDOMu_Q2&-0uT`W+lr?N6&c-NI*G)$#Wq+TP@>\"9;L'_Z0B1MZ5%(/-+&sn,I##lMi:5"
    "$ign?`;c5*;ZM:I<WKZ1560aD!WZ*uq#>U>oDaaLqu=G2dJkp$ErW?C9)oG%qZ$Hm%KOBG%flA(\"TTtO(]Yf]hZ*?MZiAn^nc/Ug"
    ")uqPj&c_n3l2NL=mJkr@nGi7_rVu?d#lsAm$NMUU$39u'0)umjao;\\JqYqf@k5PSb%fdIIoD]'ri;Z%Bnc'p9hu=_tV#Lc%o`+Xb"
    "iVshs!!(II!!)Qh63-!Ee,KONXoC0WC]NSs4TMJ]$NNWr2ZW@IJ,afo2urdSjo6.t[/W>j/-$mqGlU85e,P7)2ZVS3%fkAa[/]@i"
    "jSg2#.0-FKN;m)^'EA::%KHq<d/R&Fe,D<,!rug2B`IH!LB'\"./-)dP%KOQLb5WmjcN\"@R#QVI9C]MNU;#gn&pAZlJrr26`PQ0YB"
    ")#s+*%fgDGoD]=$f)HB_!<>RhgA`Z':B5#,8cXA@IK34F+TMKB-32HofDje/h#@KW&HMS*,lm!*p&F[aD?(+G$35e\\ec5UJ8H51["
    "$i_1HM?(p$2?9`V3<1?)h>[WY<WMmoB`I5p%fcP.%KP,\\Y5ami^]3[#J,g\\lSc=cNkl4Q].0+#\\DZH.),60Y&/-,AC.fbY1$34'+"
    "n,EOjlMp>QBE5L@[f9)&,l_HV2$!@MXoE2;;#h^=s8VclgAe_`9`XGXmf/XS\"TYS&hZ\"r'0*'i.K)blOK)hMC:&l%0iVru[EW>M-"
    "k5PbgjSq+<rVn&AhuCguh>cg@('+@6g]%rf*!#O/\"p!rg$31qD0`]Ds:]Th]\"oni-1]Z2.p&?ZFd/R&F%KILLp&FddpAZH>p]'pd"
    "'`]]`mJlDMo`#0s*WR&X!<E#s'`c/Op\\urJ#6<re+oo^a,llTtkl1ngn,Lr<q#;33PlJ]%MZBgX?iW(a!!\"8E9)u[*0*%@=BE3J\\"
    "df5:+g],n*#lp_\"rr;Qhq>[c$#QPG:)ZWS4rr:aQMZ:?i3<5lTpAaFY%fl/\"Z2ab%-3+_[Y5e+nM?$i\\F9&6=0ECA;K`C!2.f_O/"
    "<<0u;i;g._;#hj@YQ#+5_uE1*NrN/Z49%8?h#D<nn,HYm49-N)$ie0FdJlH3kl21p,lee_)$&n#:]M=4h>ca>kl3:9=o]rP4950V"
    "rr:^Pir@m8GQ0`)j8TAbJH#fRmJjHl4TM#O0`LhH/cXc/_uLDM?N?#air>PKe,KjW;ub2D\\c9PH:&tY$$NT_s[f;Ki?N8(G$ilIk"
    "*<;*!(''g'JcFC&MuQ]Uh>be#ec.3$Z2c?Sh>[`\\=9)(rXT1-W5QH<7JcGKE&-+rq/-$gn('%V?1]Rd]2ZV8*h>_-gI/m(D*WT^N"
    "T`7df])N0=?3!\"d4oe1T!s,q3_uC\\ViVt)%`;_[pe,TFIk5W@!q>^3hp&F[anGbNLe,SJ.nG`[mr;R$&#QXf&1'$S=!!)Wj!!(OK"
    "*WQiR$NU)(\"ou=9dJs(Crr;lq\"TSr2;ud^7!rrc1o`#=\"1B?kC+oi2T`;^/E+TVB=i;`WQo)IbM-NNl?o`#'pi;X&_o`#=\"#QWNW"
    "f)GjQOoR?=LB#Hr#lqF6+TN,T70#gW!!(^PKE/:Wp&F(PqYpQr`;b,_SH\"oTj8XH*p&@D[2?<%BI/hdt`;aNO$idj=9E8o02ZP<-"
    "R/d9g,QN#gp&7hh)$%PRHN9'*T`FZ`/c_sQ)ZYZn(BD>PmJuq[]`79p.fhF+-NJbuN<&)?=T=Qao`#!n\"ouF;M?*#CYl>O?s8O8C"
    ")#tNS+oomf*rn.uW;lks.fd<`\\c3`O.0+2ao`#R)9`V<q+TOG$])NuS63&)-W;f]pm/Qq^7fZ<aAH6]LC]Dl`lMqe&qYq0.5QI\\^"
    "q#;T>WrM\\j=9+N\\M#QQ:%0'-(oDe+UdJkBj'ED27#67*ka8bE(Z2aIrh#Ge%rr;9`Rf=6*#lob\\,QMEVb5\\%5m/QbY$32a[1][IR"
    ";ugM1df1<fUAm4QqZ!Dls8ULH#68cD.KJu<,6/5S=oVA\",6.uL`W)\\4d/WD2o)IkP1&qsfAH-EFLB-lEl2M+k^&MXCp&?iK8,ufn"
    "iVrlXhZ(LnmJkT6)ZZl<qYqN8NrLd5*!#U1'EDPAo`%SbdJjj[kl8U$%06;*AH3GFp\\t^'p]\"%hk5XlL#lro`o`+pi7K?']%KI@H"
    "DZA/b(]Z>l2?4-c,QPLWr;YUQ;ZIU6q#?0M[f?.&iVroY>Q9<To)FsTT)\\]f2#n'c$34lA;#hU9Zi>(F&-1Pd5QH65[K!E.7K?0_"
    "ci6c?('&7P\"ou^DHiLYVMuR8e>Q?8S])UF`3WG->!!)6_,ld`@U]:#fWW9.#XT!eOM#Mf%hZ3EN^&R'lo)PE_d/T\"'i;_4*q>\\kB"
    "4TMP`h>\\2jZ2[)if`(OC#m#,JKE!+sRK-LjIK\"Wn3WMqVE;tOjn,JaSc2kHT/H<0Y+9:^,qZ!Yr56+\"M(B?Gqe,N_S)up!:JH$Sh"
    "FoW?Z>5p\\aMZ-6Mli7Fm/-,&:E;sYQ63+Opg&?d-)$.hY_Z.IOblFgF3ra7#h>c1.p&;u2%040D$ijQ3nc0X0ScE^00E;=WpA[kf"
    "d/SXs9`IN]_>kSVM#V>m('\"[A*!!kV?NA1HD#^g@ir:V2P5nP^3<0WkfDnDAU]595M>qu'7K63a\\H'&<\\Gm6Cir21CHi_Uo5QL0O"
    "9)aSGOoU[F.KRBeIK.@f'ECi-li)kD%KA0`>6#B<70!_r?3#][i;Xr#!<IrU$ioSm8,tmTrVu6bp]$!KXT),sK`ES&-NE')(]YHS"
    "SGuRhL&f-knGheRkPt5T0EBAt#QUY#h#@Z\\V#Ze]mf*Ci3WNCa=TB?@M?)<0!s!KEJH4X/&cm.T>lZY\\1&tDU[fAJicN!;3D?-a;"
    "l2ToGq#@u+IK7@e,li,g56.eb?NBEls8T>'\\Gu1#kPm7:UAmX^_>ch%\"98T*B`D'4nGi.\\s8RrU.ffSKf`*W*.KD:*49/+WbPs?u"
    "IfBTP5la7P2#nEmr;V0E#lpFo3<1`5FoT;XHN6#*\"9@rkPlLFWXoJ\"m^]/oc;?.U8^&PhI]Dt4sPlD[%!s#V+eGg-]$NM=M,65LY"
    "(]^*+dJre;4o\\^c+935Yf)GjQoDb]fIK-eVkl;M\")ZUoZ[/VQT!<<H,'`W(Nrr5[lh>bLp^Ae67g&Hd+mJm+ar;QNl_#3Kt2ZrjT"
    "2uq,$=T=$SjSq:Ah#GLrli/[>_>i3hEr_d2,65:S!<BY0*<9(>?i\\@LQ2_$gh#CX[OoQ[+kPmC=\"99eL@0\":Hq>]m_nGb-A&HM+r"
    "$ihFNkPn'Q\"TSf.VZ2&EXT,$pr;ZTmq>X_#+TO(oT`<aGYQ$3T>Q5!09E82q1'$qGrr7'?1]T!*493b.h>c(+,QJ__SH&]kV#]ZX"
    "bl?)j\\Gt7^o)Bp7'EA79h>b+eZN)KU0E<U'fDk1:nGb$>$NT_sM?!k\\i;Xo\",lf+hk5Q>\"-3.ZY#lnuG[/W#ai;])BOoO/8r;[i="
    "7K>UP?N2AQ>lW@Sq#E>R%fdgSM#b<jq#BCSqZ#=Mir;\"<5QHH:5leq)e,Q0Br;XJ1-iir?_uHJ32ZT6F!s%Qb[f8ht>6'$Nf`01q"
    "Y5dM]M>tm$d/OCPnc'^3$NLP7`;_@g(BC`@g&FG?Rf<Qlli.CoNr\\VJ3WOa2=9-SFX8i;%&-/*tqYr_Zmf34b&HFTdXoISak5Wm0"
    "aoA[G#lq+-OoN,pRK!s#)?@,De,Lou56,U$UAu_B)#sj@;ZOK1+96]f%KIRNqu7rBD#`l%0EB;r*rlNG*rsRchZ'SUSc?\"qF8pRd"
    "K`=jJ2uj![8cV'UZN&#G2#n!aD#j/,aT%b0\"9AB\":]Lb$T`9ZF?iUrBp\\uWAZi@*+l2NjGqu?Wp.KBYQqu;!Cf)J5?BE0+Sdf19e"
    "hu=i\"!<<i7gAf=qm/R\"`eGo%<@/pi=r;TOm6NHHP(B=O;%fgqVZ2`&JqYt700`]2mnc(*>&-2V-&cej1mf2/DkPm@=M?!JQ%06,%"
    "\"T\\Q%g](gbp&?`HA,m)>X8eRe*WXUfk5PPa('#fahuBSS.f^an4ocr0%fct;`;eTlJ,ghpIK3LN_uK!$iVtS3ci;Gn2ZRju9`Q78"
    "*ru<?Rf<lupA\\Cu(]\\XX!<<i7rVp[6_#H+h56)l-'`^]'VZ./,(BE:kci<#)\"oo_FOT4,9#68cDE<*9D:B5>6S,dj7MuWYR)#uYs"
    "-id?Kp&EYDc2YQ[c2Vb_'*)&5g&GadL&b$Lqu7-+Y5_?!!!1sVl2Pl+=TAI&QN,\\=Fo^M$;#e3.iW$XloDc]-D#j#(blE4n+ok[D"
    "&-/O+g&M]bo`%)Pg\\qideG]sY[f=qXV>pDl'`\\pJnGfinBE5[E&c_k1k5NI$)$%k[&HEFDo)Ba1#69__!<>\"X[Jh3IO8pg4nc'7&"
    ".ffDFAH+@a9)qN_-ib.cH2nBSn,Fj;UB!CV2?<aURK'VnG6%jI;#lp^'`]T^2#ns'%KPhpDu]q663#(,M>sIRNrK4^.ff;CN;k:+"
    "#670m*WQfQ\\c4Db]`0tlpAZZDh>\\Jqp]#F:g&E8s.KE`S9)p=>,QN,joD]R+g]&T#kl9T@o)InQAcU6Y+oi;W])Sr5/-,SIf`+kM"
    "3rfimMu`_SB`JhIr;Y+C&HECC$ih[U!WXnRTE#H%$in?J0)s,pB)jdh$igtA'*->X+TU?uT`=9VTDqRbi;[Kkmf*Ci-3+k_rr6L/"
    "c2Y<R*WRVhoD`M)q#:^%'EC5pa8[=`[/XV9lMisH,66U#oD]I(5lc93)?Bg;^&Q=V;ZId;!!\"/B!<<-#(]`Loj8Tts\"9:%S1'$84"
    "dJrh<T)Wj2(&oQYQiN3I\"orfIN<&\\OiVs8cn,PrXk5YniUAlbE\\c7$W3r`+XeGnh6\\c:ak?NB9hn,JUO])U%U^Ae]DmJjZrI/p&C"
    "70!&_;ud4)`W$_S\"ooeHaoC)o7fYFI6304L;?5VS*s&JCci8(e2ul;CmJfQS$39l$C]Hd$?N8=N?iU`<^Ag+ib5fEY`r6ML?3%81"
    "q#=Ir-NNZ9^&ML?<W3:(lMjET\"ofkKDu^\"?PlKG:7K@Q2XT-lOPlU=Q#67!hSb`s!,leJVnc,9^)?AOk)ZIkYg&gsIYQ3/Qj8[!q"
    "&HLD^(BDk_1]Rp^*ri,<ZN&tb;ZGq[K)k$54TH,qf)MKCHiVXq7K:\"\"/-'_k$imj<mf2GLd/UTT<W<4&pA[Y`8H:1><rhdj_#O!*"
    "MuXOl!<=qV%01YR#QQse-iiu@b5[J$YQ&275l_8m-NNrAdJk*b1]Y2gli6)Hhu=&aCB2!H9)uj.'`c5Qec-'Yjo6;\"63&qE\"TTSD"
    "eH!;[2unF-nc'[2VZ/LRqu8&E2#t\\sYQ$H[*<<)>nGiOgoDd8=h>_-f6i\\e=1]Rd]BE.)n<<$Y3:B7^#!rt^h1B=][-icj>&-0lQ"
    "E<#V2MZNAJOoJ;Y'ED>;O8gm6/,r*>^]-1lQN6aZao;>@o)H<$_>d+-g&LpJZN)c]\\,R-BdJs7Ih>dHRrVn#?4ojmKD#aP9c2RqI"
    "&HF]hB`A28ci<h@*rssn3<1E,&cfrP\"9?XF+TV?<0E;@Y.fb5%0E;CZa8auqAcS%phu@Hl.f_.$.0.]o[JpL4-NDHmg&Kb*RK(P3"
    "bPr1TS,Z=cAcVf0kPlG#_Z(>N^].=7\"T\\#khZ&<1h#AW\"6i`5IK`L98jo='7cMuc$Y5eG\"DZ:FO(]_q_L]<eB&-0BCg&H<td/O(G"
    "h>dBPAcRMa&c`mO,6/>V:]U1g[/UpB`;`(&/c\\$7eGfpWB)k'p\"p\"/m8HA2Y$NLP7:&mBVhZ\"&cao;SG$NMIQ&-,)u;?&3Jdf10b"
    "kl1kf3rfck2ZZ#@3WLZ1%03U3AcUNap&?]Gn,Fd9+ojk-0*']*s8Vlo0EC,4*<>[1$NR:.)$!)*r;]q\".KDL0g&D-SVZ6Yq2ZUr\""
    "\\c;:$mf3(^li1Mre,T^R8-#(XXoD?#f)HoprVq<H%06G.70)fWX8bHc?N?Ale,NYQ5l`,0WW72B:]Lk'/caH%MZEJN#66O['*(Q'"
    "6i]@L4opZCE<)+#(B>WY?i[q@_uDXpI/lS6565s.nc+\";`;eisoDbchCB,CV#QQU[CB+#-2ZV>-m/Os&8cVQb)Z]j:i;X,a$39Sq"
    "\\c39B*<>.\",67?8ec-us;?.g>h>b\"b\"9@Q`mf34b&-+Qf('+C7q#C?ns8N0$!WXqT6NHQSn,G*B#6=Dr/-%L,#QWla#lsr(,QR63"
    "q>UQtk5PD]'*&pNo)BU.j8Tqr!<DWh)upEJp\\uK=)?BF0lMorFeGh*#('(Q<^Afnf)?B=-ec/#;!<<E+li6#Fg]&o,&-+Bar;Rr@"
    ".ff2@)?Aq\"q>U[\"!s%ol!!!K/jSp5#/H@=%'*&(68H95#rr:1Ap]&23*<6HIf`)E]h>cR9r;RK3gAg:7p\\t3n-NFGQ+99F]*rl<A"
    "ec-fn&-2S,*<=pqjSo>_rVuWl+92iNk5PPa-ij&B-ia;K)$$Q6hZ\")d'`\\46gA`Q$,lfLs,65LYs8N3%'*-nh'EIM\"f)Nnm0EB]("
    "s8N6&'EI@sl2N45/-,_M0E;[bp]&qHq#C?n*<6oV$39,d*!#g7bPrR__>bMUci<)+n,MDI$NO')hZ\"Jobl8\"M'*.k.g]-aB.0'\\T"
    "<raKGp]&eDpAZ'3g&LjIf)GmR#QXPtq>\\kB/-+0!qZ$0eci4IT/H?Ufrr3*$*rlfOqu?!^oD]C&.00)A'`\\pJ$NL/,'EJ+3#QXJr"
    "qYq$*2ZW1D&-*:Bci<J6-3+n`#6556LAsmH`W&%#?NA^X\\,R?H1][CP%01tZqu7l@Y5bO%])U\"SO9#+V`;f!\"=odphg&D$P#lcLW"
    "c2Zu,1B?b@_>f/ff`149mf*k!5lc'.mf+[8qYuKR&ca<[%KJ<cD?+#D!!)QhT)^nP%KO$=h>_?m>QEa_,61%1!s$XH>Q>K='*'<Y"
    "gAekdh#B>6(BE1h1]X*Hq#Bscq#;oGli.Os/cb\\HoD^QGm/Pf>f`1UD&HMe0:&t:n0*(tN,6/hdo`#-r494RE'*.J#f`.$5\\c4Sg"
    "IK'`V?iS[VfDc'U3WRb2r;Y7GFT<0WcMo3kB`JA<mJdau#65J=A,n.\\$ip8+@K7GLk5R:=/-,);7KB\"Zq>Ud%0*(\\Fp&A%m.ffJH"
    "!WX2?2ZWaTkl1_bd/Q$)493(pE<(su?N<_!gAfP\"%fck8nGf!X2up_nk5Zb-:&d9TU]:,h*!!2B0*(nL?3'3h]`/6;p&E#21'$qG"
    "B)mM_9E<*4NrT1]jo>8YM?(s&dJk9g$ih1GUB%1kqu?!^-NG@kbQ#EY5QE)14ohAYNW?*Z+op!jrr;ip+omT%qZ(1-C&h65g]'kF"
    ";ZGVR_Z..G:]R<k,lo\\\"<<#Df;ZNZo,65X]3WMeQUAm@V;#erC_>aT<9E1+RLB(rdr;YIM.f^:a?2u&IYQ$?XhuDL3;?0u%.0*iW"
    "fDh]Id/PKoUB#'0[JsM4#ll1M2uqn:TE!RDkPl(n/HF&q!!'t;9E8Z(&-,3#qZ#UU.0-:Ge,LfrAH9+;T`6JA^Ams-df3_U!!#@d"
    "OoHL'$ifVo`rG9&QiQdYo)G3Zr;ZQl#QPM<q#AM:rVtjV'EIe*2uqe7.f^:ao)J+W%KHt=*<7Phqu?Torr3$\"k5Q+qp\\tO\"#QX]#"
    "&HF$Uq>V-/&-1km#6=]%\"98K'8,rqr)#t!D*rlQHh>csD0*'c,oD\\pnli..h'EIY&o)App%fkqq(BD#G.0/?,#QWWZ!s%fi%05nt"
    "m/K$Fn,FL1q>\\\\=q>V<42ukB-4obukjT!d1%KHV3m/Qn]rr4>GiVrlX1][%Fq#B[[56/:pd/PWs#lri^!!)<a+9:s3fDcci,QPmb"
    "s8O8ClMh\\$!W`,t\"T[oh!<<]3mf*Om(B>3N\"T[lg!rs5>*rmJbf`0A!1'%%J!!!r<*WR#Wmf3:dp]!ebr;S#B(]a.,q>V$,&HK0;"
    ".0/N1!<Dfm%KH\\5nGgH,\"opO]rVnSPjo5Sdnc'!t#6=/km/OZs_Z)q&d/Q?2#lkhCkl1_brVu?dj8TDckPk_d)$'[9l2M1ms8NQ/"
    "\"T[W`[/U++_#G2Nbl?2ma8ZSK%068),QM?T1B=ER#llXZkl2b*!!)*[\\cCIa#QW9PHiX'D2un[4ir9qt%KK3'.KEEJ%01/DT)[mO"
    "oD^!7c2YTZgAbjdH2f&g_#G5Oh>d0J[/Wi#/-$:_9)pC@'`d+jYlE&LCB(jEoD^iOE<,V1j8\\ZL;#iEQ[f>dqnc(BFVZ-\\t7f[K-"
    "$ii0c)ZVht6i]FOXoQ39+opU%?i\\+E8,r\\kDuU^U)#to^p\\u'1L]7PYX8i.ur;ZQl!<D*YV>iIS8cURG?2sj&\\Gm0Ak5Soj/-,);"
    "!s%6YT`=H[pA[#N,leh`DZKG0;#^OrGlRX?_Z4*F)ZZN2RK',`@K8+_bl>6S5QK\".\"98W+*<6lU6ND$)#6<Z]@/n=JpAYF!\"TVL%"
    "70)`Tir<3_:&nDsYlEb`*WQ!9&caTci;`iW_uKf<q#C!dkPmXE1]WU:DueYme,S2&R/a_s,lj_?li-tc?iZbt\\c8f4m/KKSL&dA:"
    "h#FGUQiH%ElMj'Knc/.[J,m+['*&.8`W+6`2ZQ/EM?#1-Y5`hJGQ)R^/-%4$OoK4sEWA`4PlN-2R/`EN0)lL`$NN9hb5ZS`WW3V2"
    ",60S$JH,NH.0*9G,lj200E;adQN+AmfDeeMEr^Od'*,-6V#T$GPQ*68qu<l\"RK)OO-NFMS('$Aqdf6HLr;Ri<XT'%9jT!d1:B2gD"
    "cMpH9ec,dQ!!%oVr;SeX6iclZ\"9:C]I/gVTnc&go&HE%9U]2hEc2Zf'2ZWdU>lW1NbQ$u06i\\8.70#1F('#3P<<1&=\\,XYO:BBSW"
    "mJd.dWW2)[U]1;o)#t`YjT\"cMkPkVa\\Grc4@/po?jo9o4o`#C$m/V&)'EB-Rr;Tt$MuW,C*<9pVQN%$e>QAI;\\,R?Hk5S$Q/-&9B"
    "jo>A\\#lkhBeGn\\2SH/]if)JqSK`EV'?3\"\"*3<4g6iW&'?6NB=Ni;Y#%ScJKaf)PUHh>ca>'`]'NpAYd+ir@a4)Z]O1!<<f6e,L*^"
    "p\\uWA&-2D'i;Wo[o)I\\K,lkg^)$%n\\rVm'%g&L+4\"oo;:!rr]//HG5=iVt,&s8W&tjo6S+\"9:sm&HMG&$ig;.qu8ST'`e+1!<>Ui"
    "*WR/[h#HI8o)CZLli62K!<<?))upZQp&>^+49-f11'%+L!W_Wf1]Z_=r;Z<em/QAN'*'$Qqu8h[pA_&jp\\u'1n,G!?q>U^#\"p!]`"
    "j8[!rj8\\6@(]X[=3WL#t*<>p8-3,\\!!s&#o*ru-:p&?E?)upQN.KJf7kl:/P#QW`]lMgter;Z!\\gA_]a0E;ad/H@L*)?;\\r2?(o$"
    "L&YuhErb(s<rbbk]`5,5!!(XN/HA9@oDbQbNrcon=TBB?[f<N1^];[[p&?'4_#Ns)o`)`,2ZUu\"55tfdkPkqjC&dr-RK'Sn=T;1t"
    "!WY+Y63&b@bPs'ndJn4d;ui$\\[f9P2ZN(I8L]?K9\"os;UA,tEbQ2\\>odJnRn$34-,^]2X[T`7pj%0'$$_Z,r&FT<TceGnJ,K)d(q"
    "bl8sgRf@^7lMj3Nh#H10*rfOG'*,-6])LIanGgr:BE5^FEr]#9bl93o,6@Z?S,eEHC]J;P*<:cn$ij*'Y5\\h0B)ho3bQ\"pLhuCgu"
    "Y5ccH1B7j`R/XYr=THD?JH3jo$NQt&B`J>;(&tK;,61[B<WGen\\,Sen0EI78VZ10,S,\\fTPQ,_(>l^c%2ZF6f`W\"cpTDgkOE<!QM"
    "?iL90Z2an'L]BmG*<FXijT#Jbf)On4(]U`>>l\\11&HF?^R/iNPg]-L<)#ur%2urUN=T:;YV#MJ8\\c4tq631!bMZ7bu<rhRd*WTmT"
    "kl2n.;ZFW6IfJ:(3rf<^B)j1Wrr7cRQ2WlFf`1dHOoI`KFoUe-PlF2P\"9AB\"^&AiKir<Qh493\"of)L^1('#?S-NO,F0E>bc\\,[`R"
    "N;k4)WW:'<C&b@:fDgU*FoUk/q#:BqKE*_,+oh99pAb!h560[BiW\"-&S,YYOG6!-nhZ&**\"ougGGl[.1KE#?Z0EAcc)$'4,./uL3"
    "HN2Rrec/YM-NK>0JH+7$/c[*rPQ8Z$*rr5=bPt]FDZAJkDZA5d1]ZtD#lrHTI/daX_uCq\\+TMoN.KK#=#lkS<-NBM7YQ'1Ra8]<B"
    "N;j=e561KYC&d#h)ZU3G!s#%q9E8#l'EDhIf)K%V;ujr<p&DW'0*%(50`Wj,?2kH9M?!&Eec$$YT`<XD$NNBk?iVJQJH%n7ZiQ?i"
    "o)IYJB)l6<@fW\"umJkE1\"ote*NW2lV?i\\4HYlG+2\"TT)65lZ$-;#kY:d/Q'*aT$G`cMp]@9)ekkp]#I=g]+Y]\"9<cKhZ-(FGlR.1"
    "qZ$No@fP6`r;X,'_Z.+F'*.@u>5uSAZi@Z;h#BeCOoGC]MZ@,a,65[].0-^TH2e$Ja8ZJH;uju>gAcp-MZ@Pn3<(f8/HN!R@fWM."
    "V>jNqcMng`iW&QM,lkd]+94P)mf2kXp&>6s)ZUNO6i]4I0*']*j8TMfaoD5;iVt/''`e\".+oqE<\"9@H]!s%H_0EBN#lMht,:&k@r"
    "lMp/L1&r$h,6/JZ'*&(6s8VZifDjP(#64o-*<66CdJrS5(]Y-Jh#H+.%0.(B'EBK\\L]:Z\\%KI@H\"TK>>df6iWF9(h19`V*k;#m?i"
    "U]=^$%fe0]!<=8CEWF#VAcUum7fW#Y+olBX)Z\\FgZi=J7qYpg$*WHKIkl4Z_irAEGp&5d.<WA$XT`7sjZi;KS-ii?.^AgFuDZCs]"
    "^]2=Q!s!cL56)c*TE\"Q`*rtR*8,lfo!<COIaoGlN*!#m82un:(&-1Yg6iS)(F9'/WTE(5VErTnS+9;09_>ce#0`ST^UAm=TTDqL`"
    "D?/SoJH,cP)?4(E_#Ji^r;Y1E>Q8(14TJ1UC&c6R3rsR+YQ#gIec;KGV>l&FV#VV:;?2UT?N1lDbl7YDZN\"A53WPTJ;?6Om6N?u`"
    "B`DlJ/-)aO^As]%)?8=hT)ZV+Q2b_%1'%1L`rM2\"2ug#\\h>_Ttq>dr(7K6Wm-2qf_)ZW8*IK%\"^_>d:22#r.,@fSOj#67-jHiPDl"
    "Z2a1j`;n3`Rf@($1B8^#h#J&eN;^-air8ZOkPhI].f`NJm/Q;Lp&>L%'*.@u2#md[nGi@bi;Y2*iW&<F(BEIpl2L_`eGhE,'`\\=9"
    "m/QAN*<>7%%068)jSobk('$Muq#C!di;`HL!<COIl2SBqi;_1(%KI\">nc/+Y,QJAU\"9A?!'*&@>\"99A@('#9Rbl9['kPrg,q#:[$"
    ")#sd>7fP1C#QQFVYl;?9e,Sq;@/rn\"@fT=)LB#<m/-+r7eGh'\"LB#j)QiN3Jg]-.1UAp>TT`99:mf(H1ErNlS!!\"5EK)ZA^%0-8*"
    "m/Q5J[/Wi#_#M(IF9$gjM#YEnoD`k3$NQ%a7fXP0_#Kc$pA[nf*WS,!h#AT!%fcb4:B2L;7fTFf@K50`)up'?Mu[/`Dud`S*roRH"
    "70'Ol!rt[gfDd9\"-3$+/F9(5!QN/0/PlGh+,65jbp&?!2C&h*1_>k5LBE2$4W;iUmci;MomJe1,/-$=acN#!d_uD+b@fRAHSc9Z0"
    "#lgFqf)Kdjf`:O@*WSS-+TS_H;>um^h>^p`F9$Xe^At;6JH*Ca3WG`OErZpU^AjAsf)X+r#QQ@TEW?\";kl3(3g&FG?&che.pAj1P"
    "Du`W5QN+f$l2P2l.KIHf]Dkn3AH2i43WFp9'`fQ[T`D%k63([!4oegfGQ0N#M#Vl'3WQ)Y\\,c@)&cqe-L&W1oJH03[EWB>D8cT%q"
    "1&te`;u_mXkPtAXT`='PpA_u/]`2RDa8iIEOoXSC)#kTV_Z.p^0`YS\\9)io3(B@>5]`*6XJH''XHiS9g#QM@8G6#;U@K1`T?2tlF"
    "QiF#bO8t+;DuVm!P5jPA_>hm]h#CmbRK3'\\'EPcFhuDX8'*&XFg&EH#d/Sq&q>^-fi;`HL])_$oC]J/K,65^`mJlt]i;^%]70!Sn"
    "7K=S3!rr?%nc(KIj8[C(JcN:[3WRn63WOd3J,o3@r;Qfu(]ZGoW;l2`\\c:(WS,hLIlMhCqM#V8k.KJ3&@0!/(GlQ.jj8\\iQ,QQBp"
    "li5T:`;_:eeGhf7b5XF$ec4D(*WYC'GQ?Fs`W$bTn,F%$0*(8:^&PkI/HFK(mJjTogAh-Oc2U$/#QP543r_;B8c\\;Zo)B1\"!<D6]"
    "bl@G;)#tEPhu>;/F8nQ,DZK,'bPr^cr;R-)oDa=?kl1tiA,u)uao@.squ7***WRtrk5XrN6NA>2`;^\\TiW$pteGg$ZPQ)-nd/W8."
    "i;^=e)up6Er;X\\7*!#^4$38]X-3,\"cj8YkRrr5.^V#RLq7f_rV,lf.iJcP6=494+8+oqN?7KAtZk5Z:uo)CoS2us!YWrL$;('%&/"
    "lMgnc:&s)L_uCDNi;WfX:]SoCg]'YANr\\eP$NS]VKE\"gL#QR9nf)I?&1&u+jkPqL\\aoD,8V#SI7$38*H:B5qF'EH5S49$T,AcP7\""
    "&-\"-[YQ4+kHN93.2ul2C=TI[cg]%<S;ZQ@g6i^m\"U]2_BBE7`*WW.qW,6/P\\_uC5I)?@bVe,S5(4TF.8SH+*<(]\\1J3rg<%@fWV1"
    "0EB`)li6PU,6/S]2ukN0aT!Faec/SKS,`9`CB#^_$ioVn2ZW+BpAYa*o)JUe8-$g4%KHP18,sA)?N1!*iW&`Rs8Pgoci:0J2urFI"
    "r;S&CMZ4=iYQ'L\\mf.k=[K!u@W;dJ1mf3=e@fQK/,llm'!rs>A1]Z/-%fk/[\"9@K^)?:KP2#uV8e,M6)k5Y>Y!rs8?*WZ*;rr3-%"
    "q>V00ec3;^/cal1gAgsJrVm'%n,Eaq#64c)mJdq%$38BOmJdIm\"T[0Sci;\\u(BDMU.0)7+iW&fTo)GcjpAb$ip\\t[&s8NZ2!<D]j"
    "s8VEbjT#8[/-+<%.0)1)'*'`e!<>=a!s$LD%KQ/$rVsJ/&cfQDp]'d`-3,Ipp&F^b_#M^[qu>RR#65,3oDe[eoD\\pn\"T[*QlMh=o"
    "dJoX7g]%fb$ih(D!!)cn%fd%=mf1u?o)B7$,QR$-0*(bH)$%eYp&>I$j8\\ZL,6/bb&cc/:\"9@9Xnc.tUf)P1<f)H0Zr;Z!\\f)PUH"
    "$38NSdf0^U\"p\"K!df8A-(]YNUmf*n\"$ih^V+94(qXT(]h(]`Urr;ZBgkPkVamf*k!&ch_,+TUF\"k5PVc#6<lcs8Ni7hZ\"#b&HDh3"
    "qZ#XV$igP5nc/Xh(]YHS('#6Qao=O)B)j(T,lhobY5dDZ/-,VJ=9'6>FoYqNq>]UW+TNhhmJi(E$32%G+TR&mMZCcs;uefVU]2&/"
    "7fS>FgAh*NrVrqu,QJ&Lrr;$Y>QF[$E<#q;U&_n,f)P+:]DrEAG5q\"1.0'q[bl<n,+9:3s5QIteZ2\\D9li3a[[f:UQjT!R+nGgH,"
    "0`WI!/HEWe0*(,6%fiC)nGcYlfDkREL&\\%M+92rQ&HMk2%fd.@)ZV#^$31_>jSoMd/-%g5ao>6=li.h&\\GtOfo)EM+])XejBE1j/"
    "cMng`fDc!ScMtf^q#AhC4TP!OX8hMcN<\"h8:&t:n1B8*h*rf4?9E;s0n,GiW$3460j8V@E2?<1FnGeII1&u=pfDhuQK)bNDj8[7%"
    "-ig[ThZ)m@WW25`^&LM$)us4D2uki:li1Ps[/]4em/I.fi;[ftXoJ_-^AroedJlQ6MZ</FhuCOm*WSG**!\"Uj`rEpU\"98r4&HVP("
    "3rispaT'rn5QKjE!W_Te(]_q_ci</-'`^Dt)#tHQoD]$qg].9Q,lka\\_#GY[c2U!.&cht3#QX5k(BEt)!!\"VO3<10%ao<^g*WR_k"
    ".KI<bq#AJ9%fk>`&-*mSmJeX9%fd(>\"9A5s_>aW</H?gl*rnJ)n,F7*s8Nf6eGg?cjT!-t!<<Z2D?+#COoH[,,6.cF$ii!^_#N[!"
    "s8N9'%04ZQo)JLbIfN4D\"or67XT.kkd/Rq^=9&!od/WtBq#@&f#lp_#ir9\\mdJs(Cq#@/j^Aj`(qZ$Knkl9`Dnc's:)?9a;)#t0I"
    "_#Joali3d\\\\,XYOV#U,foDd&7)upcT1]ZJ6$NT,bjo=lN+oqWB%fl%t)ZUEL\"9@WblMiL;)?<&'%KH\\53rgr7m/IUsf`1jK!W^dN"
    ",leDT*<7Ph\"oni-m/IXtnc&ssf)PUHhuD('!WWo7/HFE&!<CFF!!)orrr4VOr;S;J9)q-U!W^@B'EG`Ef`*2s'`dS\")Z\\mt/-%g5"
    "'EAOAg&Jkf`W,9(!<<f6p\\t[&\"TSQ'!W^gO3<8mT)ZUNO#llCS_uJ<f!W_?^!rr?%%fd+?.KD=+nGh>EhuE`VpAYO$mf2nY!rr]/"
    "jT#/Xq>X7k&HMM(%KPbniW%^5fDbjOrVtOMrVuWl%0/cr]Dpjid/Vo$qu6g\",llWu&HE(:oDdDA(]YQVdf8k;h>[TX(B=pF%fdRL"
    "#QW`]3ro0XhZ!QUoD]R+^Amd(1]Rj_)$'[9h>cpC,QR*/(]XR:i;`3EgAfS#s8Nu;'*-S_+9:@\"gAh-O-ij5G!!!0&bPqhJfDc6Z"
    "'`d@q6ia.bmJl>Ki;`fV!W\\nnjo=oOjo7UH'EJ15hZ';Mo`#[,RK)XRkPm.7-iiu@jSudj,6.`E_>hs`pA`nIR/\\').0.3a(B=^@"
    "!!!B,g])a&/c`N`U]1i)o)I,;%fkPf$incV&HG#qf`1XE5l`M;9)s;=NrQur'`\\UAPlE35^]3!e1]X6L5laFU3WPBD7K<DgdJo4,"
    "\"TVU(T`6tO:]TMT`rMG+*rn>%DZ:UT*</q;CB,.N9E5J$IK)2*5QF^_)#t6KWrG0]a8Z;C$iiTobl<h*f`&/U?N9s'7f\\#=&--JG"
    "?iV>M`;^_U*WTUKIf]?ENr\\&:c2VY\\pA`)2#QV(.])O/ZUAoT?eH!#Wf)GjQIK8j:L]912&HH>AT`>o1huB&D\\,XPLW;gT41B=rb"
    "B`P@:A,nFdYQ\"Y(j8\\0>YlF:obl:lHo`+ae_uCn\\Z2][\\(]W%c]Ds)Th#FY[mJg&ahuN<I:B7<nOTNZ):]UFn,QR<5q#AhC%fdjT"
    "nc'U0*WR8^iW&]Qnc'a4p\\t^'i;``TrVls\"`;^VRf)PID'*&[Gm/Q>M2$!1H!s&/so`#:!o`*kL(BE=l+TT+Rf)PLE,lfk(ci4sb"
    "&cgA[?NBQpdJkBjg]-=6f)H?_!!)ut\"TT;<&che.f`)N`^]+96HN<^<iW&NLli/+.B`Kjf\\,VQi2?;k<\"9=qkjSp%slMm:Q0E@XC"
    "nGh/@+TUs12#tYrLB$Z@@/lAhjSujl=9.4X^Al1PkPkP_/c_XG\"orcG<ra*<)uuH-Z2aV!:]Tb[$39u'3WNOf0)u\"Qe,LfroD^KE"
    "+TVNAa8`FE)#s^<,QOeDD?.o]T)Ytn6N@,e=TC5Yq>\\nC#lsu)('+=5`W&+%o`$3;bPr\"OZ2\\;6ao<4Yo)P!T6NDrBJ,lYN2?8@0"
    "-NN*)\"9@`e]DiuR-NN*):&nZ%M#dDP!<=AFh#E?5`;f'$V#MbAeGf[P*s'pl\"9AB\"\"T[?XfDjV*+92QF]Dq0r/-,DD0`V1Rqu?$_"
    "*<>4$%05eql2M7o#6;aC%0-S4a8ZkSp]'ga\\Gtjo/-%U/nG`ptoD]O*%KHV3.0/Q2&HF'V1]YYt\"oni-j8[4#,QRQ<p&EJ?)Z].&"
    "k5XoM(BFI7d/P'c\"9@rk$31,-%fdLJli.Os,lg%-(]a.,gA_-Q`;fT3oDeag'*&LB$39Ppdf8_7$39Vrkl347%06D-aoC],!W^jP"
    "#6=Z$$inlY+TMfKm/R+c)?AFidJs.Em/QJQp&>p1nc/Xhl2TQ=\"TSl0#6<*M&HM8!r;WbroDd8=p&?NBjSo8]D?'e>jT!I(g&KP$"
    "r;VWS1]USW'*&(6X8`P,!<>mr7KD3CpAZ<:f`.WFkl2%k(]Yl`i;]t[mJej?ec3Md#64Ar>Q;\\B#QV73g]&ArU]3mckPt,Q9)oh0"
    "0`XWBgAeba9)rQ(\"98`.ZiA/I1]T<3jo92u9`IH[PQ986p&9jK-3&u)`;es!6iW;L\\Gn5^L]B\",kl6qJ[Jsk=)?;JlX8a%85QF^_"
    ".0,t?eGr&=[Jt[Tp&@/TIK8m:!</JfqZ!f\"OoGsm0)b_J56-lI)ZZ]7)ZbEg_>oSqC]BLsCB.fDdJp-Eq>Ug&>lUo*V#SC5RfW<a"
    "*!!SM3<7,\"nc0R.!<?j6li*.L'E?>VFo]Ya=9)e1>Q?P[%ff*\"AH7;]VuXI1YlEDVI/r.)=T;k2TE\"H]J,d+[C&jCr>6#oIl2Mb("
    "ZMpBom/OElg&H[))Z_;dT`Gu1DZFGN,lk.LE<$dT%KW7&O8iekE<,P/R/sAg1]dg\\4THK&!!!Z4(BF@4-33!(+oq98'EIM\"fDdB%"
    "6NHu_s8OqV-iiB/-ihiui;XJk!<D6]q>^6iXT'XJ#6=Z$iVsDg)#s[;iVte93<8^O(]Z`\"'*&OC+9:d.qu6`urr3-%rVm]7%KP,\\"
    "!!(sWqu8/H!WY+Yjo5>]rVsP1/-)[Lli.:lh#GLr-3,\"c5lf[>%KPGe=o_7r*rosSmJd@jYlEkcrrAYjqu;o\\<<*g81B>/hlMiC8"
    "Q2j)K`W%:c;ZBVpd/OaZ!!\"GJ!ru4!!s&5uf`1gJDZKV5]`70p%KI+A+95\"66i\\V8%fk>`oDc/sI/bi\"!<<`4[JtXT&caH_`W,f7"
    "r;YFLSH!4%aT\"1!)uuB,pAaOZ(B>KV5la1N#67!h*WYj4mJf]WPQ-RA/H?1ZfDdo30`VshW;gQ2.KDX45QD5nk5QY+0ECP@PQ:R["
    "Y5e@uEr[$W'`bZAli68MK`;efZi;!FaoD8<<r`R-2ujQk!!$%\"U&a<TrVp:+-NG\"aX8d&;T`6>=pA_At!!&trp&F.R1]Z2.%0/6c"
    "3<2nV_#O',cMs@6df1<fEWGt9jSq+<3<6kpc2UT?:&r!-&HELETDo9!@0\"FL\\c;@&0*'Q&70#[T\\c5(u&-+EbRK#q\\)#s^<n,M,A"
    "'`]!L0EBl-)$&7f\"T\\H\"/-$al2#uY9(BF71('\"@8h#BV>,lenb$NM.H(B=dB!<C+=r;YXRrr;or=9&d11B@=P8cTP*%fl%t!rrN*"
    "\"p\"]'(]`.e)?:`Wkl9H<qZ\">1$ign?lMpDSkPt2S)ur5(&c`4<)#t-H%KIjVrVm!#/H;IF-i[EO#QQ1OPQ.T[q#<)K$NTJlpA[JZ"
    "h>j\\X_Z-tBZN#ITH2lh%!W]2!V>s6h\\cB>A%KICI!!)?c)Z\\7bY5a4VSGttVNW6iqMuP(&BE-lgL&[M><<$;*p],mG\"p!3R)$!n@"
    "/HE$UKE-r26i]@MnGZYla8ZMI>6#rLqu:m?K)jR(huC@g:]KYXdf5=,B)q2sJ,rdO%fi$tO8k:@FoPhJSc=fPA,t-\\e,Z?FAcOF_"
    "=oS[+Q2cR<CAlEXq>fa\\>Q:K!#6?X]C]IiB,5uie^AaN\"ZN@T7p\\e:qao=d/[/[6-WW07)\\Gq*ZP5j_F6iX4f>Q>rJ\\,Ydo4TN\\*"
    "\"98Q)7K=&$iW%g8!s$dLnc(?Eo)B't!<E#s*<6?F*ru6=!W_3Zrr3u=WrM,Z!!\"JKq#Ba]%fcS0jo='7fDc<\\\"99GB!<>\"Xn,EIi"
    "o)Bj5g]&r-nc'm8,leASjo5Jaj8\\fPqu>^V\"99,9'EC8rir9)\\$NTeud/WV8,lft+&HEsSm/R\"`#ls>l&-0iP%KQD+_uDIl%KHY4"
    "+TN&R('#-Nq>]m_/HGJDnc/%Wl2U,M/c^(qnc'[2,6/5S!s#G&g]%]_l2Ltg)Z[tZ&c`UGl2MY%jo<U*#QQ+MoDe[e'EJ\"0'EIP#"
    "&-*IGP5eJ]aT\"F(>Q5!0VuK]q;uiWl'*+<t70*2`8H?j463)30#QUn)L&b0PnG`pshu=Jm3rm(rL]?W=X8fL+OT51Wg]+b_3WBlp"
    "g]*?7F8roQ*WLclDu\\,_j8R[1]`8?=$NNBl3<3Xj!s\"kk-id9I<<-,$-i`o?B)m>['`\\I=pAZ`FX8hqo?i]!^FT7:\"lMk`$!rs,<"
    "c2Zi(@K=RN\"9>n1'E?hfGlQn*;ZQ=eZN)KUP5c@!_uMFi.0#h<_>`a\",QR!,%fgPKk5Vsk1'\"Z\\[K#ds>6-keg]6C7O8kjQ[K!N3"
    "/H7!rLB!bCkPrj-+97)q^]/$Kf`+hLp&?TDL]A_$k5S!Q!<>dnci<G53ro9\\n,HSkF8u:@^Au:Rec5UK3rgT-OT1[IJcJLFU]:Z#"
    "L&bHXXoHuQ)ZLiXUB!7RL]H!*YlNY\\('(N<V>t`=Mu`MM+93)U/cbGAPlI!J^AgM\"r;T:firAKIMZNAJec-Hd493G%!ru0tgA`Du"
    "-3-jA-ic:.#66@VfDdl3^]/*L0`WU%9)qojC&m8nci6B58cZR)B`Q`bJH&^OHN7m_K)\\+:^Afbb_#Ht+&-0rS#QQgaI/d4IK)l2X"
    "HN2:j%ftGb!<A_kh#FMV<<2Lfi;[3cJcO'qZiDKS])N<Ap&@5V,lhBSpA\\e+-iiQ4-30qCIfRdo#QW'I,60.mec-6^.f^gpWrS7]"
    "'`b-270(R3IfNaR)upZQErc+;pAZlJEW@Bc+TTCZ8-%fPiVs/`QN(e$G5q16\\Gld6n,M2C:&l14:&qKt%fe?b/-,&:Z2YF:FoUJ$"
    "'*-;Wc2Z8mk5G>\\:B3QY$39i#%KMIf0EC_E,lg%-'``:TpA\\(l*!\"=bQN1Oq)Z\\%\\,66?q(BEh%ir9AdMuQNP&-0NGF9$C_huDm>"
    "g&DBZ_uDFkmJk-)q#B:P62q,hMuZ'B,QK4mOT2]f(]`Fm)$&7f%KNm:EW7Hf:&sV[N<\"k95lWJ;@fV8aV>nR9h#E00M>uoA8-\"&<"
    "-ie,a_uKT5%fkqqZi;0K)ur5(SH%4@<WFBF.f^If,66d(,lf_$8-#dmWrKs9TDqL`*rnh3@fVDeD#j>1,6&,Q'`]6Sg],@prVuKh"
    "_>i0fA,r(u7K?'],m*lA-3.l^)ZVo!\"TWuO0`]DsYQ*kf/c\\uQP5h]b-ihBi?i\\RQp]'+M`W$bSXT,m40EBo.rr76D/cHakpAZiI"
    "R/dEkMZ@8fQiB&G>5o`F]Do_I,QPFUT`6/9g]%KY@/k0G3WIb3n,KWlkl5)lZi:[=/c`E];u[7+$3Ai[BE4:sirAuVkPmaH(]`4g"
    "MuQEMli50.?N8s`c2Z2jli6)Hl2U#J]DljM8H95#2urLKSH$t9*WT=B6NG7.1B8[#ZMtsG&c`FB495'SjSp/!rVpL0,6/2R6NBj]"
    "%KQG,J,]KKCB,OY2?;A/0)u=Z4oci.%falT_>jW;('$#g<re'VMuNq\\$NRsAB)g]el2NI<e,N2D-NJbukPnlhVZ.#(@fSFfoD_\\g"
    "+oi5UD#aM7(]Z`!V#Rk&U]5W>df3bVTDo8ulMjEUkl1_b63*VXb5XO'AcS8\"-NMj\"*WRnpYQ'CX#66LZa8aim&H>H)\"9>S(<WMXh"
    "p&?9;63%i&p]&eDfDkREmJl)Drr:gSm/I_!_Z(/I49,cie,KILlMhIs0`^G;#lkV=)?B[79E=>W#66FXl2U_^k5YAZ<ra!9k5XWE"
    "%KHV3iW%:)fDdH'oDdGBi;Yb:!s%0WhZ\"Pqp&?fJl2UV[$32FR)#u8h-NFt`*rt^.q#:U\"o`*G@*rsXerr4_Re,S;)mJm\"^qZ$Bk"
    "#66(Nli6AP&HMb/s8NH,jo=]I`;^&B%flV/ec-$X!!&tt_#N0h&HEjP\"T\\E!i;X,a%KJ<c,QJ5Qq>W#Hq>UHqoDe1W#65A:3WKoq"
    "&HE+;%KQ5&mf+s@$NLqBe,Sh8$NLJ5I/i1*ZMu`]ci4sa.0'bV])TqQbPss1\"9A,pZiBq&&c`+9,QQp*s8NQ/#6=Jt6NAh@ir9Yl"
    "nGgB*hu?(E`W'3Cq>VZ>fDj\"niW%=*cMqASMZ?<KC&ga(\"9@<YmJl#Bg],Is!!#1_[Js2+;#hX;C&bdE;#hmBEWElSXT(9\\#QP,1"
    "\"T[N]1B9cBs8W)u0`]2n1]U/JWrF:DkPt&O'EIJ!eGjst[/^.*@/t?K(BD/K_uH/*o`#F%,66-kh#HR;9*!uOrr4&=nGb'?J,g5_"
    "\\G`i8Q2g[[XT0ID49.nP'ED,5'EJ\"0!s\"PchZ(4fL&b!KgA`5pUAo-2ci5?mF8sGadJm&CAcNPGA,lW1@fW&!VZ4d<Z2\\S=WW8ps"
    "l2Mt.g],_%2?-2I63-ua#lpe%F8s)VT`8L$PlKnG-3.HRli4Ws.00;Gci4sb]DnQ(UAl;8#66FX0E<?t7fZ9a?NBEl\"T[ifT`RL["
    "HiT</rVuBeli-qb%KHh9f)I&s'`dFs8c\\;Zo`$B@k5WR'&-*pT#ls`\"ir9)\\1]YGnp&?9;iVs8chZ\"&c_Z/Km,60M\"hZ\"f#$ii<g"
    "!rs2=jT#)V1]T309E5(nli/F7\"9@`eq#:m*j8Tnqmf+=.'`\\dF^&RX&q>U^#2ujNjN<%6'fDd2u*rnh3jT\"EC)Z[hV!W^4>*WVo6"
    "lMm7P>QEd`_Z/Km492qlq>Xt*U&QA<<rf9$8H?X-2uj<d#QQ\"J<re?^YQ+Fuf)P^K])Uah=9+!S?2uVYEWG_2iW&!=)#tNSp&CT_"
    "E<%<c9E4V`kl8X%Y5]\"4qYqN8ir>nUWrL`O1]R[Z/HBnn_>j0-lMpk`0`VIZci9.-@K:oX8H<Z/RK!9f(]_MS/c['q8cK\\/U]1W#"
    "'EG6856-<80`^qIeGiqWW;dq>!!'D,qYq*-XT)N*JH,QI8,r_lr;R6,dJkj\"%05u!_#G)Kmf22E$j\"u[l2TrHnc&ssp&Fdd#64r."
    "*!#j8!WWW//H>hPjT\"rR!<<?)huEEM(B=[?mJd4f-iaeY!<=qV<WEX1nc.GFs8NQ/;#n-+%KJ*]\"oni-%fe!XmJd@j&HEXJ+9:^,"
    "oD^*:(]a7/rVuNi&-*UK\"onW'#QWlakPt,Q'EIP#1]ROVp]'%K-3+JT2$!IPmJln[+TUL$mJd1es8Vin'EIFup]'LXhu=f!$NNKn"
    "\"T\\N$'EIb)\"TZ%3(B@/0+TUd,4TISEpAaO[rVuirlMi12kl2\\(o`+^dbl8gdk5Y;Xao<sn#QWWZli/X=q>\\;2$iobrnc.;Brr;9`"
    "(]YBQ8-$d3r;Z-`(BD8N!W^mQMZ;<.=T9'8@fZN/oDb!R?3&saj8T2]IfH;F$38u`HN1,IY5WkMqYqT:%0-n;_Z3\"')urA+C&g!h"
    "\"p!id*rpNbNW9psO9!?$?iVJQE<)m9XoE)7p&ED=bQ$H!*rlfOrr9>*\"Tkq.:B:(fkl904'**[b)ZU$A*<9jUdJa=NP5d'5[fF/C"
    "D?%'E/ca/rP5c6sq#:3k4TNP&+TRT'r;Ni!*<<;COT;E]f`2li7f]Rh8cUgNQ2hQu6i\\b=<<*j90*189jo=]IpAYj-:B8T<1B;n("
    "[JtIOkl3:9m/Q;MC]\\8Ll2Q55s8V0[p\\ta(mJko?o`+.Tq>UEpp&>X)oD\\dj%05Dfo`#d/,6/Y_c2[V>mf+('!s$RF-iaGO&c`CA"
    ",6.cF0E;4Un,MAH$ihaWlMi12aT!dk+TO+p=oe3p%0.1E#lk83/cb8<jo5nm_>j0-%fl;&(]Xa?qu=b;(B=L:hZ#)+*!#d6('+42"
    "li6,IjT\"9?%KO9D)?9g=]`7$l.0.]o\"TT,7)ZUTQkl2t0kl:\\_#lknE*WS/\"Erc.</-,JFhuEKO#QX/i`;^DLl2NU@_uD^sm/R(b"
    ",65sfrVuNirVuls-3+>P&HE+;#66X^,QL\".)ZV#]-NG%b[/^+)A,dAGd/U0H#QP>6(][\\=)$'^:`r@=bqu?NmAH8M*#6;131B8Hr"
    "p&BC>FTD.8\"TT59C&fR\\_Z*++j8U\\2Z2^'gi;_+&)ZUu\\-3/`!qu=k>\"TSl0rVk^S=9-tQ.KFAeLB+sd4TG]e$NTr$OoM$RLB$fD"
    "2?;n>oDcN(%ffE+l2N76)$%&D\\c::];?-k#$36^u,QKt,.feu:^AgJ!rr;9`pAZoKn,MeT<r`L+\\c;-u?N4X;@fS[l?NA\"Cd/W&("
    ";#_40!ru0to)IDCdf=[n^AgFu^Ak;7)?A@gqu>7IirA'=^&JuN('$&io)DPe2uj$\\U]9obr;R*(q#Ba](B=L:oDe^f\"9A8t)#ssC"
    "cMn.MhZ\")d&HLD^h>[f^hZ!TVo)CHFs8V$W!<DEbp]&nGo)J^h\"ouC;qYqW;#lqU;r;Rf<$igD1#ll(Jo`#j1s8Vrqnc(3A\"9?XF"
    "l2UDUg]%EW%06&#li.1i%KP,\\+ohWDj8Tbm!rs&9rVmo=n,F^7#QQ\"Jmf*[qs8VKd/-,ACe,KgV5lg<Pl2NgFn,MJK$NL5.fDjh0"
    "ec4n6*rs1Xo)J7[kPl7shuDI2%0..D-NFAOn,EmufDkRE-NFVV)ZUu\\#QPY@&-28#m/R\"`kPt2Sp&>p1%06#\";ZGYS'ECK#rr;ip"
    "$38HR3r]`kB)_r5-id?M\\,YLgjT#&U]`5SC=oY5tp&EhIL&Z5pK)RA&rr:mU#6:4me,RqtAcG0uhu=\\s^Af;Uq>V0/M#T10n,JdU"
    "-NKG3J,_A+Y5_l02uq#!F8t1uY5apibl>9TZN-a#HiTB18cNN)g\\r/mK`;eekPp#5Jc31\\p]&tH&HIUdb5]igdJjaX:&t=mjoG\\g"
    "i;Z@KmJk6,-N6d@\"99;>IK(PmDuc^6rVo%]qYtX:'EF^(OT7WF&HGK(J,qA)VZ?;f7fQQj*WG:&li2S;d/WY9])BeOlMjKWPQ8,k"
    "7KFM0l2TZ@])V'q'`\\mI!<<*\"rVt\">&HLPb&ch\\+#66@VkPscG#QQ^^\"9@E\\[Jpa;n,F\"#7K>UP!rs#8j8TSh0E;:W/cbVF\"TSi/"
    ",6/GY$NNs&&HM8!li.Y!iW&-AaT(H'0ED+PnGhGH*WXaj)?An!s8O)>)ZTp>r;R-)lMiU>q#Bpb*WYO+gA_ogr;Rr@iW%m:!rsDC"
    "+92oP+oj:s^An34h#GLr+TO>!g&LpK!WXbOmf2nY'*'ih_>j*+!WZ@'_>i-er;R0*/-#_O4THH%n,F%$#6556!WWr8nc&Rhp&FU_"
    "qZ$<iaSu_MrVtsY'`dIth#@KW`r?\\P?3&:N,lmT;8cY[fbl9O#eGg`n3rfuq!!(dR&-0iP+oh`Gdf7nuq>\\50oDe(T,6+56mJk''"
    "OoMB[\\c?\"8f`-9upA[/Rl2P]&mf2/Cci6oD>Q7J!p]\"V$-3,:k;ZOT43rm1uqZ#[W[Jpp@8cNu6,67'0+oj1p0*\"6;nGa:)cN!nD"
    "$il@hmJe^;Due/_O8m,ubl>Z^JH-8^!WZ^01&sN=s8Nf6WrK.\"Y5^B[dJsjZm/ZhZ0E@I>Q2pXY;#h(+(]XX<(B?l'%ffE+Z2c]]"
    "`;e']\\GmfS2uns<!s%6Y.00#?\\Gu+!j8[4#4oc/prr9n9`W,c6])O)W;#hsD;ud+&m/Qt_,6.cFirANJoDa=?(]ZPrOoMH]'`d(i"
    "\"ooVC;?.sBjSujmZMu9Prr;*[K)cVdp&?ZF1B<+.4okN[nc'!u70&&AHiNm@m/Q,GHN,;laSuMGo`$'70*&rj_uC5Ihu@To9*\"tk"
    "3<8:C/c[=#`W+Tj.KB_SqYpg$qu7f>h>\\Mr!!)Qh&HL2X)$'[9s8O#<\"98f0!W_9\\.KBtZe,T@GiVt/'i;WcW'`\\[Cn,ELjr;R''"
    ".0)\"$fDj(p%KPJfgAg=8^]+W@\"TT&5rVm*&:B9b]!WW?'a8ZPJ!!!T2kPm.7+TMTEYlRf'.0%Hi])PJ)e,P1%FoYnJI/d^W%KGGg"
    "AHK4<\"9Gh.T`:5T)ZMr\"XT)f2P5eni*WN_N'`bE:=T:G_f);rT%fZh8R/kn?\\,WT3fDl!RK`LoJQ2nr)jo0o4TE<UBY5TI@mJkH1"
    "m/L>j*!)6)FoX5pF9\"6!GlAHZ)#t`YiW&rXq>W)Jp&EtM+TT:W2#ue=aT!mn!<=eRrr48Ekl9oIj8[j5l2MFt'EJ.4q#C9l*rtR*"
    "hZ)O6q#:<o%05&\\#6;^Bp\\tR#qu6]t#65/40*']*p&>[*qu6Wr&c`1;$ihRRnGhqV,le#I&ca'TcMmnFh#@`^\"9@<Y!<DWh+9:3s"
    "!<=MJq#;W?('#uf-NN*)!W`)spA_8p,QJY]^AeWB%fdgS)$$rA!<<Q/$igtA$398h/cbqO\"98K'li.n(li/10d/WqAli6GRgAgjG"
    "$incVmf3:d%05JhkPkS`2?<RQ'EA.6#QW*KiW#_Rli5N8mJl>K/-&0?*rlWJ'EHnf#QP;6`r?VN(]Y'Hrr;Ng\"p\"N\",67E:cMn[\\"
    "rVn;H!<D-Z0*'5r&-+!V'EA=;h>cjA!!)?bo`#^-#QP)0(B?`$\"T[ohd/O:M&ca?\\mJleX*rmbjlMo$,k5X$4q>^'d%fcq:$31Y<"
    "rr4JKr;Q`rj8T8_)urh9)ZXRNN;u!=*WTgQFT;(7FTB_eKE*:u)?@JO<rh\"Tk5W@!f`-3seGtI+)uuo:WrLTL]`*3V?iN+dqu:[9"
    "2uc2Ep]$EV&HILa]`3rj,QHBq,682QWW5Kg<<2Lf!!'\\3NW=M.E<*rX<W<F,Z2Y74`W,c6PlJT\"n,MkVg]&K!+TU3rcMu,gIK*aV"
    "K`Jgd.KJ?*d/Q6/`rBiT`;f9*8H4kQo)IGD.005E])PA%GlW$f3r]`knc'!trr6(#R/^t&2ZVt>*WW\\L8-&Jc2ZVP256-ZBf`(pO"
    "PlH+1p].Grj8VjREW?jTa8j*WIfT9D.ffDF%KQG,nc/%XXoCfiVuQ>fQ2nf&e,Q-A-NFYWs8P:_'*&(6r;Qm\"VuI,)Q2e>oTE+Zb"
    "C&l`_9E6dICB.*/EW?CG4TJRa'`b65('*OuCB,seIfS@*-iiH14og99g])*jY5^K^,6&ti;#l1I7ffUh.KJf7,QIlGMu_l;)ZUWR"
    "mf/LOe,MN1\"T\\>t/-+<%c2Z`%&HFfk)ZX.C<WI\":dJs+D9`R*P`W))$U]2V?]`0)S2ZTKMk5PYddJrb:6iaar*!#:(i;^q!,leh`"
    ",lm]>3<.5&WW1ZO'EC&l;#h+,_>c4i.KCFg+92QFHN7FRQN&H8c2XO=p\\l*3c2V8Q?N9g#,QPUZ,lee^6i\\b<;uk5D;uk&?M?'=L"
    "bl81REr]JGU&QeG2ubu?e,Yg75lVQ!h#F)J492kj^]1\\@2ZF`s7K<\\o*rq/t(]`1f*<6'=rVqrZ\\c80\"k5TQ([/]@i>lS^ARfCe8"
    "p&Dr0[/]XpeGm)[,6/GYEWC+Z1]VFng]+5P-3.ZXHN;.e2unL04TL]HR/g1dD#_EQ5QD/l%03^5oD^BB-3$O:R/bG2Zi?-fP5qHZ"
    "h#GRt<rX!:@K8^pS,a6'8cO/<'EC&l+92oPGlTN!6i]+Fo)Bg4GlUA9rr>mrN;m>dFoN0VeGbp:T)_.WhZ/-+NWA5Aq#D<50E717"
    "6ND')n,Njs_Z*7-<W=`Qmf0$](&o``d/Pd\">lUi(HN2t(4TH&oHN/[!o`%PaDZA_r6iYj?8HD'Wh>_d%L&YQ\\>6=<ob5]0T*rl]M"
    "BE(*oaoJC?U&a<SoDo3t7fW_m[/U:.`W,-$aT(&rdf0CKbl;GX\\cKeM3WG6C_Z0*(63&bAErObla8Vn8)$!M6S,\\lU>lK-Oh>]e@"
    "rr0#!HN4HSf`,1V1'!44\\Gro83<2/A;Z@:/[f9D00*#hg1]`(*I/qXoq>Wk`%0<.&0)qjLNrKamec=V-QN)gA8-%-=<rcY/%0.@J"
    "SH#AbMuT7G#64f*.002C,61I=!!\"GJh#B84LB*hC2ZPu@`W(>c3WL`34od\\F2ZGT6qu/DP0*\"9<OoObIrVu*]8HJ)U$ih+DPlH%/"
    "0*!j/\\,TP1>Q>ZA!!%EG:]Th]p&>*o.0/]69E=\\a!!\"hU:]RWt4oj:9C]I'-eGhB+,ll<l_u>VqR/lgZo`(3W(B<e%q>XOr'EKZ_"
    ":]M+.NrKOg:]UFmFoVI@*<:us`r96D5lb6l'*-;W'`d:on,Re7L&^iGnc.bOnGc)\\o)AReFT<un;uelX2#ns'ec-oq<rZq7[/^=0"
    "T`=ohmJl/F`r@jq2ZOZp`W*=G*rsdi\\H(pp63'g^a8]TKFT4/t9`T&2p\\ucD/c`!Q%fc,\"i;[Zo-3(4L)ZUELB)a%TU]1T\"=9'3="
    "?N:!(3rfrpf)P1;#m&ua,lkj_%KI^R8H@6>i;X2bnc1uV=o]oM3WRV.('6#eDZ=\\Vrr:\"<!W`6\")ZWG0rr3K/.KBkW$3:,+'`dCr"
    ")$&Il56)8q,lf(ge,KUPq#C'frr;ZkiW&!=hZ\"r'd/WJ4n,L`6\"p\"Gu!!)9`&-1hl'EB]bci;l%%feBc*WZ0=ir9\\m0E;CZqYpQr"
    "(B>?R.f^Ri%fd^P\\c2m7#66X^cMnX[70)oYcMt!Gq>XRtrVn;H,lkj_TDrp2<rhF`nGam:\"os>WXT6rP#QP/2*WR_k9)gOD!!)*["
    "*WRqqd/X(E_Z/s%-NF8L.ff/?^&Rd*oDc#pFT4l3XT(6[PQ0;8`;`O3\"opI[GQ6P\"'*.Y(\"ouR@o)IqRE<!<F_uI[T^Al4QIK8R2"
    "5QFjbg\\sG;?N9a![f>Ul?i[_:/H@a1!s!iN!!'b5@/r7eoD]R+`;ber!<D3\\]DirPQN1q'C&^!i_>i-e;#b_=9`X#Lf`0\\*Z2ae'"
    "L]>'fN;jRl!<=bQ[/eGN*WQ]NlMpVY4oih-/cp\"l63':NYl5XB_#Hh&_>e0J_#G_^p\\rJ;CB0Ir\\,]G-;ZQjso)A^jW;u&Z.06dW"
    "aT)&92ZT0DrVh?JC&huJ!!!-%!<?X0>QF9mSc@IE*rlNG?iV,F&HF$UXoKOD^Ar'L>lUW\"f)K%UK)hbJ`W-#>5lYNtg])0l=94N`"
    "Y5j[a'`d@q(BDe]!s&2tp&?6:f`)H^,QQQu\"99eL.f_I-\"99GBp]'a_gAg+2p\\uB:rr3B,p]'OYi;_F/$iokup\\u<8qZ$0eeGl]O"
    "-iiK2!<C@D)upEJqZ$6gqu?$_'EGWBX8hYgq#<;RkPsN@oD]*sjo5\\gq>V!+$ip>-(BE7j!!\"\\Q('$Q!1]W[<'EAdH-NNK4EWC.["
    "+957=f`)9Y(B>`]8c\\;Zg&DBZ=9(kl*<7kqdJrG1AcN2=M#Rtc8H95#m/Op%Du^aUh#I9O3rn7?oDa@A\"p!ofo`*\\G<rf3!+op0n"
    "1B8U!\"p!uhiVs2aBE0F\\$in6Gmf00a!rtjl\"9<'7#64r.+TTO^<ra$:R/fGO/cZdiirA*>/-*]iCB3f&cMnUZg]%oeNW17(/cZUd"
    "/c\\`JM#UHTr;Rc;`rH)=cMuZ!%02Rkp&EnK7K3htI/j6Iec7<&.0*r[,60+le,QfT\\c4;_5QEA9;#oYV\"T\\8r-ij5G!!)Ti]`3]d"
    "FoOB#<<\"TOq>Z][X8b9^$NSNQ$imd:/c_%7o`#3t9`XDWKDuA\\NW7l85QLTZdJjaW)$$$'mJk$&$32=OgAfn,?3#KTKE$]+,QMZ]"
    "S,[\"!K`LrK&-+`kf)H0Z70\"M363'=P6ND3.PQ8`'M>o1.nGaO0'*'0Uo)BF)#6=&hhuD('&HKiN$ii-b(BDtbpAYd+c2Z>ohZ*QS"
    "q>\\qDs8VQf$ig_:`r?\\P7fWhq\"on`*\"p!id!WWQ-%flG*!s$OE'EAaG1][7Lo)F:@g&DlhlMhh(!<Dur%KQ,#ci6W<rVtFJr;S&C"
    "('+%-LB!bC^Ad[&%fcV1)uqSl9`VI!p&F4TAH4Icp].T!oD_biD?.$CLAsmIR/^^tW;f![!rjSI#QWrcjSt5=JcE(V0EAZ`1B9lE"
    "HiF'G/cZahAcE&:rr4,A[K,gsB)qf.T)U&9j8Z+XTE!LBG6#)ObQ\"(3Gl\\$J:&lU@HiJ<i/chjM^Ah:7iVk2)A,V5`q#B%IE<1+["
    "1'#)hJcBooHN<:0jSiEbSGtkT`rFNf9`>t2hZ(RpdJrM3D#df?\"9=P`^&MOAa8s!Q+ok=;pAQ079E3<;hZ#5/`Vg)Cf_mN)JH.Y0"
    ";#_F5k5JTbVZ<q$;#t2-L]I2LqZ\"_<li65Lli5B4!W_Tel2Lqfli.\"djSoJc'EHthnc'X1q#C?n)?:!B!!!H.+TUd,+TVE>*rtp4"
    ")?BF0r;R''&che.\"p!id$39_u+92BA%fc\\32#tJmjT#)VjT\"iO$31V;&c`XH*<>g5%fdpVmJd@jli6,Io`#0s(]Xd@mf*Uos8N<("
    "$igM4nGgo9huEZTjSpt8kl:S\\.KK>F'`e44#ls;koD]F'4THE$#lr?Prr3`6pAaLZ)?A:em/Q)F)ZUEL)?B=-('$&hkl4ui0EC_E"
    "h#H:3XT+Xe,lmiB+99^erVu`o\"TSr2jT#/X$31e@i;XGjqZ\")*.KE6E!<=AFQN+o')ZSn!5QLKW63+[u%ftelD?'b=li6APM>p]X"
    "li0'Is8PUi#67R#/H>tTir=`4mJk<.g&J)P\\,SquVuP'B`;c8+W;hbTGlSree,R)\\V#VP:=T;J'!<BS.DZA\\q0)uI^p\\tHu2?6,F"
    ">l^PtY5bg-63%&eGQ05p^&NifoD_)V>6#cG7KCa6;#`ZY,67Q>)$!;05QIPYg]*<6l2Ub_`rF*ZUAr+1lMooEs8Pdnp&E\\E$31S:"
    "GlRC8(BA1Mrr8\\mSc?q63WF1$aoCc.^AknHf`+A?bPr4U&c`.:*WXspp&5a-df8A-,61.4jo61umJjKl^Af>V^Ah@:('$l*oDaID"
    "])M4!g&LsL('%bC\\c33@D?(IQ@/r+a^].O=0)udg*<=[jEr`':_>j6/lMo*._uCk[[f;0`qu7T83WDkT'*&LB&cWgN/cZ+V<<+rX"
    "n,HAfPlL[]0`W$j@fYfo.feo8(B@nE#QXSu$32FR$32@Pn,GfVcMoU!'`\\77ir9hqg&L783<2#=\"T\\5q$ig_:q>UEpkPt>W*<60A"
    "bl8U^(B=L:!W`/u+TNVboDdGBj8\\9AmJd^t\"ooPAnGgu;pAZB<kPrR%#65S@li/41q#B^\\_>j$)lMh_%!WWN,q>Nb^Mu[2b-NI?M"
    "Z2ViFErYM+qu<Gk2#o!%[Ja/,&HH8?B)jRa'`^H\"=9+6Y/H@s7%fr4#<WMsr7fX;)Zi6$cmJeR7df1Qm0*'&lYQ&,5eGn5&.faGc"
    "4o\\=Y48]<`;Z4H4BE32V=T/R+B)nq1@K:<K`;SZrDuj5E(][/.[f>js!W_-Xs8Nu;!s%rm-3+2Li;Wu]&-2V-0`_7R$inZSh>\\#d"
    "ci5<l*WRqq'*.+n&c`mOpA`J=lMgkb0`VL[kl2V&%fdXNm/Q\\Ws8OqVoD]$qk5Y#Pg],b&$ip/(2uphqec51>oDeC]'EIV%\"onW'"
    "o`#@##lk#,#6<uflMo]?gAh-O%fk\\jrVmu?r;ZBg'EI@s.f]YO(]YKT`r@mr,6/M[\"oo,5j8TPgkPs`F'`dh)/cYkO$NT>hk5PPa"
    "$igV7%KH\\5rr48E*ru*9e,MN1i;`KM)ZUcV'EHS]ir9De$330gn,M_R%fdCG*WRJd-3+&H\"TZsMkl966.KJQ0p&?!3l2Me)\"9:.V"
    "\"p\"Z&mJdh\"lMhY#k5Y>YmJdq%$NMOSrr3]5\"p\"2npAZ$2%04HKg&KG!rVlitpAa4R,6/hdp]'@T-NNo@&HM(q%KQ>)(]XmC+93ei"
    ".fe0#ir98aXoI)S'*&19g]%BVIK2S44oi+m2?;,(=TC>[ao;5<DZ<uBjT#tp#65/41B8U!YQ&26NrHos492bh9)ld.3W;SM7KEDe"
    "E<%col2TlF7K?BerVo%]GlVOXJH0Tgg&R!03<7n9Q2hBp@/mh<r;D<K3WOF**rl-;cMm>62ukQ2ZiOk?C]EPt3rl2Y?N;>N(]d\\<"
    "]DlpNe,P%\"?NA@N>Q>uK2ZO9ea8b]0h#DX\"!<<9)2#mm^3WPoSD#XP;s8TS.QN.Ena8`FEH2q=P6iRJnao3=]1B?50F8mBaS,_@F"
    ".fdoqp&>$m0`N0om/Ng[0E408D?&&a'`ZAV9`\\Z%$321K9`NuL'EDtMc2S.O&HF6ZHN8^!493;!PQ0nI\"TWlLIK+TnC]Jb\\Zi?m%"
    "rVrMiRfBVl%KPtt%05quaT\"g2\"p#\\D<ralQ`r@FeH2^#.!<DWh!W[fPnc'g6+923;q#D01P5dK@ZN*GpiVuFK#QX]#iVsVo\"T[BY"
    "bQ,rg#llg_lMpe^&-22!k5S*T!<=&=+opa)lMp,Kr;S5H&che.eGgBdl2U/N%KI.Bjo5;\\h#HgBnc.kRk5PtmhZ\"Srn,Edr#lkM:"
    "s8Vinqu6j#h>csDr;Ys[$ih.F\"T\\;s%KQM.m/ILpiW%I.-ii$%bl@V@&HMV+jT#5Z%0.@JdJqMlao<@]8c\\8Yh#H^?.KK#=!s%Qb"
    "1]S*fbl@#/rVm*&&ch+piVsSllMiF9/cal1&caB]pA[/Rq#C6k$31Y<gAa;9eGh0%/ca&o#66(NbQ$]($io_q$ih.Fr;R''hZ*HP"
    ".KBkWo`#O(n,I)%jo=lNf`/nieGne5'`]T]!W_<]&cb#o!<E&t0`Wp.,QK1l`;]o>irATL)#tr_$31S:&c`aK3WR5#c2[222uk3("
    "f)HHb1B?b@'EB'Pqu>gY.KBMMoDegieGoLIiVs/`1'#]$li/:3*<7/]nGi(Z&HMD%o`\"mk$ig8-\"99&7o)I/</-$Ofm/JO8mf1o="
    "p&Fph%068)rVt4D\"T\\5qXoJ%nk5PM`j8\\uUYlDQ>m/I_!o)Agm#6=Q!'EJ%1!s%fir;RH2l2Mh*+TU6r])NcN7KCs<#6=`&mf*Xp"
    "#6<ufp]'LX1'#`%#QOr,\"oo58$392f#QV^@\"p\")k.0/f9h#@lbmf2;H_>i!anGa^53rgB'qZ$Kn(B=mEqu>jZ$io;e$igD1'EHke"
    "\"p!W^nc&pr$39i#`r?qWe,Rep+ohTC'*'E\\j8]/Zs8N6&&cbH&qYps(p]'@T&c_n3b5^#l)#t*G#QXMs!s%ijqu6d!i;^Uml2S'h"
    "b5^c,'ERP\":B4]$9`X/PM#S7kV>iLR6N<SUrr3i9_>qXV$NTAiao>uP/cXK'f`0t2SH#ts])P(r8-&5\\@/m#&`;K]:!rn2Z[JuQn"
    ")?4IP@fRSMi;[EioDl<!FoOr3'EKfdkl%:VAcSt4;#eT9OT6=#pA`86Zi:..CB*&h0`N-mjT&llrr:^P%03F/M>g]Y!s$7=kPs`E"
    "^As&hpAb-lhZ##(QN5S;$NSENErRWiO8bsU0EBf+`;fQ1iVpUleGtm7a8Z>DEW2O/6NEAN.fWNL:&o)14oeL\\70(p=pA^uimJt`9"
    "rr:UM\"TThKmf-/b)?I)Bp]&84XoHlMW;eXR(',ia]`@m.@/iXqciDo%AcNDC&cf3:Fo_%3nGb?E&-.moo`(WbSH\"$<)unsuO8iVg"
    "(]_JRC]?Ks\\c4/Zdf7r!#6+f+'`dS\"9`V9pLB!23p\\mV^C]Ah_B`CR&g]-gD'EA@<`W+]mcMoX$L]H',nGbZOIK,E/=9'WID?/_s"
    "YlO1k7fW8a-NN!&h#Q./`;cG0[/]q$5QJb%HN5Vu-idWT,QP@SlN\"m'-NF;M]`2XE\"ou^Dc2Ta&P5e)R*s'Rb(')SY'EMeG[f@rZ"
    "AH-KH'EEL\\+od,nDZCm\\XoC3XN;fFKPlFDY<<&-^2?3aXT`6\\G@fR8ElMng&hZ*KR63-]YnGgQ/2#oW9V>tT9_>d^>kl9rJVZ00e"
    "o`*29PlM0lgAd35lMem)2?4$`JH1o6;utSM2ugYmiW%+$K`>!OBE/qN]`?:V5Q?04('%kE6NF[s\\,VWlH2l.hp&DZ(O8p=%@/ku]"
    "lMnp)(]]HnMuWeVHN;.e5QFLYAH32>O8huT_uER5,60@r\\c;[/V>jHoX8cW/Sc<R,$3:#(_uQb94TOC>li9$FRfM(?+p$^(%fcb5"
    "mJmUp=9)J'Q2_p+MZ7Sp7K97b^&GbFIK7\"\\i;_1(\"oqO#lMkApaT/XJ2?,$(\\,HI/WrEV1)#r=hq#:U\"6ib%&%KWR0NW8GH:]H4N"
    "huFYpUAkDsmf+O5Yl?N[li5B3l2QG;$3(kBCB1dC1B/*i&H<[L\"TZXDPlQ+2,lo+g)?<#&_#L>30ECkIo`)K&WrF(=ZN0e\"TE%mj"
    "0ED%M#lsDnM#N2/FoP,9(B=R<\"TZ^Fr;YXR4ok0R$NT#_l2U5Ph>\\/h,66p,g&D-S!W^:@fDc3Y1&qpelMh:n5lgWYnGhGH$39_u"
    "r;Z<e%fl2#\"9@]d\"op4T/HE?].fec4mJd7g#6;+1o)CKGp\\uWAd/WY9!s&5ueGfsXoD]:#(BEe$huD^9>Q>*2$NPSSC]:C8;?6Ik"
    "+TP^HWW++AFTAuPf)H0ZP5eJ]B)f1:gAf.kRK-Umn,N=c]`0&R'EFm-qZ!&cfDcuoI/g,FRK!p#\\GntskPs!1P5f7s'`mIsbQ#N\\"
    "`W)D,ir8lT&-+WgaT&IE1&rHtDub@e<rc5#9)n2V\"TV[*l2N:7bQ#-R8cV?]j8\\oS2ua]pnGap;ir<$YZi?Em9`KtM/-(J)-ig7H"
    "%02Liq>\\)-aoD\\I=TA[,VZ5fY/-'hn[K#4cM?!AN8cXPEp](3lRK/rZmJd^se,M<*?2qJ8qu5@M[/`r&QiNQS%fjWNYQ#O@)$$i>"
    "DZ>^saT-2YXT-oQ5QEA9L&SR]^Ai?UJH(i6dK%;ebPs<t>lWpcFoVXE[f=JL+TRT(IK)e<7K>:F^Ae053rf9]?iLQ85lgES7K4q>"
    "<WE!sf`--qSGsZ28H>ReeGlBF2$*(CcN)o(=T;.rqZ&h\\IfGT3@K;8c*rt-td/I)Idf+Rm;udR3L]943\\c:=_d/Q6.j8WiofDbOE"
    "B)lTFCB.oGa8chPZN%oDV>h>3EW<`P2ZO]pe,O(\\Wr>*\\/,obQ56(rg('$W#LAsU@\"9=/U^]*Hs])Jc2.0&o=VuMALli9`[qYqW:"
    "%KP5_)ufp>NW7#t^]3!eb5WI^ErRus&-*CE2upkrXT-KDNr\\_Nf)U=$&cWgLL]G[!6iT[W3WNsqBE579hu<]Wd/Og\\JH/sTK)eLD"
    "3WQ;^_#M7N%fhama8bB'8H;3ZHN+][U&P5q\"p+K!49/smaoJ+7PlE97]Dp\"QM#[#F*<=pr1]Yu)!s#M(VZ.tC@fQB,iW\"`7_>g2/"
    ";Z<TpI/m.EB`P.5>6%\"iBE859hZ+Gn0E4`H%f`g6CB(R>%009+XoMo1!!$C,T`9B=/c]eh>QA.27f[3&U]@7lPlUX[?3$Gq%KN1&"
    ".K=YmZ2\\54%feus=oU)T1]IOW!WZ!rnGhGHRK2aTnc,Tf'`d7nkPktkqu>s]!s$1;(')nbrr3W3l2M4n!!\"8E/-$@ao)A[irr:@F"
    "1B7mbo`#L')Z]4(;#on],QIlG3WSsT(BEn'j8TJe/cYnPnc/Car;ZWnqZ$?j+TVE>!!(pVp]'=S*WXdk!!)6_)?<A0jT\"oQli6)H"
    "])N$9#QP)0'EAI?lMhIskl2=se,L*^#QR[$j8\\6@c2S(Mo)IGDi;_R3oD\\pn)$'=/!!#1_$io\\p!W_Wf)Z\\\"[r;Z9d*WYd2d/Vbu"
    "&-*CE\"T\\8r.0.fr.f]\\P`W$,Bjo6D&ir@a4\"T[W`-3+JTp]&V?d/Vr%,QIuJjT\"cMli/mDr;SeXF9%d0!s!KE<<,bonc/Oeo`*kK"
    "WW9a5:&nAr('&[\\$NXT8iW&$>^]0JtIfH_R+oj.o*WVN,A,estT`F-Q'EAI?)?AFiJH$2]g&;N_5QIte/cZgj&cd@[;#mg#\"98c0"
    "E<#J.hZ$1JHiWp@j8Zmoci7/J_#Hn)r;c-_S,Z%[ZMtpEV#]$F+TF>\"UB!LX56,^(=o\\^+-ia5I.fbP.63&;3A,hJfhu<iZA,mAF"
    "O8qTHir>bRa8^8^])Va/,lcd%8cVrnM?&M6B`JnL#6;R>V>qS9-3#%e&cbT*%KKZ3)#u8hMZ=Xqjo9o4^]2g`GlJBVpA[8ULB\"=S"
    "dJmPQ8,sV0_>dF67fa2&OT;B\\!!\"PMkPs99[f?1'0`Z+k-N@'G1B<:3;#iTVPQ6XB^AerKY5]@=n,EIiK`@58f`/tjRfA3ET)dLB"
    "MuXChWrT7%^]6Y#YlES[%ff9'lMh.jcMnpcl2TQ=V>n.,D#^+-9)t(RdJj^WIK5H/DZ9b<LB&7nN;ps!^AfY_J,_k956,'jkPq@X"
    "eGo7B.fUao[JsA/q#BOW7f^g6U&Sg+'`VqK0`YP\\+og'l*<60A:&p=SiW1G-;#al&6ic'C)uq#[&caljpA\\S%4TKp2&cfQD#66me"
    "lMk#fm/YoAm/CDn0EB](cMoTtW;mV3K`B*nirA*?\?3/d[Q2o//jT!L(_Ysc>GlQ_%NrL:(9`V!hAcK@@c2UrIMuMT5]`4i.JH4R-"
    "%0/Qm1]Ub[BE@At])\\6!j8UY0(]dqC,65IWAcSb/g&M*PAH>[/=octNGlZn)hYp7MirA'=(BDn`l2Sd'&HG&rli5T:!<<i72#u#'"
    "lMh.j)upiVp\\t6oo)Glm&HE1=`W#u>nc/+Yh#@TZl2UY\\jT\"TH,leAS+opj,`;fK0f)H'W+oq<9$312/%fcV1eGgos('\"gE#ll\"H"
    "#65M>&c_q4pAZ-5q>^Ho(B>ET$NM^Xo`+\"PjT\"ZJli/I8jo>/Vec5IFq#B^\\+TMWFnc'O.\"p\"Q#!!\")@s8W&tj8\\';cN!V<q#;N<"
    "8,rtso)B1\")$'^:'EH)Oqu7')2ZO9eoD]I(q#Bma$NTVpnG`Lhd/Ps'iVs&]lMp>Qec5=B/-$4]o)JRdirAEGm/QbYli65L%KQJ-"
    "bPqhJkl9oIoDd)8$NS3H!!#4`nGi7_%04TO`;f-&p&FgeoDe@\\mf3%]rVtRNq>]m_*WR;_*!$!<o)J7[-NNf=nG`Rj*WRtrh>])-"
    "jSpA'j8Zjn&-*4@ZiBRq.0/T3nGi:`#lr?Pbl@M=&HE=A!s%Qb\"98f0)$'=/fDj>\"XT&D'!<=5B'`d\"g]`>J?ci6*-*rnt6,lqBQ"
    "`W'iVoDd&7^Au(L!<<-#Y5bU'/cX9!3r]<_!s\")Uec5IF_Z*\"(!!)3_>lY*0Fo\\$3PQ1pg'EC])_Z)Op_>be]J,ht;EW=8_[/Xe>"
    "(]a++_Z9W7ZN%N9YQ%;r[/Y%Dg]%EX('+C7o`(`fdf>:*5QF+NMuQ9I'*+O&dJre;iW&fT[/V!DaT#HEf)Hcjci<M7XT+%TYlDT?"
    "]`7g-B)dA]0`Z@spA_c)li6MTJ,o<Ca8\\.\"9)u@!<rfc1!!+hT8,t+=d/QQ8=o]lL3WN1\\5l^ue`W%%\\.0/`7<<2dn3<2qW'``%M"
    "j8Ra3)ZUcVjo;I_Rf<Nk)ZZ'$8cX8=&-0$9s8N`4o)JRdPQ0A:cMr.i%KI\">XoB+9m/QMS.KD%#T)\\H_3re\"8K)YuScMr\"d]DiZI"
    ":B42kX8`2#_Z+r^L&_P\\6i`2Hp\\u35q>]^ZZi:=3M>rkASc>hm;ZG&Bi;]JN+9)lP\"TV6srVp:+])TqQkl2(l(BBa#[Ji,ceGgHf"
    "*WUQfM#bj$dJjFO1&s?89`W`D7K@Q2W;lVl)?B^8mf2qZ@/guB_Z)7h0EBZ'oD_Veh>bUs2ZOHjhuDR5DZCOQdf94Er;Z-`nG`Ig"
    "_uCYUo`#s4cMuMrgAgpI]DokMmJed=!<>[k+opj,j8V+>ec5RIq#<,M\"TSN&m/I%cr;RK3q#C<mqu=;.%0.1Eq>\\_>q#Ba]iW&3C"
    "p&>m0_uJ<fnc(!;ir@O.(]Y<O#65bE\"98l2h>\\)f0*(hJ^AmU#&-1D`\"TSi/^]+]Bm/QbY-NG\"a%0.%Ali5Q9%fl8%n,MnW%KPtt"
    "qu?\?h\"T\\>t4obff+ohTC'EJ+3nc&Rh_>j?2a8ZJH%fk5]'*.M$$ip)&l2Sg(&-2.ug&M$Nk5PG^!!)uta8ZJHm/QDOrVt4D*rts5"
    ";ul4`('\"mG!s$gMq>UEprr:XNl2U/NnG`Uk%KQ,#q#;*0(B>HU('\"jF\"T[`c*WQ<Co`+mig].<ReGg<bd/Wh>(]`Rqli5rD*WQlS"
    ")#tZW!rtF`!W_'V+TN>ZfDc!SpAb$io)B.!,QQj(!WWu9'`\\=9n,N1_ir9_n*<6fS%06G.i;Y)'rVuKh!!)Qhf`0b,+93_g/H?%V"
    "jo>2W$NM+G&-2A&%KP;abQ$>s-3+/Kj8Tqr#QPeDli62K%KONK!<=PKj8\\NH-31CP`r?qWl2UDU*<6fS&HDt7&HE7?,lduH!<=\\O"
    ")?:WTnc':'#lk).%KQG,q>VH8l2N+2k5Kf/'`]9Tg&GO]>Q@k*jSrHb[fDlrD?/\\rk5Pkj7f\\/?U&N@;XT,X,7K4\\74TP9WpA]gG"
    "OT/tn$3.@3)#spB1]Yf$ErTqU9`Rcbo`#'pXT.hj2ZP'&YQ\"G!N;oUO>6$M[bPp5q/cd!mNWAPLYlB1PK)]*VpAb*k@fNk9F9(4u"
    "9E679`r7.^T`;Y(bl<:qo`+I]ScAE`)$&Ik@/guClMhS!<r[:BHN.m`g]*cC3WO1#SGn`P^]1bBoD^]KL]9+0o)AdlRK()'.KPP0"
    "X8qnmT`=BY\\,]V2\"99MCo_pBA*rZKH7fX)$V?)h[^&LJ#mf,<IJcH,X[/a/+_>rTr^&MOA,QPa^;ZP,C)?;\\rXT-BAgAh*NY5cZF"
    ".KDL0`rCDcK)PuT9*!oMNW4G,*<<)=\\,REIbl8(O<<!@,('$o*%KLML`W.1_'E@e+s8U[MmJeC2L&grIWW,ir.KK>FNW7*$JcM;?"
    "0`Vsh\\c48^3WN7^q#C<mYl>I=<r^AD+TU9sL]ES<3r`dlnGblVdJj@MD#ae@hZ*6JPQ6:7,QM-NZN%'-YQ$W`j8ecNR/fq\\\"9@H]"
    "p&6B?e,LZnSH(YM,li2iNW2rXec0\"W[/[$'nGpZ2I/r7+f)?Ne`W%Lks8OSLPQ8W$lMhb&f`1[F('\"aC('\"O=\"ono/mf,?KpAY<s"
    "%fl2#*rtU+h>dBP/-%:&)?B^8#lk&-mJdq%o)Ajn'EI\\'#64o-$NNHm`W+uu\"oni-/HGPFe,KaT$igq@%06A,)uq&\\a8a]i6i[Po"
    "'`\\@:$NM7K3<1H-%KHq<&HLYe*<>4$\"98f0pAY*m#lr-J\"p\"T$'*..or;R]9nc/7]$38u`&-1qo_uI:I&HE(:\"oo#2$39Mo,QJ;S"
    ",leASrr;or%KQ\"uqZ#dZo)J+W1B7UZ$ior\"r;S&C,ldrG\"98f0\"p!W^/-,VJ*<>:&_uC5ImJdau'`de(n,MqX_uC2H'`dk*('#<S"
    "li/./r;R]9nc&^ljSp_1dJjaX;?5DM-NN'(*WSG*r;T7enGaC,0E;1T!rro5$NTPn)uqAeqZ$BknGhJIc2T<p)Z]F.!W_-XrVt@H"
    "rr4&?(B=R<0`V4SrVtjV2ZW[Rn,K9bj8ZXhr;Z]p,QR]@&-1nnq>Ug&)Z].&#QPkFm/I+ee,RMh3<0Nhmf*Llnc'O.f)Hflk5YD["
    "d/WY9'`d(ir;T@hq#B=QrVtjVkPmOB!W_lmb5_D>#lsGo.0(Lk#ll^\\&HLVdgAgXArr:4B,lk%H#QVsG'`e.2/-$.[(B>i`#6<ib"
    "o`*qNf)GjQo)CoSgAg+2%fkSgkl2=s$NMRT$ihgYir9&[kPmUD(]XmCkl1ng2ZW\"?,66a'*rlWJm/QbYl2M4njT\"*:\"onZ(.KBVP"
    "+93&Tq>]m_2ujEgnc.hQcN!A5iVth:&HE(:)up3Do`$-9+99Ubr;S)DqZ#XV&HMM(\"T\\N$aT&FC#6<'L$NSNQ9E<H>h#@`^!WW?'"
    "[K#ju'*.4qrVu]n$NU2+`r?\\Pn,M_R&c`CA%fl5$rVse8#lk&-2urpW#QPA8!<C:B$igG2m/I7i<ri-t0`^)1qZ$ElpAYs0hZ!i]"
    "kl8d)%KPMg,lgU=*rlcN!!)Kf!<<u;&HDt7r;R3+(]Y9Nrr:sW8,sY1p\\u97j8Tkp&ca!Rl2UY\\[/U@2iW%C,p]'1O,lls)irA*>"
    "dJj4Ip&>X)#65G<p&Fge$31,-nc/%Wo`#6upAb-l'*'0U1B8U!q>WGTr;YdVg]';7nG`Ukk5QJ&$NL\\;jo5Mb\"9A&ng].0N.ffJH"
    "p&FFZ)uplW.0'bVdJrh<1B?P:df8/'d/Oj]q#:p+rr;'Z_>b\\Z,lgF8m/R+c&ca!R$igM4oDe7Yp](6mo`*qNm/QPS'`\\aE$32FR"
    "%fd4Bmf*k!hZ!QUoD]=$aT(c0$312/m/IUs&caun&ch.q%fd:D.KC4a#6;aC%fl,!hu>e=q>].Jqu6m$(B>TY%fcn9nGh2ApAa:T"
    "ci=%Fqu8PSnc&Ui&-+*YnGhqVo)H`0-34)Gq#;-1jSokn\"TUF\\rVu3`)#uAkkPmOBpAagc$32a[.0'q[!!!i9$321K`;fK0k5Ptm"
    "qu7T8lMgncoD]0u('*Ot#QP/2rr3'#0`_4Q\"T[K\\q#@u+jSono$32UW*rm/Ydf8,&$NT\\r,67K<q#:m*p&>a,q#;oGnc/7]$33Qr"
    "oDd/:gAg%0h>d<N'`de(m/Qh[r;Z<efDk+8&chq270)$@h>aq`o`+^drVucpp\\tg*oDe(Tli/X=f)GsT*rlfOgA`#j,65danc'U0"
    "XT/\"o`r@.]nc.&;#QU\\#!!*#u'*&19rVmu?-336/jT\"iO!<DKdM#Z<2!!)3^!rru7kl9<8kl8L!p\\t<q!<Dloqu6d!fDjJ&'*-\\b"
    "!!)0]+oi,Rn,M>Gj8T;`%fefo/HG>@0)u^e!rrf22#na!pAZ'3kl4$Nm/PH4iW&EI/-+l5pAZB<%fjEFn,Eq!irAZN.0(%^f)H'W"
    "hZ\"Jo'*.S&lMhb&m/Q\\W\"oo27eGj([+TVH?s8UsU#ls2hs8O;D.fe3$$inHM8c[EAmf3%]!!*'!&c_n3mf*Oml2UDUq#B\"H,ll$d"
    ")#tHQ)ZU<I('*Ot('#'Ls8OkT'`]Z_%KQG,m/QDO+9:O'gA_<V!W^UIirA?E#65#0\"TTSDp&>3r495!Q_Z'rCo)J=]p&Fsiq#AkD"
    ")#spBq#:j).0/W4h>[oa*!#I-h>c70o`$EA*<>j6T`<48iW&$>kPl4r$NU#&f)PdM.f]PL*!#I-1][.Ip\\uH<GQ@X@,le,Lr;R-)"
    "gAgsJ!!!3'rr3f8*WQBE3rfB`r;Qs$a8b<%rVmQ3hZ!r`8H:dOjT\"!7$ige<li6JS9E=kfir9qt1B8$fkPl7s$NTJlq>UKr)ZUBK"
    "\"T[ohq>]p`\"99VGpA`VAaT'ikpAY3p\"T\\#k0`VO\\*WQ<C%fl;&\"TTSD$igh=-icF2pAame,lf.i#lr`[0`WL\"eGoFGoD^9?g]%?U"
    "!!)]l+oi2TjSo8]eGnb46ibm>#6=#grVmc9rr4&?)#uGmk5Q1s$NT,bci<h@/-,_M$NS3HhuE'C\"TT_H+oiV`'*(?!bl8+P!rrK)"
    "r;Z3b%fd(>\"99&7\"ooYDp]&85:B2:5lMpSX\"ooA<,QJ2Pn,N=cnc-?'r;RN4!<D<_rVm*&(BF%+j8T;`mJe+*ec-'Y%fkSgo`#-r"
    "\"9?OC-33Z;0`^eElMpe^g&DrjjSo2[+TUj.huDg<ci;r'li7\"bcN!hBh>d*H-329i)ur)$n,MkVrr:RLr;R0*g&M'Oi;WiYfDbsR"
    "p]%5m\"oo8963'%HrVnSPnGi:`&-)t9qu>gY`;d%@g]-jEe,KFKpAaX^q#C3j$NU)(s8N-#f)H'WaoD5;b5V\\HnGi.\\\"oo#2o`#[,"
    "ir;LK+9;HA.0(IjdJrt@ec5CD$39Ys/cZ\"S#6=c'.ffJH!s%$Se,S\\4'`]BW!!(mU+op3o!WXkR0*!C#j8\\3?&HM1t/HF?$0`VX_"
    "rr3B,'*'3V%KIRN.f_L.s8VZif)GpSlMgnc*rn+tl2M=qir9ns#QP)0!WX>Cq>][Y,67T?_>aT;(]Y9N#llFT(]`Op)uos=`;f*%"
    "$NLh?%KOcR0`]N!_>i'c&-+Hc%KHV3.0'VRi;_+&pA[S^%0-P3!<D<_!WXVKh>^%H'*(K%%KHJ/!<<<(!<<9'\"99)8!W_cjdf0s\\"
    "m/Q&E-NFYWcMng`k5Q(p#6<!Jg&Kt0nc(9CnGiIegAfFt2urRMjSp/!$NSu^'`c)M\"p!cbli/U<c2[eC#QXi'p\\t^'(]Y9N#lsl&"
    "j8T_ll2U&Kqu8GPdf0FMir:J..feQ.`;`%%i;X5d!W_QdnG`dpfDkUFec5@C9*!KA*rr)9FoJ3;YlBpeW;fit%KO*?e,QcSbPsBu"
    "h#H(-cN(KV2ZTlXC&jCrOoQ[,.0'DM-3,UtG5tqK]`+8sMuUHh+TO1r+TIB#)$%SScN#s*(]Z#cfDkjMk5S]e+oj.nbl7\\DDZ?+)"
    "OoWQ&li-YYn,E4aOT0_.QiArDjo68!DuUOPY5e4rb5^o0o)A^jcMqqb&-1klcMn7PfDi/Wao@A#2ZUVmEW@Wkn,L!\"f)IN+joANa"
    "l2MLu+92cMMZ<MPao2SHp&F.RU&Ukfnc&Ui2#q1f!W[3>>6#'3XT(HaU]5iEg]+VZg&MBYs8F,@I/aZVli.Iq[/UpBlMmX[\"9>Y+"
    "oDYNb.fbh6_#I(..KD:*%KJ'\\^AlX]GlMIX#QS!-,60Fu#ll\"H<<.sX63$!FMuV9+s8P\"Xbl;#MJH$bmh>cd?CB3c%.feN-+TMZG"
    "/HCP*0EAZ`*<<&<1B8QuIfH8EIfCkt@/gf=)uqSk$ioJj?N:Q8li+[!.f_[2L&cJu%KM+\\#6<ugmf+('kl7R\\c2XR=])N':U]5oG"
    "GQ9DtaT(]/o`),q3WBTieG]gU-NK8.>Q<daa8\\F*'`]<UFTBYb+98MC/cbVFSH)^jj8UY1g]%ib%07XQs8Vrqr;Rl>df<&AT`E^E"
    "ci<tDo)JIac2NS$hZ#5.D?'5-=8u.u&calkirAWL)?<e;HN.4PnGk]P'*6>W(&i^_,lpI8D?,@j56/k+ErSH*=9-hMd/QN6#QD+0"
    "<<2Lf<rr3u%KN[3G6\"<:AH7YhPlFGVbl2JZA,fR1m/[t&I/Pi$Yl;'22ukW3!W^[K*<>m7h>csD561EW*rlfO+op-m*rnG(l2Lne"
    ",61C;a8\\:&o`+sk\"TT)6o)Aakqu6j#r;YRPqu?Kl-31d[\"p!T]pAaIY,65X]p&F1S('#W\\&-1Vfkl1qho)J[g_Z(DPkl2_)\"p!of"
    "ir9Gf(]Z/go)J@^*WR#W,QJ,NfDbmPnc'@)0*'N%-iil=kPl+od/QE4oDeC]f`1\"3eGnM-l2U&K*WQNI?2tlD%KI[Q:]U.f!rs5>"
    "huDU6qYqc?!<<3%pAb0ms8NK-i;_a8\\c;:$kl9B:\"p\"Dtq#:Nu)?B1)oDdeL)up*Anc/(X)?An!'EBuj#lrf],67ZA'*&OCq>^$c"
    "*<6*?$ih%CgA_<V&c`:>+TMQD&cg\\d!<<0$#lq^>!<=#<$NR[9nc&pr'`dP!m/R+cl2M7o^]39mrVu<c'EBZa)ZUTQ,lmfA$NTGk"
    "o`+(R'`e+1$NM%En,M\\Qq#Bg_\"9A)op&>-pg],IslMocAs8P4^:B4#fVuOj=-33]<li5?3AcFjl/cbqO%KP5_oDe+U^]0W\"\\Gt=`"
    "Jc>rTj8YhQ!!)3^MZ9aX;#cd[4oih,_>cRsHN2Fn\"9?@>WrEJ-5QE23#lmm(U]8pF8-$1\"iVp=d1&iEtec.N-ErjD_$NMCO2ZO`r"
    "\"T\\&l1B:VZV>pGmEr_O,/-%'up&DN$_Z,,c&HEOGrVt+A-NK&(1&oT\"U&Xrgo)DDabPqqM!!#%Z<WBH,U]594eGfOL1]W.-N;r2C"
    "rVnYR]`5D>+TT\"OkPscG_uEa;kPphJiW&iU$ih4H?N:*,RK1;+g&N8r=o]$4)ZTj</c[^-i;`!?\"9>k0_>aK8nGchq/ca<\"XoCch"
    ".fb\\3*rtO)h>RQX:B1t,A,q,Z5QJq+I/nWp1'#W\"B`P+3q#BFTjT#/Ync._Nli/\"+1]YYt3WSRI0`\\`aJH&jRAcKOFT)^,:PQ4&N"
    "\\H\";_NWJJGVZ65eYQ%]),QJJX'ED)4QN/K8^]2%Jl2TW?\"98T*,61pJVuK3dl2SKt%00E.(B5?SOoRcJ>6+<r+oj(moD]s63<2SL"
    "*WYg3eGl6Bnc-H*hu>D2o)JUep&CT_#lrZY\\c5J++TShJ)?\?3+,ljG8RK*Tn[/UsBAH*,>O8nVI@fJ%\\]Do8<&HIOcBE6Q_hZ)I5"
    "!!3i7&HGl4\"om9UpA`G<c2X\"-B`NV_\"TVC!f`/)R?N6Ss(]`1f-3,n&&-+ZjiVu(A(]YQUN;mVl56/4no)JIaZMu$Iir>)>Zi=M8"
    "-33W:n,Hnt!!%!<4o`M$^An03'`^#iQiIEm?N@J6f`/Va63+UrF8qL)&cf?@I0%@eG5l\"O`W,<()#r=iEW>q9C&d]&Q2tY!WW1<D"
    "E;uj:IfSm:>l^f&lMa]_.KNcSa8gYhr;J&Di;R]rK)brQSH%dOX8`D)4TN\"m3WS.=+TL[)U];qGYPh;uA,o!tn,<XoRK.=-;ZRs>"
    "[f9e9!!!0&'EHec3<0iq!W_Kbjo6A%jo5>]'*.h-!W_cj*WZ$9)upBIk5PM`kPsZD&c`RFkl2q/\"TT8;$31nCg]&&i#QXo)qu7c="
    "#6=]%!s%K`$NL>1s8P\"X&HM\\-i;Wo[g&L@;9E=ed,ll$d#6=f(fDk[H1'$Y?%KPVj)ZU6GgAggF2uqY3qu=Y8pAY*mo)I2=qu6g\""
    "!!\"ML)Z][5eGfdS&-*gQkl9uK!WWN,!s%Na9E6\"3\"TTD?\"p!N[mf+.)p]'se\"T[]brr;<a*<7eon,N4`,lkj_k5Q7u2?3gZpAb!h"
    "c2Yueb5VVFo`+@Z!!!o;)$&dudf5.(*!#X2f)YXHC&tgD%0-e9XSt]hqZ$'bg],\"fo`4CZeH\"S.R/b&'nc'7%M#TR;&--YK3WRe3"
    ";ZKGjcMnUZMuRJj/c\\`Kjo<0s)ur)$'EIb)CB\">6kPrC!kPlM%Y5iVD>5sBXWrEA*7fY.APlSZ#?3(!)'*-#O1&scD@K;Ym8H<3\""
    "%KO9DmJd^tLB6-/qu7')#loPVfDh0;\\H$:CT)]6!<rc_00ECVBZ2]mc3rlbj0`U5663%#d?iM5J\\c<!9i;X>gfDhQE*WVr7g&Ec+"
    "M?%VqgAf1n_uK*'>lhqE'**pj2ul)A'E74q.0)F0\\c3rUc2UZADu[0D-i^RRXoJ1r.KE*Aqu:R7B`Q`a+ooU^ErZ@DJcAsT8-&Pe"
    "8-$[0/c[s53rg6$70)u[RfC&#s8Pmqg]*H:oD\\.Wrr;Kf*<6NJ7K=8*0*(/8fDk@?])N*;eGh'\"\\cD4!CB,a_f_u$SPlF>U56)c*"
    "i;Yh<MZ@;gO8gR-@K2)_HN-\\>Zi?g$*<;l8,ll6j)?BO3QN&<4`;l\\5.fcpU'*(]+70%K2SH/<_)?AdscMoEq%KM(\\Q2mc^#QWKV"
    "oDcf0fDf.V3rgE(p&?08_uE+)'*),7jT)so&HN\"7#6ETZ)ug3EFoR[+li5]=kPr[(]E!6W2ZW1DHN;7hRK\"Q5/c\\*9Q2U:QP5ekh"
    "h#F&I7K3Ag#lmQteGe>)h>a8N3WLf5AH7tpV#SjBM#\\n'(]_,HoD`V+mJ[b!*WWSIYQ'[a=o_k.%06t<.0'YSiVrrZ9`aV\\2#f60"
    "g&DN^RK1&%i;_I0A,n%Y.faAbN;mPj\\cB;@9E<lJU&X3R<rX*=ErU(XQ2`Q<0E<<tZMt(-=9!jOQMuC6g&H$mRfG>H;?3g!$iaE1"
    "])YJ(5QJIt&c_h/7K88F>6*a`HiH_<YlA;7631Nq1]U2K5QI5Q@KHB+)?1'EZi1sF]`<-S>60ug;?6Ij;udX4(B=sG<r`m5KE5Wa"
    "aoH&RZ2i_\\`;ck;]Do5<k5Y5V^]5PZ@/rXpOoR'6L]Je%3<0cpZi1gCs8NT0Qi9t`U]2)0g]&Jt%0(SP4TJ%QFT8!6[K\"hWl2V@r"
    "c2X\".li/F7?3&g\\M#[YYeH\"t:;#k&)f`26W>64a&oD_>]+935Y&caQbn,N.^$inNO!<DrqZ2Xh)j8\\iQnGam:kPlJ$p\\t[&_uCVT"
    "\"T[*Q*!#d6li6#Fi;Wo[$igD1j8T5^m/Q&E!!)]l%KJHgiVs&]dJs1F$39Ak(BDn`lMp_\\aoDD@%05Ym_uK3*!WWl6\"99eL*WY4\""
    "nc.&;df3_T5lf./AH7ekcN!D6,66m+D#Q[!JcPQFnc/\"V7f]=a^&U%k^&FE!+opO#`r8X370(.'AcU6Y@fRSNirAoUp&A1q0E;7V"
    "QN'5MbQ!@u:]Qj^3rkQF.0-(AiW&HKIfDk;m/OBk@/b]VJ,_b5L]0L<%KOQM]Dp@Z\"TYM%;ZEWp@fO+@huJ0)q>[MqZi;TW,lmH7"
    "DZJMl&HK*:N<&>F?2mq*56$WB9E4#OPQ*TA*<7hpmf!e!70!btq>X7krVdN3U]:&f#QSE8D?%<Lb5ZAZC&f@U.KEcTk5K].$NZUo"
    "`;_n!5Q@barV[o?#QXVuir74&f`0\\+RfJTO(]RtEdf8D-Nr\\/=df?3DT)Y;[$33Ts-30nC*<9@FEW8E,63(WtXT4agmJiIOC]L1/"
    "#6.3pYQ)K?.fa)[&HLA]B)hQ()ZZ<+_>l[uG5s;s/c^M'&HF3ZPQ*Q@$idC1c2RtJPQ:IXZN,p`V>kH6KE#fgGQ<s-ErQ+?MuO=g"
    "MuN5GrVq0D`;g2D%04lW(BEb#h>_Ttli-PVAHCTd-32QqNW?6^`;^YT*!$cSOT$'tkl4og49-r5@fXjTWW+7ET`<F>pAYO$T`Ja*"
    "DuX#Aqu?To/,p[j@/hJP2?;S5R/m'_JH)\\MR/`!BYlCd()ZUELmJj]r#QQ.NoD]R+jT\"WId/QT9&HDq6494+8&-+3\\lMpna#6=Mu"
    "rr;foec-lppAYm.3<0Hf)?An!#QPA8!!(mU0`VR]kPsoKb5XC#qu79/\"T[Zaf)PaLp\\ulHnc&go%fct;'`\\:8!<<T0!rsJE'*&dJ"
    "$32%G%KIFJq#;-1-NF;Mli6/J0*!I%*WXgl3<8:C%0.=IdJj^Wrr;orpAYd+qu7-+f)Ok3'`\\C;r;Qs$p]('h!W_]h$igV7!<<l8"
    "rr3N0)ZTm=&-*OIpAb$i%KKN0&-)q8'EIM\"'*&(63WSjQci4+J_uJZpbQ$2o+92`K1&r*j#QX&fn,EmuqZ$9h\"T[K\\fDcTdg&M*P"
    "j8TVi$31;2ir:Y3$312/l2Ltg*<6QL.fcmT)?:6Ikl3RA*<6iTqu?-bp&F=W'*/\"2BE/29f)IK*l2LqfoD]:#('+@6$NTMmci3tF"
    "j8U%u&HECC\"98r4irA3A%flY0.ffDF(BDSWfDbgNqZ#[Wo`#:!q>Us*2?;;-p&?uOs8N`4!<D`kqu8DO#QQd`f`*8u)?@>JmJed="
    "j8V@E#QX,h\"TT29)#ti\\kPkS`/H?4[/-$.[)ZU0E(]Y?Pd/Vl#)ZTm=li5c?$3:)*'*.+n])V!onGi(Zs8Vurg]*B9g&Gsj$idR5"
    "MuOFjli5lBnGcAdaT\"L)mf.)'!W]>'E;p7F4odG?ir@(\"#lnK8ec4+tYl?-PRfEKhg]*oGI/oN2#lm3jdJr;-*<7Yk)?=p[0E?k."
    ":&n>r&HIdiV#SmCm/YQ6fDnqPGlO!-!s#8!MZEYSjo8'Uo`$3:oD]0u+TEM`;?6Om7K<u\"\"op=VL]>^#d/V\\sf)If3kl6>9YQ,F="
    "blGNYec-Ng&ce[*=oSI%nGflq#lri_O8jA&LAnOZqu=e<l2S3l$NSZUgAm'19`S/moDb3X./sYSd/MJnGlPV[mJcn\\'*+a+kl8m,"
    "bl7kImJe\"&0E<d,(BFa@0E98r[JqlZEWC\"W>lYB8s8Snp;?4!%9`KhH0*\"?>-3-mC3WN.[=TDt4ao2kP@fF(@T`;n/hYt.eXT1Nb"
    "$32%GC]IK93<6nq!WWo7R/\\9.*!!PLTDue.)uqDfU]3ga.0/*%\\c8Q,6NCg#%0-S4D#cEn$NMIQ5QE#/D>tRUdJr#%6ib4+D#Y(I"
    "Z2`nb(]_k]2#s`XQiFr&*WSq8`W,f7%02t\"s8PssOoIfL!W]q6c2R,1])O/Y(]Zi%o`*hK#QRp+'`\\O?63(KoCB#IX;ZKVo('*@o"
    "gA_W_gA`Q$1B;.iP5c3r!<<o93WMMH;#l7IK`;2V$31e@'*&79[/XkBec/PJ63&tFirPeQSc03$2#r()#QOi*nGh2A6NFRq5QAt-"
    "\"TY(mHN,#dLB'gDU&eR&!!(FH1BD\"crVntZb5Y<<2#pq_g]-.1E<,h8l2Ue_U&R+QpA\\=s\\,aAF`rCPhrVuEf/H?C`/-$mp)?:$C"
    "rVmr>n,ELj*<>d4:B9_\\3WKZj-NO)ElMo`@\"oo)4gA`2ojo=oO.0(gtg&E/p.KJl9irAKI+92BAXoJ1rs8Nr:li6e\\0`^)1m/R+c"
    "&-+9^\"oo&3*rl]Lrr:(>oDe(T,6//Qqu6]tqu?Hk,60_(+op!i%fd7C*WQNI'EJ\"0mf,$B\"ooeHkl2P$&c`FBd/Pa!*<>g5q>^-f"
    "/cZXeh#@lb%05\\n\"TSo1jo=6<!W`/u'`]N[$io)_3<1u<)#t3J%0-b9;?6\"^jo6\"p,6.`E_uKT5%fl/\"g&D*R1B8m)nGiLfp]!tg"
    "56(rhoD^!7)urJ/)?:KPn,F@-2uj3a,QJ>T'`e13#lk83'EA@<rVm6*!WW<&!<D6]+TNG]rr4tY$ip8+.feQ.n,M\\QnGheR.KKDH"
    "*rlBC+TO1rp\\t[&jT!:#/H>tT*WQQJr;R!%$NLA2q#:Nuh>[`\\)?:o\\'`^>rq>]+I=ochIh#1a`f)I)tT`6,70*$S'XoH9<>l`sb"
    "rVm0(s8T8%=oVk0\\H(=_j8``k,67Q>gAa&2Q2mBR]`/oMf)H<^MuQ<J8-\"VKdf9=H/-+<%3WRD(W;o?eZN&n`,ll9k:B*QZi;bV5"
    "\\,[HJ/,q!thZ)F3ZN/\\Y0`YM['`_M=?iTQoV>l_ZnGq;CXT'.<p]!qe-NKG3,lh9PU&`@9_uGJkkl3XC=TFTa2ZPZ7mf,u][f6C/"
    "I/Y#`iW$Ig[JuNl)ZTO2%fce6nc-`2bl?#h0`^>8nc*/#)Z]^6OoMZccMuGpe,Q*@:]CCp.KA*$8cTe1jT\"cM4941:MZ4n$,63;p"
    "('$)hlMmOW-id-F`;bbrJH'$Wo)B7$7KB1`Er[NejSph4#QULsV#\\O8p&@2U^]/T[6icQQIfL>d\"TUR`.KJi8)ZZ<,i;];Hmf,?K"
    "(B@tGPlLda$igb:B*#18PlM'i)?:r]HN<U9df1Nl7fZ]m%KPVj\"ooSBgAgO>\"T\\K#1B:PX!<<9'$ihRRi;_I0k5Y>Y&-*=CmJdOo"
    "e,L']#66.Pjo5klp&>@!cMnOXp&F%Os8O)>*!#j8nc.#:&-2_0kPr-n&ca6Y0`W!i\"TU=Y)?BF0pAb-l!s&#oj8TSh#6<?T\"9@!P"
    "h#@ocr;S5H;#`NU)uu3&;#hg@*<9aP\\,SYmd/VeulMko)N;l'A)$$l?56/_'XT7A]\\,Y[mhZ\"5h5l_,hUAiL<nc,ThZ2Z]^FT@j0"
    "-NF\\X(BE=lpAY6q6NBj]1B9?6,QOG:FT7C$AH>@&KE\"[H:B.d&l2FT]eGi\\Pli5Q9j8Wfnnc-K+l2LDS=T.+Vdf60DMZ9XTIfNgT"
    "1'!O<U&R\"M`Vu2'9`QC<BE6E\\lMooG?N8IQ7fGUPAcM)rNWAMJ/cYAAciA=jRK#kZ$NZIkg&Drjo`#6uXT5:\"X8eakh#E*/PlZ[@"
    "6iZ?L2ZU2af`,4W8-$L+/ca2s'`]'Nmf+4+'`^5okPl%m]Dqm1mJdLn#lsJp#lrc\\g]-pG.KBhVn,Fm<,60(k#6=8nq>]a[49.AA"
    ")?:u^&chJ%kPr^)*WS\\1kl2S%'ECc+m/QPS_>jB3mf+[81&rEs6id&_li6&Gi;`KMkPlM%'EI@s$NL2-nc/Ca&c`XH!<<W1%fl\"s"
    "kl:JY*<8\"u#QOr,$iobrp](-j1B@\"G$3:,+&-)\\1l2M(jdJrb:4TID@a8a0ZiVsJiqu>gY&HMS*q#:Bqrr:4B)ZU?J*WY=%1]TW<"
    "s8N6&%fl\"s/-$dmd/Op_$ip;,rVuQj'*.4q$39Ak!<<c5;ZPGL3<7P..0.ou'`Ul-$32OU8H>Re!!#=c#QPtI1B7pcmJl)D9`Xkd"
    "O8fmp?i[J3kPsTC2ZHt]^&JB=('$,jdf2]88H8Yg_Z']<!rup5DZJ/aRK(b9K)`4Xkl55p9)snM2#m+GScChP+TUg-#QW]\\%058b"
    "rr:LJp&D,oK)RM*G5lphGlTGsec.u:!!!T2i;]2F1&sK<!<DTgOoJ#R5l_u,A,s@E\"9?[Gec5(;kl4HYKE+sN:&sncM#Ym&i;XAh"
    "p&?6:ci;Yt'EFR$I/n]qcMp$-ao=m3OT2Tc3WQhm6NI&a9)mfKCB3`$ao=*rrVuHghuE!A-iYn$&-1nnci;YthuD@/4TO^HB`A59"
    "-3-+-Sc>McVZ6&`;?.pA.KCjt6NC0f0E<U',632m,66^&JH+X/k5SWc\"p!idnc.8A4ocr1lMmd^'EI_(0E=NAA,f=)]Di-:SH:SI"
    "Y5kO$\\c<3?W;fZolMoB6aSuqS)#tZW!<CaOh>\\>mqZ$Tq,60M\"$igb;*WS(u%fk5]k5XiKdJk!_!<D]j*<<SK)?Bd:\"9A#mrVmT4"
    "%KHe8qYr\\Y*WZ6?p&Fmg$32(H495*T8H9\"raoD/9oDdPEmJkl>pA`M>pAZrLqu?]r1&qda(B>la1]Rpa*!#R01]SEoP5dfJ8H9+u"
    ".K;[6+op0n^Aji*O9\"5=p]\"Ft;ukJLpAZ!1EW=Je,lg@6qYrJSo)D)X2?:l\"#QREr[K#Lk&-*OI!s%fie,M!\"^Ak86>QF'hir;gT"
    "<<2go-NGFm$36.eh>\\/h*WYj5_>hIRh#H+.kl:V]\"TT;<C]G@S0E6A!2?46fL]8q+[f98+GQ>kdOoXtNjo:SF0E;U`H2ln(63([!"
    "P5oY'mf.n>gAe>U#QQ4P.0';F%fjfQCB2WZg\\uX%-3+;O2?8R4(B@>4V#Wd]B`MZC#ls8j:&iT>)?BC/(&ukbi;Y,(^&Z%MnGg3%"
    "hZ(.d@fT:)HN.j^%f[XNYQ'U^j8TJe4oYfg63&nDi;Y#%70!MlhZ&uChuEZT5lbX!1'%+LhuDL3AcHWJqZ$HmjoEg/%0&?g-igCL"
    "2uq&\"6i[r$gAehcOT<K&o`'+8'*+I$7K4t?$3>>No)>Tf5QC6QTDsWFXT/+rP5k+Qnc-6$h>[l`k5Wd-!rrE'h>[`\\+99Ra/HGME"
    "kl2\\(iW%j9m/IIo&che.*!#g7qu>s]qu6j#p&>'n!WW3#k5XWEiVru[+9:X*qYpm&g]&;prr2ru*rlTIi;YD070)u[o`+mipAagc"
    "p&DH\"rVu0_4TG`fi;XPmjo6D&+938Z('\"I;j8V1@#lkY>(]XpDq#4@piW%j9/cZah6ND6/lMp/LdJjLQl2Lqg])V3u!<=8C2?5?0"
    "@fInX^]3Eqk5UVEkPkYbj8]/Z#ls2im/Qh[>6)D;rr:pV1]S^\"pA[P]&cd\"QA,cW2&-2M*CB+J;>lYN<\\Gu4$L&Vqh_uIgXQiR!_"
    "XoB%7k5R+8e,OUliVt)%&HDh3r;Qs$-3,=lL&_S]/c]>[GlS0Orr51_%0-h;^]2%J1]SBnir;FIrVtCIjo5kl(B@eAr;W8d.KC4a"
    ")$&:grr6m:)$&k\"&ch\"m;ugA-#QOl*NW(1'9EFbbh#B#-\"TTnMV>j3h-NL.G#lm<m&-)_2QN5A4NW7o9$31S:$31&+iVs>e<<*d7"
    "$im.)mf,o[h#G%f\"oonK5l_#ffDkXGdf0gXcN!82'EB9V!WXYJ.KKMK!W]\"r:]U4h_#G\\\\@/tWSlMhb&aT+[.)Z]\"\"L&W(lRfE]o"
    "\"p\"2nqZ#%E$NL/,e,L3amf0lu%06/&n,FU4j8[4#qZ\"J5ao;MEqu?Wp*WYg3g]',2k5YAZ)$'@0j8T8_p&>C\"q#:<om/I.f,67*1"
    "#QQ\"J/-*$V)?B%%qYqK7m/I+e*WY[/q#C6k$39Vro)CBD%KPGeq>]CQ'EIP#*!#d670*/`6icBL,QQ!es8OJIl2ROY)ZIJN&-0QH"
    "^]0#g.KIQihu>5-'E@:rQiH1IV#S40fDsG$bPuM]f)HB`;u`6b$NM^XpA]16B)q;ub5[M&.KIKgfDcZdp\\uE;bQ%88#ll4OT`>,o"
    "T)SroVuUB/Y5kg,p&>p1)$'L4ErQ[Nl2S[$,6765JcN1X'*(N&=9#E&QiJuDcMp<4o`*PCC]Hm')umGJZi;l_l2LkdoD]4!1&t;S"
    "2uq\\4F8oVIdf:![`rG#t$3:#('EHqf0*'/pFoO&oao@\\,a8aln])W?AG5j)n.f[6_2?5`;nc'[2p\\r)1p\\tX$@K6!!nGg'!Sc;jn"
    "UAsBUjo9&q^]2LWqZ#XViW\"f9=9-DA63,L70*'r1^&KngQ2fM:i;[-a\"TT#4H2[jEhZ(4fX8g9?J,bo;=TGu3+TShJnc*2#f`57W"
    "/HFN)mf,'C>lUu,GQBN!h#Qa?@/h&D5Q>9p-NUp\\h#G@nci5?mG6#JYblHo+NW?3]huCn\"UArgE@fZN._uHG1(][>2ir:e7+ojS&"
    ")#r@kJH$Gd-323gnboZl_>P&J)?:r]2ui[PIK03F@0\"=I3WPoS*rlrRnc*e7g]+2O=TH&63WKWil2Mb(,QQa&d/FCQhu5)*hZ&6/"
    "huETR*rmJa?2pc$FoQae>Q5'1!!!6(#608SD?.$D#68]C-33<1_#N[!JH#ZN!s#;\"o`)N&,l\\2O,60Fu#QP,1Q2_ErA,pEG,6/>V"
    "qu8h[c2VV\\;#h\")^]1nF-NFq_s8Vin@fLEJpAZrLL&cAs(BDh^JH4p6%KHb7qYre\\FoMXHQiIj$T)SupL&[YB3<3\"Y:B7Ep/-$4]"
    "!!\"bRC&gO\"]`;%4;u^h;qZ#aXBE4q0+95^J5QFCV'*-_cc2XjE0`\\N[RfE*]\"98]-1]S3i_uC/Gg]&u.m/P9/-32-e,QAV\\rVm'%"
    "RK1&$5lUlcOT/\\fao=:\"ir@m8_#J$I>Q;A:P5d]G.K<QNDZC:J\"TTbI-NNN5p]'CTLAq8S=9+B]q#;cC1B?J8OoQX*=odUa5QKL;"
    "A,hts]DqO'OT5\"R!rrl4E<,q:!!\"bRK`FC=U]7CqlMmg_\\,T8)T`-JCU]90M%KZ)!?iS1HW;eRO('!t,$NQXqq>Ug&l2MS#$NT,b"
    "+ohlKoDe(T(B>?R4959YrVuEfr;ZKj/cb&6#QP,1pA_Q#/HGSG!s%un%05,^h>dHRp]'gar;ZBgnc&gojo5Yf*!#=)l2LqfqYpg$"
    "-33uD.0(Ol\"op+Q('*Ir!!)Tih>[ucm/K9MnGg<(qu7-+o`'LD\"olC>9)nYbQiI0fPQ1X_9)u-n>l[h'_Z-e>4o\\@]:]WBQK)eLC"
    "IfDh<0`gS>q#@i'_Z2.c:B:4j2ukQ1li.k&[JcZqFT<$Smf.D/`W&4'HiV4f9)pdLCB$X#&H;_.1]UYYMudMj[f,OlQi>b?3rk`L"
    "^Afbbrr3'#m/In&li.Iq$NLh?o`+gg493t4'*..op\\uQ?iW%O0nc.hQm/P`<!WYCa'EIJ!.KBMMfDiM`e,Se7#lkG8o`+4Vhu<fZ"
    "*WYm5j8])Xmf*asq#A83&-*=Cb5W1V$io5c:&k7o&HMG&\"p\"Dtrr:[O1]ROV%flJ+#QP,1qu>USq>VoEq>]7Mnc/Fb,QRQ<$39l$"
    "<ri-t5QE,2&c`^Jp]'1O#QW!Hl2U8Qo)B.!XoCNaf)I0!'*&gKm/J70%KHV3\"T[cdiVs>e!WWW/,QIrIkPtAX-NNl?s8V9^$NTr$"
    "s8V0[$31J7dJr/)0*!'o*rmhldf6iW\"9:sm'EJ%1huE$B6NG[:qu>IO$3150(]XU;qYrPUf)H?_'*&:<n,G?I#QX8lhu=_t\"on])"
    "('#Z]9E5P&\"TSc-hu?@MkPkYbrVm3)'*.4qa8[Xi!rrB&\"9A#m+TMQD_>iEm'EBohpAZWCo`+7W%0-P3('*Y\"70&MOZN$0h#QSH:"
    "fDf(U$36Io&c]3;!<=VM5ld_\\<r[1?\"p\"W%pAYa*)uuK/*rm#UP5e>X:B0ncR/aJl*WQiR]DjSc63#jBl2TT>GlV1Oe,R)\\2uo!="
    "g]+ha\"TYh,ScJ!Sf`.H@Y5^!Pr;YFLb5_J@]DoYGmJd4fq#A&-RfB2`>l^Z#+oaG#)?;;gQ2_<o.0/Z5n,Egti;ZdV/H>tTec3Yh"
    "\"oqp.0E=QBo)F7@C]O818cGdjWW*/&>lYuHErQ:C!s%`gXT.nlci:EQbPsR&(]`Rql2Q\\BZ2`>S`rQ&;#QVpFlMhb&[K,XnnGi%Y"
    "!!*#u&-/7#h>dKSp&@hg$31nC_>hUV<<*g8\\c5V/#lnE670'aqdJpo[E<%HgUB%k)-ig4H'EE\"Nf)PCB7/uiXqYqW;S,WZmU]C5j"
    "0)ughUAt&hnGa7(_#II9j8Xf4d/QT9[fDfr\"TZsM2#uh>fDsn1XT&;$('%85kPt>W#lr?PJH,cP>6*@V\\c3lS.KI6`ZN$Ttn,F:+"
    "q>\\D5=9(J`=T9TGF9\"9#N;loY.KC:coDeC]g&Ec,,QA/P0*!C#$im1*49/7Zp&FL\\(]_e[df2c:%05kss8Q='m/O<jn,F@-[f>\"["
    "ScB?&d/_&`8,pj6X8`5$lMpGTIK)k>5QJ%grVuTk56'jHrr:^PT`6M?oD^?Ae,L`pdJkBjC&fgcC]OM8G5n'3-icF2lMlG8li2Y<"
    ",6-R\"q#;W?T`:V`U&U#Mrr9V1T)X]KYl?KZqu>gZ+onSA5QFga,lgL:iW7m82ZT9G5lVJta8aZh^]/`_r;Qp#=8scO^],tf2uq#!"
    "VZ4d=+TQZaR/bP54o`D\",lmZ=4TD;Yjo/WfU]5lFoD`e1+TPFBJH'Qf@fK(#6N;oB)?<D0)uul:jSqOGj8Z^jNrQEbq>XY!&--VJ"
    "`rL/\\d/O=OWrP$Y^&g=q#QJuH2#tbuec3Gb'EJgHm/QGPg&Drjkl1he('*(g#QPA8)?B:,`;e]o$ii<giW%L/mf2qZ;ZI:-&HLA]"
    "\"TS]+jo6P*r;YRP'EIFup\\uK=%KK$\"nc.AD$NLP7n,ELjj8TGd-ih6dli6JS'EB?X\"p!*Oqu7W9'EI4o\"p\"5o*rm8\\`;^JN,llp("
    "q#AhC#ls`\"2uipYg]%ic0`^\\B(]Z5iqYq?3[Jq9J)?:$C,ll[!'*-_c/H?4[+op$je,Sq;h#Al))ZUZSq>]g]\"T[cd#65&1oD^-;"
    "m/I+e*!\"jq)up6E)uq5aoDe[e_>b>P#QWudmJe4-!<<9'63-f\\\"p\"AskPs$2rVmi;p&E&4hZ(k#`W'TO=T@dg$35MT<W?t:1]XKS"
    "g]'qI&-.=^;?0AjZiB@k=o^niec1d4h>^d\\4931sgAa,4n,HJi;ujl:_uCk[!s%?\\X8a1?p&Fjfa8b0![/]@id/Rk\\;ZKPmT`EdG"
    "lMpPWD?/VpnGh2AdJs.E-ia5Is8R]Nkl1\\a1B?nDX8j7@kPrI\"IK0BKq#:Er&--&;3rl>]kPn0T[/X\\;&HKKDqu9.doD]O**WPp7"
    "kl0`Eq#BIUJcDABp&>$m-NF5Knc's:!!)Kf\\c5\"s*rpfk#68`DrVqNM(B>objSugkY5eD!ScB<%h>b4hrr;3^3WQ_j)$&atao=p3"
    "&cgM_#QWi`eGoRK!WWK+%KIaS:]Qd\\M>q)di;Wr\\GQ5hc.00>H/cbJB\\c3iRfD\\DC-ii`9]DlRFK`D,Rq>UQt!<A&XlMl,0lMiI:"
    "$NS<K[K!l>r;RK3%KJfq-iif;c2ZW\"e,Q'?df0CLn,N7air:J.%fd+?%0.UQ#65&1#lkeB)$'[9kPl7s'*'Ta+TN8X!!)9`s8V?`"
    "h#A,ik5Y5V0E<C!+932X,lm*-p&?`H*rlfO!rrK).KIQiaT'!S+oqK>(BF..q>V93!rru7nGaX3f`)Wc$31qD$NTl\"&HMV+$ip/("
    ")upfUiW#bTmJfTT/c`]e-3\"tc'*/(4gAi`(,QM!I!rrT,'EB3SF8tM)q#CU!\"9;p4K)fQbEWGq8&-1Yg[f.BK\"TV@!RK\"9,OT4kN"
    "+TO4sRfK_o,lm-.<<+*@k5R1:dJj7J`rG6%Hi`7,9**9:rW!f9nc,Tg-ifM3OoP1UT)\\Zf*ri#9Yl9meqYo1J&-*%;jT*'rqYq3."
    "#lk;3nGcYjbl:N?c2gfC<rSKeVuTctOoY%PYQ'O\\:Anc(/-)dPpAaFWmf*Xp&chG$g]29m1&tS[7KC4';#jGm-NHU9*rqN*@fkop"
    "9)oe._Z1>Mc2J7SiW$[mmf,TR)$&Up/-#kS4ojF=o`#I&])N9@o)IqR+op3o\"TZI?n,Lu=g]-F9ec-3]pAYj-!<<E++opm-l2Ltg"
    "rVt\">a8a$V\"99SF'*&\"4$io\\pkl:AV)?:u^nG`^nk5QM'pAY6q\"op7UnG`^n#64c)mf*FjqZ$-d/-$7^-icF2r;S8Ig],h()?Bd:"
    "*<6'>\\,R6E)?9m?$37a=-NN`;&HL2X'`cb`li0*Jbl@_C.KC(]<ra*<pAY9r*WQTK(]XmCqu>m[mf*gu1]S0hn,FC.\"9?gKqYqoC"
    "!WXkRYQ*M[mJlGNrVmT4&chG$%KHS2i;Y2*'EIY&e,LBfo`*YF1B@(I?i\\+F)Z[JLZi;<Op&><u8,uBbjo6;#1]Wd@\"p!ofIfCGh"
    "o)HN++TV?<XoAP*$38l]+o`Yc$31kB*<9pV^&J69^Am[%C]HX\"PQ,h+NrQfnGQ7%0#QWKV>l]QYiW(D-/c[F&[K$4*c2V;S`;h1a"
    "s8Nc5RK(n==TGl0\"9?XFNrV->`W*UN>l[Ouc2XF9\"TYJ#B`Q'N_#O<3M?!2I9*\"nj4TJL_$NTeu\"p!le$3:&)?iWOohZ\"o&5616R"
    "dJrG1d/P0f<re9]]`1_+8H>%U<r^8@0*\"B?PlUCT]`6jgLB,0jRK$Ika8b0!;#g[u$31>3lMj?S!<<W1s8Nu;p]!/P)$&On#lsDn"
    "f)G^M#lk>5qYqoCs8U1?rr3?+3<0Zlir:/%%06/&f)H!UiW&fTk5X-7%055a2$!:K*<6-@q>UQtdf1p\"qu6g\"'`]rg2ZO9eir:q;"
    ")Z]@,'EHP\\8cU+:ci<b>pAY-n$31P9'EBZa,le/M.f]eSo`\"pl!!)`m$31>3.KK8DkPm18)?Aq\".f^=b!!)6_\"98N('`cV\\\"T\\2p"
    "*ru<?%KHq<oD\\pn.ffPJ1]S!cq>V933WL&us8O>E%068)%fddRdf2Q4p&>0qb5_A=n,L!!*rsmlq#:^%%fjlS#lo\\ZYQ\"b+&cg&R"
    "%0.LN)urD-s8MKe-3,_\"'ED/6g]-I:.002D@K?*$)ZYKi#65eFhu@Tp)uos=q>Y%,!<=GHp]'gbf`1UD'*'`ehZ).,8,rYj,lhrb"
    "c2TX$/H@s7-NNrA&calkir;OL_#O30df($_jSoA`%KP8`MZ9^VHN8$coD^'9oDdA@n,HAf@fQN0('#6Qqu6]t*<<qU>6$8U)Z\\t!"
    "63,pCo)JXfYlD96jo=iMmf$u%`W,o:,62T]1&s*1'EAI?m/JU:5QLc_`W*IJaT'TdEW?(>g](mcFoOc.TDpkNKE!%o'*,rMe,R\\m"
    "'EGZCYQ*8TFoXu3K`@hJ%KQ;(nc*D*nc&amAH9%9m/J:1p]$3P&HFWfVZ6u&+9:R(#QXc%*rmnnnc(rV?2r1M_uKE0IK7Xm!!#dp"
    "nc&prnc+sV.KJ?*7K>jW+9:=!7fZTjaoC;uOoRHARfB5a=8sBC63+%cdJpiYp]'X\\r;Ro?('*@o*<>[1eGg0^%06;*.fdus0E>5U"
    "q#AJ9,67cD!WW`2n,NCe7f_!;gA_<V-iil=nGg]3h#H[>*<6uXs8URJ)upQNqZ$*cbQ$`)k5Y8Wr;R-)o`#O(%06;**<>'u0*!-q"
    ".f]bRo`+gg)Z]O1*!\".]oD]'r3<4L.L]7JWU]93Nf)PXI#6=JtK)a6u/caN'#66R\\\\c4;_iW%C,mf,?K/c`ii4oc8sfDcci.0'PP"
    "q#:?p\\Gn,\\c2VY]_uCDNn,NFf!<DNeSc9f449-f1'EA+5RK)+C.fe6%6ib[8]`7X(ScC&:kl1AW&-*UK%fc_4rVs_6HiP&bA,mkT"
    "ir?Uinc.YLQiNi\\f)M$8p&Ak.8cU=@.fdoq&-1km,QK4mf)H<^6NI,d!<DNeZN&h^8cZ^-YQ2T@jo>/Vp&F^b$NLV9%fdCGV>n@3"
    "%fm1@(B6f'kPsrLM#VVu$39,d!!(II4TH#njT\"NFjo5Yf#lkeB%fd=E,leY[nc'R/k5YJ]ec-Kerr:UMfDjJ&fDbmP$31M8q#;rH"
    "o`$*8!<Duro`#s40*)%P&HE@B!s&2t%KP5_s8NT0\"9:=[mJl)DnGbNLpAajdh#H10'`\\^D('#!J)$%k[*!\"Rimf3+_#QWZ[,QIlG"
    "li5c?r;Z'^o)C<Bo`$ND+TMNC!!(sWk5P\\eao;VHfDcci+TVH?$39Ysp&Fph-ic((k5XuO+oqH=$398h^Af#Mh#HdAfDd?$*rs[f"
    "!rs_LfDje/kPkP_/H?+X-ihm!rr9V1nc&^lp]'mc/cao2%fd4B\"9?C?jT!d1h>d9MK)edLp&FO]^Afke!<?1$kPslJ,6+56'``O["
    "kl3dGrr3i9gA_3SS,aW2(]YBQq>Um(jSsH(rr;ipoDcQ)Sc@aMmJgJlo`#^-5QD`'/H@g3)usRNmf/%AnGi7__Z8Ej\\GsSK=9#]."
    "N;reTlMidC]`'D]b5`C[df8/'o)IbM.KK8DM>tZsUAmLZ!s$[IUAns-kPnH\\lMhe'EWGb3o)F[K49-2up&@tkOT,Rdh>d*H)?A[p"
    "M?(?iiW%I.R/l:J&chn1qu7!'%KOrWp]%f(bPqkK_>j?2g&M$N\"TZ\"3M>n[u'*..oZ2Z'LHN2t(li4Wt)?BF0l2N14]`5SCj8Xu:"
    "`rA=)jo>A\\mJpbs9E=hen,MeT?iYWTB`PsK\"on`*s8QC)dJl'(f)OG'%KP8`=oQ\\G2$!\"ClMnBo(]Y6M.KK2B.fe]2j8\\TJ#6;X@"
    ",QKq,70!Vof`-<u3rj:$B)p9X`rB'>M#Uuc^]2a^(B=O;P5iH\".fc+>W;j(%%KHJ.q#AhC`rM(uC]FG8e,QlW0`]o,#QVO;dfB4D"
    "q#>L;H2im(GQ9i+2#u\\:i;P2+0EB](8H2Hb:&lgF/H?LcCB2rc^Am'inc,Wio`+Ua8H>@_0*#\\c@K8@fC&lfaL&Y<Vf`*/rd/P'c"
    "p]!GXVZ5QR;?0VqhZ(1eP5nP^e,R_nN;qW3dJog=`;^GMT`?MAk5YAZaSuYKqu<;gS,`He2?;&&m/I(d#lqR:*ru3<!<@<D\"98K'"
    "4TP6V&cbl1j8\\*<s8RuVJ,g/]p&?!3&HIml+TUg-qYqlBI/al\\s8Vfm)#t0Ih#Ha@70#jYSc>)X*<<DFNW26Drr3K/7KCm:Rf=l<"
    "^&M^Fqu9Uq+opm,q#D01m/JC4!W_<]_#JoboD^9?<rWj6f)NbiZN'Lq+oq36,le>RE<)F-;#mKoRfBGh56%thqZ(L6lMorFHN4'H"
    "o)B't\"p!cb_>^/-3rf-X\"98Q)o)J1Y\"9?XF+93Pb)Z]I/(]a\"(k5Pkj\"op:V%fl%tqu?9f+TMlM'EAXDn,GrZ\"T\\8rjSoYhr;Ri="
    "-33Q8qu79//c[m3(BEb#p&EtM#lsPrrVm3)2us!Y\"9@Wb0`VIZ!rrH(]`7L$o)Bg4!<=#<rVm<,(B?5k+99(Sci=\"E*<8\"u70*,_"
    ")#u8h[/V`Y2#oB3n,F1(f)O%q%KQG,lMo-/l2SR!&-*jRiVsr!nc/:^+TNVb\"on`*kl3F=mf2MNaoCo2bQ#EY$NTu%$39/e&c`.:"
    "'`e44ec.3$8H8tqnc(fR,lmW<!<CUK&c`sQm/J.-m/R\"`'`a9olMj6P]`1\\,kQ#r0.KIZm(B0BpSGt/@kl3C<_uIdX:&eQ\"ErXVg"
    "JH.P,AcGU-iW%(\"7fP+CT`F6T=9.Uc;#hd>*<.nskl6hGYQ1-m\"T\\,nmJk$%+TP[GMuUNj`;j]R5lU6PMZ?*DNW8SL:]V1/QiJH5"
    "rr57a_>ol\"mJg;h9`G\\*gAh]`q#6Z]WrV)WQiDd?+TO\\+,l\\_^0`fT\"f)PaL,Q@95%00$#T`Cbdci;f\"4or(kU&^S]./s\\Ujo,Vf"
    ";#h1.GQ;sf[/\\/G#66U^Q2c%.0E7C<nc7JGpAP^*`W.jrHi?D5*ra(Xbl9^'2ZQGMeGg9a%KPYk)uqYm,lft+jo=uQ+9:'o#QQ%K"
    "]`7X($383J%fkhn\"oohI$NL2-h#H^?jo=HBoD]X-pAY0oq#:g(\"p\"K!c2[>6&cg_e#QQ1O\"ooD=r;T\"^f`1UD.0'\\T+92NEnc/Fb"
    "fDc9[\"p\"N\"p]'(L-NFh\\#lk83dJr\\8p&>$m#6<fa0ECD<!WW]1,6/qg'`]T]+9;'6#ll\"H-3,\"ci;`'Aqu>jZ'*''RXT('VdJj^W"
    "\"p\"8p-icF2cN!S;irA!;\"9@N_+oqH=!<<i7$igq@$39\\trVm6*jSp%sbPr(Qli/=4$ih\"Bnc'1$s8NK-df8,&UB#oG&ch1rRK%1*"
    "3WS^M8-&A`')r4;<rWU/K)ad/%0/EhKE1lKDu\\SlVuY!?6iS&(>l\\%-nGd#!Er\\<&NrN5^gAfV#>lP`CT)\\ciY5^WboDdqPQiN`Z"
    "gAgpIR/^q%<WL5@bPlDZD?&5f:]N!G`;fl<g]+DViW$Ce3WLW0\"9<6;\\c>2\"FoP#5rr;utr;YINWW:rV,le>RB)kg0VuP!@d/Td="
    "!WZF)2#r\"'_uIIN:]Lq)f)T%TQiAc?.KIrs<<'9(!WXhQU]8O:g]&`&$32LU)uq/^ir;^Q:B0#I])YV+$ikDMQ2_U\"IK)2*2#n?k"
    "!rr<$M#\\e$+TT^c)urM0<r]u8WrMGc'EFL\"fDkaJ*WXjm(B?5kli6,Inc-`20E>bd#QQ1O*!#O/NW6cndK#R4`W(JhA,j+>5QK%."
    "m/R+cf)Oh2p\\ta(9`SK#nc(EG>lVD8;ug;+NW?Ec0EB>t>lGH<?N<Rr;ucmu#QXGq[f9e:i;[Kk'``mdqu4Y9:B6%J.feB)li.7k"
    ")$$]:EW<cR1B;Cp1][\"E3rj*t]`@s0&cd1XK)kHA<<'o:!!&,]fDeSGNr[E(f`0\\*3rn4=fDhcK^&UM#!W[HFa8e$s2?4ZrS,dU1"
    "R/gk\"]`6CZ/-)aNh>\\Gpmf2nY.KI$ZDu`9+63&qFmf$>h%KJHgJ,]KJa8ZSK$34?2U]4R!=9,Z,DZ9tB^&Ra)'EH&NTE\"9X[/V$E"
    "aT!Ufnc/=_^],;S@/n[Tbl?u.,67!.5QIV[+TTXaq#B@Rj8\\6@f`,pk9E4hf'EEpgW;uMhOT6*r%KI\">#QWZ[F9\"`0`;`(&gA`2o"
    "HiG\\uJ,aZkT)V4Xq>ViC`W'rYg]-sH$NRp@IK'<Jl2M\"hIfM5(MuQr\\/HCV,IK)A.<<0K-9`SQ$%KJ-^hZ*-Gkl9oIg])*i9E:I\\"
    "!W]>%iW%j9D?,t%g]%T\\[/]du-N>OqXT*ME2?8j=7KCp;PQ9eEB)cBA@/u)_<rc/!iVth9WW+7EV>n(+OT,:\\HiKE3p&C]bVuIn?"
    "T)`L';?4'(@K0g;7/n#&_Z&3f;uk2CJcB$Vci4+JjSq7@`;`L1c2U`CC]JnbJcNsnaSubN\"p\",l)Zf@+o)J.WT)[dLdJm_V]`6I\\"
    "#6=5m(]Yl_jSuXfh>[f^$39Dlp&>R'q>]\"Fl2N14$32+I\"p\">r#lsf$j8\\cO*<?!:oD\\sogAh'M+oi)Q!s%Qbb5_D>q#<V[+TV<;"
    "#65tK)upWP+TT%P\"98Z,nc&[k%fk/[kPt)Pnc(rVrVmf:\"99\\I\"oo\\E%KIRN#6<Z]A,lc4^]4'.jo77=p](*i1]S9k;?&r_(B>Z["
    "jT!O*_>b2Lh>csDeGoLI,QQj(a8ZeQn,N@d_#O92RfD1C%0-\\7'`]caQi@j%l2UAT#QPeCmJj`sSc?D(`;`(&\\,YCdYl@,l('+:4"
    "<WCGGh>\\5j<rfK)$ihjZa8bK*lMiX?`;dgVaoB$Sjo=fLi;WiYJH.A(iW%I.!s!<@-ib4eoD]'r)?A%^,lk4M-NI9L%fgYNq#:U\""
    "(]ZAmg&DigeGfgTq#Ba]nG`OipA^EXoD`Y-'*.(nmf.V6f)JYK8cYdh-NMcu,lgU=@fH]6)ujROgAgC:)#tHQZN$!dci4g^kl5,l"
    "^Aotgh#H:3D?)!`QN'/L/-((tc2RkGh>\\AnFoW*S2ZQPP%KK!!(')__/HG_Krr48E`;fQ2CB#(MciDo%o`\"pl)uqPif)N#Tl2QqH"
    "c2W:o+oq36'EB0S,lk7N^&VmJIfJ^5mJg_sJcPiNnGhbQ#QWc^%05bphuEEMhZ)g>)?;#_q>Up)li6GR-NNi>h#HgB('#BU,QJGW"
    "c2Yc_%062'o`*>=\"TU[c1][4K2ZW:Gm/PuC*!#!uh#@BT#ls#cm/QDO,66p,\"992;s8N3%%KH_6#64`(#6<EVmJd@jhZ\"c\"aT!Lc"
    "oD]-t.0(1bMZ47gj8Z7]rVuHg0*(eIs8J)Z,leAS,QQKsV>u#E&HJm3lMhOu%KHJ/*!$!<+99Rag]&&i`r@.])ZXaUp]&M=j8TJe"
    "kl1ng_#Ma\\)$$rA-if\\87KE;b7K<Dg#QXc%7K?*^>6$M\\)Z]g9HiG#b\"ono/'EI7p$NQ=h#66^`2uk-&ZMt[?!W].uV>gu)'EE7U"
    "('#T[cN!V<4TOF?4oZ/qj8[L+QN,P9NW4#!r;Qct:B0JVec-Bb0`[\"0%0-k<\\GtRg_#L&--NJ,daT$qn`W'!>qu7B2FoPYFjT&6["
    "b5\\RCKDuYdec,jS9*!NB'EIS$#68E:fDo4X63+4i,l]_%&-.XgSGr]l2#s6K%000(UAs-N%fhId`W$PN(B>?Ri;^%]X8i%scMpoF"
    "?iOC3?2m4jOoP[c`W%Xm%KHM0c2Ylb-NI?N!!!0&^]+uJ:&nDsqu0=jo`8k/]Dpae?2l;Q#lqpDWW0L.)?A@gi;YJ22?;e;#QOl*"
    "lMp\\[nGhVM*<7,\\$31V;)Z]7)i;`cU!s$1;r;Qj!.0/?,('#c`#QXf&&c`dL%KQD+%KQA*2#uY9#66%Mr;Qct&-+op*rlNG&HEaM"
    "[f8)_m/IUs0ECnJgA`&kp]'ganGhkT-ii6+(]Y6M+oi;W0`Zk+lMoH8!!)ip\"TTbI)$$K4VZ6#__>ig#i;_@-/-%:&\"TZ173re4>"
    "gA`5p$39)cmf.2*\"oo/6e,Xdo[K\"YSH2uh%'EIk,r;S)DYl?T]h>b%ckl3:9VuZMjoD]R+6i^?iqu>OQC&do,9)ot4GlR.1cMn\"I"
    "pAa1Q)ZY'^OoSVb%0/6cA,r_2aoB`fh#RBQgAfq-p&A\\)m/Q,G\"orK?!<<W1jo7@A2ZPo>nGaL/p&FL\\6iZTSD?.QR\"9::Y0E;+R"
    "_>j0-s8VuqeGoRKmJhJ4ErZFFL&^rJ)?=7Im/L5h?2tN:V#T-J%040C3WSIFi;X#^#QWZ[*<7&Zr;R9-h#G_#s8TS.&-)b3%flG*"
    "$39o%1&qOZo`$0:q>Up)^&R9qi;YP4#QWudhZ)pAq#B1M_>b,J,lmiBh>\\o(jo>;Z'`d:okl:,OhZ*9Knc'O.fDcE_rVuKh#6<od"
    "]Dq[+$ih(D!!)fomJdk#!WX#:[f>[nh>cg@-ia5I\"p\"GukPk\\c.f^=b\\c4tro)Jai$ip5*-iaVT$31810*&ig&cbW+\"98K'e,T%>"
    ",QQg'!W`)sc2Yrd2#n<jkPmXEk5X39f)Nhkp]!eb)ZV)_\"TV@!)$'^:&-2(sp&>!ldJrb:mJem@'EIY&/HGGC0*$\"l#64i+aoM#4"
    "49.)9+TM`I*rnk4kl:AVr;T%_EW?^P2?<FM+oq'2$32j^n,LW3Jc>oT*WQuVdf23*3rfB`hu=Gl63$uc!rro50EBo.GlU_BVZ53H"
    "1B8Hr5le(fX8b-Z;#o\\Wn,EjtC&n541B>,g<WDaln,LE-!!%*?l2M1mg&UgGo)I/<hu<u_AH5!rjSr?_!s&?#cN!&,f)HWg>6+Hu"
    "qZ$HmJc?&W&caZeli6JSR/])Fh>d'G+982:\"oni-eGoOJ%KN@*q>VW=*WQ]Nqu?'`4oc>urVtaSRfD[QcN!nDB)hl1A,c`52?4Tp"
    ",QIrIeGnh65QD2mbQ#ccs8UOI\"99MDSH'6%q#@Mto`$`JR/cCM%fl,!G6%+349.MEHN-\\>>6'BW`;_LkmJ]?NjSuOc=TEUE1&s-2"
    "df0aV\"TUU`_Z(n^XoGL&li4<k2ZRUn)$!))N<%`5!!)Ng49,KaYQ\"S&df1cs+oh]Fli._#$NTo#rVm6*p\\tHu(]Y'H0`V4Sb5^#l"
    "l2T$.o`#L'kPkP_hZ\"Gn0*!3s'EIe*,QPLW'*&jL&-*\":i;_X5#QPbC*<6QL#lsVtoDeUcrVu`o+9:p2s8VNekl9*2!<CmS%KH_6"
    "q#Bpbli/\"+)#s^<aT)/;!WWr8kl7sh8c[uQbl?u.n,MPM=o]39FTC%nB`JD=)upWPnGi.\\g]'tJN;j4b*<>R.b5flg[JrVo#ll+K"
    "8cT8\"pA`eFC&kU?fDc!S$iobrQ2f#,Sc:VKV>o?NL]7b_?N471c2[J:lMkT!o)C<B\\Gn#Y63-3Kr;c`p:B7^#oD]!p0*(G?rVlp!"
    "\"TZsMd/Wb<&ch%nrr;'Zm/I_!$NNTqn,L6(4ojXCh>[WYa8[%XlMh\"fq#:?p1'#`%\"98`.m/In&r;S&C,6.]Dq#C-h!WXMH_uJft"
    "\"9?190ECnJ+TN2V+93J`&-*.>*<=sro)B'tn,Eaq_>b,Jg&L^E_#O30)ZUELli/\"+&HFro2ZOBh!!)6_mf+C0kl2\"j*rrMEBE7W'"
    "h>[TX)?9g=rr2ru&-1A_qZ\"Y:!rrB&)ZU9H*ru-:jSp\\0o)J+WnGaO0f`1C>gAgO>#QWf_o)Amo'`\\=9rVuHgdf1Bh\"oo,5r;YFL"
    "9*\")R!!!3'0`^YAli.@np\\u`D$NMaY\"TTnM9*!ZF%fdII^]+fE$NM@N&HM4u!WW<&nc/+Y!<D'Xp](!f3WKlp&-18\\3<00^\"98N("
    "5l_Z#-NFt`3<1f7pAb0moD\\mm4ocE\"qYpTs/HETdb5_MAp&>j/kPrm.q>U^#2ur%>k5VF\\1B>`#mf/RPbl8^a(BEk&.f]SMkl:DW"
    "qZ#7Km/PW9$inQPpAa%Mb5\\jKF8sklr;R6,/-$^kM>mSVeGmenaT'?]j8\\WKoD]U,0E<X'$NQ%`q>\\nC`rG`3OoOqNFT2UHq>]g]"
    "s8N?)'`cb`U]1l*!s&<\"\"p!Q\\>6\"[(L&fU#\"TZ%3c2S^_p&?WEp&Dr0'*._*rVpI0#64r.g&EW(kPl:tmJeU8p\\uE;'`]BW8cSto"
    "9`Q.5\"99MD;ZL5+#64l,p&G$ko`$cKs8UmS;uecUli.\\\"\"9A)o56*\\Dli.@n-iaPR2ZNjYrVo%]li.Y!li6SV.0'GMRfC)$;?2XT"
    "Z2a\"epAZ'33rlD_hu?IPnc-N,.ff8B\"99,9.00/Ch>_ZukPmgJ)?;JlgA_lf#QVL:.KJZ3?3!Ut'*'-T*WQTK*WRVh1B=c]493A#"
    ",60t/g&G%P)$$rA'`^5ojT\"`LgA_ccU&Vq.;#h(+qu8n])ZXIM0E4lK&-:2Y4oiP$aoCo2.fbh6ir@R0!W^^L<</]lX8gBC-NNQ6"
    "hZ'5JZi:\"*@K9I/@fIGK0`W$jrVr;c8H<o4LB'13*<6`Q;?.1,8-#Ic(]^B3n,J(@@fMMio)O[J'`^8p('#W\\.0'VRm/Qn\\8H;`j"
    "!!$%\"0`Wg+\\c4AagAf.lEr\\0\"rVtIKmf+4+(]Y*I#6<fa.0(Xo!s$gM_uMq#_>ig#g]-:5/cb2;&HFfk$38QT$38-H>l\\[@/-+l5"
    "p&>$m3rm\\.@0#Ql@K5<dmJdImao=$pWrVSf1&r3m=9'QGR/bn?%ffl8;ZH@gdJql!f`)B\\p\\uoI!WX#:e,T7D'`dS\"rVn,Cg]+\\]"
    ")Z]X4!rtC_1]Rm`\"TTPCkPl=u*WQHG&HF0Y+TV69-NFh\\+TUp0+TU[)rr3?+(]`.eeGhW2$ioVnr;Z!\\&-+Zi_uCJP#lkkDc2Z`%"
    "-NFPTr;ZKj1'%:Q%KN7'p&F=Wq#:Bqn,EUm_>jB3r;R<.oDdVG#QXDp0`_7Rmf1Q3/c[p4q>VrFfDcci%fkPf&HLqm*<7)[\"9A&n"
    "kl2.ng&M*P,lf(g`;f0'9E67:!!#\"Z\"98T*$io#]q#:R!f`1aHq#AhC*WYs7^]+fEo`++S(B>lao)JF`'`]$Mo)H]/494=>'`\\F<"
    "/caf/63+e##QP#.\"p\"T$bl@,2#QQLXmJl_V]`6O^#65YBgAe;Th>\\]\"h>d0J('+11+TV69%KQ,#!<<3%rVuKh&c`[In,M)@(]aC3"
    "\"T\\K#\"9@N_kl9Q?/caK&p]'^^4ok$NdJlW8#6525pA`VA<<-e64TN7sZN!>nU];P<i;\\$%`VlP2#QH^_ao;JDGQ?P!qu?$_mJ[t'"
    "k5Y)Rc2Y'Kjo8B]U&S0o?3$5i\\,XPLMZ4[sg&DT`o)EG)M#d/IX8gcN^&[<q1B9$-gAfh*M#RGTI/i7,56-B;ci>a\"0`\\W]R/^e!"
    "mJjfu<<-8&=oYE#?3$8jS,jN.\\GqcmQN0&Hrr9t<2ZV8*SH%+>Er\\-!mf,HNdf0\"@>Q=Br+ohrMB`F:skl4fd9`T;8J,]KKZi=2/"
    "iW#_S*<;f6J,eO.cMu5j*rr5=L]9.14of6q<WA$XJ,oHGrr6=*1]S3iVZ68es8S,Z8H:^M=oh.nWW;_m>6$AX)up'@C]OD47/pct"
    "`r?,@&-*RJeGsLes8OePbQ&^blMh@oD>uNp)ZU!Aci5m%rVpR3OoIrOM>ssa0`Y_aI/jHNVZ;#BXT2l30`]8p:B+W#V>tK5,ldK9"
    "ZN%lD'*$D\\RK0&]e,O(\\q>^'d\"p\"#i\"p\"&j0*!U)-ia_W\"TT5:2ukQ2fDk4;d/P0f*WRGc1B8g'o`*bIgAg.3kl:5RfDkODp]'pd"
    "$NNTqhu=_t#lkV='`\\R@$NL2-e,Sb6'`dY$8H@WIrr;6_&HLbh\"oo#2\"p\"/mr;YIM!!'h7-ib\"_,QJPZ,QRK:K)eRE_>e0J=TJC\""
    "SGs*\"jT#&UaT$GaJcMJD5QE;74TMbec2V#K@K2Ag$ih(D=9\"lk-ieMlp&CBYQN0\\Y*WXjm.KD+$WrF%=3rm%rAH*_Omf2JM)?;5b"
    "3<4%!r;Xe:]`<igb5[P&T)N-u@fS1_1]S9k-i\\;g])RonE<\"\\n)$!5.Y5bm/*<8Y2.0.3a;u^S4irHUhYQ#UCkPkniNW4P/Z2RDs"
    "IK8s=C&]IX$330gP5pUBD?.]V5Q=U\\jo8?\\@fGls,QJ#KB)lND8H2Kc\"p$aaZMuKVe,S_3#QNNWPl>:pA,eOh=T@\"QOoD3X<W>\\l"
    "6NI&a*!!_Q:B.ErZMoLWC]?d&UAkN#fD`)U?i`Rn9)u6sTE!7;bQ&L\\K)`F^ci;Vs3WQA`DZJ&]UAsfa_Z5&a:&kY$H2oDpK)`dh"
    "+9;!4PlFV\\Sc=`NMu^ouSH#qqbQ#Z`B`G476N=.ehZ#D4^AefGCB%Q>A,u3#.0,_8i;Z%B9E9)6<rWg5o)Bj5H2pV=)?D&_3WL`3"
    "3rlhk7K;]SM#TgBI/o$%2ZT6FblG?Tir<EeS,bYO_>cq(:&qR\"VuZ_q!WZp6kl9'1YQ$3SMZ<k[j8Z@aec'=a)ZYEhhu?1I$33?l"
    "f`)B\\p]$NYirJ*=2#dRVc2Y!I_>lt'A,qhn#6<ibYQ+=r\\c>n5)ueFg/HBbj0`]T#3WRD(lMoZ>*<.Gf%fe-\\h>[QV1&t,M5QE\\B"
    "G6$_(Y5\\_,df1`rir;aR_#L521B:ka4TO49$iqRPB)k'p63&D6K`IbGR/_^:&HCej[f@WQFo]8Vh#@BT,65gbC&n54D#j#([f;*_"
    "V?$Vqmf1o=SH+0>.0(jukPr9rfDd9\"`;dXQ=TELCkPn-SU]5010`Qe+<r\\'Wmf2_Squ6g\"_Z+*FZiBLop&?rNV>hP9Qi@'d*rqf2"
    "WW*/&eGlfSkl>l,b5\\=<oDh,V*W_H)oDYQc)?A:e\\c9hPf)StR4TI>>GQ@13C]HNsbl?Q#ec/JGSH\"BFL]?W>m/P?1EWFnpAH8%s"
    "p\\t9p#QX;m#QQ[]#QV[?@K(-DE<##!V>s6fir=3&VZ1`<L&XdFk5X`I\"p\"]'p&>R'Z2\\S>pAXFXWrP$WVuTs\"VuI\\9%f`!t'*.n/"
    "h>be#ZiCU:l2M%ii;rQM+ol`ch#I9Np]&qHhZ(\"ah#H\"+,QR$-o)CuVao@t5j8XB)J,j?a\"TXS`4od/7&-&4#J,fNJ63*5M[Js2+"
    "X8i5\"c2WS!%03@,p&?3:H2ela@fIbT#lZRZK)]KaB)nn1K`2hhh>]G7WW4:En,L$\"V#Zk^YQ*qgqu>^V-3,_\"!!(RLIf>*&2?7[r"
    "7K=8*.0+Pkjo8$TQN-.JrVuotC]A>Q`rCYjK)kZG)$$f=ci>En1B>StjT\"$8_uK`9GQ3R$#69ba2?7Rm,lmE6\"oni-Zi@'*!<D*Y"
    "Yl>jH)upQNh#BM;2ZIXp,QL%/D?*Z9mJea<,QLsI2#uP649.bLZN+eA_>lt'*rt[-*<:]lC&\\M?6N8kBq#BXZ3rn7>_Z+`XiW&TN"
    "c2`Fq!!)6_E<)U27/uu\\>lap)i;_j;?3'<k%02\"[_>e6M\"TU[cqZ!r&YQ*)PAcO=]\\Gm3BC]@63F8m$Vn,KHg('&1OF8sqod/Rh["
    "G5noKDue;cbPs6rC]HBo-32m$!s%ol,QQ9mEr]>C,QJnd!WXbO9E5%n9*\"hgrVlluq>]OU/-%+!gAg:7oDdPE@fUfS\"TY.p)?;u%"
    "RK(h;0*'N%l2R1P>Q@4nB)qo170(F/$NR[9$3/l^$38NSm/PH4$NTAi*!#^4#6=/k)?:KP*<7;anc-<&kl:JYn,F+&#lkhCir8uY"
    "!s&)q)#u>j!s&/s.KB_Sf`)fhnc/=_j8U2$)?BU5\"TTD?`W,9(e,KsZo)B=&/-+Q,jSp+u\"98Q)2ZNjY*rtp41][LS\"99GB'EAC="
    "\"9:(T8-&Pdp]'ga_>ip&FT=Q)/HF2u@fHu>1&slG0`V=VjT\"cMh#H^?VuIY8%KIFJQ2fS<gAfk+jo=uQ)ZUiX=o^S`ci5ZuZ2YR>"
    "WrEt;#ll1M5l_JsS,Zdpp&?fJ;#mHm_#FB7`W+Tj^]+N=5l`M;pA`>9Qi@d#nG`jr3<6,Y)up9FnGb*@_uCAM\"9?4:])SK(7K?]o"
    "r;Y4FA,s+=^]432\"opCYjSrB`ao;ME!!(OKo`*VE.0*HM8H;'Wli5*-jo5Sdf`118#lsGoi;``TfDjn2h#BhD_#Kr)K`>ce$NS<K"
    "9`XY^mJdn$(')DT_uJ?g$in`U:B5).2?+6go)BR-9)q3W*!#1%70(s>,QLF:nc-9%$37F42um@d`W&^6qZ!r&Q2_KtrVmW5a8[7^"
    "NrX>&=9(SdYQ$6TB)`_KbQ%M?0`Y2Qrr5ptB)iJC*WS;&.f^FeZ2]ja#Q_[>(BD;O#ll(JVZ5]VLB%__&cgJ^#6<'MI/h[qrW#Li"
    "49-)rnc+4@O8oUfS,e9D)Z]@,o`)2r1&rNu(B>f_p]\"4na8\\='(]Yi^OT0.t_Z/cu1'#Z#J,_>)T)TB&h#AMt9)u-p1B9E8]DldL"
    "p&F(PV#SC5pA]O?-NH++!!&qsYQ%,n\\c:^i,QRlF)#t`Yn,K*]A,n\"X-ihft'ECAuh>bRr?2m4kp&@)R,lhob2ZVt>d/R>NmJg,c"
    "g&D9WYQ*)OgAe;To`*YF%KNR0OT,so+TP@>!WWT.)Z]1';#pUq-ic.*&-2(s!!+8D*<6uX5QBaC%fk\\jZ2Xn+Y5^3VoDe^f6ib^9"
    "lMnKrE<)L/_>gqDT`C>WOoG[c*rm#U5QG9o_#JHU$ii]rc2S[^63%2h^&VC<%feip)upiVJcGBB7K=##])Ma1Z2_Q<qu<bt/-+u8"
    "$38r_#667S3WPBE0ECP@./shY#lm9lJH)kRIfOlrE<+>bo`,9u=oPW(e,T=Fh#G\"d*rtm3mJdXr-ih-a.KC\"[^AeTAo)BI*jo6k3"
    "'*'ih!W_<]\"oo582uk9*\"p!6S\\GuC)&caB]#65/4$38NSl2UPY$ioGi#QPJ;,QPX[(B>$I9)oD$,leqcpAa=UrVu<cn,F4)\"ouC;"
    "8-%]M-3+5M#QPS>&HMG&oDe=[2ur+@jo5bi)#tr_-icC1q>^Horr3u='*,uNm/I+e(]YBQ)#to^*<7GejT!L)rr9\\3$NTr$1]S'e"
    "m/I7i!<E-!&cgnjnc/(Xp&FI[+92QF'`e%/\"TSQ',6/,P/H?\"Urr36(/cZ\"S$NSu^1]Sj&*WZ':fDcoms8NB*2ZUkt(]aR8_Z*X:"
    "h>[uc2ZO$^gAgU@o`*\\G0`YGYo)J:\\;#g_!3r]`k$31nCk5Y;Xg&L[D%KQ2%]Dt7u'EIb)f)N8[$ip#$RK)1E*<:lp$32saRfDmW"
    "1B8[#P5i])^&K/Sq>\\_>`r?>F+9;6;:]S3/bPqtN5l`A71]X?O4TOF?'`cqekl:\\_qu7l@=9.I_p&>U(pA`YB$NT>hlMp&I,6/S]"
    "gAa57\"T\\/opA[qh1'%@Squ8GPnG`su'*(K%f`)'Sq#CBo!WY.Y*<7)[*!!bRf`1@=d/Ui[h#A;n0`V1R1]ROVIfKcT)Z][5q>V93"
    "#6<EVkPs68[K\"/EpAhT#f)HHb7fY=FKE*>!7f^=($NOl@/cZC^cMoQu]Di!6,lk%HmJd[s&cbi1qu?To(''Ksf`04r&HMb/U&QbG"
    "ir9#Z5QDc'3rj7#RfDaS#67Bs!<=kTg]-+0F9$F`a8bE(jo>;ZMuUHip&>R')ZW#$HN31.G5k27h>f50`W,T1*WSJ+ZN0:k=o^&Q"
    "!<=kT3<8@ENW4A+&HDt7)?@GMYQ#C=/-&?DfDetRo`)u3^Ak/3MZ4:g2#ouDgA`](LB-Z?56+[`n,M/B)$&n#Z2\\&/ScG\\g1B<R<"
    "PQ.fcNrSVK.fcgRli1c$%KKK/7fXJ.iW!-_B`Kmg,67-1/c_7<9)qlj8H<]0)#u,dmf*Fj<</utN;s=d%0/`q#lkJ9C&j.l*<7Si"
    "_>c.gh#I3M(]\\a[&-*+=g].9Q63&Y=!s(+VcMtES,QQ'g9*#+p)?>Zp!WX&;0`^,2rr3<*Y5e:srr3Q1p\\ts.o)B$soD^$8o`*PC"
    "ir9hq%flS.h#@QY%fdFH*ru<?rr;Kf%KH\\5(BF\"*#lkM:\"oo)4!!)lqi;YG1i;`'AeGfaR`W$)AmJkK3bQ%,4$38QT/H@$r$ip5*"
    "#66CW,lm!*+ohrMrr3Z42#nEm`W,c6q#;N<\\,Z:(pAZ*4(BF=30EBT%+99pk5QLKW#64r.\"98T*('#?Tr;R6,ir92_l2T*0#661Q"
    "+92ZInc'4%p&EYDqu?6e)Z]X4fDkODq>Um(.0(:e#lkM:ec-*Zjo5Yfao<.Wn,EIio`#C$!s&<\".KJ3&!<Dlod/Wk?ci=%Fq>UNs"
    "g&DE[#llFTh#HpE'EIJ!!<<i7s8P1]9E=AXn,F4)irA6Bs8OqVhZ*'Eir?RhrVu?di;^Fho`+gg0EChH!rrK)h#H%,lMp_\\iW%@+"
    "kl3473WT!Ui;Y5+oDeXd&chq2`;^\\TgAa;9'EIe*q>^9j/-%7%&HEgO4TGfhp&>6sJcB'W&-1;]Z2^p*b5]Q^&-,K+2uq#!mf/UQ"
    "h#@f`^&P>:p]'.Nd/O1JdJr,([/^+)%KP,]$iou#n,F@-+99gh%0.:Hp&@Va*<=mph#APujo>&Shu=o$6ic*D2#t8gTE!dJH2l:m"
    "BE75qGlZ\\#fDikiCB,U[cMo0jlMoH8ScJWefDc'UAcR/WpAYI\";?6UodJqethu@9fir:t<s8No9PlN!.#QPnGmJdFl'EDPA%KOiT"
    "h>\\c$>Q?DW%012EeGo4Ar;Z!\\2#sZV6NH?M<<,bo$37%)8-$O,;?/o]_>g800`^;7p&Fph'`bZA2?3s^mJl,Es8OkTYlEMY\"ooSB"
    "Zi?6h-iak[6NB(G`;aKNq#<PYr;SbW%fjWL5QL<R`W,i8n,Eq!4odSCnG`Ig\\Gt\"W&cg\\d3rhYJ,6/M[(B=^@n,LN0$31D5lMj3O"
    "XT(ilq#;!-5l_i('EIS$mJk<.lMhLtNrS;A3<1W2qYqW;3rf9]>Q7S#[K$[89`T56jo=fL,lf7l!s#1u('%eCG6#kehZ(:hVuPr["
    "o`&q2e,Mc8h#C:QD>uEm$ige<#QR<nqu>jYF9\"E')#tZW:&n,i&HMb/\"TZ%3qZ#%EX8cN,$3;\"E^&[R#?i]j!AcP!p(]ZGmao?D^"
    "%KJZm\"p!of_uC)Emf+I2nc/%W*WRemrr:dRjo6n4*rtX,g]-sH$NMg[mJf*Fli/I8)?BO3r;S;Jq>VT<-ij5Gmf2bU-3+2L'`\\gG"
    "!<<0$+92oP!WWr8!!!N0$NL_<li.FpfDe#7oDeOa$31G6k5PJ_\"onZ(nGa%\")Z]a7nc/Ldq#;*0rr9t;!W_E`rr4MLqYq<2gAfIu"
    "c2RbD/-$.[o`#^-n,MkVq>U^#oD^9?.0(:ee,KsZ!W^.<&-)e4)ZU6G2ZOTnnG`UkoDe%SrVmT4'`e.2$339j\"9A?!nc(0@)upQN"
    "k5QD$jo<X+#QXo)ci;Yt-iiQ4dJs(C1]S9k-3+VXs8VZig&EZ)%fjiR+TMiL'EI:q5QLTZi;`EK%065(+TV'4_Z(DPnc'g6!<DKd"
    "8HAD_&-1Serr36(q#;02%fe$YaT'llli.1io`$$6rVse8+93Sc63%An_#NKqr;Q`s'EA79nGheRp\\t6o%05/_k5Qt4i;Xet&-2\\/"
    "(B>'J-iaDN*!#p:l2NI<qYr)H2uqD,ir9Pi(]aL6'*&dJ0`]Z%rVm<,-3-1/.KIuurVmB.p\\tR#q#BOW3<0$Zp&Dc+$39i#m/Jd?"
    "kPm18+9:C#70)QOoDeUc+TNtl&chk0('\"C94TNn0r;R''H2nc^\\,RoX\\cB_M]`:\\)[f=/D>5s]aIK)#%hZ#D4[/VEP9`Y4n$324L"
    "irDpVrVn&@eGj.\\G5p(m`rH)>_>aiBi;dNk-ihluo)AppSH&Eb)$#]tM#coBW;egWc2Y<Rec0FbM>qGnhZ%KoR/e</8-$R-MuT@J"
    "U&Vn-!<E&tkl2S%o)J=]j8\\WKg&LmJ-ihftf`17:'`cY]1'#Pu&c`gMnG`[mg].<Rs8N<(%fkqqir9&[rVmN2oD^ZJ0ECSA0EC&2"
    "\"ooqL*WXglc2RqIkPsuM1B?A5k5P\\erVu0_)ZUKN'EIJ!+TVE>rVu9brr3!!rr3r<%KHh9'`\\UA3<8ULPlD*klMo*.BE1a+&cbo2"
    "q>]\"Fk5RIBK)g?#[/W&br;S/F*WYU-O8l9\\_uJTn*WRblq>](H:&p[]h#BV>VZ.>1kl6/4ir95`1]YMpWW+FJao<pmlMkW\",QRE8"
    "F8m<^%0&0brVm0(LB,^$&HM4u'`e%/qu7!'nc(QK_Z/QoiVsu\"kPmC>!rsVI49.,:Y5]XFjSoVg$inELp]&P=\"T\\/o/HFZ-,66j*"
    "4oj^E&HEjPm/QJQec3qpci5Wu_uJQmq#AbAfDkmN%0.@J!!!T2/-*imbPs0p'EHM[$NU5,56)o.\"T\\Au\"T\\#kBE549*!\"[l`W2h8"
    "VuY'A5lgTYD?%u`X8fO,&-2>%Y5dnh)?=RR*WYF)AH>-tk5R:<L]=:Pb5T3W5lVMuSc9?'SH,,Z@fN>)*WRMe>lQeac2Zu,'`^r."
    "9`GG\"1&qIX62sLU:]CRu2um7b.f^Uj;#n-+.KIiqjo<C$#lsAmp&Fge+TN5WrVtIKmf2\\SaT(i2/-#eQnc/Oe%fcq:('\"aCiW&ZP"
    "+93/Wdf8V4$31V;s8NZ2rVnSP4od#3-3+,J+TVQB+oiP^i;Wr\\1B@ITp&G$kkl4-Qr;R*(mf+d;%0.XRg&LjI&HM.s\"T[N]qYq$*"
    "\"TY:sk5PVbnc'X13rnOF*<6ZOhuDj=IK3+Co`&t3qYr\\Ya8]*=N;q3'DuUmZm/OEl/-+&srr9q:[f7<I)upuZZMtX>qYq--D?\"AO"
    "o`#-r!rs_Ljo<s4+TUR&h#IBR9E4DZL&WS%b5YcJPQ1:TdJl*)i;Xet@fYEd$NTMmk5XrNg]&f)kPsH>.KCjslMhk)e,Rtu2?4!_"
    "q#;T>l2S<o\"9A;u+TUs1#6=Z$+TOn1!!)3^0`X?:li/L9$31/.o)B.!a8aKcli6)HnGa4'&-*RJ!WX,=f`)!Q&-06?h>[i_$324L"
    "o`+^deGoRK!<<f6#6<6Ql2N%0,60k,@fJ7b7KCg8!!(UMDZ-O64ohYa!ru$q-ic.*?3$o'-iVm#X8g`M+94D%QiB&GeGm_l8-#Rg"
    "qu?Bh#69_`-iaJP_#U/.0*!U)AcO+W-NHg?TE+T`9)r;uZ2Zib?N?/e^Aj5nk5Ptm5l`Y?D#a;1&HEUI_Z-5-;uelXkPkkh49-E&"
    "!<=VM)$!,+!W_E`o)JLb&chP'a8ZbPe,L*^&HDk4dJr/)nc/@`li03MjT\"KE&HE.<h#@NX]`7U'_Z/s%!!!T2^],;S%KIFJ*rt@$"
    "j8W<`o`*JA\"TT_H'`c5QjT#)Vbl8@W-NMg!+94>#$inNO(]_AOmf+[88c[WG)Z][5!rsbMq>[Jp:]Rm%j8\\3?1B<./T`5Z*HN2%c"
    "r;TCi*WY$r&-+fl%flA(C&f7Sq>U^#Z2hE7ZMuHUV#U;k_Z)+cRK%=.X8amRK)fok@/oEi(BBNrrr3E-T`5N&aT\"R,m/OKnQiHIQ"
    "\"ouaEp\\tm,kPsrLp\\t^'jo<I&*<>!sp\\tX%'EBBYk5Q(pjo6\\._#G\\\\('*V!nc/+YmJej?pAZuM!<?7&ir98a_#N'es8OJIpAb*k"
    "1B7IV%0.%A\"T[3TpAame#QX)gjo6(rbPr7Vir9Mh^AfS]$NLG4rVmr>&cht3(BE7j!s%ijNW(d8f)V-;gA`H!)?B.(K`FmKc2Z5l"
    "$33-fC]F;3-iaYUm/X6fQ2onD+9;HAOT;$RC]Gpa-inSni;_.'\\Gl^4'ECT&.ff)=\"TW*6jo=$60EB)m-ift@'EI(k1&qda:]^.e"
    "kQ#u0jSqIF:&lU@M?\"Xso`$0:EWAQ/d/Q6/\\H'PJF9$=\\C&`5S;#c\"EGlM=Tkl2\\(V>n1-6NBg\\\"oq9rm/S7/^&JoK_>e]Y=9$2="
    "R/eT7^]-.ka8fQI1'#r*g]-L;HN3\")(B?DpP5kXaC&]IZc2ZZ#])S<#$35AP#QT)L9`P\\(DZIlYB)g0VWrEY2OoH0s`W%apmf0cr"
    "TDo9!qYq$*AcP[.\\Gr]2rVmQ2jSoDa#6587F9\"N*rr51_`;f]61]XKSqu7c=NrU='rr5UkK`@A=n,F^7U&Xidli.4jl2SKt2$!LQ"
    "@/naVT`5i/FTC1r0`VX_jo6J(L]A1j\\c:dkGQHh(%fl,!r;R-)kl:/P(]aF4+TVK@f)Ob0*<>U/,QR]@('*e&rr:sW'*.V'r;Zcr"
    "q#;<6q>UQt&HE=A\"T[ri(]aF4f)H!Uh#BD8\"ooD=mJjHk*<6'>hZ#kA)?B%%*!#U1&-+Kdj8TGd2#n<jq#;*0q#:R!k5PVcm/Ib\""
    "0E;=X#lo8NV#DS=fDdl3IK6,B6N2E6S,T\\n-NAo&;ZOQ3PQ\"J]8-(:B6NA;1#6?@T\"TV6s*<:3]4od><;u]nu_uKZ8g]6gDK`ClG"
    "rr57ag&GCZqYs%cnGgu;V>jd#e,NhVb5^#ldf72b'EE[a$39o%q#K=PT)L#9r;Z6c&HMb/!<<<(`W%\"[ec4t8!rs\\KiW%g8i;`$@"
    "+9:[+iVsDg$NN*c.KD%#l2U_^m/J(+iW&`R$39Gmp\\t?riVt&$&-1_ib5X'o\"p!KZ'EARB'`d.k1B@4MmJlSRXT'@B4TPK]!!#Ce"
    "s8VTghZ\"f#!WXnS`W$\\R,67`C#QR!f!<>[k0EBH!kl40Q.KK8DB`J;:df51(ec/DFS,_mU]Dl+9p&F@XA,cu<70!>g!!&>bnc'1$"
    "q>VK9iW%F-g]1a^OoGOa!rr<$Yl>R@SGujpl2TcC])T#7nc/Cao`$'6'EF^)\"ookJ`;_.a!!)]lli4?ljT\"6>`W+`n!WWu9kl3(3"
    "'EC#k6N@Yt\"T[oh!rseN!!)cn!<=&=-iiB/_Z'lA_#NEo.KCapnG`[m%0-A.$39\\tec5=B)urJ/(]_n^\"ooPA'`d4m*<>p81&rR\""
    "'EA79)uq_o&HEgO!WXkRk5XNBp]('hkPt>Wm/Q,Gl2Sd'f`+bJd/EqC\"TT29K)d_.1][RU%00*&f`.6:'*-nim/QVU&ch>!JcLT+"
    "li.=mQ2jMW6i`_WCB/#I>l]?R#QQ@S@K8dq,62uh&c`[I)uq8b1]W:1\\,T)$-3+)If`/\\c7K?]oNWASK-NK8.CB3Dpa8ZMIl2U&K"
    "!s&#ok5PM`q>\\>3q>\\e@)$'7-+948!4ojsL!<Drq`W$&@&cfoN'`\\F<#6;mGrVmQ3m/QDOs8O\\Or;Z-`oD]^/f`*,q*WQlSnGiIe"
    "&-1Vfq#:j)!WW6$7K<Vm!!'V1%0-M2qZ\"J5.0(1bli6PU`W#o<h#H(-q#B%ImJkZ8:B.'gjo5qn*WZ*;R/\\B2p\\tX%f)Rr6_>fPq"
    "#lk/0*rm5[3rc\\h!<>+[b5]ig2ZWFKgAdQ?>QFX#SH*[1aT)/;>6+^&#llRX'EB6Ud/S(cGlO-2PlEoI+ohcH;ZHguqu:((;?0f!"
    "nGg6&#lk\\?oDadLZN%30eGfUNirAWM!rsDCf`149!<CmS0`VU^2urgT1&qjcpAaaa!s%Wd)#tZW!!)?b&HE7?$NT&`k5XTD!s%lk"
    "\"9AE#!!(^Pl2U#J\\c3QJq#C*gli.OsiW&?Gmf3+_!!)lqpAa4Rrr9h7hZ\"&cs8UIGrr;9`#65M>qu?Kl/caB#5Q@__oD`8\"V#\\mB"
    "Yl@Gu#65eF9)t\"QXoInj(BBEoYQ'I[K`;khPlURY)Z\\RlT`>i.2#rd=s8N*\"j8_:BqYtg@]`7C![K#=fnGg`4[Ju9fbl@/3+96`g"
    "rr:CG)?\?K2$NJr]9E82q0`W$jK`IhHWrG<a,657R4956XV>gf$g&CpLi;dTm\"9A;u.KJ$!D?)3f!s&B$('$i)U]2/22#utB%fuY/"
    "HiUbX>Q?AV])[WdRfG\\Qp&LZanc*8%PQ1R\\B)j4X)Z\\grf)Kdkb5]Q_3WQ5]/-+3\"'`dh)8,t%<#m'l%mf9`pd/V8g+TO7t_Z9$&"
    ".0/H/\\c:jm_uM.b0`SHY\"p\"N\"B`MWCl2Oic@K-T4C]K%ep]\"@q!W]_0KE0F#TDrj0EWFDb('*Ot1&j66DZ@6Hnc-*!F9&<?DZA\\q"
    "&HMe0L&g64rVqiVhZ&!(D?#q%S,_:DJH53>%KM.^P5h-Sci6]=%05Pj6NG.+dJrY7RK!To_Z\"WXb5Z2UN;j@f?N4R:3riLc_>bAP"
    "qYu3JS,ZjuqZ&/Ih#QjBhYf_>3WY-=>6%t0mf2_T8cMB^<WE.#eGhN.b5K9XK)boP:]]JR$ijN3&cg;Z8H;Hbj8X,ujo1;?@/i7g"
    ".K]8BK)Hnog&A5V9)pjLn,MhU63-QU)ZMSnN;m;dl2\\Qub5VhLj8V7B#QVgC#QU\\$^]/]^L]CZ[rr9P/'*)28Zi:..!<>amV>uAO"
    "*roIE#QRg(]`8'5e,KIL-ic:.li46i'EGTAir>8C/H@R,\"ou^D\"9?OC9`Y(j(BEh%QN-m_JcO'qVuYQO+oo^a&cg\\drr45Dp]!JY"
    ")?;/c+ohcH:B9qb3<28D2#md[cN!J8s8UjRpAZN@+ohrM\"p!HYj8\\TJdf0CLYl>XB,QRlEfDkgLmf2VQk5Pkj'*.n/#lq:2ec5IF"
    "jo5Pci;Y)'`r?DH+99L_0`W*lXT&8#i;`]SkPlA!mJm%_]Dq=!`;`1)eGg<bYlFFsn,H;d)ZX\"@m/I[t'EF9qci<,,qZ#CO4TNM%"
    "rVu?d.KK8DI/n<ffDdT+=o^)R$NP_X])\\#p'*-qi#QQ[][/W,de,O4`/-#&;!WXDEqZ#dZc2Zi(9`W?9<WM7]3<8=D&-'iQ49,6Y"
    "#llj`)Z]%#g]%HXe,R)\\m/JjA\"ooSBr;Z?fb5^E\"B`S25)?:!Br;T7e[/Uj@g&E,os8V!Vo`+@Zd/VVqn,N%[_#O30oD]'rf`)Tb"
    "eGnP.li/\"+&HMP)+TNhhpAa^`*<7\\l%04iV/-$^kq>V<4'EA=;s8OeR#lsr(!<<`4h>\\]\"nGaC,4oc;trr3u='*'WblMn$fQ2dla"
    "\"9>h0l2U\\]`;fH/]`?FZ8H<0!mf1r>_uH2*(BFI7&cpbe\"T[3T\"9A&n;uda8ZN&_[kl9]CXoCrlKE!k1GlM^_nc+pTMuV'%PlLOY"
    "ao<ml+op9qT`F-Q;uc+^oDc)q/cZF_mJdq%\"ooSBo`#L'(BF=3#6<EVfDbmP*<6NKaSu\\Lli6SVrVo1a;?.m@=TC2W!rsGDkl2k-"
    "'*&\"4]`/*72urRMm/Qn]%KP\\lp]'ser;Y^T.0.Hh)?;8f%fdFH!<CpT\"TT8;%KPDd+93bhqu?6e2urpWk5PJ_/c\\9>kl4`b('&OX"
    "!WWc3m/MV9hZ*WU$3AKPj8[s8?iVk\\qYqZ<D?1aX4TMAZ!<AJdH3!jBhu@Nna8bZ/ZN'+f!<2KfZi;<OqYq0.YlB@Ug&EQ&63-BP"
    "J,bl80)u+TQN+Z!U&T`Fq#<8Q\\,Z.$MuYp>A,t9^'*-#O*<8\"u\"ooeHq>U[\"f`1UDp&G'ls8V6]&-06?huENP0*'Q&/cZ\"S\"9A8t"
    "!!!$\"\"9A#mq#;cC(B=dB(B>udr;R3+q#B(Jq#:^%*!#a5h>[WY#65VAqu7Z:b5^`+nc'O.$ioes\"98u5n,MMLf)H<^hu=)b,QRZ?"
    "#65bEci9mB_#LG8hu<9J:B2:57fWhqn,F:*IK2t>huDI3Oo-R,^]4?6nG`RjiW#,BkQ#K\".0'eWK`Age70#mZ;ulXl<WJio?i\\dX"
    "q#BFT4TDegfDh3;!<=eQ\"p\"As\\c4qqG5jo/EraD`qu<l\"mf+a:2#bSrk5RjL1]S0hmJb6--3/,f_#WZu]`0Sa!<Din0E@OA[f?%#"
    "l2P`&^AjGuQiAoC^]4B8\"TZmL]`@F!2upqt&HLbhf`5.T('%_BaoC,qL&V>W%KJHgN;n;+V>hV;=obK$o`+@Zo)FLF8H8Pc70$Qm"
    ";ukYPFTCe.`W&d8;#oh['EIS$#6-X_56+:UJH!+Zli5B4@/r=g=TE==`;ck9-3+VX+9:$nL&V>WZiJSUZN'e$Q2ah`TDq^eo):<C"
    "Y5[D[&HGc2T`=H[.K@lsmf*^rQiHUUTE!pNe,[Si<<(_Qli1Vur;WJk:B45lec14#m/Me>8,t4Ag]%6R3WSsS;ZMOP=TG,qhZ*3J"
    ".09hViVsVm)#pN6rr:IIa8bi4:]Q+J$iji<j8Xl6<<&Ni)Z[kW+oj:r&-+?a$NLJ5%fcn8`W);)/caB#df8b8aT#lQ(]^$)ec2BE"
    "/H?jm,63>qa8__1ErZ.=df35G)Z\\t!n,Uo:L]G!d#QUn)r;V3GZN#m`WrHK,D#cTso)EG(i;_7*U&_Fu_Z,u&7KASNdf8D.>6\"*l"
    "q>\\\\<)ZUNO$ij`9huD\"%'*1H#d/WV8\\c9>B_uK!$7f_ZNEraGaf)OG'%00T4.0)L2!<=kS/c]ScB`C0oaoC8u>Q?P[mf4%%K)Z>]"
    "jo7\"7#QP&/d/Wk?&-*7Aj8Un8dJk0d%0.+Ce,L?e,66'i'EAdH!<<u;q>UQtkl4!M*<6QL,lfOtfDdc0_uKZ7'EJ\"0'`cDVli6SV"
    ".0(dskPtM\\.0/9*)up-Bo)IbMdJkHl.KB_Sn,G-C$NTYqqu?*ah#A8mn,EOkk5XNB2ZW%@&cb?#3<*Oi;?+T8GQ>)MSH\"KI<<+cR"
    "/c_XH<WKo71B2S!TE$A>R/hL3nc-E)EWGV/IfMP04oj:9+963W-NW`:B`Q$M:]Lk'FT5AArr-4(f`\"PEYQ0\"MmJffYnGa($qu85J"
    "\\GsMJ]DjSc7f\\DHrr:.@RK$Fj7f_cQ/HFc04okBXi;^jt(BE\"c495!Qk5Y>Y-3+h^kl9oIg]%9SnGiFdl2M+k\"9>\\+g]%oe\"99)8"
    "2uqq;)ZV,`q>Up)*ru!6&-*\":kPl\\*nc.nS0)uRa$32CQp&>-po)JLb!ru7\"('#EV%fl,!lMiaBn,F(%nc/4\\oDi4tli/\"+@K:BJ"
    "*<=almJs6e_uK9+2uc5Ds8SJe)?6i=!s&,rF8tk3bQ!.onGhPKdJlN5kl2Y'JcJIE+97`-lMn?oHN;k$EW61B2?*^XJcDbM%KBr;"
    "cMr.hWrO\";#6<BUoDlZ+\\GpRK)?1*F.K4Mjir:V2$NPVT$NM+Gj8TSh+92KD2#uG3jo5qn%06A,_>i!aoDcu5k5Q(pm/Ih$1B8Bp"
    "2#nj$(B>?R(')nb\"ooM@]`/oNnGa%\"rr4_Rp]($gr;Z'^e,SV2p&G'lqYq91'`]uhrr;fohu=l#'`]'NgA_K[$NM[Wmf25Ff`*5t"
    "*WY:$:&nGtH2oJrErS#t2?7Om,QQs+8cW?$ci9U:hu?dYg&D3U?N3+f6i^p$qu9^sI/q@g=THhK[/]CjJcK-Xqu:j>0`]u.Q2eW!"
    "3<7,\"2?8@/8cPUep&<#3495B\\oDcl2,QR32)uj%?*ru-:e,M9*,62<Ubl?l+.KDU3p](*ioD]*s.KJZ3oDdYHjSoJchZ)pAdf8P2"
    "qYq'+o`$fL!<?7&&ca!R*rts5$312/0E;CZ(]X^>o)J%U_Z/j\"(][kB!WWl6)ZU*C%KQ5&.f^Fe,67'0pAa7S\"T\\H\"rr3Q16NAh@"
    "mJdLngA`H!/-,#9#lqL8!<<o9qZ#m]bl7bFq>^$c!!\"kV#6;dDh#A,i3WKTh'*&19*<=Rg'ECE!+9;'6ec,^O.f]bRo`$KC_#NEo"
    "$31A4qZ#+G('+11\"99kN70)fVj8])Xdf1iufDk:=oDeC]s8NK-/HGbLr;Z<el2Ue`jo=<>q>][Yci<Y;f`)K_'**U`[f<c9ir0/_"
    "T`>/p8c[KCrr5doE<&l9nGf?cWVd#%`W,B+*WXC`k5Vmj]`;17&-*gQP5jbGDu``8Du^(B3WN4]?N@Y:1&qX]2#k/eUAq4m\"9<cJ"
    "W;l\\n_Z*.,V>kQ8/-#_O.0,b8-NG:i\"odohjo7RFI/k)a9`Q47#QX&f5QD;p'*&@>qZ$$a\"p!0Qjo>2W+93Ma-NFJR!<<N.r;R`:"
    "WW2Yk$39#a/-*]ir;Qfur;YdVn,N\"Z,60Fuk5PG^nc'!taT(W,,ldoF$37=11][:Mmf*Fjd/OLS#ls)ep&>!l/H@C'`W,6'j8\\uU"
    "jT#&UScF<@*!#:(9*!NBHiN4-490*rTDeQa[JqBMec1X/d/K^<)ZVGi&-'oSf`-L&)#ur&<<.+?cMuDoK)f$S%fk_k*rprnnG^Q0"
    "!<?F*^&PA<6i]=K6354,'`]$Mp&><uWr_Yg(]XC4T)[aKK`JI[WW*)$9)pIBkl52n]`:\\*,QGg`?2q\\?DZEl?C]GOWZi1./70'+^"
    "jT/]g,lqBQ!rsPGg&JM\\_#GPXr;QZqiW&6CC&m]%AH7VgFoWfg6ibg=Er];BrVr;c1B9$-`;e-_6iZ!AJ,fiTqu9auB)W_J)utEe"
    "Jc>ECC&ikd=oeL#1&kbaY5K:?eGnY1('\"C9c2[P<#QOi)m/I1gnc':'ec-*Z$39i#8c[<>oDe^fnc'$u\"T[T_#ls/g,QKS\"li0'I"
    "!<<u;%02grcMtrb&HECCj8\\`N+TV!2%0-_8q#Bg_o`*nMpAa+Oir:,$oD\\jl\"9?7;mf+g<iW&cS'*&\"4i;_L19`IcdJ,ng56N>O7"
    "Z2_*/>l`^\\<WKZ0<</0\\Y5iYEo`*JAs8PdnW;sj8GlYnaBE.l/:&okF\\c:C`df1!]!WX;B)?25ff)JYJ!!)cneG_Q1!rl:#U]7=n"
    "Zi?HnkPq1ShZ$s`B)q;uZ2_<42?6JO-34#EHiL5J2uko<=9&g2,6/ec+93nlnc'(!$NMFP*!\"^mjo7^KoDd_J-3,Rs\"p\"Gu&HDe2"
    ")?At#/-$%X.f^([r;RQ5cMui&\"9@!P0ECSAm/Pf>#QV^@$NMp^eGgEe9E;p/eGoLI\"TSZ*0`^S?p]'U[*WQlSkl9B:rVnGL(B=gC"
    "63%PsiW%[4!<Dfmci<;1$NTVpgAg@9%KO3B(B>NWZ2YR>rr<#u'`c&L\"oo,5$ioht[JpF2$ih.F3rh;Ah#H./df8k;\"p\"Gu*rtp4"
    "$ihaWl2MY%p]('hf`*8up&EtM('\"aC,60(k('*h'ir:D,q#C?nirA`PjSp>&nGhnUrr:+?#QPD9#6587'*.S&o`#!nir@+\"!s&9!"
    "7K=_7('*RuirA*>!W_$U)?B1))uqDfo)J@^(]`@kjSp8$!!!<*+935Yl2U>S%0.(B*<>+!&HMM(^&Lb+ci9^=%feHe+93J`1&qa`"
    "e,T7Dq>][Y,67Q>\\c3<Cqu?Wp%KHh9*WYa1qu>aW%0/6c2#ns'rVm'%!!!f8'*.(m\"onW'mJeO6nc'=(p&F7Uf)P:?#QVsGp&F^b"
    "\"9@lij8\\]M\"p\")k_Z0T73WT-Yhu=Aj,QJPZ%KHM0])N$92?;D0o`+mip&A\"lao<ml-33K6#65S@rr3`6o`#C$1'%=R$NLV9kl2@t"
    "n,N7anc/OelMh@p\"p!`a)#tQT&cg\\d1][4KrVm'%\"TYY(nc'+\"%06)$+932X&-1GaiVroY.KBGK)Z\\pu&ca6Yo)BI*o`#C$iVsJi"
    "!s%`gm/QbYq>VZ>l2Ue`n,F\"#+TNkik5YJ]!rt%U$31;2CB'CrMZ*t`2ur7Ea8dmnH2mdAErRTgp]\"Cs:&qEr&-*dQ0EKK!@0#p!"
    "'EK0R,llTtNW@Z0BE4+o7K?EeSc<X/O8sD&h>e&a6i]XU(]`t'2?:Snec.K,U&TN@q#9UZN<%?*+TTR_4od8:YlF7nf`*],T)T]/"
    "d/P!aq#BXZq>U[\"s8OhS#65/4s8V6]!W^mQ$ioAgo`+.T!s%B]%fktrq>]+Ijo=KCqu79/k5PYd/cbD@q#C9ln,E^pqu6`uao;\\J"
    "rr3Q13<7Y1*<6QL&c`gM!rrr6\"p\"Gu0E;pici4sb%0-e:0ECSA(]a:0!rrH(iW%:)(][#*Zi=J7'`]uhjo9o4\"TSl0,QLC8M#X1K"
    "ci6$+!s#4uh#BnF^]2:Qci5<l6i\\#'*WYp6Nr\\#91'!^B&HKiNEr]nR'*.b+jSo8]Yl?\?VDuZ7*jSuso,66U#])NcN.KHgUrVmi;"
    "!<COI&cb#oo)H&r8c\\D]qYq3/o`+minc.&;f)OG'\"T[if#QPS>d/O+Hf`*,qg]%]_qYq<2$31),&-*[Mc2[M;7f`Gd('*7ls8W&t"
    "g]%HX3ro!S(BEIpdf8/'2ZO9e&HMY,mf2nYo)Bm6ZN%<3o)Hl4&HJ[-iW&cS:B::l56076*WYj4o`#!nf`+&6g]&2mc2M&Mp\\tU$"
    "-iaGOnGb'?8c[TFe,N#?(')e^$3:>2C]OV<nGr1\\JcBWf3rgE(Z2b:5\"TWuON;lBJ2uqk9HN31.4TIVFcMn7PQN'SXo)G'VI/p/F"
    "4TGK_f`+D@2urLK/,q+\"?NA(G<WMRf%fdFH@/o0b&c_q40`[XB7f^I,I/p/FV#\\1.*rmqp3WJ7BP5iH#f`)K_i;^Xn2ZQkYkl3gI"
    "9E>k-h>]S:HN/WtmJbB2K`;AZk5WO&PlOJXIK-VPjo5D_@fJ7b56*A;3rhAC;Z@\"&s8Ni7L&Wn-r;P7H;?18.\"oo&3-ig%B\"TXnh"
    "`r?nVi;`fUiVt)%%fknpa8c/=$ip8+PQ*-5rVml;j8[O,63,g@dJn1c2ZW^S2uj<di;_I056,a('`cS[*rmbj`W&7)4TI)7.ffVL"
    "(BD\\Zq>Zubs8Vrq,lf=nXoJG$D#`Yt<<,ep6iaas,6/#M3<8=D56%qgR/m'_rVt[QrVmu?qu8,Gkl9]C'EIe*$31V;n,G6Fk5R(7"
    "k5XQC*<?*=c2[V>&HLVd(]XX<o)Bj5$igG2c2SR['*&[G$ig_:#llg_c2S:SlMhn*&ch(ol2N(1`;^YSp&FU_nc&[k\"9@?Z6NG()"
    ".ff5A!!*'!)?9p@$NLS8aoD&6ec-*[df3AK_uFHO;?,GO4TGfh*WQQJFoN<Z*WW/=YQ5I=.f^%Z7fWnsLB$fD1B80jSH+uU,6/hd"
    "#Q``\\,6/\\`qu0@j^&T)P!<=YN=TH29iW\"H.bQ$Dup&FFZWW2bn=TJ$mL]<tHj8Xf5KE0[)#664R1]P,fli6PU!<C[M&HM;\"o)Asq"
    "!rs>A$ihjZ!WWW/nGhPK#QP/2!!)ipo)Bg4n,H/`aoD8<dJs%B)$'.*`W,u<o`$cKoDd_Jq#B=Q(B>TY*rlZKqu7Q7p&>!l$NSEN"
    "!<<f6/-$pq!W_!Th>[i_\\GuI+!rsbM3WKBbl2T$.!WXPIk5Y)R5lWA84TO[FgAg=8q>\\b?[/]7f2urpVpA]pJ<re<]jo7=@ZN'Lq"
    "jT\"iO!!!$\"!!%EH/-+6#o)Ajnq>W&IVZ3.d'EIe*'*&@>+TO1rU]6e`%fjWL,lf.im/@t)-NG^u7fZ3_ir@j7LAqhcO8lTe/-+o6"
    "\\,RfU'*,rMrr;orli..h#lsi%pAa1QoD]s6rr9t;nGhtWp]'OY!WXqTir:Y3irAlTbl@&0rVn2EnGa(#h>])-rVo+_])VX,rVu6a"
    "nc.JGe,T.Aq>^$c*rmnnoD]m4!!!3'p&D;sjo=fLmJm4dli6DQ%065(1B>]\"-NNW89`QI>])N`M%02Ok;#jGn.ffMI_Z0T6fDcNb"
    "#ln$,+92TG?NA4J7K<Vmp]\"M!AcOIaqZ!Dmkl5o.])Ohl&c_t5kPpYD7f`GdlMouGoDe:Y\"9A)oC&eG<*<8Y2oDe4X49/Ud#m&f\\"
    "\\,`i8Y5fjKqu?!^kPuS&*rm2ZRfC2(WW\"XQ2ZV;,_Z0rAB)`kO<rWO,o`$]I3<6Dc7fYIK0`f8nKE1QB'EM#1,6/8T]`@6pg]6(/"
    ";ZIO2Zi?d#EWGD)[K&bpB`K[adf0FM:B1Y#eGo7B;ZD^V4o`\"k?iXsA#6<W\\V#V>4XT&D'jo7gNbPs?urVmQ3<WImT2#nBlh>\\)f"
    "`rF-[%065(I/rF0dJo('o`)B#$361f#6<<SKE!k1d/Q]<MZAV78cV9[UAm%MYQ#.6gAa_Ee,M9)+TN5W%feEdg])a&#lq^>S,a0%"
    "-3+n`<<2^l<<2go5QIqdG6$Y&AcF1ZoD^fNIK7^o:B1Fr_Z-tA6icBIG5o>XU]9rcg&Jnfo`'UH\\GoV1MZB:J7ffOgPl.<V*<=Xi"
    "aT&+;/HAcM2ZV\\6Y5U-U\\cB2=Z2]^^>lYK:@0&\"_]`/cJb5aU':B3TYL&Yid9)oP(+TQZcK)iUc.foSJ1]Y5i49/.W*Wb$q(]]-f"
    ",lg.07f[`449#ro_Z-/+\"p\"8p#6;dD^&MgI_#H.ipA]aEErQ@Equ8DO*<8>)kPkqj4odbH*!#F,2?7n#<rf?&p&>d-p&?cIao<jk"
    "*ru*9,lk\"Gp&@ef@K7GLp&EA<$NNp%m/Np^`r?&>.f_j89*\"D[561NZUB!LY\"p\"K!q#=%f?2db&XoBUG493e/j8F-$MuLfuec(.#"
    "0*'E\"V#DbC*!-!;6iciYcN$Q:q>We^HiR^W-3,\\!0`O?:k5Q+r`rN:CLB$N97fYsXrVmK1'EDbGrr;Qh\\,Tq<m/IRrcMu`#f)M]L"
    "70\"h<i;XJk\\,aMJXSsjQq>V!+/caK&6id8eli281<WH\"tirAKI<WL\\Mrr3Q1pAYd+rr8,\\)$$0+f)HKcX8`P-)ZXLNrr5Oi*<78`"
    "nGeXO!rs\\Ko`(E\\kPt/RfDc*V#lmBo>l]T[!<>.\\*WY[/df1`r`rH)>!rshN1B?_?li%\\#U&W=9:]Ip(9)qQaXoMN'YlBpe?iQ)c"
    "B`M997K?Zl?iTp%G5roh$NQ+b+T`P^M?'[W;?1A0Mu[;f`W)&#0`\\6TG5kSB:B05O'*,!1b5`Xb!!-(%/HCV,K`Hc+b5\\OB)?@eW"
    "6i_0+RK*![V>p]!f)JGCec*Jdkl626OoN2rQN)R;h#EB6*WQEFa8dCaqu<Mm-3.0Kk5Qb.eGhc6\"TWB=0*%dIlMl;5\"TTeJ3<6_l"
    "s8Q7&D?0,)!WWB(^B!p+8-&Pe#QUIs'`d:o3<06`4TH/rd/PEmUAoT?c2Y?S,QRN;mJj<gaoBlkU&TZD1&u_&df6QO2?46fli5H6"
    "'ED,5(]X^>RK)mY@fWP/,65=TR/Q7K0*&?Zn,Hkt6NAY;V>uMRo)72?F8mNd)?Bd:PlD^'h#EfBEWDF+(BD\\YjSrckEWFDbaT/%7"
    "^&L4qDu^^T'``+O[/fUo:&nDrEW6=F=9*=?d/St&#QXc%490'q-iXh[8,s;'ci;Pq5QE24i;]5F;udO2TDo9!rVt@H\\Gs&<dJs%A"
    ",6.]D(]a7/mJiRR_uNX6(]Yc\\\\GnSi&ca$S[/^C2m/R%aVZ/RTqZ!)cOT/#Tkl997NW0Cd(''!ep]\"_'oD^-;<rXKH5lg?Qh#FYY"
    "nG`ms1&`6p.KFeqXT-NE-3,k&&cfcJ+TMiL_>jK6*WQZM.f]bRqu?3dqZ$6gnc/Ic!rri3*!#[3\"T\\&lmf3:dhZ\"Dmq>U[\"fDkaJ"
    "eGgKg%fk_krVlit!!!i9h>[KUr;Rl>$39r&jT\"oQbl8\"MiW!Egl2N.3&ch7tnGaj9$39Pp8H9+u'`dFs'`e75jo80X!WX2?$321K"
    ",6/qgeGk(\"#QXPtFT@j0nc,Nd_>iTr<<*7(5lXga$31P90`V=V_uJ<f!!)Qho)Asqf)HZhoDb9Z)#tcZ('+42$igA/oDa4=QN1+f"
    "J,k0$rVq<H`;hOkYlb\",oD^]KdJrb:?iU-*+9:g/1B7d_5QCcaPQ0\\Cr;VcW9E7$P`W+uuoDd>>kPkYb!<?1$!!!-%G6##MiVrrZ"
    "h>]b@/-&KHjo;7ZYQ'sirr5\"Zp]!\\_)ZYfrOT6X,*<6NKhuEQPgAa;9>6*pf=TAd/-NN'(HiQ\\;rr=)?aT/CBRK+3*'`]9TlN$h^"
    "#lk).mJlJO#QOo+kPsB<JcPHCi;['_/-,5?X8c3#!W]b1(B@#,\\c<cO)$!8/m/J:1nc*2$\\Gn5_eGn\\2W;qYQm/J4/g]&Ar\"osqg"
    "IfJg8F9\"l4-igaV)?@#A;ZL/)li1,gp]'LXk5PPa70!PmXoAG&GQ4T@QN'SX/c]/WhZ%<jErT2@p&Di-SH(2@h>`uEQN-[Zh#D3h"
    "\\c3oSIK+'_0`^>8pAY<sPQ6.5GlYnco`%5X2#p&E,60_'>6+X&_uC,Fnc6B'BE.Z)#QPP='`]-PDu_Bg9)s/9ec4G*bl>ld-NGXs"
    "QN)O:]Dh*q'E@P$M#`#*q#A525leRt@fR&?!!(dQ6icEMrVtaS!<?^3mJg8gq#;Q<^]+fEiVtn<&-15[nc*b3;ZIC04og99M?*VT"
    "U&[U^nGh_P>lWmb6icZTr;R3+iW$FfaSueOpA_]'a8]->cMtc]J,^qtO8jP,i;`fVdf0OPqu79/joG&R%0.IMBE6rip\\ks/;ZFE1"
    "o)Jmn!<=MJYQ#.6'*.1ppA_Du3rkQHJH.8%!s!WH8cU+9PQ*QA%KMsuYQ.>smf0!]63([!q>d#b`rGT/.KC._cMt][/ca,qli3=O"
    "%KP)[(')VZ!W]8#SH.4?,6/)Og&DQ_M?\"%bFTBnj!<C[Mk5QJ&C]C10#66pf!rs8>lMmj`YlNe`=TH>>1B;7lgAaM?*rq/t0)u:Y"
    "!!!]51B:SY\"on])#64l,Du\\PkZN!o)$in*C)upHKM?\"ClWrI5A\\GmHIiW!HhCB*&goDd_Jl2M.lM#Yd#6NH6J9`P=s>l\\:5=odph"
    "63-NT3WLN-<rfH(kQ(,O/H6.Z'EA48?iYTSb5]Q`r;VZSec1[1OT60tAcXObaoB?Z<<'H-A,k-\\Du]&#^\\oY^9E82qG6!<rq#=%g"
    "#6;aC<WL&;iW\"0&\"T\\K#YQ44n(]]Ws,lc*gj8bkQp&>*nPQ7Q[hu3r_!!)6_:]TMT:]E*K&c`1;OT1%8p&EbG/-)OHhu1OoErW?C"
    ")ut6ao`*G@^]4-01B;Lrp]%#hp&EG>qYtX:g]&2m49/di3rn4=bPsL$3WKZjd/O(Gb5V\\H_Z.4IMZ6`W3WV5@pA_DtP5fq0NW7'!"
    "aT![hirAWM6NAh@.KBkW-NI3JnGctuA,Z0%YQ$T_5QD]&<rhdjC&enIb5Z>Y4TLrO!W]+tnc&[kS,g\\2#QScCN;uBI,62N[5QFIW"
    "?3\"[=rVn2D7KBOi7fYaR'EJ\"00EBH!q>\\/.c2TEs;ZK#^!<DWh(B=X>]`8cI#lpFo63%;l\"99_Ja8aoomJm.b-NGq&Q2p=Pl2Ub_"
    "gAbpg3rn^K/-'_jD>u$a;uh%@`;f<+M?#R8:&s8Qk5SoknGdn:?i\\m[AcPs649/UdDZ>UoNW4q;#lpn'K`<k/,lek_o`%\\dBE.]*"
    "@K$r@N;pirF9\"c1g]+,NQiK>N<rb>_n,H,_(BA+KWW;;`c2Wb&Q2g.L\\c-UKr;YFMWrHK-RK/rYlMoN:SH$P.!W[':SGp%u<W<X2"
    "`rL/\\(BA=QC&d&hl2X?T'`X-kFT7$o\"otn.?iL'(qu>+EM>tj$pAapgP5d9;E<!rX%KNI.(]a@2;?1\\:fDeAAaT,0;FTCY*?iMq_"
    "jT\"6>b5W\"Q(]\\+IM#[\\ZVZ6So\"p\"N\"TE+]c&-1km1]V\\!RK!Nm-NI<Lf)M'9o`)2sli/%,0`Z+l+oi)QpAZ$2hZ(Fl)$#p%?NA7K"
    "!<Dinkl4BWZi@0.!<Bb4QN-+If`)cg@/ul!C]GLVh#Gn(=T9'8e,I;cj8\\fP@/tWR+TOM&c2T0ll2M=q,lfe&ci:'H/cZLa5lfI8"
    "\"9?7:o)G<]0*\"TEXoBsQ&c`@@@K6f:\"99qPe,NGKoDbol!W^[K*WVK*_uJs#\"ono/hu>tAli3g^YlI2m;ueWQ#67s.XT3YIT*#N&"
    "$NMp^[Jq?L55u/o=odsii;_4)V#LZ\"+og-n$io&_(BB3j/c]&TPlD'ij8aE(7K>[Sb5^r1XT-ZI=T3IE+94k2M#\\\\!-iZj?kl5]("
    "h>U.LP5drNRfH@bJH3aj=9##qh>abZci7_Zo)DDaP5\\Yc:&kh*rVmE0$ijB0:&jPZnc(6B\"TY+oIfE\"?DZ=AM1'\"f`.KI3_*s\"8!"
    "]Ddol3rffl9`V$i493P(\"TST(;#mTrcMnRYErX/Z+omf-d/R5K)?9d=&--qT\\,SDfZ2\\hEnGheR&HF0Yn,F7*ci:r`n,N:b$NQ%a"
    "G6\"`E:]TPU70$]pa8QMJNrPpU:B*-N]Dqg/O8mr6'*,`GFT@U*63-ua#ln00a8bE(q>]%G,lf%f3WQ>_p]#=8*WXspM>rG4d/W_;"
    "$39Ysec-ThDZEH1q>^0glMlnEh>a&GIK4![!s&/s4TOmL#QPG:ec3,Yl2U&K6NEn]a8[Rg(]_2JYQ(9q!!)$YrVmK1D#cZu0*(\\F"
    "1B>f%'**F\\V>oo^Y5^*RCB.K;(B>6N,66g)K`J(PfDf@\\CB1C7]Do>>3reRHq>UHp!<>dn!!%0Ai;\\`8l2V4mo)BI*hZ'VUjSpP,"
    "+92NE2upSj&-0oR*rnq6'EDeHmf*ar=o^VaMuPj<irA9CB)k=\"_>l:jIK(5dl2UPYV>tZ;('*(ge,KpYj8YPJS,Z+]7KDcSJH(o7"
    "$NQLn'*'*S*WX[h6i^Ejg],LtEratq@K/dsrr4YPJH4$r:B*0O-3&o(mf*gu/c\\TGVuOU6(B>HU>QEX\\D#cKpi;_s>r;YUQfDj+q"
    "_Z/Bj*rtd0ZN$a#63#O9^]:>5UAo*2!!\"5DU&P]*f)b^I]DoSDT)Tr6]E\")o)ut9bQN8W;jT)jkT`E:9!!!c59)hE^3WJ.>`;m(A"
    "VuLT6nG`Uk\\,XSL'`mn*3WS:Ab5X'o,61R@)ZSFhJ,]KL/cX)r@/j:.8HF)9f)IQ,])Rllf`9@u_?%:K\"TT5:kPu%ljT\"rRir:D,"
    "g&Duk>Q>W@'*.7rfDitmK`Et1r;RN4h>\\i&jT!U,&--8AJH,!9C]M*I!!\"#>EWA<(I/hFj$imR4s8N-#2upbo_#H(fr;Q`sNrWel"
    "F8umQ.fe-\"@fVnrp\\t6o\\Gs2@?N=d?_uH>.j8VOJT)\\fiVuQGi0E<O%9*!oM>l[\"frVn/DJcC`1jo5A^*<<AF-ibXq_Z(q_TE#<!"
    "*WTXL*WXRegAeDW&-1Yg4ol#k0EB>sq>XLr'*-Yah#H^?lMmd^(B?Ps@K0s?RK%\"%&--PHM>tp%ZN'4iX8`/\"-34#Eb5g>tGQ7O>"
    ",leDTkPr^)EWA'!]`0/U\"9>e.!WdiOEW@He:]L+eo`'aJ\"9=>ZiVudV$NM+H%KKB+aT&+;f)YgMh#G_#JH/UK'EB0Rjo5D_p]&S="
    "63%l'JcCK*_>e0K9E9tM;#l@OnGrUh;#i!E])Mj456*nJVZ?;f:&onGg]+;SpA`55JcH_i&HM+rM>r_=#lc%J%fk;_&-&^1561*N"
    "0E=]Fq#>jD\\c+2]+o`P_8H@ZK?i[b;Er_!qV#N@Rli74ijo6;#B)g<[EW7$ZUAsodmJf3I0`\\ld5l_MtDZ=5Irr9D+)#nCP?iMq_"
    "Sc<L+C]W`!\\,XbR!<<Z2,61sKmJkZ8/H?mn3WKBboD]U,'EIM\";?6[q]Di`K$ioMk/HFu6'`e44!!!E-mf1E/q>U[\"%fjKH/HF#p"
    "o`),p)$'U7_Z(/I-32p&Yl>C;kPpYDnc&ss'`\\C;q#:X#,60:q#67Bs/-*rp3rlbimf,'C,66d(oD_)Vr;R6,qZ$<i,lf_$IK0`U"
    "U]842j8\\lR@fZB*CB3;m1&tS[aoC5tlMl)._#O!*!W[iQ\"p!T]<reln2?;&&df1Zpe,R2_p&C0T63.#b$39>jl2P2lF8ppo!<B;'"
    "e,SS1_uD\"_&cej1;?1Y9'EGiHS,WZm`r=cn[/V-H<re]hg&D$P$386Kec-?a$igM4&-+*Y.KI!Ymf*=g(BDJTpAapfi;`EK-ib^s"
    "o`+4V'`dLu+opg+n,Edro`*_H%0.OO.KCgr)?9g=&caZea8a]ikPk\\c$38HQ#65qJ&chV).KKDH!s$:>p](-j#66pf*rtm3:&kb("
    "#lrNU=TH/88-%fPR/^FlYl@8p;uhjWmJ[k$C&h$/e,RMji;`TQ^]08nk5X`Hq>[Z\"&HE4>J,h%uHN/$d62tTuK`AX`.KJ-$\\,REJ"
    "0E=E>ao<@^7KCI.%KLVN7/oUS:&ohE=9.=\\1')q+kPm[F$N\\6IMZBdW/caN'+TV38dK\"Ll*!#U0U&U/Rp\\uE;1]U>OVuJFNZ2e,/"
    "WrU3@[/d0*&ca<ZiVuIL3<0NhZi::2W;jU3$ip#$1'!pG#lk/0o`%G^6NBm^%05nt63+n%0*!=!lMX$K&H@sp[fdoUF9$ObHN,Pr"
    "IfBWQ.0(t#HN4$Gec/YMJH#HG`rHeR/H:1uJH(T/2?4j#1B7mbMZ16f(][qBcN.2L)$+\"Bf`+VFh>``>])Ms7!riN,hZ\"Dl8H<`1"
    ":B7U!H2o,h4oi7rW;ngV_>h^YhZ$.Ie,L-_@fJ%[GlYtd])Otpa8XTe,ljb@mf!UoJcL]/70([68cNl4aScVM#QKV\\p\\sa`,le\\\\"
    "QiFGk,leJUdf8/'b5Xg.L&fU#\"T[3TNW3kq_>fl$o`)i/?iXj?ciF(FoDejjo)H`1fDg=\"rr9e7`rAX1=oYu3VuKNl;ZH(^\\,Wr;"
    ":]H^\\cN$T<r;WPllMjla.0+Pl0*#njVuU`9+odE!jSo8]f)IH(?i\\RRT`AL#n,N7a!!'D+7fH<c;#lUVmf+('=o`\"2?iWCkWrBj7"
    ".fd?a[JhZV;ukSNX8qhk8,s,\".f`QLpAZTB*WS\\1CB$0k\\,VZm1B>Vu(''!d&-0ZK$38r`8H4SJ\\Gt4]CAqZAa8ZSJGQ'u1(][b?"
    "f`2!NiVt>,-ii9,$39Gm#QP231'$eC!W_Te/HGVH$NLA2bPr:Wqu?$_rVm<,kl9$0r;R6,)#t]X&-2\\/,lf\\#'EIh+,leMW*WQ6A"
    ".ffGG!!(mU\\c:+X$31S:$39u'g&Kk-\"9@rk!W_E`('#*M#QX8lo)Jai*<6KJ$31S:%0:5Drr6a68-!o8.fbk7nc4CEL&^cD)#lf!"
    "\"orE=;#f&F\\c2X0V>jBmaT$D`p]&P=rVnMNb5]'QEr^\"V)$%GOkPrg-C]M`[@K50`/cQC_2ug/_q>Qubli2_>S,dL.,67cDZ2g<m"
    "ZN#m`;u\\6G2u[jt`W%gr^AjGt)ZU`Uli5--o)B$sb5^o0'EI_(mJl,E_uKW6p&FU_m/PQ7%fd4Bk5P\\e)upNMmJd=i+9:9u'EBQ^"
    "%fc_4o`+mi)$'=/q#:s,'`d1lkl:;T'`chb!s$RFs8V3\\#QPV?h#ADq-iif;'*&==$3150jT##Tq#;H:*<>O-p&E28JH4F(ec<D`"
    "*<?6B\"TUjgIK'6Gd/Ih]K`D#NC&k^B)?A%^T)VIabl;ba(''j(aoEdhq#;rHo)IhOZi:a?3WQhn70#:I#lk,/Q2o_?;ukSN#QV^?"
    "-3+DRTDuA\".KE6FXT-9>o`#a./c`!Qrr<r;D#aA3/cZI`cN!kDGlIaDq#?i`h>bFn!!\"/B)ZTs?ZN%T<q#>jDAH/Y0[JuHk0EBAt"
    "C]>FUr;VHM8cY%T63&nD1BAa$ir=c6B`PsJbQ%YD'EA=;r;S/F#QTMW/-&cO&HHJE#QRj)mJk<.L]<tG3rjp6MuVf:!!!N0-NMQo"
    "n,N(\\+oj\"k$NTl\"\"9AB\"%0.4FlMh@pf`1mLp&>I$,ll*f8H@uS,leY[n,MVO0`VaboD_G`rVllu&-2V-\"9:(T2ujfr%05Ggq>VrF"
    "$NScXi;XVoj8T;`3WS[L%KQ2%!!\"kV%KHq<(B?#e+opa)*<6-@/H?:]!rrQ+_Z'c>qu8\\W^]3$fkPmXE$NR:.&HLei<rfl4fDdr4"
    "6NC<jp&FU_^]8c_K)htPkl7LZ4TPK]FoXN&0*\"B?kl1bcQN%^#8H<Z/QiQORg]%ldci6*-\\,Wc6m/Op%!!)utd/Q`=C&gm,@0!\\7"
    "('$>p]E#,7_#O92NW0+]h#@HV\"p\"/m#lk;4.feo8r;R?/3WSCD!!(dRdf8Y5#6=5ml2Lhc'`dY$n,Fg:[/UC3h#IBRir9Yl'*&7;"
    "q>]UW*<85&3<9*Zf)PFC'`dLu!WX>CjT#2Y`W+Qi&cgbfo)CNHq>VQ;!W`/up&E89r;Qfu+99jij8\\NHrVm<,cN!S<M>mta%f\\]l"
    "BE1s2^Ag+lS,g_3VZ/m[&-.1[a8[.[lMolD'*568)?>cs.0(+`KE,0T#6=&h62s7O*<?!:n,KWldJs4G:]L_#$NSl[^AfGYMZ41f"
    "#QWc]\\c9GEgA_<UT)V7[DZC4H\\c6(;L&Z)l/-*QepAY3pbQ\".6eG^*])?B7+8H<l5$igY8@fS(\\k5V.U.0(Cg9`ZI=2$\"KnrW)Qi"
    "FoR!l.KBtZgAjVAkl4T^VuK!^&-*OIT)T,t0`_1P'`\\pJL&XI>f)N#T>QEU\\!W_illMj0N1B=oaGQ.XC493e0:]SrD/c[R*C&e55"
    "&-0]L)?A7d0*#G],60+lXT,L)RfC&##lktG'*&[F3rjX.ir9De_uE4,O8ufi2?68Jj8XT.>lZ&KK)cnl7fP.B3<'cp)urn;D>tCP"
    "'EIk,C]W5ho`$09P5hBY0`Z\"hdf3SQ1B8Qtf`.rMqu6m$f`.'5/-#kSOT<5t&ca?\\f)K%Wl2J['FoN`eS,iQgMZ47h/HDLC+TQ`d"
    "fDhrQ$i_4L63/tEM?%2eIK*OR'*/pMci5$dL&_5RNrTFcf)MrR5l_]#W;W%]?i]$_s8QI+f`,.TC]M?QNW=M/<<%7DjSeoQ1&r9o"
    "[/kp\\Yl1a)i;U@h?N>KRQN&cAVZ-u(9`R!MNW26D?2tB6#QVF8(B?,hh>bOq0)u[dmJlkZ:B9h_YQ(X&-NL=Li;Wu]X8cf3&c`.:"
    "I/d(Es8VNepAZfHWrMPf1&rs-]Dn#m&cbZ+%KIIKci4:O*!!2BkPl\"lB)_i2fDiPa!Wg1<cN!qFci:i]-ih*`mf+=.(]Xa?n,FL1"
    "3<0$Z#lqO9]DiWH%KQP/i;_^7n,N(\\r;Ro?!W_`irr;rs+ooCX5QD/l!s&9!#QPY@<r`^1rr;Heh>`c?s8TA(s8V0[qu?$_%06>+"
    ")#tBO(]`Xs/H?:]ec-HdbPqbH#6=Z$'`ctf)?B@.#6=5mQN-RVMZA,)@/r\"^!!(1A!s%<[d/WJ4[/`u%o`(rk\"TXtj!!&;a_Z93+"
    "'EF!jd/P*dFoSH?<rg):.fb/#^AgV%T)a-9nc'.#nGi.\\`rDe5=9'oPGQ@dDZ2XLt<rgMF@fVkq7f]=a3rgW.`;_arh>a&HC]=kE"
    "TE)t2q#AhCmJdh\"rVuWl(]X[=hZ*6J\"99/:o`#^-$ip;,$NTVp\\,Qj:\"onf,eGfmVa8[7^*!#F,)ZUQP%05Gg$NTGk+9;!4&chn1"
    ",QJ\\^1&qsf,65sf5QE&0oD]*sq#;Q=o`&\"nn,G!?/cZ+V5l^oc%05Vl#lmp)rr;orkl4<V-ii0)&HG)r9`QF=49,H`p]#.3Zi:.."
    "/c\\*9[JqTS^&QR]d/Od[%KOZOfDk7<$ioVn&c`pP6NHcYmf1u?o)FXJM?!q_jT\"iO)ZU'Ah#CLW#lsJpNrT(Xqu=k>\"p\"Z'G5iH]"
    "!W^aMOoH*qli/[>*<7kq!<=kT\\c;*uAH*&<ZN%iBj8Zmo1&rs-/c_aJec2TKp]#F:VuL]9hu@Nn5QLHVE;qQkg]+_^?3$]\"FoWTa"
    "6iee<p]\"@r2?;,'df9CKmJfTT#QPqH(BD8N-31(G%fefo1]T<3#6<?TL]>a$3rj7#ec5CD]Dj5YfDkLCk5XZFRK*0a;?$Oo/-*<^"
    "JcA:@2ZUGh>la3jhuA*):B7Hqb5[D#2?4'a#64`($32UWf)POF(B=X>p&>O&c2VSZ:B3QYWW,Hf)$'R6^]494RK$q\"M#Z0.fDsM&"
    "MuUp!70!Ah/cZ=\\'EH\\`(BEn'aT&[J&--,=Z2\\bCq#:Bq<W=TN\"onZ(\\,Y7_`;^SQ63-f]2#nZt3<8jSir;aRNrMoUjSq1>8cSqn"
    "M>rV;i;hm;_Z0K5o_s@?^Ag+k=TFE]U]:>o^&QIZ)$&4e,li&en,Lf8YlE#L&ceI$)ZXsZ?2t?5&HSp3GlNBrU]9obG5p(lf)H'W"
    "\"TT#4jT!@%kl1heL]H',%KKH.o`(Qa;#ji#+TNP`&HLtn\"9@E\\6i\\Y9nc)8_j8TAbj8ZmolMkT!&cb]-^&S'20`]Q\"aoBii:]TGR"
    "-NO&DfDdE&.fdcpDuW!%R/bP5\"p\"W%;ZIX7M?\"h#('#?TkPtP]^Ams-U];84!<>@b5QHrH9`H%3_uH&&iW&3C*rr_KVuK9fW;f`q"
    "g](U[E;tIh$NTeu3<0uu)#tcZD#b[Yo`*)6:B1n*63'OVg]-dC*<8A*PQ1O[o)Bs83<9!Wm/MqC?iZ&a4944;/cZ[fnGf$Yqu?Bi"
    "49.#7PlNW@GQ8N[ScB9$f`*i0B`R/m-NN-*1B8a%ci6iAmJlJO+TO1r9)pC@3<4%!df8>,('+73(]`[tec5+<9E7BZ;ZKDjY5]7;"
    "1B;\\#`W$SOr;VlZn,MVO'*&19nGhtW!s$jPbQ!M$.0,5)pA^*P.ff)=2uqJ.)$$]:?3%81-31.IMZ=Ro\"oo&3^],#K.KFYl;ujN1"
    "?2koFpAa[^Yl>74'*-YbS,ZUkN<#@HYQ,RA/HENbgAaM>q#;!-JH1o60`\\6RH2eBTU]6Y\\j8VFF-3-F6*rm_ic2Tj*p\\tX%1B;4k"
    "5lf\"+B`PO?jo;%T499$oci?Z;M?!JQDu^dVQ2c12q>\\_>V>oHQ2#n3gY5d#O&HDq6)Z]a7`Vrm<DZ;!_%KP>b\"9A;uWrHi71B>5j"
    "'`^o,j8[U.$36q%hu>8.HN,,gQN&rF3<6;`SGs6&.f]\\Pqu;!C$33g#eGoFF<<1bQnc+UK,QO,0f`,UaX8a@D#QPP=-NFMS#lr0K"
    "*!#m9n,M_S]DlgMd/Q'*aT(`/#64r.494UFNrMEG2uq/%2$\"d!>lZha,QL:6IK-;H.feN-!<BD)8cSnmr;ah:-3,RsDZ:CMB`K4T"
    "#QP85:B98O,63Ju&HLqm%fl2#V>h81$NM(FVuM/Fd/R_YPQ1je$NM.H*WH?E$NTGk-NMZr.KITj;#bP87K@c8oD]s6%KHh9!s&<!"
    "M#]I7(]YKTrr3T11]XWWSGrQhB)b3u-38Akj8ZIc%04-CAcGI(mJm\"^m/P')h#BA7h>_p($NR7.(]\\g]U]?SXm/Q2I!W\\kmi;['_"
    "$NM\"D63+q'dJs+D'`SXC\\Gs/?h#GIrN;u0Cs8J,Z0E3[*;ZQgrC]D6LHN-P9RK%\"%df*t[li4EooDbNbD?*</dJlr@.K=,]q#1?r"
    "'*-#Nli/+,rrC\";])E3>#QOo+<r^eQ%KQA*>lZqd.0'AL&ceU)>QFd'<!#,]R/_((&-0$9n,GuZ4TK[*k5U#4@0\"4F8-%KGE<,D+"
    "0*\"uP;#oh[dK%PlgA`Du+98/:N;qZ4h>\\SteGm&Y%fd=ENWA,>-NKe=$NL2-9)qK_-NO2HYlBaa)$'((n,FO2q>UHq:&gjc6iWh["
    "-ibatS,iKe_Z+cZ_#Jc]k5XTD+9:F$p]%c'mf44*h#EH8,QMQZGl[U=$ih1F56+\"Mkl3=:eGglrs8Pjp$31kBD#Y:OdJkWqh>c=2"
    ")$%eYbl8L[;?67e#65,3@K6W5nGh8C#lo&HL]HuF(]Y'Hnc's9GQ0o.rr4JKSGsi70`]Z%\"TX&QEW:@c!!(^PZN'(eQiBPU.ff;C"
    "'EHked/TO6p&9sNaT!Fa<<.OL#lr]Z\"98E%:B8K:K`;M],QK(iNW0LhBE1p1'`e:6YlF%hZMmPu.fd-[3<6qqn,TNh@K7_S%fdgS"
    "L&g*2h>c:0h>_Eoh>\\8kK`Km-eGfpW\\Gu^3(]ZMq(BF1/,66^&:&psf!s.`f'EF!iNW0@e>lXd&>6&45$NK_tp&EVC>QE1Omf0Eh"
    "2?6_WGlZ\"eZN*8kpA]:9UAn<r'`\\48T)dpOJ,hh7\\,Mot\\,R9F!<CXK&-2M*pA`qJ@K6B.Z2YsIDZIcVR/ldWlMoW=#QV112?=6e"
    "#lm?m=9'9?dJk3e4ok'O*<6BG#lkY>B)prk%fkMe;#mWr(]_)GNrVcP_#HV!)?A@g3<0!Xo`$0:T`:J\\h>cU::]SiA%fgeR#lkY>"
    "6NBs`ec42\"U]6nclMgha5QKR=&-*mSCB\"S?/c\\0;YQ#174TP'QTE\"!QNrLd5s8N0$495B\\,QQ'gg]&2mkPt2S.0,q=FTCS(nc.GE"
    "2?5i>#ls2h9E82q`;b2bn,EUlqu8)FoD\\so%KQ;('*)qM@fR_Rqu=#&OT=qOS,a$!ec3A`GQ6e);?/HPrVmE/1'!R=^&S$16i[5f"
    "i;`WQ^&P26RK%:-DZ>.crVtjV&-1Ga\"ouC;_Z2Fl8H@EC+9:[+LB$rHmf:W4g&IoK4TDkjP5k=WXT4jkKE7\\EpAadb/H?7\\R/_O5"
    ")?;o#&cg_eL];Mt'EIV%PlH@7-3.l_6iT4J.KBtZ`rE^OfDitm.feo8'*537[f/Pm*!'dSM#T./2#uD1jSpn6-32s'3<1i8quC=/"
    "2?EXRc2UcD[/d`:K)ZJbVuM)D0*(bH^],2Q!!*'!qZ!8h/HE9[*WQuVrrD6^YQ+J\"l2TiES,`uuU&Xld&HCMbp&FgfG5pV%_#F]@"
    "&HM+r2uki;iW&?G3WMbPli6AP.0*-E?iW%aH3!%+K)t08a8j<]m/M/-3rnXIo)I_LcMn@R\"T\\&l7K<AeD?/Ai%KO]PU]4'h&HFNc"
    "\"TUaeD#b\"FF8tb0WrM>`p]%&h*<6HI#68K<oD]I(W;p$#\\Gm'>bPu8VrVuir?N:W;l2QG:;ZAlZ;ujQ19E=J[hZ0hZ:&l:7cMs73"
    "QN%p)0`Y#MCB.$.9`Gq0MZ6BN)$!A2df;N2pA`eF63%8k,lh0Mj8U,\"kPo&lqu:@0&-+fmqZ#aY&cg2VqYqrDKE)Vbir9Mh`rHbQ"
    "/HFu6(BA1M'EB!NOoXtNs8NB**WT@DfDfmke,L![,ll'e]`5YEp]$0PN;m8c-3/,fqu>^V7fYRMaT(u6qu9aulMijEO8q]KVZ7V8"
    "7f^=(;ZAoZao2AC\\cK5=BE5^F%0?D,bl=XA0E0f.7f\\\\Pi;H:J@K4[RQiG5.%KNI.[/Tk#\\Gld6G5u+Rr;?s&\\c>_2RKCq<q>p!a"
    "7fNSjLB%S[ZMqB5LB'U@9)jPDnGa=,2ZTBJJcUN'5Q:uiO8hlRB)[A^AH.hmli1,g\"TN3:kQ#r-hZ&B1o)H)t:]Ij%U],<7%0;Rj"
    "@f^fS@/tlY7KC^5Z2hB6D>tUU#66=Tp&C?YP5SP_cN(<Op&F4TTE$)7.ffMI<rfr6qYr8L/H6jn)?@kYblAsg.fc=D4oi\\)V>pl$"
    "pAYa*2uh2'5QKaBdf7bq/HB\\h3WKKe2?<^UTE$#5&cg_eeGfLKo`'7<h#G4jp]':R4TP*RBE2]GjSobknc*A)o)A^jq>Xh&:B2jE"
    "^AkD:&HL2Y;ujc8J,hM.kPo>uFoT5VH2m:3L&^]Ci;`WQd/P3gb5V_Ig]-@7K`DM];ZOo=<WL/>2ZWUP1&rU#+99.U!!26^rVnnY"
    "-30Y<rVtLLg]%Q[kl8s.s8P7_9`XGX%KOEHUAlbELB&k*'*-Ya^]/?T$ig8--3+2L'`\\C;*<3MJ1&k,O63'=PEWH.>df63Fp&CEZ"
    "h#@KW#QW9Pi;]8G)?K1(0*%F?HiLk\\h#@NXec1='NW>+?JcP9>9)gICOoK>#huAZ80*(nL2?5*)>l[q+jo6J(M#VVt3<(?+;?6Om"
    "o)I_L0E18:>lR=oJ,mCc3WE.[p&Cfe$36h$hZ\">kYPsI[O8q*;<WEI,ao<di/,rEF$36n&$ilq#('%kFG6%=9FoPG@:]DC7TDpVG"
    "g](CV/c`H^])Su6*rq9\"\"TWuM6NEYVEraVf;?-[s*WZ!8ir9Pi70)iWnc*S/QiHXV(BELq9E;*n9)o+q^]3Eq^Ae?;$j\"WQHN4WX"
    "6i\\2,5QLTZIfT3B6i`q\\)uqhrli03Ma8T]N(]_e[p]#F:B`PR@NW:%!l2Ooeli1Psf`1+6f`0\"lU&`=8#lqgAec.3$`;c8*4ojXC"
    "%fkhn56/\"hM#W&,rr3r<L];/iCB-Bqbl:]Cnc&gomJl&C0E<6r@K7POJ,m^l*WT.>qu8t_^&JQBci50hdf3DLD#cEnH2e'KVZ>`V"
    "h#AMtGQ?:p3<7A)/H?Ufci;\\uqu6d!0`VO\\=TBTF/HCt7!!(\"<[f=_Sl2TB8n,K`oY5][G.0(jt+oq98qYu<Ms8VHcDucd8&-*gQ"
    "3rm;#'`\\I=Zi@rCec/5A0`\\6R#QOu-E<)d6mJjp#lMp,Km/I@lOoStl/HA':4TOOBEW?LJ-ib^sU]3@SLB!/3')k&pmf+R5]DljN"
    ".KBkWqu8;LJ,bE+5l]=7/-**XnGgB+PlBYB\\Go/$A,m;CPQBA8g])3llMmg_df9IN6ic!A_Z-8.I/dFODZN`9lM_:oV#M52;?-h\""
    "NW01_d/OFP!!\"eTC]M<PNrNkpH3\"!F_uBl?J,e^3OoY1TiW%.%49%ME\\Gru;q#B:QL]@MW[f;9dbl:368cVNarVuWlZi:L8b5XC#"
    "[f7fWo)IkP`;djWqu?9fn,M#>oDbik&-2\\/&HL_gd/X(E^AiQ\\n,HbpDu[iWh>[TX;Z?h!]`9;XTE$VF:]U.fi;h7)qZ!;ig&Gpi"
    ",li/ie,SA+KE&@Zdf<8F\"TZXDr;Z!\\_Z(GQYQ)E<#6:t-AH;?%U&W.4$NN3fjSoSfS,XW32ZRLkhu=Mn7KDBHpA\\:rSc:MHPlI`_"
    "P5seG$NT5erVmf:df5\"#RfEBeQiKGQiVuXO:]V\"*('*+hIfChs&c`\"6XoG'pnc,cl493+qp&0RD[/[</#loh_oDeUcq#;uI?3$/g"
    "r;YRQ_uJZprVqKLn,ECg8cW<#:]Ma@kl3I>n,G!?h>cC4jo6;#YlEAU=oV.pnGjF,g&I-5WW1BGO8m9#m/J%*aSuYK*rlKF<WEO."
    "#lm[\"E;j8Gh#A;n2#n6g^AhOADZ?=.<<..@#6INu3;u_S&-*OI<rd[K56'I?li/=4HN/[\"D?'J4VZ4g=h>]_?3<.5&=9/0t`;`+'"
    "7K82D)utHe^Al.OR/u7GoDjFB!!#Rjbl3h,)urh7R/gat=9$GCS,[4%RKBSj_#OiC&-0]L1]TrE&cq7s\\c6\"9e,L$\\l2PAq_uE4,"
    "$31hAE;u=+QN%?n)?Bd:=o\\a,=9&O*k5Y,ThuB;KTE(8Xh>[TXTE%F]$NM[WYlDiF2udt!aoC&oL&X[C0*'c,#lmQs_>gtD8,ibn"
    "<W<+#?2klEnc'R/HN+ES&-2.u$33d#,6/#Mr;RQ5'EIS$$NS$CaoCZ+o)CQI9`Pk-!rrf2h>c[<\"onc+p]&tI&-2J)qYqc?jT!$q"
    ",lmfArr;rs&HE+;\"p\"As(BDMU!s%K`aT'*V+op$j\"TZ@<)#t9L('#]^q>^*eq#<_^0`^nH4ok?Wf)H$V(]Y$G>Q;,20`^qInc'm8"
    "#QS-1qYq--2ZO'_J,mdm,65^_q#:BqmJg,cXoI;Y,67E:+9:g/AH7VgqYq?3%KL8E#QQ:R#QQjbpAZfH_>i*d-ih!^;#oSUV#Z2L"
    "9)p4;\\c;1!D#a#)RfE*]&caolh>cg@]Dkh1%0.LNN;t.&!<=/@,6765p&>L%$igG2a8ZAEg&LF=!rr]/`;ecqaT(o4+92QFqYq--"
    "f`)Zd!s%<[5QLf`*rl<A+TVK@s8Vlo*WSD)'`\\mI$NR7-dJrP4s8V'X\"98Z,o)ItS2ZWaTkl2P$fDk(7q>Uj'!<<`44TH&op]('h"
    "+9;9<ci@SVWW*8)I/iR5-NIKR%0.FLaSp#U\"osS^0E>)Q;ujK/a8\\R.=ob&lli4Qr)$&=h1]USVVuK?h*WRqqNrL:'XT+@]rVtmW"
    "3rfTfc2SU\\63%Vu_>g)+7fPCI)$.eX!!&PhL]8.jdf8G/\\,QI/m/AF6LB%;S-ia;KPlS`%QiA6/lMoB6.0)O3f`.lLQiA3/o)DJc"
    ":&t4l-NM<h#69JXUAleF\"98u5p&DT&i;`!?m/PK53rfNd49#ro?2t62o`+aeAH5F(pA_8p;ZL#%MZ:ct%fiF*Q2i63A,plSgA_3S"
    "#6=#go)C3?kPmmI]Dr3;-iaPRU&]K>AH3#9LAt9S^AgP##6586V#MP;MZ?r\\IfQqX@fXOK!!(dQh#BeC2ZNmZ^],&L^&PP@f`)3W"
    "&HIF_'EA.6`rC)[TE&O'2#mp_;#kb<:B3`^o)3A((&qbD)[/8&/c^1sN;l-B?N9s'e,NYQRfGkWjSq+<;Z7.+aT6bg7/r/EXT'+;"
    "%031&(]]-cGlO03-3'nDUB6#H]`@3pK)^#n!rk:\\!W[<Bao<@]'*$,S+97Z+56\"7UZi,[Zhu;O5QN.HqU&Vt1GQ83RnGlJfA,tHc"
    "&c[mkaTA19Rf3cql2U_]_uEs@+9<PcY5h,l3WM#:NW'aq#lm9kdf7)^DZ?7,@K0C.'EGrK7K8_SCB/2OmJg#`,QQU!oDdqPE;q9c"
    "ec3#Vnc*Y0-iY+cr;S2Gp&F@XWrEn91'!C9-NO,F-3-=3o`(<Z6NB\"Eh>b.f;?/`X%03U3GQ1,4&HH):U]<1N-3,+fGlS`_3<0Kg"
    "ZMtdB'`]HYir@L-(]aI5o`#*qp&F\"N#QP;6,QJ#KeGhH-!!!Z44ojaF/-+Z/pAYO$%0.s[p&FFZ$NM:LkPt2S)?:iZ#6=]%ec,aP"
    "h>\\Vunc.kR)ZUcV%fkqq%KIsY&c`=?hZ'bY)?B%%p]'LX'`dk*i;X2cg&E)nq>]CQo`3&4\"9A,pci661!<=2A$NO*),QKV#I/h=g"
    ",QL13-ihTn,lgpF`W$)A$32XXXT'^LGlZCp_uK`9FoWN_XoIYc$36\"a+TPOC0`[F;ci<nAjo9E&L]D]\"aoG'7-33]<>6(r.kPlD\""
    "\"p\";q6i[f!eGmqrpAZQAi;WfXci<#)#QXf&&caolY5eP%g]%Q[\"99VGl2MP\")?B:,#QWc^!<<9'qu6]tec4V.l2N45o`+[c#QP)0"
    "k5Q4t%052`e,LNjkl9Q?mf2t[!rs&9l2NC:5l_f'/cZ1X$31G65l_)hs8Vrq-NMs%\"99nOmJdk#qu?*arr:sW\\c3WK^Al1PPQ9nI"
    ",lf(g\"TTVE-iahZ%KM^nkl2Y&Yl=k,70!\\q(]^?2(BAsdN;l0DQ2`E9!<Dlo0`_(M0`XuL!<?4%jo6;#gAh3Q1][RU*!#:(NrTFb"
    ",64tJ492hi?N3RsFoQ1VFoR6t,QKCrCB$O!K)j^,M#]F6,60@sm/PuCW;fZnrr4AHc2Zu,\"9<6<\\,VNi\"9A)on,MAHkPr<t])NiP"
    "o`#F%df3)C&c`+:kPl%m9EF2R-ia8Jp]%o+/-+E(h#@TZAcN&89`U@VhZ*WUj8VOJiVuaTFoNZd0)sK%`;`C/GlTT\"OoP1UTE*=<"
    ")Z\\Rkg]&)jhu=,cn,ELjrr3H.\"99JC\"TTG@!<=2Ah>cU:k5Q(ph>]J82ukN1nc/Fbp&?H@!<<9'nc'4%(]Y]Zq#C?n3WT0Z#664R"
    "$ip>-)?:!B$NU2+h>\\`#&HMG&rVuQj4TJ:Y!!(:D!s&/s,lenb#QP>7d/W#'dJr\\8h>b%dao>*9bl/FZSc;:]C&b\"/qu7H4c2bQW"
    "MZC-aVZ=s@jo;Rc9)kF]dJli=_#QLrYQ+IuVZ0Nop&HfHQN*]ZC]Ni%7KAkVnc/4\\'*\"m16ilENhu?%Cf)O\"pqu9ImaT'0Yg&D?Y"
    "f`-U)%KBW4`W+3_NW7#u*WWMGq#;*0`W+Kgqu>[U/H?aj('+42'`cqerVuNi495-U*rlfO$ihUSr;YUQhuENP*!#d6#lr6MpAa@V"
    "_Z0</%fjHGdJrD0(]Y$Gao<Rco`#^-hu=f!ec-Tho)J1Y)?9d<'*&^H'EI.mr;Qs$p&>-pg&K(ln,Fj;ci5-gHN060[K!K3E;sJL"
    "4ojmJMuT%A9E6sMkPo2o.f^Cdq>YU<SH#JbnGc_mdf2T4.f`oU0`YP[1&oGs^Ak,3<<-A+T)Z_/*<4Ui+oo%N4obEZ`;c2)]E#_H"
    "P5]b-MZ13e%0>boh#FVZ!s*EAUAnp,3<5ZOkPsB<EWBGHao;JEZ2[#g!rlR+FT?^fr;SAL:&pX\\=9!(8qu<8g]`2@>jo<-rnc6f3"
    "4TKa,>6*me8cYgijo6A%B`FG\"rr3!!+ooR]\\c2j62?3j[pA`87gA`f+_>bSX)?@JMeGm/\\\"p!0PU&R7U>QF^%e,RGfQ2`<6+oo(O"
    "1&qU\\*<9IHCAsP\"=oe<sir<0^ao=p4A,s7A^Af,PS,X?+GQ4]CV>npAG5t;9&-25\"K`=UD#lp_\"&HJ'rqu>4HB`E>XWrE2%q>YgA"
    "bl?`'PQ-[D;ZYkWd/Wk?WrJOf/cQ\"Squ9@ilMm^]FoWN_?i[G2#ln62<<!a7+TOD#%ff6%`;_.a-3.`\\nc1HGkl9?:U]#uJV#U2h"
    "-3+VXir>JJGlKT\":&i$/Er[uqM#TO:f`/kgDZ@i[I/rd:8H@uS%felp3WJ=Ch>`uEWW72B&-1)W!WZj35QEM=V#R%c!<FkRCApL!"
    "AcS8!IK00D)?K^7MZE8H2ulMM4o[#3p&E;:5QK.1#6Bqdmf1<,?iYHOf`*#lkPk\\c$igA0:B3Z[7K;-Bo`&q2a8_Y/P5d?<)upuZ"
    "g&G+RrVt.B_uCMQ;ZA!Bm/Ih$XoE&78cVNb+ol?X'*-hf'*'*SV#YE6W;g]6_Z/Nn7K<Pk=9#H'C&f=U$31b?%0-h;h#@ocoD\\mm"
    "+TUg-0`W$jkPrX'$ih:JpAb-l*WQEFcN!S;cMuJq)?B7+/cb2:o`%hi)up!>&HDt7qZ!2f0*!9u!rrQ+2?3aXs8N6&cN!S;-NF8L"
    "\"99nObPqkKg&DQ_#QQ=Sr;R`:qu?\?hq#:R!k5P_f&ch%nS,]Mg\"TT;<AcDl5h#C.L+94V+0E?:s2uq>*[K*!$=9(A^rr36(XT9[J"
    "8H9n6mJjHke,LWmjSoVg*<:$Yj8MFHW;leq?i[5-9E;3pnc.nSgAW8q7/pctQN2X<5Q?B9:B1n+_uE@0[JrAiGlR^A/cVIB(BCiB"
    "NrS5@jSp(t$igV7kl:MZ#lsc#_>bPVhu>_;mJlGNm/Q#DjT##Tdf82(iW%g8#6=c'n,Fd9%05hrjo=lN$iokun,LW3-32*dkPl7s"
    "%058bp&F[al2Ltg'EB*Q&-12Z#lkV=k5XNB&HMk2rVuire,L<d)#spB(B>]\\(BEIp)ZTs?7fZ*\\-ihs#o`*eJh>^@Q3rjU-A,nmq"
    "(]Xa?2$!UT])TGDcMtWYeGfaRXT(B_(BB<k%fkGc4TO:;HN<d>PlK85!rsqR`;eZno)J@^\"9<rO>QE^^^AkJ<f`*Z+f`.!3#lsi%"
    "+oqWB:B+&h0*#A[F8uaM*WX=^jo=uQ*ru6=YlB:Snc)Ab\"99YH/c_7='**O_li.7kYQ*V^,lio)^&Ktj_>aQ:'`_tKg].3Pm/Pc="
    "0*.\"2-NG%bpA\\\"i'`]uhkPm^G0`WL!A,pcP('*=npAZ68qYrk^#lsPrs8El9df9:GFoX&nSc9`2=o\\s2-330-qYtjA#65/4EW>V0"
    "p\\tBsf)K.Y\"p\"Q#@K1iWW;m_7!<E-!D?(CP&-2\"qpA^`aRK-areG^!YaT%q5]`/B?ec,aPn,LW3\\c;@&qYsFnn,N@d;ZP5FKE!V*"
    "K)[A%_>im%ec.E*ir:S1Y5c`G#QXMso`(K^>6\"a*JH*7]PQ/f*G5q78MZ;'(\"9;g0,lfb%+T[r1S,\\9D0E<3qIfBrZF9%0tVuNar"
    "c2`Ls[/[c;g&FqM\"TTYFEWCjoR/c=L\"TWWBWrI;D*rsmlTE!XF;uh%?<rbDc@fReTAcG7$=9(#S62hDq,QDZ]ZN&VXK`Ek.jo;:["
    "1'#)hE;stZ;ZJQQ;ukkV`;_Fi1'$J:2ZV##Y5lE=dJjRS_>ch%\"9:+U)$&+brr9k8(]Y!F2$!RT\"T[]bRK\"?/70#4GmJleX=TJ@!"
    "jo='7q#;64mJeX<m/KNTFT:q30`VFY,6/nfErc(:'EIt/<<(>F_Z(8Lmf2YR.fd`la8a6\\_#G/MA,uB(fDd&qbl>cboDc/s:B:Fp"
    "m/Q5J;#nuC6NAG5\\Gt[j=9&m4qu>+E!<>1]q>V62o)J=]*!#@*eGo\";5QDZ%\"9@ulqu9Fl#lo_^Sc9c4NrKjp+TUa+\"TTkLGQ@.2"
    "p]&S>pAZ<:g&Ei.PQ9qI3rfck_#U81GlKAr$N\\o[3<0Qie,V<*]Di*9-ib4d!<C=CDZC4Hp\\uT@FoW3WV#PZ=4oaC>h#P:kT`Dn/"
    "ScEF(])Pe2jSr]i;#nf>+93&TUAk5o)#o?kL&VAX>6)nI6N@Al!!!$\">6%7rcMoj(h#EN;TE&m17fXk95la1M4oj47IK9!>%fken"
    "#lcUZ56(lf^]*U\"f)Iu8'``:Sa8]3@e,P4'OT.fN/cPnQ)uos=jo;C]U&X9TM#TC6;?3s$'*''Sg&LjIpAZN@qu<Jlp]&J;^AelI"
    "X8fO+AcMl4ao@8!^An!.?N:K7ZiE8ifDtRD(]_JR%04`S[f>\"Z#6<9RpA`kH*<=gn*!\"FegAgU@aT%b0q#A&-oD^0<+oj\"kjo99!"
    "kPqR^V>gPr(BCT;iVs#\\1'\"ue]Dj,VH3!sE&caQbj8TPg^&K;W`rF$YM?#7/.KH(?U]1i)B)qf.aoB3W%KIXP3rffl`rN+=AH)`3"
    "M#XsaOoNo2\"ono/])NZK<r`X/d/WV870)cUVZ3=hh>[f^RfDIK&HKlO/HF#p,QL12g&E8sf)MuSb5_#3?2krGrr7TM#ll@R_Z(q_"
    "pAameh#F>PVuL-(df0@K_>j!()ZZc8%KQ2%B`I/nSc8fmm/Z;KLB'75TE!OC&HERH(B7/11B@j`'`_;8V>i^YC&]db#lpb#JH-;_"
    "K)k]H;#`TWl2D(i.KLOhpA\\G!V#PK9T)`:!Sc?2!o`%>[\"Tc^EN;p!Z56*J=p&Ah-kPqCYaoAsR(B7>66NH0HNW,RM@/p?0_uC;K"
    "?3!e%/HCA%G5m9sSGo,[blH,jCB1=5`W+rt/HBYg=oZ><p]!qf^ASQB.KJi8Z2^-jeGh0%nc'=(\\,Qs=IfRpr<<(\\P\"p!6R5QDl,"
    "LB$oHnGfEd\"TXAY1B9lE#6<BUa8aQfjSp%s56*_DoD`k3_#Hh&df63F?iM&F_Z,i\"%KT`59`O5SErXhm.0(Rmh>bRr1&sH;fDf\"S"
    ",62EX\\c;@&\"TS`,)ZUQPg]+#J\"99hM)us.B&-1YgnGgi7+TT[bec.*\"m/JR9T)ZV+;?6Ik=9-SF&c`OEj8\\]Mir?[k/HFE'rr8ns"
    "3rgH)AcU`g,QQd&!<A5^c2YQY`r?#=m/Q,GBEIAs%feBc-NFYW1&r[%?3%M8ec-'Y$NMCO1]W=3C]IrF!W_onL]H0/li1u*YQ#(4"
    "%0-A.YQ#OA8cX;=(B=F8,lkm`1B8s+eGfsX,lmQ:nc(*>/caT)<WKB(9`W!/iW$@dhZ*'E_>e9MjSq@C1'#JsHiM@j.KEHKFT;pP"
    ",QQ*hl2J[%hYm`[(''m)/-&!;(]Z/h0*&rjI/ms]ZN-Nra8ZeQK`B$kkPrI$df3hXec4\"rG5l(Qd/V8gU]2#-]`@?tMZD$$p\\u-3"
    "ErU1[7KCX3('%nF=9'rROoWu3!s$4<!rkglJ,flT%0/ZoXT%bimf+%&e,ZQL%03@,+TNS`\\,XDHHiPMn\\c3ZMZN#IUrVqEKo)CHF"
    "%KK'#[K\"bV)#u&bmf0s\")uuo:&-2J)[f<u>cMo!eGQ6Ft[f6[7(BCoCSc@4>hu=8gf)HKbgA_T^bPrU`+92KD\"T\\E!>6&(3R/d`t"
    "K`;AZX8`n7YQ#aG7fWPi>Q>N>l2O?U6i[f!qu6m$4ojgH>QE=SB)o198HA&U-3.o_h>d0J$in0FnGc;bh#@f`#lkG8RK.d:%KPnr"
    "dJoC1aT1Q)_>cFo.0)4*Erb>%_#L51s8Qm8p&Fmg3<8[N_uIs\\i;[Woo)E2\"0*'2q$NLe>p&A\\)PQ:X]YlH9S2ujfrE<,_4n,MGJ"
    "?NBNo*WQuVWW5'[c2UK<#65D;LB#j)ec.l7YlEV\\.fe9&'EIJ!%KNp;q#;T>0`W?s+oqH=jo:kOg]-sH2ZOEi(B>]\\?2k63)?>Kl"
    "UAlA:I/jTSMZ;T7b5ZD\\6NH$D;ZQ@f0`^)1k5X39g]-+0MZDc:jo1MF[f76G&cghhrr7*@aT!%Vb5[G$:]RKp6NCd\"7fWVk_#OfB"
    "\\,Qa7?3#-J3rhSI('%eDpA\\M\"ZMpKrK)bfLo`#p3;?0u&VZ2>MJH.h5;ZN6cN<#.A;ZR^8WrIMI!rtIaQiE'F3WTfm!<@lSj8e$:"
    "'*(u3rVnVQ>lQ&L\"T[W`:B4f'-NN6-^&PhHci44M$iiWp%KLVNRK\"E1X8`/\"i;]q[#66X^\\,Wu=#66\"LFoQ7X-NFAOkl7ab&-1tp"
    "e,T=FYl>L>li9$GGQ>b`.faMg#QWc^kPkS`I/jo\\#lk).C&g6oL&\\1Qf)M]Kk5V[c,la_@mJeg>nc'd5BE7W(*rsLa^&Q=VmJe7."
    "=T?&6*<>[1^&MRC:&iT?gAf@rfDdi2dJl''!s%`g)#tZWc2\\1O7K<eri;Y&&\"TUsk`rA4&Sc?e3Q2b@o\\,c@)SH%OIK)buR_Z+TT"
    "iW%I.cN$-/+TMlK$3/6L\"96sPkl9970E<3q_>c7j2ZT?I.feK,Rf6gt?N2JT;?.=0EW?IIbl:'2<rf]/70\"D/jSo8]d/S:g56);r"
    "I/e<hhZ)pA494%6@fI2Dm/I_!g](LY1]Rsah#AAo2?<.E(BB$df`/)RPQ*lI&c`IC/caH%8cUXI'`^,ldJrA/#QMdCEW8u;5QCof"
    "#6588GQ3*jf`/_d])WBAJH-Sf;?+`;n,L3&ec+>(l2P8oK`<M$)#dD4\"9;X*.0)g:ec2rT<<2%Y1&rs-U]3=SiW,nUhu9DNDZ@`W"
    "\\,[lV:]Bb]6NJV9iVt8(2#iC3huBt\\i;^t\"^]6IpfDd].h#H\"+XoP!m-3'//(B@_@\"TTqN3rkZKaT!4[#QRm*mf0Bg8cNo5VuP6G"
    ">l`^\\a8^A`)uhYm2#f`>WW9(\"a8a?_2uq\\4%KH2&a8ZVLGlMa`!<<l8q#>X>_#FQ<rVuNiZ2`MWVZ1H3WW0m9GlM1P!!(XN^&XGu"
    "huC^r'`de'M>pr^)ure8C]LX;_uMOmTDo2t)?;>hmf.&%rVnt[@K9R24T>K_b5\\XE<WI1?n,Lf8qYsFnWW.qXQ2XY](B@_AHN;Xs"
    "UB#?8(B>!H^].R>NW2`Rli0ZYD#pU8M#r\\;Z2^U!iVsDg0`XuL&HT!3ao=^.&cX?]6ib('-NH[;$ijB0bPt]FRfEEf#QR$g`;]l="
    "o)G*W('\"pHci7&HrVt[Q)?A.a,llNrqu9Rq(BE+f!<<*\">6$5T*rtU+b5^r18HAbimf.k<'EARC63,(,+ok.6,lg11G5r6Ug]+__"
    "ec5.=\"TTMB#lju+B*.l.rr42C,l_f`>600Q5lb!eMuFk#LB%&K)ZPWn6NAh>JGo`Q(B?DpeGj([)Z]X6=9&U,N<!_oIfXNgOT9_."
    "huI*alMgGU(')V[f`\"VGq>[o&<<$/&#QX8m!<ASfjT#8[q>;341]OHT#6:_'A,[eTFT=H$,QMuh$NA0KpAo:7\"TVR'%0%dWfDcci"
    "1B=QWU]9<QrVuot;?.j?'ECW'3WS:Aq#BLVjSp_1mf.S4GlK2mmf.D/-NN0+*WWAC2?:l!i;XVo\\c;[/XoHWF$34'*-ic^:<WLMH"
    "P5s)3:B)(0ir@I,h>^=Pi;XGjKE1TCE;qKi!s%rm.KIZloD_qmir@^2b5`mi`;_[nkl=Q\\VZ6Jl,QPg`?N<^u!rskPq>Xb$/c[j1"
    "%KL&?#lnfA$NR@0'EI(kkl:8TbPqhJEW?gTGlZIrjT\"9?s8P%Y!<4tW2ulSN0E;[bp]8\\?<WVmnAcUlk[/V]X?iX\"'*rs4WN;o.C"
    "Y5a7W?i\\1GQN2L8&ccGBVuJ\"Bg&DWa*<>F*\"9@rk.KI<b.f_7'd/S^t4oj^EkPtGZC]MERHiIUV*rtp4dJlZ8.f^1^\"or36-NF5K"
    "r;WesoD^`LGQ8Z_Ducg:*WQoT5lg9O^&J07TDoT*WrEV1]`@d+aT(f1ec=_0df2E0IfKuZ/H<3ZXoE_I\\,Y^mW;fTm]`8083<7k5"
    "]DfGC!<=qV/-+6\"b5W%S+93;Z`rBTMbQ&jfC]Mi_P5k+QY5d;Wo`%G^m/I.fjT\"3=!!$L/8H@?A_Z.CM3<'0`Hi;\"bOo9\"pF9(P*"
    "/H7g4KE-l/=9)J*<WC>E@fWS1`;bo!M#RMVBE4h-!<CLHRfEEf3r]op0`VdcqZ#%EmJdq%i;]MNf`)WcfDg=\"ZiC%)g]*rJiW&rX"
    "[Jt\"A1]WjA!!%$>h>d0Jdf8t>iW&!=+9:L&4TIkM$N[R5;?'>jFTCb-ec45#\\c5>'rr;Ed_uD7f4oa^Fq>]+IT`,5t]`0,S\"p*$L"
    "ci8%fUAn^'TE\"Tao`.;Yd/V)bhZ$7L3rkNF+TJJA.KJi8I/g\\U#QOl*;ZI7,8cRoQ9E;O$huB2H)?AOl7f]prXT.;[*!#1%!!)!X"
    "s8T/\"!<:1@rrAGd[f=hVn,GQO'*+^*63%c$irB/]gAd*3G5keHr;Sq\\/-#DE\"98N(*!#C+D#\\GS#ll+K49-E&>QF<oN;qi9W;kBI"
    "p&EVC+9:*p3<3jpl2M@rF9#DC_uIaVp&A=u1&rd(0`X053<8FG\"933;PlOqdTE%^eK)c#So`+I][/Z`uVZ6Yq'**O_-NH^<&HCG`"
    "WrGTi9E=/R&c`4<mJd[skPtS^!s%H_!!!o;3<1*#%fd%=o)B4#q#:[$qu>@L*rlQHs8NW1mJe1,'*-tjnGhDG(]a1-nGi%Ys8N?)"
    "&HM+r0E;=X)upfUbl9m-c2SX]-iif;&HLkkci4CRkPl4riVsr!&HEOG\"9AE#2?3s^k5U_IDZ;3e;#fYWIfSI-#QXl(e,RJgU&Xof"
    "!<CFGa8`:A\"T[Za+TO:ue,T\">r;TXp]`0&Sp&?KAhZ)I4*<>U/qYt^>2urRMb5_,6U&U)P8-$I*3rnFC*WU<_e,L*^8cY\"R_Z49J"
    "6i\\J4I/kYqk5PD]_>ia!+97,qg&M*P'`\\L>o)I\\Kci4g^m/I:jm/Q_X!<=&=$31nCq>V-/g]&/l$NL>1!WWr8iVtt>,ll!cg].3O"
    "-ihftj8\\KGo`*tO%KI@H#QXGq!!)!Xec4M+,QJ2PoD]U,lMpPWjo5\\g#6=Q!!W_Te63-r`4oiG!)?;5eo`#-rir@!sLArS!5QEG;"
    ";ZQapScCnR`rG0#4oede`rF?arVo@f3<1i7*rdSe'``@U>l_nEbQ#BX$33m&\\c9YL_u;Ck2ZPuA>l]ob[K)Nl;ZQ@fp]\"S#C]ASY"
    "g&H^)5lpc\\LB=.L$36%b!W_up+94D%klB?6$32FR!ri]0$imR4pAaO[kPlb,!rri3&c`dLrVn,CmJe()\"p!`a!<<N.5QDT#%KILL"
    "q>Um(s8VWh&HMk2+oogd-3+AQq#;33('+42+TUO%$31,-&cc5<'EGiHf`)lj*<>O-k5QD$kPt/R0E;mhmJkuAnc'X1qu>USdf7)^"
    "qu7**MZ?KPOT.WIjo6S+b5_/8WrF+?\\c5(ukl5#j^&NZ`0`WO#]Dq$nf)P=@!WWu99*#\"l1B<a@V>nI5+oq-4g&J5T#lk21)#t3J"
    "('\"jF)$$Q6'ED89]Dp7X3<.P/\\Gt^k0*(#3%fcY2$38*G'`dLuT`@:W!<=JI('#'LB)lTF.KB/AkPlt2\\Gls:Z2fOVli4Ts#lpe#"
    "j8e$8_#Hk(L&X+5K`?c+!<=/@a8]]Nh#JStBE7Q%E<&N0+TMQD5l_]$[f?@,8,q!;d/P9i2ZIUo[K!<-/c`WbC]N2h@fTR15l`\\@"
    "@0$'%'`WL[B)hu2I/b5fWW9m8K)i^eiW%X2`W*gTAH6ZL]`5_Gir9Vkq#<e`/-*rp;#o\\Wh#F8O`rB!<p\\tL![K!$%+TUs18HAG`"
    "%04QN?N9Bl1&q[^2urpW;uf2`,lls)+oiDZHiM.ds8UXL.0'GM*rr5=bQ\"^Eao;DB)#uJndJjFL[f?X5&HLkkiVtG/\"opmgpAYL#"
    "*!\"^mmJk<.!<D`krr;?b)uq#[$ih4H%fcb5$NLY:&HE[KoD]!p+TSqMdf9\"?r;R]9qZ#FPf`0q1#lr0K\"oohIq#;'/$ih@L#6<Z]"
    "])V:\"k5Y2U*<6HIj8\\!9j8T2]jo=lNoD\\djh#HjC$ip&%p]'+M0*(D>'*.D!CB/,Mf)P4=g&DWadf5.(!WYjn7K=D.j8TnqYQ+Y&"
    "rr9)\"])UI`+TT7V#6525dJkQo*rl9@l2Q;7)uplWM#[PV(]\\FQ%KO3B\"p!6S>QF9n,QKCr$ima9(]a:0ec-*ZS,Wfq70\",(-ibFk"
    "^Aljco`*_HcN!82,66$hir9#Z-3,@m*<7)[!W_on)ZTs?f`0q1\"T\\&lo)J^hnc's:n,EFhmf1r>#6<ibs8V?`rr3K/.00>H#lkS<"
    "g&D3UiVtY5,66a'#65hGpAapfnGiIes8Vur,llBn0E;L]a8bB'df0XS+TN5W+oi)Q^&['j0EBDujo>>[huBq]oDd2;FoUJ$@fS+\\"
    "\"9>b-b5]Q_^]1nF\\c9hPm/Q/H\"9:4XL&^uK:]T2Krr3f8U]2541&slG$ih^V/HE3Y0*\"TEX8cZ0T`:)QB`Q`a&HEdNp]#.3MZ9s]"
    "GlJ!KQ2iiDgAaqIZiU%'&-1/Y3<9$X!rrc1%fd+?.0(XonGi7_cMn1N*WYs7b5_28\"p\"Q#\"TY_*(B>*Kqu?3dq#C?n)ur5(0*![+"
    "$33?lkl:S\\jo=KC%KI\">/cZ\"Snc&[kdJqo\"nc/Ldp&G!j0E=$3$igb;ao<@]nc&Uio`+.T$NNElp&>O&!!)*[4TPH[EW@Ng[f7WR"
    "o)C';JH#cQYl@&j\"oroKl2Pr-LB(!JQN+Jqm/IRr%KN!u4oc]*p&G$kg&DK]4TH#n%fcS0?i]s#.KKAGp\\t<qf`0V(>QFd'8H9(t"
    "7fX/%`W$eUVZ5]Vb5WdgeGm2]XT'%93WI\"sAH3/>\\,X\\Pe,a4^;?0\\r+oa+o?iSIPOT3,qOoJnk<;r?e3ro*VcN*S9MZ@;g4oi7q"
    "8cZU*,65.PDu[QN8H9V.l2OHX3rWjo;uils$ijl>5lf:3NrYUJ!W\\2Zg&D'Pa8]?D_Z.(F8,mN-L]:6Oec2NHLB*nHBE*bfe,L-_"
    "TDq:Z/H?Fa\"onl.#lkD7k5Q4tlMpJUo`#X+!<Bk6q#C!dp]&\\A-NO&DkPt5T$ihdX#QP85*WXdkp&FX`#llj`\"p\"Z&'`cS[\"TT#4"
    "#QOi)irAuWnG`aok5XZF0)uC\\$NT&`o`$QED#ab?s8O,?/cZOb_#N^\"$ih=K(]YWXD>uEm5QLHVq#B1M#ls&eH2pP;r;Y:H%0.XQ"
    "aoIn2ci6',q#A>5\"TV!lp]%&hH3!R:df7&]rVgd9AcP7\"OoTq1HNC>M=9\"fjq>Up)7K5FL=9)+so)KL*NW3ns`rD>(-NM*bg&G^c"
    "EW7!Ync-T.TE$&6VZ3=hmJjToh#Au,&HE%9p\\ulH(]`q&+TM`IhZ#Y;\"9:jj3WK]k('\"mGiVs/`!WWi5!W_6['`d\\%'*.M$s8V$W"
    "rVlp!bPrF[]DiBAl2UV[s8No9$ior\"k5PM`)Z]@,)upNMm/In&gA_lf_uCYUhZ)[:,llNr`W*@G!!!K/pAa4Rir98a)Z\\js.0(.a"
    "rVtFJ'EH_a#QXo)!rr`0\"9@N_h#H+.jSoSfl2T]Anc.2?1]S3i&HL2Xjo6>$ir9)\\*<>='.KCXmnc'p9rr3Q1l2UY\\%KI^Rli/:3"
    "nGh>E&c`4<h>c.-o`+7W8-%WKZN'=lo)Adlkl27qi;Yb:-3&;k!s!'9QiE'G:]MX=!<?[1?3\"O9\\c6dN#QXSu$il=gir@!r+okgH"
    "m/MV9<<.=E,QN8mG5p(l]`5&5C&h97?N6&d$NI^;dJr#%%KHG-W;kfVQN5e?L]2DrJGs`lciD5g^&QX`ec:X.li1o'&-0-=kl9N>"
    "CB/nc!<<c5*rtj2^]3a%('#0O)ZU3F!<<o9g&D3U*rta/0E=NAp&G$kdJrS5f`1aHfDc`hnGa(#!!!?+gAgsJ.0/K0s8N*\"$3181"
    "'`\\gG-iiu@l2TcC)upoXrVuir`rG-\"s8V!V$io)_.feE*'*&F@&HL&Tr;SkZ#QW-L=TG/q)$\"FO,6([DXoK(7'`a3nPPpsM2?,B2"
    "li68MYQ1EtmJiaW5QCEVb5WL_ci:0J/-'VgHiHe?B)oOC`W+WkE;s/Cs8NN.'``jdIK2/(YQ+P#IfLDf1B:_]e,SY3SGs`4@K5']"
    "CB07mZ2d)hIK7=dSc9T.*WQ3@)#s^<d/WJ4])NEDh#Ai(kl2b*\"9A/qh>csD$iou#rVo4bbQ$#jmJe+*$NM.Hqu>(D<rgbM!<D3\\"
    "g]-U>pAaX^(B=[?&-+!V63-]Y&HM\\-+oqQ@$32LT\"oobG&c`^JlMh@ph>\\Annc/4\\<<1kT)up?H0EBf+(B=jDq#<e`&c_q4oDdqP"
    "!<D`k5613Q!s%NaqZ$*cm/I:j#lsDnp]'jb4okT^`W,$!g]&`'c2S.OjSono.0((_kPmsNrr;Bc'*&UE\"TU+Sn,FR3p](0k^]+oH"
    "\"TTA>b5WL_,le8Pj8])X*!#a5%KPhp1&r'ir;ZKjnGaU2rr36(iW%[4\"9A2rfDcWeh#HO:1][%Fp]'\"JfDd`/i;_O2*<7&ZgAgF;"
    "%KHS2*<=:_&-,-!7K<Pkl2U/Nh>c+,0`Wm-!<<l8/HEuon,F.'eGg6`'`ckccMuZ!m/Od!eGglr\"p\"]''EA::nc-o7\"9?@>,66^&"
    "2#pDPp\\u$0kl:>U,6/5Shu=\\so)I_Le,KCJe,M0'mJdau)Z]^6#lkeB&HLei\\GtjofDjt43<0Ee)ZTj<!!)utl2Lbanc/(X%KHY4"
    "2?<OP!!!$\"-iat^bl@A9(]YZYo)C3?4TO+6&chS('`\\F<jo=rPm/I1g,QR$-0)u(S>62YAd/We=G5kJ@&cfKB1]ONUYQ\"Y(W;jF/"
    "&HMY,;?5,E&HJg2#ls`\"qu7f>WrE;(gAd!/oD\\dj)?>*`g&=29EW;1$#loPW<rb_j2un@+^B!?pGQ-=rS,Lk:hZ\"&cjo<g0J,cYN"
    "8,o[j(][D556+pf]Dt(pk5Q1s^&_XA$iiQm:B0nbN;qo;aoBojWrGlqI/]f>EWG\\1VZ>u\\1B;V!pA^fc8-&;^s8SPgD?'M4FT;CA"
    "*roCC(]I>5491cKoD]j3$ioSmh#O>Pjo<I&c2S^^!!&#Z_Z,Dl(&p`&HiH>1a8^elU&]68?2n[?$ih[UKE!Y+BE($nmJkuA=9+K`"
    "VuO(&M#bBm!!,[lli-YWT`Dn.B`CR&H2r[![K*K11&qX]a8]3@PlP\\$F9#;@8cXVGh#BS=<re<^o)I2=$NNHlP5dTDK)ZPcblGW]"
    "3WP9A_uRpZj8[X/MuUite,TIJ<WM(YD?'h@+TSnLIK/=,J,i=D*<8%u@fYfoZ2ak(m/It(ErU%X>6)S@:]Nf^3<53Aq>X7kPlEH<"
    "d/OCP9`I`ajo:>?%01\\R`rLbl&-1Se(]`q%DuWH1#ln`@FoO<!%fd.@$31G3?N=F5e,QTNG6!<so)H/uq#5X@9`R]a0`W$j5Q@V\\"
    "$ilq#h#I9On,F^71&qLY+9;?>o)Bp7k5XuOh>[KU+TN;Y!s%Tcq>]XXoDcT*k5XWEbl?r-&c`1;p&EkJrVo:ddf0dWli.:lp&><u"
    "lMp_\\gAfk+,QIrIh>b@lqu=k>+9:g/63%f%hZ*0Hf)OY-g]%Z^m/Q)Fp](0kqYqB4+oak/\"op1S*rtg1YQ#(41]RLU3<56BcN'L8"
    "p&?6:cN!Y=!!(UMc2ZW\"j8\\WK(BE_\";#ge$%0-k<O8jh4p&@&Q+TUp049,rn(B=jDo`+.T!s%<^!<=8CL&^66nGa1&`W,9()?Bg;"
    "0EChH5Q:leW;e@Js8URJJcOC%-32p&n,FU4XT.eir;Z<ehuEWS`;]u@+TV!2qu8/HfDccipAY3p1]SHp$32%G$igP5hu>J4+92iN"
    "p&Fsi'`]N[kPktkcMuZ!#lk21\"T[oho`#*q)Z]^6,6.oJo)B4#$ihUS%KH\\5o)Aak$ii$_#QWf_!!\"qXh>bq'%KM=ba8[@a[Jtm["
    "i;Xo\"SH*g40E1#3MZ6TT0*\"uOB)cNEP5hril2D.m63,g@:]P>3ZN#\"G+95aKB`PO?!W\\qpcMqMW1]UMU-NG=j0*$%n:&p(LZ2dGr"
    "HN960p&?08])S)r3<,rWs8LXM?N:lBoDedhc2V2P6NBj\\e,R>c\"oq0ocN!,.^]21N!!)NghZ)F3m/It(qu97gqYpWtmJe@1qZ#j\\"
    ")$!P7&HLnlrr;Zko)BI*-ib7fmJd=i)#tWV$NLh?qZ$Nom/QST$ioo!0*\"B?!WWH*%05Ymo`#6u<<27_dJr,(#6587g]%EW#673n"
    "%06G.9E,k/!<C%;.f]SM_>oMohZ!WWG6!R$`;`\"\"`;^8Hn,F1(490I&X8g*;!!'\\3[/]4e[Js8,lMiaBhZ#/-\\,RoXWW,]n@/hJP"
    "gAg=8!rr`0)?;_s)$#m$!W^mQ\"opacP5oY(q>YR:ci4sb0`]Q\"U&VY&SH/Nd-iif;g]&i*.fcsV&-,T.%0-n=70*/`\"on`*o`*hK"
    ",le)K1&qLYhZ#,,qu7rBcMnX[ao;kO`rGE*#6;X@k5XlL#QXl(#lsf$gAgI<8,tIHh#Ai(qZ$?j%fl5$%KQA*#QX>n$inHM3rh&:"
    "l2U/N!<<i7hZ#5/(]Y6Ml2M7o`;cD.[K&u$YlDT?>6!pg&HKfLDZ29g)ZYlu3WI%tk5SE]8H:+<QiK/I5QF.ONrKmq$3A'EQN1\\!"
    "6NB[Yp]'IWjo8]g@fQl:1][CP'EB?XS,YJKi;ggt*<>+!+TR>u(]`b\"WrGor@K8Ok?3\":3#Q['g=9*mP>6'Q]n,MqX`W&R1#6<W\\"
    "-ig(D;?24H)ZLTRpA]47f)PRG6ibm>\"p!?WG5h[Fp\\uQ?hZ*NR70#aVq>UNs3rndMblHu-U]563^Agq.:]DU=,QQ[#M?#F4mf/^T"
    "`W\"]n,le)KnGh&=nGfiph#@`^j8WTh\"99VDq#:g(k5M4W7fetVjSuUe^AfAW3rjj3#lfPWDZ:^Wo`)i0)?B(&:B98Oqu>s^nGh)>"
    "pAZH>cN!kC*WW8@]`5qMAcQWH_u:YV[f<l;qYr2K49/Ob3WP3?_#WQrA,c6&a8P<'dJr)'1]Xua@/nCL:B.X\"$ii-bC&i__lN#uF"
    "oDe%Sq#E/NlMb`&0EB`)XoDT(a8cAC=oYZ*g]-U?5lmYYOT6p4Sc:);'*$tjRK!Nm?iM#F6NFFlF8tY,h>[ZZ`r=`mAH0=B>l]ia"
    ")us.C;ZL/(RK:,%h>j2K1&s64*WZQI;#kG363+.fe,Rns?ia:.2?9QRJcJ\"8/,rHH490p3b5^8s_#Mpa(B=jDk5W!l2?%Ur-ib+b"
    "1]Z;1:B:Co!rrB&M#Yd#a8b3\"iVth9R/_^:4TOaH)ur>*j8eWJ7KD9Equ>1GMuPg<3WGuWp&BI@.0+Gg3rgB'#QP54huETRm/MqB"
    "Y5eD!5QL6Ph#@NX/H6Oe@fS+]*<6KJdJq;fp]!2QkPkhgW;lbpmf0Zoo)I_LoD]g24obWajo99\"bl?ArhuE!Amf2DKo)Adlrr45D"
    "'EBfe)$'U7^Ams-q>VfBkl2Y'h#G_#m/I(dqZ#OS^An-21B@CRh>c+,mf3=el2UMX(]Z2h/-$Leo)InQm/J1.k5QS)5l_2kqu8&E"
    "GlYMW-NLdYnGa.%8c\\eh`rGN-#QPeD.0*iX.fa#Y*!\"[l.0'VRNW@3%dJkp$iW!ltXT/n4bPr^cbQ%M?G5qpL]`4f-o)E_1aT!\"U"
    "@/puAT`;G\"&cbQ)RfCh92ZVq=3<8[N\"9<$5T`Dk-YlH6R%fl,!oDdnO!WYXh!W^LFli6YX,60=r'EAC=)#tHQr;ZTm/cZ[f63%Gp"
    "1'$84p\\u?9,66m+!rrW-p\\t6ooDe@\\qZ\"nA#6<?T&HE(:o)Bj5q>^Ho$ih%Cqu7`<2ZO*`li.b$p\\t[&mJl_V\"9A5s&HM%p!rrK)"
    "\"TS]+a8bc1nGaU2k5Q\"n<<*F-/-$\"Wi;_F/o)D5\\+TV9:q>]+If`*E$Sc9u95QLTZZ2a+h^]/Z]\"98r4>6$Y`0ECG=T`6bHS,`6_"
    "i;`!?&ca$Sr;R]9ir;.A0*!=!7KAhUnc&dnZMuc^$ih.F6NAJ6\\,REJ#QPJ;!<E#ss8N]33rg6#[f>dqmf*Ik!s&B$63.&c(]XgA"
    "#lsMqTDpVGs8O>E$31>3$io_qf)G^MrVo:dq#;Q=3<0Wk)$&7f2#n'c0*!=!rVuWlbPrpi\"TT;<o)J+W$ip2)eGfRM4obT`q>UNs"
    "ir@1$o`&(phZ)d=0`VCXhZ\"VsNW6<`qu>+E%KOlU0*%gJ7KBjrT)\\QbN;mMipA`kH[/^.*8H<,ur;TRmeGkX1aoD)7+oo%Nn,Eq!"
    "3<7M-JcF^/&cf]Hs8OqV#lk\\?`W%[neGk1%<</<br;WbrXT-fM4TOmLNrK7_rVtaS8cTV,U&aEW^&QpgP5hfe!WX;B#QWKVg].-M"
    "#QWETc2[;5o`*\\Gc2[_A(]`n%,67cDs8UmS\"onu1mJl&C4okQ]k5W^++oj_*56)Z')ZU3F\"9>_,qZ$'b'EJ\"0$ih%C56)K\"g&KS%"
    "df9%@hZ\"f#9*\"nip&@2Us8OGHhu=Mnli/^?2uki:(]Xa?(]^oB:&r*0;#`-J#QRKt9E8r1SH&<_.0.9c$NN-d8cY%Te,R>cbl@\\B"
    "p]\".ll2PDs0EA-Q$NU5,`W$8FAcPg2U]AU<1][FQ#QOr,#QT>S/HD:?\?iW:i\"99hMJ,^Piir;^QD#_0J.0+&^a8[UhciE&)D#XqE"
    ";ZIp?]`(e.AH0pR$NM\"D&-/F)JcK'U^&KM]V?!k#!!11@TDpGB+TTadgAbCW2#qt&<WL8BScICB/cZ\"S561Z^ir1,%m/PZ:q>WAR"
    "I/b>ieGmnq>5pM]*Wc<@D?%'Eli.q)M?#%)mf.)'IK6VPY5b*ohZ'8ID?,t&NW<GdE<*WNfDi#RiW&WO?i[n@4TM8WBE+Y)'`b97"
    "mf1K1#QOo+\\Gm!=YlEJXY5`A>cMn\"I-NHR8nc/=_7f]prd/X:LX8agPi;_L1+o`M^&-/1!>lZDUn,J1CY5ZWEh#@W[mf1E/rr6^4"
    "d/P'ceGhc6XoBUD63'\"Gi;Ut#(]YKToDdMDmJd4fjSpA'bl?Gts8URJ[JqiZ#QVmE0*(G?%fjEFf)I6#o)B!rqu7H4*WQ?Ds8O>E"
    "jo6S+%fcq:f`1(51&qX]qZ$$aq>VfB(]YHS'*.%lmf2VQ-32?knG`[ml2T]A\"oo#2*!#.$*WXFaeGguu%fct;mJgi!N;u0C6NGR7"
    "Er\\?'#6<EV:B*6Qm/JI6&-+Tg/c[m3W;hDKg&Er1#QS02df8q=m/QeZqYpQr/-(;%V#TKT$NP2Io)AakgAh-O7fY7D9*!rN$ih.F"
    "N<&VNrr;Ng/,okT-ih-abl9*lS,`'Z0EC;9;ZK/ba8b6#561EW$NL/,i;XJk)ur5(*rsUdq#:U\"l2M+k\"T\\H\",6/ke!s%K`rVu*]"
    "rVm0(/-,_M%KHP1%0.jXs8Nr:*<6NK'`]HYkPkkhh#GUuq#;*0%fj*=o)J4Zn,N7ap\\tm,l2M:p6ic!AkPtJ[<<*O0iW&?G\"99PE"
    "rVmZ6nc(EFbQ%/4_#OQ;_Z*C1mf7>-A,kQgdJpo[JH.k5rr6F-])PP++95sP2ZWIL0*$:t5QK(/!WX_N[/]Rp$NL2-,6/5T=9&@%"
    "nc/+Ymf+m>3WCu:hu?@L+TOA\",m*$)GlddA.00#?bPrmhL&bEXrr79B;u^q>L]<>6i;Yn>ir9;b$39o%$ip>-aT!=^kPlJ$'EIe*"
    "*rm/YnGhYNgA_]a,6/GYpAamelMgnc%0.@Jqu6]thZ!r`nGhtWj8Tbm.0(=fpAa:TkPsiI.0'VRc2Zf'%fkemq#;cCli6h]s8Ni7"
    "g&D'Q!rsPGkPsH>&HE:@kl2\\(nGeaQq#<kb!s$1;QN&E7h#I-K)ZW_8;?2j[h#HmD56)T%\"TYt1IK2h;p&Ae-VuQ_q1&qLXec4k5"
    "f)OD&8-$*unGe@G0`V:U`W,3&@fY<ali4m&Z2]7Po`)H$qu?-b5lc93p&>O&bQ\"sL7fWqtlMhq+XoC9Z!<DTgpAa.Pj8\\oS&HMD%"
    "mJlSR!<DEbs8VNe56)Z'nc/7]iW$Lhq#AkD('+42oDe(T'`d\\%!s%<[\\Gm6Cjo5>]9`X2Q-NNuBli6\\Yo)B7$$NLA2)?:!B_>ia!"
    "jT\"WIli.n(%KHV3qu7rBnGaF-#QW`]-33i@3<8RK+92`K;ubqY'*.\"kmJf0H63-<O#6;75L&\\gc[/VNSAcMW,+oinhgAb(PMuW/D"
    "c2Y<Ro`%ql#66+N!<=>El2T33SH)1\\#QPG:!<=AFdf66F^&JH?=oVe.RK$^qXT6!5RK)jXOoY=Xhu@]rY5dkgYQ-EY@fY]j+o`ni"
    "'`ZkdqYp^!'EAmKqu>m[mJf-G+9:!m%flG**rl`Mli.+g#lk83!s&?#!rsqRf)I9$r;Xh;\"9?pNli-qbi;`EK!s&&p%KIjVkl1bc"
    "dJjXU%0/9dli5uE:B3-M'`e44*<7Sip&G'lrr;or,lm!**!#=)o`)8tqu7B2pAa(NM#]F6#QRNuhuDg<a8ZqUe,S>*h>b:jC]LjC"
    "pA^BW+oqH=@K2VnFT<?\\%ff3%(]Yrab5\\jL!<<Q/$NTi!i;a2b-NGOog&D?Ybl?Ar(]Z;j3WT-Yjo:eLY5llJ[/\\PRf)M*:&-1Gb"
    ".f`fSp&?$4qZ#m]F9!0Yk5X6:%0-Y6%fl8%o)JOc)$&[r-iic:)?;Yqj8Tbm1]T?4jo=<>f)HB`%fcb5ir9tus8NN.,6/#Ms8VZi"
    "l2TQ=l2M1m+93/W)?:`W)Z\\mtfDk4;2$!(Eo)A[i!<CjR'EHP\\f`0Y)0)u\"Q5lg][bl7hH+TUU'('\"X@*<=4]U],fDK)^f/('$Dr"
    "'`\\gHIfKfTg]%W]WW9R/oDnO`$35,IaT$\\g\"TVI#.faen+TSSD])_:!C]FY>?3&.Jjo-\"q\\c:Lcir;@G62sUYq#@/i?2lY[^]E?m"
    "EW<-?`;_ar<rcD(%01SPK)iC\\gAe)O)?@5EQN1FoZiDNSm/I%c(BF71rVu!Zg&LaF\"ookJ\"ouR@qu?Zqp\\tU$%0-V5kPkS`rr;ip"
    "/HEll&-)t9*WX7\\q>VcA%05ks#6<uf\"TT_H.KBMM4ocB!li591o`#!nrr3K/!!)<ai;X\\qo`#j1#QXSu*WZ-<b5VPD7KEDen,EOk"
    "rr;!XN<%c6WW.JK;?6[q4TP!N2ZVh:\"os#N@fT(#e,M`7nGi1]qu;NQ6icTRkl4`bcMmqG2up\\n.0/?,W;d\\7huCdtp]\"\\&irAuW"
    "VuQSmI/ki!U&Z#1jT##T7KDNLE</N/$in3F!WWQ-2?;#%!<CpTg&M$NU&P>t,QRE8&HLeidf2W6qZ$$arr3Z4nc.;Br;R-)o)Jai"
    "*<7Vj$32[YkPscG-ia\\V`W$>Hnc(0@\"98f0n,M,A.0/0')#tcZ\"9:F^^Ams-&c`.:%KQ8'rr:UMjT#&U,lfLs!<<i7$NM:L*!#^4"
    "%KHP1&HE+;i;`ZR&-+$Wn,Et\"70#CL0`Mmf*WTUK_uDq#L&bQZg&K4pj8[C'^B!Qu`rBNKjo7+;YlE)M2?<XSR/\\l@[/aD1;?6Om"
    "-ii9,/-$\"W@fR5Dk5YJ]5Q;5p%KI7E@fI_S^&NBX3<7q8JcOF&7KAAI=TC>[5lgHT)?7bX-3,Rp<<#hrE<)@*(B=L:)ZUZS('+42"
    "!<Din%0-h;n,M\\Q*rs(Uqu6d!!W_E`(]`n%lMgkb8,rho\"99&7f`)3W&HFHa]Di3<f`*Z+0`VFY-3+,Jo)JF`m/QVU,65mdc2Zu,"
    "gA`Dup]%i)qZ#1IrVoCgrVtRN)upEJpAZB<ci<80s8NE+70\"n>])QsS>6\"p/3<0Qi(BEOrX8a7AXoB\"6mf+%&q#;fD('(K:W;mh:"
    "/ca&ocMnUZ$il=g'`bZAl2TT>.f]SM3<6>b0*!j0-336/;ulXlV?#HPU]8gCg&ITBo`$?\?C]K.gAH3GFn,LB,'*-hf+95=?8cKY."
    "dJk<h,6/M[%fkAa'*&19*<72^ZMtI9!s#\\-5QDc(kl2.noD]I(\"TUaep&E27nGa\"!3WK`l-3,\\!huD=.+9;!4+9:X*('\"X@$31&+"
    "&-)t9hu=2e(]`b!rr::D)$':.f`*Q(m/QeZ&HF?^dJs(CkPm:;('*Cpk5PG^!<DfmPQ(4SSc9Z/oDm2:('&@V$il.bi;Xbsd/ZK5"
    "MZ8P5]`1q2)Z[JL,laV=;uj<*Zi@$)f)PXI:&l=8GQ6:q`rO6]m/Mh@/HGGC9E=S^\\c9_M('#Z],66g)#lpn'4oa::&HUPadJs.E"
    "m/JU:9E8E!=TB9=S,`WklMl&.li/sF/HG>@'EA=;rr;ip)ZU`Ua8br7&HE7?\"opR^YlF%h2?50++ohoLjT\"ZJ)up!>+ohoL\"TTMB"
    "kPs]E)Z\\Li#lkS<p]'OY+92`Kp&>@!#QPM<f`1UDpAadbhu<]W)Z]g9,66g)'EBcds8NN.6N@o&$38o^jo5;\\irD%=\\c3cPo)I/<"
    "ErYV.^&JWD5QE#/\"TT5:mJhS6,6/5S6NA/-r;]\"]q>ZTXgAh0P7KDTNhuD=.[/Z]s]`/!4\"9;g/nc.ePR/[g\"IfMY4FT>/95QG9n"
    "rr;lq\"p\"/m<</Til2Sd'&HKNEBE7N$OT3K%\"992;*rmD`('(oFg&L(3UAlkIY5m#NC]FP;;#e6-')t`-*<=srlMcA:=oeO$l2SKt"
    "%flP-o`*JA/H?7\\,6:I<9`TS@_>e!F#lq1.e,BaU\\Gm9D$3*Kqp]!MYT)XoPdf0@KE<')?H2jrHhZ(h\"g&LpLD#S>P=TJ6sqZ$Hm"
    "AH2N+2ZO*`FT:k1IfIOjHN;(cr;Z$]RK!m\"&-!aP!<CmS;ZAi[XoEA@f`-g./-%C)/-,#9,ll'e)ZU]TfDc!SUApMZjo:,:nc&am"
    "I/rp>*rg]ie,R\\m-34)G>6$edKE0m/KE'd.n,KKg=8s]Mf`/Vag&MN]&-2+tf`-R'irGVMWW41BFT6+V!<=,?9E6pM])J`0+ok\"2"
    "m/O'b!!%BHbl9m,]`4r1&-1ekJ,i@FiW!Tkj8V%<;Z?atRK!Qn])F>_n,KBe@/puAOoGF^q>X_\"*<>U/>6(#jW;t$=fDi)U_#FW>"
    "9E;R&i;XetjT#Yg=odX`9`RQ]6N@Srr;[6+1B3\"-l2UDURK,JN\"oqR%huC(`q#B=Q:B*'LB`LO#WrG9`VZ8.GeGh]3q#C6kq#7>p"
    "p]\"Ft)$'\"'V>hnCo`#[,&HF]hZi.E6!s!BAIK<s[#QRNuk5XH?IK7^ph#@KWh#Fk_3<22B+TYLAPQ6\"0G6$t/MuQWR,69q-j8S]M"
    "ao@;!K`ES&ec'dmI/XTS4of3p'E;299*$RDRf>SP+938Y[/nMOn,LT3eGhW256'jGMu][Sf)GLDNW1R1^Ag%j2ua]p\"9<3:A,sLH"
    "*<;f6nGX+%]DlgK'`ckc>5orNAGpEG3WTZiqZ%W:C]B\\\"VZ5QRAH;6\"B`Fh-lN!OV*WUWh`;dLM\\c5%t)Z]%\"!<)']RK0&]H2tk_"
    "p&Fsi)?9g=2?71dH3!mCn,FI0,QNMu!!#^ncMn:Q^&ML@QiA$*qu<Ai[Jp=/+94P)OT:%6ir:k9]Dl(8TE*@?;#Ue%_>rd!b5ag."
    "Q2ei(kPl\"lPQ:U\\OT8>\\$ih=K+oj@uLAr+km/M2-&c`LD]D^Ia6NF1ep&BRB*rlQH&-2b1.KG\\5@fZK-g&LL?ci<tD*<CBbmf2t["
    "4TK<u!rsAB`W(Gf[JsY8n,HerAcReikl5&kV#LSujo:MF#ljJqRfH+]1]SNrQiC@l@0#Ql8,ojoUAr14o)App'EB*QXoI\\dHN,;l"
    "pA`nI*WY=&/HBPcnc+pT)?:o\\RfElt-NJ\\t7K>=HVZ6VpM#XCQec-oqi;_F/2?8X7i;[Tle,Osu\\,R0Ckl.FZ)#ul#(B?l(\\c;$r"
    "TE%1W\"T[Q^+TX4rirAoU8-%`NA,mPK)uuf7HN.XY-31s_m/Lf#-3-71Sc@.<hZ(7gp&EkKHiUJNi;Xht2ul>H-NMs%(]Y'H3WN.["
    "e,S_5QN-d\\*WS(us8N?)+TQff561'Mh>dNTO9)6[<WI^OEWC1\\5lWkFFT;.9N;nJ1*rlHEfDm9!rr54`@fWD+0`[^C56'gGV#SmC"
    "\\,aYNGlU)0KE(9;#6+Ds#QSiC.K4\\p/-((uF9)7=qYq`>]Dp4WiVuRO_Z(e[7/tp>eH!Vi3WFd3fDaA$ZMuWZj8VFD0`Vsg&HUPa"
    "nc(cQYlC0lK)^?#iW!Wm>Q847;#lFPaT:#n)?TU3+om2oa8X3\\D?)j#^&Rd*@/p]9gAcBtGlPATX8`S.9E8i+@/gf><<1/AOoO/8"
    "8,renL&XUB<WM1ZZ2eD8Rf?7c@K:*BU]2eDdJkHlL]9sH\\c:ajh#@NW+9:a-jSr?_DZSAf7K=A-V#RIqErS*#^&M%2c2Wb&V>qP8"
    "L]=%GM#W),JH-5]S,c%Zci8+d1&slGV#R(e%KOTM3WS@CU&Q28b5a^+T`E[Dbl?r,q>V-/5QLHVbQ#fdf`4\\G!s!BAnGb'?kl:2Q"
    "EW7coUApbaqZ\"\\;oE!G@?iY]V9E=V_rr7EHZN&e]DubFh_Z(PT7K4e:&-3dOhu>8.\"9=D\\+oq362#pGQ0*%(58H<6#[K#.a6N@\\u"
    ".KG/&-3,h&SH*'uT)c4t&ccSF@fT@+4937uq>[o'BE(0r^&Q%OJ,ceRm/OZs,QNJrj8Y)=huENP`;_RmF9'nlAH)]2I/iF1bQ$l-"
    "/-+]0k5Y#Pa8ijPPlNQ>mf2SPdf1KjlMpna&HF-Xi;[-anc*G+(&sj)7f_?E%0.CKmJm\"_.0'MP,QR01?iZVp'*'0UB`QKZpAb0m"
    "%00o<jSp2\"<WBr8o)GTeE<)p:+ojG\")ZWA.p]'LXAH8t7>lX?o)$%&D(BCoDrr3-%g\\q?Vjo=ZH:]DI9li/gBrVg[7('96jWrJam"
    "70\"2)F9\"W.$ieQQpA^6SN;pBe6i].HQN*ZZ?2l;Q\\Gn5^QN6@OO8r)W`W&[5(]Q5hOT?-q&-*\":I/iF1;ZL)'b5[S(%0$Y6WW=UM"
    "8cN9$-ii'&>6#B<2uoZQ@K6l<N;a1bm/T-GklCeb)$,9fAH1]iG5qaG^]1P=5QJ1lC&c*N[f9h;8H(RK$iY5I^&NQ^JcMhO+oqH="
    "_Z06-)?CNP2?5f=-3,Xudf8q<PlRuhA,j:Cc2Zc&DuX_UK)a*p/cXu4/HEll+TRu3*s$3Xbl<.m2um+]:]TMT-3+#G2ZJ+(PQC:R"
    ">6#H=qu6`uqYg[![f7NO>QF^%0*'W(WrKF*L]1HVV>is`_>f>mRfJ'@&cc2:\"otCt2?3gZCB,4P\\GtOf%fi='i;]VRXoH]I<rbPd"
    ".fLt!jSpY-A,dtWFT>nPrr4MLL&W7q2?;2*?N7_>:]O`#aoM/8jSr-XV?*[sUB(8lB`O=siVo_RSGj9$M#_r'%fkDbKE9!j>6#05"
    "5lb-i1&qRYA,q5^;#t\\:+T;`K'*2&2O8p'sJ,o$:gAb+Mir?Rg7fb(>X8eOdn,H,_%KX3?W;kiU$N\\6H#QQse@/q#B7KD$>'ED>:"
    "Sc:JE[f54brW',%(]^0-oD^*:X8m/<f`,:X^&I[%oDo*qI/jHN!!1mT#QPS>#6<NZ=obQ#f)Y:>LB81i;u?Xr7f^:&;ulIg493D#"
    "`;nZmr;UO3fE&DZdf4+_/H@s7ZN+\\;^AfkefE$C#aT/:?VuK`s*Wb$rVuPQO3WOg3lhn3k_>g,.:B=Gp[f;TmYQ2T@6NNDN>5ng-"
    ";#l\"EQMsPXrVk+Bp&2],PlG%h\"9;X,!!&VjP5j#1Yl7K\"?3%>3Q2ate_Z/'a1]IOU)ZW_:$NO**])VC%0E>#O!WZ@&%faEGPl^:P"
    "GQ2.R_#GJVD#[61Z2]@SH2fl*ci6uF/H:Y-UAl>9\"TMI#@fI/C=9)b0$ib#C])]DBhZ2a;)ZRJM\\GoY2mJhJ4V>gu*(BBg%7fQ*]"
    "0)t\\FmJsm!M?(6gC]H$eXo=dfh>]J81'#Pu=oW49])QOG(BF\"*^A\\ZCdK$3FC&_Q@>Q?2P9`BnL@fWk7,6/P\\ErSf54on[a5QAe("
    "[/fds`W)D,aT!mn;ZP>I\"otb+F9!HacMm>5OoUaIM#Ie_=odI\\%03I0WrS7]=9,#o%00o<4o]I#nc.YL3redNfDeMEdJf\"%^AhO>"
    "_>e$Gf)JnQq>V-/MZ4t&2ZipWQN((e\\H'kRI/c;/;ZKVohZ$7L9)k+T7K9dq%fh4\\>lZ8Q9E.<Wb5Y06r;W#^70\";*R/h(&r;Tt$"
    "4oj+4b5`(NoDk?[-NdoZGlABWdf4:d$i\\?L(]aF3,666o?iYcX\\,h$WjSrfk6ibm>L]F%HX8X.?`;cD/VuVPPp]$rf$imC1R/m-_"
    "4T>H^lhq=oAHA_/b5[k/0E7C=j8T>aoD]4!+TU6r#QQU[!<D]joD][.h#HU<p\\tHu!W`3!q#:R!iVs\\oh#H./cMnCTkPs`Frr5Ff"
    "%KHP1l2MP\"*WYU-$31),jSohmnc/+Y.0/'$-iiN3#6<HWmJe%(kl9N>g].9Qk5Q>\"o`)T(l2N14`;fE.gAf_'UAlM>6N72h.KE6E"
    "HN8Tr@fXCG;?6@gbPnI@(B?8l0EBu0&HLhj\\GsbP$im[8O9#%TdJqJkNW;rWD#g^=j8Y/?TDnlk>Q>K=E<)O/Q2e]\"^]4?7p]$BU"
    "')raJ+98eK$imm=0*&T`#lkS<h>`uEC]=P<&-2J)(BDVXV>h_>aSt#qh#C4O56-N>.KJi8XT2].PlS,joD_D_0)uO`r;Z!\\8cYI_"
    ")$\"%E0E<R&'`e\".;ueu[qu8GP^]/6Q@fYcn?3&XX3<8dQ\\c:IbAcTjN.08c7JGolU\\c?mQ7f_9C]`9,SPQ+bcmf-l!#llOWU&afb"
    "l2OBUK`EM$VuRh<]DiHC494.9P5kdeq#>gC\"9IlidJq>gU&YDuqYpd#MZ:9f2$!%D4ok9U/cYDA-ia_V2?5`;,61F<$32XX3rf6\\"
    "7fXA+M>sm]iW&]QW;p<+QiM:0.fM=+F9'J`2ZOHj)$\"%EUAnR#^Ah:8^AmKu/c`cg0E=H>%KR@G2ZR(^<<1/@;?5VS)?0g>o)?K*"
    "#QPqHe,KCJJH*[iMZ4aukl9!/oDdYHq>ZBRjT\"!7NW2cRci:uan,MqXM#S+gdf0s\\6iX^s;#ju'ScJ?\\qu9Rp;?5&CSc<a2WW2&Z"
    "A,jjTXT'1=Q2n>m+9:$nfDg3t[/V'Frr;Zkqu9Xr8c[lN#6;pHPlE'0dJnn#*WQfQf)M?AQ2ni&IK8($3<6Pg_>iZts8O&=.KKGI"
    "/c];[kPmLA56*D<:B2.1SGtPKf`*/rT)Zb/aoBWc/-&6AJH,cPn,H;dX8htpXT(-XK)ZYf,67'09)qWcUApS\\62t*g3<8=DGQ=04"
    "jo6.t*!#a5)Z\\+^+9:m1'EB*Q'*&sO0*'8s`;d@I2un($-ij#AoDc`.%KJ!Z56+shg])6nLB)r*IfLSk3ri7[[f;s!_>aW<^]2pc"
    "&c`UGD?+_W\\,RZQ\"9;R)&HEFDir:q;V>nj@jSqUJQN'DS4oci.GQ7aE[K#[pG5rK\\+TT4Uq#:p+bPs9s#6<c`WrG!X6NE>M!!$=*"
    "2um1`\\Gt^k0E;:W/H?gl'*-S_:]G\\?:B8]?I/q@g5QJ@p!<CCDkQ![E>6*jd9E(%QJH34[63)oC4TH5t!W[9AO8fakf`(pO2$!.G"
    ":&q-j%0-t?)$\"+G2#uM5?N:--h#@c_q#Bpb0`VL[+TV69\\,U7E2?8\"&)#ul$HiT')KE'0qnGiOg:]ULp\"91ah<;n!?5QB44EWFhn"
    "/HF<#h>^g^[fFDI;#u.H.0\"Gj9`MI!!W_Kb6i]@MW;fHiC]H^#70([6#QQmc3riUf.KH^Q2#np&WW2bn-NM6fFoX)oOT4YHQ2d$I"
    "nc.DE?N;VW!!%uYT`=`cq#=V\"rr;Bce,Q3DRf=T4\\,WH-8H?1!!W_6[c2RJ;N;kI0QiFo%W;u#Z9`Q475ldY[fDj(pn,Fp=h>\\>l"
    "_Z+]X`W)5'Mu`GK\"TSQ'1]Y;jiVsGh4TGfhdf23*b5VMCp](-jh>d<NXoI#QmJkN4+94k2'`_/43WRq7*<8;(3reIEo`$NC2?3aX"
    ",lh6O70%'&XT(6[/-+Z/BE'dglMhb&`;`+'eGne56iTs_p]%Jt\"onf,o`%G^i;_X6J,cYNqYqi@p&?lL\\c5b2XoH`I_>bJTiW(,%"
    "0*!O&q>YpE`rFiolMlV=5QL6P;ZQFh56)T%,QQKs+oqH=7fX/%0`Y_``;m[QWW++Aec4e3ci;`!/cbkM:B)C9r;S,Dg]%Z^M#a\"E"
    "@/qGN<r`j5l2T-1m/Lr&U&S^(VuKBi_#H\"eHiX0HoD^6>h#HF7R/aMm<<2IefDk.9/c[^.ec0ppoDb9Z0`X<9*WT4@'`\\L>^Ae`E"
    "2#p#E3rm1u&HMb/3<7%u&-1hlW;lAe])RKb+TSJ@?3\"40$NScYJcN7Z)Z]I/C]FS<.fdrrK`B?t'*,9:)up0COT-d12ZV##\\,YRi"
    "GlZn).KKAG0E>G[5l_u,RfMFI$ijE14TJae6ic`V%fk8^J,hk82?4`t)?B=-;uk_R)Z\\^omJf0H1]YVsMu]@J9)l-qn,FC-[f>@e"
    "B`JSB'ED)3V?$#`)?\?!$5l`G9#6<od5QB\".9*!6:XoB(8/H>GD5Q=FXeH\"e46i`,EJ,oKH.KC=d@fN#\"%KP2^i;a/aXoBaKj8]tr"
    "VuPWR6NAA3!<?I,`rE@E_Z0K4c2Y$K$ihp\\,llNrmf*Llh>hQr[f9P3+TND\\D#XtF^&ODuhZ)a<huL=f^]+`C/-)mR/-,_MhZ!l^"
    "FT6(Ujo;4Xr;Qp#^]<a$$31e@2urOLhZ\"c\"`W);)2ZQ,DT)[4<JH5ZKJ,f!;2?18fpA\\\"j/c_%7*!#@*<WER/s8UgQ]`8!2/H?jm"
    "nc.DE+TP@>U&XQ\\AcVK'Jc@n6\\,S#Z@K6N2[/\\)EHiJEm%KDsuf)O8\"*<>d4Sc9o71'%:Q3<0BdGQ0/n8-!o7\"TKD@%04-Bkl2%k"
    "QiKk]l2Ltg:&p+M[Jpj>Pl<*31&sH;!s&B$])O,X)$$K4.KJE,*rn%r=TG2r>6#rL0E;I\\\\,V`on,L0&W;e^T\"TTMBrr8kq/HD[J"
    "fDtpNk5QM';uj!!8cT;#q#;'/DZJMkA,dhTH3(ta\"p\"#hli4g%R/`cY)ZMVm[K&,`493%oi;_[6o`%)T'`]!Lkl5l+EW/Z4h>qKn"
    "C&g0nPQ0\\COT.0<MuX%^Fo[3r>6'KWEW@!X:B92M!!)cnM?#(*a8^&WD#Z'eY5eJ\"T`@[b>6#K@N;m8b0)uslTE$>>#m&-JB`Uj,"
    "\"TWuO>5nR&klEUA6iY:,NW6uu56*,2!WW<&p]'a`dJk`up&F4QXo>'q>QFErPQ6:9C&lT[bl;DXT)cA#R/l+D[/g7+d/PTpQ2ha%"
    "g&NK#B)n4t63+@lWrMYjB`GR@LB(reKE'L&2?;G1QiAK7)?9m?YlG.3[f?L2m/IOqkl6SA3WRV.c2UcD<rc_00`VIZhZ*?M)$'pA"
    "ErYY/a8j-X(]Z&dPlD-l&HMP)5QF1PQiHj\\df7;eC&iebf`2Q`:&q-j!rrf2b5[S(V>i\"FLArIu%KQ)#Z2a\"f8H=,<M#b?k0`[sJ"
    "C]A&JW;h;Hqu.6/$NS]VT`B$2!!#7aoD]R+df85)OT9>#\"920tU&XW^.fec4&HK0;B`K%O3ri[h!!!9)5QDT#*rqE&V>dh$'EG!0"
    "EW=GdI/nZqI/h+a>Q=p-aT\"-u:B4f'(BDVX0*5P^M#Vi&<<![59E=GZ'EH8T&cbH&6id&_U&aBVU]C&e2#t_tq#;95o`(Tad/V/e"
    "mf0]q/HA$91]YVs$3181`;]K18cV*VBE2ZFo`*SD:&oG:&-0BCnc&ss?NB-d2ZVJ0EWG2#D?0##!s$\"6XoM/r$38*G.f_.$rVuBe"
    ";ZJZT[/VNS:&qa&4oi+mRfBksQN%BoPlINZ9)t[c:&ljGoD`1uQN83/)#jd>]E\"H%q>]j]U]3LX$NNg!'`ap-7KC7&UAg#M<WJ6]"
    ";ugb9>6'9T\\c8c38c[ZHiW*$ZK)d\"n_#W'c-3+DR<<*I.g&QL#cMr_#=8u+u.KBSNjo89[Z2^BqiW!3`oD^'8lMu52T`CG[XT5p2"
    "nGi\"X%fe?bj8TShoDe^f+TN_enc&Rh!s%ol#QPtI!<Dclli-qbo)A^jq#;]A$NSHO#QWob3<81@e,LHhgAg=8k5XoM!!)lq\"T[K\\"
    "#6=T\"h#Gk'p&?KA)up?H1]TK8jT\"-;hZ*HPi;YD0ec.#tm/I=knGi%YeGgQi>QDS>RfHOj8H.3?*rpQddJs(CCB2TY>QDtI3<0ls"
    ")uuW3;?49-YlE\\^VZ4%'-3+8Pec,pUq#:KtPQ,.noD\\jj5lV&h\\cAW-QN3TV\"ooYDkPj]Eec.]23WLQ.[f?.&iVqI0:]LFo2uouY"
    "o)HK)70&8G=9'HDir@7&@0\".D2udCgD#\\VW[K&_rC]Ke$PlL1OUB%e'V>o'EnGaX3g]%9SAcHZJ;ukhUbQ$N#jo9<#ErXVi$ieiY"
    "*WK(=9)fq4d/T7.%fkhmnGi@b8H8bkp&BF?5QIY\\)?@,Dp]!_`j8W<_3rheM>QE%KG5uL\\<</uuXT(Wf;ucpuVuV)BQ2^7PqYq91"
    "qu<VpIfT<EPQ0YBDuXYS%KLAHe,LTl-ibCjC]DNV.KGe78cZU*1&u+j<r`F)ErV4#2?;2*\\c9bNbl8O\\C]M!F-i`!%QN/K8\"T])5"
    "('%85D?(=M&-12Z\\GskRh>]eAVZ5ENWrEn9^&RR$gAgXA-ibRo\"9?jLoDbE_,QJqd\"T[N]LB#<oci<A3%0.^TrVu6a0E<9r#6<re"
    "&cf9<RK*3b_Z.p]l2T-1:B4Grmf/+C,ljP:.KBSOr;Ri=h#A2kV>jp'q#:Bqbl;M[rVu6a*WU?`li.\"d560=89)i5u8cJek?iU6."
    "=oXH]?iC--=o\\a,])P\"q0EC>:l2QeD\"T[if4TN%m!<<6&!<<W12ucAI!<BJ+#69/P!s$gMa8\\d4IK&p>W;k!>!!\"/Bn,I\\6?iVDO"
    "+oi;Vir:S1f)JtT>lQnd8cStoFoWQ`)?>Nmir9&[*<=pq#QP_BPQ::S;?6Xp>5qG\"JcH;]70)cU3WOI+U&XcbD?'_<j8Wlo7f_9A"
    ".fdutXT-?@LB$T>PlJ)imJeX9TDtYcL&Vkf)Z[JLmJlt\\o`#0r;ZE9dM?(EkAcP'pU]BNVn,Hkt/-%^21]^5Lqu97g0E<6sG6$h+"
    "_#L>4'*.P%-NF2JLB$?7LB%8Q(]\\m_6NDuD<<0Z3oDejjIfTEH<WM:]:BC@m:&sqdDZJ)_@fP'[m/K9N5QKX@[JpX8?2tcA!<CRJ"
    "pA`;7/cZC^*WT[L)$\"@MN;smu'*.7r[JuWpN;liW%0=3CoD]X,h#KD7AcT(8q#<DU8,u$X'`^;q=od(P!s$RFGlZ:m)#t*GbPt07"
    "'EE[`9E6sN(]YQVXT/\"okl935E<(Ri\"9@<Y#65D;)#uGln,M_R)$!Y:huEBLqYqlBH2oAn#QPeD.K9_T,6703T`;e,HiW=/QN5e?"
    "iW!0`WrEn9g]*H:aT(i1ci<Y;OT5(TGQ/*PV#Ti^pA`kH$N=Q9/HGDBir>,?mJm\"^'EAL@)$&duKE'I$ir9Mh!W^sSf`-$na8bi4"
    "'EC`*s8V'XJ,e(!.KJo:/-,SI,QNW\")?<b;561]_2ZG6,pA\\.n`rH)=J,n+!.K9hW5Q;l,f`/#P('&OYmJip\\;ZMRP@fY$YMZEeW"
    "l2E14#6$CYo`#j1.00AI[Jp7-(]\\LTf`+JAi;]5F/HFr52?:Pm\"TST(@fQi9$NQ%aFoW9X.f^^mK`B?t.KBeUk5WL$ec.Q./HG5="
    "`;UAL.f^dnm/PrB3<0fp,QQ^$#QQ[]8,sb4li6bXZ2[Q!ci8\"cl2N=8i;]2F!WYak)ZZN1,QL44q>^Kp0E@L@*WS;&kl7jc=o`^E"
    "-ibk\"c2V/N,QF>6q#:[$`W,o;NW1d7E<%-^pAaLZqu88JoD^lPRfArYnG`^n@/rXp@0\"gV*WXReh>a;N]`<!OLAur-r;R9-*<>I+"
    "V>h_>G5rQ^_Z*O7560L=8HASd\"9;s4jo9N)\"p+]&T`@@Y2upbo9`S#iEWG2#/HA$9RfDUO)$#HmFT>bK'`biFV>iIRYl=t/oD]R+"
    "3WNppG6#bbj8Y\\NOoRrOGlW6lF9#/<*!\"amgA`#jZ2fg`.KFJh#lrHSWW*e86NI#`BE07WY5`D?0)qOC$NTVp-3*lBOoPdg\"9@`e"
    "a8ZVLLB%b`4oc&m>lY*0lMpVYA,oR.MuVo=o`#3t*<>:&XT2o3\\c9);\"TJ`-8c[0:GlU_BKE)njT`;P%f)H9]2#s3I2ukT3li>rC"
    "bl>]_ec5\":o)JF`V#W(H!<=VM&c`=?qu73-GlQt,oDVPcXT)T,$33Ts9`XkdU&S3p:&jnd+TTde.ff>C)ug`TPQ8Z%`rC_m('+%-"
    ")?<5,%05;c\"ouI=aoBlj+95sP5QKdCXoEkM!!(gSV#M_@\"9?OC2ZSO3TE&[+oD]7\"o_o-s)$%#ChuE*D'EH)O!WW9%F9)1;JcG`L"
    "?NA1I;#b>3fDc9[<rf<$RfFN2*WSM,$NPYU0EBl-_#E3j\"9?RDXT)]/)?B1))#ssCp&?fJC]NVtb5]oi:B7!d2#u\\:kl3F==TA^-"
    "#65kH8,u6^e,X7`<<2Rhg&L[DbQ$f+;ZPt[V>h),B`K.Rec,UL\\c3QJciM&a'EHDXl2PMu_#T&er;^:,qZ-6f.0*$AkPqgd)$#p%"
    "!!%uW*roUI)ZX\"?dJjLR*<94BLAi1o56&1nF8nN+*WW>B<WCYMZiAMS6N>a=*WYC'/-)OISH'?*!s+8ZrVoRl^],Y]ir0DgrVq<G"
    "bl:98@/s^9mJ^PpQN2sEmf-et-ifM3(]U!)T`SX$.fd3^r;Up>mf2POHN90-g]')/=9+We3WS+<Sc@RH-ie&ahu1:hh>kb!E;`o>"
    "3<2tW!!'2%HiKE4d/WV8HN3L7,QLO>5QInca8a!U,lbg^JcHnn7f_TLC]N&dgA_cc@/j7-mJf'F-3/#cEWC=aF9!fk5Q@Y]bPrde"
    "M>me\\bl==9cN!J8KE'j0W;lDf:B3QYYl?-OYQ(^(6NHo]LB+UZEW6IJ#QRg'%05hr=TCG^,lls)0`^kG'*'fgbl8:US,\\EI2#pMR"
    "-NLm\\A,e^mB)dScBE2-5+92`KR/lmZ`W*XODu]P2h>\\#c#69MZ;uge9]DkY,(]TNr!<;9_ec/,=#QV\",jo5A^%KO9D`;bo!ec5(;"
    "2ur1CZN#[Z_uJ!](]We#!<B2#C]JYYdJoF2kPl=u]Dj/WZN.Z;$31tF+9>sPC&llc)?0sB0)udgir;RMf)H6\\C&\\88bPtQBR/bD1"
    ";ZMdVM#[5LAH3hQrr73BPQ337mf+7,#65#/qu?$_f`04r%fknp_uD4e'`f!Ln,I8*_#N'ef`:pLci5<l/HD\"7,lj,.]DifM70)u["
    "DuW<-(BAma:]SQ9k5R+8qYgg%eGfOL-30#)ao?2XA,n%Y_Z)7hT`7+SVuWCgIfR@cWrG$Y_>`Nq[/^g>h#VNqKDuJ`<WK]0!<Dio"
    "\\,WB)?3$5jIfM8&[/]Xr^],>TD>l^!B`KgecMo0jTE&s2)?@t\\TDtM`JcF^/B)ql06i\\k?rVrhr%0/$]LArk+dJjp]4oegf/c[[-"
    "e,K1CL]BjDU&Lnh%0G#YhZ$7L'EB6UhZ)R7o`#$o.KIosnGfBc2#uV8/H?=^%KQ;()Z]@,\"98K'q#;B8)?;)abPrXao`+pj\"992;"
    "#QPkF,QRZ?q>^3ho)IeNj8U\"tirAuW*WQKHi;Zs\\'*&\"4m/Qq^cMo'g$NS$C!<D]j\"TY\\)o)B@'nGa+$,leVZr;WYo9E'#4QiF5e"
    "5l_2k-NMWqnGe=EaT(`/,lfb$F9$di9)hWds8Q[2BE,OC63'+JIfD/'K)Z5ZY5coK*WMo8K)j[+RK\"<.jo=-9\"ok(l%KMIfB)opN"
    "DZ7HOa8`1?YQ'R^>QAI;;#b\\<JcKHa8-#7]IK-#@*WXpof)L@%N;uNLWrI5BP5qBX4oi.oIK-\\TM#L6Oqu>IOQN&T<-NJGm_Z0$'"
    "4ohqhm/N[W`rD,\"ao<%T2ZO3c/HA`MSH!(!%fk>`H2u4iD#\\h^-34GRfDpO'T`,o2`W$5E\\,V6a=o^G\\BE1F#p]#F;')sH^]`0qk"
    "4o^'4o`$B@0`VCXli/U<,li&e2?87,VuL$&Q2c\"-mJgAikl24o;ZNp!$39Ys*!#a5IfF<dJH3pp;ZPVQoDe+U-ihEi(B@21/H@p6"
    "\\,S/_HiFc[jSsc2^]+`Ck5SN`BE6cdSGt#<hZ\"JoXoKODi;ZFM49+aKlN$5MGQ2IZ,l\\JWs8OkTa8dLdF9%X,p\\u04!s%WdoD`b0"
    "%01SN0`W9q&cg8X<rfH(56'(4?N;k^T)UqR2#lA2BE1!kPQ)d+M#^TW.0-LMqu8>M?i]Hk*rm&V5ld,KErbS,1]R=OBE5+58cYsm"
    "Z2`Y[li.%e%fb8^d/_\\rRfA!?NW?Qg[/U1-_>eTWB)et6+9:R(QN%^\"0`W*jBE4G\"B`?rig])X#/-\"K+[JqcX=9.OaEr[]jh>a_Z"
    "FT?Oa0)mI%Q2_0k$NO];,QQ!dhu+i#MuSA.)uq)]@fZ`5ciAUtH2nod;#o;K!<5jpZiDf\\T)])rir95`*<=1\\-ibFkK`K-m0`\\W^"
    "AH:Qd%fcS1i;Y_8#QSW=!rtjl;?-au<W<g7m/ICmS,]tu2?5W8o)Gcj]`'bgdf,g;V#Lf&nc,clDue8c2?7UoFoTkg2ZOiuG5noL"
    "Mu`hViW(b7R/k_;`W&@,I/f`:rW#grj8W?a*<>R.dJnUo3<5]O7K2?IJcG*9NrNqqFoW$Q`W'EJ'*)bH#lqF4-NJbu^],;S:B7m)"
    ";#kb=PlKqHkPbP`GQ2+P6i]\"C<racO2?3\"C9E-F@AH38A4oco0m/QMRSH)@a1'$)/@fWJ.o)H,td/S:hVZ0Hm9`WlH-32p&l2U)L"
    "+ooU^0`Z+lQ2`Z@`W%Ukg&E>u$il.a+TTCZqu9k\"l2QeDHiEC3'``1Qjo<*qW;e@JT)ZM)hZ#J663&kC3rgf3M#[PV*rlBCci:c["
    "QN'DS4TLHAec5.=!<O_No)C0>$3(P:pA]jJ(]]0gLB\"4Pqu:sB-3,1gU&aKY`r;,#Zi85L?2k!,HiO<ME<*HIgA_0S2?3p]^Ah(2"
    "+92KC-NKtB,65%LcMp?5i;[TnL&apJ])WQGe,KXQe,Rqt!<>=`2?7q$%KNg8o_q#SXT7egYQ&#3'*7\\(-NJl#AH29$&chh.4TOI?"
    "i;Z=J,lo(f8,u'Y*rmtq'`^f*pA]jHaT&4>0*-t2@fNP0-NH((OoYF[nGiFd<<.(?NW2<E'*-5Umf3:dNW:p:+om&kf)IZ/W;ffs"
    "b5\\:;)Z[&@;#oq]`VqIi-NITTq#=%fdJkWq$ithX=9*7=df=(]b5gK$TE$PD2u]cUpAbj,IfF<d1',u+X8k$V)un7aM?'FN\\,jDG"
    "_Z+3IU&Y&iNWB\"WY5`hKc2^iEli.Uu]DmK_6N9^Z\"ot1oi;[*_EW?jTf`.cIErZ@Dm/UPoeG_f8Jc?Ver;V]TXT7Ye!rt.Y*WLfn"
    "8cV!S0*$q1$NHXr8H54[c2OF:]`0&RLB$'/f_q$7=9(hkli5E5N;qr<nc.JFp]$'L9)ob.fDjq3\\cA6\"$ih(C;ZBVp0)nfLl2R4Q"
    "3<3jp.0):,h>URX^AhL>'EGiHDu\\ktq#9\"J#QU_$<WFoU*!&;(D?#%b2ZM)&ir3TkdJgKQo`#m33rnUH`;_Ol#QSB8WrLWL&H@gk"
    "D#`i#Rf21E56\"dd=93.9+TNYc&c`aK+93eiY5jX`W;_q[2ZRdre,Se70E?_*Z2Z?T-NNo@%fknp:&t\"fm/K6LJ,n4$49&=\\2ZQPP"
    "mJeg>rVs#\"i;_+&5QG[%ao<sn,leJV>6+3nl2PW#p&Ah.b5]ff?N9$b*WSt970&eV^]3Hro`$fL,63#h>lY96aoAUG&chh/i;\\N2"
    "d/U-HO8fsq*WWkR70'%]fDbpQq#;E99`R$NHN1/Jl2RjbU]:c&XT44X6N7JqdJcf>/H@:#IK:Vme,Odq2ZPZ7^Am[%J,kH+/-*?_"
    "M#e=k\"Td$Ni;`fVqu5UT+oqQ@Q2duc?N<:ioDp?\?p&8k0W;dP3$NS`W/cWH`aoD8<5lcQ<nc,Hc(BDGU9*!-7+T;uS6i[>i9)il2"
    "ScIRIrr,t!MZ:m\"If9]U)ur)$i;[`op&JY*=ohk-2?3j[49/.WlMnTumf.k=G5gG\"#QS?7'`Z/QL]>6jn,F=,AcO+U7KL[4+TcT_"
    "ZN-*dGlZ+hli/mD.0$1EI/jZU\\c4hn*WYa08cF_K:&n>qoDXFDIfPN0,QG.O]Dm!QjoDI^7K=n<nGl2`4oYljF8tP*I0'!>o`%#Q"
    ")Z^?HpAgBUn,En!VZ9*`gAnPY<rff1=od^arr=)>DueJh3<7)!o)A\"U9E9VC\\c8N+&-1VfBE1?tSH.LGL]9112?;k=f`':uOoTP("
    "QN6RUm/Ll%V#Fa$df*/E!s&)ql2O]^1&pYA8-&A`)ZUu\\XT81s&cbf0*<Fsqbl5N[o):*=<WJ!W\\,Z.%BDs7XbQ$W&aoB9Y(]j=0"
    "(]]g#RJjSokl(kg+T_<:cMti_-3)a\")uu3&$ii<fSc@+<o`&A#-3+e]A,oj6!<>mq!WYgmeG^ir)$!\\;7K<JiU]?k_&-$/>%0?;)"
    "cMuu*UAp/N.fcmTAcHNG=92e/WW2VjhZ+Gm(BD&HC]Nf$'``=U])NrSB*#7:)#rk#/cb2:B)k'pErZjQ\"9<HCaoCc-:B2\"-j8[1#"
    "o)C';l2M.lP5cC\"C&gO#=o\\p2eGiJJpA`>:/cZ(UV>lYXh>gm^-3\"k`4ofO$Pl<984TKL&(B?>nV>pMop]04Oa8[4\\b5\\.7li6DQ"
    "0)t)6MZ3VT;?*6f`W3\"<+99^ds8VQe$ihOQjT>,Thu>e=g]%9ShZ#J6pAYU'GQ@\".7KBap3<2hS+9*PcZ2aV!1&h7SGlVseY5b-p"
    "?2npE&H<%::&\\/mHiOEQgA_K[#lp+e<WE!tkQ\"9Vr;Y%AnGd\\3s8O#<-NHC3UAijGAcS.s/c]2XpAc`DJcM\\J1]Z)+-NM6flMigD"
    "$33-f+ohcH%KQ\"u('#<Smf+I2rVlp!rVm6*$38o^\"992;/cZahh>d'G$NTbt+94\\-ZMtjDkl8g*'`cnd[/^+)$NTi!k5Q+qq#C0i"
    "nc.tUm/QbY$igq@p]'U[)up$?g&Drj*<?!:fDk(7\"p!rgP5j&3T`7I\\qu<o#LAsI;_>ke\\56!tMfDbsS\"ot4o/-',ZqYtd?\"95Y,"
    "2ZSC.QiQ^W&--_MErU1\\s8T\\2/,sJe!WOAF&HM.s9)t:XJcH2ZKE!+qKE-)oYQ)37*!\"\"Y<raHF)ZXdVf)8;Cao;DBLB'75IfKoX"
    "r;W_qQN',K`;b8dfDgO(ZN*`\"HN2\"aT`7Xb7KG@I[/aV82ZQPPd/^`WSH*X/0*\"9<6NEST\"T\\,q:B42kaT-)V-ii?.L&W(l)ZW5*"
    "n,GEK('#W\\`rB`QAcG@&*WUNeGQ8W]oDe(U+TPF@('\"pH%0.pZFoV:;oDcK'T`86sYQ(d*g&J8U\\,jkSZi6-f$ikq\\#6;[AP5q-R"
    "iW\"K.*rlKFJ,n+!DZJesjo99\")$$f?:&n#h/HD.<K`<(n*romQ9*!uO;#iNUmJi4I8H;9]g]+DURfB)]70#4GOoLUFAcT@@8cTV-"
    "rr,4aiW%F-)Z\\:b%0<I.70#jYDuca78-%BE(''Brq>V-/V>i7M_uQJ/'ECAu8cYdi63*5K)#tr^_uJBhrVp+'/c`ljrr4nW$in`U"
    "'`_hGJ,n7%6NB^X0EC,4'ECZ(!!)foj8ZXh[K(7H#6-7STE)q2=9)(sq#C!ckPqgeaT1H&ZMuKVM#\\1h@/s=.,QJ__nGg*\"dJrS5"
    ";ZF]9'EF!i/H?Xg.f_!scMt0L>6*O[M#X@P@/grA!<CpTF8u7>9`N05!<>\"Xe,SG-nc,*XRf>AJq#.;pDZK,&d/RVUVZ?Jk/-((s"
    "lMa0O(]fBk^AoGX?i`k!kPkAXh#E<3[f?s>#ll7O,liDpao;kOI/a-F!<CCE3rd%qmJgl#df13cU&TWC!s\"qmNW,sWUAqe(QN1q'"
    ">lH)NG6$t/#lpOr)ZVkuec0+[iVo>ID#eb[ci692#6=f'R/fVS1B1,MQiL.eIfL_oErX8]NW4#!ZN\"82p\\pKZ*<>F*\"TVC\"7K:+%"
    "Pl@]_V#MG72#sZV<rcn6a8g,Y-ih!\\49-W,IK?_Qm/L)dbPtK@e,T@GVZ>EMp\\mAWn,JjVCB.$.8H4&;NW7r:Duca8A,rV/,QO\\@"
    "gA`c*^&YSA-NKD2B)o@?b5Y`GTE*7:O8j(s-NMWr\\c86\"fDtdJqu<euQN1Utao<F_pAb$hqZ%!(3rk3>^&JfH\"TU.VU&W780E=fI"
    "jo5A^cMqVY)ZS[o=oidG#lo\\[WrTj6irBPhIK/m<B`DK?CB2ETN;mYn2#r%)9E$\"5W;rgrfDh'7d/rG0E<+>aK`7eIrr5jrhZ)g="
    ")$!e>F9$.X>6%4pa8`=C[Jq?LiW\"Q1&-.1Yk5Tl1`;kVm`rBcR9)k7Xbl?u.'EG'2'`\\I=@K5p!:]Pb@I/cM5BE'pk;uh=HTE![G"
    "8,rYhC];WZmJ_k@eGr8B;?2^WjT(qQTE(J^/H8<C('*+h<WDId%KKE-Z2YpHmJi7IlN#H7MZ8P6AH<8@,lkg^c2Vnb+oqZBp]1'g"
    "-NKM6V#TEQ*<7kq.ffAC-im]T_uHt@b5[1r8H<i4cMqPX]Du7<5QGR\"'*..nScF!8\\H#,\"QN(n'>5qV&)?;>g2urmWp&C3T<r[gP"
    "YlOCqNrZB`KE/L\\L&W+lPlHC9=TG,p!<6O/^]2[\\M#W;3*!#+#9)nVbi;^\"\\^]&6Q3rnsRh#OtbXT3SGkPpM@9`MX&mJ^JnO8taN"
    "bl8=V>6)J>(]^Z;M>r_<:B3f_0E:tM63!k`C]H9l7f['!q#DoFoDadLdf;-'-30V9D?+>M&-!LI\"9/Q)lMhLtb5Y?>PQ-L>8H?j3"
    "hZ)X9$NRF2$3;LS;#iBP5QGX$62uc@]`7d,nc78A%0:JKY5\\q2OT.cMQN6aZhu?ORX8dPIN;o(@DZCIO5QEP>\\cB):K`@/6AHC9["
    "g&DBZ8H?-tci6N9pAcoJec2-=QN%*hZi1%,2?;t?\"oriH2umXlR/cjZ+93#S^&OW&mf*UoVuI8-kl1\\a7KBCf'*)PBdf0mZV#\\X;"
    ";?,>LLAtZ]L]Fscf)J5?S,^\\3lMdseq>O_$/H@'rT`:#O>laTuhuEWT5l_W!4TFF@<rdjPL]BjDbPqnL[f8Mk.f\\N.pA[GZ%fgeR"
    "\\c<cNN;u*A(&s^&`W4fo%KJBeX8`5#*r^Ba8cVE_]DsPbcMn.NnGaI.S,RX4^Al(M'`lS[fDhNB9E8u3nG`pt=oa9W_#@\"-Z2^0j"
    "$ibeYkP\\Zd3<0$Y\\Gk.\\QiC.f!<DooH3%4O%fs9@7/t.'@fYEdC&e57!<=eQqu:m?8HDup:As,Nkl@LX<WK#s-3/r%Z2h32$32a["
    "-311J!rs8?C&_05AH0CE#QP/0NW4q;,6+543r`@^LB.5QH2gbBErZ%:6i`)CYl7B!K`E@tc2Km*e,ZKJp\\iYBp]%f)5ll`?IK8F-"
    "U]6#Kq#E)JIK*XR&cc;<3ro'U4TDM_RK,t[p&E>;%02._VuQ_q1B9!,2Z`\">jStDCDZC7I_uMCi[fC+CBE&eKjT!@%rr23_YQ#sM"
    "9)r,q63(Wu#m$t(o_q,V?i`%_VuPNN#QXc&o`)8t!!)<a.ff;C1]VRs!<Anqjo6_._Z$k@dJlf=B`R#iHiUt^<WKl7VuIV7+p#CW"
    "+TQ?Y&HKrQKE!;!1]U_[:]D^@^&Q7Tc2Yocl2M%h\\GlU1N;jIib5\\pN,6/5ScMqtdg&G.S_#Qn'6N<PSXoHQDZN*5ip]\"\\&q#EJV"
    "%04EJ\"9>e/:&nJth>k.fN<%-$8,t.?3r_hP[/f=gD#X_>!s!<?NW9OhBE7c,(]W%cli50.R/kJ2*<=%X!<<Z3I/ar^rr5Ig70&bT"
    "\\,REJJcG<@gA_feS,]qshZ)%)WrGcp8,tjSNW5RLk5BT*@K>ot^ATP]!WZ!q1&sK<GlX02`;o<*q#B.L*WX4[>lR7m[Jpp?jo>A\\"
    "D#_-I#QG;7M>o@3e,gTi/HBYg5QFpc(&kiD#Q\\N;blB[&b5GKErVg.'OT<9!#6;C9f`0J%MZ9s]&d.@tHN2:ja8X?a2ukW5NW:^4"
    "9)g\"6Jc@>&;uF9-49B6u490O(iVpXmWrFON'EP04pA\\h-D#i]!s8R6A0*$n0h#D*gZ2g?o\\,Tb8/cj<!^];:P>6#]E+92`KZiBq&"
    "\\,YFe,6/\\`e,SY3%058b\\,QI/p]'se#6<faec5:A2ujcqlMh\\$!WWi5o`#U*ao;\\J\\,R<Gf`)ii$31P9p\\u97g&D3U#lsu)!<DZi"
    "$NL5.n,ECgg&Eo0'*&gK!<<-#p\\tX%n,MYP3<7%um/Qt_1&niaf`)`fhuBVTo`1lh?3%\\=J,gAcDZA;g)urt<-3#(f:]D(.V#U>l"
    "`W(Vkl2Dn-jo=rQ@K72ER/^%ag&KCur;Rl>ZMt@6ZN!f&`;^JN^&KV`AH*;C,6/DX/cal1g].<RRfCY4c2[V>P5dQC4TL?=#QPY@"
    "X8g9A^&J$2)Z]1'2#o?2NW8PKs8OYN_#IX>561*N/-%g5-3,=lp]#[A*!\"7`f`0D\"JcOL(4ogiI6NAqC8H<W.f`+>>=o]QCW;lnt"
    "8,u'X&HE@Bh#@`^SH&Hc.f`0Ak5[(6aT\"j3VuJjZZiBCl1B8[#IK6qXf)I,u,QCaDAcMo5U&`.3H2le%\\Gn/]0`\\rf&cb5uXo;r5"
    ",63c(*rpQd>l`IU62rV=c2YQY@fPlr)#t?N6NAtDEW7ut7fSPMYQ3JZV#U2h(]]Npnc-0!Sc=QIP5k(P^A\\68\"98K'o`$QE5lg6N"
    "dJk*bjT\"NF+99(S[/].cL&grIB`OP#@/pl>V>i+HQ2mTYli.7kG5uFZ'**Ua9E<iIiW!isT)_=\\!W\\#V\"99bJA,dJJ/HA*:a8cMH"
    "63)]>WrPTh?NBm#fDcll#lp@m9`Y4n\"TY_+4oYZc$NHXrR/\\3-V>jHo-NF/I4o]L%YQ#RBbl=pI0E=69m/JpC6icQQ+9!hlX8`P-"
    "rr::D;?3m#GlXZ@bl0O\".KC[nUAs6Qp]%8oWrM5]=TIdfp&H*5Rf=l<1]T-.DZ>q#mf:6*HN1YXf`)Qai;Yt@C&\\VBXoO%R5lbs+"
    "W;lhrNW-iq_uFBL!W`6\"j8V1@XT+snc2T6n+TMfKmJd1e?N>WV!rs/<A,oO.#QS-1PQ9\\B%0.1E)ur>*(BA.J[f1CLBE63U;ZQFh"
    "q>\\),49#B_h>a8MfDeGCr;Wo\"L]Claa8ZtVYl>(21B/s,df4@gZiB%b5Q<,3V>hb?I/s-D=TFTaR/\\3-%00H0jo;XdAH5U-DZ:1H"
    "nGb<E*<>4\"^&U%k9E5\\*b5Xa,j8V.?nc(oU)$\"OS6ic-E9)nJ^G5qjJ%02ap`;_XoiW&!=lMm4Nec5IFk5O!4f`+/8-NN0+Z2ZBU"
    "D>c-g&HMJ%g]+ATjT3:!?i\\CM:B2@7e,RDeo`'^F0`Y>V#QQIWp&8+p/-/9A\"orK?,lfRtT`=?Xg]'YA%fck8+oqZCg&KS%$NT5e"
    "'``meD#]%d\"T['PM#Rk`GQ7R?$ihCM?iUrBSc:&;#lnT<$NOl@iVjetb5WL_.KCpt#QRs,:]PA47K<Sl3<4C*\"p!idK)^B$]Dm6Y"
    "5la:Q\\Glg79)pgL`;_\"]cMq/MmJg,b@fH]6`;b#]p&A+o*!!qWp\\l67/HC>%dJp3G'`WR]!<DBaVZ4a:_#NEo'`d1lIK+-aW;dV5"
    "7/pm\"'*'oj^]-%ghZ(:h-NIo^8,s/\"s8Tb3?N9s'S,eZOKDuql]`7<t70(m<ec4J*h>J2k`W&@,a8jlm-NGk$!<@oUD#YsbMZ3t_"
    "+97,r('3.h)Z\\1a7K>CIRK&lX)?:ZUQiPP5Q2a&K+TQ3Uk5Qn2`;^8I&cd+U;#ttDB)g*U7/it]9E4AYci5[!DZ;<hFT=r4GlTi("
    "dJ`5.k5N6tMZ:?h[/ak?2urCH,QH'ik5Q\\,PlMKuir=K-LB'[A/-$FcJH+U.!<>%Y&c]?\?2#ia>FoPMC7fW2^8H5akGQ8*PcN!P:"
    "Z2ab%bPqbH&HE^M491EBci<S84907!df.hs1&qR[ao?/W?N;2Jo)Yrn3s\".:Zi2NVi;_\"#]DjkjG6\"36:&oeE\"oobG?iN+d;ZG)C"
    "BE3V`F8laNk5XfJ:&t%gXT,F&'EC;sJc>rTmJe1,\"TH@>>Q7b)D?.?M1B>,gUAofE,QO;6Y5f^Gp&A4rDu_Ql`rGW0nGYHKf)M3="
    "&cWIDfDhKCL&_JY]`@$k)ZWD/3riLc)$#3eU&SF!!<M]iGlSEVIK0WR)#jR9AcMi2@K72Ef)JGEiVr0@m/QeZnc&pq+TMNCC]OM8"
    "$io&^$N=`;;uhgUGQP2NVZ&[X<<&Zl-NEZ::&m0PpA_2oZ2[W\"2urFI.0'2EZN\"D73<1E-'EDtL4TO7:TDgVG.0-+E?3*(gec51<"
    "li4<kIK.t\"8cWf1h>l.,!s%Qb;ZKbtpAguh[/Ud<oDrt4^&X&jec;QHNW;0Ao`#^+#6&!-@K1oZjo@XHo_r_.`r:Ph2ZWgVnc/1["
    "E;s5E:]N6M3rhqSj8L>)1]L#HL&f0mQN(k%F8rZKhuBDL&ced0dJpWUFoUk/L]@)Jk5Wg.HiPu&PlNrHHN1_Z;utPL!WVTfT`=BY"
    "S,U8(Zi26ONW)9F*W\\P+F9'8[[JgO60`\\3Q-i]k>MZEAK_>bn`AcQ*9WrN_3>lOd)rr;?cGQ)=W7fP:F#loYY\"9?:;>QEd`$NSBN"
    "M#TjC7f\\nVXoGU)D#dW;bl;GY2ZPW6ScOQF)us%>2?+`t)?9a;2ZPE0qYrq`>l[+j@fB.'*rka1H2is*Z2[2kg&D?Y5lc63)?;Pn"
    "YQ)$13rn^Kqu=M5TE&d.,QBFtNW>OK4TJdgrVoq!/H9elfDe8=E<)O0_uWL2joE[+m/QYU=T=*VPlO\\^<<-2&-id!B4odeI)?GQl"
    ")?@YS3WEmp=9$/<iVt5)[K!]9&-2+tH2u+f]`?F[8,k%=I/gDN-NM0e9E51q\\,UIJ_#Kl'$NRa;kl3L?a8^5\\.ff#;li)qFdJqMl"
    "?iUi?/HABAE<&]62ZTNN>Q?&M56(0Q*WNbO2#uP6)ZWP3<WDUh\"oo#3&,ut:NrKsr+ol!N/cju3Zi8>Lhu=2e?iYTRIK1u#IfMb7"
    ":B8oE_u4BL<;r'^U&_Y'5lX+MBE+_+DZ;-c\\Go,#b5_\\G_uJp\"_Z*.*'`WmeF8uLF@/rOm_>g)*B`O:r)ujUN)$'C48HGFbo`$EA"
    "oDnpke,T(>CB/#J^&KS^SGo2\\%fdmU-ihiujT!d1cN!)-+9:'o494FAir95`-ihs#!s%9ZmJlkZqYrb[h#@`^/cZRciVsPk,QR$-"
    "rVm?-1]Y\\u%KPVj$ip)&o`)u3b5^Z)qu8&Err48Eg&DBZcMo*h$NTPn#ls2h/-+?&$NU)(+ohcHe,S_5\"9@*SXoEVG])Vs6h#@TZ"
    "o`#R)$31/.)ZW5*,QQ9mrr3c7.KBbT>Q8aE`r?>F%KOfSrVsD-q>Y+/&HMV+9`Rfcjo7jO.fb\"t6icEM+onP@rVqEIkPlV(iW\"o;"
    "(][2/)$'@0D#a5/T`:;Xf)Kmm%fe0]1&qLYH2f/j[f6g;S,Y2C+oiDZ('\"mGkPknip]\"Csli00L\"TTYFrr;$W0`^#/n,Fm;/H=T/"
    ":]R3h_uJ]qL]?Z>h#I0L$32%G-iabXrr3Q1)up*A7f_0@huE`Vbl9['p]2$.63'4Mq#BOW!!%cRir;(?nGhtW(BE:keGgEe.KJT1"
    "\"9>\\+5QJk)j8Uh66ic*D'EFL#>Q6Y_fDcWe\\,aPKa8[[ja8[(YeGjmqbl=C<f)O8\"0`\\<T&-*pU[/UX:a8b#r/ca,qMu`\\R-ihft"
    "2#pVU'`ctfhuAc;RK2UP1B0*0=TD;!hZ\"&cIfDe9bl7\\DD#cNqir;dS<WE$t*rsF_>6*7S#ls>lfDg$p)?\?H1^]9T!LAqP[gAdrL"
    "-NLCN/HE9[ErXVgLB$fDXT-WH$ii'`f`+)6m/J\")TDp5<.0.Znr;UL3IK'?KHN.XY0E@+5WW2_mT`8F#kPkef_>hg\\mf,6Hf`)'S"
    "2#rX:0`N<s56-WA7KN)[KE\"pO#65&1m/Zq]fDf:[&HKcLm/P$(MZ=(ag]*T>_Z(PTQ2fV=R/^RpW;dP3q#<JW:B7X!J,dgp^AfGY"
    "56*A:5QJ:n/cZ^f%KPqs5lWtI0E<3p<rY;^c2XR=!WX,=l2U,MK)[(r`rF'Y*WU`k])^ag0E@[DDZ;?ibl:]Cdf9\"?qZ#:L`rB!<"
    "PQ:.O7K@Q2L&adF8cWc//HGeM-NHpB*<8,#bPrR_*WZ$9;#oDOU&SEu9`HF>70%W5)$\"j\\*ro1=&cf`I2?\"p&li1c#9E<?;CB+A8"
    "6i\\A1mf0TmhZ\"Gn]Dl[HnGd>)#lkS<63($dIK*UR)?Bd:+TPUD%ff-#)upTOj8W*Z2#o!(1B;7ldf54*m/J1.6i^cu/c``gh#A&g"
    "/HGAAjSp;%QiGnB(]Yc\\>6(/l7f\\PL2unp8p&E>;H2qIT70(^7IfNXPZ2iMV/HD%8q#@;mbl31o.fbq:,lls)EW61B;ZQ.ag&S\\`"
    ";?/HO*rsC^C]EDpgA_HZ[Jt\"B)?<V6dK!2G1&tGW,6/_aH2s*.;ui*^`;`4*;?2aWf`/M^QiA<3#lmg&!!#Fd(BAma0E;U_ir@O."
    "J,jur=THMB7K@N1KE+aH\\,\\>boDb<[^&KG[W;f0a#6<`_q#B^\\oD\\pn*s'Oa:&o_B\"ou(2bPtQB_>j!(HiFZX?i]`si;]hXq>^<l"
    "9*!H@irArVWrF[Oli:o'p](0kFTCP(gAh'M%fl/\"PQ-mJc2S:Sh#A5lHiX*EA,gZO+om#jF8tP*O8kUJ)$#HmrVmZ6HiG;jkPo&m"
    "J,kT0hu=Mn9E?78'ER4nMuR&_n,G!?m/IIo`;`L2'EC8r'E:u2CB,1OZN$p([f7-Dj8Y_NkPqR_1&rU#Fo_\"2D#ho^iW&iVcMnRY"
    "8,u'W'*,rMmf*Xpr;S&CT`-#5;ZM1F[/c'a3W\\mQP5d*6GQ5qf56(ies8V*Y4obT`oDe(TjT\"fNp&NhHLB)c&+om5q`W/@+K`KR$"
    "f)IN,>6*@VpA`87:B7<nGQ5\\`.KCap>QAXAp]$BV6i\\e=+TUI#4TPK^p]!>U%fgAEc2W=phZ'8HIK4s!I/id;4916;:]S91?ND_Y"
    "CB2BS'`]BWf`0J$^&Lk.Fo^t13rf?_YlL6n'EFm-HN9$(V#Os)DucX6f)OM)(]T^\"bl8L[2#ph\\HiK<0\"TW-6C]FJ:TE+ul5l^HU"
    "+ops0=9'-;[f7<J\"TTSD>lT3PBE4.phuBPQ:&ruI:]S--kl2(i])Si33<1$![/cBhHiFKSRfD%@B)ql/<WHq9rr4)@L])Arq#N2L"
    "&HJ-rM#ZrDbQ%/6:B7^#)?1WVbl;>SKE1]FF8pFaGQ1\\AJcPECFTCV*YQ$-Q56-05lMoT<('\"jF=o^efj8U2!PQ4nfp]!\\[56&S$"
    "nGbBH6NCZrNrXV/P6&u07/mYpQiJ`=k5AcihZ%3g:&g.Pf`)-U2ZVe:If\\m7aSuAC[/U4/5lb!e<W@mUkPlk/*WT\":>6#B<ZiKUr"
    "q>W2L7K9aq1B9Z>_uD:eT)Q\\0T)Tl3b5]H^=9#f29`Lphk5YnjZN&tbe,TCH\"onN#eGlNK!!-.$N;`t\\Yl@c)C&n&.T)^hO0*';u"
    "[f-@.Sc=9A2uo'?3rfZhFoPSE:&hd)p&@qj\"oqR%U&a0QFoEWd$NM1IXT01<TE\"ih8cU7>DZDfucMqqch#A>o;?/6JB`B=Xrr3K/"
    "g&I*3O9!<#\\,Y4_p]#dEHiFua4ojsLK)dM(l2Xc`PQ-^Equ7!'[f:1Dp&><urr5.^)?@)CMZ6!CH2dmFYQ0\"K,lf7lp]!ba.0,D/"
    "_Z9$'!s#h1CB,=SB)i&6%KCMMF9%X-/HD.<3<00^&cg8XqYqB4S,b\\P,QM'LA,uE&:B6d_!<DKa/cZ\"S9E;9r*WSn7i;i$@K)ipk"
    "A,Z'\")ZUfWq>UQt:]R<lZN%?4L&a=94oj=<1]k2e?i[D0:&lmG_uF6IeGm&YD#n\\X+TQZa'ETuhXT,m2RK\"$&3WR5$?NACO3</LK"
    "GlWs-_>iWsErUFc<<-#!q>W&H4TP9WnG`Ogci;\\uDuR?J.fd$W_>u_!M#_&d5lYTu0ECP@62fO<`W/m9#QO`%'`dCr2ZWRP0`\\?T"
    "!<@ZL4TOdI%fkhn%KI7E!rrZ.)up*A3WQqpj8Tts)#tQT0`Vpg,QRcB,QQa%df7Sl*<63B63%o(m/IOq\"oo,5df1?g\"T[-Rj8T2]"
    ")uq,^!<DTg\"9A8t.0/K0/H>kQ'EIV%/cZdirr;Ed<rhXf]Dq3smf+.)r;YjXhuE$B2ung9g&G(Q.fcdR$NMFPgA`f-70!Di;?/u`"
    "q>ZuchuC4dNrK:`qu/q_'*.\"lci4^[q#8hD!!\"hUn,F[6PQ9eE*<6oVJ,h2%*rs%Td/U6K`rDM.KE\"=>JH.M,-3+SW_>g50>QF0k"
    "$38i\\NrT7^8cVH`7fUm91]X$F`rEaP.KENM\"p\"5o=o`[Fjo6S+oD]^/*rqH'RK#hYaoC2s(]OL9X8c?'&cdjjeGjRirVd3,bQ\"RA"
    "FoN-U;ZQ.`:B2@7L]F=PqYqQ9*WW/>49,]gVuY<Ho)K7#hu?m\\j8\\`OC&ae*bPu\\ai;WcW2un1';u`Qk/HG\\J!<Dfm2ZVk;^AkbD"
    "%05Jh)$'O5/c\\iN'`dh)qu7]:Q2f21E;pUPb5X!m[/\\JP0E;O^I/aBN'EA.6/H>SHrVsq;NW?oq8H0G*,63Ds(]Zu)bPu;W^&RBt"
    "p&FFZ:]M:3])R'UpAY9rYQ'pgAcN,;3<3amC'!c&Sc;+Y7/f[V$ip>.PQ.Q[$NN?j+966YDZD]r@fYfobl<@r$NT8fo)DVge,P1'"
    "p&>!l+TTU`g],\\$&ca0W-NNuA2#nQq)ZVu\"-NM-cq#B@Rkl4T\\WW.MK<<2Fd5lf(-d/W>0hu@0d'`]3Ro)A[i&HEjP;ZL_9K`L'2"
    "BE#^H.0.s!VZ13-i;_:+`;h=d&HMV+hZ*?MhuDC0#QU@p)#u)c.f`9D?2o0M6i\\n@7fY+@N;h*%!rt%U;ui]n#lla]6i\\h<X8guT"
    "./uO48H;0Z&-2(tPQ:[^oD__gQiK)G^&Q1Sq#Bj``r@OhT`<[E,QOkF?iSdY/-#eQ0*#>Z9`J])GlVmc_uHq@63'%GK)h/:,lk7O"
    "s8P%Y=TJ-pVuHi!\"oq6qo)GonlMmsbVZ4sA@/g6-:&p4NR/k\\8`;n6`DZBS5/ca5smf3._/ca2s\"T`H?_Z-b<XoDo3:]OVu0E58W"
    "hYq0gPlJu-D?\"k]:&j)MF9$Xd<WMOeec,dQ'*(Z)5QL?T2ZVn=2uo0B9E7!O\\Go5&>6*CWjT\"lQ.fcUMnGaj9^&Le+iW\"N2])P(s"
    ",lh-JAcOdj7f_<CJcF-t&ccDA)$!>/PlT>6_uQD0?2c&KaT%P+X8jaNqZ#FPoD]R+p\\t9p49,onAHBaL7f]Uh@K4UP63%Gp;ZG\\T"
    ".f`0AkPl+o2uo*A.0't](][,+OT-U,4oc,o&-.\"Vkl6\\DA,m#<OT5+U2?9NPMZ)];/-&oS#lmBo]DtA#$NQFkq>XOs$NS]W]Dmrl"
    "@/rXp7/u`U\"osqgrVu6adf2r>=TJ3r0*#P_)$'@0P5eD[>5nj.oD^<@Yl?!L/c]8Z/cT5Z4oc8s*ru<?C&_Q@q#Ba]$NQOorr7<F"
    "+92KDkl:#LIf8[6[Jp@0#llCS0`VO\\\"9=hi+92oPo`#-r8H;3[!<D'Y/HE6ZqZ!DlH2e]]<WL5A[Jrl\"dJjFO_>j0-m/Ie#@K<P1"
    "HiSWq,63Ds_uDk\"0EEd+hZ\"DnRK&3GrVt.Bn,JUO&cTlPJ,m:_df8,'m/U)cqu?ZqoD\\C^$NM(FQN&rF5l`,-MuXLkE<*HGWrL->"
    "Pl<fG8H9J)T)dsPRfQOi]DkY,A,hnrqYt^<*rpB_gA`W&49\".;+oqH>?iZGkFTCt2=T?PD9)^gN=TZnK_Z,c!B)g<[0`]2mXoGI&"
    "CB$p+oD_A^+98bKZ2Zc`5laja>6%n._uBf>o)A@_>5qG!pAapg1]WO9qYShCd/ZB2(]Zr&K`L97TE=T^62opEJcFs7FT5SFX8mYK"
    "huH:J\\,ZI-@fKj9IK7Fg1&qa_2?7FjErJo6Vud5)D?,t%]_t+sl2Po*F9(\"pg&=27mf5ZS1'%.N#m#VYB)j:Zr;R?0UAlhFK)]$T"
    "#QS62W;h8GFoMdI)#sU8_>X?4q#=Cn_#OH8B)ts348qPH7KC^7V#KBRc2W4l/cS*:DZ?=.>6!gdTE\"Q`\"op(PE<#,$e,ORj\\c6sT"
    "\"9>S(A,q5^!<=tW`W$kWB`E_`*<>a3)$)bsEWB_Oo_uK(MZ=+bp]'IY)ur5'b5LT)OT8A]7K>sZC&mr,nc-E)%01VQ'*'QaNW<Jf"
    "m/NdZ9`LO\\=9&^.ir?Rh=obN$q#;$.70\";,-36^=Y5^oj`Vun;li0TXq#:R!BE3kh2#_.g3rh/=hu=i\"MuUTmq#:g(m/Ik%!!&,]"
    "jSr-Y%fig5NW*nt*!\"4_'EAjJSH)7^/HAuT9`X5R\\,YRi'`]uh5QGa(7KF;*li.\"cbPu>X/c_XHLB\"IXZN'%d3<7/#2?7^sY6!\\`"
    "4ogB<ZMuKVf`+>>Fo^%l(]XjCFoSuP2ZO]qrr:.@PlK;7_#W$cbQ\"sMU]A^?(]XR:./tn!l2M:pT)VjljSr<]KE+LB3rm7uF8t_/"
    "7/f[V>lY?6:]P\\=0*127!Wd?Bdf+1co`\"sm*rn;$+TV<;AcE;AjSt/=K`F:94ojL>2#oH3]`6R_,Q]:mrr6L/>6\"F!T`AO$-NL@N"
    "JH&:B+93tn)?=[T<WHS1C&iqe:B2.1YQ1s/AcLTdE<!KK\"9>J&T)U,;bPe:;^\\q46qu7`:huQjY:]V+-_Z#DmB`9jik5JE]mJe@0"
    "ci4CRqYlc[KDe(:)ZZH/WW41Ahu=f!/-,DDp&?<</cYqQ&HL2Xi;XAh'ECK#%KQ&!+TMcJjo5hks8P@bdJrt@!<D'X$ii9f\"9@Zc"
    "/cYkOq>V'-#lk#,*rlcN*!#d6#lsDn%06#\"#QPkF%feZko)Bg4-NO#C'*/(4eGmkpl2MFt+92rQ*!#+#*<=dmIfGK/UB&@7p&Cfe"
    "Z2_W?Xo<2;WW,uuPQ+qh*WXgm8-$a2CB\"A9=8sEDk5R:==TC#R[f?%#K`>?X3rhYJQN,b?\\H\"2[QiBAOi;^4bG5tG<.f^FeeGiSM"
    "\\c+DaM?%>j:&lsJXT/\"q5lcoEIfLnt+TS>=U&^qfNrS;B.KE`SGlJoenc'a4gAetg*WRGcbPtQB3WL&uq>VlDNrQur`rAs;\"9:gi"
    "rr7rWU&PAueGl*>\"9@H]cMg63h>bt(9`W67@K4aT2unR1IfNCH*WSq89`T>:=8r:$2#q^uq>V]?qZ!AkU&O3S49$H(mJkB0!s-C@"
    "*ru9>2uXZpoD^*:aT#rSjo=3;rr5su,lenbDZKY6\\,R`Q1B>Gp560=8jo;pn$33!b#ls&d3rY0?\\,SAeDu``6HN5/g8cU1<*<>[1"
    "7K@N0.f]SMQN*][6N>I5L&_;UCB\"eE&HK`Lbl8sh$inTQWW*q<%fjQJ:]\\6/M#^'H>l>E<p&-NDmf@#\"li'rc.fW$>$324L]`J]F"
    "bQ$2pL]H$+FoUD!<rZV1r;Y1E6NA_=NW0Ukli6PU0*$e,C&l!JP5sqKZiAq_QiBb[lMpPW_uE:.AcP!ps8O\\ONrPjSG6\"uL!rtgj"
    "kPm7:;#hF53rhnR\\,bprmJg8g?iRM5iVt8)+951;1'''/2#rR7a8iaM'ER:p/HGeMhZ!TVeGjdob5Xa.2uooWp](0k7fIc7]Dp[d"
    "@/jF2(B;GTMu_E-rr;Bc&cd%SNW0\"XK)dk3q>X_#8HI?@XoDN(6i^-bp&BjKeGj\"YirIm7ZN'(e+99@[bl<4oHN-82h>c7256*,4"
    "<<+uY]Do>>8cMZfKE$K$@/h&Dnc)Yi1]KuGg]'24kPqX`gAY1S@/l)ah>^saV>gi$D?*]98,rkq]DcXIg].$Jci6]=\"9:L`\"ojee"
    "f)M!72#nQpec.<'df:Tnb5[%ngAio,6ian#GlLA8qu:C1o`)#m+opg+!s%Ze70\"_9WrV)X_>rd!!!'G,B)a@\\49$i2%ffN.=9$JD"
    "bl<4o(BE1hec9XhkPslJiW\"Z5nc'U02#u>09E8E\":B2sH\"9@<XNW7N.g]+Y\\56/.li;Yk=?NBQp2uns<WrMJdp&6`I\\,Y:aXT.qm"
    "'**+RT_l1tVuPoZo`+ae!<<?)9E9,663('dU]C&f+TMfKjo=uQao@M(MuPj=#QVR<li3saR/O5ghuEBL?iM_XV?#9K5l_;n%KNp:"
    "*rssn6ic6Hi;eH/G6+H=Oo;<[YQ\"k.63-$Gj8WEc?3%Y<\"99eL-i^j[BE,I@49/\"SR/Of\"IK7mt'`\\dF:&gaa$30f$nc'C*-NL4I"
    "g&H!kkl3dGdf5R4nGp'!g]-^B>lToc:]GD7OT-s6>6$2Sec<hl0)j5tDZ?@/qYqiAb5XU)IK6nY*rq&qHiQ))Y5d>X#69AV0*#\\d"
    "[K#OlAH3nSYlJ;7CB/;QGQ8cb%/tPPiVlFKec--[hu7NnD>t%F(B?l(]Dppl1]KiC0E@\"2cMrLrNrPIG9E<fGZi2c]M#XXXQ2_0k"
    "8,j>(=9$DB!rqE^9`I$OT`7C[[/\\MRc2d84B*!8X;ukVO)ZLlZcN*Y<])\\/tg&D9WC'\"/1D?$m@VZ;;J\"9;s3\"9?jL-NIu^9E@3T"
    "mf-Jl1&hL[RfDgU-igjZli1Vs+oinh8,tFFp]/tJ:]MgA!rjYKjSqFEf)Kjl7KB\"[!WW3#5Q:rgXo==\\\"TQ(5U&TE>;ZQaqTDf)r"
    "-3,q(3WKlp>6,]Cq#M?5cN!b@B`J_F-N6[<_Z.(EJH*.Z'`biF;?4o?YQ1m->6$bcAcQ<?D?0/*HN7OT])Q@A'EF$jVZ1?13WGuW"
    "<W<F-Xo=@\\fDqlNH2mmD3rjC&$ikJN4TGZe8c[cK7f]Ui8,sb3'EQ_aQN-a[s8URJ@K<b7l2D.mTDq+UB`JhI8cT;#:]O;ls8Nr:"
    "\"p\">r=oY>u@K>irV>qD4)$#s&hZ'k]cN%h^WrRDFF8lpR?2u&I@K8%]ZiG4L_>h:NpA^!Lg\\t@Uh>]hB%KI1BPlRia(]XpDa8]'<"
    "-33K6d/S[s6iUj#4TE>!GlX94C]G@RIK2&%=odX`-ii]8D#YXY)umJKQ2iT='`]3R[/Lg@<rXNIa8aEaK)bHCjSg_1pAYR%&-*(<"
    "`r><'DuZa8b5YQEf`6p1q#BOXjo=fK$NR1+bl9s.^&LM$W;s@+`W&=+L]=FT+TGODk5Q%o9*!NC)ZZ3).fi<DH2bJV&HJL(XT-QF"
    "RfH+^.00#?q>\\P9XoOUa\\,X8D?iJ=MWrMem%KLJK%KCbT^AL%meGgHf.g\"o6e,P1&,QLdDoDb0WbQ+mJ9)rT(gA^I?`;`@.$NLM5"
    "5lgTW+olccrr1UM2ugu\"/,m]kM#VW!o)Bj5U]?_]:]MC6IfEUOH2kJTgAk(N('\"^Bk5H\"ocMtrb49L]G@03_6o`#=\",lm92*WSS."
    "%0.mY)#u/e&ch:u&cgVb&c`sQ+9;0949-2u#65D;49,H`li7\"b#6<$K*<63B'EJ%1p\\t<q!<<*\"4TOXE!<Dur)$'[9kl2S%+92HC"
    "(]aL6dJr;-*WQiRm/PQ7q#:[$(')ka)ZU]TpAaLZci4m`E<,Y2p&GL$jo5MbUAs$L\"9=_f8cNc13<-\\mU&XidHiM(b*!\"anC]K7l"
    "a8a9]`;e6b9`GG\"5Q=(N[/X/,2#dRV1B@(H\\GdNL&cg5WAH4(W7KDHK9`ULZXoP9tlMn*hc2XI:3WSUIlMeQu>QEU[OT-$qFT;4;"
    "B)n.q7K=5)B)iDA5l_>p\\GsAEd/PHn^Ap_'\\GlO0ec/,=1]PGo:]N<OM#I_^7f_3A,QIlF2uj?e[K!*'K`Gie3W\\jP_Z21elMleB"
    "4oi\\(rVrAe2$%n$lMi=7-ica:<W>_m>Q@b'2#s$El2UATo)D,Y\\,RTO`W>&u<rbtq-NL[V!rb4\\dJn.b>Q7k,7fS/A)ZWM2p&Yd,"
    "^AhmI=o]?=)$$rB6i\\;0j8Xc3;ud+'])I0Z;?.F3_Z74GB)a=[gAgR@m/P?1ci4(IrVrVlYlA#38-,:]8HAPcB)et5m/JU:+TVH>"
    "o)BI*g&E>u:]MF7dfAA,\\,Squ3rg6#/cANH)ur5()?J=f>lJ^C4oj+4nc.8BJcC&s&-.=_$3181i;aMkbl:66lMp&J+9#IEY5d&P"
    "&HM%oW;s@*lMb,ij8['u('(uI.0**Bb5WXd7KEMiQN1Rr)ZLHNir;=FjSoSfD?*6,62pobqYlZXHN+-K=ob]))ZYNjr;VTR0E6.p"
    "?N=R7*rpuof)Fk4E;qotkPptNNrRW/]`3rjjSpk4aoK]d;?)p^BE44qg]*95qYaOrLB%/NA,eOhmJjj\"E<%cnOT4JC-i>q([/Ug?"
    "PlE<86i\\8.#QN$I#6Knao)MVfB)a@\\VZ13-D>kg]IK5<*'*.D!i;^Ii\"9<B?;#au)SH(#;*<>:&^].jFhu?m[TDp_IJcCr7Wr>6`"
    "MZ:`sT)W$q9)o\"n!!%WNj8U\"tM#IVZZi>s_V>g`\"AH75\\hZ&c<rVq]R\\cJ9\"AH19]+96B]RfENjB`PmIf`0:t4o\\sj^Ag1n;#ei@"
    "iW!lsD?.*E)?=RRSH/<^_Z/<h'`ag)#QVjDirA`P;?-:g%KOlTE;ro<GlT8nQN-UWRK*$]#ls)ekPra*0)m3t[/dT6/caf.g&L\"1"
    "p]&85!!)Qhf)IB'T)ZM)TDi!oao<La,lbj`>l_\\@=o`:;)ZV)_ZN%c@#6G23huM^7('%S=[f.!Ao`'LC>lFa);ZD1G0`[gFf)[<#"
    "O8oC`.KD=+IfRsuPQ2?sPlKD9(BCE7nG^$!ci5a#W;f']7KD<FK)QMc2up)\\K)aO(<<+$<9E;*nD?,1eV?!^tQ2g7O2#dd\\CB*)i"
    "'`^]&lMocAq#AhDs8Q+!E;r?+Rf?^pPl?C9Ac^!R&-'lSq\"q,l)Z`S3R/e]:[JrhtjSudka8]iS0E-t3$33m%0*(A=MZ<GN]`+#m"
    "1][(E'*!skIfF3ap&8q2G5r-RRK\"''d/VGnmJkc;XT(fkkl8g*kPq+QV#S@4+of[`BE?!M#QL\\%'a(iBao@4t)#oWq[/[B1;ua9+"
    ".fcaPFT(A&])_m2j8U>%*WU*X7K=)&7/q!$!s$\"5`W)#!BE.E\"'ECl-!s%uoScA*WQ2m$IaSe'uE<!EIp&=%Pq>^Bnh#E!,Q2n#d"
    "4oi:rV#N1M@K+=H8c\\bhFo[L$rr76B\\,bppo)C*<^]/$Iqu?3dNrTUh9E:+QZiGg\\4TNq1HiQk@DuiB-_>hp`hZ!WWaT%\"qV#Ti_"
    "<<'<*)#u/dg]0S>nGdh8.f\\l8?N;YX561N[bQ)V_&cgqkAH;Q*+TSA?;ZL#$<WEI+quF2+8H@`L`;e6baT!.YL&gcDp&G'l'**R_"
    "b5f`c!!\"AH^Al^_'EHnfr;Um>1]V+e'*&7;.02j:8H=_MjT!=$A,dDHm/M#)$33Wu9)tUa62qDp=oTH@FT4?$!<G=`!WZ^0&c[pl"
    ";ZQ7cp]#[@IfIFg-NJc!F9)4;f)D3?hu9_WM#\\_\"aT%8\"dJtEj0E<0o*WVl5.feo80E<s12ZSX5MZ<PQkl;S%8,l9_qZ$<iIfI=c"
    "^AUt0[K#[pYQ'phI/nj!dJr>.%KOBGmJdLn\"9>q2'EHV^FTBqkkPs$3]`0)Rq>YI8@/s+(rr57bnGn1@3rl_h^]&$L'*%P&_#NEp"
    "A,sFF<W<F,K)Uo4SH,kn,QKk*L&[,39E-pLbQ,rhgAZg,<;r*]('&se:]Oo'])_6t.0-7GOT;TdQ2a/Q+9;!3QiAB4]`+,pHN&0h"
    "5lb6j56/\"h!WQ7&^&Y88YQ++kg&E)oKE$r3EraSfHiHA3-iZ:/CB!l*_>kMTcN!//G5bA=\\,P@eJHALET)Ti1kPtGZdJrA/.KC%\\"
    "jSoDamf2GL%0/-`\"9@Wb1B8X\"p\\t^'c2Zc&*WYs7$NU)(i;`NN[/\\DNir9&[\"oo,5aT)2<q>]CQi;YP4#QQ1Oq>V'-\"TU\"P\"TSo1"
    "#QXZ\"o)B^1q#;H:qu?3db5_D>l2U5P_uC2Hp&>R'%04fUkl6\\C'*-tjWW0:'r;YRP!!'S0\"TUR`5lWqH[Jq$BhuDs@3<(N0ec/GG"
    "!s&&p/-%'u`rAj7]`/*7,QLgE5l_o*iVt&$]`/`I[f0G13<3%ZPQ,e**!!>FWW2hp_#FuHl2Q/2WrLoT*!!_QpAaR\\`;ce9R/dEk"
    "XT.>[J,_A+;uS?KM>nq'#QS$,ec/PJrr4qXI/aZV2ZSd9huC=gMu`hVC]EGp[f95*)$!G4o)ISH$33Kp'*-5U\\GmKI(B?`$TDo/s"
    "Yl6*P.KFMhcMu`$)$'C1;?0Gl7fZEep&@P_$ii<el2Q>7>l[1kb5Z#Q%fj]OpA\\7q-igIN(]]Ko]Di`K0`\\cb!WWN,LAsO>\\cC+W"
    ".KDa71]Y5hmf1]7(]Yubrr9h7h>^[Z]E%a,nc(uW=od\"NkPt5T]DmTb/cZLa2#pJQ%03($AH6lR.00t[L]H<3gAdN?l2M.lC&fme"
    "jSp;%Y5]sO$38HQ=obu1('\"R>\\GnDbo)G'Vjo6;#6i[i\"_uF-Fs8R3A4ob`d&-.^j,QPRYk5T&ms8Nf6'`aO!N;p0_#6D=6)Z\\[n"
    "fDj1s_Z,l#1B<.0A,o@)G6$M\"[/VKRJcMkQ?N<Lp;ZJ`VCB/8Q])S)r*WQ?DBE6ohR/\\')/c`Zd^&Z@Vhu>A1:]GtG8H6:#ZiA\\X"
    "hu@-c:]GS<Nr\\);&cb5uXT'UI-NIEPhZ&];WrOgRpAQ`G*roFBe,M<,HN-P:GQ1bDOoOeJ-NJGm<r\\ZhhZ)4-_Z6J3>l[q+'`O?t"
    "mf19+dJs^WcMjR<(]^'*g&J2To`.#Q^];FT^&M%3_uKQ3NW1I.^&JTCk5\\lhKE&Xc&HO'U*!#%!:B862\"ocF>dJrt@VuIY9BE0mi"
    ")ZY<d$36Fm'`gl*n,ECgGQ7pJ3<@>'jSoGc_>`BmeGaFf:B3rc_>c[u)?;#_Z2T=TEW5V23<8aQ[K#1b7f\\MJM?*/GJcE%UK)^/s"
    "'EJ\"0+TN\\caT!dkT`8p1<<*R2A,gQKW;mh:r;YaV;#VgCrr:.@gAbpghZ2j>[f8r\"ci5BnFT?F^JcPEB>la[\"bl=14A,d\\PSH$D)"
    "TDq\"R])Si2VuWjs.KI$Z)?;Did/U]X=TF0U*WTCEQiR$`ZiFP80E7::5l]+/)?>$]Q2XMVP5t7T<rm7?dJsRRbl>W\\NW?]kg&I-6"
    "*<;u;6i_9.63*GS2#oQ94ocf-5lb0jg]5CpAH+\"W>lNpc/c]/UhZ#P84TRVE9`P.mWW0@*mf+=2/ca9\"$3(nCI/rI1$NN-cFT?Oa"
    "C&lZ]BE*>ZmJdh\"T)T?%i;]hX7fS/?;#nQ7+TY^Gdf3>J>5pefm/R1f=TNjKd/R2I\\cA&s,lj,/B)pumC&iDV7/qo>!!&\\loD]@%"
    ";#cCOMZ0LQIfDb8*W_E(PlF/Pdf0FN?3'Hq0`PS]8HA_gU]Boa%fkDbnGd)#X8fI)5QO^^PQ-^Er;Pp[l2PAr/-43!XSu?&P5sbF"
    "4os[CiVonXT)U#85lf@4S,_:Crr1.AD#].e+THK_WW&LhCB-j)l2\\^%5QI2Oao?bhRf?XnWW,rsB)WPF4oeR^NrXY0AcU0Wn,T0^"
    ",QIfDAH,F*,lfk)a8^/\\\"TWrNC&o%LIf;h;YlO1km/E:MWW?&u[f7u[QiGe>:]KDS:B-[]\"TaY`p]/qG\"9=A[K`>cd,liSuc2T-k"
    "XT--:U]<:PJc?Sf3<0lrLB-<4@fJ.^*<<eRp&8G$/H7't0E@+54TJsmJ,YB,GQ7sKV>^f$)ZVDhjo:,9h>lR8VZ5iZj8W]k?3$Vt"
    "8cTS+3<+O/9`WQ?4ohhf*WS>(B)kU*[JqZUBE2ZEo)CfP[/ZZrQN'DRE<45^;ZIp>XoIG\\5leb$eGlEG_#R%*!W]5\"'EDYD_#G,L"
    "'E;MAkl348d/U$EqZ#\"CQN1Io]`'G_56&@sZi=_>K`O46%f\\'[1]R(IT`FEY[f:7EDZ6g;JH'6]#QaDo!rq'UR/a5f(BDn`h>_9k"
    "=TGi0Y5jU`=TC5VJcHbk70'^qOoET)IfN@G^]4<5P5h0SP5[QC2urLKmJfEOIK3dV!rshO>QLi+=oWF@pAfdCH2n'IY5a=Zl2U,O"
    "CAtsI%0%p[C&lQ[')u;<mJlGNb5_/7q>Us*'*.h-$NT)aq>\\nCjT\"ZJ%flA((]XU;j8\\-=63-$F&ca$S)Z]F.63+Xt%0-_8p&>3r"
    "h>d!Ekl2@th#GLrmJleXiW&'?3<8@E\"TSQ'qZ#(F&-*gQl2MM!p]'OYiW&fTjSo>_rr;!Xqu<>hjT#8[g]&o,.f]YO)#lAlkl6)3"
    ":]T/J:B,/10`XH=9)p7=s8RQJbQ&phL]<#,nGdJ.2ZOm!.KIrt55tri^],b`#66:Q,ljkDmJjm\"[K\"VRHiNg>/-%I+70&qZ(]R;3"
    "q>ZQV6ibd;nbrdomf-AgNrR)u@K/.aQ2lU=n,B3b<rb_jKE.SCdJkj\"M?%u&2ZRIi*<0+@nc(!;&HGl5L]8(h?3&7M^&NT_0E@=;"
    "2?;2*5le(f,lm92Z2ZNYJ,o*<%fj6A!!\"_QT`:_cVZ9Zq'EH2QK`InKX8hhlir@[2)uuu<`Vr(%qu=D1(BCoD_Z(k]%fi[3<!(qV"
    ":B9e^Mu`&@n,I8*;uerZh>bb\"ErQFG!WY@`0*%XE=T?PE0*\"QDDZ;j\"4TLiL63%St?N>l]5QDZ$[/UC3i;]hW3WSjQq#?-Jkl7^`"
    "ZN-Ho,62!KIfPZ370\"#%Yl?W^M?!;L!WWZ0d/V>i1&m%/8cJkmpA\\4poDc/s+opBsk5Z4s!rtai@K4mX/cgt3V#SO9P5ca,.KIfp"
    "i;bP34odM?f`0h/TE)q1%05hr+TS#3TE*sNGlU238-&DaC&n85mJ\\a=,6455Y5WPD63+1hIfJj:^&V(41B3C6qZ\";0FT<fhci9X;"
    "^&Oc*GlV7PA,co8`W,N/*<:]l(B722)$\"OSb5W:X8H:[L])RE`2?4HleGu]N;?(G3o)H`0rVufq;#l\"E(BDGS>l_Y>\\GkapjSpb2"
    "'`]id$ioYoci5QsbPr^cJc>fP8-#Uh\"9=#SoDnF]'`__CK)bcKqu>USi;_+'dJl9.qu7Q7B)jgiT`<(4>6%+kWrHE*qu8JQjT)sn"
    "HN,&fW;jm;#lld^4TO==4o`t2.fer9$31),H2n9PUB%t-Q2ldA;#gn&g]%]_nGfTici8Ut8,kFFcMnsdC]Nl&/c[X,\\GnGenGdh7"
    "jT,5Y_Z/g!-3)m&3WR(tZi@K6m/Pl@$ior#<WM1[TE#K$T)WX,/cIj4*<JV/V>`^ZkPefg#lp4iPlRufoDco4B)m5Xk5Ws1nGa[5"
    "4oephs8E<)>QE\"J$ij*(./u%&c2cJrhuETR])Uahir1k9mf3.^r;`Vnq#:NuSGlUjli.Lr'EFm-g]&/l8,mT/rr\"qZ_uJ*`cMpW>"
    "D#gjA$NRI1&,aBHgAr8oH2md@)?/\"`>Q68REW<QK^Am!gBE4(nGlUtIdf1NnD#c-eMu_?-_#LS;])O)W[/][rEW8l98-!&uhu=Yr"
    "bl3_'4og05@0#`r)utTk63)f@o)@GFZ2JG<\"TW]GFoP_He,]7CSc0!!LB6T=VZ?Jkh#:+L>ldq+(B6W#PlMs-MuX(^8cY.WI/e`r"
    "]`<3TBE,pM-2ppF.0:\"\\pAb$i8cXME1]\\j%Sc<j5ZN#%H?3#QW&cf09NrRZ0)ZM2cL]CZ['EHY_&-3RJ8cYmk9`H^F@fSOh*rl`N"
    "(B?)gh#B,1NW;NJ63+7i])U^g\\c6mSHN/EonGi@bir>kTg&J_b@K1$A'*..p`rE@F>5n^*nGeIJI/dCO!s%umI/n]sScG5ZU]6JW"
    "HiTN3WrTp7)$#'air9Pikl8'j*<;3%XT5g0\\c7HbA-$'<MZ>:.@fQT1Rf?=es8PRhg]$C9VZ1B2L]6B7*<<#<TDo)qO8iDbMu^ou"
    "oDdSFSc>#UeGnt:D?,+c\\,PUl3<3:`:B92N70)-C0`]Gs7fX;(#ls;k,6/Y_JH4j5cMp*/oDa:=M#[8M?NB!`>lap)EW?.?eGjst"
    "p&?]G2ZPH1]Dhj2VuJ[U.KGM/BE-uk70'Lk/HL+s.KD%!S,Y#>:Atn,\\cJQ+7/i5GWW!Y65lg9O9`Ma+[f?F0+TQfgL&fHr[/an@"
    "8c\\P`bPjF#)Z^HKU&QSBX8cr6OoHF%;?,2G&H=fljT\"-:mf34a>QF0mFoOr3B)lKCk5M[e%00B-M#W;1DuR6GDu^1EJ,als/HF&q"
    "[fDWliW%a62uj![)?B.(pA[,Q6i\\))#QP85)?B^8*<6*?rr3u=^&KJ\\&-2G($NT\\r.KD4(#lsYu'EBrih#C\"I0)uji)?:BMhuE`V"
    "&ca3Xp&>g.-igs\\&caWd$39f\"mJfTTqZ#1Ir;Y(B%KHJ/6NI)b\"op=W!W]G(\\c39BF9$(V>lHebOT1.:D#aA4VYr[Zq#Bd^;usc7"
    "MuSA/d/V5fVuO.(WW/gq(]`Inp&Cfd@/`Uq_uE1+^Apt,Q2nW!L]@Y[6N9(HJ,i7Ad/X+F<<(#=jo/$UD?,h\"8cY(U?i[G2Zi=#*"
    "Yl?'N0E6S&0*\"`HZN6d\"p].o*CB3u+PPru1FT:M'IfJ4(_#?S!@fLNMoDik2UAfZBnc(EG>5q\\(kPsQBnG`jrL]EM9jSk>Bmf3:d"
    "^]3m)\"T`K@9*+>VIK.gsV#XBm=T9'8HiLn]566'1<WG#XkPrX(<W3%\"<<,Mif`+kMM>l3.@/qSQ,m&i$2ZTTPSc2Ic)uiP2&coB>"
    "PQ-^D^&Lh,_uG>g(&pT#\"onl.3rk<@*WWnRk5XQBM#SOtK`L<;#QU1jU]6Y[N;k%$`W(5``r@LhqYr)Hmemt&bPqeKFT:_.A,r\\1"
    "6NEGP0ED^c\\Gt1\\\"ooM>63&)-`rH;D4TLQDJH$>a#QS]A56*#1[/Y%E1B>Z!ci8t(`r-/CZN\"833!\"4)Er\\)u=o]'5r;V$Af)D!9"
    "XT-iN63&#+f`.cIj8]#VBE6`cqZ)!BeGjXki;^@f3r]Hc1B;Cp]DioQ?NCW:7f\\5Bh#R-JD?+2I+TTF[2?-,Gb5_28rr2<b,67?9"
    "#lniC*<:9_QiI!`XT+mlU]7Cs3WD_P&-2;$XT4pm[/Y7K\"TTeJ2uht>*ru<A*WV`1#67^%[Jdc<,60.mVuTZo`W-tY\\cBGD+9:s3"
    "_#CbAMuUQke,QfT(B7M;BE>\"1XSpBC:]DdBnc*M-i;`0Dn,Ci:!<95%#l_.0C]QEnr;Rf<=on3on,\\gT62q]#)ZKg<.0/6(FTK8X"
    "O8i2[ao>QF\"9;:!;#_./EWC@bkQ\"W_AcESIQiQ\"CErb\"q=ofQCDuduYFT0ehJ,b?)R/_\"('`YQ>@KPut-NJl#C&f^`YPeG#dJjs^"
    "X8Ylo;uXQ14ocN%\"os8Sa8achQ2hKrB)c0:>l]la@K-rA9E$gL2#p)F('$`%Hi@XW%KAQk%04TO.02U58c[QEU&WXBq#@8l+TTsk"
    "G6$J\"V?)MRZMq*-'`S=:o)=.<K)b098cZ$pklJ[$C&_]B)#RnE;?,VUk5_I^*<+1^@/mJ2,QL.27fgg5-NQ1+K)S=A>Q1Z'p&KOA"
    "?2njCl2RU\\#68lHC&\\>;q>\\\\=If;V5#QV[?Duhs!cMpQ<\\Go>(VuJ:I1B;t*AcEPHg\\m34HiL)GB`Xq.2ZDD0hZ,S8H2juH2ulSN"
    "fDc9[2?:&_m/K!FWW,lp56(ogD?\"q^&-)\"s#67s.O8l!URf:\\6S,Oo<kQ+?W*ri2<@fX(>]Ds&Sg&ekc3rh_MG6!$j]DmTck5Jlm"
    "Zi@uEV#W+I!s\"J`n,HSl4ocu2^&]>U*s&&8.0)j<!roY-BE5+6/cVmPZN3Sr[/WMorrCgR2usHf#lnK6WrFFHMu^-_eG`)@=8uV."
    "kPsWDo)CQI9)^^KfDsJ%\"9@Tb&cWXJg]-=6(]YBQcMs=5H2lLr+92QG?3$Ps+TSbI:B8uE?NB-d*WQ3@EWE9AVuWds4oj\"2.f^1^"
    "4ob-QK`=pM<W=TL(]lVr<<$>+o)8[jZ2a(gpAh]'e,E,CAcHEC3<96_L]BpFF9!H_D?+k]4od89iW..$CB$p+Y5W)7^AfGY2#uV8"
    "aSs$UYlB%M!WX#9X8puT1]ZJ6q#;!.Jc81?X8pcNgAdZB^]F?5=9,9!MuTs[Vu;&CeGn\"t494gLM?)*)W;Tm!48pN+_>RgB^&Kbd"
    "S,VFI9)gUF3<6Vikl7LZ633MRp]&M<k5Wa,mJlVSg&D$Pn,E^p/cYtR'`]<U+9:p2(]a++dJkEke,LHhnGaU2ci4RW/cYqQe,RDe"
    "!WWN,rVm!#VuJCMr;T+arVt=Gmf+F1g]-12!WWQ-$32+I&-+-Z*rtU+.feE*s8N-#o`$NDs8O>Eh#H10(]a:0mf-AhK`HZ'4ojsL"
    "8H'k7a8MG,O8jY.0`hO[i;GA1AcL]gNW:=((]c;kMZ7i!<rg;@gAf_'kl4*P('440e,dPf=TBcK-i[!C_>b>Pf`0_*_uRmZG5jr1"
    "Fo@g1hu7m#;um:*mf/4I&HPW,^&U%j`W,*#<<$Y3/HVRF9)pLC;ui3a<<3F,/-(e4nGh;D$ik5HGQ>S[.f]PLmf*k!f`+8<f)Ri3"
    "d/RJQci6N9p&D`+D?.ENM>o.-<WA3]YQ0X_8cQs5'*.h-YQ-]anGoco%0;7bQiKh[0`VU^?N?o%o)DMd-314K2Z`gUAHDW-CB,U["
    "(]_JRA,sUKiW&*@$NPbX!!$d6[f-F1h>`N82?9u^LAn@U]Di]JS,]Dd3<5<EWrF:DoD^rQmf;,C_Z0-*'*+a+ZN*>l4og?;Zi:a?"
    "])[ZeoDamNDu\\2cIf\\^41B<:33<5-?2?4Hl+onD<+opR$D#b.J>6%4q%fttqYl@r-!WFSL@fS\"ZYQ+(kHi?Y?rr'G05QK74m/X<h"
    "])U@\\,64;7a8^_lMuZTSqYtg?aSuMC2uf<G2ZQ_UhuDC.RfKPi('%Y=!W]A&1]^5L$33m%*rt:#9E6C=.03lX?2t!*<<&lsL&e1P"
    "SGu^lr;YRPK)`\"S0EDdddK7Pj:B0Y[N;TjX%KZ;'MZAV8B`=e,ErXkmDuo\\65lUEU/-#bP(][D5B)W,=o`)l0@/`4e70)ZR+95XH"
    "aT*Ue=ohn/+9#1<.KH1C\\G]2$=T?JBYlCBt$NC/-5lW#.55i_+fDb=>*WYm5\\,T2&a8]?C3rdG)aT-VdLB,Eorr$U2U&_=pG6#qg"
    "Z2jCs$NF3.f`\"/;63+%eFoNojYQ.8qWrHK-1]Jd&AH4Fa:B1@pP5jeH@0!/(TE&m0+oj7re,UNijo8ci3rbEBkl:AVDu[HM(''$f"
    "?iSFM4odtO2uZqZqu=n>lMr@6V>l;M!rqWem/Ul$6ig'`4ogcG3!$/^_uCVS2Z[4bDuVEiYQ#C=GlQCoT)bhifDgg1kl52o7f`Je"
    "?iO:0M#Yd&*<7Sih#C[[[/cm#!WW]0T`0fK7fYaR?3&m_8-!6%?iUoA8-#\"W%0-S4]Dk_-MZ?HO,65U\\oDbNa3rqGC6NH<M])_-r"
    "+okmK3<0Nh>lH\\^rr8Ylli8..'EI_(,lmE6K)cei63$6Ms8VEb561'MVZ0NoW;jF/D#^X<UAd.Q5QEkG*!!eSRfI\"!YlCs-:]L\\\""
    "<rfH(2ucqYk5PVc9)gaKF9$UeN;lrY('$c&8cUjO.KM=)kPuD!\\c;^03WJdPXoAY,:B,;6.KFVla8iLF2#p#G_u=QT;#pXrLB&\\&"
    "W;lDf3WN.[>Q877g&FA?QN,/.?2t$+^AhmHpAame-NIr^Q2psc;uhXOd/SRp?N<=kJ,^8_L&^<8bPs?u7K?']2?*p^M#TmE`W$nX"
    "qu8ANq#HTXTE#?\"?NA^XfDrnj1B%ga5l[2NM#i5/,QEW$jo5_i;#o;L5QH341]ANt$NPANPlLd_-NJ\\t(BC3/Zi;ZY=TCbf(]^lA"
    "huD:-9`<]FCB&PYec-3]=T0HDiW%+%cMs:3KE)Yce,MT3ci0gB\"TH\"4;ZE'`l2NjGRfCV0R/YJ5,lh!IIfTlVqYq*,!W_6[jSoJc"
    "pAYj-:&s>Sh#A/jcN!eA#QX5kn,N(\\0*(J@+92WH9`Y(jnc/(X#lrrarVmQ3\"T[Zah#HmD!WX5@rr3u=q>^6ibl@P>f)Himk5Peh"
    "qu6m$bl:670E;=X&HE4>!<=DG#6587li6n_\"T\\N$lMoQ;BE4M$\\,[WODZJetZ2d)h?2p,g.0.]on,O%#&cf'656-ZBP5hfdiW&QO"
    "^AhmIirB#X=9!IE$NSiZ]`/NCU]9WZ\"99_IbQ!4pbQ+(3IK+3cAcX+WEr^=_<<.sX70#OOWW)u!_uI+E<re!T@fZu<gAY:U'EKrh"
    "nGcDcAH4sq:B1Rt>l[e'4TP'PM#M2k#68uJQN6:N)ZTs?h#H72XoCokOoR`IDZ;*b('*V!]DXqn`;e$\\4oc2qa8a*X;#o)GUAqCr"
    "TE)%m-32Qq<<1SMb5\\\"5\\cGJ(:B3KW2ugPj1B9!,l2W\".n,F%$<rc>%/-FK(0`Z.l490!oIfL;b_#T)fci9.0q>?odAcRPb)?B%$"
    "\\c48]'*&sOH2jN9T`<gKAH)u:X8kKal2S3l\"oonKnGhqVO8sJ(C]GXZT`8g-VZ>oYh>\\2iYlAhHJH(T0k5X!4`r<OKO8k:Ao`)N)"
    "PQ1.PZ2Z$KE<(Lhrr+#?S-#,Z<rg;?d/UfW<r`g4L&Zc,ZMaIt8H9D(rrCOIFoFQ(6NA_=p&AD\"nGg$%p]&qIIfIOkg]!B9BE0^d"
    ";uh1C!!5sse,J8)p&BF?$NP#Bd/TL5W;d,(f`8nh5ln(f<;kJNh#:X\\N<\"M063+n&-NH=0Z2TIW9EDa*9`W*1C]$KuNW4>+(')Y["
    "O8b:ABE54:K)sF\"?2t3.')i(7>lEX^7KD3CoDL6@#6=T!OoHC#^]\"H=IfHDJli)21`W>T/8,qTI>lLu-+ocK\\\"T;$o*rg<]U&WjG"
    "!!!u=!raAE(&n+1SH,knIfZ8D9E1%LWW9.(?iUi>563>8kPor1b5[_+iW-7a9`WoIhu4;i8H;ckPQ)^)oE\":X@K<\\5/caZ,RfL2'"
    "0E?n/('#<T-3-..c2XC9W;i[nQiJ?2l2E(1('*:m!W[NGHN/Bm8-#@`n,K`n;ZNlu,64;8\\Go_4.0.crg&>%PF9&uR=9+-WVuN[p"
    "H2p_?4oc/p[/dQ4M?$r_'*,lMM#X[X3WS=BqYuBOnGWFg\"T\\;s:&i35fDk^Jli6SX[/YOQaT'0X9E=V_+TM$4aT!XfgA^.5)?4m["
    "`rHeR=T:qlli0ETPlEoH3rm_.TE!(7BE+h-,QQHq'*/gJ\"93'8T)TE'+TjM#OoGF^!<D*YFT?R`huFr#nGg'#GPo\\dV#R\\!A,nUh"
    "pA^*O63%f%$im[7!s#P,aT'*V]Dm'Tl2Q;649,B^iW&<F\\H&H*F8f5ADZAr#ir:)\"PlDm,K)aX*k5S?[!W\\&V[K!0)IK03F-NJf$"
    "#ljr*$3)UXr;_-Dci5s)FTDdKS,^&!K)^/sh>cd@XoK@@5Q+ab?2q\\>p]?i_TDc.tNrX8%@/uu$2$#<3492&S\"T\\K#70'UmYlAA9"
    "qYq!)o)5?`V>l>O/cV(9L&XsK3rk9>7K9\"[I/d\"CK)ijiH2iEq0`K8rC&t.1rVq!>iW$@b2ZVq<m/Qh\\/cbD@pAb0m$38WVec5(;"
    "#QQ+Ms8O)>p&?ZF'`e+1kPl.p/-$Rgs8UCEp&>F#*!\"%ZnGhhSkl24p3<0Kgli.b$8-%?CoDc<\"p]'%K)#to^)Z\\Oj)ZUiX`rF0\\"
    "rVn2E(]Y9N[/VWV(]Xa?mJe@1lMp>Q!W^OGcN!S;o)Bg4$NScYFoNZdK)i1VEW8'\"IfJd8Y5d8Vm/PZ9_>pM7qZ!&b_>dmCbQ'0o"
    "iW%:)'``LY*rm2Yp&?ZF2#gn_ZN0_!X8`D(8H7QH^],eaIfJ:)&c`CAYQ3/Qir:;'7fQotkl;n.jo;XeoDUiQMZ72c[f-d;[Jh]W"
    ":]PP9,lgO:<r[:A=9&U,7fQ<b:&i!.jT#&T`;l5)P5^\"4_uK!$F9%'q1B<10(B>rc7K:j:,QVi`/c[-sl2P)i)ZY*^QiHOTaT'-X"
    "iVuXQ8,rbm>QHS[B`E#N;ZQCgU]3UZ*!#d5OoUsN#m\"rC2?3CMU]7e'7fg'uIK/=+`Vt\\oDZ:[U/H=,u:&s#K])OGa+oj%lo`\"7V"
    "BE1I%-NTe=RK33_!<?X13rg-\"0E;^dOoR'5<<1;DErQCE>5es2=9.I_`rB0AnGf]md/`&&p&TL@^AmHtlMfB7j8ZXh*rqE&_>cCn"
    "#68ZBK)go2(]_#EDudEIr;T[q<rg2>)?4IO+TXn/8,pU.&cbQ)^];1M?3/=NEWDF*p&LZa[/dW8=915[(BECnV#Tl`*WQBEli)\\?"
    "XT5[-/HG/;'`R\\(_u>i\"&H4`kV#PE6&-,f5YQ#=:K`E%lKE.qM>6+Es%0:GKD#[Z<aoRn0?N5c[q>b^>aT#HEQiKVVJGtl7G6*O\""
    ">6#?;@K=OM;ulRj9E:7S$ic.b\\,S5aK`==;DZG=gf`-^,^AeWBHiPYrF8p(W#673o[K#7d0`Mpg./tju-NEZ:If;#%`W/m:\"oruL"
    "@K1$@FoKAZd/T%(ci8+fp&9%5ci9=2eG^Kh1B8?pRfLV3G5kG?_#U50YlFV#7/rAKj8_@DQiE$Fq>[2h$NRg>#lnW=_>Ytbnc3_3"
    "T`6\\Gp]*&KY5`qN2#tu%*roOGPQ$%2^&[^&Q2k_#<WG2]1]QY=CB(pF!WY^jeGqK-9E,b.U]8U?^&Z^`:B,)0Y5g$P[fF&?eH%T/"
    "1]Z#*TDou4H3![<[K'2*IfDb95l_#g@fZQ/K)j3rN;s._<rf6\"K)heLR/ZFOo)SLaMuU<f-i]h=C&ekH2?;tA9`MBtHN']>GQ2FY"
    "[K)0b!<Doq<rb5]DZJPlaoCH#DZF;IAH@SdeGmeoVZ2\\U4TI5:OT.?AF8snmcMtWY#QU@n\"9@3V])IfjhZ#5.)#uo&[K#1a/cq7;"
    "70&;H?N6Prkl7gcGlUA7=9-VH5l[/MScHS+QN6\"Ejo6q4P5drM&cZnP9`B&5>6/O?4TMYapAX@Y%fdLJaoLE$oDTg4p&NeG7KC+$"
    "e,\\D+Y5dM^MZ0FQXoFOaj8]/Yq>UNs,QJ;S#6<QZqu6Wrj8TnqcN!kCh>dEQ\"9A;u,lf@o*<>='.fe]2!rs>A,666n`rGB)pAaaa"
    "q>]a[nc(9C#64u/%fkVhm/IFn&-+$WeGgHfh>dNT#6=`&k5XcI)?Bd:%KJNi$32.J2?;8,$NTr$s8N6&q>Uj'kl(V`K)Zej3WL0#"
    "$32:NAH;Q+\\,ZF,!s\"2X:]KSX[f>\"[o)FCC8cV$Tj8Wcl:&j;TFTB/Umf,3G<rWp8FoZ1Th#@Z[,60(kDu^IM^&L=s#6=/l.0)\"$"
    "pAg$J5lUufT`8g-o)BO,r;SeX/H>qS0)p>\"SH-5#XT6uPj8X0##6.p-FT<<[NW=\"t+T=q48H5dkPlG\\&!<95&NrW5]V>mUr8cY=["
    "dJo=-J,b<)A,l`50*)\"O5l_W#kPt;VYl>XAB`N5UiW/KJq>Y^>6ici[CB$HsFT:G%OT4hMWW7>EM?#%*\\c3KHf)@6$IK'QQV#Wa["
    "ir:>*bQ*_)`;j?G^]BSu3WSdONrD0AT)Zh1huN6G6N54/XoF:ZFoQ^dJ,jos1]W71DZ;g!J,hh6MZ<ALX8a7@HN3%*B`On.M>tj$"
    "'*']d;#dEme,M?.2?0HP_u?k>g],@p&HAF'?3,!F8cKG(+93kk[K#RnOoRoNGQ=Q>SH*[0)urP1[fH%!7KAeU2?;5+(BB$eNW@B)"
    "GQCP>4T?l2o`*)7ci4:OJH(u9$NP#CrV_!?GQ2:T@fMPi8,lTh^]'r*oD[eMHiV[r9`\\>ro`4\"Og&MQ^&cj$Qdf8S3\"TVj0*rosR"
    ",QLR='EC>trr9A+Zi6^!Q2c(/dK#a9#68$0oDgrQMuRhu.KB,A0EAEYlMtJpWW--%70%<,(BEq(PQ*<;$37(*QiG)*703/_[/X>0"
    "'EICurVq0BcN!,,<WLVJ$NNKmQN,20:&nGuT`52sErO)X,Q@rJ9)mrP?2u)I3rigkV#QJTg]0tHWrARh%fe0[5QKaB2?9BLAcEAC"
    ":&oqIaT(,tli0*IGlWd%fDd9#DudTO3rmY-kl4Q]`;f0'U]9ud\\H&N-k5X]Ge,MH._Z'lAl2f$,+9=7u?N68jir=K.%fjTK(]\\4L"
    "9*!]F'E8F?Er\\N+/-#bQ5lad_70,:H;?:5,o)\\[e0`Yea-3*B4@/qAJ#m*$c-ij5Gnc!_4K)c_f0EGbc/,u%<:B/E8VZ/RS;ZW'^"
    "h#HgBK`@_H3<87Aq>^9iHN+ER_Z/Ek<<##Zkl;Y'>lQ/ODuUpZ8,st:b5XU(NrI9&ci:!E4TRJ@7K=_8r;HZrErdHb*rt[.N<!hr"
    "!!!<*$39#ap&>C\"!rs5>hZ\"2ghuE-E!<<0$*<>C)(]ZJpq#B^\\!W^jP&che.jSo>_ao<UdaoB!Qrr4JK,QJPZ`r?MK$ig\\9%KI\">"
    "e,L![*rnP+#ll=Q:&s&K)?BF0-NNZ9l2NaD&-+HcgAh$Lnc'4%'*&19!!!l:n,FR3XoQfJ%fZn9iW/uXdJmAOV>nU:`r;>)!s@Wb"
    "?N3b#8,sJ,rVuEe\"9*WISH/$Uci1!E*W`YJ)?<h=NW7H-3s&La=T:,W)ZV&^\"TETD-N@9L]`1b.N;omX=8]3#=8eWh]Dd?[Zi>RU"
    "f_qNCE;g[R*!!MJYQ1?r&HJ[.Mu_!!8H@WIaoLB\"+TU*m(]Yoa#m&c[rr@HI;?!Ws!!#Rjp]\"%hn,Tfq<rg/<df4q\"O9*N(9`Xeb"
    "GQ9`'!WfG'r;XS54oc/qDue/]<r]<'MZ@btrVu3`S,XW4'E)eKL]@/L\\H%'X&HDq62ZZhVH2qFTnH$N-NWBpsrVsq<d/KpC?N=g?"
    "nc,-Z2uisYg]-43Rf>GL5Q>O!&-&@'GlS`_0EJ?Vl2PW%fD_0=FT2FB>6)qI\"TK;=2ZTELB`5%4f`0k1N;rnW*rqH(^]:82'*,07"
    "M?&_<5QD/k3WPfQIfQ>GGlV:QErXbk7fRi8Nre#8-3/5hL&d\\CIK)D/OoN)p)?>6ef`,C\\+TSkKb5Wsl7KDHII/nm\")?4:K@0!J2"
    "Y5d_c'`e13ZN'4hn,HMjeGg3^f)N_h#Q[Eq^&N'P;?.R79)u$nHiWm?3<4:(:B-7OAH4Uf-31[Y\"or-5n,?5cq>PO:N;q0'^&`*O"
    ".KBeUaSukQ*<9UM[f;cqC]>LW2#^)Il2OT[hZ+/ebQ\"gIf`-*o\"TX;X<W?J.0*$\\*\"oq'j8H8A_W;gN1?N:W:.0)j<blKR\"GQ0Z("
    "aoI\\*6NE&FhZ'DQ2ZQAK)uhksh#;?oqu5aXr;W#]K)d>\"?2mY!6i`)D`rHqWZi=_>#6E$J#6<'Kn,OO1-NKG4\"TQ79<W=!;lMe-i"
    "D#^%*!ruL)_Z+i\\7K1+'+94D&!W_-W%03(%)?:-GmJm\"^^&FZ(L];,j0**O&d/R)F\\c3NHp]/_B_Z1PRX8Yoq,QD*NWW5*\\#lq1."
    "*<2]3o`&G%L&l>p0`\\9S7fcut\"T\\;s%KHk:-NG[tq#:a&+TN5Wbl8%N&cgVbo)B*u*WRDb$NM=MkPsoKbPr.Sh>\\Doli.Os#64i+"
    "g&L78q>]LTo)J1Y*<6*?qZ\"J5-ihTn+93Sc$NL5.a8Z5A7fWns'EA79(]aI5r;SSR+ohWD*WXdk&-2P+('#!J\"p)gG?iQ;jHN+'J"
    "7fS/B0)c(V/-*ln)$\"(F7fGRNU&]ZCI/kr&KD`1Z[K\"AK7KM9CE<$FJfDkRE\\H\"8`aSu_N_Z4f\\9E/&nU]Ku_V>or_eGlQK#ll.L"
    "q#;K;(&am+[/ft%CB'S\"3re=B])OMa[/W8jM?!,HCBA>Q4oZ;u^&D17$3:S9V#^;ieH!2]hu<`VB`Nbc-3,RrM#mGPC]Er&&cm@Z"
    "ec1m7dJb0e$3G>L<<*.&4oZE#mJ]BNGQ0/mZ2\\eE'`b*256!;:CB8/Nf`(dL>5oE>'EK3S%KJ]mRfD%?V#f]WX8oa09E/i0(&kN<"
    "<WJ0\\AH7VepAXjeC]FP;*WI>`NrUs8&cmafc2X+0_uCt^!rrr7J,^kpK)Z>^4odeJ`r93Bj8S]NnGcqtg]7!G'`]]`ci:6L7KBmt"
    "RK)jXI/pDKh#[f^(''m+9*!rOT`5#m1]Yc!8cWK(3WP$:FoW3VN<&AFciD>jdK%,a]DmZdjo#Mb)Z\\+^YQ&,6:&Xqhm/IFndfBsY"
    "UAcbFD>uNpec1U-1B'37>6&+3\"TS)oHiMXr.0.isMZCQj+p*u-PlI3PY5`bIg]#=oK)\\+9joFiO<<;gnG5eNA6i:En49+dLf)Y7>"
    "L],0kk5^hJpAb'jX8pHB&chq3DZK;-ErV[0'*(Z)=T4Wf6iZ<L>Q4[(;?!Zsg&Psi1B:_]2ZJ7+HiHS;])ZpO;#jc!B`Nqg%KImW"
    "!rus5@/jg=VZ7S86i`eYqu2ENV>l5KPlKkGT`=N]`;kJi*<.,\\_u6h=rV^p?PPq6VL&aO>W;es\\F9\"6\"L&f9phu=8g+TV?<_#N0h"
    "o`\"pln,FC.7KCg8-iaGOiVrrZ%fdOKqu7')\"98Q))?AFi!!!<*#QOi)%KICI0ECM?h#GRtnGaI.huDg<#lkJ9+oi,R]DotPeGn;'"
    "mJlhY&HEFDoDd/:%05u!$32(Ho)I/<mf+a:.0/l;$NU,)fDe#5.faMf\"TX5Vo)J=]6iW_W^Ai``(]XsEWW+%=PlEQ>_Z-qAdJs^V"
    "IK5`7T)U\\K'E>9;>lY!-;?&QSlMl&,63)T:(B?f&h>d3L\"p&?99)t1Wo`'F@`W,H-1&tATn,NLi'*4U'6ilfWGl_FUG5VIB`W*jV"
    "oDdVGJH0QelMcD8RfHFgbl<q.qYcc[XoH09irV@DCAhH;7K>^S6NFq'WrG'\\I/m\"AWrU!:q#B@R)?:`V<WA3\\T`5N%?iW7hnGbcT"
    "ao9cik5VO`@/oBj,QNDq8H39&EW7TjD#VER>l\\45#6(\\&/HGGC#6%X(V?\"+*fD`bh-ieAhf`1\"2J,g,]]DpR`,lO85@/kfXL&`\"h"
    "#l^b$\\,Q[5qZ#^Y_#K,kI/mm[H2ia$G5qC<R/dZrb5\\UD-37QTci-B77K5s\\N<$?`kl3dHW;`7coDU3>K)^c/[Jo(`$35\\Xm/YrA"
    "c2RA69E=8Uo)C$8`W4`n/,onVK`GH\\FoX,pH2lY\"])K)9M#O(L3r^o6X8lB%lh`.4@K6!#U&T`DlMj``;#[`uGlTu-&d!@X'EPcF"
    "6icr]0ECJ>kl86okl*jKIK8+!VYjKr)?At$h#Ha=@/ik#meq>/,63ArWW8jqRf<Eip&Jt-mf\"pAF8e'\"dfDB.bl@M=+opg+>6\"[("
    "/H?Ref)Ok3(BEk&oD]U,nG`pth#HI8b5W(Sjo=9=#QQ(L+oq05ao<mld/U*Fo`+R`p]'=S!rsYJnc)ShaT))9g&KS%ao;nP\"opI["
    "nGi1]qYq'+)ZVkul2TZ@XoI8X!rseNs8V?`p]'OY$ip5*@K5Ki:B8iDl2Vh(VZ5WT\"TNQC2#l&))$'=-mJtK256/Cs7K5CKM>nUs"
    "-i]_:)?>$^\\GsSK+9.c/D?/\\sCB2l_/c]&T?iUT82ZOEi/HEcj#llj`5QGKu(B<=mOT$j3eGkj7C&e/3J,_)#AcVc/X8ie3KE:K>"
    "_#MFTZiB\"a<W<m8jo5Mb'**R`PQ9nHX8b6]>Q6\\`63)uE('+11li1l&*WY*s:&p[^.fX8c6NIMo,QKCrG5rBVWr_,Xjo?(qB`L*k"
    "@K=[R/-'YheGnb5WrTC(aT6J`[K\"5GeGg<b_Z'W:ci0U:!<8nq,QRB9-ifq@g&S)O+9.K(M>eXubl=77Q2gIVo)DJc!WWW/M#SUt"
    "MuV'%nc-#tg&JDZ@K5EgIfH;HNW1^4n,L`6.faGdG6#5R=TD\\+N;mGeScRUIdfE5E5QLZ\\ec?fkK)YiOcN!82'`js-)$-uA/-0>^"
    "D#nVT5Q:uh\"oo28]Dg(UB)n.q3<1E,d/V\\s)?;Yqjo>&Smf2\\S!<=_P(')PX&chD#+9:s3hZ\"#bq#C-hqu7uCfDkdKqZ$Tqp&?\?="
    "%KJ9bd/Od['*/\"2kl1qhjo71<oDdSFl2M:p-3+YY)#tKRfDkjM0*(qMp\\uoIdJk$`&-28#6N@u(jo65!q>]UWOoLFA#lms)m/L,d"
    ".K=&\\SH!j5>Q,Q@%KHh:!<4>Ei;S''(B4aB$NP8J_>hIR_uCn[a8\\p8b5^f-BE2oN#6AuI,li;nir<Qhhu@9g1B/Ktir=B+W;l>d"
    "8,u!V9E338QiS3,h>]qD#QOZ#T`7U`2ZOp\"E<&i8B)o[HdJss\\@K44FPQ3B;6N?3IkPr!k:]SN8C&uKXJH.A'7/t@/0)qsP3rgT-"
    "\"9>e.H2fN!=T>N&i;i6E8H;!UpA]=:k5T5r-N`3+W;kEKqYnJ63ri\"VOT4;>blC36ZN/DRiVr?HUAo$1L&Smf)?EP3rW%HKg&Nc+"
    "3<8(;'`]*O*WY!qs8OYNmf2SPp]'U[$ip)&q>]ISg].6Pp&><u-iiE0])NKF.KK)?#lsAmrVulsWrMnp#QOr,)?B1)g&LO@o)B^1"
    "%KHS2qu?Zq#lkA6%05u!\"p!'Nq#;K;&HFup,QJY]kPl7squ=S6-NNH3$igP5*<>L,[f2isGQ3m-*WVH*.K:=eSc9<&.0/H.#65\\B"
    "[K.ELOT5.VQ2f,/56(N[OT7TG1]W41^AmR\"o`3&4])Vg2hu5)*,lb\"GeGm2]VZ'j\"IK#B.CB&h`,62BUo)<t8;ua0'9`XMZkl74S"
    "=T9`K>5e[(T`@\"OB`MoK(][G6s8VclaT!Rer;ZHi*<>^2s8VEb%KJ!Zrr3<*q#AnEkPl(n%05Mi+92NEkl2@t'EICtc2S.O*<>1#"
    "mJd^t!!!B,(]aI5#lkY>mf1r>kPkS`q>]LT!<D$Wqu7$(l2O<T,6/Y_q>]CQ'EH;Ug]&Ar-iiN3)?:0GrVn&A!WWK+_>aiBpAa(N"
    "kl8U$nGhAFjT!C&)ZU-D$NMOS-33<10*&rj*WQfQ#6=Mu)ZUELr;Z`q&-1tp(]Xa?$NNWrli5oCfDdB%kPlA!mf*Xp.KJc6#lkkD"
    "kPs$2&-1\\hbl8\"Ms8NH,&c`\"6aT!jm#6=>pr;RE1\"TSl0)Z][5qu6]tf`)Zdj8\\uUd/V\\s2ZW@Iq>\\nC)$'U7%KQ2%f)I#r+TOD#"
    "\"p!N[k5R4;o`#@#*<>'u%fct;oDeagd/Pj$(]a%)$31),#QX,hf`0q1li4Enrr;!X'`dn+lMi\"-&-1Yg!s%E^fDkdK&c`mOf)NYf"
    "q#;<6ZN'e$)?9a;63,C40*(nL\"TSN&o)J1Y!<D]j1&r'i[K\"hXjT\"iO70\"8,f)O(r*rsdiX8c#sli.\"d*<>d4kl3UBqu>p\\bQ$r/"
    "g]'/35QL]]oD]j3T`<OA1B8Qu%KO0As8Nl8/-&*=lMimF+TUg-r;YCK`W*XOl2M%io)J1Y&-)k6-ii]8rVnVQ+93;[&ch_,$NMUU"
    "oDegih>[oa%0.@JoD^iO+TV<;p](-jpAY^)/H@*tkPr*mpAY-nr;ZHioD^$8l2M%i-NO2H\"TVI$nG`aoh#I!G)ZTp>hZ\"&cmf+@/"
    "/cb,8qu6WrqYqlBf`0G#bQ%572uj6b!WWu9p&FR^_>b_[df8\\6%fcY2mJd[s+oj1p^]+96dJs+D'EI:q'EHGY$ig>/!WW9%`r?5C"
    "-ii'&m/I.fkPkbeg&DT`(]`+d,6/bb\"p!6Sp&Fphp&?B>#QX`$a8[(Y4TPH\\nc.hQ*WRDb#QWNWli.(fmf+7,*<6lU*ru'8li6VW"
    "kl2J\"%fk\\j$ioDh]`7$lrr3<*k5Y;X&HEFDhZ)sBg],h(&chn1&-*%;#6=c'p]('hjo7^K)?BX6rVm'%qu?$_k5Q;!,QKP!irA<D"
    "_#GJV#lsf$pAa^`-iaSSc2[hDs8OkT3WM\\NhZ)sB('#uf-31aZoD^!7(BF(,\"9A2rj8\\lR&-*pT0*(hJ)#sd>)ZUQP-NNB1!!)Ti"
    "o)B=&&HMA$\"T\\T&$igJ3s8VHc,QJS[j8[@'-NG4g3WL6%\"ooYD+ojb++TVE>$389L&chS(mJl)Drr3<*)ZUNO1'$P<df5p=*rtp4"
    "hu=#`0E;CZfDkLC#6<HW\"9AB\"q#AV=nGiOg$38]X#QP>7%KQA*2?4!_i;`WQ4TOdI#6<EVrr3?+p\\ts.ir:M/&HEUIp]'%K$ip&%"
    "f)O%qo`+L^df8_7,6/ec!<>@bli.=mjo6.t-3+_[(BEt)s8N*\"qu8/H)ZV2bo`*5:hZ'bY/-#qUnG`Lh\"99hMci<80fDkFA&-*^N"
    "\"p!W^mJd7gr;Ri=)?Adse,Rtui;`WQ'EAmK&cg_e\"9:%S.0.]o.KBkWqu?Nmi;_R3li-qbjT\"9?mf2bU!rsYJrVu*]+92`K-iiK2"
    "qu>dXq>]+I#6=;o$NL\\;iVsYn!!!K/ir@O.n,MPM6NGX9ao<UdeGmVi-3+2Lr;Ro?fDk:=r;XG0$39c!+oqZCdJqr#\"T\\Q%>QF$g"
    "kl2@t\"onc+l2TK;1]ZV:'*']df)Nto$31J7!s%0WoD]a04TP3UlMh1k+TV*5!s&2t+9:L&%KP,\\q>UNso`+[cj8\\<BgA_3SoD]'r"
    "(BF40&caQbir8uY`W+?clMh4l%fknp&-*4@\"p!uhg].*L)Z]4(-ibUpqZ$?j)?B4*1]Z>2+TV'4h#HL96i\\G3kl1bc1&qa`b5VSE"
    "#6=;o\"98K'`W,`5)ZTm=&-1Se'EAXDnc.YLhZ#)+,leh`p&E;:jT!O*#QXAop]!/P.f]nV(]_t`;ZJo[p&F:VkPkS`oDdqPn,EUm"
    "f`1+6-NGXs2ZWaTp\\td),67E:,6/5S*WZ!8\"T\\E!,6/M[4ocN%(BEXu4TPBZdf1!]aT'Tdr;YUQq#BOW#QQ:Ro`#:!%KPAc\"TS`,"
    "&HM>#$NU&''EIb)\"9;$o/-+9$.KC:chZ*!CdJlE2/cZsn_>a`?!W_Kbp\\tj+$ihp\\+95.:q>ViCqu>p\\&-0QH,QJMYr;Ro?bl@\\B"
    "li5H6ci4pap&EhIg].-M*<>:&dJj1Hbl8.QnG`[mrr3`6rVmW5n,M/B!<DfmrVtCI1B?Y=(]_t`l2Lnem/Qq^p&>3rqu7B2mf++("
    "\"9?+7*WQTK!rrc1\"p!EXf`)!QbPradgAggFmf+L3\"p!idg]-F9o`#U*bl9['%0/*_%KQ5&l2M.l'*.P%4TGokf)HB`i;Z4G.0/E."
    ",QRcBkl9ZBaSuqS\"TTJA%fe'Z)upiVqYq60g]-pGp\\td)/-#qUoDdtQ2?4!_-NINS'EHbbrr2ruq>]4L#QX]#kPl+okPsH>)ZVMk"
    "*WYp6%05JhpAYg,2ZV8*mf3(^r;ZHieGg3_^]3Hr$in9H)$'=/0EBu0p&>3rk5Q%ol2N+2R/[9h%04QN\"98f0%fjTKjSq^M,lmlC"
    "n,E@faSuJF/H?LckPl+o&HEjPrr:.@$NS*E#66(N-33!(lMjQYcN!51jo6+sj8\\fP-3+JT)?9p@rr3$\"#QPD9m/ICmr;S>K560R?"
    "df1Ei(B=jD)?\?l=q#B1Mp&F4T,leGUp&>[*p]&qHo`#6u\\c:ajqYpd#i;`EK)?Agto)B'to`#0s$igP5nGiIen,F%$o`#C$eGg$Z"
    "_>iZt\"99GB'*.M$$31,-*!#^4rr;Wjk5YD[ci</-nc.;B&cg5WnGgo9_uJ<fd/PHnlMpSX,QRN;qZ#\"Dd/WqApA`\\Cjo7[JaoCW*"
    ")Z]X4#lsi%nGiIeo)Adl+on;9.KBkWlMi(/1B?b@%fdXNpAb'jkl2t0\"TSW)b5WC\\$igq@rr;fokl:;Tp&F:Vh#G_#oD\\mm&HKHC"
    "mJleXrVmK1li.b$2#u5-lMpJU#6=2l$ih1G%KO<E4TGcgo`+aer;S/FaoCi0ci50h%fch7!W_'V\"T\\/o'*.+n*ru6=$39c!ir9Jg"
    "*rl`MnGa1&'`e44kPt#Nqu7i?.ff2@*rlKF0E;pipA`bEgA_fd!<D6]hZ#)+3WK]k('\"mG,QQd&WrFLJ\"p\"Dtjo>5X#6;pH49-2u"
    "%05)]kPrd+jo>&S1]YAlnc.PI`W$8F(]XgAj8\\iQ!!\">G!rrQ+'`\\^D$39Dlq>][Y!!!<*)$&du)?:0G*WYI)p&F=W!<D<_&HE\"8"
    "kPkM^rVmN22?4-c)?:]V)?:WTl2M.l!<<l8)$'7-%0-A.`W,0%o)CHF#QP23a8c2>kPm=<eGnt:l2M%i#65eF)?:l[)?B[7(]Xa?"
    "hu=>io)JUe0*(hJqu73-o)I5>jSo5\\l2TiE0`^tJmf*Fjq#BUY&c`1;lMhS!\"op1S])UahlMiC8kl2@to`)&noDdeLr;Xb9&-2>%"
    "*rm,X*<<bP(]Yi^$ip/(9*\"tk/-+u8bl=45-ig^U3WK3]jo=cKq#;`BmJkE1\"oo&3#QQOY$NL5.%0.4F=o^G\\lMhY#%KPkqjT#8["
    "^]3p*1&qa`!W^LF\"TT;<2?4Tpdf8k;,llWujT\"iO#64l,nGa[4nc/Xhnc/1[('*+h\"9@-T&-1_i\"T[Q^aoCl1qu8&E,66d(g&L:9"
    "p\\tp-,leDT0*(PB1B?D6q>]j^4TOUD%KQ,#8H@lP#llmaq>UHqnGhDG*!#d6oDd;>+94\"of`)fhe,KLM1B?eA!W_9\\iW&rX%068)"
    "jT\"KEn,MJKr;RE1'*&F@-ia_Wj8\\9A!W^FDqu>[U!s%<[,lf4k-NFbZ!<=JIli7\"b*<6'>('*_$q#:j)s8NE+3<0Ee$ii!^j8UM-"
    "m/Q8Ks8NW1q#C<m)?B+',QLC9\"oo#26N@f#%KP8`o`+4V'*-_c%06D-r;Z6c!<<E++onG=kPsN@pAZ68\"p!'Nci5!cjo>)T,QRB7"
    "*<>X0.008Fo)JRdp\\tBs&HMV+q#Bd^iW%F-)ZTs?rr4)@)?B%%!WWZ0dJqVo&-1hl0EB)l#66gcpAajdlMph_63.&cm/In&h>\\f%"
    "jT\"]K!s&,ro`*tOeGnt:$ip&%%KI=G,6.fG:&lR?\"9A;u%06/&qZ\"P7&-*pT!<<f6o)JUeoD]!p$39;iqZ$3f<<,eo?iPBM)$,-a"
    "3WA=E]Dl=?rVmT3nGhbPYQ.8qL&_V[VZ5cW[/VTV@K,]qjno>`Mu]RO+TQH\\XoF1Vj8PbO<reil\\GoJ.55s+3C&l3P,QR95E<!]Q"
    "]`7I#p&DZ)!!'G-)$4\"AX8PEcfDgs4ci.>PnGb?GDZC+E_uG;f]DmK_OoH^-h#G+g$32^Z<rbJc3<+[1*<?$;rVs5(J,nU/df0pZ"
    "+T<A]#lo5N_>mO8fD\\JE.fb_3C&lT[?N1lC`r>o:-33N70*#tk1B8-i'EFs0NrTXi!<33&)$%_W$NH1e9E4ti^&AcI*Wbm3>lW7O"
    "A,p]OCB,d`6iS/,Z2p3j\"9I9WnGP'A^Ai?TpARbcC&bdEbQ-&j_Z,5gao3jlXT+4ZD#bOUcMtTY\\,aqV_uGbr@K0[6Gl[aAs8Tq9"
    "6i^m#]`45sTDq1T>lRP#`W5K-p&At12#t5eEraJb\\c4\\j('1E6[f@r[2ZT*B@K>`o1'!459`GItdf;c4g\\p(2AcP3rErV($NWFn8"
    "0E<['RKeBC]_]MGmf\"7,%Jm.-RK#nZ;ZX$&%fnKaFoPYIWr<J-g&Sqg4TbZiD?(OS@0=jU;ua6)Z2a1iPQC+M9`I*QI0-,D/-)pO"
    "<rI1?+9DuPh#FkbrVtFJlMh+iV#P640*\"<;HiW=.;Z@^;/,t.u+98>Aj8X9$lMoQ99*M9lOSX)\"Y5agf7fE2apA\\+lBE5.84TK3o"
    "hZ&c=jSc%U^&T8V>QV27AH9RI,Qj#+ErUIegAeV]9`Y.j-NN?0$NP,GDuh<aF8kJ&)$!A1GlM[^rrBk7'*(&n'*-AY8cU=@5lVMr"
    "RJ[Ws\"TY.pFT2sR$321Jh>[][,QNPsbPoK]DZG\"`-N7HS4ojpKjT$e1D>l*c./uO3g&G4UhZ$:M70'^q/c_UF;?.j?UAl;:q>UNs"
    ";#j5g2?9cYdK$KN+9;iM.0/N0`;q%\\JcHtp5QF@TAcR/W=oVb+ci8@m)ZVSmJH7\\09`QL?(B@81\"99hKdf4.acN*&+[/\\,FAcJ8\""
    "&c]3;C&mW\"?2sm')$$B1V>he@#lkb@*rk'r1B)\"g,QPjali2_>n,J7D6i\\;1MZBjY)utrtE;u7(g&Q6q*WJ8&R/lLO6ik4*IK*=J"
    "9`V^'('*e&N;s:c8cuX(mf-\\qhZ\"Jo#lm6jPQ-O?6N;K6ao3@^:]Ij'rVp@--3+2NpA^Z`;ZQ:dX8c0\"./u+'o)CrTL&W\"jp&;l/"
    "^Ag1niW%d8aT\"=$hZ-j]3WP0>Dud9F8cY1XR/`0HL&a^D9`P.m-3\"qbbl:iH'*']dcMuAo0)jo2GQ2LX&cTWHD#Z'dZ2dT\"YQ)*3"
    "eGiJIMu]jTJGn(!:B4Grq>[&ek5U,9+92`J'EG34KE%&6`;]r>aSolST)mIAoD]4!AcO%U]`6\"PoDdhMq>`n^1&o2nC]MQY.0Jo8"
    "TE%jgh#Yq'8H;B`W;dt?rVt7ET)aTHG5k88RK@U0Yl3Y_bQ#oglMj`^QiLRq2#oK5?iY0E^AL\\))?A^qJH1?&XT(oo\\c?^M>l]ER"
    ":&jkc%KMRi,lc?og]5OuH2s-.c2]p+X8fR-(BEIqoDbH]YQ)<:(BDSYMZG+'N;q]3>lipa'`cAVWrEA*.f]\\PpA]sL9`I-OiVu%@"
    "1B1,MC&hfEj8YtV.KO>c-3.-J<r`:%\\GoS0AH*,>f)N8[oDd>?pAa[_j8FN.hZ/!'>lQncQN)a?rVlp!\\cD:#?N<FlNrtdMN;ql;"
    "qu,@M.KHpY2ZVD.PlU^\\HN).g$ipA/;#[-f2?2A1rr61&-NGk$;?'>i,63f)L&VS^@K9[50`Wg+Sc@IEIK0`U;#gb\"KE$r2nc+dQ"
    "\\c9YL+9:C#kl626df9.Cq>VuF/H>tTD?.lZ[/M0J%03I/j8U8'*rpuq;#mEmD>X>4pAX@WFTAlNYQ-!Mp&>*oXoJ\"mRf?1a^&SlJ"
    ",QKFs('$u,4o]g.NW@Q.0E<*n%KN\"!kl8^&\"Td]aX8g`M<<)doV>lYWn,G`Tb5W@\\5ldY[]`7$lnc($<q>Q$H5l_;n!!)]l!<7!<"
    "!WKJ+5QD8o*<6BGM?(*b'EC5q,le>RCB.94@K1'B6NDW:)?@GM@K;;cD>t[XfDj.rm/L5hiVgFhnc*J*;#XDo+TK.TB)i\\JNrgs7"
    "Z2Z-NGQ?k*9`L7U7f]([<<-)#70'Ik/H>hP3W;nVC]@!,C]F81>lP?8?iX1,,lmZ=7f\\VN[Jr8fQ2jASDu`3(nc)qtiW%%\"1]W%*"
    "B`Fe*9)um0f)JVJ@/kQRaT(B%AH3GFoDX.;1BCb\\!W]k4K`A@X)Z[eUOo[uOkl9`D2ZOm!pA`hGYQ1p-&H?hO'EER_SH+ZMblB*k"
    "49$Q+2#pDPU&aca@K9O256-*2K)iaemf,QPb5ZqkKE0R&'**mjYQ.Z'1]a'G2uoNJ&HEgOp\\nP#3WM#;,QQs+_>era^]432dK&n="
    "9)mE@'EEpgo`&%nR/b))3rfTe!<@fQmf->eAcQ-<N;l*C%006+r;Y@Khu5D3SH$\"s@fT%\"RJqd<?2uDS%KP,\\9`Xkd(BEFo*<8\\3"
    "m/Vh=L&\\\"Na8e=%o`=\"NcMrLrWrUfP:]T;NP5eVa$38u`D?\"SUg]4nbQiFo%]Dp\"QeGmkp)ZZi:?NHMnBE4+nT`629FoTYb,6&)P"
    "\"ooPB9)WZ-0*&oj@fQT2GlJT\\M#ZlB8cZ$p3WS4?IK1AgPQ024LBZ`<$j\"TP2?1Ai!s%0W.0%Zok5UnN<re]hC&h04bl:oJ$io2b"
    "%0*7+G6\"fG.0+Dh5la(KbQ#`bbl;keG5rcdRK0hs1B>r*1&rd(fDqcKC]APWDu^ONs8OAF5QIhb])WuS2#u5.N<!YlWW$f8T)VUe"
    "&,XWN3WF!r=oX!P>6!IZbPf!O7KN/]*<6rW%049F6iW5JjSr`jhZ#>2IfL&\\I/Me\"dJs^VD>lEnDZCLP^AhjH,lcQs])S]/`;c,'"
    "BE)H@)uo4'*<:9_<<7^P\"TZaH@fUlU2uoTN\\GpaQD#GU\\df2-'qu>1G9`Si-7K@?,M#Y]u?N>uaDZQ@/ScGMa)?=jZ_#I41ZiEVs"
    "1]Y>lK`Jje4o^E?\?ib'D9`WQ>)$#3f#6$sio`'4;@K6Z6o)FCDa8b9#r;T1cMZ;E1GlYGUjT\"`KklA6o-3,@nq#?ud=TDM'7fP=G"
    "4T7/;VuJRRUB'TZ-icR6KE)P`PQ-I>Q2_6njo6q6D#e5JJH0rqV>mOqnc-]17fQ*]M#cT99)kdg%KI[QqYq!)*WSt9?N:lBk5\\$Q"
    "YQ\"V'S,_^P+okpK\\GpaQPlDm+&-28#\"oqBuD#anC!!'D+56*YC-31aZ(B>*K:];dC2ul2DbQ!7r*WSD)+93bh!W]+u#QWud*ru?@"
    "63'OV'EB0S8H9q6FoYMBoDcW+h#Gk'!WWf4V#_&+,QP1N'EGWB.K=PkZN%<3WW.SNr;WVng&K\"i+97o349&7[fDkjMPlU[X9`U1Q"
    "%fhgn#loDS%0.=I0`G8Vf`9\\)+T-om+TT.RoD^<@F9&QGXT+mk1]Mh&nc*Y0fDa(q\"973W6NBIRo)OsR])Rcj@fA(^Zi<o'XT.tn"
    "[/a8-H2pM::B2.0JcEOck5XcH8H8/YXoP3r%KK`6cMod%ci4ITci;c\"DuQ+'hZ#kAh>a_Z3<0coN;`YRo_qMa?2pPt+ofFY63\"Fp"
    ",lmW<FoS<=0`ST]0EBZ'!r^\":6if@Kkl58qU]LGo^]9r+3WM,>6N>O6jo=3;704)%%KPGfIK6kX`rL8^Erduq4THZ+GPsl/[f6g:"
    "%ff#ukl5>r[/\\JO1&tnc.0-.EK`419%04WPp&E)5p&>p1pA][D[/ZBjf)Him!rs/;Du_*_\\,TV3s8E`5fDl0VoDb0W%KTH,]`1:u"
    "o)Et7)ZVr\"0`UbEf`0J%<rg5>C&eYAq#5^B?iV2I`;fi:5QL-Mkl:&K[f<o<i;_j;1&ia(3WRt8V#S^>Z2\\Y@iVru[%0.@I;?4E1"
    "<ri-t!s$RF\"T\\E!DuU4Gh>],.\\Gqopb5XR(>lid^ZN(L9,QQd&3WJ^NO8iD`_Yle#%KOEH(BN[u#ltb=\\,R<F`;`p@df:KiUAsZY"
    "4oNk02?;P3NrL[2*<D&thZ!f\\i;[Zl')PK(('\"gEGQ%aI-NHd@\\Gnbm^Ah[BWW+aRnc+FF=8rL+70=Y41]VIoI/eNnYlD$1@/t$B"
    "^&V46+TO_.k5Y5Wa8^Yh$iso<U&WmIrVlBf,lfRukPsN@&HE[Lec)!7g&=G=B`F+nUAmIY70&eWXT@/T.KJr;D?)<g=oC5XN<&SM"
    "IfJ:,'*#fKg]332H2lRtdJ`n?MZ5F0oD_biSc]B$0`_+Nec-rra8b<%rVo^pQ2kLr^AmO#QiXDn*!!,@]Dm]df)Nhk^]\"uKIK-q["
    "nGf]l*WR&Y(&r.O3WEsqC&_!/V#QVWq#I`$:B4,hirAKDHiP#`HN:/Jg&LO@c2Nn,-ie)a-NS>i3WJ(<1&iR#:B3*LU]0ud*<OXg"
    "qYquEklA'jlMlbAN;k@/)ZU3E-NL^W<<&Be@K:HL]DdE_\"p*NZhZ$[W2#rmA])So4.KKAG*s#(9MuWGLO8gp7A,m;D$N=f@h#S&d"
    "<<''#SH&NeSc=6?2?A.);u`p!2#r[;_Z5Dj*rn(siVroYqu?QnT)X3=Sc@@Bqu?!^.KITjH2k_]M#Zc@SGt)>RfD+A=T9lO^Al7R"
    ",63Z%MZ=+b/-$:_$iij!aT\"m4!!'Y2;Z;p\\4p#!i3rbHF9`TeG9`FP[])RQc#64l,;u\\9GB`Hlf_uGVoci8LqK`FI?o`0+6:&n/k"
    "*rsXfRfJ9E#QY&-kPYtm8cQp43rgT,\"9E9;M#gcY3ri(WNW5RM3WGQJFT:;!-iX;L[K-7*L&egb@/rIh0EA3SF9(;#_uGu%?N3Rr"
    "0`R\"0bl?Z%3<0EfB`KjflMi[@6NH`VKDs'oDZGLl491!6=9&a1I/b\\uU](Arh#4>Us8Shoqu.c<49-l3qZ\"tC/cg%n\"T[3T;ufJj"
    "C]OG4<WH/\"_Z(>No`F\"MSGtkRDutjqR/\\0,T`A^*qu=A0.f_U2cMqtd%KM\"YGlRO<f`,skRK.I1LB(9Rnc(BG=9,],XT-*9KE#*T"
    "@fY]n:]Tk_OoNT)XoC$Q'`I=tci6lC7fGIKFT=E%)?ARm$NY&Dl2UDU+TS>=4TK'l3rhDCGlZn*GlZ1j')i(7.g\"6#B)d/WRK0,`"
    "*rreMq#>(/q#4.i,QZ<l,6)`b)$%q^7K>pYC]K:l('#0P^&V[CRfDdTd/QrB^A^1o/-(P,dJr;.?2sa!$in]Tjo:nOC&^s/K)esQ"
    "5QEA9;ugS3\\cWlP70$'_,6)-O[fH%\"GlS$K,m%TVb5XI%IfM/&l2T]AEW;C,gAbO\\(]R_>&--/=fDiPaYlD03-if)']Dr'7W;mb8"
    "7fZ$X:]TVWQ2`$._#O`@[/W>i`;d(ASGu(Zl2Ss,<rb&W9E9VDK)TH`nG`sup&EbG^],\\]GQ5neir<lq=T%^h]Dpgh?i^!(RfF?,"
    "#lrWX)ZWA.3WL&u])NED<WG2]li1Am,QB\"ho)B1\"ci+OU&ca<[)ZVo!%KQ&!$ioGh!W_ilO8tsS>lP*1560+2V#X*fRfGGJ/c`!Q"
    "q#?$IC]FtFL]:W[f)H9]-2k+K/-%:'VuPWR*WSD)@0\"CLYQ#\"2fDg[-q>X1iU&TiHp&G[)PlU=R0`XTA1]SBm`rD_3?3'd#p]$9R"
    "-ibUp.KK&>C]RK88H=VJ2?<%B`;g\\RC&]L[nGc#ZQN(7kp&BC=jT\"0<3rnOFg&Ha*9`P7q?2utc])NBCgAfP\"'*(]+L&WJ\"=oaE["
    ":&m-M;ugV3,67N>cN\"IUrVtFJBE%r3-3,Rs^&Z1Q,QNu,FoR!m_>l\"b:]PS;-iY7g$ioAgp]#XApA^*Pj8YPI9E3`FjSo_jec-Nf"
    "ErWKG.0+2co_q)U0*$n0k5U;<_>sK5qu<_tQ2_?p!<DHc2ZUMj,QM?T3<8+?n,EFh1]W41L&X=;JcTE_7K:+%)$&t%f)OG'kl21o"
    "6i_o?h#HX=T`<=;YlL3lrVmN2qu:\"'IK5o=FoZ=Y*<>:&!!$g7DZ=t]Sc9)u\\c8H)(BF(-_Z'lA9`P@sKE'a,'EFU&f`4nM!<=kT"
    ")#u#a('\"I;g],OuqYu*Hs8S\\j,61dF*<8>*MZA&&T`:S_3WRS-AcPC&f)JVJ*<=Id56$WB/cWQb_uTc92#uY9U]2P=)?;\\rs8SYi"
    "3WS[KWW1EHIfKEIao=d0s8U^N$36:i2#n0f!<@3@rVnkX70'Ii2ZD/)\"9:mk)ZX+CFT>PE'*+F\"iW&<FMZCKkEWCgo_#HIrh>]51"
    "KE#3WDu^jXhZ$=N)?0sB>6#-5$ima9X8k`ji;\\o>)$'+)+TRN%c2UK<ao;DB0`V@WH2joE]`4T'4TMqjli6h];#e?2]`1(o@fT:("
    "\"TW?<,QKY#:]GJ9o`#d/&-1Pd;#p.d3rlVe@K8Ih70!PmAH4Ug)$#0db5[P'SH*4$,QKh)_>alC.0'GM,6/P\\1][7MXT0XIg&K.o"
    "HiN@1BE.>uP5e2U(]XO8\"TV6s2?6#CNW1(#`;e*^)ZW,'WW2MgkPlh0#66sg$33BmDue2`aoBch\"98r4-32Np.KBGLVZ0KnL&e1Q"
    "8cTq5oD\\jlC&e>9!!,(ZGQ=oHGQ@U?(B=pFaT0`g>6$/R1]V+f@K16F7K@$#;uf;dHN0rDW;cr\"JH/:B&-2S+LB\"FV)ZVPlgAggF"
    ".0)\"#6iaLm!rtgm.0)4*dJq\\qQiITrM#U][)$!V9)?B+'&HHqR_>a]>\\,XkVhuD@/?2tW>GQ=rI(]bi]63-ZXqu?cu_>[=40`W?r"
    ",60FtPlJ]%1][1J_>c1h*<6oVjT!s6HiX0GXT*JEqu;*E#lm-hZ2^KrTE!RD/c`]e.ff8B4953X5l^lbo)J\"Tr;V3FK)i.U)$'^:"
    "*<6<E6i_9._#G5Of`0A!=TJC\"fDdZ-<</Wknc($<*rt0t!s$^J2?<XS;ug>,$imO3%KKB,V?\"U8rr3c7FoYMBh>^\"Fp]!#L_#I%-"
    ",62BV#QQOYF8lXKf`)H^pA](2W;l8bKE'a-9)u$mN;l?IfDZll$io8e\"p\")k70#4G,le/M&HM\"oSH.+<rr:UMci;,e\\c:7\\\\c7'X"
    "cN&Ip&,ue50EA0SG5q+4r;S/F/-*'W*<72^W;dn=nc,TgD#i,d62t?nb5\\XE.KF#[li34M\\c4;^/HD=@ir<EeP5g%3C]B4j%KNd5"
    "0E?+naT\"-uaoCr3'ED#1/c[L(0EAZ_kPn3T<rafOH2oDphZ#e?!s!BAZ2pg%CB\"S?_#>;RX8a7?j8W6^3</RLB)e:u3WM;CYQ4V$"
    "li09O0*##Qi;Q@L62itH/-&`N2?,')*rn\"p7fPmW,QMib.faYjJH<%U7K9LiQN%[\"mJk?/I/jTS8HA&U`;c)%HiF3K4TO489)r;s"
    "F8u^L$NSo\\d/Y$a./t=g\\Gk@bm/P3.ciE80%0<.&qu.$(KE)bfbPb!4;ZFN3IfG3']);s9Zi>IRGQ=H;BE'F\\1]X-I;?,2H4TI2:"
    "AcLTd,QLjGg&FSB:&mKWQMuF9NW2-A(BF40jT\"'9)upuZOT5I`o`%A\\:]^.fn,F=,\\GqEd)ZNqA<!&Kg^At/2YlM`B#65#09)q!Q"
    "g&K:rec>=BB`OG!e,O%[FT4c0%f^qV6i]4I_Z<4,!!';(<WChR.KHLKjoC_JG5tM?bQ(99Qi@p'pA_H!:AriE?iUE3f`,:YPQ3?:"
    "&-*IGIK74a0`WEuNW0jt('!\"ecN!)08--j5F9*Nb/cZjk:&kIuU]A=4ir?gp#6=5mWrJ^l\\c;=%U&l;8$3-@mYl?caIfN1Cb5k'4"
    "\\c;O)L&gK<,QO/1`;_XnEW=Jg+TN,T%09]8.KHRLM#Xm^%KM(\\>5k`+UArI;n,FR3mK$8d`;`\"%A,jaQp&EbFmf.S7;ujf9oDi%p"
    "@/sO41]ZP8VZ00e^]0Q!%KM([C&h04=THeJUAo?8])QUI\"osJZ0*0u1>640lQN((e=9+]fb5WjiK`A+Rl2PQ!ci<)+%0.@JjSpk5"
    "[Jrl\"#lm<ma8jB`,6/M[*WX+XcMq>R#QP>7QN1%dBE5mK\"os#N)$'O5OT63uYlGdE8H>C_+9;!4Z2eJ;<reNc)ZVJiCB1O;)ZW\\7"
    "a8]NI0*%%4\"olpKU]>$-KE(!3%KL5Djo<[,4o\\%Q;?0o%jo61tIfCer(B7eAnc.SJ8H=AC;u^M1Z2a\\#^].%.k5R[H^]3a%r;aq="
    "*<:?a\\c;'s*rlWKOT/kk*rl]MOT0S*nc3D)q#;-1[/XV99E9SCJH&XMVuQ)^<r^DD`rAg7561WZmf,$BdJn:giW,tXU]49n)$\"p^"
    "pA^`a.f^:a?iR5-!WQ1\":]PY=)#spB%KGAchuG>/q#:Ktp&LBXWW,Bd`W8=)d/OCN0*'`,Oo@lPAcHTI^&S-4/-!Ba\"9?C?!<?g5"
    "(BBj&!s!lPL]1Z]FT>_I1B?Y=W;g0'^].=7,lft+r;XA/df4Ii*rp]hq>[Vup&F.R/H?C`JcEUf)up]P`W&+%li5`>g]-=66i\\/+"
    "0*(SC8-$d3j8],YJ,kf63<50@K)edKp&EVD\"p!of5QEP>fDjk1$392fY5mV_'EFm-1B;.h7f_rVqu<)`h>V3i+96?[IK)G1CB3l("
    "jo9W+-idENF8oAClN#-/_uGr#fDk7<_Z+BN0*$V(GlN?opA\\J\"D?(RT7K=h:(]Zf$(][M6HN/0hq>\\P;!<E,tR/eW8V#S408HC^L"
    "/-$srM#Z<2BDu'7UAp__'EF0nrVkUP0EAogq>[)e>Q<LZ_#H@oT`BZD&ceC#$igP5D#Y^[2?:etIK-t[^Ai$MZMt%-Mu^<fP5m$3"
    "\\,SSk#QWBS('&IXnbjC,4ocH#rVomuh>[`\\UAn!i/HG,:i;]YS'`_;9YQ3hckl?_CVZ/g[/H>&9M?)Z92ZS(&.0/'$;?0f!4TBU*"
    "j8U;'hZ*TS^Ai?VN<$ir7KA)AB`AtN1]IUY,li)g5QH$/0ED\"MdJrn>JcLQ+<<-5'2ZO-a4T@5=)us(@:]MdA$iim\"Y5a7V*<<VK"
    "D?,OnPQ14RG5p\\(=TIdeZN$6k,m%<O8cN9#WrGHe\"TX\\b`W\"Ki;ZIp?R/jbs;u[^8pA[\\a[/UC3?2u_\\!W]5#9)pOD$ildsN;nS3"
    "@fM&ZT`5`,iVq4(70!;e9E3NBo`))o\\,Z:'=o^;XVuPWR(]]Kp@K;bqkPsK@&cg)T-ii$&@K2>f5lVr,70&PP0)tA>`W'3DC]D0L"
    "I/lP51]R+If`0h.5625oK)\\jOrr7$>p&FX`;ZJ<Jn,KWm[fGRk^Af2Q[Jh`X3<6,[QN',K[f54b`W+?c2Z@%`L]A:m`;`s?d/Og\\"
    "oD]s6*!#1%d/VVqL&dYB:]NQWf)HEaF8q1\"ir>eS\\,`0$.KB\\R\\,S&\\YQ&D=4okQ]F9(D%fDdN)'*+!j$ia0+l2Oug1]T',AcMi3"
    ",QJtfV#OHqmJ^#adJkWqoDc9\"('+C7oD_\\g%fjKH,l]\"fhu=Aj9E8Q&DuU[T(]Z]!o`'.8df75b5l_)i9`VHu#6:M!blECq'EGK="
    "[/kLO=TImi)?0d=iVu4E;ufSl9E<uMiVsAfPlMR!7/tU5n,N:bO8oLcZi:gA0E?M#_Z(q_p]\"CsY5dS_eGm_l=9/'p/c[=\"*rm5["
    "qYre\\r;YFL%fdmU6NA2.+TNVb$inlZdJpTR&cf3:mJeO5bQ\"@<rr5Fe%fjHG'*.%l[K-%$_#FrGkPm:;B`K(P_>jK6FT:;!:]U.f"
    "&cb#o,60\"iPlE*2_#@[@7K?']k5Y5Vq#3AUZN(./%0/<f+96lkV#VhBB`PjH2ZR@g9E<TB_>gP8kl3^E#64c)gAetf&ca9Z:B,kE"
    "r;ZQlm/Ie#Zi;ra?i[S7cMu#dR/fVT)?2bt8H@<@-ib[rq>XUtDufP1`W?nT]`2IAVZ-_uB`PjI%fdFHT`2e-$ig8-_uF`W?iQPo"
    "^&K>XeGo7Bdf3_U9E7W`GQ=-3L]Gj&MZ9@L$NLY:9E:mg!<CsVrVqZQ$NS*E:&s2P3re[KL&k-N!!\"&?hZ.BklMlV=`;d@Ig&Jng"
    "3WN\"V0)o#RC]Ni%AH?HCoD_G`/c^n2BE549Y5f:;$ikhXfDYmQ'EN1ROoJ)T('%Y@ir9MhfDk+8i;[Wnq#Ii&[K+t[j8\\EE/c]2X"
    "1]YPqn,KTl6NG:0(BLlB+oq*35QE54.0,5)_?+'EB`L-nXoBsQ,63u.f`-X)*WY's49)qm`rQ&;*!+1^`rF$Yi;\\`8T)^GCD?*-+"
    "&HHGBV>hb?W;f9aq#:X#2#tYs%KM([E<#h8>QDhE@fRPMZMuf_rr6:)5QD5nqYq!)$NS!C,QM`_-3/Pq9)q'SmJg_t+opp/TE)h/"
    "jSs9$MZ4Rp/-$Cba8\\R./c`K_E;on;*WL6^,60t/&ca6Yqu?!^,letdC]CdA\"9;p3<rXWLp\\u049*\"qj.fa)[?iX7.>5rmJ%fg&<"
    "-3-U;mJh\\9-320g;#`ub1B:DT%0/?e49,TepA\\_)<rc8$+oo%N.0-UPSH<s7-3,7jqZ%3.WW2;ar;QBha8\\X0`;Ze;1&tY\\+ojn/"
    "OT<#nIfLMili'KV9E-[G0*\"HAk5U&5.fdioYlOFri;[$]NW0%[n,GHL1B962;#jc\"e,L<d#QQ:PJH5WJ?iMDPbQ#K[!<>Fcb5d\"k"
    "GQ02of`0=u&-2P+h?'_W8cYI_+TE;Z2ZW1DDZE''p&5'oV?#?M>6!O\\Rf=o=A,krrHiIOTErUOeA,tlp_uEd;q#Bg_`W(Yl%g!FF"
    "\"TV0qScI.;%faWO[K!T5X8b]j:&muf@K+(Bnc6K+:&p=To`)N&#6<Z]0`fl+!s-+8kl55oir=0$D#jV;ciB1-hYt^u@K7SPTDt2W"
    "+ohoLlhq\"f$ijB0G5pt1f`=J@fDh0:`rAX2+ok79\"opI[GQ>V\\E<'VOM#][<;#jMpF9%[.560@9.00DJh>b:iPlMm+'`eI:c2J[`"
    "6NAV:=9,c.R/g\"_!!'k8pAf=9[f?1&Q2a&K:]V(,JcFR+C&f[^Jc7Y0_#IF8-3,\\!;ZMaU(]_>N6NC6h&-@di`W&^4AH5F)GQ4N>"
    "s8S&X+978u<<(,?N;odT('/=RW;dJ0m/Q_X]`3K^56.kd/c_aJ,66a'P5m'4E<'GJ2uqV0ir@X1f)?*Y8HA>]\\Gs2@;#nrB>lbfD"
    "/H@m3IK)V5V>j-f[/f[q%KHt<a8b&sb5[+p-NNc<rVg[7o_mMEV>i4LZ2bF9iVs>ea8c#9\"TST(*rm_ilMjW[qYkC4('#0Os8Jbn"
    ",ll^\"l2[d_HN-2/r;U=.F9&TG$33Qqqu;?Lq#>dB!s&B$_>c@l$33KpirI^2*WYO+k5Jcg6iYj?_Z/Bko`$oNc2O@9`W%RkC&b\"."
    "g]&W%a8^Jdp])Q@<<(PLc2ZT!E<(=ccM\\=T1&pM<DZ=_VErOVg-32-eV>lDP;ue'A(]Y'HL&a@:;?$Ur70$fsrViu\"V#T]Z6NF%`"
    "9E=)P!<C@D?3!Fpdf1?fbPuS_)ZUQOgAaeGhZ.g\"LB-*.ec-]jEr_p6+olK\\D?/Dj^AhR@_uD7ec2^E9o`+F\\#65M>3WBcm8H@fN"
    "0)t29H2qLVl2Q_C0)lUc^Ab268,sn8:]K&Ho`+7Wh#Ar+X8o7#_>e9NQN1h%)?\?Z72?4Knf_mB%7KC7(.fdcmrVrDfe,Lcq2?9lZ"
    "iW#VO0)nEAW;[/)$34E4GlJ0P!ru0ulMg5OYQ2lHj8Wuro`*MB)#tQS494RE`;`X5:&q?q6i[buDuNc;=o`[E0`ZP\";u_mXV>ocZ"
    ")Z]4(IfP$\"o)JIb_uQ5*Zi=A4[/[6.2?;5+ci<5/=oS^,a8_b2ErPV/G5umfFoVaIk5VR`?3\"10U]873QN+,fYQ$!N#6;@8DuU.E"
    "+TRK$[Jp:.8,taP\\Gs,?1B?V<.f`9D2uY6+1]Rg^kl4idX8kTfh>``>p\\kR$/-)aN_uH5+Q2dNWlMmd^LAr%iE<!-A\"o_L%Rf>kX"
    "HN)7j=oT6;rVt:FWW:lTK)am2,6'@t1&sH;WrQ*!-NINSXoAn3XoJV*oD_hjU]3gagA`f+,62KZK)YiOaoARES,T2_EW9&>&HJU,"
    "ec4t8kPsB<AcUfgj8X?'r;TRnh>]#+>Q?nd-NFDO63+q'&-*@DjSg>%MZ?iZQN#D6AH*>D!s$mNkl9E;)#tWVM#`qC=o]lLD?)$`"
    "63(m';?2+FQiAoCGlVpd<rFfS)?7/F1'!mG0`[XBOoLLBG6$\\'\\,])#.0/W58-\";C/-';_ec.`3K)\\LE?iW^sfDlNb494+8jo8H`"
    "G5sl-qu9:h.0)m=&-1Jb9)pjM;#oVUf)Ft7IfF!ZX8c6$V#SpDc2VJX8c\\2VZN!Z\"9`TP@NW0ptD#fk%[JtFN$NU,)*<9@Fd/WM5"
    "5lV2lcMqk`.0.0aF8qR+K)\\jO[f6=-%KMRiGlS'Lf)JAC-3$I9(]a=2p&FCY0`VX`\\Gr*!pA^6TScJfj*<<8C*ru'8FoYtO.0)L2"
    "OoMWb7KEGf#ls5i[fD*]j8W9_2?5T8m/D/-2#m[X^&M@<jSqaN^&Q^bQ2``BVuMhXLB$*1K)TB`lMo!+>lPiFNW:1$JH$)YO9#%T"
    ")#t*Gjo=QF\"TZgJkl5Dt>lZPY$37^<;Z?:e'EDD='EDA<]Dqg/2ub6*G6#S]>6%\"i$355KZN$0hMZ5F2`r?PL!s!'9U&\\['d/a.F"
    "<<2Lf8c>spIK(Vo>lTEV3rj:#*WVB'OT2ol3<)PMZMpd%-N42L.fcaPo`1lh1]S[!PPt^c)?9g<U&WI=!WY1[.0,b9;uc1`@/n(B"
    "r;U4+li/I8f`:^FMZ=:gGQ9f*;uRF0JcBHbL];Jr.0-aTV#U2h^&[^'df4Un63)B5N;qr<g&V0QVZ/.HrVoapNrUI+!WWW0jT%(:"
    "8cN/uT`7^d9)qE]`W(De\"op(Pci4=P#QU1kg]%fbp&Df,bl:rJrVjh:?N3=lj8`Neci;VsScI^KI/b)b:B2X?kl3:9_#V=OIfK3B"
    "N;m)^1&s03^].jF+TF.rq>Wb\\s8T,\"$i_IP8H?p57K>FK7K?0`2?4ZrDZE!%HiM(cAH7&W9`O/RIfGo<g&LUBSH&Hb+TN_eX8b9^"
    "Du^+C\\c58%!W[cNh>\\&e%KTN.`r:&[D?*?1jT!L)+oj4q*<6iV568V$.f`ZO(B@&-Yl?HY4TVnin,[,$YQ$T_/-(t8P5stKPQ)s1"
    "[Jp[9=9%jk^]<-h)$%)EdJtNmhZ\"Dk\\Gnqrp]'FVec4q8VuIP6fDg@$Zi>UXPlURXX8a+=EW:4`df8Y5=TCPa3rb`MA,h8`[/YUU"
    ";?5SRaoBNadf1'^\\,]>),61L>o`'OD0`R\"1HiPc\"/HC2!\\Gs8C>Q:/lU]1u.qu9@iK`@8870!JkiW%:)U]?;P`rIdn2ukH/nGc8a"
    "m/OWrdJc`<NrP\";OoP+TK)e=@a8_e3$NZh!-NKP6Sc9<&Sc:PIM#MPsWW*n;,ljhBWW2hpAH2c370'.`k5T,q^Ah46-NJc!D?*W9"
    "0E?k.df)T6;?3To.fanrVuP]TGQ4N>./jn\\1]Z\\<:&k.k'`]rg\\c8f3p&?!3@K6f::B+2lo)IbN8,q!:8H9A'2uo9E7fS\\PG5pS$"
    "('*=n?N1*-r;LsAe,Q]Q56/4nDZ>t$56+IZ,le5O'`]T]qZ$-d(]fBlblA.P+omH!AH5*u,l`>n*ru0;)$'R6@K9@-L&egb.KD7)"
    "P5m062?<\"Aao8\"7Zi=2/-3-71R/bM356*&3m/JX;-NJ/eM#[DQm/LDmkl4'NfDtgL])FSfg]&o,li4d#[f<l<f)H*X%KHY3NW@i6"
    "T)Ku84oiM$O8gs8bPjL%7KBgq=oSs5PlT,0J,i:DQi@KoS,Wot;?.a<MZLWnCB+tI#QREr7K>XQ*rnq6E<!TNl2P>qRfFu>gAeY_"
    "L]=LV5QG?qa8\\a3W;n:GHN7d\\2#le>*WZEE<<\"EJfDb^J:&q0nSc8fm-35.debeq=5l`&+B)bI+/-1G(ErUsnN!75uaSVM.$irfs"
    "\\bkIh(BFC4!!)KilMfN9-3+,K5Q3S?)$/(__upJNPlMEs+p1F<V>o*G^Ak,2nGq,<Yl>46%006+PQ@TVk5KW)>Q>!/i;Wo\\Q2hHq"
    "hZ)@18H<6#!rseNd/OURdJOFR&cflL/c`H_1]_XufDjV(JcNC[@JlPnnc)\\k?iJ1J3<+4(R/h=/'*$>WZi9h$oDeF^b5SaJWrND+"
    "MZD<-dJs%Bjo7[JhZ(FmD#io$<WF0B\\,Zj;L]F\"G('),MOT>F]:B/E8])PS,'`\\C;I/nNm\"TMR(\\c3NFOT:=?OoNB\">lYZ@huBk["
    "qu>US2ZW:GaoCN'<WKi6\"TVC\"0*!d/8,q!:56,9p%KPVjjo=uQG5lI\\qYqK7'`d7n1B>i&70(4)N<&kV`W/7'dJpTRWW3q;MZG.)"
    "ci;/fLB--0=TDJ&ErSN-2urOLC]?Eq_#H=nK`FF>`rERKM#WM8O8n\\K&HH;?`W(5`$39&baT#!8<WKW0gAbdc1B9Q<0*$\"mT)KK*"
    "^]+$.M?!#D;ZLM3$ih1G'*'9X`W%CfP5f=tG6+$1J,hM-s8UUK>QAgF%02[o<rg/<o_npmnbl5`YQ/\\CrVm*&.KH:G:B.d$!s2R("
    "[Jf@i+9;$5aSukP>6\"6o2?4Hl,66d%g&Ha*'EFI#8cJVfB`/eK5l`846ic9H?3%2/kPhjf])_^-F8mlo*ri#8p]*&LVZ3CjWW+^R"
    "2ubQ3RK3?eVZ-u(9E=ng$2]JW)?=:JPQ**31'#2mAcP^.8H9\"rci:ZX-iqZl>Q:Ar)#q_XGl[U>NrTdmK`F%4)?Jms-N@l]3rl,W"
    "dJV>j(BApbb5_nMXoAk.iW%(\"bQ\"O@RJm]tQiFi$GQ>#KXT44ZY5_B\"*WRJd3<3RgOT-C&S,e!=IK?JLRf@%!V#Lo)/-!lpmf1?."
    "4oiJ\"2#n]udf%Ym+95(8VuJ4H/-*uq!s#\"plN+s))Z[YQG5s#k^]1S>3WKioK)bKC'*(#m_Z-,*eGa[l,QM*MD#Y:NJH44#ZiFqC"
    "K`Eh--ifA.$3f2a!s%`gT`9N@pA_o.KE*\"ldJl<-P5^gKHiFTV:]RNqa8`IGp]%T#]`0,TWrJXhOT,[g>lVA7$NOZ92urdSc2Vkb"
    "@fS.]U&PW'mJkuAa8[(YL&YZ`V>nd?IfGf9V>na=_Z(GQFoXu3LAheciW!Tl2uqV2mJdUqnGg3&[f=bTW;@>1T)ZD(I/ce=G6%@:"
    "NW<)ZB`\\,2d/RAO2?Ad;,leh`#loPU8cU.;>QF$gp]/qG0EAW_qu>=KGQ:hF+92ZHcMti_lMoT<Q2g@RmJk-*GlU/2nGc&[a8[:_"
    "!rtjl\"ote*-NIBO3rad3FT%C&\"oq-m-ie>h<WG>a8HAD^;?*]sIfSs;q#RJq4ojpK-ih`r3WOj5C&c]_pA_8pnGdP.4okK[cN#m)"
    ")?ALkD?*?1rr;in/-+`1B`EAYnGhSLUAsQZaoC<\"<WJHbT`F3S&-/7$T`7XaG5hmKm/L8ibQ!G!D>ld#Z2`PX3<8CE;#knB5QFIX"
    "dJqet2up>c5lde_UAo<7oDTp58,sG+>6&sK0)l\"R70%B.Y5dkgAH.Vg^Ag@sN<7Q.!<7ZOY5l]Eo)JC_^&NEZ\"ohd,&HFWf9E=nh"
    "*WTFEmf+.)&cg&R2uas\"ir;(>9E;$kfDdr3_Z*j@'*'fgS,fnqr;ZWmLB!YAKE/mhir>&=70(L2@fN)#D?&AjcN!&,,67uK/H86@"
    "s8U7Ah>a;O$N]u$OT7NE])M^/$NSo\\!s%K`#lri^+9:[+<r^kQh>]#*bl?#ib5Z2U)$$f>\\Glg8%fe6_li5K7%KO9DV#W%H*WXgm"
    "7K>jW5QIGW2$!UTBE8&39)o1s/-%@(GQ:V@?N@&*oD]'r&-0lQKE)Yc`rB!<&-0*;@fI,Bi;b_7ErQCFA,j%<!!&eoU&U8T-igRQ"
    "Du`u>HiO$DOT.6>BE&nNgAd?:2uMb:huDC0rr*N1,QH-j\"oo)4BE6-Rm/M,,EW?OK;ufMj1C!US`;nru/HFZ-qu7`<b5]!O2uoiV"
    "8H@lP_uO$Bc2VGW@fVnr0`S!M3WR\\0DZBqA&cbi1L]<83p]$lc:B243OT;<Z'*,-7jSoel*<;c5D?$4-,le&JHN<g?!!#msScD\"U"
    "HN62/+oj_*I/dp\\^&P/6C\\lQ[_#CG8=oWIApAZoKf`$^++T_H>nGiOgJcM2<rr5pt)ZVJjI/`C1i;`r[_Y`0hmf*FjXoEqP:B,\\@"
    "%fhCbj8MOK/cao1d/Uf[$3*6jV#Q>P$NQXq7f^7&-NNZ9*WV0!$N@[;8cXJC!rrN(df0=JRfII-B`GaG&c`.:1B0<5<r`$qPlRZ\\"
    "M?*VUkl6D;;?1b<EW6UNX8cl656-?9.0'JN63'd\\li.%eiVjJj\\c7<^Y5f[FL&`Ctn,MeTg]&MtB)fODJH,ZL0E;deM#]g@56-rJ"
    "/caf/#6=;oWrM5]rr-m;&HMP);?2%Cci6lC70*8c?3''dRK\"9,FoOT(?N@2-d/]pAQN*WX`rFBaQ2fM:\"p!'M>lZGVkl>Dtec4e3"
    "WrIDFD#^F4?2s$dFT<<[m/PK5lMmRXGlUeC:&jAUU]2)/kPm.7\\,UmVec=D')ZTs?$igG2j8Z^ja8br7IfPN/Mu\\n<JH-np<<-_5"
    ",6/bbTDnrlli2,-T)cb.('%S=mf2_TeGdMg9E4AYg&Duk0)uL_;#k&*IfI^n!W]q6i;`-BoD]X-YQ3MZ('$i)b5Wafc2W4lYQ&VB"
    "63#gAl2ToGOoVNZ_Z+9L#67[&o`+XboDd2;(&oHXaT\"R,]))L.OT$O*'*.\\*<rf9$L&Ylf(B5`^:&n#gjSq4?\?N9j$ErZ7A4TP6V"
    "WrEJ-+okdH+TS,7BE,C>VZ;VSIK2b9UB%h'HN0$*li7\"`2?12ee,U6aC&g0mr;ZfsT`71UfDgp3IfG<+b5Y$49`X5R#6<0O7K=>,"
    "`rCYk1B=][DZ;KmMZ*n_>la*g/,q4%Zi;BQj8YGF])=\\j3rtcL&-+3\\M#SY!#QRHsqu8eZ1B.pc$NLV9%g(Mc\"p!!O!!(@DM?\"=h"
    "\"TSQ'3<++$a8ku7V?\"F2li2tER/t_6:]>Y>T`@@Yir0bqDu[fVaoF$nmJ]-FOTCIAV#O?j6N4Or)?PcrS,gt:e,Sk9VuJaWkPt&O"
    ")ue.]VuLo@+TPOFD?)-d*rfOH(B4I:qYh-.r;P[T/ca#nK`J1Sp&:cf`rK!7qu&b[If<:G(BAg_IK3+ClMl>6EW@Wjrr:XN63-ZX"
    "MZ4\"`bl?DtV>lDQ/c`E^LB\"=Sc2dP;A,g?FXSuT-#6=Q!kPmRCHN<%)[fGCgVZ7)))urD/hZ*`YDZN!$2#qRpV#T]Zm/G]<A,i\"u"
    "I/lD1!rs8>$NI4.%00f:+92lPU]8dBK`;G\\\"ouRA*rm/Y?i^''#698S490'q\"opR^f)Kdk.feB)'`]rg`W\"Kg56*qK;ZN?f9)fP)"
    "%KO!<hZ&'(0E@F=7KCm;XT4I`UApJX7f['\"kPpM@@fLQMo)ItSMZ.8hG5s>t+93qm.KF\\nZ2Qug8cNr3J,T*@*rrPFo`\"plq#IMr"
    "#QX`$mJrON+o_<;2?=j!4SrOh%fZV37K>FJYlM63'*,ZDm/NCM^&9/UM#cT9.ff>DmJk?/\"9<KDr;RK3kl<aDU&US^g]-gE_?#bu"
    "RK*6b>6!=VK)SdN*roIE%KQ/#Q2l(.WrG?b#6FSt;>h@4LAs+2ScHS*$irBg(]]!`J,he0^]%mF:B7Quj8A9E[JrDk8H;QdK`H;r"
    "('!n)@K<;'UArpH6ie_:9*!B>J,g;`/-&!9X8fX/UB&[>RfDjYbQ\"^F#ln<4;?,VSSH.LG4THH%$inNO#lniBpA_Z&Pl<fE!!#jq"
    "6iX[r\"Te#jo)Asq&cb5s6i[YsNW9ReNrH`mJ,e+\"*rhE'gAahHWrRMHBE'+QfDfC]E<#>(63'XYe,SJ02?4?i6NF\"`FTYeH/-*Wh"
    ",lMud,67*1UB'lcecA&:AH-9Ba8lqS:B6ma@K2Ai&-+BaLB!S>K`?#k\\H(%W]`?:Vec51>K)jR(S,h@E&cbr4+TN)S!!(FH'*,WD"
    ")$'X8>Q7P#/ca5t(]XU;*WT(;[/\\_WR/\\$(p&FF[p]&,1!WY4YM>s^XT`BH>'Du/:56&7q)Z[#?o)C6@bl@_CoD]=$hu7Els8O_P"
    "\"TU:XQN';O*WX:]ScJ*VpA\\Ct9E;s0NW07a56/q-*<>U.U&RCY)usaR@K9(%k5Y2U<rh7[r;U%&!<=kT$3.F6N;u`SE<%]n'*!dg"
    "C]38ms8P1]hu=\\s*<6rWAH4dlmJigY`rEgR_uEL4nGaL/%KMjq*WO=_,lenb'*-&PNW=Y2iVte98-)Wf494OD&cRL`D#cWtquN#^"
    "f)H'Vm/M)+,leVZIK@pu7KBIh?N==2IfHhUUB&%.=8sHCPQ/,l.f_4&6ibI2!<<*\"_uE=./HE$T'a)nb8c^mMU&VV'!WoG&?33h#"
    "4okEW^B!^%Y5^ihb5[A\"-NNN570#@Km/G!(ec;lM3reXJ^&P_E^AfDV!s//rdJoF1$333h<WGnq7K>%@*WTCE)?@DO)up-B8-%<B"
    "YQ+:o'*(o1VuItAI/j9J495'S2#t;h1]Z_=+96Ze@0\":HQiA*/]DrKCSH:\\L)?\?'%L&]Hu8,uWiUAraD'`dk*iW$(\\(]Vb[m/M;1"
    "\"9HRC-NJ#`*WXOd.KEZQg&F8:gAgI<'*/%2%KI.BGlTT\"!s$.:561HX\"9>.q1B9011&rs-kPj$31B;Ir:]M:33<0EdSc9&t]`9kh"
    "56!hIVuQDhGQ>nd;ZKSn'`\\[C]`6CZ9E;F!s8JMgoDd8=;u\\'BQ2gIU,QRcBGlP#J(')h`9*!B>\"9;U))$$W8bl84Sq>YC6:B(:o"
    "aT&gNXSlN,huBeX!WW]1VZ-\\t0`VshfDdc0\"or$2F9!NclMmIVYluTW/--\"V8cR'8HN;:ilMhk),liSuhu=r%!!$=*VZ-_u#QU_$"
    "+oh'4<<*@+'EEU_ZiF5/ec0mopAYX'3<5lT])]nO-ig^U?iMVV3rijmAcFOd)?@q[7f_KIkPp59%KI^R'*-V`s8Q1$0`WL\"8H4\\M"
    "YPOOaL]?W>N;jOkLB$95B)^fiiW+o:@fJLi^AkM=1B9fC?iW^t!!#.]?NB-d9)PRd.KD($6NB%EZN'\\\",68eb-2rJqP5c0os8S/]"
    "s8T%ufDc!SJH/.>+oi\\bOoWi.kPrX'9E3'4/caN'^\\p%jci7b\\6ib@.1B;h'8H@!7<<-_3$38`Y.0'bW5QUWZWrE&!o)AC`T)mUE"
    "1]Zh@@K0C.AcJV-!!/GebPs*nTDpSFE<#Y32?;&'g](@Uj8T,[ir?ak`rE^P+94>#]`/ZG)?\?u@@fV;a`W$>Ho`%\\d[f?=++oiqi"
    "#6-md9)p4;@fOII+ohlK>l^#e2uqP/nGesW(B?l(h#JDp_#KDoT)]u6B`JbGPlI<SWrE\\3bPs[))?:6I(]YraF8q=%^]2IVi;[Kk"
    "FTA6;cMn^]s8REFCB+;5[f<f9c2T?qp&>'m.KH7Dj8[X/D?.-F_Z)%b*<>='4o_)Q4of'mOoRlM_uER69)p@?$NT2dh>ca>iW!Nk"
    "4T>ijrVt+A-igOP])i9=$31nCMZB=J'EB-RV#LSuhZ)X9*<;N-TE!@>g&El/c2UuJ(]`Fmec,dPW;kBIU&UJZ#QP\\A-idEH8cY@]"
    "$NQ^s(]Y*I&-1,Y5QDc(]`02Uh>B\\Ao`+pj=T<gM8cWi2PlGS#J,_,%\\GskSNW1g8$37I5*WXC`<!&Ngj8U8&?3!+gec1m7@fWt;"
    "ZiEc!RK+?._>hs`M>q)dHN2t&JcB$VblFgE@/n.E+957=0E<a+?NA+GNrOb3AcT\"6Y5cTC*rn2!h>\\,g])ZCBZN#RX/,rlS*WPg5"
    ".ffGGPQ+tg]`5#5U]9]\\h>IZ\\RfU2%4TH5tWrLKH(BAg_fDcNbV#Q&GGQ=iFo`:Q^!s\"A]ir;7D/HOc/L]9O<oD^0<$j2Xm-336/"
    "m/P6)\"9>n1GQ33nUAt8orr3*&-NFta=TAU+l2Sj'ZN'UtN;s:c*rpci%KQ\"uO8nSH.f]VNqu<u%%KOfR(BC$,c2W4n9*20rL]9O<"
    "E<%9a<WN*uSc8cl.0.s\",ll*fVuIn?h>\\c$+TFt4SH)gnrVt7E8H;KcLB$-10*(><jo8llWrE_3K)gT*3WRe3+op^(JcG6>5l_5l"
    "b5]Zb(]ZVtp&Cri3WKKeR/_:.;?0u$r;Qm\"`;cM22#n6hT`:V`%KEg8kl6/4df0=JC&dl+>5aH]])XVe63++e63,=3`W#$\"F9)OF"
    "p&2i/1B;%fMZ=\"`@fZQ/jo<j.YlN,MQ2p(Ho`#F%>5lJATE!UFW;edUoDOpRh>RT[A,rn8:]6jaWW7DH,6/,PH2nWZcMp?6J,`sY"
    "GlSWY$NSlZYQ2*3FT?7Yo_qA\\&cqk/WrF@FU]@Y\".0-\"?cMs@6.ff;C`<(tuS,BYn\"osth`;j]TTE(D[cMtQSHN93.n,F.&iW&]P"
    "?N.Y>JcE7\\q>\\P8GQ3p*A,V8c0`]5o2ZBu\\Hi[FO-NF2JEr]5@bl@/3RK*!\\CB1C4b5^,nLB*&1L]9\"-6N2`>)Zh5ai;XbsWrQH,"
    ".0*ZR!WY[i%fhgnXT7kg)#oTqf)I9$<<.7DE<'5Dl2QbA#Q\\fB<<+'?3WF@(oDQZ/JcE4[6N>U;Yl>\".=TB0:p]%Q!HN(\\[@K8jt"
    "8H:FE'ECu12Zjotm/K]X,l`&fC&ga(aoK3W(]a(*HiPGm?3!Osnc%kSZi>pb0*%%5r;Um>#lon`hZ;L3a8\\m7\"9>7tJ,bB+8H>@^"
    "s8TY0IK5!\"FT8iM9`LIZl2OT^h>\\PsB`RN\"1][.J-32]u&chS(WrH6&FT:+qmJdXrJc?nnmf2>I;ufGhScD:\\,QHKtHNJd!?iY*F"
    "(B@_?/H?jm-3+;OS,^k8?2t<4*WWkQL].V\\mJhP6Fo_(4$NL/,N;r,Aci;`!lMhe'.KCCfkl6\\D'EHec#QQOY1]S?moD\\so!!\"DI"
    ".0.Qk\\,Z7'FTCY*J,_,$Y5O[d'*.@tV>or_*rt=#o`*D?.0-FKhZ%d!(BAsb-31.IMZ2?0+ooR]J,flU=TE[GqYuua?2n.0#Q^q'"
    "S,`!Xq>WVY^ArT\\NrK7_0ED\"LY5_o0)Z[/B('#``62o72[Jp7,1B3L=3WMbPYl8\\C8,jS0.0(Ci)?:iZ+oq!0\"onc++96lkJcHSe"
    "DZH.(OoW5uIfSm<BE.5r!<B;&CB*#f6NB=N-NH@25lba$*<8S0F8tt6'`t!)c2SmdZiBq&6NHBN&-2>%iVt_6`;]r?)?:fX)?ALk"
    "/cJ0<#QQ.Ng]+5Q;?52G0E-V(>6*aa/c\\KD*<6-@rVuls70'Ol\"oqI#BE6N_GQ=66rr8,_M#_o)_uGVog&KY'A,u-!oDe7Y'*'3V"
    "5QIMXU]7+i-igaV5leRtrr4nWq#@]#ScF6?3WNIde,SJ.i;`QOq>Wn^oDc)qj8UJ+'*.>!SH$5$70$s\"n,@S3V>krCD#bm_2ukT3"
    "!WW?'4og!2%04QNXoEYGn,GNN,lkma$ilt%gA_6TBE7>t8,rVinGGZS;uj6)2ZUkthu=l#kPr'l3<10%=TJ'n,lf=na8[jo\"9;L'"
    "h>dEQF8snm[f;Kj`;_4c&HM.s^]2IVp&?9:0)uO_p]&qHNrL:'gA`c*kl3C<3WLN-.0(:c*rllR5QE86GQ@U?#65;8!!)$YFoN!P"
    "Zi@rB^Afec2uko<D?([W4THN'.0,>,RfH1`Dub7c+TUU'$39l$a8[=`\\c8E(!!&qtC&^g+l2R4P!<B_27KD'Bn,L*$?iWk#rVsM0"
    "WrEe6qu>+E!<>jpX8`e4\"9A8t%fgVMT`DJ#4TLE?p]'X\\FTBki.0.Hh+9G==ir@.#DZE''70\"/)-ii-(;ZIL3)?@#A2ZL;ejSobj"
    ">lXj(2ZHVR!WUFE5QKaBP5jD=U&?/79E,V(k5SQablHc'eGgBdN;kC.H2p>5<W93%9E7H[q#;-/qZ#p^*WT.>4od88+oaV(g&KV'"
    ")?<2*\"9AH$T)T6\"]Dqp1OT1IBr;NJkR/fYUWW8Xjjo7OFlMofBR/]ANK)]om(]XgAo)I5>L]9=6^&LY(q>\\&+7fEhs('#]^m/Ll%"
    "KE)\\d+TS_G%05hr0`]r-kPqge;?,/G-3,Lq'EHke/HGYI&ccD?aoA^In,Lr=[f:+BU]71kB`F\\(XT+1Y[/f%^9`>q1hu>))IfM5("
    "nGc;aR/[Tq\"ouXB!rs_L<<.gTdf20)5Q;Q#o`&%oh#A`%P5g18jSoqoa8ZAE<rgDC8c[?\?'*,<;49-W,&-1bj`W(>c63'7N+ohlK"
    "-3+YY7KE#Zp\\t?rZi:dB*WV&sT)V^hq>]=OaT#$9/HG/;2#m=M`W$MM[f6g;s8Qp8kPr'lb5Ztk&ca9Z-3-40ZMtaA62rG8&HHnP"
    "\"TUR`mJgo$PQ(jfdJl*)6i\\S7qu=M4rVrYo0*!$m*WTjRli-GR\"99VG\"oo#2EW?pVfDhcLh>\\]\"63'=PW;d,'U&a<T!!#+]Q2l:4"
    "5l_Pu(B>la8,s\\2%KFKKgA`)l8c[?\?e,Q'?R/g@i/c`ZdT`AO$'E9$Prr5aomf.D0df1*`4TH<!%KL\\P0`XrKlMnTuPlIrf'*-M]"
    "fDd<#9`U.P\"TUCZ])QmP2#oH5aoBunir>)>'EFd*;#g(c2?:>g`rD_3FT@a-XT&S,JH.(uOT:(75QC0O')r(7\\,XVNdJp<KbQ(B<"
    "cN*81e,ORkeG^ZmHiG`!X8c3$D?/_s>6''N!!#@dr;RW8oDSRdfDcKa#6CP!%009,70)KMF8lIF2ZN%A\\Gtdm2ZPQ5^].^CT)Z\"o"
    "LB&.jHiFc[P5p%45QGNur;U(',67-2*W[_i\"TU^d=T;P(%KG&[i;b>-oDj.:lMi.1f`1+6'*'liJ,m4]q#<&IrVm!#bQ#T^\\Gt=`"
    "!<A2\\.0)g;d/OLSIK-VQdf(<fkPlV(;ZO`7j8^,!j8[U.G5t,5g&E2q@fWn;(''0j+TQcfLB);n*WT%;hu?(EQ2fD7U]?>Qq#;33"
    ")uur;fD_uR6N@DmM#gQUW;dY6\"TY\"k-3.<ON<%o:qZ\"S6Rf<]p;uh=Gd/O^Yo)8alli4Wu4TLcJL];`#H2e*Lhu>8.8H>(VRK+<-"
    ")Z\\js&HLVd$39\\t)$#Wr,lgF74ok6T2ZTiWSH!(!ao>uRq#KUXOoWN%.KCpu)?\?N3@0$-'@K=mWA,heo-3!uG(]_>N-NF_Y63-*H"
    "r;SDKf`+D@4956XCB.K;e,P%$s8U4@q#B4N1]Y#bT)XcLk5Q+q1B=f^'E@G!\"ooG>\"TT59TDs]IZN((-i;XSmkPqO^ZN$Eo5Q`G8"
    "!<=AF$39\\tN;reTiVsVm+TRE\"49$#qK)c;[Er[cldJlT7b5W%R'`J[E9`R$Np]&G9/H@U-C&]+P_uIRQlMj?R63(9k3<6tsZMtpF"
    "eGkL.'*.t1+93kloD]j3/-,&:f`2!O(B>QX@K3P4Er_7#kPlb,li?VWZiV3IM#m/HQ2h'gOT<2s4oYcf,lg11qYpj%O8qiP*WW/="
    "h#=DT-ibt$)?)c!cMr4krVo.`df(p#[/\\;K8H:gPjSsr8$NRd<hYsk]g]*Z@HiRCO8H@!7MZ3,GXoB:>C&n85UAl,3,QM-MbQ#id"
    "WrS:^V>n7/S,d:(h#@oc[f8>fkl9oI8,mK,Rf<Tm0*&ffZi@`=oDeC]_#TAnb5[7tc2XO<rr:[O\\GuX1jSq^L*WQNHN<$Hf*WH-?"
    "g&K@taT(Z-(''j)_#Ma\\*WBXN7K<Pk@/t$A-ibn#\"T[N]cMr_$q#@2j2ZQ\\TGQ>,N<WH%ucMr:mlMi+0rr3`6U&a*N+o^m/a8bH)"
    "ec5LGPQ+_b49,We3<1Q1P5d-7oDajNf`+/9>6#iI!!'V0T)b/Wg&J#N(&o]_(B?c%\\c6jR_>gh@bQ#?W'`Z#MEWAB*1]Zk@4od#3"
    ")Z]@,*ru0;*WW,<?3\"gCA,oL,;?3]s)#t'Fq#@T!CB+J;o`3nLL]A%fO8rSe)Z[YQ0`^bD+TV9:RK4<+2uc>Irr4VO)ZVAg4ohbc"
    "pAZ`EmJlVSc2UB92uaEhn,F.'+oqH=C&ihc0)l:ZeGinVi;XSn4TJ1Vd/P9i.0(Ijg](aa)$#p%bl:iHrVnMN)?<,)!<B%uTDr!m"
    "3<?Me<<!%#iVsPkRK#;J2?4Zr,QH6m%fc_4Mua.`2uj![2?;8,7f`,['`]<Uq>\\819E6sNc2ZApJH,KGn,J\"?)Z\\js8,r_l63-QU"
    "n,GKMVuNXobl=R?+oi5Ui;XSnkl:&NaoD>>PQ.KZ`W$,B\"9@B[7K>dV2#uJ4B`ZNZDZBD0,QKLu,letd8,r_l:&ppcWrBj70*(D>"
    "gAbL[-30D56i\\,*9E.N_'`]fcDZ@u]^&KkgfDkFAp]%T\"pAYX'!<<6&\"9>b-4TOdI*<6WNG5i<XaSu\\L9`Q^E(BDtaZiC7/gAa/5"
    "s8P^l[/\\eYo`)Q'lMmX[OoO298,a_5*rtm3T`>H#%ffl8M>m\\Y)#pZ:f`2!O.f_C+?N>3Jh>m<MEr`TIq>Uj'WW\"^S$ic:g_Z(bZ"
    "&ceC#l2QV?J,cGH'`^&iG5s,m3WMqTG5``e:B2gD+onD<'`cY\\.KH:Fd/S.d:&lgF<WGVh[JrDi'*+'n.ff5AV>iCQ+93eiD?-I3"
    "l2MM!qYt[<-NFh\\5QGHs=TD.r$ign?0`OfHUB'KW'`d4mQN&?5.KIEedf3,DnGhVM$ik;Jf`0M%#lqX<DZFbW3WP0>ZN&AQ/H?^i"
    "5QJq+j8Tbmg]+&K!!#Cd3WS(;XoH<=If<@IpA]L?'`cqeSc09&D>u]u,lm$+.KJf7Fo^J#G5qdHOT6s5)ZXROh#A#f56*>:3rfln"
    "jSq[LU]2)0&cfuP_Z'rCp]!ba5QJt,/-#nT\"p!0QXT6*8c2Zf&>6\"<rG5hgJ2uj-_kl8!gbl8^aoDcZ,s8U:Bk5Y8W&-.Lc_uE=/"
    "\\,ZO0]`.O&DuMNm?2kZ?.fe6%:B1.iYQ)05!rrN)m/J\")p\\uoIZMuf_X8gWJrVs##.0&?-Y5d&P2$!%Dqu7!'B`JSB>QC,jjSu4Z"
    "2#u&(a8[+ZJc>lRl2N76,leqc*rtm1jT).X?2of_>lYK;o`)W)^AhdEJH*[i70!Gj^&JZE3r`jn&HM8!df1ZpNW8DF+93)TEW?:C"
    "hZ(=iEWFAa?N99i@fJ1`*WSA(4934tA,s:B9`WlH!s\"tn2ub?-7K?otfDgU*&HL)U,64bDh>a/JK)a:!`W%Ul3<7S/eGoOJqYqlA"
    "p&>R'\"p!`aX8d5?;?39f@K3)%<<#/_mf%n>3WK9_W;[J2f)NMc`rB*?QN9#FYQ.5p\"TVL%<raQI+TT[cmf.h<<WLkR'`^)kZ2Z$K"
    "?iXR6Sc=ZK2?3[Uqu?Bi0*%F@jo6.tj8L%tRK2@I_#G8PFT<?\\g&DWalMi75*roRHKE#Wc_Z$M64ob-R'*6qh`rQ&;.01gsq>^'d"
    "p]#U?*WQrU-3'81S,X0&I/le<+TQliD#j8/-ig\"Akl2V&kl:&M/HE0Xao=0t_Z!I5Y5^-TZiAt`8,m0$#68uJ&cgnjec3tq(]Yub"
    "oD^'9495?[mJh2,F9\"f2ec.N-#QQ:S8cT+s#QNoc<<1>E*WP*u;uf/`9*\"S`rr8qs3<3ssKE)D\\p\\u$0J,hV1a8`XM]Di'8f)L:$"
    ".0'PP2?<%B$in!@$NM(Fkl6D<1B8j(rVm]72#oT9]DmK_FoX/q2ZTZR+ohE=oDdnO_#LhBAH26#,ltXXL&^uK(]]g#U]8.0gAahH"
    "`rFcm0`Sidp&?'5;?2OQ3ro-WOoVE[.f^[l-3,b#ErQaP[/VWVBE+n0MuPm>56+shpA`D;=TBQE*rn\"q,ll-gp],+0_Z/WqcN!_?"
    "jo8*V/-+`1GQ<?q&HKWH5l`Y?df3,D%0.\"@U]7%f>l`^\\8-%9AJH)_N8H<c2')sokVZ5o\\(&tcCOT-m46N@Mp.KGk9>Q>B:k5VO_"
    "aoN(Qrr6O0>lFa(8,kpVr;V0FfDe#6^&O](.fbV1cMr%fGl?h*q>T7N7K?![L]D2jB`Q6RY5^Zdg]&`'P5o_*3W\\OGa8b<%2ub!#"
    "9)q]eH2l1i%flG*.fdKcoDaCADZAYp`W&@,Er]5>0E@pK0`W!i(]_MS`;e?ec2XO=rVoLj_>d%*Z2eG9$NOH4-ica;mJhY7%fhjp"
    "Er]AC\\,Z=)QN'>Q`W,]4jSsu7&HFE_]Dhm3KE.#4!!%EH1B5GqkPn*Qbl8^`'`_)2`r@Xl493(rCB%W@B`JM@pAb3o'E:c,g&LF="
    "k5Q+q56/+kDZCLPfDiSb_#W$d/c\\0;Sc@pRmf.D0eGkd670)QOjo9T*\\c58%hZ'AN)$!P7^AjK!mf3.`[/Xb<AcUij^&Rm-FoVjL"
    "!<<6&IfI[mm/MV:p]#mG(B>$H@fR,B.0(t\"8H?$q_Z2=is8Vfm-336/qu?Kl('\"I;RfKtuf)GsTK)_>>Y5f49PQ)F!3WLu:$NM=M"
    "-NK\\:6iUZs&c`^JM#[5L\"9=8X3rm.t/c[:\";u\\'BmJ`1I#lk;4/c_RE6i`q\\8H:7@n,Hr!%fhal:&rW?;#p:h2ZT-D\\c5Y/$NQ:f"
    "[Jpj>=9$eM_>s<0'EApL4TI_I_>b&Ge,Ls!qu8>M\\,Y:anc-0\"o`2E\"df7u\",61+38H4_NM#][=B)pWb/HDUH>QD_BL&glIU&[X_"
    "YQ%l.eGiYOXT2Z-`;dCJmf,!AdJjUTn,MtYmJe7.*rieN\"ou+3a8acjmf,WSf)IN+qYo4K6i`q\\p&HTC4od\\FL];c&S,bAG\"9=)S"
    "e,D$$&HG&r`;`@.Rf<Bg+TQukIK,o>CB't-q#>%-&-0*;df1EiNW<qrXT++Vqu7?1J,o'<&cW(:'EAF>4ocW(h#A,hJcQYf*rpHa"
    "(]Z)ek5W$mEr^Xg^].@8'EJ.4HiFo_R/JQ9l2M1m*rp6[[JrMmec,jT(]^<1KE)/U-NINS`rHYNO8q0=2#e3h;?2=L)ubltJGrsW"
    "$ict$[f8Ghhu>_;.f\\Z3WW4RNhu>D2gAb1S2umCf%00u>bPu>Xqu=&'X8b!TAH8J)c2T?pnGoNg+omr0oD_)VVuRS5nc#9`PlR<S"
    "f)Qfj[f8o!$3;RUhZ#S8mJuGM&HGZ/G5ilhlMsKV0*!3s+okF>-i\\bu2#i=2h>a/J;ucmuIK8U3?iSRSOT=5;0*$\"mir9eqp&>@!"
    ")ZTj<qu-s',63Z&!<@QJC&fmea8[\"VLB\"1P9E8W'f`3]++TV-6C&]+PU]2G:WW3;)li2)-@/s+(%fh:_62t*gg]-dCIK8U39`PG!"
    ",lg^@LAs+2_Z+6J^Af\\`nGi(Z63-f\\WrED+jT\"<@;uh%?;uh4DBE.B!fDk@?6i\\J4aoC,paT'WeVuV8G.faMf&-*^N'E@4pf)N&U"
    "<<+9E7/uZSYl7>s\\GnDd+TN)SoD`G'<<+NL-iiH0FT=i1('(rG561?Up].,i*<>!rGQ0N#2?6k[#lm<mmf0*`<rWd42#u2,IK'KO"
    "6NC<jC]E]\"XoD5u*<6`Qr;SPQn,M8Dr;^@.U&[R\\;#iKS\"99#6kl9!/rrAkqC]Ga]AH2N+S,_CG:]D\",R/cLPs8NE+56-uKf)N8["
    "m/LPqEr\\Z/p\\kBtT)V.X9E<]EL]=sc!<>dn&c`sQ%0-h;L]8_%9`WcEJcDhO\"TW]GnGheR/cbSE_>jH5q>VfBf`.`H2ZTTP%KBZ5"
    ">6\"Eu\\c;X.-ihm!qYq`>1]RUX'`S163WR;$<r`R-R/SB3D?*c>K`2egli;P8?2iXZK`A%On,U?+63%Dol2U,NE<*?E;?3Zp)$&at"
    "YlEV]_#HCpL]C*Kjo5_f&-.Ib_uE4,3!$bn2unF.\"TS`,UB!gcp\\u?9/c[L('ED_D+oiAXjo<a/If]'=nc-3\"YQ,47B`C3q\"9Dp2"
    "'EF['.0,q>-3(^Y?3,EP8cT(r%KJEfAH6iQ7KI$\"6i[f\"[/mB/Sc:&;\\,U[PV#Re%!<C%=%feWjOoMrj`rFQgp]#F:K`>lg=9(2Y"
    "/c\\NEL]C6O`WXZge,P4'r;[K18-&Md(BKs*2ZNmYP5kR^aoNO`Gl[.0M?'OT(BA=Q!rtdj\"TZ[DpAmPZX8g':kPpnKVuT?g,61L>"
    ")usIJZi:+-Zi::2C]MWXnc$6%bl@A9j8XB*ir9MhM>p*G/-#eQ:B+&h,QL.2p]'(L*rrqRWW-$\"_>h%F_tqCQZi:^>%KNR1G5qmK"
    "l2TB8iVtV4:]M^?g]'869E6.7:B8lDf)IH)q#C3jf)MuSs8P@bIK(Dh;uicq&-.[g@K?$\"V>j0g6NHHP9E::V,QK7n)$#m$GlL55"
    "\"95\\,r;R*([f9Y55l_2k:&XM[li5iAoDb3X3<8jSFo^=t.fe?(e,L9cp\\uWA9*!<<b5_28-ih9e?iV#D5ldDS!s%ol@f^rVPlJ8o"
    "9E5D\"\"or37M#T%+R/e*(/-+H(\"oo26(]UZ=JcL`/4ohheOoRZGCB$R\"5lf:3`;^)E_Z(JRY5[M^BE38W3ro-W2uo*AFT9&S(BD8N"
    ",QK(i8-!#t,QR*/S,a?*3;tu>joBr4WW0O/?2s3l/H?.Xj8Ue570$QmUAku/:&kq-_>h^YIK8I/OT</rn,J+AAcVH%_uKQ4M#bd\""
    "jT!*s(]X^>$32LT.0*KNU&Vn.XT1*VB`QZ`li0-K\"ooG>L&_&No`+[c\"os;VQN0e]s8RWLquN;ef)LX.!<B5$GlS9RdJa1IiVsu$"
    "6i`GN`W+0^mJd=ijo@CAr;Hs%ir;[P+94S*/-$pqir;dS9E:FZRf=T1rrBA)c2V&L8HAJa8HAD`JcF$qiW%m:V>nL6X8m;AoD^NF"
    "&HGf2Z2a%gfDetRh>^d],QOV>)?:QR;ZIF0[f73F*WXaj-NFh\\\\Gu.\"Q2h[#493P(bPsa+[/QBkjo?>#:B0e_%0.aUiVugVp\\tU$"
    ":]NQV7KE2_DZ@HN2#qOp8cH[/c2Ylb;#n3.NW/tY1B4KVir@(!0`>,S\"99&7&-+]j2#p/I\"TT29+98;=9E=V_/cb,8lMmIU9`Q[D"
    "C&mc'SH'`349.#7!s%K`9`PV&qu?Nm\\,\\2_q#A83I/jQR-NK5-l2QY@p&B[E,66Es.f`!<)$&Cj])UUd*WJh6H2eZ\\^]2mbc2L-3"
    "KE)ni%KMdoG5eoL561!Kn,MqX+TU*n3<31]OoU(51B9lEW;sp;p]#45I/ns$1]Yf#^&KP^/caT)mf,$B%fd(>bPs*n^AfAWd/WJ4"
    "SH(8Bec2`NC]@`@2ZKu\\aT$>]5QJn*@/j.)*WIbm3<7k71]YMpC]FkE4oc>u9)ug.'*(8s=T@UbZN&8Ns8TM,P5qfeci:*H+oq<:"
    "2#sQTr;Tn\"<WFrVE;pXPZMu!HZi9FnA,op9bQ\"gH2uo3B2?.+bCB3,hli3UWQ2qX!aoC8uAcRejGlVse4ofa*+TPdJ1]WL7^&Nlg"
    "#l_^@4TK!lFT4`.\\c7*YB`AG>;ugP1(&iFX)?<A0l2M%iUAl)2/HFu62urUN1B9<5;ZIg<GQ?h(JcAIFs8VopTDtVbC&f.PP5e#O"
    "DZI9H>5r79HiWsAB)oRDM?$ZWaoC2s@K9\"#RK)LN!!)fo('#re]`5/53ra't3rnaLq#;]ARK#kZ8cNK)2ZJ.)_>i*dOT.NE:]M72"
    "g]&&i9E:4TXoAM(nGi@d/c[=#QN&W=FT/lO>lX^$:]M%,/ci`eD#[Z=1]R^[#QSE8,QBe)GQ<a'm/P**p&>j/^Ah76$35MRgA_-Q"
    ")$!k@0`VCX`;b/`BE,C>ErWNHdf0INK)\\=?')r[H8H,dl%KNj855m/7.0/H/3WN%X=9)V+)?\?Z7QiLaul2P`'T`6eJnGgf61'#c'"
    "2$!1He,BOO;?/HPN;r;FhuDg<p](9nHiO-GE;p(AjSoDaZN,RVQ2ec%Yl=b)('#6Q]`1M&\\,XPLRK*EiKE%\\G\"TTbIhuDa9UAkl,"
    "aSqq6q>][Y9E54q490:!8cT8\"@0\"=J[/YRSBE/SDD#bm_/-&uV]E#/8f)O%q-3*E5SGsE+_uK9+Y5`YF+o`M^3rhSIDuYFhc2_MW"
    "]`0#Q-ii]8GQ?+krrD3^6ico\\DZNf:'`_54)Z]F-dJkcu493J'hZ'>OO8lTcN;q0&l2T644TE\"m70$*`9`Q47@K>frnH:9@gAeP["
    "OoW/o-iil=X8qkn&HB`K*WQNInGjg7^&R9q%KL;Gq#=FrXT)Q+q>X4i49@A>('*1j#lq%+9)sYG6NI&a)$&dtM#RYZ-iii<2?4Tp"
    "#lao*mJj0d%KQD,&-(5\\f)L@%/HG_Kf`.-7C&ekH!W_3Z7KBjsZiBFmq#@8lqYM64]`/ZGgAh3Q#65S@63%AnK)d8!B)`&8j8[1#"
    "6i\\J4\"ou(2VuIh=2#nWs;#lg[*WS;&])Mg3q>V93&cceJ&HFE`hZ#/-#lmg&IfIao+99ji3rf6\\XSuT-EW?sW)#u#af)J8@3WL*!"
    "Jc-DcjSp/!T)WI(.feN-AcN8?5QDGthu=u&8H@]K2ZUktJH+^1+TU*ngA``))usdScMsgCq>VlD)$5-b%K>#[IfHkWFTL:tk5l:s"
    "!<>mq8cY[ejStJEQiGV9+oi;W2ZP<-kPlJ$3WM8?OT-$o-NGRpmf1f;M>n1gpA[J[)ZWJ1T`<(4mf,TSAH4akFoTP^*WL-\\_uU)B"
    "*rluR1'&$gMuX1bNW8bQ9)pmM-ic((!rr]/p&CE[<;mp=`W&I/>6.4oDue\\nq#@u+kl2V&f`.QC1B=QW&-3@E$NPt_FoN!Qrr;?b"
    "BE+Y)(]aL6Y5amh)ZUKN(]Y<Orr6U2EW6IJqu:I36icWRPQ-76Y5jmi!!1CF63%f%M#mGP_u9Z:3WFX2(]`UrWW-3'V>n@2p\\uB:"
    "jo.XJ4oe+RS,[1$&HH_KhuC4c:]Ma@O8n;?o`&D#p\\u`D6NC9i8,s8'0)knO:&lR?q>Z9NcMtETg&Dff&HFTe8H0(unc*A)AcNhO"
    ".KIco<r[4?=o]!3c2_PY$io8d'`e+1ci4+J+ooFZ1'#Mt_Z)7h;u_=Hk5PYc\"T\\2p$ih(D3WR%srr;Ti-ii*'5l_/jRK$asO8h]M"
    "PQ1CWpA_)k0`\\3SFoN-U9E45Umf16*q#*MZ.0(Fi,QK+jr;YLN,lmW<g&HO$g&E2q<rgeNnc)Me>lY`B@K>Ef2?,E3+TOM&rVnhW"
    "8,rnq!<>\"W\\cB;@G6$=rD?'qB3<7%u]Dnl1q>\\tE'ECT%0E>M]p&DT&bl?2m>6!+PLB!/2.KGG.DuLaW!<<?)o`#@#+ob7:5613Q"
    "\"p!W^!!(RL8cYOa=TI%Q0*!^,4ogrL+TMuP)ZX.D.fd?aZi;!F*<:!Wjo=`J&c`%7[/[?0QMrfC\\H!`PVZF@.a8c&:5QHN<FoY5:"
    "&-+`j=9.RbeGg`oM>p]Z8H@HE63'LV;ugJ0R/\\')#m&HRNrTgnVZ=a:#QOi)%0-_8C]K=m@K04*!s!cLIK+s\"8,rAao)97&:B\"c'"
    "MZ4%aYl=\"gC]@uHk5NC#63\"@mBE)]Hci;PqgAb7T3<2JJT`;_*&HJ*ro`(ZcnGc,]AH;W-YlFLs=o]<<U&TrK('\"gE/HDsS!<?p9"
    "GlW3k1][CP;#mm$2?62H'EJ\"0e,S\"tYlF(i^Afedq>]d\\G5pG!`W0'?o):*=4THW*;#e-,L]@;PlMh@p)?>NlE;uI-.f\\l8]`7[)"
    "4odJ@j8V=D\"9>D#)ZU'BjT!j3(B?r*!<AMd?iX\"'-NLCN&-1_imf/OO]`0Sa\"p!]`h#G\\\"TDsrN_>bVX&ca0WdJmbWec-!W/-$@b"
    "_>btb:]I[!PlF/Pli5--/c`?[ci3tF\"98H&:&sqd&HI+Vo)G'U`;eZn]Di?@5l`eCZi:R:oDc,r(]XpD!W_cj*<7,\\NrMfQkPn'P"
    "ec)iR]Dnu4mJjj\"ir1S2p]#45,ldrGp]\"=p&-2>%;#ii]ir:,$0)u(SA,r\\1ir<!Y\"9:I_,lkLU?N?&c\"9A/qV#To`kl1edL]@/L"
    "mJe+*$35MS(]^Z;UAlS@/cYtR63*;N,QH-jNrLC*(''m)k5PSbp\\ucE;ZOH0@fNV2rVsk:Y5\\Y*T)UGD(')nboDd&7)Z[;G/-)XK"
    "8,sY1eGjjqm/MD3PQ8,k:]N!GI/j<KSH*g4#lqU;/H61[eGh<)*rlZKd/Ur^*WHZN])P8\";#f_YfDd6!aoCl1p]'(LIfD,&lMp&I"
    "$NP_W-ib(a9E6@=^]0Gr!!#Xn-ihWoGlKQ!7fXV2H2id&-3-40l2QM=ec#mU0`VFY&--SJ'*.k.])T2<C&B=Y\\c5b3:&pjb_uK0("
    "63+t(&c`OEjSp\\0(]`b\"1B9!,/HCJ(3rfNdrr4>FO9!2u#lsr(DZ:(Er;Y:H0)uR`kPkVa.0(ard/RPT(]\\@Oq#<,M'*)tO;ZJu]"
    "n,JIK+ok^FFT@*p$30o&!<2Bcq#@8l_Z/<h@fS^n560dEnGg0$G5kkK)uuN0hZ*-GM>tg\"'*%k//H:>%7fYmV1B9K:?N;JS<rc_0"
    "S,\\<Fkl21o%fk/ZD#gj@*WWPH0E@jI>l_eBiW%p;1&e]_JH&4A'EF6p;ueu[Wr@\\O2#nZt.KF8`<WKo7p]!P[o)IVH@/kiZSc;Id"
    "6i\\Y8;ZCY9K`?#k=9/U+Fo^_*AcM6!ec.9&T)d^I63*SVp&Do0<WEm8=9*=?qYod[huC\"^huDd9R/m'_ec-Nf*WRem6N@o&@K>ot"
    "WW&:bp]%l*`rB$<8H9%sV#T-J0`W*l.0,,&\"T\\N$qYqW;!rt\"SKE#'Skl7+Qj8U5$dJmn_'EE:UV>s3gY5gK]NW8hS`;f-&r;Y+C"
    "*!#:(XoEhMNW7f6%fdjTb5F:\"$NM=M\"9=8X)#uGmq>^?k'EIb)8H>4ZqZ!,d6iaLljo<j1]`4u3;#i9Ml2I%Mrr5gq\"osDYa8ZnT"
    "+94+r%KM%[!W^=A`;_q\";?/$D5QE#/IK6hWkPqFY)?:?Lrr;ipnGag8*<>F+3WQqp\"TT#3C]>FU!s$@@T)\\3X%0.:HnGe@F+TQ!O"
    "$NR@0$38r_o)JUef)L7\"5l_GrrVtgU.KD1'/-$@a'``aa>lQ&L\"TVR'/H>SH$32%G_#IsGdJm\\UR/cUS\\c9_Mg]&5n>6(,m[/VKQ"
    "eGo@E&-2D'+93Yeq>]^ZT)ch0.0(4c>Q?qfhuD4+I/r:,8cTJ(W;k!>.fZgS('%bA)$%bX8HA)Vao@Y,0`W-m&HLkk>QF-j'*'!P"
    "1B9N:/-%X08cU^Kg&DZb'*/%3h>bRrZiI6.eH#XL560sJ?3$Jp\"TYV'/HAED6NHEO!s$[I1B<aAVZ2eY)$'4,cMplE/-$(YmJdIl"
    "huE6HcMrOtO8h?B=8sQG3rlG`0E<-o=9.Rbec0LeU&`(11]VRsB`:@!FoVpN7fYjT:&p@UWW4mUqYq<2*rsmle,L6`jo6k3ec9+X"
    "i;^aq-i\\/d=o[^c^Agq.lMn<mYlEPZn,F:+DZF\\T2#uA1JcA4?PlO8Rk5QA#+95OE\"9?dJ5Q<hF7K?0`aoCZ+493S);#kS8<<+<F"
    "K)g`-JH4s7bPs?u=o]KACB)]]+TNG]#lpFo7K;NMqu7c=li4a\"XT,7!NW>LJcMtKUir@4%VuFX7&-+$W;?6CiD?&\\sBE0F\\^B!9n"
    ")up!>&-1Ja8,sJ,kPm+61B9!,irA0@f)I`0&HMJ'gAe\\_kPlb,=9+lkf)H3[A,sjR#lso''*'fg=9(Mbg&H-nn,G9G;#ju'1B7[\\"
    ".f_d6eGk(!g&JY`\\c5/#OoMrkf`0G#*rc3?3<2hTMuVZ63<.h7i;YJ2q>[5in,H\\nYQ+4o>6$#NnGeUNH2n0M^&RBtl2TcCb5\\79"
    "a8bB'(]`h#7f^O.p&EM@1'#f(/HF`/HiV+b8cV-Wo)I2=\"9;'p(BCN9Z2Y:6,6/\\`kl3L=\\,^CH!s$%7T`=if=9.:ZPlCgc(B?Jr"
    "n,F1(^]+K<0`Y2R#6;I;_#K&e&HE[K/HBPdkPp/5fDh$6AcS\\-0`Srg$NG>M)?=OP_>hp_$ijQ4/-*oo5l_Pu56)T%*!!;F;ue*B"
    "J,nF*-id-F3<2_P[K!l=,lf7l^AlOZmK*Rmr;W)_70$NljT\"0<!!)ip(B?JrRK)pZ/H@L*KE*P&>QD#._>]GomJijZb5XR(l2OW]"
    "iW&9EnGfWj^A_16T)W*s)?>Kl_Z/El@fQT2iW!']q#;Q=bl?8o(BDMU)?:HO*<6KJ*rm#UpAZ$2[f>Li%fl/\"#QTPYB`QBWOoPI]"
    "kPZb.T`:\\bkPqde,QQKsk5YJ]0)u(Se,\\)\"'EB$O)#u8hiVth:>Q@.l2ZSa8NW1:)f)I`02urLKk5Y;X&-1&Vdf6?Ibl93oo`#d/"
    "jo:kN#ll=Q;ufr\"rVsb7dJpKO/ca],ec-9^'ED,5,QJ,NhZ\"]!*rojPrVu<d2?;\\7BE3&Q@K9C.@fR\\Qrr>If\\,RcT!!(+?h>[KU"
    "4THi0@/_\\W+93)Urr3l:NW1s<h#@rdpA^0Q1&qFW!!'G,\\GlU1Z2ZiboD]4!cMp-1#QPM<1B?kC[/]@iW;g`8ci<qC('(rG,6/V^"
    "1]RUXp&FR_+TNVbg]+2O@fZ-\"5lb0j2?;e<2uphqaT1/sf)H?_VZ,u_rr4)@3rgo6cMoBoFoN9Yo)CfO\\GoD+j8VIHUAs-N5QJIs"
    "&cghg*<9+?X8h8\\iVrrZao?D^$NQImg]'nJ[K#n!('%>7,lii&p&D#l*WZ-<,6/#M!WZR-Duf/&p&FU_B`Nke+93_g#lm[#2uo-@"
    ";#gn&;ZIF1QiH(FSH&*Yq#;fD<<2Og9E-sO^];1MgA`At-ij;ID#OnEo`*\\G*!$!<Z2Ro,d/PBk\"9Ilho)D>_kl2G!CB.N<\\Gm*?"
    "*<72^&-)\\10`XcFXT.>\\\"98f0.KBkW`W,`5a8b9$G5k)58cV'U`r?/A2?;\\8/-,);GQ@\".Q2p^[o`++S-3,1hWrK$tNW2-AWW/[l"
    "q#C9l%KJHgkkt\\cOoJnj(BBj'eGh6'@K7_T5QMGsr;S;JnGi%Y%00u>R/c1G1]TW<'EBBY>6%k-c2[\\@r;Qs$p&Dr0K`DeeDu\\)^"
    "bl&jgo`)i/o`+Ubbl8(O8HA&UL]@Y[JH3jlZ2`SYmf-AhS,^M.;#iWW/-)jRQN(4j/-,2?f)Kaj;#k_<0ECM?ErObl(]Y0Kp\\u<8"
    "2?<UR'`cMY4TJ7XT)T9#8H9;%R/_^:f)GgP2?93G-iahZ6N=n%\"TX8VH2rs+<<1VMQN6%FVuX[6oD^lP5lX4Pkl:5RgAl3mAcUQb"
    "QN6p_/cbSE)#tcZ'EFp.l2NF;^&K#O;ue*Bj8W*Yli0TX*r\\8%5lXseUAt)i'EE1S4oj@;SH(nT7/uNO,QKLumJlSR3riRdXT-]J"
    ",6.]DoDe\"R&HG,th>ab[Mu]mXq#AP;?2m4j(]\\FR4900tnc(*>XoPm0pA`56-ic^:2ujcq-NGInjo9?$$NN3f!WZC(c2ZGr-NNQ6"
    "!rt+W8cY@\\>la!d`W%Xm(B?>nkl:GX>6)bF9)oq3,lj\\?JcA(:A,m#<f`1@=,60V%'`dLu2?93G)$&t%U&ZG=p]%Jt@/g6-rVp^6"
    "4oiV'\\Gt.[s8Vrqr;Z<e5l`kEir<3_M#T^?l2T03jSoqpo)JUeH2kPW%02aprr;ZkEW>>(C&e#/pA`\\C$36FmVuQ,`63+n&@K4LM"
    "$NMIQ*WRDb;ZNs\"[f?=++oj1p'`b?8R/hp?kPl4rblIP=2?<[Tp]!&NcMo?n&-*1?>lWd_rr3'#qZ#%EY5\\_,\\,WW2+olrikl7[`"
    "qYq<2YlHHX7f^=(lMoE6&-,`2-3/SrJ,l,>IK-)Bkl5At[/].c>l^Su:]JfA[K!c:`W+'[2uqS1SH$n7a8[dmq>Z9O5ldk`JH(c3"
    "AcOgk[fF>GD?'))jo7dLmf2\\S$32d\\p\\t^(/c`Zdhu4#a&ccDA9E5q1huCRnW;j^6f`,C\\\"T[]bq>YjC6NFCl;?0_t8cQ*rZ2[5m"
    "#65_D.0(:eSc8rq`;_[pL]@/L*<<;C>6&I>=9&a04TGljh>\\/hf)HKb.KDC-T`CecWrMVi\\GmZNJ,g8`L]AOt.0(+`2#u8.9)iQ)"
    "0`]o,.KBhVC]OG6lMko)gAdB:c2[M;U]3LW-3-d@*WSY0;#g[u0EC_E,62?VfDjk11B9rG*WX^iXT'4>2ZUYn2uptto)F.=<WMXh"
    "1&qIXe,MQ2\\c4PeIfM,%VuSdV\"os&Op&@G[+941tXT/4u[/UO73rf<^m/Iq'2#uk?3ri.X_Z(>NZiA\\XI/kVp!W^gO<<0c5aT$>^"
    "+op6q%0%^U#ln317fY.A%0-J1aoCK&+TR8sSc9?'X8ci5irAiSjo>/V1'#r+1B@.KlMi(/!s%TcQ2_-j/H=i3IfK6D&HMk2(BAa\\"
    "o)I,;:&j;SkPs99quH<f.KDC-:&t1km/JmBeGn8&+okF>&cf`IqZ#s_IK))&(B@P;ir<<b?3!4j(B?)g'EIb)C&mQ!@fVGf!!\"hU"
    "ZN'Orp&@tkOT=SEc2YocD#ahAiW&]R'EG98`W,r;o)J%U9`VL!j8Zpp%05Df8H<9$/HErn@K6r>BE//80E;CZk5V%PAH35@g]+#J"
    "DZKA.!W^RH\\c1UgO8i\\i0E>M\\\"TSN&(&oQ[569mG)ZW>-n,E7b,QMrdQN+SsFoVmM#lr<OF8rTI'*&@>bl9X&\\c:+Y70%9,T`-kM"
    "])W3=3<8LI>l^,hT)V[gfDkXGjSpA'B)jI_2uqq;-3/;k'`\\sL@/pi=Q2n8kbQ$c*8H@9@0EH7pkl=<UF9%O*pA[ngg\\u*kHN,Do"
    "Sc?e2D#jV9!!1+>ZN\"\\?cMoKs(BC30hZ+f\"0*'2q0`^24[/Z*b6iTIPAH.YgL]CTYZN'1gn,IG/70&DKS,_LJYQ2Q?M#T(-[/WAk"
    "ec%0$>6$bc:B2O<eGk1$%KP\\lf`-j0[fGst#QRBq6NEt`70)cUq>WGTfDe/;qYrSVo)A^j]E$[c!!)<aC&d8o=9)1toDcB%!<D!V"
    "/cb_Ih>_6j])Q@AFT<0WR/ju$'EGH=3WCN.e,QEJ\\c45]b5VbJ;ugt>Sc:&;'*&4:k5S9Y49.AARK!9g>6)87,66Es9E=GZ=TOce"
    ",lmB4AH;c1/cQ@^])OJb$NTYqV>g`\"!W^%9jo=<>NrLF+L&`e)\\,U@HlMp2M=9'fNli5'+mf/OOSH%^N!W\\Sebl7qK`;NC2h>d'G"
    "[JuQn/H>#8j8U)!S,XH.&-1>^=9&@%2#of?1'%(KqZ)0ID?-@0[f>CffDc$T4THH%(]`t'%KK6'VuQJjoDeUc(B5$J,6424cMtZZ"
    "0E<6rdf3/D8,nYM#QPA82?3s^N;k\"#!!#IfT`EUBR/]8K\"9A8tf`/Vbhu>V8`r?2Bqu?\?hL&VV_aoD2:J,`LK4oh,Ps8VNed/W2,"
    "1]Z#*huEu^nG`FeMZ88--NH:0fDdE&lMm:PHN3jAi;^@fVZ%#)5QGNuL]?00f)S#8s8NB*V>nF4mf3\"\\49.JDWW,`m<rd:@0`R+3"
    "V>`=P56*J>m/P'*p&Do/V#TQVp]!ba>lWXZRfN0^Zi2<P*<:'ZHiKW:?NB-dDZ20edf5%$2?EIM#6>S?.fbY2GlK2m6id&_8H2Zi"
    "%KQD+QiD:163\":kOT/)U;#cd\\RfIX3@K=mW0*(59#QP>7J,lVLT)TZ/b5]-Tec7?'<<0u;Mu^6c9)oq4YlCU$YQ3,OM>u<0\\,SDf"
    "AH35@.KC4aB)hW*4TN7siW&EIT`7.Sci47NrVmE/!!!-%'`dLu0E?.nli.Os.f_!uIfRIgWW,ru!<CdP%01POqu7f>9*!09c2T^&"
    ".0(n!d/TsBqu?Bjh>aGTC&mi)mJf]W7f`MgWrOpTZN,a[3;sNj#lsSs%fe*[4TGoka8`XLec48$hZ3WS'`c8Rir>;D#6<QYl2U2O"
    "/-&BE.feW0iVsJi[/]UpfDitm63*tbEW@6_cMnX[l2TH:ci:c[R/dTpo)C3?!rs8?hu@?i$NT;gn,MnXRfAlW$355L5QH<66i[2e"
    "B`Rf*Q2^d_:]D^@;ud(%;?.j?]`1P%qu3,cMuQr[D#Yd]*WWYKN;qr;)ZMo\"9E9MA49-Z-bl9I!@fYHec2Zl)FoYeJ6NFq&$NT;g"
    ".KE?H.0,\\6j8YMH'*&jLq>U^#nc(EEGQ>JX7/mYqKE*_,Z2a=nB)c`K&cceL\"orrKd/P-e+TI/r%KOHI#QQ(Lc2Yc_E<+Jg-ND!`"
    "'*-8V.fmio_Yp80h>\\Ps,6+VB?iW4dK`>'Qhu?:KkPe6W@fYBaW;l)]`W\"*]-NDHm;ZOE/+94.s>QE1O+ol-RPlFJY'`c)Nd/__t"
    "%06&$Y5^ff:'$jc@fUuX2Z^&\\g&DE[kQ$587/p!^&-50!j8[O,?2t-/jSgP-@/pH2RK%p?_#>2O^&Lb+ec(@)8,t\";g].9R\"T[9V"
    ".0!NOLAsO>`rAC+IfIgqh#3B8PQ(FYXoJ7t9`PP$('\"R>V>hD6494UFjo8-X#6;jGK)\\IFaT)#8>Q<1P8,e;Ek5XNB*<9CGD?)s'"
    "EW6gSf`/2V1][\"E%KKB+JcA.=mJlkZ2$!1G3WRq7)uqDf7fWMh4oih,8H4kRH2m\"+PlG:oGQ.pK:]E<QYQ#79bPoW`5QIqc^]-S\""
    "4TOLA(''a&li/+.RfFK/.0+\\o6NA810)upkO8jV-iVuLMN<&nV^AhR@C&m)iV>o]X_>f`\"N;qi9iW!Hg[f7ZS'`aEtaT'lk.0*-D"
    "4okK[%fb#X<WF`P\\,VWkL]943:&m<U?i[M3+ojh-D?\"5Kf)IK)*WY@'E<$[Q/c[a/bl8FZXoR/T#lq@4$img;k5Qk2IfF6aeGkC+"
    "q>UKrJ,g)[o_pNEOT>Rb^AfJZbQ#3Sec/bO@fUQM1B8^$1B?hABE#7;B`A><2?7dumJjct<WJ]jQ2m'IM#XXXF8rfO/c_(7i;XAh"
    "d/UHQ`W)D,FT;RE-31d[P5b[c&HI[fnc&ss$NMUTbPmJ#hu<]WH2t)J`rFNf8cR-:LAbBXL&fa&m/Q2I1&iHu3<2DHScJB^0EB`*"
    "O8fgmoD^$8m/NaYj8['tmJd4fcN&.h\"or!1EW6mVh>aMU4okHZfDdc09)f\"op]\"V$WW*e8@fYlq])O#U*rmJbq#:g(-icC11]Ve$"
    "s8T8$BE+q2*rp-Xq>d,eq>_',0`VU^;#ge#ZN'(e'*'!P%KO6C%fl8%UAki+0*&lh!s\"Vd_uEX7\"9;6u$iij!kl:,O\\Gok8!WWT."
    "o)BO,q#=:n/-(q7ao<%T$ig#%VuOU5q>[Ps+oi/S%fd7Cg]*<7h>_!b`;bMj^Al4QmJe%(TE%I^63,pC[fFeTJcG]K?2sa#Du^(B"
    ";ZQ^p!rtml<W;RhU&X0PjSqFE(B>*Kd/UHPA,eRi*ro(:$NT;g+TVB=/H?(Wd/W,*+on_FCB2ET_>j<1@K.VR493M'`;fW4!rrQ+"
    "$NM^X%KKl9_uP>fD#cBm70'muhZ\"YtYlE__!rs8?X8g9@CB\"P>]`5><EWFhn'EBW`:&pOZ8cVNb49C`I:]L@mSH$D*CB%uJs8UFF"
    "[f9h;3rmb0'EI+lMZ;6-JH$\\k7f[0%WW'R1-33T90`X05cMnFT.ffMIa8ZSK%fe-\\-ifG2('))LJcG9@PlUOX:B48mL&li*q>Wqb"
    "&HE4>\"otCtDZ>Cj)?3h=NrWkn)?=:J'`\\XB_#IO;<WRXLjSpS,a8Z/?%fj?Da8ZkR7K>.C>l`.L-NNo@RfCJ/kPm.8df<kXEW=Ab"
    "VZ(6/*WW;AMZ8G2#QVX>#6;dD\"9?4:mJh,*1]b>l'`b*262tNs]`58;*WOFbc2F%1ao;bLo`'XGPQ-\"1^],qe-32Qrrr:(>eGlcQ"
    "&-+lom/Ko_SGhmUTDp&7$39Mn?3&m_/HG2;FoP\\HQN*BQ3rkKEO8m6\"h>]20V#U>l('%V><W@LI,QIuJ#lrrakl9-2k5X!4J,k9&"
    "\\c=Yg(]X^?=TICZR/hI1lMkZ#g&D9WWrQN-GlYMW2?:&_kl1DX-i_Hkir9kr-ieGk;#i<N70#7G%ffr:'*'-T*!#m9\"T[6UgAcm,"
    "ir@^3hZ(Ur[f7KN`W$tZ!rm!7.0,2(gA`,m9`Q\"16NA&*s8PmqYQ3DWCB,a_GQ8uh'ECl.V>le[h#@Z\\d/PKoh#@ueV?#KQ5QJh("
    "hZ%$bhuA!%WW/+\\+98)8iW%^5B)nk0df+Un-N>:j$34?3;#mElbl8^aErb\"qbl<:p4o[tP5QG^&W;eaUU]5-1<W<I,o`(3W;?6=g"
    "O8gI**<8;'%KP5_-if)'OT0P)ao='pR/kq?`W+-]O8uNb-iYn$IfM/%%KP8`(B4U>X8`P,`W$5EV>hJ73rfTf&HKZI@fP6_`W%ap"
    ")ZTp>V#UJp[Jq6GiW/HInGhJI.0)%%,QO/1O8fXh\"98E%o)B=&h#C+L/HG2<mJdXrj8[U.^&L:sao>$7L]?fB2ZQt\\*<<DG,64kG"
    "&HE1=63+t(MuPC0nc.AD,60+lh>[HTq>Uj'nc*D)0E<3q%04*A@/h;J_Z/Hl+TQQ`[f7KN;ufu\"B)iJC1'#`%D?&i\"KE.A=7fO)$"
    "\"964;p&E/6aoALC/caf/s8O2A%KN%!!W^dND#`;j#QXSupAaX^ci5BnZN$m'(BE@m+oqK>ci7k^p&FCY('$/k#67'iCB-s,?3+sE"
    "q#=.j;Z@s@#QV(.-iaGOjT!^/LAr%il2Mq-\\c8&t_Z*I5=o^M^L]FUX`W$qY;ugb8S,Xl:ZN+;3$imj<4od28h>Z^>F9&?@M?,^:"
    "rr7-AEraMd<WI:BdJjgYYlA25[Jq0G/H>_Lb5^B!6i]m\\ir9,].0(^q<rh1Y+9=V*kl9N>'`d\\%N;r/Bqu:\"'V>`j_TDpnOSGs]3"
    "/HA]L)uuQ0)ZRAJTDoW+!!$:)Y5]pN>l`XZg]'tJ)$'C1ZiAVVm/Ko_kQ#Z'*rn%q.KE?HI/r\"$Yl>I=Jc7Y0D?'b=cMlGq)$#!_"
    "-3-=31]K<4XT&b1h>]\\>H2pkD#QP/2%f`X1qu;!Cnc*h69E6F?N<$-Zrr3i9\"9?C?iW%[4lMm@Sli/=4.f_O/q#<PYkPpJ?2ZWUP"
    "\"ookJdJjj[)#spBH2un')$'[9\"ot1n5lciCr;U:,)#t!D:B8H80)ugh0)uRa$31>3CB#7R/H>AB[/X_;W;mb8k5R1:iVfPO#lq1/"
    "$NNBk_#G&JK`EM#<<-V1\"9?LBbQ%J>!!$m98H17A/c[^.q#;02('+.09`P=s#ll\"HgAbU^UB$hbkPoN$+oq!0aoD,8.KIrtq>].J"
    "$NLtCE<,8')?:?LrW'b6S,WfqqYs\"`A,kBbcMr4j%KQG,MZDi<C&U9qR/c[U.f`lUQ2cpFo`(QaYQ)363<62]Du\\PkbQ%A;/H5qT"
    ":&hm+mJi:JXo@qlrr;$Y`W$8F4TO^F1&rO!oD[SG%0/]p63+e#\"ou@:eGg?c%04HK9*\"beJ,]oWs8U1?Yl=\\&n,H;bp\\uH<ZMuHT"
    "Y5c075QDW$ao9fiM>r2-%04oXg]&)jY5h;tqZ\"/,'EHP\\DZ')*)ZY?e\\,S2`kl46T9E0)65la@Sg]-R=)uq;coDbTb\"p!Q\\%KQ;("
    "G5jZ)])V3umf*asm/Q&E,QKLu)Z]F.490:!D#^mBkPln056*86N;qN0KE\"LCs8NT0ZN'Lq#QSfCpA_8q#QR?pLAr\"hD?)m$IfS(\""
    "6i^?h#QR6m`;^YSRfFf9_Z8ZqaoA4<1&uFs_#Hh',lm`?#6<Z]1B<pFa8ZkTYl>UA2ZO?eG5s#j&-)V.q>W,KD?(4J!s%`gG6+E;"
    "&HE1=9E9nKbl8.QdJjFOFo^t1FoTD[kl6bEh>`]=(]Z8joD_qnq>Wb])Z\\js2?9]U/c[7!2ZOs#E<$LLGQ8uhoDb'UdfAS2iW$pt"
    "%0-\\7nGbWMj8[!sV#O[\"(BDMU$34c>9)`2ucMo?o63%Gp*WYI)N;ikWQ2qBo-NO,F1]V1gYQ$EZVZ/+FYQ,@;#QOi)[K\"\\Tg&Jkf"
    "%KK`6)uq5a5QIJX,QIuJ<r`X/Fo_OA9*!cI?2uAR!!!*$XoEbK@fTd7&cgP`o`#g0q>XFp%KICILAqAVFT6:[jSm:$\\,X,@*rq/t"
    "!<>[kci:o_(]Y$G=9/[-3WL-\"c2[P;%KIsY_uHb:AH;N*.0/l;cMl;mL]:TY$ijW7c2Tm+*<97C7f[B*&HL#SDufn;5QI)NX8asU"
    "eGh0%/-(%t7fYLK`W,N/q#C0i,6/keo`)Q'XT)#qJc:H*!<CIG5QIkbgAg@9,QJb`5QLHV.0)=-huCt$49%;@U]2qFqYrSV56\"I["
    "'EF-mdK$lYIf@jsIK+?f)?BC/]`3`eg&T=r%KLtX4oj:9M>m>Nn,K]oh>[l`s8PgoF8qj4aT'9[#lsGog]%cas8Q7&q>f[XY5^Zb"
    "]Dl.:%07IL_>c1hj8Y&;!!(aQ56)W&PQ9A8J,ctW)?41H&-1A_Z2ik``W'-AD#Wu)RfKYl9`QmJ=oMP(\"TU^cZ2TFWgAi&jPQ1je"
    "-in;eD#b=Op](!f-ih]q6i_f<56,O#^AhmIs8P=aaT);?df7ht&cd7X2#tAk3rlhk^]-=pVZ0'bB`D'4bQ*P$bl1cGOT/,VEW@-\\"
    "iW\"u>#67*kY5g6VqZ!Dk<WMCa)Z\\Rk3<8OJ^&N`c3WNjnj8\\!9Zi:40(]aI5/cZsn?N=O81B7pc[/U++fDcll3rl#TS,_+?4oc#l"
    "n,Eaq-NIfZjo6%pM#SIqSH+lR!!#(\\8,s\"t<rYemh>^UX4oZ/qY5j(Pj8\\uUr;Tn\"oD^3=>Q=a(X8bWgOT=A?JcO:\"o`!tPJH,ZL"
    "*<9jS\\c7clm/MY:fDjh0qu70,&H;q7'``OZ\"TR'Q7fYCH\\c6UJdf5s>9*\"hg#66LZeGj:aj8Z\"VH3!F6q>W/Lnc/Xh,lhBR]DkG&"
    "hu<l\\qu6Eke,R&[rr;9`!rtRdHiSQoV#JjCh#CXZN<!/^C&m,jAH'mSg&Jqh%KJrt!<=eRq#@`$XT6uQ-NNf=9`FDYDu_*`Z2_uH"
    "GlT]%K)\\sR.KF)\\rVnVQci4IT\\GoM,FT3`h4T?`--iYq%R/\\Z:?iYfZWW/ssg]%rf.fdKe;#ni?+oq98A,o.#Sc=cM&cU,VPlEE;"
    "OT3Z,=orgGNW6KfVuCc:#lm!dEWG8%V>bfAMuhB,.KI$Zc2WY#iW$mt1]O!F-NH@1-NO,FPQ)6q)ZUQPJH$kpJcA=BA-10Ydf)T6"
    "#64AraoU/p-3+_ZEW<fRdJk6fEW9_Q*WaIaec\"h6_#G5P.0*HMbQ%J=W;s^5HiU&Eh#7$J[fBS3AH?TI\\c9SIG5u%O?iQPo=ob>u"
    "p&B+5=8qLa-NU%C]DmWcF8pRdqZ!\\t,QPsd!<=kTIK'fX/-&*=%KK6'p&O1R^Ah15K`B^)MZ5I3DZKS4C]FG88H73>-30M8[f6m;"
    "AcF.X_u@4JNrS,<pA]aEJcA\"9b5Z;Xkl5/nR/f)EX8`Y0[/W\\tPlO&K\\,SYm1]W70D#eh\\A,tBair-XlC]N/gRK\"!$+95@?c2[A7"
    "fDdc0YQ)oJ,llNr,QR<5?N=O7$i^;/aoC<\"7K3Ghl2Vt.VuJjZ-N-=4dJli>@/rIkEW83&.fc1A&-1SfOoQO'1&tY]7K54FW;s7("
    "s8ULHV>m[t1B?#*8cZ6u'E@P$*rta/'E?/RYl>F<.0/!\"Z2ab%Fo;UI8H9P,-NI6K#QTncB)ks4K)_5=2#tu')Z]p<g&A)RT`Fuj"
    "4916=OT4A@[/W2fKE#H^#lmQs!WW]1)$#s%\"p\",lFoX8tmJf0HSc:PH7/om[D#bd\\M>hl'#leT<7f^U0<<'-%MuRGj1B?P::]Fr*"
    "'EC)mV#N=QIfLSkiW%m:<r_4[jo=oOP5dB>kPrs/NW1d6j8VXM])NEDq#A835la^\\8,kFH>QEFVmf(u@:&gFV=TIdfA,pHHKE-;t"
    "8cWf1q>V31XoD5u8-)rp`rB3BU&`+3;?1,*@fTU2;?/`XEW(Oi#QQ[\\)?7&CBE0R`Y5dV_JcPHBe,P7)R/[0eo`'+8*rp?^&-.@_"
    "$in?Kci<2.,li&e8H98#T)[RFm/HbZ%/r`sFoOB#5l`&.EW:IfVuHi!,60IuL&`M\"9E=ed-iaq\\V#^Jo(BDb\\CB.Q=U&WsKb5\\(5"
    "_#F]@/H5\\M9)rf.KDu2WD#iSqmf-esL&dqJFT;sQ\"98H&r;Ug;4ogE>o`&G&SH&fn1]YDmW;j[6U&UV_3riRe.f^\"Y&HEIEQ2p\"G"
    "Sc;%W4od><L]<&-fDk[G5Q>9p.f`6Bg]#=p9E.Zc-3/Mqc2MAVmJi+Eq#@Ms&cbT*]`0eg8-!r8?N9j$huAN5D?'D2*WTpTfDcZf"
    "49#?^-33`=%05Miq#=h'`rECFlMigD.fVX3g&D'Q?2tuG0E2XbH2ut)mJlVSHi=WXn,F4)lMjTZ`;f]6U&Y8qkPtS^V>]HSaT(2u"
    "%fdRL7fXS1aT)8>^]2@So`+(R(]RnD,623QOT4qP@K<V3h>c[<9)i)q6i[Sp\"ooeHnGf-[V#Ze].fdlq)$%AMq>VK9Q2_[$h>cO8"
    "lMh\\$JH,0>[K,q!V?#o].0*KN2$!%E\"97fhBE)]GOT:XG;uds>X8^oS&c\\d/5QJn*U]223\\,U@HKE(-71]W:1jSpk5C]H<mIfIms"
    "a8\\I+%0'$%8H@0<'`\\I=?iM;M!<Bq9J,oWLY5]4:q#B^\\e,KXQ)ur_6g]-74aoBrl$i_s^>l\\.1^Am<pf`&P`UB#T=`;e?epA]:8"
    "R/\\H3bl@bEF9!roW;egV\"TU@YQN1FoO8mT+?i[5,.KH(?l2M+k?N:oE^Amd(P5qogY5MT*\"oske$iiTo62r\\?]`7g-:&e]&.K?=F"
    "/H7@'D?';/49.eK`W+Bc-ih*`[f8hto`3#3#m&<NSc4QJ/-71!0EM4R<<,\\li;U\"]!Wl*rT``+2W;`Ch,m+&Gm/[Oo>5f083W6_m"
    "AcCE`:]Y#':]YY9!sIujT)^PE0E7jJV#Zb\\3rf0W&-3sQ6iQ6LmJPH4?i5-J56@MZ!r];$*s?0SYQ(^(lhn*g&H7.\\DubFi3<.#!"
    "ZN$3j4ohS_HN9!(&cMn4$3,_[N;n\\6[fFhVg]9G93WBKfT`?qJ8,nSK+9/hM2Z,`;LB,Bp!<J&WfDo4W^&[[''*#oMq#>%/D#`>j"
    "gAgX@FSfbQ^]9PsK`@M@/cbYGgAd]AUB/[=`;Sm!!<E3#<<,nsAH%)Zo)H#q(BDh^9`K_C*WNbOh>RZZDZI6G\\c8,uDuW!!\"oupJ"
    "d/V_tVuJFNG5m[(:&gIXL]8Fq4okBXP5l?tWW-'#WW&\"[q#>mEL]=:PDZ?=.oD]:\"i;WKN#m%U90E=]D_#GPW8-$a3('\"X@E<;+!"
    "Dub:cf`<&kZ2aIrf)M*:YQ&\\DgAY7Sj8P5AjSu7[VuBfuqYpm$[f<6%T)SuoAH:upi;Vj=,Q<T#9*#h._#N0g\\c7WhQiB&F;?-Xp"
    "')`CCf)L^/TDkqkQMoS<#llj_PQ.'MiW(A+)?>p!QN,P6])X8[p\\o\"0*!2f5jo7jMquE>f[fDotRf=r>\\c95?;ua6)N;nb6I0\"s!"
    "ZiBFl#QSK8bQ#<TR/_=.#6CS!f)@]1T)Qh2;$$t%[JuZr%fbMh5QEnI49$,r)?1NSAH)`1%/tnZYl1s/>6(c)5QISY>Q>cDW;jd6"
    "56$-34os79j8\\uWrW+DH)Z]C*2unX2GlW^$AcG+\"U]9HUpAWP@'*$5S)?:'C[K\">IC]J2JKE/@V+oc!L@f\\%Ydf2W6U]<4NQNFbt"
    "+omN$GQ&]d,QQ0l1&fW\"h>SZ$/H9;^%fSNk7/e8.UB#?8&-3:Ah#IBQ*WKXLSGk_Q2#mm^('5rd_uT$\"joDFZMugrt-3)Em%faTM"
    "/,p1]$NO'(9E'bJlMnBoS,bMLNW4J-[fB;*hu>S6(At04PQ-mIV#SL9M>q2g8,jA*`;M:fW;oru!rs)9PlQ:4/H/uUhuD+(]DcCB"
    "mf!^s]DmB[E<#A,j8P/@jT(bL-iW0)#QWc]6N?c[MZ*n]]`)[GVZ6,b,QADU*WHiS3WR>&dJn4e;ufGgV>jp($io8do`),pfDg*q"
    "b5Wmj.KI$ZkPi^*)?:fY-3$^?4ofBuRK+l=HiKc=MZ?cXN;l!>.f]bR[JqiZP5gI?VZ0m#p&@tkpA`/44TLB>f)DiO1B=TX)#n4K"
    "R/a5e2ZF3dWW;Dc2?74eXoI_e\\c3cP\\c5D)1'%=Qg&GpibQ#*P?N6MpbPtiId/VYraT))9IfFQj=oV.q&c`RF;ufMj-33<2_Z.j["
    "@/hq]df5R3dJo.*_uC2HdJm5Hqu6*bIK3[S@fQo;kl4idDZ>Ik&ceC#VZ7A1Zi;-J.0'AK=TJ@!NrT[jYlD]BUAl865QB.2joEm1"
    "b5W(ShuBeXj8YADb5[A!n,JXP]`8!2f)LX-=9%jke,Lfr_Z,\\t_>e!F$NSiZ!WEE+)uu$!TDnunmJkB0fDgL'Zi6Ts?i\\:J@0#`r"
    "kl9<7o)H#r9`X#L8HC\"8Zi@<1U&Yl-W;c2a<WMOec2YW[PlH[BDZ;-bYlae%M?!8K3<7k7;uk5D\\,V3_%fdgRmJlVSGlZ:m8-$O,"
    "Sc:;BGQ3s/:B14l$33p&F8f>B8-#OeX8a^K\\,Q[5#QUk(!rud02?:l!d/TO8oDc2s#QQU\\>l^JrpAfU@!<>(Y:B1b&$3%71J,h;("
    "huC4dHN.7N:&\\5ni;jMjC'\"J;9)r&o$3K#^_>j3.,lj51('#'Lli4Eo?iYcXh#Gt*>6+['J,`%=*<0pVOoEE$TE(&QXo<PD]`3K_"
    ")$&:ge,Z-@S,]kqU]9!IAcSY+/cUn50EC\\E@f_enEWC[iMucKMr;J\\U.KK;EV>j<kT`<%2rr5+\\ZiA>O*s&\\HT`9oM\\,V*\\[f-g;"
    "f)@3#TDs3:63-i_df'LQc2XU?!<?$tErXPe0)so1dJoj<_uG2c<rc\\/?iP0Hli3.JEr^:\\VuKs$ZiFe?nH&4\\#QR^$-3*iBD?!rC"
    "`;YDh[JmN4hZ\"\\t`;o3%+9/PE1B?,..fe3$LB.&J/-+<%T`<XDMuW,C1B;h&mf.A._uJ0b=T9KD@0!n=ir:P0nc+sU(B@M:/cVXH"
    "1B8U!J,cGHs8V?_VZ.G4bl7bF&HIUd3rf<^3<6\\k8H@$83r_VKCB*)i\"9@ihir9;bKDu;Z#QVI90`]#i^]2japA_;re,LZn8H@]K"
    "*ru$7i;`'ARf=K18H?7#lMpSXbl?T#rVp@,]`2(6%fgeRh#I<P'`^#j[/]^sbl8gd])T,:4oe\"O$34$*e,KCJp\\ucEGQ9T$3<1r;"
    "a8ZkS[Js#&c2Y6QLB,U!+oj%l@/p'&7f`ShWW+LLl2TT>A,mVM&c`(8T)eTbdJs.E)ur2'=9*[JU&_b)o`#I&+TTR_6i_r@D#Z!c"
    "r;VWSe,TCHc2Y$L\"TSi/Zi@Z;g]-%.-3/8j1]T`?df19e\\c:po3rm;$rVt(A`r?JJrVo4b1]Z#)bQ.87li/C6UAsfam/HAOH2un'"
    "m/I4h:]RTs&HL,VM#fpC(B6Z#+94V+g&QU&^Ar<V#QX#eZ2i)JK`JgdN;j(^eGlcQlMorF\\Gok9?i]EjYlIf($32:N;#o>L9)p7<"
    "Zi;l_q#BCSoD_/YeGj4_f)O.tfDeqQ9)r)oR/l7H\"TSZ*KDtuQ;?+H3&co<<kPm\"36i\\;0rr0\\4g];U!*ro+;U&PE!j8QRg6NORr"
    "%02dqAHB%8gA`Dt1&pkFWrF+>`;e6b>Q<R\\7f]:`irON,0ECA;9`QmHc2^E9Rf@%$kl3F;kPq^dFoSB=$io2a<r`7$B`Nqg-30/."
    "li9$Ge,Du?>lM,1AH[M_,65=U63#F5Y5o[DC&cuhL]QK8G5cXc;u],_'*$ee&-+flP5iK#g]6(/;ZFW5#QT>S*<>:%Rf6gsS,X0&"
    "LAr+i,6F\\@&HI@]9E/K$C&h-2o`(Q_NW2rWK`DAY[/WGmi;\\9+iVrTP7/rSPB)\\Y,8,ml7r;UF/&-4B^;u[L0mJkc;q#?0M+ohiJ"
    "3rnsQm/R%aK)aL's8TM-a8^8]V#LPtqu=tAP5p%2j8WHda8`@CMZ.>j:B/63XT'%9=obW'^&M+4ir95`mf3\"\\+on/5491KCL]HoD"
    ";ZQ+_[f@QOAcM<$-323gdJrS5Q2eo)&-2D'1B;=n-ihBh9E5P'jo=oO+ooR]df94ElMiF9)ZW8+B)i_Kj8\\rT%0-k<0*&H\\,lfq*"
    "%KMms[f7lYli5B6bPrO^\"TY\\)]`70pYQ$H[r;Up?!WWi51'#Aq;#k5/5lambSGsQ/9)pgLhuE3H=TFQ`2ZP-(rVuotmf,lZ4T?]-"
    "%05ntZN*l()#tKR)Z\\LiC]B_$'*&@>H2t5NkQ$>;li0-K@K>Wl6NG()dJl9.kPn]cjo5_h/c`il8,t.?6i`q\\)ZUu\\(B@D61B:,L"
    "hu>))70$Hj)?9pAc2T!hOT-0u-NFMS:&l^CT`BfIo)Bp70E;F[./kFk_#WZu,lg.03<9!Xe,V*$70\"M3`;f6*2#u2,mJt9-70-`s"
    "!<?.#U]B?Qjo=fLl2Mk+hZ$4KjSoSf7f[$$g]/2l4ocH#p]$6R$NY)C)?:cXFT5AA+TUL$_>fu*4TM8Z2#e?ld/Pg#('%,0>Q@.l"
    "gAa#1])OGaB)^?\\S,pY0)$!e>Ac<#;DZ:s^d/`P6P5ri-,64)1nGd)$g]?\"-.0'kY(]l5fpA_)k-ia2Gk5Q>!FT;pPB`PC<\"Tc^E"
    "PlSr+494^J)$2Ml^&\\-3:]GV=;?.@0[JrPoh>[l_-317LM#L$I)Z^'@MZ8A1M>sIR[K&GjgAh*NrW//]#68iG!rir6hZ@Qm4T>om"
    "\\H-ULVYuAPp\\lZBrVj2'5Q?fE?N25M(]jC3c2[P;/c``f_#FW<d/=p_*WXC`[/]Fj:]ok[&c\\[-@/l8d#Q^Lq8,rJb#64W#L&tTZ"
    "p&9dJo)>$V+8uoRa8YE'nbimsg&H6phuFSmFo]V_B)l38.fV1&iW\"u=%fia3D?0M3[f?+%H2kk`ZiAn_n,J.BT`7^dM?!t`OT9k2"
    "q>Um(fDZ$U'`JF>F8skl(BBp(`W4-\\%0*L0iVtq<M?)W8o`'@><WF!;-NV$_aoM8;k5Z7t*rhZ.e,P(#p]'mc>6*U]!s!KE^&WHZ"
    "+okRAh#C\"Kci<\\<(]\\1JV>gr(e,O1`+TYdITE)>!!s$%7<rcA'XoQfJV#[1h'*&dJU&S!jcMrb'_uCn\\-NI3INrLm8)?56f'`^Z&"
    "S,`co.KD($BE4t2rW(:E*rc<BZN)l`kPp_G\"992;@/qbWqu?Ejrr0J/lMjBT;#noAQ2ppc7/mVp3<3jpNW7N/3WNFcec<\\iP5ua)"
    "kl8g*cN'C6WrSakJcJsSl2Ra`A,o!t2?5Q856)r/-igdWe,Mi:GQ0l+;ZK)`\"op@XBE5jK)Z[&B?ND2K_u=!C.f_%!?3&LT'`]ld"
    "e,N5EE<%?d)ZH!%e,o@DBE2fJ,ls,/R/fPR!W_B_K)a3u4TPN^?2s6k3!&ULnGfrsgAj\\C1'%%JdJm&Dec1U/56)Z'L]Fmbec63\\"
    ";ZI('&cf*8S,h7ADu^4FRf?+_L]CZY0*\"3;6igNn7K\";.(&o?UH2nETl2S0lqu9^tIK2\\7,6&tinGqJH9)tsl_Z?e;ec@H)m/I@m"
    "cMu]#/c]hiF9*Qc%KaKG$ildtGlcq(ErV[0SGk\\Pc2[/2R/eN5f`2<Z9*+)QbQ(cGq>UHr3!%A)])^pl7/q?/=9,c/,QF_C)?G`r"
    "T)T&r?2uARIf\\d3IfG<,Fo]\\cL]C?R,6\"nJm/OQp+98>?2ZEjY0E:PB*WO@bV?(B3NVlZUbl:'0CB)rciVriUJ,_h8<<.IL'EQY^"
    "('%>6<WHY/V>e+**s!D_:&ke(V$![s\"9NZEHN3++_#R@4LAe.O7fM*?1'$Y>@/r.bOoK+pbPooh7fN8`M>jd\\a8OopM#pu`pAinF"
    "566Q=+ob\"35lY*iL]<nDCB.'.QN1(f$iim!MuQ3HW;e@K<<0K.0*&K]RfPPP7f`&Xir7R13WD5AP5iW'HN-Y:Mu]XQFT3E_jo<@\""
    "U]8=5,66p,*rp-X<rp,:q#1<pk5d18a8S='mf$o\"_uCDNL]EeAU];_BM?&nABE1s1@f<G0?2iXZDZE]8H2kb^!s$jO:'#_BL&bNZ"
    "qZ#FP_uT3*pA]=9*Wc':HiX'D!<?m8.KBJOBE'%R*rhc0Q2`H:pAW;;2ZPH1a8dLdT`FW_=odCXRfNcq#66R\\WrY9^%fe<c?2p&f"
    "S,aK.gAm]BN;f[TK)]*VJH5KFQ2j\\[q>]RV]`3N]FoOT*BE6T`(]e^ZD#]h#li6eZ%fm1@K`EJ#-ij\\U(][20W;p'$>6(u2[/UpB"
    "OoKt3o`&S)!<8Ph*WZfPM?\"k$pAjdb$37O8\"Te2pF8hU.I/Y5g>6%7rL&Wh,0*#VbmJuPPFoIF&bQ06pblE\\&;#j;iErR9_TDqO`"
    "&HERI(BA^\\B)ZED0`Z.kn,J@GKDl5Yqu:=0ErZCEpA[>XNW;*?h>l4/e,]4BK)aU*C&eA;m/QGPnc7PHrVo(^%fou9J,oNJi;gXn"
    "oDa\"7memXrJ,f`S2ZM&&6iaUprVnqZg&;?[a8d(XN<%?+*rnJ)?ii\"^KE!7uYlO%hL&]!hRK-mtJcK?['`\\:6!!%-?3<2;EEW/f8"
    "mf-Jko`.eg^&ZCW<rptR)ZX\"@HN6P:\"TTnL`rN@D\\c5/\"\"T^O^_#O-.HN4f^,62'NK`C`F\\H$.?)?4LRWrSmp0`cCs;uf\\oK`D;W"
    "$im.)E;r!\"0)kMCB*+_*0*#S_U\\t;pXT=\"Q3s#Qb8H1mRci:3J+TJ58`r@(],lb=REW/3'3WK9_1&p,0,lL@8?iSaW`W$kU^Ai6S"
    "U&Igeg]1@Q\\H,;*#Q^q+Q248UH2^kGrVeGM3<N:^C&W)NmeaKn\\c2%!56))jlMtAk6N@JnfDc]gOoNH#qYuZYX8\\FdOT3,r?N?Dn"
    "dJc]<YQ/>9p\\tg*UAckJhZ(=i*rs.V5Q,O%nc/7]7f^7%IfL&\\70'1b?N8:M'*)PB9)kjj9)pF@q>]LTU]71jp\\ojHD>t1H4oa79"
    "ci;SrDZKY670\">/g]Q+,N;st!XT0gNSc4->E<#&\"h#HjE1]N\"+M#LZ[ir;gT]D`-:ec)!;$ioes`W'fUT`BiIeGnS.n,LB-I/gGO"
    "4TPQa0*&0Ubl:*3gAiT$r;Tq\"dJpZTZ2ZTZAcQ?\?+94k2B)X@]5QKX?o);)W6i_9._uTf:%05;d4962uV#[b\"Wr<b7FTFu4F9%d0"
    "\\,[rY:B36O#5usLnbjm:;?&3J49&@^5QC?U$ihOQ<re0ZV#Lf%f`:OA`rB$=mJtW8_uV7dj8dR-OoUsOi;`KM(]\\\"F(B=U=n,5lZ"
    "0`XQ?^A]tgpAj:TI/a<KScGSeSH5bjYQ1U%T)W[.0*(&7F8nN+ZMg6lM?-BM?iMPTp\\prep]1?oe,Y7&/HE`hrW't;9E0hJ5lj+L"
    "o`\"gilMl22=TF<[^AbbDe,;H1nGcMgFo>DA@fQQ2&ch:uCB;*JcMtET^]<^$>5eg-ZiBt'gAft.\\Gud5oD_G^2#t5f56(N\\nc2Vh"
    "o`3MA-NJYrYQ)fGh#OJTHN9oC?iNIo,QOqG2?7Upf`0S'eGjLfZi>m^V#QYZXT+Ueec32[PlEoJ&-1PdJH&jQgAeS\\?2t!*DZAhu"
    "9)nP`ao>!5'`]Q\\V#[\\!$37R8kPqU`OoIiL[K$^9e,MH.$ifet'*)/8;#i9M!Wa8@4TLKAFT:7u\"TYh--3+h_G5qC=49&=]\"9<lM"
    "g])j*@/mY8a8[4]nc)Dc)$$3,.0-mY[/VNS#lkbATE*(60E@+5T)WX-L]A7l7/mGk$NS]VYlDuJBE1'mh#P(e'`X6o0*#qjJcG!7"
    "-31=O\\Gm$=o_tB\\DubCg'`l8QZi8PVpA]dF3riF`637o'oDa=@U]1T\"5Q@#KiW!<d-N;Wu0*')oM#_Vt+96-Vn,KBf]Dk\"n9E5S'"
    "&HKTI_Z-nAOT4eL?N>WW1&q.N&c`=?,QM?Tk5]u3rr7EH%f`^2OT1XHNW<Si^]CY>r;/&Gl2YMt^&OAu_#T>lL&b]`qu2fZs8R]N"
    "[Jm?/a8d\"UT)dRE!!(%=2uq;)\\cC=\\o)=1=ci?i@k5NL'JcKZgnGlns_#Mg]*!&/%rVpj:l2Gc)9`S#j!W^:@=TS?tZMsq*o`#'p"
    "aoF@\"0E4H@NrZ`kHiWL4.KJ'\"f`-d-G5kkJ`rJ1$6iX\"_)$\"ORh#I9OP5rK\";ZL/(L&dS?C&`&M\\GmuWj8X)u^AmHtMZ97I3rmD&"
    "]`3TafDgj1h#F8Oh>d?O1]KrEl2N13GQ;U]?2p]\"$38HQ,QH!fLB':62?93G-31@O`;`[7_uG&`@0\"CKec04\\FoUP&Du^(BB)q2r"
    "ir6OhI/d.FMu_f9I/iR5m/Og\"8H=YJV#SgAnc)#W&-28#Yl?3S3rmt6*<;*!,66X$FT7O)jT!*s62h,iMZD`:`rE^OR/[Kl0*%UD"
    "f`1^G>lQkb>l[h'2urUNi;\\N3E<%iqrr8eq:&gX]+oikhAH3SJr;Y7Gf`)lj%KC#>Oo?-tC&ieaY5e4pe,VW3I/p/Ebl=R?!rn8["
    "1]Sm'&,qFc&H>]0%0.=H.fd9_nGgH-Z2iAREWE'<P5pLA$NCh@C]@N;eGh*\"^Af8TV>buC)Z[JKquCp@&ccSEc2V_]m/ECR4TN7s"
    "f)RE(R/Ue\"2$*aW_#I(.RJr!A\\H'GGLB-'.;u_1Ddf/S5)Zc`5o`\"plQ2c432#uS7B)dYd?2q,/E;tmsLAqAWblG*NMZ=Up:]XSr"
    "Yl=k,3WF4%=T:,Wq>_]>hZ*WUiVq4)`rJm7O8h';lMmg_qZ,aX:]XDn)Zb`p6ND3.;ZTr!,lUR=O8gm6L&Pri1'&j(L&M5UB)b@$"
    "Q2l\"+L&cN\"m/HJQqu4,+ec4(t/c_OE;#_F5pAFskkl1qg,lif%S,YhU&caK`jo,_iPlLFUEW92B&c^Yd49-/tmei7K=9'TH3rbfO"
    "=TA-qk5aZE0*\"QD:B861PlE66)ZZu>,6,1Q+96H^Z2Ic)_uHk=Zi6a\"?2b<7f`*l07K@B-*r_3#'EHJZ!<A8^\"TR*S2?=Wprr.QM"
    ")$'7,_#H:lV>p,d^&G#2p\\tX%#QJcD\\c:soK`BF!lMh1k)ua7GPlT#-`rG]1-N=AQ.07Hg=TBTG]`2C>2?+6g,6>7Qn,Ib7Z2`\\\\"
    "^&C7r]`$%S[f88cs867(mJn('\\c?1>(]EUt^AqmH5QG[$qu)TWpAk0maT03XOoMfg;Z@\"&ScA-XXT$THh>\\DoUAh%i)ZWS4g]*33"
    "&caN`0)h19qZ)TUr;_NO/H<'V8,tjR:B+;orr;Qg@0\"(Bao5cMS,irr0)n'7:]J]?Y5c9<2ZBELBE<#M0`H7tL]GWt:B2L9,6M<R"
    "r;IH3=oYT'2uVM0;#l:OL&[qJT)X9C.K2F0d/;Sr=T:5WEWQ+<Z2^HoC]91kLAqkdm/PE2eGsCcDuhs!,l\\JU<W=fSVu1T9,QN8o"
    "Wr8=cao6#S7f;QO\"TRBZ@K=\"<mf0p!?NB'bU&Sm.ScBW.1&tY]M>t-dI/i=.1]Y5h>Q;#0LB6B6U&W.4mJfcYEr[in]Dj;[o)DMd"
    ")ZU$@N<!)]'*)bH_#Ji_Y5\\M&`;`=,q>[>l@K75Fq>XOsr;YCK_>e6Mf`.$53riglkPqmgW;kWP(BGKU('*_$<WD[jr;Z0af`0\\*"
    "AcP'r1]U5M&HJ@$^&QR],ljtF63&M9EWAu;*!#C+5l_W\"#lk21mJfNR1][IR^&NW_;#j\\ug&HI\",QQX\"K)[%qrr7ZO>l_52MZCcs"
    "bPrmh4TOjK!!!T2VuN4c_>d@4K`Bm.g]%``V#V51huDg<pAYm.m/Qt_a8bN+#lmKr-33`=4ogZDbQ$Z'nc-E))$#BjUAm\"LbPrXa"
    "n,HPkS,YGJ^Ajo-rr9;(^&Qje+TTdec2Z`%'`^Q#M#R\\[1B>,g&HEaMm/YT7VZ/+Gr;S5HiW!$\\!!!!!q>WPW('+733<1B+QN.9k"
    "`W+Nh8H(4Akl7(N6i[YriVsMj\"p\"N\"493J&P5l'm:&rrG6NFFlSGt\\OSc9`2QiB&GVuN+aci6N9o`*SDli)#+$NT\\rY5]+7,QOhD"
    "5Q;>r/HG>@k5S$R#ln$,9`G\\)A,e([ci5^\"4occ,3WP-=\"T\\;s1B?Y=IK'ZTpA`VAN;k(%\"9?@?rr;!X9)h0W%05GgXoKmN:]Qp`"
    ".ffGGe,RDeOoJ#R%fiF*:B:%eM>od?OT29[`r@jp)#jU:^AiugIfILh&HLJ`N;jt\"iW+Z3NW:@*0*+]GRK!6e:&iB9\"99tQ494UF"
    "ec5@Bjo=9='*&jLPQ1[`gAa,4bPq\\Fnc/%Wl2MFt.ffDF(]_/IcN!V<hZ!ua&chn1)Z\\+^3WS(;\"98i1ec4V.(]Y`[%fkko7f`8_"
    "$38EP0*()5\"p\"2n+TNhhmf+\"%#lkM:)#sg?ir9bo'`ceah>c(+)?BI1p&Du1#ls)eq>Ua$*rmD`h>[f^mJe.+f`0M%FoU(nq>W5N"
    "-icX8^],)Mdf0jYDZ9_<2#q1fo)B=&)uqhrDZC%C*<8;(h#H72g&D9WSGs<()ut9bR/ds%I/a<LfDcciRf>#@$NM.Ho)IMFbl>oe"
    "Sc:hQp&>F#huDp?fDbjOc2V>T=oSX*kl3pK+9DB>IK)Y7T`6eJWrNY1.KJu<%flV/^Amm+[/W/eZN%lD'EI4nj8[.!pA[M\\CB1I9"
    "$39)cm/Qq^f)H6\\2ZUSl'ECW&!W_9\\k5YAZ#lrra1]X$F2ZVe9oDajNZ2ak(7f^j7_>b#G\\c5,!%fgDFp]!5R*!#@*2urRM,QY4N"
    "\\Gm!<oD]L)\\c:gl<rfB&#QV(.S,^;)!W^\"8kPjH>'`c_^B)n\\+A,d)@lMi(/d/Q6/`;cM1)?9I2)ZYlt>Q<pep]&tI`;^JNkl9B:"
    "-NMm#=9&=$('$i(=9+omGQ0Q$2ZP$%N;tF.iVtt>jo8*Vci4(IQN'na,6-g*>la!dGlQ_%r;U=.rVr)]2?4BjgAeqg*<6TM[fH:'"
    "rr7iS`;lk:/-%$t2#frC[K\";Jdf*MP63,F5XT+=\\df9+BGlWX\"ir:n;JH,9Ai;eH/3rh,<D?-4,rW,(\\!rqik633PU$3<-d2ZROl"
    "jo2snec)$;X8a4@\"9?jL0*&Wa0*(;;i;Y8,&HEpR2?40d^AgFu('$Z$n,N1_nGaI.q>V31o)JXfl2MS#!!)HemJm4d(BD\\Zec,aP"
    "!!#(\\$NS0GlMhY#c2T0lqZ$0e%0-\\7k5Y8W#QQ\"Jmf+7,df7Dg'`e%/!rrW-/HFK(lMhIss8O&=pAZ*4$NU)(rVu?doDdA@pAZ68"
    "1]RRW)?An!r;RK3lMh@p'EB`cp\\ts.kl:JYlMhY#!s%ch#lsi%h#Gq)n,N=c('\"jFp&>6sr;ZcrnGhPK'`e:6o`$$6d/X%Dm/It("
    ")uq5a/HGhNr;ZKj&-2S,\"oo27mJlSR\"T\\H\"495E]*rluTM#S%dA,dkUIK56*\"T[Q^GlKGtRf>/D*WUimYQ.f+h>_!b+99\"QK)b3;"
    "$NPhZPQ8&i!!+YNkl8^'\\c3';K)`(S?2u&J_>j<1Jc@/!2?:i!T`71UZN9q&O8rkm*<1$Z?iPHP!WWc2;#jMp#6DF9rr6U3;ZQRl"
    "_>f2hCB)QYI0\"j!`W&O1\\,^@F\"T`07oD`A%,lgaA6NCWrg&FnKGlYJWNW8)=-NJVrl2P2lr;OJ3SH%4@WW1ZNs8Q@)L&Zo,,Q@lH"
    "cN\"LVo`)&n\\Gn5^g&MZakl3%2jo,D`p\\n@s*WLfl.K;O2*<;#tM>oO90ENO#RK).B!s!fNFoF9!^]-Cr0`a*2D#T=lGQ>JYIfE1B"
    "N;p`n@fKg9FT5,:)?C-G&-.FbQ2u(,b5N\"QH2k_\\EWFtqblIbC<<:bQ7K4)&I0$qY;#kqAir?[jOop%2B)l]IDub\"\\D#_f]2ZC,b"
    "jo1/;D?/&ajSr*X#QTGVK)\\LEd/O+H#QWrcn,LE-hZ*BNg]%``o`$!5+92]JbPr^clMpJU'*&(6s8N3%,6.iH,lf.is8OMJ$io,`"
    "li6e\\7fWMhlMh\\$p&>O&q#:Bq,66X$!<CIG\"oo89:B1e'ZMsq*oDegi!W_Kb)Z\\pu0*(qM.KBeUq>Us*l2NI<g&EN%hZ(Oo!WW`2"
    "^AeE<\"T\\#k&HMV+!!)ut_#FcB!W_Ncir8uY%fd%=rr3N0'`e440`^YA/c[@$+95\"6!!!o;-3+e]$3:)*m/IRrp&>F#%fcY2nGi4^"
    "f)P@A%fkMe$NT2d#661Q&HDt7$NU/*fDk[H!<<c5jT\"WIrVuKh'*(r2!<Dclm/QST,QKn+m/I=k\"onu1k5Wj/!!!]5qu>^V\"99qP"
    "bl?l+q>VrF!<CaO!s%]f1][\"ErVu3`.f]\\P!<<?)-NO2Hkl3@;m/R%aqZ$<ijSpV.l2Mk+qu>p\\*rn8#2ZWjWbPrdefDbjO*WYm5"
    "$NR\"&3rf$V$j-;*(]YKS,6<l*RfPbSQiJ$(mf$MkV?%2-/H(q8K)trN^]@73>l^>oEr^+W/-/6@\\c+qrMZDuAQi<!F<<+rX0E6h-"
    "2ZI^r_#K&eYQ:6lGl[:3T)TN*f`\"VG_>h%G+oh370`^VAIK+p#)utEf&-.Lb_Z\"<N55sI>dfG7)NW@<&8H@HBAcMN,]`0S_OT-a."
    "f_pC%SGfSi%fnWjrW?d5^&Wle70-Nkg&Wl,3WM;C6NA2,PQ4J[OT.!7\\,9;-d/^WRHi=!E+TAVD('9p'-3<60\"ohs256&CuiW\"9*"
    "HN%CUU]8X=D#l]uG5d3recBmnkl9H<pAa7S)?:-FnG`dp5616Rp&?$4ci<Y;hZ)L5o`+L^_>im%lMph_!<<0$'EB6U%0-J1s8UgQ"
    "jo5\\g1B?Y=q>]LT`;e<dr;RE1hZ)a<'*&IA!<<Z2)Z]7)\"TT&5s8VopnGaF-s8U:BhZ\"i$huDU6'`\\jH)$&@i3WT*XpAZ`Fk5RC@"
    "&HG&rs8No9*<8A*-3390h#HmDli-qbq>^Bm'`]Z_h>cC4p&E89ci4pa*WR)YoDdPE(B>-L&-)q8!rs5>'EIV%s8P=a#lk52&HDe2"
    "!!)cnm/QGPjSupnjo=oO-3+k_)?AIj)?BI1#QX#e!<CRJ)?A[p,QRT=m/ILpmf2kX%KJir,lm?4\"9A5sp&EtM$31_>mJlkZhu>P6"
    "$in<I/HF`/bl8[`!WXhQkPt)Pg&K:r1B9fCq>^<k,lmuFdf1'_#QP#.,6.oJb5_G?kPt,QfDcWek5X08s8Vfm'`dt-h>dBPa8Z>D"
    ".feW0&-*RJs8V!Vqu7K5]`/09q>VE7bQ%&2\"p!cb\"oo#2rr;-\\pA`_DrVn#@1'$M;(]XU;(BEt)%05&\\&HL2X^&JE>+TV07%05;c"
    ")ZUTQ!WW?'&-*XLqYr)H;ud4)!rrT,*!#X2$32UW'`\\=9&-)t9.KBPNqu>[U0)u7X\"TSQ''`d\\%oDe1W&chk0jo5ej-3+/K\"TZaG"
    "r;Q`sp\\tO\"-33?2gAfM!j8[C()uqMirr3o;*<>@(+oq'2oD^KE)?:cXl2Lqf`W%Ojhu<ZVp&>U(pAaO[p&?NB.f^\"YgA_T^&-1nn"
    "p]!8S$33*ejSp>&h#Gh&%KQM.mf16*]DpF]f)L*tB`RT$C&ml*PlKD956%qg;#l:L'E:f.\\cF#Uk5a'4'EAgI2?5-*JH0$W63%;l"
    "-333.7KA8FhZ\"Vs\"9?@>T)UGDIK*7G$NRL4.f_1%&cb9!AcTjN`;_Cho`\"pl]E!9Y<WCnT])UgjVuI#&(]YQVDZ:UT7/tR41]Rj_"
    "GlS9R)?\?u@*<9[NI/a9K?N=U:D#c9jM#\\t)$39PpKE,E\\@fYKf8H;NdGlXuHf`+JB&HH&9gAdlHDZC:JR/]MRZ2^-iD#jV9.0*QP"
    "ir:S10*'`+huC^rpA][C#lk/0GlJ!KlMpJU0EChHec4\\0g&D-S;?,k[/c`!Q-NKk?9*!H@5l_Jr\\GppU+93;[=9-;>W;d_8SH.gP"
    ",604ob5W.U-3,IpcMqb]H2un'_>j?2aSuPH7fWbo\\,T,%i;XGj2ZT'BV>rXW5lV]%+oh`G5lc94.KCptiW$jrq>UKr^AlpeaoM;<"
    "^Am9og]&8oWW1KJC]K4iYQ*S]'EFa)k5Y;X=ob/p8cUFB)us4CeGg-]SH/!UNW3\\mao@+rfDe\\JKE$c-.fdBbhuDX7#639S(BF:2"
    "SGrcn0E>>W%KImXoDlW+[f.*DOT.ZJh>`30huC^r^&NBXJcHnnP5e/T1'$J:df8S3I/jHOVZ4((1B;=m%01SP1]W1.#69/P<<9*\""
    "OT7rP%KPGe_Z)(c'EE@XkPoT'#ll@R>Q@7o;#euDgAa/5=T=Tbg\\us.9)q6XVZ.A2MZ@&_6i_Z9.KS$!pAVAtg]'>8`;b8d493J&"
    "4TJXbnc(iSXoBFBqZ#COec,XMjo<F%WW3\"u\"T[]b*!\"gp/-$\"W`W%Oj9E,(n;#lFO%0$M3=9.giFo_=;eGkm8p\\t6o'EB]bjSrln"
    "N;h*%&cc5<_>f)e?2rj_\"opL\\V#NLUC&j(i5QQ?7GQ/?Wci5g%cMu2ikPm%4jo9<##QWKVr;R?/EW6dS&c`\"6_Z0?0?iU?1iVs_p"
    "BE4(m\"TYt1'`^,lMuRVo-if_9Qi@Tsqu>jZ('*Fq.0*`UZ2`e_qu9^t)#t]X-NKe=0`X!00`Y2Qqu?3dMuQ-EnGflqli/I8_>jQ8"
    "b5Y3:(')VZr;Rr@\\,T#\"\"TTtO5lWY@hZ\"&c8-%rTSGuLfkl40R;#hg@#QW]\\NW9=bg&D]c>6*gc])NQHi;_=,ci:TVX8`A(]`0tl"
    "o`+aeh#G:lMZ7)b0`_+N2ZS+&!rr]/+olEY:]SW;3WQ2[$NQ^s&HF-X!<DclT)e0V#QP\\A0EAfes8V!VB`IN#n,MPMjo;I_5QL3O"
    "N;jIiYlDZA]`6deKE(uPg]-12]`3fg.f]SM>Q>rJh>`c?+TS;;`;_4c0EAN]b5Wmjo)I>A<<)do^Ak24:B(b&mf1'%WrGZk('+\","
    ",lmZ=BE0I]6i_W8h#NW=*!#:([Jr;g/c^P)q#@8l%fk2\\VuZ;dSGtMJYQ,+4r;X8+#lq(,h#954KE1QB/HE'VHN1JTr;Xt?]`HR]"
    "q>Ua#mJhP5m/PZ:#QQ[^J,_h8U]842#llIU_Z.RSIK+WnjSu+W0`PM\\iW&WO<WKW/+TO\"mNrZ*Y3rj7#.K:=e0)ttP`W(;c9*!lK"
    "5lZH9lN#N91&qmdhZ2m?1'#2k6i_9-!<Aqq+98MC2up5`=o]NBH2peB[Jret,QQBpr;WVnaT&.;D#d91bQ#lfm/IXt_Z0?0_#O$+"
    "pAXR]\"p!0Qbl>!KRf<KjaT!(W%KL>G=TB'7/HCt7)?BI1_uD^s_>d=3li43h_Z(>N.f_F,>QFBq>6*=UeGfLK6NH]W70#1Frr;<`"
    "?3'g$WW+OMli00L4occ,h>^^Z>QE%KO8hfP2ung90`]i+kPqphcMuu*#6<ibhuCdt-3-@4WrGBc8H9S-0)uaff`)li-NM?iUB0HU"
    "&-*@D[f=bT[/[B1r;YpZ[/W&b2uk$#'EGTAgA_3S])V@$63$!F@fYut@/s.)+okjIY5_`,*<7,\\&cb#o%fhLe0ECM?)ZV&^2?6DN"
    ",ll0hL]I#G:B(Crq>X@n,QO;50*$1q63+[umf2/D\"oer1'`bB9RfAEKG6,ebb5^&m%KJ!ZeGlfR\"TZjH_#H:mc2Zu,kPqdenc)en"
    "('$f(a8`aN9`O)O\"98]-.0/<,D#^:2)?@eWec1X/rVtdTo`(N_mf/gW;?0o$Zi?j$.fdEc`rCkqe,KaT,QLmF2upJgcMtf^e,Rbo"
    "`rP]1%KMCd;ZQRl<rqdi2ZPi<_#FH9l2Rd`*rp<]fDd9\"4TO%4;?0MnRK0nu0*,&P0*%XE&HLG_1]X*HU]1c(>5ukI*!#X2pAaO["
    "C]Atcq>^<kU]1>o4TOsO&-+inhuC+a%0*F/q>^!b@K>'\\'EIFu)?\?-(@/o-aciF+G/-$=`-32'cC]LU<DZBb:F8u\"7ErTGF6i_`;"
    "$31hAo`(K^jSr<^[/eVShZ0DNH2e?SB`A\\F+9:*p%fkqq9E8W&rr@9C!WWQ.GQ?\\#b5]N^nc-?':B?7Okl4W^8cNu7.fdlpXoHNC"
    "3r]!U)Z\\ap0`V1RaT!4[WrMMe>l_,.494CAL&Zu1oD]4!mJa]s$ir-a2#pPS3<03_!WW<&W;lr!V?-&`O8n2=)?:QR#lrKTqYu$E"
    ".KK2BWrMYj<WEs:)#uu'PlIQZ5le.hmf2;HbQ#uj$incVp]'1O$37(+L&[\\CFoMpO4TNA!2uf9G%055a\\,S)]1B=BRFT<QcZi>a["
    "VuSjYbQ$K\"+op$j2upSjXT-WHRfJuYl2PDsfDk7<8H?p5IfS(\"/-%L,4TP]d;ud\"$MuO\"^2ujZnZ2du,HN-M9H2u=lU]2&/9E<TB"
    "!<?.#)urt<B`C^*9)pgLGl[gB3rlD_5ldGTr;X>-cMnOXh>dKS7fY.A*<1HfP5tR]2ZOHj1B<:4d/Re[df9\"?NrQHc'EF$k\"T[]b"
    "jT$S,(''s+QiA<2_Z4'EiVpLidf6ZS/-&oS'EI1nNW0IgCB(.1cMqDTjSt2?2?;b:m/I(dh#@KW56)K\"Gl[F7XT6iMq>Y\"*\"91Xe"
    "jo3'q`W+'[8-%ZMEWFAbg&;*S@K1TQh>a/Ks8P.\\p]'jbErW-=oDdhNpAP[*G6\"36[f6@.[K#juHiP5gNrR`1SGoPh[JtXS\\c=8]"
    ")?4CM[/U@2m/I+dXoLund/VGl70((%\\cB2=1]ZA3l2R=S[K\"hX0E<?u/cV:>f`1F>d/Rq^,QP%KMui\\Q(B8\"IM>rD4r;K4eI/l2+"
    ":]E6O?iPHP(BEe&\\H(Oe[fAu!9E;6qPlE-33WC'!jo>#R#lph&2uqh8+op<rOoT\\*X8mYJ,QM`]o`:?XfDi8Yg&I?<%02+^C]O/."
    "SH)sqfD`#Sp\\sdaq>`>Pq#16nYQ7W%Fof)Qe,X1`O8r8[D#Y:P%04$@d/ReZeGp0]OoS;Y^&Q(Pd/L-HIK2A.GlZV!TDqL_70$?f"
    "?N?8i1B/<o8cODC70$luSc=WKg&NK\"F8nK*_>nWWnGcGfSc?>%Sc?.u7fOt=pAUie[/XD3%fsQJKE/4V2?8^9&-1_iAH:ZgHND=j"
    "#lms*?N-GpKE(!4XoQKB63+OqLB*bB1]YSre,Z<EAcU]fjT)Ob1][RU`rOinAcHBD7fS>Gp&F4TirGtV:B:7kdJp0F[f7?J=TFZc"
    "3WP?DIK0BK9E8f-o)Dno7fZuu.07!ZoDdbKpAb$i1'-G8,ll?ng&I$3*W_o5[/Uj@,QC(1pA\\n.%fis;TE\"H]9)t+SmJgMmScAln"
    "bQ,-P\\c<6@@fBI/Er[0\\&H;k6Wr>-]BE</Rkl1keRJsAi_>q+G?i\\FM#lsJp$ij0)q>[2ha8^A`NW?-[IfQ8ES,e0@D#gI5&HEpR"
    "3WT9^dJo\"&E;qirquEMmT)T/tXT'1=f`*#n'`^o-;#a5iC'!Mt%KLGJ)Z]U2Rf?Rk'`dCr\"p!`ag&E5r$ih(D_>j$).ff2@#lsc#"
    "s8NQ/)?B=-%fch7&-+'X!!\"\\QaSuYKrVmE/nc(3A\"p\"Q#ao;VH!<<3%mf0Zon,M&?*<7Sif)OY-*<=Fc!WW<&k5Q\\,a8[:_#lk52"
    "oD]F'[f7oZmJlq\\$395g(B>HUnc-9%ir?Ogg]*oH5l`D8^AtV?nG]Nhec*)Y:]Pe@(B7S>6ilKN)$*/*$ii?h^]/?TZN(U<!WWH*"
    "K`@PB!!$+$oD_8[q#:m*aT#lQCB(43mf.t?/HC(sVuIJ3RK1S3Y5d2Tj8\\NH[/`_t;?%F4*rs.WScD@_r;SJOlMiR=.f[$Y-iil="
    "-33lA0EBN#`W&:);u\\0E&HH/<V#X$d@fQl:*rr&8<WI^OoD^HDIfLks:&qEr&-1,Y[f8)_p\\tBsG5r6U`;^eWSGttWIfQ\\P#QQCU"
    "ci<A3>QEFVp]$'LlMiR<,QOhDQi@m&df8D.aT!1ZmJdt&jo71<SH%mS0EB](:B6pb:B1e'%fkPe&cgPa`W&O1@0!Y6Q2eu+5lf(-"
    "&caom!<>Rh-NG%bAcJ1u<WEa4\\Gri6VZ4@0B`K4TdJm/G;uhONCB174'*)JA=8r^0a8[pq?3!Cor;RZ7#695QXoCTcJH+p7s8PXj"
    "SH%LH7K=>,3WIt9K)f'Sq#>pF=o]TDec.]2dK#a:0*\"<<L&f-kTDr'o%KO0AQN'h_JcEmnli.Co<r],u#lrHSY5bR&7K3Sm.00AI"
    "hu>M5bQ)_a-iat_K`FL@GlN[$7fYgTQN3$G$igq@'*)28M#[k_EW>5%li/41\\c9ACXT/V,49*V+;ZON2`rBiUj8\\$:1]U8NnGj.%"
    "pA[V^!W^1=T)\\Ze[/[9.E<!ZQSH$Y19E-LB`;`[6[K\"&C#QD.27/hB1-iel\"cMoBpaT/[I+TMoONW6QiQ2]53h#C:Q=9'oR/-+f3"
    "9`WrJ`;gGL_>jQ8+op6peGoCFY5_;tF8t\"p!WWB(rr9h7JcOd0-NB,,MZ8A0(]^**^]#P[OT8Ma<rg>A_uI@K=oU/U<<,Jgd/QoB"
    "_>ZIq\\Gob5;uaZ6<W=TMmJd@jo)CED=THqNp&@;XoDe1W;?5eXYQ*/Q`;cD.0`YGYXoJ%nnc&^lrr=_Q$io;en,MhU%0.RPlMoE7"
    "3rg3!&--VJqYs+efDiA]\"9;X*m/Qq^nc-H*,QJ>T2umt!JH$)Zn,J+B\"TUO_#QUk(7K?Nj+TPI@2?4!_UAns.&cdgh\"99SFWrN,!"
    "qYpZukl966Yl?'N]Djei:B3'K^&K\\bq#B^\\<rhXfOT0\"pVuJIONW9Cd;#h+,56*M?qYqE5?iWt&.fb5%[f6s?pA`tKdf7Yn^&K&P"
    "\"ot7qK`BBuR/a;h`W$YQ%KMgpXoJ7tHN9$)&-0uT)ZZW4*WWkQir<?c`;fc8/cb5;1]T30-326idJr#%b5^&mT)\\3Xci9F5561!K"
    "K`CfH\"p\"T$8H@WIF9(\"oaT$8\\NrMuWlMp#Hd/[ANi;[6c2urjUWrM#W%03+&Z2Z'L]Di0;6iSe>E<!9E<rWC(2#s$DL&WY'\"9A&n"
    "9`WWAKE09sK)j=\"B)m&Sao;GCDZ;9g8,sn8'`b!.mJjs$i;`HLa8\\='U&aZ^%fi1#MuY1)dJjp]FT<B]^&P,55l[V[/c]MaLB&_&"
    "g&H-n?2t!+W;lMiGlO96e,KLM=oS^,9)nJ^@K2erjSgk5Zi?<jY5_Z*)?9g=9`W-3;?2IOWrTm7U&UP]<W<1%T)U5>%KOQM/H?jl"
    "U&Q#2\"99/:`rC>b0`V[`<reupf`)Zc\\,Wu<p&Dl.m/IFnG6$h+e,Pm;8-%'<2#qau%fl,!-31\"EHN=$ER/`0GQ2c742upu!Q2g\"H"
    "U](l+o`(li%KJ!Z7K57G1]S$d>l__@-3,IpB`MB<e,Sh8E;pILdf4=flMkr*pAaFXkPo&mPlLOY_uJWohZ#;1bl@P>AcO4Zs8QX0"
    "!<@BF^]3a%A,nam1]S*fdf9:FD#iYs!rrc1l2PDs%fk#W,65LYV#P!+q#:[$f)J>A&-2_0$35DP`r@jq)ZU?J0E@mJ56,I!2urLK"
    "/H@^0aoC2sWrJRgrVoRlaSuJFRK!`s;ZI.)D#iMoV>p)c\\c:Re3WB]l2ZPu@-id]Ukl7%Nr;Qm\"3rnaLn,N1_-NN3,*<63BoD^KE"
    "&HF3ZMu`SO])O/Y_>bqa0`[XA,lm',3rkuSdJq\\q(&n76_>bGS;?'l$QN5J6p]$<S6N@r',QMEU\"TYV&df0FMYQ$T_&-/m6r;SJO"
    "!<@EG!<C+=<<!($1B7d_\"TV9u^&J38)$&q$0*',oa8aQeaoC#nmJkZ8a8^Pfg&LpKRf@d8_Z)InZN'%dk5Ti/2?;n>p]%T\"K)b9="
    "\"9ETDq>Us*4944<,lkUX>6)eFh#FSX-30b>1]V:kd/O@OI/ar^_#JHU4oqqg_>qFO/c`3WDZ;!_p\\td)8H@QH:]I$e/-$=`Z2ebA"
    "D#X_?qYq<2p\\u-2!s#h2g]-mFl2S!feGh9(#QW<QkPnH[cMuAnPQ/u/ir@O.a8e-u\"ooVC>l\\X?-NHI5eH\"J+C&e,2a8\\[1AcQfN"
    "ZiAbZVZ5HOD?&Sp7KEYmIK2t>T)^YII/p>Jl2MCseGjals8NW1p&B.7:]Sc@s8W&s)$&:g\\,SYmQ2k_#h#AMtec3VhJcN@]m/N(F"
    "6N<&Gc2[>60E4-7)ZW_8rr5XlS,a3&(BE\"d,69(l+90ag.K9DK)?<P5K)kNB*rs:[\"TSr2V>k!(cMg$.\"98f0q#BUYOT3T*ir9ns"
    "eGi8D#ld<nd/Oj]$3:J7BE*efZiK7gaoAdK'**ae)ZV&^hu?+FT)U>AV>m(cqu=A0Due#[2#hCmir92__Z(PT8H@0<$ihdY9*+_d"
    "%fcn9$39r&!!(1B7f^:'\"99JCP5snJHiO*Fmf2AJ!<D3\\?iW+cPQ)9rEWB/@d/VPqPlFeb!!!<*2?:8err/>d0EA!MZi<8j,QNQ!"
    ")#uo%n,K$[<<)[laoBB\\\\Gn)[:B9\\['ECAu_Z.FO:]TDQqYtR90`Z1n?2nX>AH4%Wg&E2qkPs-5q>Y\"+[/U4.6N>a=T`7R`D?8)`"
    ">QD)0C&_B;lM`O=,QP7PWW3>*oDV;]kl6>9'*.7rFoMdK0`[mHdJkTo-NM!``W$VP#QT\\\\7K=&$%fd[OrVs;)3<6eni;Z7HK`CcG"
    "5l\\LsQN-\"E&cchMI/ub:d/Mr&NW29E%02gs3WPZLLB#[$-NM!_4oZu49`UU]CB.'.MZ9%C#QU.i*rr8>FT@m2a8Xfm<WJ<_FoYMA"
    "C&aCt'`aKuWrHH++98MDZN$Wu=TFojli.+g-NFk]qu8;KGl[11!<DEaGlJZ^YlA#/d/Rh[$ik#B7KE8b9)g%7@/ik\"<r^&;!!!?+"
    "fDb[I+TR2qJ,fNKT`BK?Z2jFoaSueOI/e$_'EFa*^&K>W\\,X/Adf1ftTE+`c9`TM=OT3i1e,Ls!AH:0ZIK+ftAH0:BVuN[qGQ8T]"
    "@/gB2K`?f,n,L$#n,Qbp8,m]3>QHqd^]9Z#>Q?ne\"om`br;St].0-(BirCt;-ibt$/HEcjb5[q1aoB'SeGn)!MuPI2>QB]_9`Vs."
    "aoAUGk5Q4t6NEVU`r?tXao3UdM#c90bl<7pV>q;1NrSeQK)[;#0E;gfD?#n$^Aj;p<ralRmJ^>k_uKW6.0#5+VZ;kZTE&9udJtEj"
    "K`DG[1B?M9\"ot\"j\\c:4[p]'CU!WY=_C&^j,blBp-T)\\0Wbl>?UfDcB^Du_Zo1B8s,!<7QKD#ahAD?.?LFT*il2urFId/VDld/U0I"
    "])Oqoj8\\ZKrr3]5`W,'\".0.s!cN)o'nGg*!#QV42\"995<$NLY9\"TYM%`;oo;f)A5@8H1gQAcT4<5lc`@:&r02J,fHHcMp$-S,n'<"
    "<rhL`<WDLe,QNT\"$NSQR@fRJLG5iBZXoF=ZD?.'D@K4[S>l^`$li.Y\"h#F8Rl2RmcBE2B=,67cD$ihUS2#utBb5eF>%01/D&cach"
    "XT)B%kPp58B)ho3huCas&-(MdrVmf:\"TWNBYlAbD_>n$E3WQ&W>6(i,A-!>Cqu9[sec4h4!<D`k>QEOYjSoelk5R7<)Z]1'df0IN"
    "li6PUiW&6D+oiqili.@n&-+$W70!huo)J^hr;XY6f)HflqZ\"V9p](*io`%A\\'EBN]d/Q$)q>]=OqZ#^XnGh;Do`+pjqu7l@/HF<#"
    ".KI`n!!&kqkPknimf0`q#QP;6r;W)_\\,VlraT\"U-2#s]WIK6&@:B,Y?)ZO:I<WF3AmJ]ua_?\"KQIfP$!!WW]1&-/'t9E=>Wq#:Nu"
    "r;X&&^]4<5U&Q27dJk$`lMl&.V#MP;560[AWrIGHqYq*,CB3Dp+ojt1hu?p]X8n7\\3</XNEr\\E(\\c5\\1pA\\S%'*&7;C&a4n)urJ/"
    "?3%S:4ohS^_uF9IO8j(t+oi/SUAu\\BP5kad_#Ng%8cYF_0E=<;nGaF-D?-X8%fh[kRf=T4qu<&`EW@$Y\\c3QJZi@?2IfPH-WW2\\l"
    "!W_]h-NNB1)?:HO*WW5?:B7d%Sc9B(fDjS)Du^CKao=X,493.smf2/D!!!i98-\"MH(BCrEq#@St)?Aq\"`W,0%2ZVV4eGo1@Fo_L@"
    "qu;i[f`+MCf`)?[ErVI*6NI#`?iQ;h_>j0-PQ2I!&HG&rIfPW2*ro+;<<,hq$NT>hb5XC#'*(W)$340-!<D!V*<9+?QiAiA<WGGd"
    "NrL1$nc/(Xm/O9h-3,Xu7/u3F\"TZ@<2?;,(Mu]pY\"os2Rq>\\V;QiF>js8PIdI/bGmHiLMSh>]S;pAV`)]DkJ'6iVT7@K0\"$RK*?g"
    "2#nWsK`D8VE<*NLd/R,H\"TL1VY5](6,li&fK`H](g&ITB5QHZA5Q:fcPQ0;8\\,XkU/HFZ-CB':nD#gI54o\\=Xf)KF`g&DH\\\\cBeN"
    "&HH5<hZ'VUe,NnW7K>7E4TBp4/H:S-bPt'4/H=o5>6\"*lir5#=S,UP1^AoY^7K=q=\"9E<=DZHj=70#(CS,OZ5+TT\"OW;gQ3V#[n&"
    "T)V\"S>QA@9K)Z_heGmnqiW$Lh4TJ.Tn,L6(]DnH%dJrM3@K>Kh9`JQ%Q2e,i+TMrNK`44:PQ1sgnGhDG\\c9_MjSq4?q>X:ljo8!S"
    "HN+f^ci692K)\\%85Q<S@nc&^l)?A[pB`Ru/F8ugO)?A[pI/jiZ\"ooeHg&K.n,QL13<r_UfGQ?k*70\"q?r;R''!rs&9/cZ1XmJdCk"
    "H2r-gcMs=4,QJS[Q2gUY*<>4#`r?/A:&l%0iVt##9`Xqf^&J-6p\\uQ?3<1c62uq2&E<'JK8-$!r9`PS%?N3Or:]Q%G[/\\bX.feW0"
    "!!!r<mJlq\\ao>]JVuIG270*8chu>e=])VL(!<E0\"DZ<Z9(B@,/9`Q=:70*#\\?iU<0p&?$4jSoSf!<=,?ec4n6a8b3\"O8fsqkl4BX"
    "rr6m:nc.kRr;S)DV>p8h&HF?]g&Eo0BE1C!+991V7f[W1E<)O/m/Iq'9E=V_$NRC1%KIIK9)qcgTDq%SmJm%_*WXUf8HAYfa8bu8"
    "=8suTm/QbY\\GtOfA,tHcG5k><_>g2/,llNrO8pj4li0l`.ff&<huBbWB`Oe+a8\\O-^]4<5?iTj\"[K\"kYG5pM#i;\\'%q#:p++9:@\""
    "=TGQ'FoV[G$ih%CA,p`P]Dp%RP5t:UFT<K`%fhmp=TJL%'`e%/WrGcn7fWSj=ob])o)JUe[/V!D490C$q#?EUp](3lRf?\"\\df@,^"
    "li7\"bZ2`e_;ZGhW0E>_cf)J5?[f>@e`r@jq^]3-i'`V87YPhi.#QOGrEWF;_/HCt6=TIpj[/]atJ,qS/,QN;nk5R+8;#i9M+opj,"
    ";ZO<,\"TT#4^&MC=*WZ!8M#^?Oj8[X.%03%#b5^/p9`T;8&-2J)pA\\4p&-/'t56/P\"rr:pVdJl-)3<1-$TDu.qVZ2;Lo`%SbR/cgY"
    "+9*Sd\"9?:<OoL[HX8b`kir9/^B`KO]<WFWNIfTHJ&cg\\dNW;9D%KPtth>^CQ]`6sj+TQE\\=ocSB494REci6rEQN&lDGQ8ofir>MJ"
    "dJrb:[/X>1]Dt;!&HJ!pmJlMP+TNM_ErTVL_#K/i+98nNiW$@djo6.tc2SCVq>UWuVZ9Kms8R`Om/JmBY5]195l`Y>8HA/X[K,aq"
    "+oi,Rs8U=CG5o/SgA`;r_uIp[XoAq4)?BO3irAuWb5^T'5QC`_/-%X0m/Os&1&r3m\"ot\"j'`]EX3<7\"t!s&<\"o)I):f)I`1m/Ko_"
    ")up9FE<,k8_uKN3lMiC8(BB0h,leMW490'pdJr&&8H8Sei;[Tm9)f\\-<WFiS2#s0H>lZ8Qjo;jj#6;\".!WX&;fDd`/ir<Tjm/L,e"
    "&-,i5S,^G,q#BRX0*%=<[K!f<P5eni#6525K`JO\\i;Y#%k5X6:eGm;`%KHM0ec.B),63f)'EBBYir92_cMp00:]SW;&cd1Vd/OIR"
    "\\H(dk&HF!S&-1D`n,V_Q6icQQ<<)jqV>n\"(/c]ScGlJHX@K-Z7?3$&eZN&GSXoR#P%fij6hZ\"2g('('.0E<I$LAu`'.KJ?*0E=fI"
    "U&TN?hu<ZV!<A,Zl2TiFrr6(#!!%oV9*!`H_#Nd$bPt?;BE6'PPQ,h+*<>'uQN42g)upoUo)ISH*WS(u9E,Y*?iTs%OoN]+@K<t>"
    "ci4:O^]3<n!W[]MoDdkNc2_DTM>pNS7fR9(k5UYF2uoEII/q\"]7fQ-^=9'HDPQ4ba:&pd`l2RRZ&HK?Anc)\\kn,GcUo`&\\,!!)lq"
    "E;hp!p]$$KFT3H`;uf)^j8WWi+TVoMAcTOF*WV0\"1B2Fq=TCnk8cUmP<rgqRj8V:B;#pXrIK6eUhZ)7.!rs;@df1`rP5sD<$38<M"
    "r;Ud;G5m9sg](@UEWCRh;ZH.aMu_l;q>X:lec2oT$iiEjZ2Z!JhZ$%FYlDZAEW>)!K)h2:`W+Hfhu=Vqec,mTAH:<]W;p!#Y5iMA"
    "C]MZYr;Qfu=9-qP'`c;S)?A4c]DqF$bl8gdo)K's1'\"NXbl9?sl2O0P>Q>35;#n-,E<#M/&-2.uK`F79<<&Tjo)Bs8eGi;E#QV%."
    "&-,E)0E@dGIK)2*/HG,:dJk-b[K+bU\"ou\"0%fhpq?N90f)ZVMjAH8P,p]1?oUAsBUjo-Y.F8p4Z,QNMu(')/M:&jndZi=tE4TVhf"
    "FT>;=kPk\\c1&u\"gm/OWr(BE1i(B=./6i[>i\"oq3pSH$;&'`bH;kl4fd=oYc-#lso'OT.?AVZ4F2_>b>PIfKBH>QEga!<CdOjo6h2"
    ")$$`;rr8tt[f<T3_Z+9KV#Qqa^]$@rMZ;$&#lrc\\li/%,nc./>=TH8<,lr`\"<WK0\"b5Z;YVZ+7/U&Xof.0)p>q>V'-ir;+@&-1,Y"
    "lMg_]HN3:1oD`V,li1l'l2M.l)$\"RS#64o-hZ(e!q#AG9!s%K`0*&`cci59kjo<'pirAHHnc*_34TMP_Q2g@R2uf-CSc2(XErQ=D"
    "\\,W3&p&?iK$364i'EN1Q@K>*]I/bAj[/W8gT`ERA@K3n<W;m&$ao;YI3<8.?ec>.;9E=>WSGsT/oDeOacMuSu>lVhE:]MX=/H6Ld"
    "_#?4lCB-R!V>k!)nc)enjo7:?c2_GVRK+<-3WL`4,64&0EWA-#!!#=c*<:rs0E5>X/c\\BAJcEmm8,uNf56/=qrr5.^_>dX;n,G0D"
    "n,MqY*<-]Qf`+hL)$0a;\"9?^Hci;5hn,Ih:5Q=@Wb5Wmjnc,rq1B0*0j8[s8?N:!'XT6!5!W_ro;#pOoErSQ.e,V'\".KDm<)$\"RU"
    "9E:mgiVt,&rrB5%=oaN]T)VLa4TF4:J,es:q#K4M70(d9/,q.#L&X(3/HFl34TL'7q#7Z$[f>mtnGl2^EW=Yj('*Y\"g&G(Q*<<SL"
    "o`&\"nrr95&n,M5DnGas<`;e!ZJ,n='5l`84\"9=_eQN&H8&ccbJqu6`ublBEtgAo_&]`&uQ`;dUP)$&CkXT,-s:]JH7$iip#[K%HN"
    "D#f%bRf@+&mJlVSB)qf.:&pLYWrBO.:B3<RirA]O4o^K@M>tTqf`,.U`;b_qdJjFOb5Y6;cMuAn)?A%^&cfQDlMbc'491iMe,Sb6"
    "KDtrP&-/p7VuK$_4odJ@rVnqZ@fAOk?2q#+h#C4O/,q1$rVh9G`W$JM/-$Of:]U:h6ic3G#QPD9h#ADq-NN0+g]%]_%fk;_/c_7<"
    "8H9V.nGaU2qZ#^X+9:m1eGoIHp&G!j$NMCOrr4_R#lju+\"p\"2nq>^Bmli.n(nc-r8('*\\#p]'a_0E=?<n,Ejtp&>-po)B!r(]Z;k"
    "p]&G:m/KKSiVs_p2?:Ml!<CdPpA]77'*-G[e,NDJqZ!#aKE1oLIK,r>1]Jp)/-+6#ci3V<G6)meHN9$)n,GlX#ll1M495?[r;ZKj"
    "[Jr;g!<?(!_uDq$RfD(@^&KhfL&Y6T7fXV1N;k@-\\Glp:OT;K_$389M])OkmG5u.RL]>d%-idlZiVs;db5W%R'*&dJS,]5_m/IOq"
    "CB1^@-ihm!dJl?/U]3LX1&qpeScDjm3WM>Dg]+haEr``N-32p&%0.1EGQ=oHf)L*th>[l`\"9@!PA,mDGSc93#`W+EeIK99E`rGE*"
    "q>\\nC.fdus56)Q$qu<_sh>cg@LAr@rV>nd>&c`^J]Di9>('%A8&cfcJ3<0ZlAcQoP-iir?n,L'\"mJd7gq#B+K3rfHbV#S@4qZ\"tC"
    "\"TZXE,lf\"edJkcuci8Lpn,F7*PlJ;obPr7VG6%=9#65,31]Z_=-3+2L$NTi!kPl1qdJjLQir<0^n,J.Bn,M&?$iim\"MuNn[<<+`R"
    "Sc8inr;S5HMZ<PQ5QF.OOT3`.qu>.F%KOHIH2slC$NNTp'ED&2kPr$k*WV6#jo=rQWW0.%_#FlEM#RYZB)ajk[f8u\"[/XD36N@8i"
    "*!#(\"1]Ze?F9(M)^&JQB5QKsHqZ#aY2ZO?gD?.-F\"9?IA)?<G23rcVfjo>&Sf)Nnm,QJtff`.QCOT<`-Rf=3)l2N=8oD^]K>l`=Q"
    "^AhpI%02Cf\\c5q7!!#gpeGgZmO8lflmf-u$K)[k2V>l)H(]Td#OT1UHJcPiN2#o`=HN5Mq4ogE>hZ*BNG5j>ujSrfk-NJu'CB20M"
    "U]3=RD#hu`J,f*>g&D'Q\"9?C?\?N<[t*<>F*f`//T/-,JFB`KFZL];W\"`W+Wl5lc?5[f/)`[/^4-e,QlVbl?Q\"3<8^O)uuQ1$ij!%"
    "Z2a\\#\\c3HGM#W/.0)t/8dJkKmi;X)`-iaGOk5X!3h>dNTO8oOdFoQmj_uE7,!s!WI3re.<5QDW$bPrsjf`0e-p]\"1m>6#H>`;_4c"
    "3WS=Bli3p`]`7U'bl8je*WU`j%KK$\"FT<$Sir9/^-3,+fa8auqm/QbY'EB!N2ZVA-5lbU!%KP/].0/?,KDuhi3WMPIZ2`2N('*1j"
    "mJf'E/ca8uQN+AnFoPPDA,sjRRf?=eT`5i/k5P_fJcBflh>^@QMZ=Ro/-$%Xl2MP\"qu?Hkc2RtJ<WMFbkl9cEpAa[_XT,=#-NFt`"
    "!!'J.$361f`;eouec4;%ci<)+^].(0>6%M\"kl8!h490R):B800g]'/3.KK)?3<9$XgA`>sf)KOdXT(Had/OaZ)$&k\"5QD]&pAYO$"
    "1B.jb#66medJrP4,66*jJH&[N%ffB*!s%lkKE+[G`W'6EWrL$;^]1&.li1r)_>b/K`rF3]JH+a2g],IsIfK0BpA^N[(')&Jp]'OY"
    "-ifh<@fY!XhZ%Hnq>XRtRfE?d<<*1&4ocl/'EE^a`;]l=S,X<*dJjdY)$':.Er`$9(')2N'`aj*[K\"VRf`,dgXoB7=g]&2m?iU3-"
    "^Ae<9o)J%UC&`bao`#:!-NH7/`r?)?9`GY(YQ'X_.0!r[`rDb4ZiAq_o)H#q8,s%u/HF<#0E<!kkl>5onGhGHi;X\\qVuU3*JcKon"
    "IfKNMPlD9pL]:-M70#\"A>6&(2%fiL+^&P88li6>O&cgbf<r`O,f`,Ub#67-m!s#1tq#A;4oDci1KE!D$ec4V.mJeO6_uG\\r^Am6n"
    "F8t\"paoAsPR/\\W98,rVhir9hq7f^+\"2?53,Er\\Z0j8T5^?i^!%PlHsJo)G?^\"9@N_h>^=PL&\\1QHN<U9ci5'eT`6SDa8e4#kl1\\a"
    "li1&e\"99DABE1<u?N>EQlMocA2?3s^p&C<XX8dkR*WV&sq>[r(_Z-;0j8T;`s8OYM<WLnSp\\u]B!s%unP5bsk?iVt^%KIdTp](-j"
    "p&?$4m/P$(@K1iXl2M\\&_uBuBZ2Z3PH2nQXr;S&CVZ.5.U&Q\\EHiI1Js8UCE0*(J@YlC-lrVu6a:&sMXmf,?K0*';ts8NE+#68'1"
    "#69qe@K<n;IK/s>r;SJO$380Ig&GCZ+TNkhf`0e-1B6&-'EF6p9)n8X(B@P;/HC\"p@/s4+g&L@;#ls#c\\c;L*\\c2p8mf-VoL&c&j"
    "\"TV3r`W%(]oDeag!WX>C`rDb5aSu5?)ZU'Bec<Vf\"otS$jo<O(!!#mse,O4a!!(RLV#R(ebQ%A;f`)fhp&C9Vqu?6ei;\\Q3K)`Xd"
    "])YM(s8SPfiW##>kPk_d\"p!]`[K\">JW;k9F'*'H]b5^H#,QHg(&cctQVuOm=[K,aqcN!kC56!VCq>^<kMZD'',QGjc.ffVLRK1\\6"
    "]DpghcMn=R^AeH=e,P($s8OeRn,H\\n&-+]jq>VK9DZ:FOeGn5%XT,X,lMgncOoVT`'`a9on,HDgirA]O?N;YXP5bL^A,dJJ)#sX:"
    "YlF\"g.0$[S_uK*''`c;SdK!)C2?9HN_>h^Y#6<]^r;X,'+olH[S,[j9Y5gE[-3/Dm;ui'\\o)B't7fOq<\\c5P-1'!%/r;Xb:`rG#t"
    "q#;fDjT!X-/cRU,'`]Q\\kl4]a;#o2Iao>6=(B@83_uIaV,6/>V[f:XR9`P4ph#H=42ZP]8_uJm!V#U8jWW,EfjT\"KE`W,Q0#6<od"
    "_uI\"B<<!:*lMk/jO9!E'UArpH>6+U$bl9'kUAmLZqu91e70\"e;.f]MJ\\GtalOoOJA70)`TT)\\Nas8U1?R/[?jNrTsr'`_\\C\\,^gT"
    "OT54Xdf8h:VZ1T8(]Y9N]`/E@63,^=aT&[J0*';t3<13&\"9:[e_uC_WhZ$=NmJg>j>Q8pJhuE-Equ8ST>5o9:nc-N,(')JWhZ'&F"
    ",6/DX$NQCjXT('VqYps(!s#V+I/k)ar;VoZf`/YbR/[KnJcLT+;?1k?>Q>WA1B=NV+TL@!>Q;862?7IlaT'omdf9.CZ2\\/2%KXiS"
    "('1cA[/X/,4o\\dfao@e/I/rO4^]#hc:]Lt*>Q@CsNW8\\O.KI<bXoGU)L]7\\]o`(ihVZ2bX[/V!DSGrWjmJkuA&-2%rfDdc0)Z[bT"
    "#QV[?,lfn)0`\\9S>6'W^qu:((\\GcL/SGt8Bg]%6R\\c:Xgn,EXno`*5:7KI'\"@0#0alMkW!)?\?T6^AiHXkl:edi;[WorVo=e+97?\""
    "(&toHq>Zf]9`Xec/-!Kdo)Bp7YlB[^/cQLbj8\\QIg]+JW_>s<0\\Gt1\\,lj>52ZSd9o)J:\\f)OJ(nGchqk5PP`H2lIqNW:g6T`6,7"
    "_uHt@YlDB9df8e:7KCI.B`MB<nGbfTR/aJl2ZW(Al2Sp+2?;t@p&>-p/c]5Ymf1E.0`WR$a8]]NRK!NmLAs^DOoIrPf`+D@OoMQ`"
    "nbuPhI/ncsMZ7;h)ZV;e)$$?1NW@#t3<4d6=9,T+hZ&?1L&Yof-3-C5.KD=+8,nbP0`XoJP5duNV>qe?_>d@4o)HH(_Z0</+oqH="
    "h>_-g\"9;*q4oj[DbQ's0G5lph5QJY#-ie,bf`0k0h#I'I!<C.>NrNGdbQ\"mJJ,ed5DucX4s8JVirVs>+2?-_Xd/Z!'+opBu;ZQ4b"
    "3WP3?/HG\\J1B<+/,60h+j8Z1[h>\\l'NrSJGTE+E[:&qNu2ub*&q#:Kt,6/JZh>eu*pATjJ:B8oE2urjUXo:cihZ\"&cs8TP.jo9N*"
    "'`^T$Y5_f-%0,;d,QJ\\^r;T=fB)q/qlMk`$&-0iP9)mcJ:]R0g(]Yub^&J`GpAY0oGQ0K\"f`-F#63'UXM>r8/T`=$OpA[;Vf`8\\b"
    "WrQ3#T)[mO/c[U+,lgmDa8kl54o\\O_!<=bQH2nETD#ZTt\\Gs2@+TT.SDuVfu'*&C?[K#^q_Z0N5g&Dff#6;[A.KCRk\"oqg+^&JNA"
    "huC+a1B<+.63'+JC]Doad/R/IW;c_p9`L%NgAe/Pmf.D/+of1SO8h->*<6EHR/j_r0E<^*('*Fq%KQ&!#65,3q>]%Gec4e3k5XNB"
    "p]'RZhuE]Ukl:;Tjo61umf3\"\\/-#eQ&HLqme,Llt(]aI5mf,ZT%fcY2$39Dl!W^(:kPt;V#lkkDs8W#sj8Ttsf`(sP%fcn9%KIIK"
    "jo=ND+opd**WY^0!W^.<(]XgA!<C(<rr3E-s8PXjbl=XAli-qbFT7:!E<!6DrVs;*4TEt4FTJTD_Z=fXs8QO.lMo93C&h66$ihdX"
    "nGhkTa8]?DrVp(%T)YnlkPq^bD?#\"aqu:@0p\\t<q_Z*F4NW?Zj\\,VBe]`/$5@fRJKOT32tVZ:uA?N1oDh#H\"+0`W^(oD^0<j8Z4\\"
    "EWE*=3rnRGec.0\"]`14srVodr3<1N/>6$P]7f^X11B<U=`;f*%,QJAU(]Xd@-NHF4i;Y)'VuP-D9`WuK]Dp=ZKE\"7<GlX01W;eCK"
    "aoCZ+D?-R6\"TUF\\ir?@b^&MgIG5p:r$NRU7ZMtR<j8\\6@-3-a?<r`R-$NLD3C]K@m+oq!01&t)L$32FR]DiNEnGfrsWrKm7,66j*"
    "gA`&k&caB]+oj\"kmf/4FrVo(^bl=^C/c`Tb1]Tc@/caH%ir@U0)uqu!qu>7I('$;omf2GLoD^$8*WXC`_uK$%!WY4\\5Q;)k/-$Id"
    "])TSG/HFr5`;^JN>QEU[,65gb('%#./-,MGGlXlE\"9:C\\$ikAK_Z+u_jSo;^])TkPhZ&$)O8h*<NrPpTfDd/tX8g':\"9<rP7fYmV"
    "/-+,u<;upu0EAuj)$&4es8ULHnGgl81]W40IK7(]\\c:%VN<&VNHN2h$)ZUTQs8S/[LB%tf]`64UOoW`+\\,R?H$ihs].KJc6ec6oo"
    "\\c8T-?i[_:l2N^B\\c:^iOoM`f_Z/cuNW2$>IK0!?dJog<a8\\a2o`)B#p]#I<494jM9E.K^qu>\"C3WQel@/nCL$NSKP4TO\"3?iY<K"
    "ZMu*KI/le<D#`u(#6;mGbQ\"UB'EAsL'EI1nf`.E?'`cPZ2ZOm!IfE^ShuCOmh>b:jeG_N0[fA\\odf8G/\"onu1\"9A#mj8YMI%feTi"
    "!s\"Pb[/V0I2up&[T)\\K`m/Pc=ci5p(6NEJR4TH2sScAZg\"9@cfZi=Y<fDf4X#ln]?bPqYE56);rg]-C8YlC9ooD\\pnC]G:P#QP_B"
    "5QHH:`W*XO\"9A#mg]%T\\)?\?]8;?/cY#QOi)lMoQ;(]`=ja8bW.56-05O8fFb8c[]I,ll[!%fck8!!!E-\\GmHI!<CpTmJk0*i;XDi"
    "'EC/oq#AY>T)X3=`W'iV,6/S]PlE<8e,L![jSoqpO8gm6lMiU>:B2O<4TP!Oqu73-Q2feB\\c;!q0`[jGlMlnE0*(><WrK4$f`1UD"
    "q#Bpb!!)lq,QKh)o`+R`\"9A;u[/\\SS:&r!-\"p!le;#l[Wq>\\tEkPnH\\'*(,p.0-[R)$'O5_>e!Fir<BdOT2lk+93#S3<7,\"VZ-\\t"
    "NrT%Wkl2(ljSpk570'jtgA_ieh#I'I3<1W2^]9]$Yl>\"0o)Hr6Q2bh'$ikhYMuPU6`rG#tR/[3fh#HI8K`Aacli2b?%05Vl$ip;,"
    "56.Y^,QQ^$)ZWb9;?.()!rrK)%043D(B?Pt6NEh[3WR\"ro`#C$%fd1AC]FJ92ZT!?=oc/6W;ijs:B7d%WrKd5I/f]9mJh))ZiKCk"
    "]`6O^j8\\TJV>lVVmf.q?\\,VNi70*&]Sc<*ud/Vr%B)h],h>dBP('*.i'EI=r:]Tq`2?;)'-3.c\\p]-HW(]_GQc2ZGrR/\\l@9*\"8W"
    "@/q#B+TN,TIK(Di;ZHk!D?/Mm%01MM-NN-*_>b\\Z'EGK>!!\"hUGQ:87d/W>0kl71Qg&KV&Y5\\_,)?;;gli/@5rr3i9[f<B.g&Kn."
    "fDjP(\"9?LB)$&du3WC9'%06&#.0/Z5&HH2=;#ii]-NGe\"f`/_de,Pp<mf2;Ha8ZqU!W_lmeGnG+C]FkDoD]p5QN'2M.0'eWq#:a&"
    "'`\\O?jSq4?-3+MUkl:P[aT%5!q#C9lf)If3OT1UHcMpQ<q#A83q>YgBq#B^\\:B6%I%KQG,!s$=?0E;U`]Dq3sj8\\-=:&q9oE<$(@"
    "qu7rB^AefGdJr5+j8TDcPQ)'lf`)K_70*#\\0E;.SRK)+Cg&M*Pd/PZt2?<7H$NR[9mf.)'c2[#-0`^tJ('$T\")Z]a7mJe()\"9<<>"
    "mJd[s@K7eVf)P1<`;_(_;#o&E\"onc+e,Q<FmJdRp7K;iV&ccGA7K5(BD#cEn6NF%aA,nIe+TP.8)?\?l=]`7C!\"TTG@V>iUW4TLiL"
    ".KF5aU]:8lKE%kL56.hcg]%9TaT'0X5ldqb@K>Wlqu?6eWrM8^UApPZl2PGt%fe*[f)HWg\"TU1UP5kO]'*(5sRK!Zqmf1!#R/[Kn"
    "c2a=5o)E%r2#u>06NG()&-09@kl:Y^qu6d!9)sYGQ2gma$ih+E.ffJH1'\"KW!!1ULlMgkb[/[*)!<C.>;ZHn#+9*\\g:B1Fr1'$/1"
    "Z2a(grr9A*ec1j5kl2e+df1]qG5oV_*<8J-K`=18\"T\\/oWW2qsnGf9`!WWN,Y5kI\"*WX4[&c`IC@fTI.;ZI1*K`B[(h#Ao*C]H^#"
    "kPsfHSc@[Kl2T]A9`XP[ec;-<`W%%\\,65FWqZ\"D3m/Q&E`rFfn-32]u,64_C.fdWi&cgVb[/\\\\Vo)Amoci;2h)ZX:Hj8ZUh_>i$b"
    "9E=/Rli6h]49,rnrVo7crr3E-('%M<)$#m$@fZ0$gAeAVec2iQ*<6fS@/q/FW;lDf)Z].&VuID1?N:K7\"p\"/m])U%TdJq/b*rrtR"
    "$3181U&QM@'EI1n:&m<TC]Ei&9`P7qfDjV*ec0Rgs8RQKf`1gJaoAFB`;d[RhuE'C&ces3fDhWG(B>?RkPn$P3WLH+*<<,?<<*R1"
    ")Z]%#a8`gPr;R6,$31,-_uC)E2?40djSoPe+oqH=4oiq/!WXGFq#;K;2?;t@&-/@'_#HCpq#CBo%0/9d-3*60\"TZ+5V#NscB`O%k"
    "$32[YM#WnCqYu*HV#M/0*!#7'D?//c_>j<1e,T@GjT\"WI+on88+92KD-iat^jT!7\"G5pY'%KI+A)Z]($^]2UZOT-m4U]2V?=TJF#"
    "_Z7jZSc?h3T`5#m4oh_b\\,XnV)ZLcWc2ZApkl=6SB)`bL5lb^#IfDG.ao@D%[/]k\",ldQ;4TOXErVu`oLAr@rB)eP(OoM*S#QU@p"
    "WW/Cdo)C3?C]KCoX8giP>Q7=r3WJ(<,QP@S`W+fpdf6$@-33rCM#Xa\\p]\"k+VZ>o[p&@8W-NEuC'EB3TErQRK:B/95mJdq%RK/]T"
    "O8k7@i;^=eqYrbZ$NG#EqZ#s_CB%cCli0*Jm/QVU#ls8j,lkXY&cgqk7f\\/Ab5\\18=9#9\"0*%\"49`IEZOoHF%2ucPO<</He/-'Gc"
    "*<;0#n,G<H`W(&]9E5S'=9*1<j8],Yn,FC.$ioPlrVmZ6#6;F:l2Lqfc2]!f/-$mpp]&P=V#U,fi;\\?.#QS$.,QQX\"%03=,m/It'"
    ",lhl`q#@#eWW-Z4!WYRf.f^If'`]le#loJUk5]]+i;_^7EW>D*p&@)RScAckh#H+.AcU?\\PQ**4=9/-rXT-6=ir@+\"k5X'53WQqp"
    "4TOLBErS&upAb'jQ2jtdOT.3=70%f:^AeuL\\c5G*i;[]q/c`Wc^Al+Od/U$D`;dpY<rhgk!s%-V2ZWILQiA--@/ss@jo:DBNrW>`"
    "lMp#Hq>]ISh#BtH/c\\?@!s$OE;ZI7,WW1]P$NScX2up5`aSu\\L\\c9kQ-iiE0*WQ?E^]$IuAH:!T63-o_PlCpf%04lWM#Sq)huBAM"
    "ir9,]H2hOWD#Z-gkl1Y`s8Vin>6*db%fjWLq>XFp%04`S/HD@A\"TW<<oD_Ja*!#%!;ZHRmq#C6k/HDIEmJkT6:&ifE*!#U1m/Rh#"
    "V#[Use,QBH,QLgD/c`H^IfF<d7fUp:s8Nu;IfL#[:]Ff&)Z\\4aUAko,L]?*/[/]=h:B0AS3rlklmf2>I(]_AO$igS6!ruL)+TQ?Z"
    "@K=:Fh#BV>-3.$H5QACr8,pI+8H8\\h^]2=Rir;%>B`I>s`;^JN*<<PLWW;>a=9.@\\r;R-)h>an_-NFk]g].3O70*&]#65>9ci;f#"
    "+oh]F)?;,b*!\"jq\"p!Q\\i;`9Gp&?'52#nTr!!!H.qYpd#!W`,tmJl)Dci<V:p]'^^#QVgCrVm3)'EA79%KI\">#65/4+TN/U'EAL@"
    "jo=uQq>^$c3rnXI#QOl*+93,Vhu<o]o`*\\G.0'VRrVufqn,MhUn,NCep&>@!o)Adlo`#j1o`$9=\"p!Q\\(]Y$Gir95`s8NB*r;RE1"
    "*rloR!s#;\"'`e137KD*@(]Y6M#66.P#QPY@p&FFZjSokn%KQ&!nc/XhqYrta`;eQki;Z4G2?<%Bbl@G;('#c`2ZVb8[f;fr!W^CC"
    "_#Hb%1'$\\?<rgYK-ig\"AeGg-]4ohV_FT0>[EWBkTFT:.s'`]EXQ2pUY6N@u'&-,`2Sc>,X63!JT;ulgq!!)ipdf<eV1B:AS&c`LD"
    "2ugYmS,[:)li4s(*!#+#U]4QuB`R5oH2o;mqYt\")$ip5*U&TuMSc=ZK\"ot\\'AH*SK%fj0?2un($#6587&-*jR:B9;Pci<>2PQ8i*"
    "LAt3QaSu5?(BD/L)ZVerL]@5N)$&k\"IfDM1%0-M2'*.\\)NrW#VYQ&)4,QJPZl2QD9eGh]4/HBqo8H@lPm/Q\\Vk5[RDVuPQP2#nZt"
    "oDcE%(B?u+KE'-p$NTAi9E5q1$NQCjr;TLl#QS?7pAYm.Yl@&j2?6q\\Y5hf-XT-HC%05DfYQ\"_*-31XWS,`He-iebsn,In;[f>pu"
    "r;Z`q;?/u^df2T5d/OOU0E=?;+97`.kl;@sB)iYH>6)87D#iDl49$c1_#O?4&HKBA&ce!np&DH\"B`K%Oo`&\\,k5Wg.!s$FB7fX8("
    "pA`eF1B<L:LB+mb]`1+p<rf6\"=THA>#lr0K+TOh/qZ#COjSp_1_uHk=*WRVh&HI@]r;XV5R/[p%'EEdd(]Y]Yir<9as8Ec6=oTNC"
    "li591XT-uRY5\\4r\"98`.m/IOq6ibX7jSm7#$NNp$P5b[c#lrf]r;Ri=qu;iZlMoZ>;#kJ5=oT-8L&c,l'`W(Og]+ndJcNC_hZ$IQ"
    ">Q9W]&HJp4r;MfXr;^7+r;YIMg&O#2?3%>4g&I]Ek5PYd,6703M#d&FZ2iARPlH@8Y5e:s:]D^@]Dqa-fDk1:iVsGhci/=lhZ*9K"
    "dJsCMA,s.>3riUf2unp;n,It=AcQEB'*/(4dJmGOWrGut_>aQ:,lfFqJcBWfQN&lCn,N%[?2nI9T)U_LlMh(hP5nDY)$%#D%KKi8"
    "VuKQmDZ<'(&cbo39**!2M#Xm_8H@?ApA[/RWrEY2#6=Drd/Tj?o)G-X.KJ'\"ir:D,bl>ca<<06'5QCrfdf7Vme,Q`RPlK;6.KCLi"
    "c2X75!<<W1,QL^B!<>srirA0@_#Ko(2#p,H3<1?*r;Z?fA,s=CrVpX5(]_/IpA^uh+97`.GQ9GuQiMX9N;mqu,657R`W%=dmf,HN"
    "-32j$bPqbHh>\\#d)$\"dYS,Wir(BEIp=o`+63WK]krr:mU`r?nV\\c:Re3rfoo_#I73h#@W[-id$Cmf0Eha8c&:2ZW+BYQ*S]cMn%J"
    "0`^nH!<CRJg]&o,e,Q6Dnc-Q-#QU\"fNW;*?\\H)I*>Q>66'EA=;K`<.p!WX)<0EArhpAPp0l2MY%B`L-n)$$9/&HK'8rVtjV8cSnm"
    "mJk3+V#M>5WW2JfC&n&/(B?Aojo5;\\3rijmjSoGb#67m,5lgf^$NON4a8c,<iW%d7p&@Yb*ro%9h#B_A*!\"Lgg]-I:56/@r&-+in"
    "'*&==63.#b(B.&/,QPRYr;Xk<%043EcMu#dnGf'Z^&BVa(BDb\\R/ke;)ZZ9*'**I\\&-,u8_uKT5lN#lCoDT!qrr7QMmJh>0GlNg("
    "B)bI'!<CdPU&UP]P5t1R!!)orT)arP-NG(c-3/#coD_&TpA^EY'*(u3-NG4gTDsB?G6#ecY5]LBi;Yb:rr9J-Rf=`8NrQ-Z*<97B"
    "g&F)5q>\\>3RK.:+/-$%XpA[S]J,o<C9)l-qPlTqGM>u<03WKrrnGaU2TE!.80)s]+(BB<lrr7fSWrNV0lMgnc7KC(#&-0':,leh`"
    "o)G$UoDeXd]Dt_-#QX&ff`-C\"9E<lJ_#Gb^(B@eB(BE\"c*<>p8'`\\[C,QK.jli6\\Y,ljJ8_uFWS#lk>5g&G%OIfRjq@/po?q#BFT"
    ".0)O4dJkm#'`_bE>6#fH`rBEGh#D9m8c[3;1B77O$NSr]i;]t[m/Jg@:B2.1h#Fqbrr3W3!s\"#T8,se5\"TZmK`rGi6+TN;YGQ?b'"
    ")?@bV[/]t%`;fW4QN.^\"XoDi11B@7N5QEM=ir>;D\"ouUAJH$,[rr3T2.fe&u$38l^\\,R6E;?4</\\,R'@oD_ejlMi%.q>WDS\\Gtal"
    "*ru0;ec.&uJH4@&nG`aoFoS]Gqu8JQjSu.Y56.GX>6$kfFoVdJO8o+WPQ(ac*<72^RK!Bi6i]\"C)?@bVq>]%G('(Z?QiI$a)?Bg;"
    "3WK<`LAr_'aoD2:1&sH;%01JMnc.VK8cTS++TUX(55uN$=9.pld/O(G^]3Bp^&Q+PO8i8]eGl'=oDa1<n,ELj0`]u..0(Rm7K<u\""
    ")upfU?iUZ:D#`JoD?0S6jo<O(W;ler&-2S,5QD&iDZ<Z9f`-R'3rh5?2unm;eGl3AWW4jU=9\"WeFoWK^2#d[Y_>dgA*!#U1nc&ss"
    "MZ5C2/-#_O_uC\\Vp&F+Q/-%O-i;_m<#lktG]`5&5*WXOd*rt*sXoS%mWW3A+V#YN8rrCFG'`\\+2.fe0#%KOuXNW7f7a8[:_(B>$H"
    "\\c3HGq#AA6[K!c:Er\\i5s8V6]@fQr<m/O9hU]BucPQ/i+2?4s%,64VAjT\"?Aao4*s,le&Jk5SN`q#:Hs8-%cOq#=OulMiaB(BE%e"
    "s8NQ.o)GlnYQ-Q]XT6B@GQ@X@L&grIjo*=$$39>jp]%`&XT&q6B)_l3%05,^XT(on!!)Ti^]1qG4ohY`l2RpdL]@8O+TUm/j8f5["
    "j8Tqr(]ZAm8H<#rrVu9b56#p/DZA2c_>f2h\"p\"2n1'%7Pdf7ktB`KR^&cdF^iW$+]^]08n?N;PU6i_''?i\\@L_>s')M>h2h&HEmQ"
    ",QJGWdJoR5ao;>@jo<6uWrMtr'EI4oSH$A(T`;S&4oj[DB)a=\\!!&PhDZI$Aq#<8QUAm\"L@fQK/:]M[>c2Y<SM#Vf%cMpQ<ScAB_"
    "6N@f#a8_M,+op3o(BAd^B`I&k\"T\\E!r;XM25QHlF;?-t&_Z9-)kl9B:^&YS@8-&Pe)#o3fb5Zqj63-c[h#EZ>F9&iN5Q:uhe,K[R"
    "3rhGDg&DE[kPm^GE<*fS-NFbZ`W&\"\"HiS9h\\c3!:MZ6i[.ff#;])U^g\"9A&nN;qi9;#cRU5QGO!0EBN#WW*#\"9E=&O,QO)/@K6N2"
    "PQ2[',6/_aSc@FDZ2YO=\\,Z=)rr*l:7/p<gjT!g2FoR6tNrNnp.0%9eYl?\?V^&KAY3<5WNA,q&XUB)nH)ZYBfiVtq=kl.I[7K<Sl"
    ")$#j#lMnj'qZ!&cec=A&fDc0X0`YAT)Z[kWb5dt28H<]/dJpWS2$()amf1]7,lup'?N2\\Z;#]b[lN!ITX8h&V!W]%r$NO')2?6&D"
    "i;_X5WW0(\"(]]s'kPnigmJhS7huAB1SH\"QJ7f^7&r;V*Dg]-+0r;cBge,NtZgAY:V+opI!I/br%)?A\"]0ED%N!W_`ii;\\-(D#gF6"
    "#6D%.f`)Wc@/jO4.KBkVaT\"$rBE%;uZ2Z9R])SN)$367hnGh#<V#MD74ocE\"PlIugc2ZDqVuMbVh>^[ZdJr,(ir<'[o)Bg3#6E]]"
    "\"TXYa)upWPkl43T2#p\\X;ZDFNd/V;hhu?LQmf0<e?iV\\W[f=SPl2U;R'`]0Rjo>,Uc2U96J,lqU=9(\\gD#if\"pAaFX/H:A'IfS7'"
    "4TN\\*OT,C^(B=X>cN\"a];?-@i\\Gu!s2ueg9UArjF)?A%^#QKea`;cD/@/u/ajT!=$kl3(3dJo[8\\GuI+VZ.k@0`V%MNrMKIm/Pi?"
    "I/lM46iV9/p]'7R_>g\\=PlDm,@K6N2BE.i.K)e1;a8cqTXT19[/-\"0\"9*\"2UWW1QLpAYL#r;RT6&HF$U&-28#mf+.)6id#^kl347"
    "rVm!#(]Xa?pAa[_(]_8L#QQ\"Jg]%HXmJdFl9`W<8-33T9.0'eWo`$WGl2M.lo`+[cn,Lc7_uCGO2ZWFKq#C<m)ZV8d#6=]%pAadb"
    "jo=lN*rt:\"%KHh90`^S?!!!?+f)H-Y7fWkroDd)8r;Z3bi;`9Gm/Q)Fm/K!E-3,1h!WXSJ('*%f)Z]^6o`#F%kPqjfrVm$$%fkDb"
    "m/IOq$igk>kPsE=(B>6O.00;Gjo5G`h>dBPf`)*ThZ)pAirAuW0)umj$ioo!o)J=]kl1ngh#HO:)?:-F!rsAB/c\\EBZ2V33VZ<=g"
    "])MX-2?9$B;ZON3:&qEr*WQHGHN93.o);Vg,QU.11B4f`huDX8CB1C8ci6uE$i_(EP5e8Vnc*b4AcTLE\\c39BGlXK:Eraqp:&m!K"
    "IK,W5(]Z]!3WP?CN<-He\\c5\\08cTh2n,Kfq[f:=Ijo6+sh>^OV]`5J@hZ/E2QiA'+f)Lg2HiX!C!!&&Z'`_#/Yl@r-$30/fp]!#L"
    "FT7U+gAd?:QN/W<mf.A-49'F'lMi42P5jeH63.&c\"p!cba8k9#ao;_K=9-eL\\Gro8$380JHN:&G1'&?pnGi@akl<UA%04iVZN!8l"
    ",6/;UNW3hqci4:O:]Y,,!rs2=ec0gm9`UjeM?*DNb5VeKN;d8c\\H)R-rr6p;U&W+3D?0\\9Z2`SYb5[e-IK(Ml0EA0RY5^ZcSc:5@"
    "('*=n)Z\\=dk5Q(p3rhkQ%0/s!$imU6rr=\\P=TJ<uciDl$mJlJOaoB$Rm/PQ7!!&\\lV>n++g&I]Fr;Qs#+TOk0SH#>`3<1f71'!75"
    "^&L(mZi@c?8H>Lb/,r3A=TFTa:&onH3<'9bV#YE6C]N/g%00!#BE0[bC]>g`1B<@5.f_%!=o]-7[fA,`l2SU\":B*lbQi52/DZ;Bj"
    "2ZW\"?k5X]Gg&:C>M#ZoCn,MhUE<$\">4TCrOAcU3W9)l3sAcO@]?2t<4&HEXJ\"TXP^,QJb_6iS,+FoZ7W)ulc8mJgDk'EGcGq#8,0"
    "QiEi]F8ni3;?(J5,QY[\\[f6U5C]NAm8cX5=nc)Sh_#MFRq#<8Q)?@;JZ2ehC>Q8XAErbP+_#H1j[f9G0pAZ994oh>X49&@]IfQ2B"
    "0`Ns00E?J\"$NP>MrVsk:.0+er\\H&o7NrP.>o)Jaic2W4mrVr\\oYlGO>V>p,dpAZ$2e,Q`RErWHF<WM1\\\\,R6EV#W\"G=TG?\"7fZ0^"
    "H2i<mT`5r2,60_(2ZWgVX8d\\LDuequOT4PEf)IZ/b5W%R'EE@X*WUuqRK/6F<rZ;&r;X8+V?!Rq&-/g3'`a?q*WU*X>Q:`'Mu`>H"
    "R/];L_uFcXG5teH]Dmum^],\\^%fecml2T-1+TOh/ao<ml=TCehgA_0R5QH96!s!EB#lld^BE0=YL&m85CB*`$S,al9-NGRq$34E5"
    "1B@CRK)as43WL<'DZFAKX8aFFr;Z0aGQ<!hK`LN?&-/g3_Z(2J0E;adD?(.HY5eG\"_uD\"_o)DelfDh3;KDu#R%fjfQm/JL6c2Sa`"
    "!W^mQ,62cbl2N(1ci5m'qZ!)cTDsB@5QHuJa8d1[d/^9J.f],?<<'E,Yl>UA0EAW_P5hlg.0(Ol:]T)Hg]'bDpA`/4W;u#Z*<@Yj"
    "i;]kX_Z)(c-32]uRfG8F/caN'T)ddK%fgYNiW!is,le#IF8u@B7fWSiMuWMN_#M.Kg&E2q8-%6@oD^uS3WSXK`rCShnGRt=Yl=h+"
    "%ff-#CB*Js?i]$_?i[h=\"p!Z_#ln?5Z2`PX?N<:i<rX'<%KO`Qa8kW-hu?+F/-(t8L]IGR.K:Um8H::A:]Fl('EFL#DZBh=qu3;h"
    "NrO5%qu:((qYmi$%flk7k5YG\\quDiYnc),[Er\\?')ZWh:qYs4h-NI9LK`LZC])OejQN.NrErb_0#68cEq#BschZ$(G_#N<l9`U(N"
    "OoIiMb5[M%QN1b#\"opO]&HJL(GlX!,BE-E[4ojjIJc8RJqYtF58cU=@oDZ?$8cN?%#lniBFoS$4_uO!Adf97FLB'X?li.Fp4TGcg"
    "-ifq?r;R`:7fWep63,1.WW/[lP5kjgZi:I7a8^Jd\"p!HYhZ\")dT`4ulq>ZHRU&Pl.jo<U*5lgHT&-)e4rr5XkM#c`=1]WjA=TImi"
    "#6<'M\"opsi+ojG\"C&fR\\@K4jWPlElH&cgqkNrK:`ir9Vk%fcq:E<&B,1]V1ha8a`jZi:(,MuZ-D6NEh[kPt2S$igD1ZN'%dir;aR"
    "56)W&,QI<6p&<J@5QK@7V#MM:kl1bcKE+C?rVr/_)#t-H6iRc!s8N9'>6\"s0o)Bs8HiHD41'\"$K`rH#;?iXO6'*&^Hci7#GV#MkD"
    "nGiIe*<7_mK)ejNeGn%u$ier\\hu=\\s4odG?IfRLgJ,flUGlSBUB)hK&h>[ZZ-NJ\\t-30\\;0`Y8T-ii9,WrP0[&ch>!]Dq@\"=9.(T"
    "/HE0XHN.=P%0/TmJ,l,?0`XlI8-%HFp]!;Si;X2cKE(E?V>q;1qu8t_VZ6Djr;O,(^]3p*n,F:*n,H#\\O8m<$!W_TehZ#M74odkK"
    "0*)\"O'*$S`HN15Le,Rbo\"T[K\\nGdY3!<<?)r;Uj<pARM]f)K=]kQ(P[3rhGEh>cL7Fo\\H?kPrm.RK.=-O8j%sW;hhWmf34bi;``T"
    "\"olgH2up\\meGlcQFT;jN'`ceaWrFXMg]+2P0*&`e('$5lj8T8`-if2+GlS'LQ2m?Q>Q<md`W$hV$NTPn$NS'DY5b$mh>]nDB)oRD"
    "K)ZVefDj+qV#XWt;#k;1lMoiCHN<\"(/-+6#63&,._Z+l]h>^(I0`]&iirAWM!r``2l2U&KZi:.-9)pC@#QPkFfDk\"5o)C]MA,oC*"
    "(BCW;\\,Y=c+991WVZ87JNW?HdYlF+j;u\\ELn,G$@iW$ptDZ;9gLB$$.rr7*?^],JX$NSQROT;?[0EB8qkPrm.l2MM!/c_FAHiVt%"
    "#6525/c[p4%fi$uWW2\\lG5`<YWW*b7q#<ha)up3D*WRem#lro`RK,>JqZ#(Fq>[SshZ%*dG6\"]E2ZU,_?N@e>=TIggJH$&YIfLSk"
    "/-%[1C&`_`GQ/6Ts8Vcl8,r\\k\"98Q)Y5a:W^AkYA+94D%UAlS@7KBXl3WRP,/-*]iB`A&470(F02ZPi<*<:NgY5_i/j8YYMWW2Yk"
    "rr42Cd/T^;T`>H#('\"@8?2sj&>6#ZD-ieo#!W]S,2ukQ2RfF0'a8\\F*>QCc'/-)4@JH2PG-3-mC[Jp7-U]>`@C&mo+*WMr8g&D*R"
    ",llj&`rAO/nc)2]AH9IE2ZVD.XoAY,m/KKSnGaL/!W_B_2ZV)%[f76GX8i%r3</:DSGtPJ>6*jd)us^Qm/J@3cN(?P^&KS_#6;X@"
    "2?<LO56(ui#lmg%kl9?9LAqneHiJ$b\\,TJ/lMn$f_uKZ7PQ,e+0*#\\c7f[l9^Aj`'+TG7<GQ>kck5Vdg7f^U0c2Spequ>FN*rnY."
    "pA_K!%KI^RlMk&gh#H./2uj`pf)Io5\"998=GlVga8H<c1V>jd\"/-\"6$!<?$ul2PJtErP5$WW#<d:&o54m/M5.C&^9piVsPk*!\"^m"
    "dJl0+_uCMQ3rhnQSH/Ea`W(/_O8inoq>WJU$NLV9.KG&\">QECU3WLE*])N0=9E9A<.KE3D'EG98(BF%+(]_t`L&^WA,QL%/H3!U<"
    ")?A%^])P%ql2B35^AkYA'`]*OK`C99>5g5VHiU,F*<=+Z2#j`Y_Z(;MqYr,IMuYa9_>jE4AcVQ(WW5'[[/Z`tIK)b:<WM=^D#h6K"
    "1][CP+TMuPjo5to3WMGGZ2ZKXaoBok.KJf7ao;bL3rgo6WrG-[nGdD,DZF8Jqu>XTmJlq\\)upEJi;`0D63-HR#ljc$NrLj7>6+U$"
    "$imj<?N7)+s8NB*c2VtfAH3SJjo>)T.f\\u:`;`O2kl9iGlMi[@2ZTHK,lk\"G%03a7nc/\"VU&R^bbl@55(BF1/jo-P+\\Gu:&[K#ar"
    "6i].GK)^W*>l_nFP5qH[U]2tI*!\"[l%fktrqu7$(,6/nf=9'BBn,N=cmJkE1ScA`i,65OZ!s#(qh#Ac&/-)@B>6$/RfDZ`hFoSWE"
    "(]ZGoq>ZrbT)behSc=QH/-'elGlQ:nFoT\\dYQ++l9E8;t`rG`3WW.bRS,_OK[f6j<M#TI7L]@PX%KM7`8,nDG7KL1%WW1EHr;Xh;"
    "kPlt2)ur/&]`9M]l2T02S,OE.&HE7?hZ*-Gs8ULH!rs#8#6=,j+93>\\'EJ+3>QFNu,QIiF!!\"#>+ohuNrVneVo`#O(rr;utli/@5"
    "iVu:G#ll@R!<<r:p&>^+p]'gacMnpcmf3(^f`)'S'EApLi;Z%B'`e%/q#C$e'EBEZ.KBJL!WW?'jo>5X0EC#1%02@ff)D*;aoHhh"
    "VZ4R6a8ail5laOX3<3^mnc,clH3!a>d/F.Jo)I>A)ZOLO]Dl.:0`]K!@K0O2_uIaWY5ba*IK*^UY5l]F^AgJ!KE2&P.f`3BZN%*-"
    "FT:V*i;\\N3#lob]UB\"d'JcBB_!<B\\12?6VT;?.7.h>cF5]`5/8NrL1$_Z4HONW0.^V#MJ9?iZ#`0E;O^q>[>l!W_Ka&,u\\2.0.`p"
    "JH%V1o`&+q,QM3Pao=@#2#jl^*WVr7_#@O<<WN't,leb^_Z9Q5#ll.L\"ootM,QO\\@d/S1fB)mD]RK2:G`W,Q/nc0p8U]2kF1&u+j"
    ",QP^]_Z..H/H?1Z#lu\"GO8hQIp&@G\\ZN/5M>Q>cEec5.=VZ$VsqZ!>j4oZu3\"9:pl)?<D1-NEK56i_i=[/[Z99)uU(r;X,'d/Mo%"
    "huEBL3<0`nXT*8?[K)Nl!!%`Qq>UKs!!$@+aT1/saT1]-rr39)<W52_)#tWV*rtd0FT5&8n,L-&\"p!*O&-4Zh8,n/@'`cP[q>ae$"
    "cMsL9m/PT9PlDHu_Z()GRfH4aSH'6%aoD>>6NAV:OT9+q6NCEm2#s-G*rsI`?N>u`rVquZ7f[N/`W2P0GQ<KuaoAFAs8MurLB#j)"
    "Sc>hmbQ!.nn,F:+'`d7n<raoS&-1Pd!WX;B=o`UC^Ams-\"9:dg.f_g7T)_sn494pNI/mjYU](r-L]G^\"'`X-mbl=aE1B;%fX8`P,"
    "df0jYec0Ugli-&II/j6JRf<lup&IJ\\:B8oEgA_og[f?+$;ZIg<*rmD`.KKnW2#p/H)up3Drr.9F[K)-am/QJQ3rjm5'`X9p\\H)'t"
    "AcM2u)$\"RSG5uX`U&^MZqu>7IJcL9\"<WBQ.=ochITDtM`h>^:Ol2OicC&`8SI/iX7[/]1d$i`Km7f`AcT)TK)MZDZ79)r<!Rf?(^"
    "b5Z/TU&P`*!!!?+GQ>Y]hZ%!`;ue9G8H1CE49.tRl2TiE%fe0]kl-eGJcOC%NrKmqgAg+2PlQsIq#A).+96Zd56)`(PQ0#0,QQ$f"
    "Sc;%Wi;XPmPQ5h+_uGu$$ioku'*)8:$in]T2?5N5q>UHqIfP?+h#AMtmJhP6!<CdPa8[alAH5s8[fG[mh>`919`Q%2hu>qA'ECW'"
    ")Z]C-?N84KoD_5ZS,aB+L]:-Mh>b.fW;qPNblH)idf3VQQiI'b*!!\\P2ukr=b5YE@r;SSR,QJkc%01hVYQ\"Y(9`W?9!<CUK?N1]>"
    "rr;9`!WX/>\"TUaeg]&>q%KNm9\\c83#4oe(Q6NLHm<rg\\K-i`Z8D#_HRb5V_I.KHIJ,QQ$f-ie8f%KO'>&cd1WXoE#6quAMQ8H8hm"
    "_#G>RC]AY[Qi@Ts&HG<$%KI4CUB$_^IfC_p7K>FKcMt9OMu`YQ3rnmPScA3Z^&P)3:]HLU,lgC73WMAE3<09al2O6Qjo%FDL&V\\a"
    "Yl>pJV>m[tSGs#u:&qKt5QL*LkPoB!B)a%TI/pGLdf9:G/HCe1aoIt3AcN>A5lamaM#b`uXT-ZIl2NdE])KSIkl1tiqYt^=If=s!"
    "MuOXpbl=.38cKt6L]B73r;ZHiJH3Xg%KNa5;ZM(C0*#2UlMk5l_>p5/=TBWG/-(;%eGoXNjT\"KEnc+IH&-)k6n,Herg]+GV7fY%="
    "!rrl4$imO3OT7*9@/qGNp]#.2OT:gLNrP%;/cb2:Q2g+Kp]!tg+op9rDZ@?K>5oWDfDh6<'*$8WXoK:=!!!0&IfP!!nGa@+3rk':"
    "0E@^E^].:6JcM#8?3'Qr2um7a\"9JK$bPr+R$ij`:,lmc@q>V?5[f>@e*WQBDPQ)$k0`_4Q!s%rmIfRstrVpF.OT<B#'*.1p5l_,i"
    "g],b'jSpA'kPlM%=TAF%_>g#)c2Speg],\\$PlKtIl2N%0$NNNo8cU[J(B@;4dJpiY_uD1d5QEeE-NJu&+oqN?)ZUTQC]=V>r;S\\U"
    "1&rEsjSjl5%fZS1?2tZ>BE)3:mJl2GF9!ro!W\\km.0*$A6iZ*E$39GmiW&9E%fd\"<L&XjI%fi+\"hZ(Uq7fXJ.0)uji[JpU7KE(?="
    "\"T[3T\"TWNBQ2i]@aT'WeqYn80ci630\"oqX'HiW+)1&rd(B`J\\EWrG*[$31>3<rdXK9*!<;.0+Ago`$*8T`C,Q+ohiJ\\c;$raoDA?"
    ":B9e^])PV-o`%ehpA^rh3<1K.jT*[-i;^Xn*rm#U#ls2hH2oAo<WHA(GlQIs#60P[]Dkb.oDa[I&-,)urVs)$*rt!o8H7-<-3-40"
    "c2SIX1&eT\\eGl?Eg],4loDc9!ec/tVdJlrAh>e`!C]>jaec2uU>6,'1K`G9Vjo=fL0`Zk+df0mZ4TKj0Q2dTY4TLB?#QHX]lMp8O"
    "+o\\280`Z1m@/t*CrW!f9/-+c2n,H#[kl6SAJ,iLJr;YsZ('&U\\kQ!aGGl]o*@K<5(kPs99#lb/1oDeXd%fk>`OoKJ&3<9'Y_Z3\"&"
    "/cSuSg&DK]S,d(!#lp1i\"TZaG5ldDSF8ugOI/c\\:Z2Zufir=o:`W$eU'*.D!?iH5g1'#c&)ZYfrEW?aQ'*._*]DmTb\"9=#RD?*W9"
    "!!!u<_Z-h?GlXZ@*W[noh>eDnE<*NKA,dnV=9'`L+TTpi6iZZU)umeT5QH!-F8oJFpAY?tN<$`n/-%1#k5XB>W;f6c70%?-jo=oO"
    "o`(ul2ZP?.fDi&Tnc._Nd/HiAJH$2]`;fl;4ojL?*<7>bV>pDlL&d#00`Z7p&-03>kPn-S:]RNqAcRMa63%u**WY$r_Z0</)ZVGi"
    "7fYFI=T@gg7fOD-`rB$<df0XS!!!`6a8^Pe\"T[W`0)uL_]`1D#2#nBljo>;Z&HMh1E<#P0Rf?\"\\+93eig](1Pdf5m=,ll[!U]9QX"
    "*WR8^Y5c]Fg]0tI+oi#Oq>Ta\\@fQW3$igV7,QN5l.0)(&=9.[eUB!7R8H>[g7KA_S>l\\^>/c^h1[f7$AhZ0GO=9&j3n,D/C@K-c:"
    "/cbqO\\c5D)/c^\\-QN%Kr-32?kc2Y`^B`I,m'*'<Y#lkeB.f_g7&HF0YKDuql8,p.\"LB!bCR/dBj!<Dlof`*l1NrZNd7/ql=%KP/]"
    "!WX>C561NZ:B8'-f)N\\gGQ/ieNrNPgf)L@&2?3dY%foT/g]$76;?/`X'EBH[jT#&Un,N4`*<F7]X8bin:B2U>PlPn*X8`8%%fc_4"
    "+TO:t2uqn:1B<L8CB(mF;?4f<;#dg\"'EG!1nc5$V)?\?f;<<(VN4oOXF@fN8)!<=DG7K9LiW;klW<<2\"Xq#B\"H%KE4(!rs/<]DpL_"
    "jT.1<ZiA8LU]?VYB)j4Xp&?lL]Dmfik5R4;Rf<`qA,pNIO8u'U\\c4Yi+TO:uM?'m\\K)d.s'EEO[XoAD%*rtO)\\,Qm;pAa:T]`?gf"
    "@0#!\\])R$TMZ+e\"$NLG4<rY&Xec!5^AH4mo>6(f*;ZO$$-iY@jPlF8Sn,LN08HCjPRf?+_490@#]E$(RZ2Z*MWrH6&HiQD2L&Vkf"
    "490R)3<8jS$NR%(-icd<$NQFk$NMm]L]Fj_[f>Rk*<7eoJcFR)&cd1WV?#!D[Jp:.o)J=]iVoeU!s&,r!rt(V*<*/AD#Zm'H3!U;"
    "o)H)sE;qfqgAbshV>jNqa8mgloD^THD#_r_.fa\\kaoCu4R/\\N6#68]A]`7X(+951:pA`56E<\"&\\mf37c#QX;m48sg3/HE'Uec4G)"
    ";ueWQUAqCqT`DP%[/_<LA,eOhq#B4N=8u\\/+TV'4li/41%05/_U]2bC`rE=DWW0O/%KHh7ir9#ZT`6G@F90bfOT9_.;u\\NNEW>\\2"
    "kl3L?VZ1N6df1Tn;u`lt:&nT\",lkIT,l^^ArVo.`AH9mQVZ0-d?i\\7IMZ:s$TE\"ZcL&ZZ&D#hu`qZ!2f`;c8+!s,J&,6--l#QV=5"
    "C&^'k:]Lt*-NJ,c&HK$7`W#$\"k5PSb-33T9)?9j>2uj`p\"9AK%3<8^OgAfIu8H@uSp&>g.2ZOm!o`++Sc2S=T+oiV`#64r.aSu8@"
    "\"9::Zd/ORU)upEJ/-$=`p&>3rmf+=.huD:-0`V[`.f^7`p]'.NfDcllq>]:N'EAL@,lkIT'`\\^Dp&?ZF!!!o;,63T$ci6H6HiQn@"
    "(B:uGbl<P\"!<D*ZB)p9X\"p!3RHiSEkkl.R]eGg3_s8FhUT`83rG6$M\"#lmKqiVt##MuVo=2#mOSVuUr?s8VKdXT0ID(B=jDJ,l>E"
    "o`$QC$33p'YlIr-;#m$a2uo9E=9&j3#QGeEnGaR1&-*CEZ2_<6IfG-%490X+2#d[YV>mLo,ljqF=ocSB#QT5Of`+nM4o^fI`W%=d"
    "O8nAC0`XN?%KL>FPlH@7e,R5`\"9>A\"@K1`TWrPTh/caB#MZCfubl7tL3<1`5!<?7%$NSl\\pA]I>MZE;I)?=%BI/ju^[K#Ch/H?Ib"
    "*<=FccMq,K*WR_k@fS7`9)g1;^]-b'9)s;=;ZJ0F`W,<)LB#3lGQ5kdBE&D@ir>&>D#a_>_uC)EhuB8IjT\"WI4TK0qe,R&[iW&lV"
    "\"9@6W!!(jT#lk;4_#G2NM#]I60`[.4NrQTg]`<igEWG/\"kPc+p<rVppp\\uB:lMn9lli/I6c2S@Ukl3XCa8f!9*<4ssQN)(-0*$V)"
    "])P8#PQ0kH]Dqa-O8hNH?3&RV!!'b50`QCu(B>i`$NPDNG6![',lm$*\\c!!<;#l.HqYrn^nc),[QiTSTFT?.V!s%`fbPmJ#DZ?d<"
    ",lcX!63\".g0`O0656(Z`.0)@-5QG!gh>XSWj8b);3<,0A#6;dC(][81/c[3t&HK$7XoLZceGeS/li2nDo)=4@g&L482uoEJi;\\B."
    "KDp]-bQ\"sLI/b8gLB-<6^Af/QV>qA3nc(QK)?\?-)aT%\"p^AelIFTD7;1B=!G\\Gu=&V#VtFlMkc&!s&?#%04TO/HB2ZL]<qF(BDYY"
    "Z2Xt-#QT>R(B?5kX8o:#rr6a52?9]USH\"6A0*(qML]9^AaT!po@/rIkci63/NrStUVuLZ7jSqmRrr:%>[/VEP[fA>e3rhbNRK+H1"
    "nGg<(KE*t3E<&6(;ulmshZ&W9%feWj[/V6Kci6`?\"otn-_uF3H4TEP'oD]a0eGo(=o`#U*4ohqi[K*W5)ZZK0q>[,fRfCA,r;Y@J"
    "VuQ&_q>V316NGC2qYuQTMuPm>-NGe!U]1]%:]MpEq#C6k;#g_!#66%MgA`W&\"9<KB*WYL*-3.HS\"9@Wb1&r$g>6$\\aXT/4u*ro7?"
    ")Z[GKgAb\"M*rmJb,63T#ErT#;f`)9Yf`+D@9*\"efh#FMVT)\\ij\"TTnMZ2Z3Pli18k'EI(k\\c;F(h>`--YQ#pLIfRCd0`X66`W$SO"
    ",llp(1'$J:$NLS8bQ#6U0E@I>nGh#=!W\\Yg]Du4;1&rBrmJck[4ok*P'EBK\\(]]j$QN)40`;cD/B`JD=@KBU3UArsI62sa]-NK_<"
    "PlEB:Z2\\54gA_T^f`)ii&c`LD>6)eF<;mC.&-+Zi49,WegAiN\"L&_ke=oTKBhZ'YV+TU-ob5]'QU]6h`BE/hKp&@8VTDh@]S,Y2C"
    ",QBFtRK'Pl-3-%+(]^90,le#I.KEoXaT&LE)urA+UAkr.h#HgB/c^.rFTD19<WLkR.KErX$NIF3'EB9VD#Z$d+963X#lsDnci;Pq"
    "m/@Fop&EkJ(B:$,`;hFhnGi1]B)l9=#lk211B=-L#lpIpao<(U#68?9a8fWK=9'!6R/f)E;uc:c%fers+opL\"*ru*9PQ.Q\\)?>6d"
    "`W%7bnc&Xj;#pCkCB2!H#6:b'A,ssUJH(E)(]`h#jo0B&3WKfn%KLnW\"94Sb2ZGuA\"TWQBqu3r%]Dr3;o`+^dFo[X)4oj^E/-%a3"
    ",QR-0JcE[gE<(Xl:]T/J2ZRFh+TNP``;_ar3WNRg-igRQ%KKu=_Z/`t+9:a-LAqV]&-2\\/b5[.p560^CrVrGgGQ?n+'*+O%h#H@5"
    "nGgu;fDd?$'`aHu5QCfbmf2JMfDe_Kbl8X_ec5(;!!!T2$NOuBC]Gd^)ZUKNUArgE_uC#C9`QdG;ZOf:o)IYJ!!\"VO$39Sq-3-%+"
    "6NI,cgA`T%G5hUD=9()Vkl3[Dm/Q>M_#GJV_Z-D22uj3aU]2#.kl2b*,lmfA,607p_#I73#68uKlMo!+(]Zf$6N@c\"#lmBo_uB]:"
    "1]YMpf`/P_AH;c1bl>ld3re1=o`%Yd3<2hT70&_T'`\\^D8H9\\0+TMB>YQ,(3:&nu.@fWn8E<'tY=ob/oec:g3)?:QRQN&N:\"TSo1"
    ";#nZ:V#Q\\[qu9UqWW/[m63-ZXM#cK6bl8mf\"99nOg]%``J,gVj6N@,ePQ0J='*!aeW;e+C$NRI3,65R[\"9A)ooDdkN-NB5.iW\"$#"
    "l2Ltg+9:3s49)>\\5lf[>%02pudf5=-4TIMCI/m1GmJgJmM?!,Hf`.B>T`>K$rVo1a$31Y<dJpr\\(B6f'D>sY;gAbIZkPn<XhuC^r"
    "2u^;d7KB+]70$NkDZCXT/HFf1ir@R/)Z]1'2um%\\4ok<Uf)L@&!!)ip%0/NkI/k2dI/a?M\\,REJq>]RV+TR,oRfAKM63+Fn5QEG;"
    "\\c2[1Z2Y@82?7CipAc<9\"ooqL@fZK-qZ!2fkl3aF]DiWH,6/hdV>ng?kPsH>`W#T2D?/\\r*<>C(HN4o`&cgkiT)U)9rr;Ti(]a1."
    "*WQTJb5VSF3WQhmNW;'>V#V518cRfM8cTM))#tEP,QPRYY5^Q`7K:X4(B=R<,lgR<f)HWg!<>mp2uj-_mJlDM^AfGY$35)G/HG;?"
    "p&D>t?N=U:Sc=';g]-dCbPijhK)[(rn,F=,E<,,#1B89mb5X[+9E>(lq>\\hA)Z[VPj8WNfXoL*Ts8Str70\"D07f`2]e,SD,#66R\\"
    "9)paJU]5K:55uZ(&-0fO%05YmgAaJ>OT29Z[/\\bX3rn%8n,FL1.KJo:p&Fph('*FqHiN()QiE?O-3,Rs-NHL6q#?*L+95pPV>ocZ"
    "+93Maa8bK*pAcK>eGmkp5Q;f*:&sPY%04TO$io\\p;?/`X63-6Ls8OSL5QJ.j?3#$H'ECf*CB/&KQiH[WRfHOi5619S$3.[<&-'EE"
    "1&qIXjo6%qp&B^G?iLT9.0-aT\"9?[GTDs*8+ojh-#6<]^@0#-`_Z']<9E-4:5QA@q;ZGGMkQ%U^V#TNUVuKHkF9%=#1B6>5j8Tbm"
    "qu7T8('#!J[K!N3hZ(n$L]8\"f/H>8@fDeeM2#sEO;?7O5nGfEd])UjijSso6d/RAO%KLAH7fV]PX8bcl-3/u(.f`lTT)W$qpA\\.n"
    "df6-CTE\"rl70\";,2ZO9e=TBZHe,T1Bg&F#3Oo_ZcTE+`dkl3L>-i?^=fDk4;VuHr$*rk[.IfE4EAcOjk$il4c)uhMj+ol6U)upiV"
    "I/lk>7fRu=ci7VW*roRHp]!hc1]RXYnc,]j`;]i<0`\\9S$37U9pAQ]F(B@P;PQ)p/BE6'P-idQQ+oq980`_(MaT%h0ci6!*blFdE"
    "3rh/=[f:@I.fJi8V>jKp`r74`m/OZscMpK:3WRY/&-0TI[K\"#Bh#BJ:kl2e+Z2cTZLAsO>8H2*XO8jn6\\,Yjq]Djnl&chA!])N0="
    "5lg3M>6+*kAcEqS+TPUEmf2qZ'EG?::B2%-r;Z?f.0)+'J,_Y2_Z*I5G5t)4q>VcA>6\"'kf`$L&q>W\\[bl8dc])TJDaT\"^0o)J=]"
    "mf0?f3<.\\3_uF$CJH,6@df;0(eGh9(T`8^*`;d7FaT)&8o)FUJ-icO3I/i^9'EFm-6NH]WV#M>5hZ\"f#VuJFN')qq3li34LZ2a1j"
    "H2o5kNrKOgquCX8B)iYHeGhW2@fWM.hu@*a!s%0Wjo7:?4obN]f`1[F>l_83\\GtUhT)U)88H8tqCB%96%fr$rMuYR48cMWe7K7T3"
    "nGdt<*rluTGlX'.V#JI86NHKQ3<7M-V#K-L^AgS$_#K`#%KJ0_r;Z3b>Q<^_MuW,CEW8f6AcSS*M>oU9ao@A$lMukC$NH(br;YpZ"
    "D?!rCN;jRl#lk&-])TDBR/Z4I!!(sW>6+^'k5X9;e,K^S_uKN3)Z]g9!!!c7qZ#FPl2TN<p]'OY!!!<*,67E:%KIRN#ls]!f)H?_"
    "nGb6Dp]($gf`1LAqu8MRo)DMd)up*A&-*(<h>c=2kl997#ls]!\"T[?Xmf37c/HGhN(]Y<O\"TSu3q>^'dlMolD%fktrqYrDQ2un\"!"
    "s8Te4U&X3Q63,L7\"TX#O2uoQMWrRYL^])a_WW+^Rnc%JIec5+<hZ*3I[f>1_(''-kO8lon+ofphQN17jmJk9-PlMa'3WSFE!s\"ej"
    "r;Z]ohu<u_63(Kqr;Y@JXoI_dli/O:=8uG(4obuk%KHM0.ffVLeGmGdJcKWelMk/j#QVjD0*%dJ<WJ$Wp&?$4@fU9D.0!`UlMo*."
    "9`M$kh>\\]\"!W_0Ydf6TPMZ:Nm#QXf&1&p\\A=o^G\\*!#R0OoVWbl2OEW3<0rt#lkJ8gAaJ>NrL=(])V3u2?8@/YQ-*PYQ+\"iXoJt4"
    "-ih?gd/O@OS,b2B4ojsL;Z@1+s8QR/N<!u!V#N+KbQ%57d/X%D_Z%aYV>k--h#Csd!s#n3[/]+b5QDc'^Ai$L.0+GhrVs_6!!)ip"
    "&cgG])?@JNo`$lNk5Y>Z/-'5\\+TTO_*<3_PZiJe[QiQFOP5c3rq#:!e,QQKs&chD#dJn1c$NLb=HiT')h#BeC>Q:T$RfB;d+TPC?"
    "iW$[mmJj?h?iL<1h>]M9@K7;H'*'?Ye,M3(p&FO]bQ$8qjoF9<0`_1PYlF=p*WW_Mc2Wb&WrH6&(]]g#<WH;'('&g`g&IiIir?.]"
    "T)\\]ffD^C%rVoFha8k,t;?3*ac2UB9huEKO#QV(.U]5<5q>Wh^6ND*+]`;sMB`R)kScEa0GlB`'aoD5;o)A.Zec5IGIfN@HL]=j_"
    "+90jj!s&<\"0)kA?D#hNTli..hd/^9J'`_,3!!!]5#6:4m;ulCe?i\\CMJcH_i4THW))?BF08cKn5QiPM5#6<NY)?:]V$i^J4rr:7C"
    ",QR63#lpt)K)cD^!rr?%8cW/sQiL7gWrHo8=9'`LL&]I!PQ.BWd/Pm%e,K[Q9E3oLRfD%?-iZ7.0`Y>Vh#BM;HiWd<+98&7%KJ!Z"
    "qu<5e0`XWBR/gt%7f_oU.0+\\od/Om^;ZD4H!s&5uhZ&!'q#:s,aT%b0C]Nr(oDeOa*!$!<56-WB%05>dqYs=jl2T02=T?MCPQ)*m"
    "XT-KE)#uo%/-+`1ir=N.YQ\"n/%04uZ>Q7b)%ffB*p&?H@/HANGZ2_lFmf1H01]Y,e*<8,#XT72X%fd.@$im%%\"opI[O8gL+eGjFe"
    "'*.+nr;XG00ED%NN;s[nAcEhP\"98Z,lMj0N*rmqo#QU.iO8nPG%KI:Fkl2b*d/Se\"(]`@k9)p\"5ec1.!FoV18=TH8;@K</&Yl>:8"
    "qu<l\".f^@co)JOcec/&<?3\"40\\c7*Y\"9<QD]Ds\\e4oj^E.fTqX?iTcuGQ9f*>l_bAg])s,n,HYn.KD($C&i;TH2m10q#<#J`;`C/"
    "_uDq$XT)#qg&DukJH$,[*rpZg`W+Wk[Jpg=m/J@3p&G'lOT;Wc,lmrEQ2f83k5W'nq>Y\"*li5H6*!\"%Z:B8T<]DpF]AH0[LD#aM7"
    "M#S%ePQ0nI#6-CXDudEJ!rrT,)usFJ^]2sd8-\">C9`X5Ri;`3E,lee_>lZ>S-idWS3<7D*OT/2X#66%Mjo0c1,QN/kZMsn)>lSdC"
    "\"o^Xa)$'R6ci8n&G5qdHrVm?-8H>mn!!(%=)#tHQ63(EnYQ$<W<<+EI56);r.f^jpHN5c#$3.d?5l_2k)?BF0&-2D']`5eI70'jt"
    "$ioGinGf?bq>\\_>Q2nMr!<@0?1]Z2._uE('m/QMRec-Ec-ic^:)$!b=W;idqFoS`H%fh1\\0E2[c_Z3I4b5W:YC]MES#64r.:B3'K"
    "('),LG5hRC-31CQ+93/WC&gg)@fR2CP5e\\c#lma$1]Yf#0`W^(U&QYD(B>-L_uB`;%fk&XHN.XX2#sNR!s%olFT<Tc3WT'Wn,Ll:"
    ",62Z_+okXD,QKe(<<*+$d/VSpT)Vjlbl>]_])Md2\"99YHo)I>ANrUR.'EIFuPQ/5o`r@=brVm`8:B4W!2ZW%@&-2b1.f^CdIK1Yo"
    "3<8gRh>ae\\B)h5t/-&$;]DjMa*rsgjU]9rc(]^K6)#uVrW;lYm4THc.[f>jsqYuNTJcB*X4TNY*qu>p\\,QR]@5l`M;h#Gn(ci5Hp"
    "%05qup]%Q!2?<%BT)YqmdJas_n,Fg:!!&Yl:]S?3,lmoD6NA#)K`;S`;ulms.0+8d3WM2?,lg^@)$%VT3<5-?,67Q>^],)Mao<F_"
    "+93bhc2V&LqYs@l.faMg/cbVF&-25\"jSrimc2ReE8c\\J_Er[Eb;ZN`qc2S\"K%f`L-jSo8]X8g!8l2TcC)upHK]Dqg/?N8:M(]]s("
    "^]+<7n,MqX%0)\"\\$NSWT(BDtbbl=jHJ,g;aTE*RCSc9]1W;e+C;#nuC@/qALkPm[FIK7FgRf<Zo`r@@cCB*2k8H=2>nc)nqci;;j"
    "bl6T$)?\?E0F9\"N)2ur1B#6;gE'*'ojrr3H.8cTe1<WEp8nGd;)`W+lrh>f;2ir9,]df8G/7/nM4#QWKVnc.DEm/KQUBE/JAOoULA"
    "r;ZEhg]%rf_>da>J,kT0h#B>6;#oGP49,omj8V(=Sc@[Kr;Xe:_#H7lr;Z3b/-##:(BDJT>l^)g6i[o$r;Rc;i;X5dci5^\"5QHB9"
    "/H@-t^&P&3FT;sQcN$B6D#anCK`C68WW*k:li/^?qZ#(FV>iISF8t%qo)Ho5AH4^jm/K-IVZ2t^$32saq#<)L3reCC.f^Ccp&F:V"
    "$NQ1d+TO:us8SPg\\GlX2GQ05pRfE!Z'`_)2R/e!&,lf(gmf-Yp6i]=L$igY8!<DBa^]/`_B`S/4)$$Z9.KBbT-ii?.VuI,)o)B^1"
    ".f_a5]`17s+og^)li5iAnGi(Z'EB3TQiD\"(B`FCu/HG&8HN,St'*&UE.feW0561KYT`=-R!WYFb70#XS*<7Ddkl3sL/H?aj!<Dfm"
    "*rmbjnGas<OT6j2q#@>n2?,uC1B8X\"/c`rloDc?#49,Qc-ian\\kl4$N!W]\"q#QS33r;R'&/-#\\N^&JZE=9)n3-iaDNS,^n9EW=Yj"
    ".0'YSl2Mn,&-+inTE\"-T8-$p7f`*/rVuK-bnc(!;'EB?X-ii6+_#NQsX8`_2*WOjnT`5#mD#i&bi;^Xnbl:-4B`P.4cMu#dmf+g<"
    "q>Uj'jSotq4oj=:r;YRPKDu/Vqu<,cmf+F14oj^Ef`4bIL&^97aT%M)&-/1\"[/Uj@6NAM7])VU+g&EW($NTu%2ZR:do`&n2bPtfI"
    "J,^YlbQ#9U:&rN;-NLs^$ij$&^Ajr-df2]8[K((C@K;ntoD`q4jo0W,8H2op$3,qa;#g4g8-!*!63%#d2?9HNjSs]0XT'IE('$`&"
    "h>gOUC]A5OXoG0rDZH@/`;`F0\"9:1W%KP,\\]Dk\"o+99afc2YrdP5c'no`$iMg]&Ar&cfKB/-&EE\"9A8t(]`4gnc-3#aT(9\"UB%\\%"
    "B)i5<!!\"5Db5YNBOoM?[Zi;NU1]P)e=TAp3\"9>n1-ihTn])QUI/cb\\Ho`$3;2#oB3n,FI0OT1gM\"9:1WZ2a\"eRK!s$huB#B$iobr"
    "4TO(5.0/K0f)GjQ!<>1]s8N0$g&LF=1]TH6,lenb-icO5\\c7ZhdJl*)=9'fN0`V1RUAs9RYlCa's8Q$upAYa*>Q<dae,M-&rr;cn"
    "q#?]\\IfJ+$3rn[J[/]UpVZ8(E'EB`c$il@g$NM\"DnGh8C]Dj_gnGh8B8c[ZH*rqu6n,N=ccN!nDa8Z8B!!)*[f_ufih>^LT_>aQ:"
    "4TIhLVuI)(P5nqiD?.!B`W&.&.fe*!'`aKudJqSn(]YBQ]`0G](BELq*rs1XNW8)>i;\\N13WQ#V_>e<OEWC4\\M?#j@?2orb^&NW_"
    "+oj_*mJlALgAgU@?2oc]+TRr1+oqK>63\"7kbl@V@.0'q[D>t4KcMul'V#To`OoGUcGlP5P+97f/ci6<2V>l)Hn,Ui8k5WL%n,K?d"
    "_#H:m_>d:2B)mhh*!!qW]Dhj1rVtXP%KPttnGa+$kl9972ZVV4i;_F/)Z]U3eGgKg+TUm/1]Z;1!s%?\\m/Pl@irANJ)?B^8_Z)=j"
    "\"T\\/op]'CUVZ6Pn4TNP&%0-P3$io\\pq>^3hn,N1_(]_h\\rVt7E/-,PHlMhFri;_^7qYq`>*rts5*WZ*;%fe3^Z2]ga%f]]4dJm#B"
    "F8nT--NAVr6NAb=W;pT3C&m,j]E#)5?iPTU6NEST6N8#*U]842WW*,%l2SHr,6,R\\rVnbU^]+H;*!$6D&HK-:DZBtAb5Y-80`[UA"
    "4TP*RT`:tkIK1hug&UO?E<\"tu70%u?3WDSLJ,leQ,QPg`VZ3k\"AH;6\"[fF,A%06A,e,RboEWDX12#sfZ\"otS$56-ZB2?/7-IfF?e"
    "Y5eA!ao<ahGlV4O,lfCp(]SITmf2AJc2RtJ63&_?(BFI7D?+)F*rloR^]5&K(]aR7hZ(Xsli1Dop&NA;:B:@nV#M_@bPtZEci5Nr"
    "h>ae\\/c^Y,QN/uFjT$V,@fK.&o)F+<AcQZJ\"99/:!<E0\"X8e+XY5dJ\\1]K<4L&W+mmJj-bjo7:?#lp4iec3tqN;ogU3rh5?+oiAY"
    "rVufq2ul>Hq>UX!/-$mp9`ST$ci:'HGlKc(q>VfB+95(8@/nCL9)fh1rr48E&-)k6)$&OnMu\\b9U]BNVbl:oJB)gK_JcJXJSc9c3"
    "T)\\3XoD_kkrr5Rj'`]cb'`\\@:O8g1\"/HA`Ma8`@C!!(.@gAfCs70'^pqu8VUe,R&[Zi>aZhuEEM(]Y$GC]G(J_>c_\"K)g`-^&KDZ"
    "7K;cTGlQ\"fP5t1R70$HjUAqb'DZ=,Fp&FFZ\\c4,Y;ue6FRfDXN>QBldO8rekp&?WENWAkR`;[[S2ZT]SRK&-EkPpVC!!#@d+9&nP"
    ">lPT@'ECH\"*WKjSiVn$$i;_[6]E!<Zdf3_T;?5PRdf3t[o`$?\?:B6OX<<+]Q!WXDD1]XTVm/AsE[K*N2%KOQLjSqLG:]LRt0*%49"
    "-iYe!5lYg'Q2hU!m/S^<q>Ud%MZB4G.KA*$i;_O2[f:pZF8shkk5Q7uq#@]#!WYdlN<#XOQiBPT1&ttfpAa=UQN0e]B`Qof.faqs"
    "a8`FEdJm;Kf)H]iiVsPk_>alCU]46lDuY%^6i[Glrr:RLKE#ok/-*ck>6#*4])T#7^AfV^:B4/j%fi'uQ2c\",1'$53'*,uN!!'>)"
    "XoH9=9*!6:ir:k9g]-jEgAeJYnc+mS'EE@W%feNg%fk/[;?30dqu7?10ECnJ%04?HX8bTg.f_=)3<6Yj)?A:eS,WirVuKfug&F;;"
    "-33f?o)F+;=oeL#NrV]N>Q=U#V>jZu)?;_s]DiWH&ce@\"f)PRG!<?!tp\\uT@SGsc5X8i\"qhZ!ZXnGfKfG5jK$-31s`;ul%[i;`<H"
    "*!#C+6NA80o)C3?%KLhU8cZg0rVnJMSc@[K7f_QK('#]^M#[8MgA`Z'rVp@-1'#PuB)gok\"oqa*7f`/\\#QQseN;lEK,QM-NdJk'a"
    "$NRg=eGo=Dg&E`+3ri\"UlMh+i?iTEki;Wr\\ZN'(e%fjHGa8`%:('(H9o)BX/g]-12k5TZ*#lr`[q>^WtDuf5(df0s\\MZ@GjVuQ;e"
    "7fOk:-NCp^8H:[L1]Rpaq>[Jp`r@mr/-*HbAcQ*9;ZJiY\\c;U-rr5sudf97F%flA(:]Q[Y?iT6fa8ZAE!!$X3$31e@,QPd_N;j:d"
    "&H8^0/car3XT/%pX8qnm$NTbt/H@p6*WXpo8,ren4TL07aoA%7g]+tfI/kbtcN&h%!<Din*<.\\mJ,hY2_>gtDGQ4`D[K#(_L&bBV"
    "70!GjU&VP#bl?u.p&>6smJiIO@K6K1hZ)4-kPtJ[nc(!;eGfdS&-)q8GQ6CsFT8'7#QXMs#QLV#NrUa3k5XuO7K=e9l2UATX8k`j"
    "mf1i;Zi<r(6iaq$G6$t/.fd]kn,M&?C]>a^8cW].)?@eWs8V<_<WEC*+ooIZhuD%&huC[q!<@]N!<CdPoDdMD?i]Qn/c_jMcN!&,"
    "2ZQGMe,L6b`W)V3@/q_Vf`)]di;[EiG5tPALB$cC\"9@K^!<=,?B`K(P<rfc1M#YQrRK\"*(TDpGBH3!(,VZ/.HXT.)U&-*mSdf0dW"
    "q>ZQV`rG3$dJr\\8qu9Imci6]>!WXhQVuIG2rr9\"u!<=GHdf0LO'*&sO#ls/g!W^mQao=3u!<CULe,LTl;udR3jT\"fNj8U5%]`/NC"
    "%06&#$ilLkLB%DVFo_48Sc8fms8W&t_#IC75leIqqu?Nm>Q=a(`rF-[XT)&rp\\ulHiW$gq,lmT;7K=2(\\GrZ1n,L'#0*\"QDlMhq+"
    ")ZUiXc2S\"Kq>W>Q]`0VbqYq0.XT/;\"V#M&-XT.A];?-^t+ohuN*rq?$d/PHnTE!(6h>b.fg]+harr4eSJH-DbZN'+fg&M$Nbl:05"
    "HiG\\uoD\\pnV?#$DFoW]d%KQ8'q#@Gro)J@^?i]m!C]?\?oR/_()7KCR1:]M:3mf,]U7f]CchuDa:.fa2^QiHaY'EI.mjo6;#huE-E"
    "cN!J8q#?WZ:]R9j.0(@gp\\u97&chn1rVm6*2?8:.$ik#AaT#rSci<;1BE3ni!!(RLHN2OqA,lN-=o_\"l*<=OfqYq--,66j*:&q!f"
    "DZ:.GjSpJ*H2uk&%KK$\"pAYF!oDe\"R(B>BSd/PKoSc@dN'`\\46!<<Q/ZN'_\"$38?N^]2.M63'j^63&D6%KPVjkPkYbfDc?]70#1F"
    "4ogB<o)H,uir9>cGQ?q,.0)a9bQ%;9?N;GR0`XK>li6#FrVmK1YlE;S/caf/&HE^Lh>]&,5lc62*WX[hm/K'GX8grSkPs<:*WR,Z"
    "ci<qCg]'\\Bir='\"fDbsR]DoA?F8tM)qu6m$+oi/S#6=#glMo$,3WL#tirAQKg&KS%^Aiid\\,\\/^s8RlS)up<G,67H;-NGOp1B:ka"
    "#65VAoDe[ei;^Xn\"9?7;h#Gh&/c]>\\hZ(.ddf7Sl1B=uc^],&Lq>]m_&HLkk\"TT29h#B;5*<=\"X$NN]tB)i\\IK)]*V,66Hti;Yt@"
    "*WZ6?%KIdT0*(;;YQ'dc<W<X2(]aF4*rmek%04*Aq>UQt*WY1!`W,Z37fWep;#hX;VuO+'#loqa*<>m7huAl>9`Pq/'*.(mkPr<s"
    "/HA':'`d_&cMnja;#nl@)$%PR^].(0*rtX,X8`J++TUR&d/P6h]Di-:iW!*^=oYl/X8`S.8cZj1#67'i!WYIc*<=gn/-(A(QiCIo"
    "jo8'U&c`+9NW=P.\\GnMgdf2*'0*&li$31kBDZI]Tir:t<RK!NmfDrJ^o)E_1iVs#\\(BD/Ki;X5dBE)E@df8_7#lrQV5lfmD\\Go_4"
    "V#M_@(''3k>l\\[?)$!Y:i;`cU^&R3ocMn.Mnc)/\\>la6kS,^q:6iWt^Zi</gB`G[Df)Ok37fXP0;?0;h2?<IN<WFuWqu>XT,QRcB"
    "#QS*0_Z(&Fo`#R)jSqCDl2UMXhZ)^;YQ#C=[JpL4#QUe&`r?MKIK'`V`W&@,q#AV=)?@,D4ocQ&#6=c'&-1bjk5TZ*SH&Ne560XA"
    "3<6;`T)U/<?3'TsQN&]?eGfmV$39Sq;ZJ`V3WL-\"+9:X*C]I<4*!#(\"1&q[^p\\uK=a8[UhC&kpHC]Gg_eGn,\"pAa1Qf)P^K_#FQ<"
    "r;YdV_#GqcU&W(2d/Pg#;#hU:N;p'\\-icC0[Jp4,$31),li2tEf`0(nrr;3^!!!<*\"9:[e'EApLk5PPaMZ4aud/V8gDu`!#.0(gt"
    "-3+SWrr5gqaT#!7!!!*$0ECtLir9)\\6NE8K*rsC^#QU.inGi%Y%KMjq:&otIir<EdkPm7:%fjlSOT4MDBE/297fOJ/_Z,Sp^Agn-"
    "&-*^N_Z/KmH3!I7KE-#l9E-XF63%Mr%fkVhkl6A:jSq+<i;X#^AcU'T*WSP-_uCPRhuD^9`rD/\"<<+$>^AlOXA,ll8\\Gr?(d/TL5"
    "A,mSLnc-E)h#H%,#lm[!h#F)Jqu9Xrg&JAXU]99P8cU=@DuV]qc2Wk)]`1>!]`05WO8kUI*WV9$aT!+W=8t\\h%KRjU?N:'+'**:W"
    "l2NU@EWCFdP5n;U,lhudWr=LKS,[s;BE/&5]`2mM\\cB/<JH0cl7/ojY,QI950EA!M1B0<7Ooif+QN2jA;#kh@2ZVh:<ri:#\"9:F^"
    "\\GpaP(]^?3\\Gla5ZN\"82aSunR@fI,B9`SQ#/H?\"U[/X/,B`NkeRfCt>OT0V,PQ8i+GlMseo)G]hd/W))#lk52`W(8aq>\\&+Y5bL%"
    "YQ1j+YQ4Ft0E7=;h#?.0?i[J3a8U_m9*2!jmf5-C*<6QL3rg6#\\c<';1B:>R^].sIp&Ah.FT2aL#6;:6bPtoL+oh0656(`a]`0\\d"
    "ci5EoYlK=SQN'qbc2UQ>W;tTO5QA:okl6P?eGiMK\"TUaecMq\\[mf.A.hZ&i@@K;Ae&cnL%Yl:HubPjp1BE6BYHN'*/,Q`2irr=qV"
    "ci630lMn6lp]0d_%KQ&!NrL[3rr7cST`9'5*<6uXP5f(n:&hs-1'$G8rVp+&m/PuCYlLg(cMo$fjSqgPqZ,FPo`\"@[;?0eu%KJ?d"
    "qu;<Lg&D*Rg&JJ[*WRtrGlT,jC]HQt^Ai<T]Dq=!*rt[-FoWE\\VZ9'a493\\,WW5-]!<CmS,QLO=/c`ljZN&&H'**pjir<?b=obu1"
    "KE(fJ\\c70ZHiT3,#QX`$&cbN(;ZQ(^\"9<EAl2Pr,e,PI/Q2e`$nc,op@/q/Fh#FPWmJl\\U=T>?\"6NB@OScIsRYlGI<\"T\\Q$C&]CX"
    "%KJ9b\\,\\krIfLYm-NK5-R/jPn3WKNflMjiaK)h2:%KM.^g&FVD!!&>bMZDc:OT.BBO8mQ+SH+iQdJq>gqu8MR:]Rd#$NLtCqYse\""
    "!W_lmH2l_#kPptM@fSOie,Sk9hu>&(r;MQQ*rmek?3'^!K)i^eZN'Oq2ubr>56,['g&Nf,L&a\"0i;\\u?R/m'`*<85&('#ufV>r=M"
    "(B>c_Q2`<6bl<\\&VuS@K;#b;2bl?T#K`IkIj8V\";nGb!=6NG4-HN;(c)$!,*#lrBQ2uaBgX8cW.&cbi1^Af;UcMoX\"p]%i)$ioMk"
    "-33N7)#tu`8,tUKWrLoTr;Y^T560@9D#XJ8ir9)\\n,GrZNW1O0kl6hHi;\\$$iW$Xlli40g#69/O<<3!tj8T,[nGhJI>l\\(/NW@?("
    "]Di!6hZ*'EBE1[*h>aVWj8\\ZL#6<Z][f6=-NrTjoX8e1Z,6177KE&Xb\"p\",lDZI6G!!!-%('&UYrr;*[e,L?eEr^mnFoV(59*\"\\c"
    "n,JONa8[4]o`%>[\\Gq`l9E=edQN*`[kPq:VV>pc\"n,N+]5lf@5JH19%@fS[mf)GgPlMjc_-id0Gs8P+Zmf13)j8U>(KDuD]UAti*"
    "?iSm\\mf._9:B,bB'*-nh1B8g&63-ua!s!oO\"9;F%&c`[ISH+TJK`B[(I/ra9f`)chm/L,e3<0osGlLV?+TO:u9E2p0O8kXJVZ7qA"
    "h#Ha@=TIsk@fV2_FT>PET`=Za&-,?'6NCKo#QXMrpA`#0p]!ebJ,e[2?i^!%DuTk=qYpg$RK!Zq1B7[\\&HK?@'`dq,C]M*IPQ8&i"
    "#QPP<$NOE2f)M6>g].6PN;m>ePQ+bcK)]rnVuOI1rr14Cg]+ncE;qEg(]YBQ+ohfId/O4K3<8aQ,6/S]M#S%e9`O>VrVnAJG6%L>"
    "kPq=WM#[k_\\Gl^4irB#XZi?'c+TNnjU&US]D#g@2_Z.gZ-iil=5leY!N<%`5$io5bs8PdmK`@588-#\"VM>nLqL&]3o]DlXH=T>H%"
    "YQ*5SNW6cnhYob?M?#O7,60M\"WrU-=9`P7rHN7p`5lV#gDZ:%D\"9<$60`Zq-nc*,!BE0[c$i_1H[/^%'cMt<P-NHI53<*psX8meN"
    "O8lTe&-1Ga-32'coDjXG7fY=E;#m*cUAofErr;WiEW6FJ@fPirpA[V_nc$`3OT5@\\Q2bh'9`K>;a8eU.%fdFH*!(Qh@fRPNDZE*("
    "VuH5dO8g.!WrT4$:]P>3b5YKAV#YE61&p85kPl4rhuEEM/-,#9jSoJc#6;[A_uG,b!WXeP4oboi`;gDJ%fj->)Z[bTV>lJRX8h8\\"
    "OT1pQT`5;uQN+u*BE(L%49*A$AcH-;ZN\"21_Z*I5<ra]Mi;X>gBE7`+JcPBALB\"LXOoP.T!s%olB)luPh>a/JJ,o0?IfIXl,lkFS"
    "$NS-FMZ<t^QiH+G8cY@\\cMs.0\"TY\\)!rr`0(]d)+j8\\`M+olN\\aT\"I(-ifk=OT-I)NrQ$X[f;s\"62qJq*WKjS)ZND/(B;AS7K@]6"
    "DZK2)Q2iK:HiQ)+Q2m?RcMk`]q#Bma\"9?dKGQ<'i_#O60FoVsO;ucFg%04fUb5]!OD#j)*'E<mgVuUi;T)UVInGcPhmf2VQk5]W)"
    ".0(ap!W[rSUAnX$WW/@cDuVHkdJiM51&mF;\\,V-];ZC5,n,7V5$3&'IR/gat8H9e3?ifm!;#i9N-NL1I+oVrOZN'Lqnc'L.]E!fg"
    "]DjD]SH(2@MZ;E1k5U&5h#@ocqYs4g1'$G9rr8eo#lk524TJ^eO8hWKYQ+V%.0/]6r;I3,WrQW0,ll[!qZ#=MjT#5Z1]YMqq>XLr"
    "c2XjEs8P1]0*$h.:B0\\\\rr:+?ZMt=51B:GU:B8iCZ2Z3P1'\"*LYlBmeaT$&Ug]'24kl8Et5le_#\"ooG>#6<HW1]T3/f)OJ(i;]\\S"
    "5lg9OEWH.>CB&PZFoO)ps8W)t0E,M_]E$UamJkQ5`W)J.*<6ZOh#F)Kc2WLu.K;@-0E=B=Sc9H*0E3<uh>d$Fq>Zc\\O9\"_KAcO7["
    "X8a.>PQ8]&M#UES`rCGdq>Y10>lXU!8c['7_uCSS^&R9q:]MpD_>h[Xli2507KC:)ZiI`<2?0r^'E;,64oh/Q#l[g(o)Nq56NF(b"
    "QiGe>S,Y5D63*)I`;alY`r:Yl^],AU,l_]]\\Ge#ZNrLg6q#=:m@fZK-8cXkO!WW9%NrUa3o)I#8l2O3P)$\"^XS,X-%GQ?:oirCS0"
    "_#H\\#qu>+El2TlFm/N\"E=9-#6q>\\;2i;`TPX8bQf)Z\\^o/cbSErVu*];#hX;2ZQ,DOT-^/,lfq*A,k$X:B9ARDZIZSqZ\"_<+932X"
    "D>u6hS,_[Ok5UYFaoB9Y&HI4Z('*V!M#TjCL&XL?56)u0>Q6thZN'k&:B274VuM\\Ukl1Y`E<$UOp&AA!NrX(trr7ZOdJl!&\\c4>`"
    "0*\"39pAZcG70!Jk^AmX$>l[7mU&X6S/c]Ye(]Y<O5QI2OM?$EP,61L=>6+6oHiIXW/-%^1nGgW1qZ#@NqYs[u2ZVA-NrPRKVZ06g"
    "6NAh@C&^9q\"T[lg0E;mh9E0A>^],DVJH5ED^]3[#M#_2gqu;WTi;Z.E#66R\\4TLNAq>W;PEW@<arr9t;1]Vb#;?-\"_)ZX[S'*/(4"
    "+97i07K?Nj1&tY\\H3!a?DuWN3;?1/*ci41LhuCRn&-,9%&cg&R`rC5_W;h8GCB4,/]`2OCec-6^3<1?*-3&i&g])s-9`XtgH2uCn"
    "-NG7hZN'.gVZ._<\"TUO__Z*7.pA]mIiW&*@-NG@k_>jQ8rVt4Dq#<2O-ii'&m/M5.)Z]4(.0.-_iW&-A(B?i&1B>Mr$ijf<(BF71"
    "4TOUDjo=rPmJj<h!<<l8Rf=N2,QR$-B)n:u7fY=F7fPLL%0/itL]A:mC&mZ$D#c'd^Ae`E&-*[MrVt7EhZ(t&^&PtL\\c:^ig](7R"
    "(B@D7p]&J;]Dn2t_Z(2J&-,f3_#G,LEW@rrrVs#\"$NN`t7K@K/ec0^k>6*1Q.fcmT!!!E-2?<:J`r?VNZN'%dk5XB>.KHIJ8-&;^"
    "3r]rq\"oq!jFT<Ze493(p70$$^NW8eR:]O#d,64hFmf*OmcMtoaN;r5D*<8;(huBAM#lr<O_#IpF]`73qiVtq<_Z(5KY5hi-,QOqG"
    "$NN<h8cY^f%KJWl&chM&=ocVC2ZP'&/c`Qbkl3=:^&R-mcMn@S'*,-6#QXJr%0$_9fDjJ&aT(i2560[Bnc'a4bl9BtrVt\">7f`Mf"
    "mJlALcMsjCR/`ZUfDjV+^&Lh-VZ5TSU&QkJgAfV$EW9MJ[K\",D#QVF8rr;Ng5QI;R1'\"HV2ujTlC]JAR])NHEo`$-9\"9;@#4TKd-"
    "l2U,M,QQ^$_>d..+opj,GQ:nH`r?)?L]@)JFo]nhUAlJ=YQ'4Tr;X>-bQ(-5iW&cS'EGN?S,[I-pA_K\"Q2`95TE!IA)ZLTRQiE]X"
    "?iNOojo;XdK`C?;0E@mJB`OY&PlSl)63(6jiW+o;U&X-Ph#Ao*;ZM+D+TQoifDj_-*rsLaZi:d@I/pVR6NCWr!!#+]\\Gt1\\ciED3"
    "GQ0](SH\"iSjo=QEpAgT]c2Z)h\"9@0UOoL:<1B>AoNrLC*AcE8@#QOZ#C]Bh&C&]aa'*,iJ@fJap;?5VS5QJ=oS,a*#5ld2NZN,IT"
    "I/j*D0`XTAB`M*4p&B=;+ooIZp&F[a>Q6bbFTAQD:B4]#/HFc0d/RYW+TR8slMnHrS,YhUm/J(+ScD.X\\,WT1!W[fOM>t$aHiI%F"
    "_#Ma]TE\"?Zc2SX]]`5eIQ2gXZiW!irn,FC.FoUe-2#u>03rjd1K)eRF?NG'F`rH&<0E;sjli5c?56)5pe,SJ.mf+U6JH%%u,6796"
    "BE1j.;#nf>3r]]jA,r\\1bl>of7/qT6&-+clAHCKa!!$p:e,QBHU&UJZrr9&\"f`.uP\\GtalT)Tf2M>rnAo_p?\?IK,K1!WODF(]_/I"
    "?3$>l;ue]S4922XIfQbSM>uoAnGam:B)mPaV?#u_l2RCU:B9\\[ZN!`$ErbP+B)l9<5616RSc8ZiFo]DZEW;(\"B)g]f&cc#6#Q_./"
    "rVrGg\"T[T_E;sSNec3_k\\,U^R7/m>hJc>oSDZ>dtao:#n=T24u')rdK;uj?+KE.YE>QDP=@K:`TUB%1lFT7-rgAb=V0*&E\\E<&K."
    "rr8nrnGiFdDuViu,lm]>OoS&Qh>]D5,QP%JqYqZ<4TO^G)ZUTQ%KI=Go`%5X&cea-!<BM,f)P.;)#tHQ_uKN3#QPD9h#G(geGg<b"
    "m/ILpkl8a(&-*aODZ;Qoq>]:Np]&kF/HA0=2uleUf)GjQci<J6d/U0I#QP)0Sc8clh>\\;lg&L47;ZPYRk5Wj/o)G`hmf/RP_uJ6d"
    ".KCXm70!Ypbl<:qq#>12/HANFkl8L!rVqQN-NH%)ZN$m'b5Y*7p]%W$S,Xr<&H<=B1'!X?`W$GK0E3R'aT)8>=TC2W>QB-OTE)>!"
    "j8\\iQq>UX!PQ-=:ir<3^aoBQar;SbWaoAFAM?\"RqkPl.p*<9+=\\c6mRbQ#T^pAb*kbQ.A:\\Gr`4)?@t]#QTASk5X-7oD^NE)uq,^"
    "a8Z;CeGibRp&BOB9)fk2Yl5mJoD`D%>5tr02#fH6Y5]jLJcI2!CB,LYVZ>KP&HKBA*<8A*_Z).eqZ$3e#6<9RiVu.C\"9<9<b5X'o"
    "qYrGRP5kFZJcHqo*!\"+\\9)qcgV#N+K(][b?;?4l>mf0Hi4959YT)V^hkl6/50`[77)$&Lmg&I-6,QJ/O0`YDW&HL>\\r;Xe:aT!Od"
    "h#B&.&cgG]*WW&;BE0%Qh#GLrOoMihT`=K\\^]-.k@fHf9g]-pGFT;LD.f^Lg^Ajl+d/P0fci?!)jSt8?%00'%pAZTB9)qcg/c]/W"
    "Q2cL:+92uRZ2]\"JRfAlX560mH\"9>+pN;nM1q>W&Is8NK,S,`rtnGb<E\"T\\8rfDcci:B1Ir.fdcmg]6gCfDd&qo`*SD/H;=Be,L`p"
    ">6!FYWrG<a494mNa8bB'K)`plOoIlNr;[o>#67d(%KK3'jo6.tLB)Dr'ECf,R/]n\\/c\\<?O8jS-V#R+g4od&4qu<\\r[/Z<iir9&["
    "P5j;970)9G]`1q15lf=4V#NCS/-&BD,lg+/TE+3U+93&Tp&FX`*WItsi;X&_RfBksT`8^+<<0N.=9'NFRfD.BNW7l8I/aNRGlST["
    "!<@WLRf?@fe,St<+TU[)oDeRb#lqO9oD\\sofDcH`YlEJX_uNp?dJpu]cMuf%$NTJl&-,H)&-1Vf_Z(e[2?*p^\"TZ^F2ub*&R/e'("
    "8H@TH/c\\?@k5RXG)?@2FlMp\\[8-\"&<m/Me?GQ;sg.fattI/ht$_uD(a:B3'K?N>o^_Z.j\\_>h@O=9'6>o`+=YeGn)!rVojtp&@G\\"
    "3<8:CX8r1uC&\\hH%KI4D+98>>,ll^\":B9VXci;8iVZ%2.$NNKm1B0<6+oqZD2uq_5;ZJlZYQ)`Er;Z3aO8nkPlMimF2uoWP.0+ht"
    "7f]%ZPlD$iW;e7GDZK,'*WTOHTE\"$Rg&L.5+TN2Vrr4YP#QOi)\"TS`,eGi\\P$NLJ5pAbEuEW6dSrVnPO3ri^hA,u&t>l[RunGg#u"
    "QN$[Zg]+b_*WI/\\c2\\a_5QI,M0`YM[j8Y)<$NRO4RK\"?/\\,R9FYlDN>mJi\"C9)sSEJH+.!2#o0-5leq)hZ(@kkPt#N/-#\\N)$$B1"
    "\"p\"DtY5clKh#E62_#H+h\\,S2`XT.YemJgo$A,kiok5X'5AH1immJf]VGlJNZmf5*Bf`,+S%fhXi492bgrVsq<AH1TfT)Vpn3<0lr"
    "JH'*Zci;l%!s!$8?N<b\"#m$_!WW1rWN;j^p4TP$P\"TUpkYQ&hI,le2NB`NM[fDj+q`W,3&fDk7<(BB0iq#:m*o)GE`VZ.\\;Sc8lo"
    "_#J9O1B?A5-NJ&a<WDdmjoB,q!s!HC0*'l/OoWK$3<8FGYl>15QN*ub!<A,[Rf>\\SL]?!+3<7M.-igdW3<>9BZ2_E8:B0DT-NMBj"
    "^]-h*WrMnp/H@-uD?.]Vn,M#>jSo\\in,LT2Y5^E\\#6556fDi)TJcA+<NrL7&_#N$cGQ=ZAUApkc6iV?0#ltM8k5TQ'4odJ@HiWR6"
    ")?Aar<<(&>k5V7W3<4[3C]=qG/H<3Z1B>W!,ljtF?NE\"`j8[4#aT'uo%fhpq0`_+Ojo/Qd>6*FX;?33dX8fR,WW+.B]`3uk\"9=;Z"
    ".0**Cir?OgkPn-SWW1BGr;X\\7SH$q8#lrNUdJj^WdK\"dsn,EUm=TBZHJ,k9'KE)M__Z(DP^AfY_BE239fDiYdMuW>I_Z'c>;?0&a"
    "h>i0-&cgbfLB$Z@*rtO)(B@Y?*<57'0`^nHK`D/SJcDkP`;dONcMrUu56.AW'EBifoDapPQ2_^%aSueOrVqQN`;e-_Y5bd,^&Q:U"
    "rW#@dp]'@TdJjdY0`YY_%KPbnVZ/IQ>lTQY2uorYh#Gn(DZ@o[fDf\"S;ul.^(BH5i*WW>B>6\"I!(');QE<)j:dJg?MNrTIdW;sg8"
    "F8q4![Jq<Kj8UV//HD@Bp](9nbl<h*iW!Eg_uBi>j8Uh51]Xo_NrN>`XT--:!s'hMp]%u,+TVH?<<.LK1B>;lF8nH)2?22+@fX\"="
    "O8l*WIK-YRQiB2KQ2o//nGjL-bl9d*#QU7lH3!..k5Vsk!W_-Xp&>O&>6(`(gAfq-\"otM\"]`7j.+94.sb5[_,56*nJ])RWfb5]?Y"
    "%05>d;ulIgp]!AVmJfHP!<<r:!ruL)#69P[6i]1HX8fF(l2QeD!W_-XA,nLfS,^A*\"9?gK`r?>FE<$=GqZ#s_dJpu]F8q:#9`P:r"
    "jo=HB7K@Q1*WQiRBE2082ulGJ&HILa\\GsJH/-%j6kPl1q]DnH&\"9=,USc>GaAH+gn&cf-8N;lWQp&@\\ckPnK]JH0Zh0)u4X#lr]["
    "NW5RL('*Ls-3.!F'EE7TdJrA/-ii<-*!\"=bN;sXm\\,Z.$gAe/Po)Ee2s8N6&nc-0!ErakmJ,aWkH2uLrGl[41&ceU)HiNd=5QF%L"
    "W;h)BY5b-pB)qo1UAr=7A,`b6f`.WE$NE!a)ZZ0(d/R,H2us6a3rhJG_uQ_:q#66Pd/OOT4oejg?3#0Kk5R.8)?:TSrr6R0HiN@1"
    "ci5[!'*.S&fDc'Ur;WAgmJe+*WrGor5QE86FoXu3EW<QK'*,fIK)Z/X1&u\\%hZ$CPo`+ggg])O!l2M+kc2[A7rr;`m0`]`'s8Vur"
    "#lsDn)#ssC,QN)i8,s_3f)OV,2?<7Hj8TAb>6$kf`W$MM8cZO(g&Kh,/c[$p.fc:C]`6pieGm&Y.KHjU)ZXjXG5lad#QXl(Z2i\\\\"
    ">lVnFG6$7pe,M`7b5\\pN%0.jXnc.5@8,k^PRK).D\\,RNMNW?oqHiG)d!rro5Y5]aIMZ>%'8-%9BOT<2t>l`CS[JpR6\\Go5&\"9@6W"
    "g]%oe@0#fsaT'<\\5QL3O=ocVC$ii-b)ZZ?,2upGfqu9Ck%0(SQjSrKcm/Zq^F8q'rUAuM=WW1ZO\"TXkhli.Lr]DiiN4o]F#JcGTH"
    "YlDK<DZHp>4o\\dfr;ZWnFoOB#QiP5-S,f/^cN-]?3WRA'6i[Mn6i^9g*WY$r_#O-.-32p&G5o_bD#ii#8c\\bgqu7$(/HGME/-,VJ"
    "0EB,nYl?uh2#u8.r;XM2/cRO*@fYNgA,f(\"B`OG!nc(HH[K#=fkPoc,o)J7[#lk/0@0#!\\bPrI\\rVnGL_#G;QoDcc/+oqB;?2uAR"
    "oDd2;MuNhY^Aljcq>UNsgA_N\\_Z/<h_Z(k]6NGsB$3?Ck^]2d_%0-A.M?#\"(%fg#=)?2Dk%0-J1oD^WI'`U`).feu:X8d5@$ilFj"
    "'`_/42#qRpDu\\er[K$1)7fXY2VuZSlrVp+%h>c%*JH,*<\"TXbd.f`fS'*&199`P@t7/m5e=9%.W,64hGO8f@`iW&TN[f:.DYlKU["
    "'*5ZDiW&iUa8ZGG7fXe7r;XJ37K5@J'EI=rEW@]lZMs4j*WWMGb5YTE$NQRp%ffH,j8V[M8H20[df1m!)usjUVZ<^rdf91DoDbE^"
    "Z2a_$1'#T!?iY]WTE$bJ/HFl3-NEc=E;ri9'*+I$W;dJ1li,rEYlCBs`W;)!hZ,e=IfJC,mf*Fj,QOD8h#Gt*:]L@mhZ*BNW;lnu"
    "ZMtmE@K:HKbPuS^[f9/(]`7X(8,p.\"#QRd'Z2`PXs8O)>LB#?pg&JGZ49-l3_uI%B\\c4)YV>tE4L&_#L8H36$*<0@Gj8Zdl0`VO\\"
    "$in6Gf)H*Xa8a*Y7K=e9L]I#G])N<A%f\\Kg7KBRj`;cS4gA[<:AcSt5GlTf(7/om[ec11\"g]-gDT)[OFkPs?;mJj!^[f8;e%fdII"
    ",QLO<.0/i:o`)f.P5eP_G5m0oZN'+f&HG#qD?(dZ:]J61a8SI,RK&WR#QQ[]D#aP8Sc?5\"rVq!?]`@I\"Q2lI81B6\\?K`@,62uqG-"
    "QN4c#ci.PW2#rX9E<$IK0E:hI$NS0G^&Nui;Z@d=df0@Kq#>=5fDePF)?9m?d/Os_4TLWE)$#g!B)`\\JNrP1?_Z+0H;ueiWY5k<s"
    "\\c-LHhYq!bM>nn&&HM;\"R/`TS'`a*j])Pb2+9=q2QiN3IoD_2Y:]JlC&HEgONrL[2DZB;.&HEdNVZ=@0<rZY0_uH\\8NW3&Z%0(AK"
    "lMhIs?2npEkl1Y`R/c:J!<CdP%KPJf0ECSAB`P78QiH^XZN%c@)uuQ1GQ.[DNrK7_*rfdOqZ!_u6NB=Nf)O.t\\c2j6X8c`3,QLdD"
    "T)\\uoRfAKLiW#DJ2#rO64odG?ir7d7m/Od!E<%irZ2QEWZN$j&8-&8]jSsZ/lMpJUkl5T$\\,Z!u$ioo!/-)7@YQ4:pgAb[_bPqYE"
    "d/PKnnGd8'li0-KNrTjo@fORMC&a+lW;h\\R:]MmDLB#ErWW.DHh>b\"daT28=qZ-<h:B+i),QC[BcMsL9O8rnn#lj]\"q#?TY;ZKMl"
    "^A\\rLQiGtCa8c/=aT%8#])TeM0`Ze)i;WiYnGaO0aT\"U-3WRh48,ufl])N!8U]3mbP5kFZ+oo1S<<.[P-NDWr!WQX0HN*R:i;YV6"
    "kPh1T1]Y`!^AjN#kQ#Q$[K&Ag$32(HmJm4d8c[TF0*'T'-ih6d/HG)9_>kVW63%Do0EAN\\SGttWdf4.an,J1D/c[=#-ig@Lk5T/q"
    "1B=BRg&H6qD#^a?jSrck+TN;Y^&KnhqYtmBm/W1Iir?FdL]?T<p]\"+k<<12AjT\"uS>Q>H<q#AP;QiP,*f`0+oYlE8RAH2#rq#AD7"
    "494[HIK28+&c`:>*<;6&FTCb,:B7*gbl<(j1'%\"I;ZHRnK)^6!^]0MuDuYmuo_pBAdf4OkE;rT3o`$QEd/Rq_l2\\BpXT2Z-K`G-S"
    "$NP#CWW2/].KEoX=TB3;X8g-<>QFX#3WEsr8,sS/o)AakM?!AN5lX=R^&\\-356\"FYCB2`]PQ*'3FoYkK\\,]Y12?;&&\\Go%u9)s;="
    "ErQdR#ld!fo)ED(TDo9!@/edYkl7X^`rEpVRK.O33<,KK?if-ao)Q/uCB4/1P5hK\\?3!b$&ceI&T`AL$IfIIfh#E'.;u^S3kPt8U"
    "!W^aMiW#tY,leSY:B7Ep4oie,B)a%TgA_3SFT>MD>5nd,-31@Oci7DRmf,0F\\,U7E/HF<#ci9pDl2R+Mh#F/L>6\"^)g]&r-7f`Dc"
    "U]2_BGQ9T$i;\\N3EWDm8j8Zakq#C!ddJkTp0`V^a$NSNQ'*&jLQN)a?k5Y)R3rl5ZrVs5(T)XoP*!!tX!<BJ,a8[:_/-,PHYQ2iG"
    "<W@^OHiS]sk5W$n1B@@Rdf3#Ah#H41GlRL;`;d7FLB!tI1B?tF[f=SO*rmbj/H8HFZiD'G8H@-<JH0!V<<0#uNrKIe_#K)gN;uoX"
    "o)Gfk-NGLo>Q;D:hZ1Ro:B:1iSc8clrVs_6E<,Y2_Z)(d8,l6_/H@4\"j8dd3?2m7k)?@hXaT&jPkl9*3`W#r>MuW>I7fTCe49(?@"
    "O8m)rGl[\",?2sj'C]Kn'mJ^5g[K,Li9)pUG?N<t)X8pKEr;R6,D#j)*/-)4?a8]<B?2kE8@fPQi.KL7aiW$aoW;lks!WYXh*ru3<"
    "'*'K_ao4L)+TTU`=9)5!HiNU84oi+m`rC&Ze,Q9Fo`+=YU]5fCAcI8\\huDF1f)OM)3WS4?s8N0$2ZPl=.f^\"Y.faen$33Ts/H?Xg"
    "oD^WIAH+4]pAaFX:&o_Cd/TL5C&bU@\"9@fg[K-(%WrS@`WW*k:rVnt[@fZH,:]Rm(dJdJQ,65U\\J,n^2'`S:9>l`IUjo;@]+TVE?"
    "%KKf8eGi5BHiM^t`rH&<&HK6=p]/nF&-0?B'EI+l\"98f06ic*DoD_G`8cV!SmJlVS3<)8Ed/V\\s0*&li^&PqKH2l:ln,M#>quF&&"
    "o)Nh2F8lgPU]1f(I/qXo@fW#\"3rVeQ7KDcSh>fM8`r>H,.KJK.kl6)3\"TZ[F*<7Jfl2U&Jjo6D&h#HmDkl2P#irGPJ3<4.#!<CdP"
    "JcEC_63':N'`]Q\\3WU)u,QQHrW;]9e)Z\\dq.KDO1g&JP]&c_\"ndf5F01BE[=[/aD0])TSGs8QO-,QPg`[/Z`u7fV$=<WE7&EW@!X"
    "7/mDj2upDe`rCMf])Upng&M*P=T@1V(')/MV>gc#6iba:f`)rl_Z):i)?<M48cZU*Sc<.!0ECG>A,j7B-NDNo=oTcJ_Z-V8*rt@$"
    "C&dJuRK\"T6/c`?]X8q;\\3rm1uj8\\QIDuVft5lbX!/-#kTmJ\\d><rgSH9)oP(a8T$<aT'Qc'EBBXPQ14SmJde!FoS]GO8l3Z\"p\"N\""
    "9`Y\"hrVm*&:&l+1VZ/:L<rff2n,MGJ\"on`*cMn%Jd/Vf!`;W\"%'*!F\\'*+j.`rGW0QN+o'ir:\\5\"T[6U<rdXJVuJjZs8R-?L]HiB"
    "IfSC,G5_XFgAf\"h;?-h\"qYgWu*WV]0df1]rci;i&m/Og\"6ic-Err4eT0*&ff-326hS,^5&?NA7Kg]&]&AcK+:j8Zakp&@J]:B:+g"
    "(B;b]b5Og0U&QYDIfJ(#U]8R<9)iT)%KQM/c2^cB0`^54jo5kl`;^SQ2#mXWs8NE+mf1H0*WYC'#6<0O!!\"tYhZ#/-!!'Y2)?B:,"
    "l2TW?-NHL6qu7B2f)G^Mi;`9Gf`1RC1B9!,)ZUiXrr;rsn,Kirh>dHR(]aO7q>^0go`*,7'`dn+ec5IF;?.R7df8M12?4p$dJrM3"
    "8cT8\"^&JlK$NSiZ^&RBtnGi%Y?3'9j%KOTM$NLk@r;Rl>$NMLR2?;&&p\\tX%nc/=_gAg@9%0-G0iW&cS6NA>2+TUs1!W_3Z'EICt"
    "_Z()Gh#G7k$31hAqZ$Knjo61u&HE(:)?B^8-NO&Dq#BRXj8[O,m/I[u&HL\\f9`Q47k5RLCWrEG,)$&^s('%#.q>UTul2N@9'*'!P"
    "63-!E.f^1^gA`](gAg=8(]Z8jh>dBPhuENP!W_WfmJe7.#QX;mmJm+a6NA,,s8N9'p&>0q+ooX_(BEn'p]'@T&HELF3rnID\"TT29"
    "g]-pGp&>m0!!\"hU\"9A)oec.r9%KOlU$ip2))$&Ilf`+#5i;Xhu1]RRW&-1Ga)$%DNp]'ser;RE1l2N\"/li6PU!<Dur$NLV9kl:S\\"
    "pAZ'3h>[HTjT\"*:lMpMVp]'U[%fkVhiVt&$mf1c92#oQ8-3+8N'EI+lnGaC,dJjRS)ZU3Frr;Bc_Z0*)j8])Xli6&Gj8U\\2kPm18"
    "hu<cY!WWZ0\"p\">ro)BC(qYq?3p]'jb,lmQ:m/Q_X%0-e:g&Kt0%KOEH*WRqq`r?YOeGo=D#6=Q!s8N?)g].<Rec-Zjrr3l:jT\"cM"
    "#QXMsr;R*(n,ELj&HFHa%fd\"<$NLk@kl:#Lp&>[*!!\">G.KBVPoD^oQ-NGq&p\\t3ncMn7PoDdnOk5Pbgo`$QEec-Qgp]'CUs8NK-"
    "p\\t3n%flA()$'I3*<>m7/H?1Zq#BOW\"ooYD)ZWD/nc(BF0E;pir;R!%#QP8570\"#%(B=mE1'$22#64i+(BCfAp&E;:-ib@i'EHqg"
    "\"p!HY%ff]3:&ilG.KE3C?2l>R`W,N.M#_`\"9*\"S`*!#O/XoJV)ci/\\!XoJS)0`S]abl9a)H2p#,1B<@4N;l$@o`+L^63#=3^&WK["
    "o)JUe]DrHB1&tea0E>)QIK,!#W;h8G=ob5rXT7G^<rY;^GQ=-2\\c4Pf/H?C`huE`V9)p\"563!>P?3\"(,,QA\\_a8a'VN<\"_69`TVA"
    "%fj<Cg]7!G\\Ge,\\:]MC6W;[5,T`908FT@C$YlDcCKE(KBK`?Z(8cN3!d/`\\:\\c2g5X8qMbC]Jh_+TQTaW;lGf\"9;=\"S,cIf('1E7"
    "XT-]I/-$al;?'8h&--nSgAgjG1&uV#')tr2B)j%RpAWqK[/[`:GQ<?r:]Th]2un.%h#Pb\"FoIL&8-&2[`W\"-_`W()]ScGJb_#N*e"
    "N;q0';Z@j=e,D9+i;be;ci4+JdK%br)usmWs8O2AG5i?XVuKHk9)tslV>rUUcMp!+56*kII/a]W:B5V>p\\t[&U&Q,5WrLoTO8r\\g"
    "TDqI_df5d9=9.@]AcRqm\"ouL>!rua/AcJJ(;udp=C]CU=jo8]gEW?1Ag]';6?iP6Ko`(3V?iNRq:B2@7f)H$V^AtV?YlAS@'`\\dF"
    "56/Crf`/J^$NQUq%0=TN.0)j;O8uom4T?f0rVnGL!s#>#e,NnXU&WR@mf5QOSc9H*h#E!+FoVLC5ld_\\*rqH'jT#8ZoDYom('*k("
    "*<-?H('&X\\MZ=.cb5^u1!rir7'ED/5&-)J*JcHJbm/JR9VZ7&(`;`F0=TC>[/H@[.jo<3u$37[<_#OfBr;YpY\"p$R]F8t5!5lbd&"
    "rVs,%jo;pm2ug;ca8f0=0`OE=[/[3,49,lmNW?9_*rpQceGlfQg]!T?^&R!i3WFI--NJl$$3:,+c2Vqc)?4CNli1MqJ,\\m9V#W%H"
    "^AecFaoEI_hZ*HP2ZPf;=o`=;ci:HS<WLkS]`@Bu\"9AH#5liG8<W=!<>l]$J#6;R>p&Crjk5T?\"e,V$!DZ<E2h#H[>>l]oc-NGOp"
    "b5VtPW;j@,kl6YB:B3'K\\c;-uj8\\9AoD_A^;?1D1MZ4aukl4!Lo`#6u!W_up$NRj>9*!?=c2T^&+TV087fX)\"%06>,?iX+*I/o]9"
    "V#]`Z_Z(e[+o`5VlMi[@pA_o-ao=C%1&sN=l2Y#f*<0OLdJq\\q>6*=V?iZ;hb5^5r0E2I]jT!R+k5R^IV>lYX:]Lh&_#GY[)ZVhs"
    "FT:k19E:.R^]/rdfDkUFpA`,3$NSiZoD^`L8c[3<#QX`#j8[7%2?4m#[/c]s_#V^Z^AmX$h#79R.0)4*%040CL]@,KJH/mSqZ)KQ"
    "m/B`[QiC7iT`E@<aoFj1ao<pmFoDUG_#L//%f^GIXoHKCA,mGH0)m@#('&UZYQ)ZC;?0eu^&NT^4oZ;u6NF7g=9.:Z^&M+59`UCX"
    "/HGDA%KPnsQiB#Fm/U5g\\Gud5'`SC<W;SOQq#CBo=TF?ZqYr&GnG`ptG6\"E<lMlY?IfK9E)?<Y8$ik8Ie,Se7q#@Z\"4oj:9m/Ki]"
    ";udX5XT&\\/.KC=dqZ\"S8r;YdVk5Vmi'EGN?%fdRL)ZX1DaT$klm/Qq^(BAIU1'\"3OT`80q^Al:SF8mckU&XidMZ9@L\\,Y:a:]N$H"
    "q#B4NU&Rshbl;hd9E7Wa#lob]<rW1#q#>12oDc9\"P5jkJZ2`tdp]&nGZN!o)^];^\\oDb]fMuPU670$Hj%02\"[M#cK68-\">CMuPg<"
    "4TJdf.0+VmoDa.;U&]*3?i]0cc2U-1B`;QBK`?`+qu>RR+oe_Fm/Hn^&HK?@3rl/XM#T1/hZ&f?2?<FM-NSVqj8N-\\WrKO.Q2l[?"
    "^]3m)GlPndL&]6oXT)f2Z2c<RG6$1n6N9IS3<1f7\"oqd*V#Y',5l_2jN;a7d(]Z2g,lm60)?\?0*N<-$ZN;ta7hZ\"l$?N+O9K`?>u"
    ";#`ra<W@IH,QI`B>l^/i>QC#gh#A]$:]Kb\\o`#!md/Pm%li4Em63*/K63,O8%fk>`B)iD@P5anLKE03q4o`A!aT%b1OT9M(FT+E&"
    "B)coPm/Q8KQ2^=R+97Z,#QXi'('0U!+TP==oD^ECjStbM,QJ#KB`M99hZ+c!UAkW$5ldk`jo.^LAcN8?$imI1F9#MF3rdY.('$l)"
    "56%GY])Q:>-ie\\rA,s^N4TKL%L]A\"dF8hI)=odFZOT#Rf_Z/-dAH;K*$ifes*WL`lcMt6N9`B#3!s/#o[f8&^li=p&)$!5.rVq6F"
    "W;i+]'`_S@)?>Ejn,SRMP5j,4;ZI7,9`HsM*WTCEb5]6V>QAmH#QML;_>md>+TKC[qZ!bu;ZJlZ_>o5g49,`g`rH8B1&b;T5la+L"
    "^](A9_>i$cAcS\\.^]400!WR?DPQ*]D.0\"Pmr;][qec-us5li;4o`+pj!!$1&OT/ehr;T\"^AcMl4+9B:X&-1hk?N:rDD#Ypa=9(G`"
    "p&E/6o`'+8E<!uY*ru*9i;Y2*&HIpmL&`\\'G6!R$nc,HcE<%0^nc,?`irAKI]Dnf0\"98r4.0+r\"_#H4jIK,]7,QP\"I=9#r5VZ06g"
    "r;XV5ZN0+eQiKk]FTAfKs8R<CBE(a-!!#ms_uLPQK)_GBm/NXVec/kSdf8b8huCUo2?9TSU]-GVM?(<h=o\\0po)D/Y6i\\/+;ZN*_"
    "3WOa2W;pf8PlElG,6/2R5l]X?YlA;81&uLuEW83%B)h2sRK&iX=9%+V/HFr6[Jp^:U&`^C;uh:G2?7Lmec0RfnGbrXAcQECC&e87"
    "e,Oao=o^;XCB$Esf)J8@df8q=%03g:2uf<GIK7\"[3rdb1ci691IfMA,[K+,C8cY4Xc2_nbM>q5gI/ra9<<%RNb5YQD@K9s>FT5tQ"
    ";#fk]WW.YO1B1&K(B?Apbl8^adJs:J1]Vq(,61=9NrN\\jNW2EI-NGe\"BE7i-$NPAM*<>U/MZ6'Eg&EH#cN!S;bl8(Oa8^_jPQ6\"/"
    "O8o4Zo)J(VQ2nDp.0/B-p&CZa#lq+-[f<K0pAY<sYlF+ks8ObQ+TOD#!WXnR<r]?&dJlB03<06`k5S-U%KPnr<<+3C%KJNi$39Vr"
    "mJg/ciW!TlA,o[2\\H&?'K`><WoD^9?hu>,*^].aC%03L0\\GpOKo)F=AZ2hW=H2elbaoA1:EWFho8-$C(#676ng&IiIM>t*c:B8E7"
    "NW8AG]`2+7C]G:Pi;Y>-W;d8+^]-\\$U]1Mu5laIV\"9@WbP5o=t*rogOrr6\"!o)Et7q#<GVM#a^ZQN3BP('*e%RfG8FX8`k6'`_A:"
    "%KM@cjo8?]LAjC:M?(6fOoPI]i;^+_X8i5$UB%_%aT#BB%fg/?9`KqK&chh/PQ/H!`;a-D;ud4)[Jt4GPlEQ?#lr6LN;jLj=TE(7"
    ")#tWVRfHCfp&?cI&-,f41]UYXbPsU'K)f9ZD#il$r;SVRNW:j8_>btbhZ(7h5QJOus8R$;#lmBoVZ<@hFoMaJdJl*))ZWP32ZP`9"
    "cMn\"IR/c^V)$':..0'>J`W)h9g],k)5QF=TkPo>t2ZF6e+982:kPr<s]`/NC!!(RLo`+1Udf3bV[f6R41'!gDPQ-gH63+=k!s'qQ"
    "@K?9)[Jpa;0)mR)#QSN<#QWobL]<kD-NI*GT`F$NQ2`Q=d/Vl#2?81+ErZgQh#D^#=o\\<t\"998=%00$$cMtTYkPlk/#lmKr]`2UD"
    "E;q6b/-+9$#llCR[Jpd<!s%ij3<2\\PYQ$*Qh>a_[5l^rc_#Ki'1]Z;11]^n_NWB(Y.0')B=9&0t$352K,lk:O<r\\6\\!<?C*])\\f0"
    "DuVBhh#A&g7f\\kUli?JRo)EG(BE.]*.f_.$n,H_pc2Vb`aT\"m5q>VB6i;[]p@fItZL&fHt0`X*2@fHf9rr8tt&HFone,O4ali3IT"
    "CB.cB\\,WQ1%fddR7fcfo])WNFg\\qKZO8f@`)ZYcr:B7j')ZL$Bli0uc5lg<Pn,IS3D#`5h^Ag%j&HKfMa8`dOZ2`2NN;r)@=o\\s2"
    "'EHecO8nMF\"99MD])NNG,QK1l%fjKH-33i?R/cIOmf0!\\hZ(^tk5Y/T\\H$sU>6)\\Cf`1UDJH0ooZN':k_>ce$^&R9q9)fn3QN/B5"
    "$398hVuNIj6NDoB>lZSZD#bj^[K\"JN!<=JIJcJIEWW2bnFT7F&!!(+?-3.NU7fY4C/c`K_Q2aJWi;YS5pAaU]UAti*1B:;PRK\"9-"
    "Q2dlaa8_G)q#AJ9%fcY2Mu_'$S,\\oV3rXp76iS/,PlEH<?2r[Z])V[-BE69V3<8^OpAZE<nGfWk?3%tE\\c@uqAcEtT0E=69JH2tU"
    "Y5_5s?N5WXZN&;Of)L'sJH1l5QiMpAFT+6\"!<?7&#6=c'q#CQuErbt7$ifbsU]6PXSc<I)(]X^>&-2Y.GlZ\\#l2OW\\X8TU/2ualu"
    "A,g$=B)gH^%0.:H6NG4-*ru6=X8deP]`5;;:]LLqMuPR5ci;MpPQ3*39`Vd)'**ad3<3mqHN1)H9`WiGG5l=X\"TVF#/HA?B7fRu<"
    "JGofSn,KTk?N2>Ph>dubp&?]GVuW^p%KO-@D?-I4%ffE)/HDaM!<CsVP5tO\\B)iVFJH,uV>Q567=9(&U.0.]oc2X(0NrR&t8cTA$"
    "d/P!aaoB?[_Z9Z80E;pi-3,LpKE1$2:]H+J_>ac@\\,NW4]`5SD(B=^@'E;SB>5l&3qu;BM)?5-b(',3Oo`$KC\"9C^e#64o-M#`D5"
    "!!!0%L&Y6T(]]^!U];eC(BF.-j8_4@_uC8Jr;TCi*rs(Uo`(?[S,^;(IK81&[/WGmk5X9;^Ar$KQ2onD!rsAAYQ,(2(B9?ncMp32"
    "ec)*>k5W*p^Ag\\'c2M8Rh#8Q!#lpLqW;]itqu?]sq#;K;[fC(A!<<o9L]GTu4ocN$hu@-cFo\\$4PlMX$JcM5<`rJ[2EW7osC]Jqb"
    "*<<YM_#LnDQN+AmDZEB/\\c3EF^]2jaBE5gI'EHS]o)F(:KE/%PL];i'@K6`8OT4;>jo8B^'`]<U&HC5Z#lf8O&-+oo<r^kQZiD'G"
    "g&DBZB`Rl,/HFr5>Q@+k)?=INZi;HSQ2m<Q2?<(CBE3J\\:&s#JY5]sO.KF,^o)I\\Kqu6p%_>gM7?2uk_EW6[PhuA''=o]iK4THH%"
    "3rhDCScF]K62rP:70)rZeGa(\\%KOiU)$!;0$3,n_qYhN9\"TT)5a8Q&=huFMmhZ#80FT>5<ir9VkAH6NH)ZZl;Yl>:8O8u'V>QEd`"
    "li1,f[f@rZ`W,6'$ijr@!<DKd]Dk8!PlGq,;?0JlnGa:)_uILOB`Lg,SH&`l491<>K)g5t?N1602uk*%bl/gehZ$^Yq>]XY%0)Cg"
    "o_r1t(B@&,Xo<DApAdhdc2SdaRK.d:b5^u28-%$;-NJr%YQ#17Mu](BHiOi\\C]J)I\\,\\SjaT(i2#6:(jo`+:X$NSWT,67cD3<16&"
    "E<#\\4dJqJknGhkS$im%%qYt4.BE8)4$imp>.0'JN#65,4k5R[Hdf9=IDZFGN[K\"_TiW\"!\"HN;=jpAXshhZ!i]'*.7rK`F.62?59."
    "J,ceRH2gV>qu9e!HN;[t_uJ9eQiGS8+TN>Z;ue-C,QO/11]T92YlE\\^9)pC?MZ3_X/-+l5Z2_$-1'#,ir;V`UP5qlf/c`Zd3WSdO"
    "g]'#0l2OHXli0TXE<&-%YQ(a)df3,D\\,T#\"NrK@b\"TT,7%KOfSZiEAl#6=2lLB\"@Tg]%6R7fZZlNrY%:c2Zu,.f^UjirA-?)$!D3"
    "$ih(Db5YuPV#Ti^#lo#GU&XEX.0.TlfDikj491B@!rtObT)c\\,70'Um!WW?'+97K'pA]%2qu9LnQiKDPZN%$+Y5_c-e,KONQN%g&"
    "$31A4rVucpQN.NrrVpa8S,^,#V>gu);#iuaBE2rM#QX;m;ul7a_>is',QKq,0E;jgOoM`e^&K_c;#kS9L]:iamJeI4e,L-_$33a!"
    "$39/eMZ<>K^Af&NI/j]V_>e`[[Jt1G?i\\s^n,MSN2?5N53WL&ur;Z`qdf8Y52?4Qo,lk4MXT7kj%KHb7M#Ys(0E;1Tqu</d:]P50"
    ".f_4&ErZ4@AcMf1FT3'U2ZQq[:&h*jq>LEqJH-5]PlG\\&*rt3ug&FA=\\c5\\0%fl(u'`T<V&HFHaI/qgt!<@QKMZ6u_/HE'V\\,Wc6"
    "/-%p8bPsU'aT\"d2ZN&MU#6<W\\'`e%/P5ls1TDtSaAH'+=^&LJ#*<9gSP5q?W0E>,RV#WCRJc?2[$ip/(BE4\"lf`%WFrr20^I/m4H"
    "H2g;5&-*^N)uqquf)KF`iVtA-.K9eV,lfIr0`^P>l2Po,RK$.b6i[r&li5rD8H9t8%fdUM_Z)ClP5c*o!<CRJmJl\\UXT/k3C]EPs"
    "=8q^hb5YWF63(d$WW7bQ5laX[Er[Ne=o\\'m>la3jI/of<Sc>qo/-$^k8H?@%ec2EE1]ZkA_Z(MS,le/M@/pl>ZMtsGo)JIa9)r)p"
    "\"ooYD_>cCn#QWlaf`)E]jo7CB>Q=j+VuNgtO8n):GQ5GXOoP(Rf)L^/qu=D1k5WO&mf*XpnGcJg&cbB$'`\\@:l2U/NlMo*.;?/0H"
    "#QWc^:&o#-=o^Yb:&kM!OoTY)63+7i8,j\"us8O>ELB+@S@/kBM)?:*EBE3qj8H<0!B)pK^%05bp$ihs]'`\\:8RK*WooDc2t?iS7J"
    "RJq[8HN3:1k5U>=&-+]js8VinWW/7`KDu8Yr;UF1iVs5b;uc=dc2OaC4TH/rmf0?f4odD<<re3[0E;1ToDglN)Z]R24T?Z,lMkZ#"
    "7KC7(8,n5Ba8]0?rr:+@>6%:rn,Tos^&JQB2?5l?1B=-Ki;bA.70&\\S;ZGq[Q2Y\\$>Q;kGmJgAip]'se$igD1gAdH<2ug/_$iln\""
    "c2Tm+m/G$)E;tXl-iiZ7,65X]aT'ro;?6Ik\\,[EH!WQ7%\\,XDH56)8q$ip5*ec-$X;?3NmUAr(0WW4[P@/h#CnG`ptVuLN4VuOF0"
    "7fOb7mf/LN%fdCG8H8kn,QQa%`;eQkgA_Z`9*!$5D?*!&b5\\aI9*\"\\cV>sKoM#bj$2urCH.fU4`&caun'EH;U])U7[.0(XoGlWQu"
    "'`TK[_Z(MSScJfiGlU_BbPr.S:&qm*dJre;mJiOR6iZfYj8Y)=K)[S+aT'QcM>jFQ&HHDB,60CsB)itQ+TO>!b5^E\"e,N>HAcRSd"
    "2uqJ-irA$=1B9*/nc3t9DZGarW;lSkGlRX?4oj(3.0.6b\\,W?+0*\"E@eGuZMCB&8RRf@C.i;b;+aoG6<Z2`2NKE/:Wo)EY.Z2^9n"
    "./st]*rr>AHiGi$)Z\\pu0`B2p8cWr4+TT:VScJfj'*&19RK&!@&HHeNLB,a&\"ouC:pAZ*5D?(%EjT'3!L]FLUI/has#6,>:3<87B"
    "qu<PnbQ$;saoC],C&f4Q@K.VR\\c;7#3WR(t2ZP0)m/Q/HD?/i!r;YXR'*'K^PlDd))?:6IlMjrddJrG1KDuA\\k5WF#-31+H1&q^_"
    "&-*(<ci4m`&cach8H?=%1B9lDVZ68gBE7N$V#VY=1B>f%*WYa1>Q6th'*(l0m/QAN_#M1M%KIXP;?0YqF8no6WW1ZOAH3YKK)f0W"
    "r;St]>QE@T.fdZj)uqPjT`6qN+93qmQN-+I_>h\"EB)_?#492hi)ZUBJ;ZIj=*WYX.s8V$W!W\\2[I/or@D#eJQh>\\l(C&i&Mli9o`"
    "V#V//`W,?*FT49\"&c`:>*!!qWK)a3uD#duEM#`P88,kjTO8gd3?2tuFec:R-`;^2F;ZPPO;ZO<,HN,f%WrGEd\"9;p3`W,c6\"9@B["
    "bl%eI-ig=J/HFB$CB,(L1B7IV!!!u<+TPC?KE1H@5QI>RgA`f,T`>B!/-0A`i;b;,[/]q$q#<qd@K6c9huB>K`rAC+G5pY'-igLO"
    "d/S1fa8[+Z)?\?$%\\,YRipAY0o@K.SQ8-%TJZN/AP'*,38'*(`,4TP'RaSu;AB`BU`C&coec2TKuBE6H[9)oY+*<>='NW:.$pA\\q/"
    "%fj->d/T1-XT2,s-id3G,lmQ:;#nf>*WQ*<*WS_2+96$SBE'@[j8RF*8-\"/>qu9[s!rri3/cZXd:]MjC\"T\\)mB)b^.<<*I-D?.o\\"
    "_#N9k2uo*Abl=R@fDjM'iVj_q9)f\\-X8a^ND?.WT;uf>ejSoA`IK2&%nc/Fb0`\\3Q[/Z!``W-\\Q8-\"2?>QF$gMZEVRC&dr-1]TN9"
    "<<+9E,6'P$n,<gt2#rL5h>];3li/F7#67R\"JcP!6nG`ptP5c$m-NGOo\"T\\/oh#EoED#fOqdf5L2pAa.PoDL';D#X_?b5WL_D#j2-"
    "@/r:fn,G?IdJuW7-ie&`!s$RF])TPGbQ.J=:]Ol&A,m&=560R?TDp)8rVn;H<<*+$_>h.I`W,f7jo=<>%03($4TO[FY5a@Y]`4f-"
    "p&ED=+o`_d)?@2F@fY'Z-iiH1^An'04910;0*\"*7%ff6&[/Y@NmJl&Cp&E>;\"99PEci9d@5QDGt\\c2X0\"ofnL<rhRd%0/?f2#r@1"
    "$31508H>Ueg&DukRfNKg;ZIU6AcE#8n,D)Ah>a#F\"TT5:0*!^,FT6Rb`rE:C:&s>SL]:HV0ED\"M0`]#h#QPP=LAr4ng])j*9)qH^"
    "2#qOpVuP?KoD_toci<>2/c\\9>gA_EYoDg!6iW%p;\"TK&6561*N0`VU^70&&A*WQiRIfSU1'`^,l@0!D/8H=JF/,q+!l2DP#ci8[u"
    "i;_p=/HAZKTDqF]Sc?\\/0)u4WIfE4E0)uC\\g],\\$/-,,<HN+BRci9@4Q2k=nqu8PS\\Gt%Y!!\"nWX8h\\h;?/r^a8_Y/1B@LV)$%#C"
    "h#8o+:B1b&<rg_LFTA]HnGa(#AcN/<2umapK`H/n7f]\"YC&a1mbl:]C%06;*dJlZ8:&sDUc2Z`%`rDY1DucX4b5W@['*'K^AH8\"q"
    "(]^K6U&S<s56+@Wg&LRAhu>2,$ip2)`W,E,I/c2,C]>.MC]EDo\\cBnQp]#+1PQ)[(C]OJ7,QL%/p\\u!/,QL\".*WS2#2#n0e\\,SDf"
    "J,^YlFT>qN+okL@bl9'kPQ51mDZK5*'*\"I$6iX@iQN7!aaT\"4\"0`\\3Rq>^'d6NA/-QN-RV^]-:op\\t9p)?B=-6i[l#OoGsmIfKBH"
    "i;V=-4TDM_[K-4)nc*q8YQ&M@p&LK[D#^L7qu8>MqYs%cq>Xn(+okjIj8[m6(&oQ[Gl[.-Nr[6$KE\"7<'`fT[2?6DN[/RZ:$ifSn"
    "A,tHclMlbB\"9>.r4T>]fFo^4qe,SP0)?1u_%fe$Y(]^W:PQ4/QmJde!<WBr9a8XNe8cL4=_uRgW])V'q[f;Nk`W12^q>P\"+#65/4"
    "V>iCQ)ZWe:0`\\``dJp`V1B652,QMT[bPrR_560gFK`=aHY5a@YWW<%uU]40kYQ#::f)MiO#ls/g0`XE<h#G@npA_Q#m/Jg@]DjD^"
    "ci7JTs8UXL#QV\",)upiVrVu!Z`rCViXoID\\5lg*KDud]RT)Y\\fe,QcSRf=<,%04lWP5h]baT!UfLB(NY#QUt+RfBVmp]$'Mrr5+]"
    "'`^8pF8p4[o)CEDL]G^#IfCSlp\\ulHh#HX=$37%*-NLLQ6ib^9g&DT`_#HFqV#Ll(.fdBb9)p:<*WQiR-icR6WW-$!^]4?6f`7`H"
    "-NKk?iW#)@Pl@W]NW5mV?iTQo[/SDOVuK]rE<(gp)ZU-C0E8ukbl?,l*WZ-<VZCi=!<5Xk&cht26i_]:])N`M\"ooeH$NU)(BE)HA"
    "0`\\``Fo_C<H2fDq*<6fS*<7JeDZI?J=TBKArVtOM0)u@[QiFSpcMs73XT;Z-6ic3Ge,T4B^AEQ_AcIPd[f8Ag\"om`bKDu/VZ2cNW"
    "'*'BZ('''hoDeUc\"9<*80*!I%HN+QWli3RV+ojk.kl2P$0E;pif)O%q[/WAkg&I*4LB$fDpA`tK\\,Qp<\\c;=%lMmpbqu7oA(]aO7"
    "fDk.9g&IcGbPs?u?iY3I<rdsSQ2bCq(');Q\\Gls;%0.7GKE&gg*rmMcC&mf(\"9@H]:B*<Squ8)F3WN1\\[K'J2=8sQHlMjHUGlUY@"
    "oD]F'kPnlh('+%-f)IK*1]Y>k*<;<'PlEWAq#<JWg],b&=9&@%0E<6q/HG,:*!#U1M>r,+_>c_\"\\cDX.7KDoWNW69`A,^6CZN!c%"
    "h>\\5jec+\"sT)UYJAH8b1(BD)I2ug,_*rnM*#lla]RfRF-0`N[()upWOP5n/SQN'8Or;Ud;#QX&fGlL)1D#h-H@fU?Ff`#%S#66X^"
    "'*&@>JH._2;ZO'$q>]sa6ibj=K`<.ofDebL\"T],7H2nf_RK\"Q4/H'&X\\Gm'>bl/si[/QTq-idcX8-\"5@+TT7V-3,:k^]3Qu0E<9s"
    "^]/-Nbl:B;+op*l-NJ)caT&sRSGrrso)IkP)?A^q-NL4Ih#@Z\\k5Phic2T'i$NN!`JcEdjqYuf[%0/Ehrr3!!])Rcijo<'p3<2,@"
    "^]494_>b/K8H@NF)?:r]*<7nr^&PP@&HEOG8cU.;pA_l,4oYK^nG`dp2?6/GV>sQqS,WQjg]'231B:b^T)[\"6S,Z[m$NLe=/HG&8"
    "4TLTD7f`Gd[/Ug?\"9<lN$312/_#LnD>6%Fuci<e?2ujKiT`9WDWrH<(H2tARj8TAbU&PAuj8YPI)ZUoZn,FI0\"TNoMH2fu,3WSXK"
    "jStqR)#mqCdf1m!!!)lqKE4pMCB#1Pf`+8;HN7(HIfH_RRK$%_9E;6pX8h_i9E9qLPQ8T#PlIT\\)?>6e#69PZ#ls5iK`FjIYl>F<"
    "=o\\^+@K/%\\`W(;ccN(BRoD]L)VuPu\\*r^Zh,QKItaT\"p6YPrPAMZ6'E?i]!^0E?e+g&L\"1\\Go2$:&t:nnc'O._#Ns)0`[dE?i\\p\\"
    "%fip8df8Y5&-0*;>6(`(-30J6MuP=.2?:etrr;9`i;ZjYF8lFET)W'qbPq_G2#oW:H2lh&LB'U?M#bKoAcFRes8PUi,ll[!li.4j"
    "'*'Zc)$&at*!#R02#nNp\\,RlWkl+iebl?]&[f8Gi^&TJ[U]8C78cK8\"i;]2Ek5V^dQN(.h0`Vmd(]_DP2ZR7ch>b_!O8iVgci59k"
    "h>]P:[/LF5[/Ys^^&Q^aEr\\c3DZ=t]X8oC'OoPRaOT/;\\-NMEknGesW'*,!2nGb!=]Dhp4#ll=Q!s%'TV>o6K\\Gh*[ao=!oA,e7`"
    "#m(/.OT-p5)#q/Gkl5T$d/P3gL&Y0R0`\\*LAH16\\=TDS(,63Ar5Q<kH)ur,%^&RL\"2?*4I,63c(M>tp%GlTi)8H1CD0`e``ec>IE"
    "JH(f56iaq#;?'Sp&-22!o)CHFP5bjh`;_Ol2?:5dSH$A(rVtpXK`=aF(]Yc\\Y5dnfAH4%WY5asj^An'0,ll-gd/Vu&m/Q8K+TPgJ"
    "0E@=:bl<(kkl9oIVZ5cX9`U(OKE'9tc2X(/I/aBN_#O0/dJpr\\/HEB^'EAmJ;u\\HM1]\\EnPlMR\"m/LJnoD^BB?iYi[^&U_'!<?R/"
    "&cX!Squ;fX#ln]>WrG]l<rhplP5nG[Q2Y1kA,ie5:]MgB\\,Y\"Y2#sEO;u^D.3<3ssg&LXCp\\s=Ua8\\@(DZD3d]Dl=?ir>#<N;p*]"
    "T`6&59)i],C]MTWj8V(<:&g\"LJcV,9fDj\"n(BAd]^AiKZg]*K<Y5hT&ec4n65Q3#1$33Bj!WWZ0C]A;Qc2e^[[fFbTWW!,%)#pB2"
    "9)rZ+aT\"'s#64`(E;l:*56-66dJnasB)W);nGbWOCB.N;XT)f2;ZO'%62urEY5eJ#r;JGN\\,aSLqZ$*bIK.IjdK*\\SiVn9*o`'[G"
    "@/m#&q#>%.k5S]d\\GpdQ:&b1m/-&cP5l_JsVZ0]s)?=UR4TOC>?iNXr_#Gtd/-,&9DZB)'0*0N$G5uab$NPJQHN+oaec;iQJcH2Z"
    "9)rH$Y5]^Hg]+qes8SDb493>\"qYq$*&-1>^(&pu.dJr)'8-%]Mf`-@\"-ie/b[/W)cSH%^N3W\\LFR/[g\"a8[dmPlN?83<1K.%fi@("
    "g]%NZB`O1n]DmN`p&?]F1B=!F2#q[sf)P\"7IK62DgAe&NT`9]G3<5cQ:B9ARWrFgS3<0BdK)ZA_P5k4Tn,MnW2ulbT*WVE(HN.UX"
    "\"9>+pec42\"'`cAVs8OtW)?:$C3rmh2<<)LgO8p:$(BECn-3.ub%0,nuJcJmPqu3AjCB0Lsb5fN]h#<*09`WfF]Di*8Q2bOt-34\\Y"
    ";ukML0E2XbZN,4ME<+bnCB*u,3WQ8^,llWuWW0g7&HE[K2ZF]qm/Qk\\.0)j;UB%\\$)$'^:^AfGY,QNl)K`I;9<WE:'!<BD)Jc9Qf"
    "[f8>f*rqK(o);qp7KA)@F8o&9$NT5erVuTkgAc6o=TGf.*r^Kc>QCr,e,[\\lc2Z,j56#[)JcHek)ZVu#3<8\";?2u2N^&Q%Nmf\"m?"
    "QiDU9$is`9WW0m9]DdB`g&L78L&_tgW<&Lh(]Yo_?iVJQ>QELXci84ip&?WEIfE1DDubLj'`cPZmf34aJ,igSkl2_)lMfZ?;uac7"
    "/-,DEHi6,-a8]iQUB%\"fq>ViCG5jE\"2?:#_7KE)\\.fcpUir9MhGlXcB.K?^R)Z[kWI/p,DV#LDpnc(QKec3VgRK2(A:]Lq*'ECK\""
    "jo;snOT5+U<WN*u.fe?(df8q=6i]\"C>6!je=oWC>1BC5Nnc(oUaoMA>XT,p4%fiO-^A_\"1;ZQjtn,M;F)Z]^7UAt&hr;TCjJ,oBE"
    ",67T?%01SPI/fc<C]M<O7KC(#GQ<j*2#ub<>QF'hr;T\"^RfL_5c2VV\\(BEUsdf9(AK`CQA8H:4?X8`%s('$JtWW;MfD#a;1.KJ'\""
    ",lj,.6NH3I`W,r;fDe5<&-)\\13riOdd/Re[&cf3:m/L)dmJe7.;#lLS[K\"AKSc9`2OT4#6\"TWiJi;_^7!<=,?D#iVrDZKJ1-ib@i"
    "D#YRW^B!g(g&FYE/HGVGk5Y2UBE.f-ir:k9\"p\"Z&bl9Bt%fe]l2?68J\"T[H[5l`83>6'<U@fS:b+9;08$NTbs/c`9Y6i\\))b5Xa,"
    "7K=;+YQ#sMmf-/b7fXS18cR$89)moNnG[)$q#B[[%KHt=0EAri&cghh_uI[TNW88CScILEZi=5/;ue0CSH-(tqYq'+])U\"S_#FQ<"
    "VZ1T8('*:mQN.9jpA\\%kO8iMb7f^m9J,dRh\"TL[ccMr=m,6)Z_FTArMm/Uf!:B3ocN;m,^_#IdBD?'#'NW3,]PQ4bbZN!,hqYr8M"
    "\\Gr0$/c]Ja*WSM,P5l!lXoH]H+TEJ_;#gt)mJh>/kQ$J>OT<c.6N9:NVZ<[r!WXDFbl>$L-ibOno)B[00`Yecc2Y-MOoVWaQ2`'-"
    ".0)1)UAuqIB`MQA0E@16#lsu)rVot\"NW?Wj7f_WMX8j(;(&q>8!WZ:%(BDYY-NF,HD#bOT\\,Vrt<<!+%I/dLPJ,eF+5l_l*.KGY3"
    ",669od/UNRkPnoi\\c3$;b5^2qGQ>&LEW=nq$NSENb5ZD[BE/eJ%0-q>XoJ7t>l]HUK)jI%!<=>E_#WQr.KBbT_Z)Rq6NB=N*rsml"
    "e,J/&4ob0SK`;qj#QW0M56076o`*qN+ojS%^&UCuZN0t(nGrFcErTVLoDe[dlMi%.Y5clK4TIeK4oa+5huDC0_#GGUQN.Wu&HHeN"
    "('*CoeGm#Xh>cC4S,X0%+9;$5:]Hd]!WbdkjoEd.ao<.WqYsXtUB\"g)YlF=p+TP49li4TsMuQcU-NG\"aS,iKeiW%F-iVs,_k5SZd"
    ":B1q+6id5dmf+@.s8No90*&rjgA`l-1&j*2NWAPJiW&fTkPmI@3<68_VuTHj>5uM?HN8p'Rf<?fY5\\S(4TKm1g&F)4(BL`>oD_;["
    "3<1'\"nc/Fb?N>f[a8ZAE`;_Fi])O\\hH2ef`n,MML`W*+@(BDtcl2SR!OT0Y-QiG>1l2MFt9E<E=('%J:C]LpD_>j*+*!#@*QiR!_"
    "E;q$\\[Jp=/*<0=E%068)i;\\B.e,MK1$NLY:/HEB]?3%D6l2OKXbQ+aF`;a'Anc'j7b5Zben,T6`bQ%SAi;\\*'[/LC4qu3DkE<&-%"
    "VZ3t&F9$+Wec/;C[f:\"@I/f0*EW@?bDu\\AfOoOhKci9O8:B2@7hZ(au:B(n+_#Ko)&-:2Yq#L<lU]B*I8H11?VZ.;0p&FIZUAqk+"
    "4ofF\"5QK@6U&WsJ3WKoq!WWH*[K%lZ6NB(GfDkUFHiM4f;?*$`qZ&&FOoOMB8-$p7jo9c/MuTaT;#_%,[K+5FAH8M*D#gg@>l]ud"
    "+TO\"mci3hA,QFG:%KZA)*<9OK9`HXCScC/=`W%(]!!(4A,lkpa*ru0;nc\":BE<,J,CB29PZiFh?2uo0Bh#@EU:&b@sli6GS.f^@c"
    "WrLEF7K;cTL&X+32#tYr)up*AcMuZ!fDf+V>5kr1_uKuAP5c'nRfD=GC&m)ikPnlgmf+=.LAsL=;#g%bg]%KYF9#qRli6VW'EIV%"
    "fDcK`<<0Z29E=GZ`W'!>ec.T0T`BfH.fh4%ao>'7lMipG_#J`]\\GpjTD>sV:>l[_%;?.j?:B+5mU&XKZ9`PS%=9.smnGf-](B7A7"
    "B`Z'M#QV11%fkSgF8nW.AH7hl:]ETYmJi1GP5kR^=T;_.-32WtrVe/E1]Q52&c]6;df91D:B=i'&H<CCGlU>7R/ju$b5db+49<G#"
    "?iPfZi;YY7XoND@.0-dU+TNSa%KJ!Ym/R\"`56-B:OoHa.('(*/g&H<s-igCL0**X*VZ7#'_uM+_q#B=Q@fYThC&Y=9g]-mGh>Y@n"
    "f)McNg]/]&DZ8\\r%0%s\\0*&T_o)LED+T]mh2#ooB=9.C^B`NkeblM&I)ZVAg.K=8bmf.h<JcM;?E<*KJ]`5\\F]`2jKgA`T#KE-;t"
    "C]MES0E>8V,6&keTDs0:<<7%>&cflM3WX4\"H2ig'M#ZrCH2jfB@/oKlrVo+_dJq&`s88)\\WW1BFO9*,r('&=SC&_$/M?)H2IK4Kk"
    "62sd\\)#t-G<WPA`ZiADPC&mf'^](_CbQ#ie!Wi)rli(&f>5n^*D#h`Y^&JuNc2Yrd)ZZH/DZJhtS,SKK1]UDQK)V/;fDgF&^]0&g"
    "MZFCi*!)T0U];hERfF3(H2j-/&HEUG>6(W%ao@h0OoJ5WZ2sLq70!etbQ&(N^Al%LQiGh?GQ7X@)usgTW;t3CMZ9m\\1]Z,-o`$KC"
    "fD`qnQ2d?Smf,lYUB#34-ibk\"6i_`:h#GIq1B*:5'`aX%[/W#aaoEahT`9`FgAj;8blEt-$NU;/=8tPdbl9*l%KWa4HiV@i\"9;X*"
    "f)LU,,6,=VpA]^E`W$>ISc;sp@K;/_ir=<(aT))8*<9[Nf)M!8d/SCkhZ([s/c^k3ec2lRLB\"md.KCRk*!#p::]PJ9P5iZ)(]_JR"
    "R/l[TpAjX]8-\"hQN;llW>lYN<hZ*WVI/d.G,623Rc2XaCjo8$T)ZUfV2upu!Y5a.Sc2Zr*f`7-7NW5gTR/g1c?3)b[E<*oW[fA_p"
    "<WCkSSH\"BF2ueU3pA`S@,62]`BE*8W'`fNWV#YW<M#^TWrr:IKa8W%;+TNG]9E8f-jo=uQ(BDPTYlGO=0E;R^!!)BbQiIQra8YT/"
    "1'%.Np\\t^'r;R''bl7qK*rsF_k5Y,S*rts5\"T[rioD]^/0ECJ>-iahZ`;^YS&cfWFn,MSN3<8RK,6/DX$iohtcMn^](B?o)p]&hE"
    "*rm8\\(BDn`q#C0i56*nJqZ#@Nm/PQ7p\\ucErr3'#p&FX`#QXJr0`^eEg]%KYjSp%sb5hG>0EM1Q!W[`MDu`Z6PlSJsHiGDlFoVaJ"
    "/-(_0a8b9$-NM6firI$tiVs)^!rrf21]WR9]DifMD?$g>DueDf<W>Yk'EARB+oq'2D#g^<+om/n^].13F9):>3rflni;\\K2l2UJW"
    "^AiT]+oqWBf)OV,^&^\"ilMp;PUB'TZd/]1,5lb!dj8Y2?nGjX2'*12q9E/f.4oj47`rAU1\"osnf<ri:#'*-ni:&cmINr[9$\\c3BE"
    "2ZEaWT)\\omXoH`Jjo6\\.fDk4;0E?1o2#tVp'**^d;?4Q5,ll^\"\\Gt(YC]FG8o)B*uZ2aV!J,Yf70E24Vmf2POhu<o]\\H&K+3rk-<"
    "49,<ZQ2mBR6NNbYnGYHK,QRZ?,lgaA/HE`g$3@sB?i[,*4od\\FYQ2iGnGas<$ie?K.KHdR#64#h^],hbf)JYKTDq[ee,T%>(&qkF"
    "6i^<h;uaE.D?&\\t[fC4D$ijT6F9&3<8cN6!DZ>Xq^&Ktjli6APec<5[V#T`ZCB,seS,hjS)$&@j6NF+c0*(;:q>c*IGQ/BXKE.VD"
    "$38*Hl2DY&IfSR10`^bDC]>OWX8c0\"L&h,MM?*2H`W,`51B;Lr[f;Tm6iadt.0-ONBE6ujh>d*I2ZU/`nGd>*Oo>pm\\H(Icao:`."
    "j8T_lR/aYqN;rAHNW3;aI/q=g/HAHEk5Phi'*&[G&HF-W;#n6/49,B^&-2V-)ZVu#(&u>S7f]=b#llXZrr4_R#QT8Q3<3FdIfS:("
    "\"ouC;DZCFN0E<'mX8a[M=TDt4P5tX_nGi.]f`*c-_Z,)c,QR`Ao)I/<!<<f6%0/Zo+oaA!YlFS\"nc(WM?NACO/c`]eg]*<7!rt^h"
    "&cgbfB)q5sV#[Rr<<21]!s!9?F8t.t/cb)749%5>*WQNI8cTq51B<\"+(')td6icTR.fb5&D#fClir9Ad+TPjLUB!7R)?=:JeGg`m"
    "L]7qd'`\\=9I/a9Kq#;'/p]\"Y%D#d--(B>i`l2Mn+8cTP*V?\"m@aT(K(HiF]Y*<<,>jSpD(3<5QKLB\"RZ('$`&qZ#%EmJk]9pA]\"1"
    "a8]->M#V&e-NIEP:&qX#-NH7/1]YMqO8mE'QiFi#8cS_gOT<Q(rVru!=o]9;HiWm?qu6`uIK/I0m/ZYU^&LG\"4TAF^6NH0Ho)CQH"
    "hZ\"i#+9?cgnGiFdir@%!m/QeZ2?:\\q%01\\RiVnr=B)kU+OoQm1)?1l\\q>Z?Q2ZU;eE<\"ep=oK<>d/UHP])QdN'`cJY]`1%n8cZ4!"
    "fDoI_9E;?t$39Dm0`[dENW;cR]E&!31B5`$K)iaf#68Q?BE1F#KE*n1mJd1eV>nF43WS[L\\GmHIh>`Z<*WT%:^&JB=2urUNqZ)'E"
    "q#>gDEW6[PJH/:CXT'@B6N?-Hj8VmTaT(,t_uC)E6N@Yt:]OPr_uK?.ec-`l<WL,=jT\"uSrVnnY&ccPD-NG:i)?A:ep&?08ao;nP"
    "jSpD(NW1j9X8fd2jo=`JfDiPa495$R<<*C,/c\\]J<</Qh!W`,tNrU^16ibF1kPt2SJc?Gb!<DinbPs?uh>bn&_#G#Ikl3sLpA^uh"
    "^]4!,8c[QE?iWt'pA[M\\*WS\"s$32=Oq>[#c#66FXeGg]ma8aEa,66s-9*\"Van,F=,Du[rZ-NF;M>QC&ih>bn&*<>'ujSrZgQiFl$"
    "#QSiE&cg)S,67H;%fd.@k5SQa3rnaL&-2\"q&-:2YDu^RPi;X>ghZ(au!s&?#?i]ZqiW!6apAZN@7f_$<])NrS)#tEPZMt=5'`e(0"
    "<rfr6XT('VM#U3M:&r<6j8V:C#6;45B`Bde9*!9<ci7\\YH2pJ9Y5X:X`rDG+5QFIX/cZC^560F;\"9?+7PlSDrciBC3fDc6ZV>q,,"
    "BE0pj`r@+\\#67p.>6(8pF9!]hXT'@CoD^cM\\,U4CL]?H8f`1.78-$j5AcMo56ia%_K`<=u!<>=`%fcJ,!<>Rh&-.IchZ*-H`W*mW"
    "\\c8f3!<=JIA,l6$c2SIW!WXGFW;mn<#lktGT)XKDJcP6>klB$/?2kQ<KE++7g&PR^q#=OtbQ$f*!!!T2@/uDi0`\\Q[qZ\"M6A,e\"Y"
    "@K.DL<r`R-GlR43IfNmVRK'_q6id8e*rlNG!rn\\g@fW/%3rjC'a8l2=mJfo]rr9V0])V$pg]+JX0`Wm,s8OSK)Z]1'>lZka!s!lO"
    "mJlSRIfEILA,t0\\HN-A5N;j@fmf,KOhZ&lAg]-L;!WXtU*ru-:q#:^%)?B^8#6<EVo)B$s,61L>FTCq2NrUd4h>]&,.feo8SGsr:"
    "gA_]a9`W!/m/J^=a8]BDPQ,+lTE)D\"LB$Z@QiC:i-30nBOoIlNCB.-0BE6ifp]&55WrE>)^]/NYfDeeMoDb`h,6(16)?\?0)'*.%l"
    "%0.RP'EBW`3WMDF7/t^8JcMkOr;ZKjec5=B)Z\\1`#QP>7p&>L%m/J+,2ZFNm^]-P!,lgI9-NDZs_#HY\"7K?0_\\GoP/AcM`.;#dTr"
    "lMk;nErbM*m/Pc=1]ZM7.fc7C,ljP:]Dkb/L]H]>3ro<\\QN**Ig],.j+9:[+-33]<\"otV&\"9?4:Zi>OT$NXK4B)q,p=ocnKQ2nf&"
    "WrL!:1&qmdb5W@[YlO:nrVpd9?i[/+(&qD:G5kbHAH?*:Sc=BCGQ/EX;#ls_L]FOW*WY'snGe4C>lS+/OoVB[QiP,*bl?K!quH`r"
    "mf4m>-3#Rs^]/]^1')\\#iW.L.hZ(%bWW2>bQ2fS;X8gcNPlR?Sk5V7Xao=3ub5[t2h#QX<56?H;FoO8u[K!H2\"TC\"R2?*dZ6iV]:"
    "a8c8AJ,oNJ_uC#Ckl/3nli06OU]9QXWrN(u;ZLG1>lZkcG5s5qEr_4#>QG34q#Fb%@fZ9'%fk_l>li:OIfV/&]Dq[+8c\\VcMuQ`U"
    "bPsX(df.Sm563VA=TEaJ_u=]V#6C+jI0!IO^&bqH)ungr$j$A-p]&_Aq>[u)[/^1*7/p'`VZ6o$gA^+3ci:o_CB)W['``sf!!(^P"
    "-3-\"*9E<B>[fDKi%KPGe2ZF<fYQ$EZdf7&](]QDo-NJl$T)bVcSc@dN!s%3Zo`$*7(BE+f3WSjR/-*Tf491fLFT?F^1B/a'AH1oo"
    "AcS(r@/qMP0`VdcCB,CTp&Crik5]>uq#=.iD#^=3]`3$P3WL]2&cbo3l2UMXmf0$^k5Tc.`;j3EcMoQu:B6a]%fd%=^]2RZp&D)m"
    "AcNYJ3WT$WhZ$+H/-'>_q#<,MgAoY$V#SpDh>`30UB$)MdK&#$ec5\"9PlH\"/f)K^idf4@gMu^Ego)GZh-ij8G(BB0h[Jr5df)E5["
    "`;c;,HN<\"(=TF'R.K>P1:&rW?HN6J6#QQd`IfSL.n,FO2h>csD$NQk\"$38WVaoLZ*.KENLGQ80Qi;WHMd/\\Oop&Gp0'ECi-?3&XX"
    "4TBO'8,sY1dJjXUf`!N(A,]L/#lsZ![f8Dh(')td:]M+/VZ=I2BE-Q_<W@sVC&fgdmJh\\9VZ;ANC]C@5nGmh77KASMgAgC;NW>sV"
    "joM+S@/sI1+om)mLB'pH8,ulpL&X47+TRW(\\c2U.PQ3E<bl4(2nc,Zi.0\"Pm,lmB5n,QksYQ237)ZM&_1B:b^QN-:N2$!FO'*-Ya"
    "jo6n4qYp^!^AfM[rr;]l$32RVs8P^l\"p\"W%hZ)d=,66-k$ii]r&c`pPoD^0<1]S^\"#QPJ;df8##%feKfoDdA@i;XJkrr;forr4JK"
    "4odhJhu<fZnc'C*'EB0Sf)GpS*rmA_,66U#\"TUL^^],5Qb5b?=N<$uuo`-fKa8]$;'`j6m)utiql2EL=3WLi6WrNb4m/Kr_@/f?h"
    "S,h4CbPu5Un,S\"><W>hqDu_<eE;p+Ad/Os``rOurpA[/RZN'e$49%SG;?.\"&,6<JtPQ7HXNW@T.#QQFUiW#>F)$%DO3<4C+\"oj/S"
    "8H?'rVuR)'g&OD=@fY]l#lotbMZKRQ)ZZZ5O8i#WMuWt\\kPnZaWrKU/2una6s8Qj6?N?r',61(3<rtMaCAgEuK)dq4s8KG,[Ji#`"
    "JcJgO6ND-,huAZ9M#dGQJcIt7g]&,j#676p6NA;2%fkA`&HFQd+TKggDu`B.8,uEbG6\"oJZ2^m)qZ#p^PlLa`LB*bBhu?=L_>dU:"
    ":&nT\"3<8=DXoQ-7Dulg8-33oBRK$\"^5lg?SFTAuP5QC0OHiU&D0`[:7@K7/Dg]%W]9`Ugch#B>6aT/gM?3#f]<rh=]<WM[j2?8m>"
    "?2t'-Gl[\",Sc9<&=TS*n*rt'q`r?/A7K;EJnc-9%$ilq#B`N#N!WX_N-3+GS\"TZ::9`Xba\\GuL,q#Kpa5lg!H_Z/g!\"TU4V<WD=`"
    "+94t563'%GdJk]sm/JmBm/QMR#lnoE/c`ii:&sb__>bh^p&>[*.f^:a(]Xa?I/q7d/HG;?L]7JW]E%-p5l_Pu#lsPr!rrH(#QW6O"
    ";uk5D!W]8#'EA17%KQG-)urP1'EB?XE<+PhXoIM_(]_n^'`cndjSrln2ZN\"@XoC<[2ZSg:MZ5@1%fe3^r;Ri=<WM=`oDa4=j8ZCa"
    "c2ZW\"_uLhY&HHMElMoB6li6_Z,67]B:]T_ZiW&3C;#h[<=o]'5SH)Xi(]Zf$h>]G7E<+)[<r^#9QN%Wt9E9hJ;ZGMO:B8W=@fYQi"
    "ScAQdT`?bH7KAGJ8-.$9;#e'*R/bq@3rXa263,d?8-$s8nc*J+JH,*;SGm^3&c_;!&HT9=N<!bpFoYPCT)TN*9*!ZFdf=IinG^?*"
    "PQ)*m;ua6*('3Cp!s#4th>\\Yu:B=f%h#Q(+K)b?@/-2IECB,d`&c`%8)#gH5.0/*&^&YtLPQ70QD#SJU?3&7M'E:Q&aoSmMNW6$Y"
    "?N@&*PQBY@;ufPj(B;\\\\eH#(;W;m)$Q2m?RE<*6C>6&aFaT(2u/cX)q,li,go)C]MC]No'!WX_N)uqGga8\\1#A,s:B_#R41IK-SQ"
    "0*#G\\ci<80ir<Wk^&Y#0!rrc1q>V!+7KBIh560mH?N)MV'`d@q/-&9B/-&'<h>\\u*2?5B0nc+aOWrQ#t?3$]!WrMMe-ifG2rr4nW"
    ",ll<l_>hd[HN,Jq3<0Kg*<6cRC]Eu*mJjHkfDiD]ZN%`?4TIJBli6&G#65/4@fQi8mJd^t\"9@?Z$321K(]a7/q>VT<[/[H3C&m`&"
    ")$&k\"@0#WnK)am3\"TSf.[JpX8%02\"\\2un=,IK68G`W,c6`W,o:[/W/e%0/s\"rr3-%=od+QJcNUd(BE=lmf,3G;#cXW/cSKE_>p5."
    ";?.pA]Dk\"onGiIc,leqc&HDk3T)\\9Zl2Ltgq#:?plMmpc6i]s^K)gK&VZ?#^U&^8S+TN#Qg&IH>5QE#/*<7eo/-%7%p]!DWY5c69"
    "BE,7:#6=&h/c`ok(BB3j;ueiW.KCFgOT4GB=TJL%$NLh?rVtRN/-'Vhq>W>Q3rlek=TBKC-3+JS@fSUi1]WmC4oh5TMZ91G;ZIs@"
    "2ulbU\\,R!>[fEl:-NL+Fkl2(l=oV\"mWrHf6\"T\\#k<<,kr)Z[)@T`71T2?4`t\\c8f4D#cZuWrR_NGQ@.1L]974KE)\\dmf/mYqYml%"
    "*<7Vj.fW?GI/n6eC&lufIK7dp\"p+;p_#KMqblHl+>li7O*rsF`:&iT@RK3Bg`;bYo,6/8TkPm::'*(W)P5m]F@K;u\"7K?6c#ltkC"
    "OT.lO8H?7\"2ZFEiOT4JChuCat3<'fqnc1<CUB$>SRK-q\"3re=AK`H;q.fgal,6/,Pr;b.CZi@6/U]842>QDnG/c]kjFT3lm_Z\"9M"
    "+92BA`;ar[_Z0T7=TF*Sb5YWF56+(O/HG/<XT-lOdf3eWeH#:BaT28=&-0BCdJl3,@0&^qNrOV.i;\\'&$36q&8H8D`%fkMfPQ4JZ"
    "mJi%C-NFt`)Zb3a@K.eW#lk52NW<_m)urA,iW\"Q1%KK-%ec5[M=o]9;cMt<O>l\\jE!!$4'qZ\",+O8iPe%KJ6a\"p\"5oIfKlWKE+UE"
    "ao@7uK`<=u>QEIWoD]*s[JrDjg&H$kVZ2PRFT;gN.KK8D!rrK)*<>R.li0!G/HA!8AcN/<OT3u5`r@:a\"TSc-:]]#E%KJ!ZS,fMf"
    "e,\\5&XT&V-<W@gQn,Lr;('+.0kl9?9H2m[>(BBNs2?6eYoDfR*_uEs@%06D-(][2/N<!2``Vr@,;#jGnU&ZP@L&eU]63%u+-33?2"
    ")ZNe;W;kNM9)t%Q\\,U.A^AgP#n,Fd97/s:eq#T\"FJ,`4CSGt>E9E?+6)$,-cmJsct/ca5t!WZ!qT)]9\"/H?RdKE1TC&-)D(kPl%o"
    "@K8t#klF]_]`7I#jSn`MZ2gNsl2S$hp]#I<WrI2@^&B&Q2#s0IS,`lr%0*L1eGe5&>5pS_!Wa);rVqTOL]G*g@fY-]p&/b-,lf4k"
    "#QRKtTE'WFbQ);Umf4=-4TVP`q>dDmmf.k<VuWmuAcR8Ys8UpThu<`WMZ<5H?3\"=5j8YbPdK&D/_>aiBW;rLhfDaD%/HCV-56.5R"
    "B`P^E0`Zh,IfJj88H)-\\RK)CK/cj`,C&iY]OT/Vc]`?@Y2ZS(&QiA3/blAaaA,e:aM>ts&p&8M%$3*!cRf=*$%KS`nD#f1fXT+7Z"
    "9*!]G7K?ru`rB9CQ2f_?S,\\-@;ZPDK<<12B[/_<L2#g&G,QKY$huMI2=o\\*nbPqbHq>S/063)0.,ldrFD#\\b\\_uJcs)ugBKl2Z>6"
    "AH;W-*!\"prT)S-VB`HBXN;ufTh#Fe^hZ)R7E<!WOa8b6#\"p\"2nGlX<5m/R[t'*&[G\"TRBZ49)#Sq#?`]!s#D&#69V\\$ig\\8,QL%/"
    "^Algbo)Hl52udaq+oiM]V>gVt5Q>Ht(BE.gb5Y?>rVodq`W)5''``(NE<%0_bPt?<@0#ZoTDn6XAcGF(!!\"VOK`HH!g&EN%#QX;m"
    "JcY<>lMk/j+oqK=:&t1kbl9U$l2T<6XT*\\JB`Iu1ao?bgV#W7NHN:h[(')DT6i[f!/,q:'j8Q[k;#j,ePQ*fHmf/(CB`LI\"NW3De"
    "If=6ccMu)f6NDf>mJi@L'*+<uhZ*u`B)dtm'*4R%3rjU-D?*l@rVpO2pAj[^nH&Le?iPi\\[f3W4\\GpIG!!$+\"5lg?Q*<:*YHiVXq"
    "0*\"*7gAkU\\df2i;HN+0LJH34[h>b@lec5(<\"TSo1@K=4DFo]&PAH*2@Q2cL;rr9t;f`2B[9E5J%Du`f9iVt_7?2fBTB`9jhfD`Vd"
    "\"979Y+935YgA`#jnc/4\\huE'Cs8N'!\"TYJ#q#:s,Z2YgE#6<KXj8TJerr30&oD^HDrr4#>!<<f6#lkV=%00K1mJk6,&ch4s%05Pj"
    "p&EnKqYpj%gA_-Q'EJ.4qu>CMnc/Oe,60_(jo=`J-33oB8,sV0%04fU3<03_q#C6k!s#b/)ZW_8HN<\")X8h/Y])YS+\"TQUEX8p!6"
    "X8qtoRK.d:&HK<?-3#b#IK4Ql[f1=IM>qi%/HE-X>Q=a'0`[O=ci:TWL&cf*,QLaCDudTP/-'Pf&cg2W@K?f8EWGq8-ic+)JcFp4"
    "IfIFf(BC31!<@->2Z@+bg](mdEWFtr'*)MAn,Fs>.fcdQV>r:M2um@e>lP65B)j4XHiFWW:B9tbEr[in>Q?tg\\Gu4%PQ@Q[BE/#4"
    "A,r;'63&82_uTE/&--,=PQ)^)[fCLL;?1n@%fptV`W,l9o`3G?$i`!_`;`1)o`%nj/cZI`,ljP:49*P)r;ZNkir1/&?2q20(B=sG"
    "AH)f4B)l0:MuW>Ig&IQBp]#UAIK4NkirH@bIK8[5!<D?`L&co-HN7j^A,j^Omf1N2R/ec<'EI_('ECo/XT._g4TPK]#Q`<QB)p'R"
    "aoCH%huL^q)#to^2um(]nc),Zmf+C0#QKV[$j#8c_uFEN_>\\'HP5Ymj*rsObZ2_lFOT=A?,l^.049&Odr;U^9,62KYW;n1CCB+tH"
    "e,P4(6NBXWT)c1tU&X3RLB'44'*+-o;?3Hk$38o^JH(Q.>6#cG=oe3p.f_m98c\\ehJcM\\J6N=@l0E=WCh>cF5O8s>%6iS/+N<&VN"
    "df5d::B>\\?G5tPAq>][Y!s\"eidf8S4N;m&]/c`K_li9KS,QGLXAH7SemJd:g^AeN@(')JVB`ZQ[5QNA75QIV\\)?9d=j8PtWrV]t$"
    "qZ#4J,QE8pqYpQsQi7p(\\,R?H56+aaSc;:]<W@sVTE*7:4ohV_T)eiiO9!N)AcEMG)?@/EZ2c6PblFpHiVu%@QN30IMuR&^Fo[-p"
    "B`L9r,67B9WW*>+b5WXaB)i\\JN;uHJp&>U'NW8PK'E;\\FNW2TMq>UQt1]HM:<rgqRC]>.M6NBUV&cWUHVZ2)F3s!+rlMkJr%0>Ge"
    "Z2h-0B)m,TEWA?*:]Ra\"rVogsd/RJRYlE5Q!rqlkN<%*#l2\\d&NrSbOR/lXT560UAQN*WX('(9556#O#,67]B0`[@95laUZ6i[o$"
    "qYur`,lh<Q&HRgi+oj\\)f`)`fk5_R_%02XmErQgS)$+LP;?0u&>l\\dCr;U(&;ZJ!AD?&o$JH(c3`r8:)!<?:'4TO7:NrSVKVuI,)"
    "[f=tXU]Buc-iZa<o`'RELB'^B@K6N2560pJiW.7';#l^Z\"oth,^Au.O70$Hj;ZOZ7I/r=-$N@.,+9:s3[K#Rmo)D)Y63+Fok5Q(p"
    "ErQsV>l`+K(B=I9S,[.%;uiEf(]XmCq>ZWXF9!9\\f)KFaaoApO9E-==7K?Hhm/M\\;i;]>IE<((\\)$#s'j8VCFf`,.UJ,^bn])TDA"
    "Yl=q/PQ9)24obceT`=uj#Q\\fBG5o;VDuaJN?3#ucfDdT+H2t#H9`GJ$MuO\"^\\c+ShN;nt>nGfEe;ZOf;WW;AbYQ/_E6iUHm*ruEC"
    "f`+PD<<-h8_>hRUJH*CaCB#dao)PTej8[7$gAe;S!W^=ACB&SZ<<(#=O9.!6SGrWkqZ#+FEWB/@*<04C-iaq\\'`JsLOoPmjZN'b$"
    "%KH5(2?;/'JcFR+63,..Mu]gW%0>_m@/u2bjSp;$$NN<im/\\1,2urLK!WX\\MAH:Qe7fR<)'*1N%_>nKR>QE(KkPoc*56/4nci7SV"
    ")?JRmo`$*8nc(EGj8YbP^&P,4\"TXG[bl;ba+omf*Z2\\P=+98kM,loCnSc:PHVuQ8c6i\\b<K)_2<lN#T:nc\"gR;#obX@KBp;6NEMQ"
    "\\H!WNKE-l0\"TR$O*!$TNrr92%f)JMFY5d8Vi;Y8+ec/bNnGhPJ8,lrr+oa4r;udj::]N6Nc2ZMtir8uX4TJ\"RY5hAu[f=bUcN':3"
    "`rL8_VuN(_W;rFg6iX1dr;V!A!!*H-L&bcb^&Kqi&H=Wg:&ef*RK)dVD#d`>dJap]/cR-tp]%)io);&XFoV%4j8:A+;#tV99E:CY"
    "_#Wp&U]<OWOoQp2D?)]sT`>f.rr;6_XoGg.Y5\\Y)i;_4)dK\"FjhuNcV]Ds,UVuMt]+TK\"P5lmJT>Q>uK+TEkjM#Uc\\Gl[[?@K;_p"
    "mf/aU]E%3rWW-u<_Z-5.^&Q[`K)[\"p3<5?ED#`Pq[Jqo\\e,O^odf=@fh>`c@2ZRaq4ojjIU]2/2!!\"eU=9,]-FTAfL`rAj8CB/_^"
    "*<9[N!!%TN;ZOK1HiKoAj8YeR<<%.Bkl2J\"-317MS,R%##m%=1U&P`+_>ia\")ZU<I#6C.j492/W9)tpk.fhg7?N?;i)ZLcVYQ-ui"
    ">Q7t/?iH,diVf\\SDuanY'*'N`;?*m#kl:GYjo-+u?N>-IGQ8BWcMu)f;?2g[$ijc;D#d-,/HArSg]%cb@0\"IP%0(SQ1&jQ?rW&;c"
    "0*'u24TJdfY5lQA&caE_OoQ9t?3%qD-31:M7K:s=<<.UN6N<h^=9&m5HiJKn56$06h#S&cEr]nRn,TQjj8[a38c`r4!<C:CTDrs3"
    "o)[hMIK.@f56!;9TDp#5pAQiJ*WJV0@K<S22ZU&].0*<H<WN't(B5`^>5q+o(B-8oe,Q*@g&L79/-'5ZaoE4WD$\"MQS,_UNVuKEj"
    "49+FBN<%K.FoPbJ])a>]i;hF.*rjai7/tm=@/l&_q#JA5i;kt=/-&->rr<N/Zi;]Y9`QI=F8tb0dK$fVe,K1CU]:W\"T`;M$,6-Er"
    "&-4Wg[/Q9hRK#ALg&FJ@a8^elIK+Bio`#O($35DQ_#A3O3rlSdk5XrNIK*s[./n5dec)6AQN(_#K`<(n=o]-7I/T]<*!(6`(&qA8"
    "DZF2F]E)+6DZF#B:B/!,*<=7^8cV-WMuSb9,ll0g@fMPif`2?Z!Wf>$3<5ZNL&]s-;#e$)cMs41OT.lPM#Sh&b5cqh@K>Zm+oeJ?"
    "q#E_\\^]..2b5VnN^]+`C@K:<EHN7(Hc2Td'&-2(sFT9>[T`!ODaoCQ(QN,S:QN,tDOo?F&TDrF%]D_d1F8lsT\"9?XFoDZl3nGpB+"
    "[/[i>?N7Y<aT\"O+#69__K`;J]O9,7Y'`jp,=o_q1NW-*]U]AI7<WF?ED>l^!7f`&YIK9u[HiKW:'*(H%dfAG/'`^l,QiR!^bl@P>"
    "<rYVh)?5!_m/RCk@0#WoI/c8.@fF.C*WX=^LB\"LZ\\,VTjV>q/-WW:`P1B8$g')tN&-N?a=M?!,G`;a]T-N@<OPlB>8SGt\\OhuDp?"
    ";>pRr:&m-PI/b\\u^Au%K$NVOR0E@sMPlLga8cO&8S,Q4a5lllED#WStpA_l,qu-s(j8TPg[f6a9q>V-/`r@mrq>]7M,QIiF'EAmK"
    "('$)i\"98N(%068)$ih1GkPkM^f`0:tbPrsjcMn=R&HMh1e,RGf.KK5Cm/IUs#65YB$NLJ5h>\\c$\"ooPAkl2G!5lf^?bl?Ar$ihdX"
    "!!(gSs8NW1+TV-6$in$Aec.B)(B<.h_uDIl?3'En$NR=13<5`QSGtSL\"9<<?BE/_H'`TZ_5QF=R%K?q>.faDddJtEjNr_0>,QWf'"
    "JcNLbIfOWlB`Y@9?N;h]Sc<*t\"T`9:C&h'1m/Q/I+o`bd(BCE6df+t$!!$@*QN76i-iir?nGd_4rr=hTQN-XXao@Y,!s!6><rX6A"
    "8,nqU8,rViYQ'\"N`rD_3U]:8j>Q?Y^ZiC.,klBB9*<8t;VZ25KfDoLanGgZ2V#N1Mq#G74PlRQY\"TUdfA,fd6^];7NciCZW'*&7<"
    "%04KMUB'$KQiEc\\0`\\'N+osh,rr-g9@/k?K0`^#/Q2k1j8cV-W0`ON?1][FQmJjHkP5oS%D?!B2rVr_pf)PLE8cY=\\QN0\\ZV#M&."
    "UB%Ft('/7P\"9I?Yi;hm;=T3IDn,Boua8gA`,leV[R/`ZVnGcMgVuX[5F92@?RK#nZ)#ul#GlQS\"HiW^9,6!Q$j8V=Dm/PK5dfA;*"
    ".KQ7D*s'\"R!!!H/mK))CbQ.SASc9&t0*'2p`rD&!ZiLd?\?3#raMuM$%GlIdD\\Gq!ZU]?h__#_%FK)\\OGJcMYJ-idNQ%0/Eh70(\"\""
    "U]6nc('\"mF+okpL&-09AOT4,95l]I9@K28elMko([f>+^ec::%`rJC*oD`1u=T@plEr^1Z)?=\"BTDpkN2ur.A-ic(%,60(k8cRoO"
    "[f7WPg]5.j3r`IcXT(!SHiU\\VNrQur$ikbV!WX_M8,mH,E;p.CPlG:pQN(UuMZDW6'*.J$kl7pe[JeJPAc=pp\"T`rKaT)ABjSrNc"
    "P5q0R[/VQRHiQJ67f\\&>2#jHQq>R/i$if8fM#Z`>pAYEtirC5&jSsi3hu;C1;?4]9\\c6pR_>pV9JH*+ZeGiGJPQ$RA?3./,9E9M@"
    "@0!e;70$?fGlS3PJ,bN.PlD0mpAccF9E1jjkl9oJC&kO>:]D./$ij`9D?*]:<ra-=ErU1[ErX&WbPkTD$NOZ:!Wi?#U]6ASd/h_s"
    "'`_hFq#Ka\\aT&4>=9&0tkl?A9_Z-G3$NGPTY5b?tdJsXV\"9=A\\)Zbouf`,1Tnc+@Ea8`4?9`Q%2IfI[m\\c5,!k5OiLIfS^6)?8Im"
    "KE$2rU&`^C=8uk3C]Hp(-31CP*<<kS1]S?l8-#\"V^&Qpg#QV^@g])9njT#5Y&ch4sH2k_\\o)C!:A,r%uEWAE+PQ+nf`W+Ee'**+R"
    "=T>T)@fR#?AH2]0!WY.Y2?%\"aFT>/:#m&HSgAla(li4^!ZiCI7ZN'Or\\,[KL!!&qs'**:W%KM.^@/l>f<W<+#FoT2U#li`]JHF*r"
    "I/iR5W;m5)q#@PtC&f:SbPrde[Js/)Z2]OXnc\"mUL]EtGnc'(!8H:gRQN&uI'*.q1A,`;*1]NsE$32p^#lc@TWrOIHQ2Z45*<;]2"
    "nc'X3:B8E7b5d\"l#lpq(5loC4!<C^M&c\\$o`rB6CdJr_8-NJ/e`W'iVp&G-oqZ$Qpec2`NQN1ClMu\\2(NrK+ZOoR!2bPsp0JH)2>"
    "QN?COj8WlpX8e1Y_uQ5*])T&7%037)M#IGU7/s.b2ZQGM[f4DLa8Q5BJH$&YK`C`F^]1nEDZ<3++TMfI!s-4;S,aW2Fo[L%kPlJ%"
    "h>\\l&*ruTH<<\"WPC&gL!K`;&QYl>(2U&UheiVp^oDuf)$I/kAi#6F`%:&bV$L]G'f<WBZ1rVe#@[f;9e7K3bs.048bnc'^3!WZ*t"
    "q#RMqeGh'!=T5Z-gAbU^DZ<`;=oc89XT'(:^&H@Y4og385Q7baV#Oj&%0(PO8,t@E<<%CIXoGd.N;l-C*<9:C#llpaLB!&.C&ebE"
    "%fdaO6ijRmFoVgK_uX'BaoMbK5Q;u.%KB6)=T<[H]`27<8-*#sVZ>$BDZASn[K3]7]`:h-K`B<r\"TYD!jo=-:?iN%anc*5$`W&L0"
    "0)s#m,QLX@PlKG;Z2\\G:o)IqPGlKN!'EF^(o`!A?BE*Sa,61+3;ZP&Ao`*&5X8hA_7fZEd/HG2<<WB3%p].;nM#UTXCB+kFd/]sA"
    "bPsF\"nc-`24TR;<PlJ>p=9'EC\\GjeRec3bli;_p>!<?F*iW4]2.0$^Tj8Y8Bmf,NOY5oF>8H=MF6NI&bO8ksRp&LN]n,F1'&HR^f"
    "49\"RGdJj4H&H4]h('!t,k5Q\\0qu1\")h#A/jAcEkRU]?2No`'=>FT9)SQ2okD+o[K$1&p;6+T<bg5Q8.l=8r:'jo2[g(&ofbblC$0"
    "jT\"BB+TYOB3WU$!6i`eZmJe7-ir?[kirBqs`;^5FJH'-ZE;o;+E;rr;'*#ZEFoYSCDZC+C;ZGMOli5c?:&c[Bf`*r3EW?pV%f]Q0"
    "2ZS^7=TFN^g&;oi]`AZDW;eLO!WF_OY5eY*YlK(L#lh^@UAku0c2ZJsp]/84j8Z@`p]%r-\\c@Kbec4n6J,geo\\H05@Jc6_jiVm!["
    "7fYpWmerCMk5SWbGlKl+S,_sW\\c83#hZ+Aj:&_^'I/c,):B::mBE/D?M?!ST(BB0gFoR6sY5adfiW-anKE(<;3s!b/;#mBkeGspq"
    "o`=@W!<7uVf)P=Ae,clUDZ>\"^G6#,POT%`LT`<7:VZ>lYMZ;T68cU[J[JuBhZMkmG0E=oMir/uZ:&c:8qZ\"\\;ao>WH&cqk.56-05"
    "X8`Y/rW#%]/-\"H*qYiDQf)Q0Y!<DZi@K:TP&--&;;uW9f5lfU=DufD.$30Jo[/bXUhZ$%E2?I7d5Q;](QN*'HblG$K*<2c5>6/F;"
    "d/_/cgAM$P3rj*t)$!,*8-&ek!WWo7*rp?^DuTn>:&dccD#g%)huGA0+TKXa:B7X#;u])]#QR<nS,dF,joOQC0`Q7qiW!WldJo4."
    "XSmSJ^AhUCq>R2iV>i^Z;uV=K#l[!fIK1;e&cp,SHN3^=r;YmY1B<@63r^r83r_nSh#9tI-id$Bh#HC6,66*jrVeSP]DmfhFT>5<"
    "Wr?0%B`OP#g&Tk,cMuo(+oq!1rVh*AC&]O]9`?+6[f\"eWVuHr#2ujNi<rrj3m/Nm^^\\t,2:&a\\_?N72-PQ(=V5Q;o-hu2.+)$&%_"
    "Q2cU=bQ%59%fh1_2?>E3V>kH51&pA9c2Y!IK`M)Okl;\"g<<9W1[K&#\\#QKkcXT/D(rr95&bQ%M?ci<h@!<E)ukl8*k,QQ$f'`\\I="
    "#llma\"98Q))Z\\._qu6s&#lkY>kPkM^li6DQ'EI.m&c`aK6icfXdJr_95QD8oqu7uCn,M_R)#sg?%fd4B*<6uX(B>-L%fcS0('*\\#"
    "(B?W!.0*9HnGheRlMp/Lli.Y!@/s7,l2R4PZ2`h`490'q&-,W/ir;(?nc)en!rshOFTHdg6N@JopA`M>1]WF6B`J,4^Af>V:B9na"
    "%f]'\"f`)-Uec-3]:]L_#mf1i;0E@(3df:QlEW7Qi=o]'5'EH_aR/_g>f`)ihm/K]Y2ujHhjo<p39)mE@,QLaC*!!,@BE*Yb\\GmcR"
    "o`(ul9E=M\\K`G6ULB(QY('($-@/r%_2$!FO(]aU9'EC`*g&LL?e,QZOdJrk=AH3PIr;Qm\"df1s#X8h_i1&s34/HF?%=9*CB1&t8R"
    "Sc?A&0*'r1e,QfU4TNY)\\c7uqHN6&+s8Qj65lUlcb5W1VQiGh?r;I$')Z]a7YQ2'1IfQbRXoLH^?N<Or&-+Bb2ZWdU>l\\dCB`RAs"
    "r;S8I_>be]n,K<cKE))S7fQot?N;>OcMs%,7f_oUgAb1R('$l*0`\\]_Y5W\\Hj8\\EE9)ntmT`6hK.0-UPB)n_,6N@2g$in6GT)e3W"
    "V>jTs\\GqNf?N6YtNW4V1Y5_r2pAZfH9`Y4nCB7'/56,*m;ZIF1DZEo@4og06g&F&4IJt/cnGas;XoK%66N=n&%fiO-m/R[t,lg.0"
    "*rmek[/f[rAH91>V>u>NX8__im/KZW#64`(h#Da$WrR;B)Z[qYNrUL+HN,#dC]B1j%04uYaoBlji;Y2*\"9;g0m/I:j5l]11K`?Au"
    "+95^J_Z1k\\)ZXON9E;^)qu9auWrHT0B)lTEjT!:#/-+B'PQ1@V/HAEDC]G(J-iabX('&^^XoFsl$ioYoo)D\\h?3'Kp+TPIAhuC.b"
    "%fhIdDufD-NW97`\"omQ](B>KVFoQ@ZJH'Kd.fe9&-33Q80)ujir;ZcrgAgpI8cYjjK`M/QK)ZtoLB-T=3<0EepAb$i]`0S`g]-O<"
    "`;a`UmJk`:kPs<;*!#j8_uJ]q#QT)LM?'(F!WZR-IK'KOe,]\"<)ZUlYnc+jR_#MUX;?6Uo`W%+^mf16*/cbMC9E=Y`#69nd>6#N@"
    ";uj*$oD]R+\\c>(tVuM>L%KHb7W;[A/M?%Jn'*.G\"eGkO.;#j>kX8c)uB)`DBB)ne.XT*AA(B?l';ZAWT?iV5J*rm;]c2U$/df9.C"
    "A,mDGfDihi(B?Gqg&L78-iiK2A,nUiVZ.>1$j,Sks8OtW*rlZKM#Xa[_uI7Gh>cF5k5S3Vo)Dnoc2Wh'pA]sLUAidE3rn^K\"98Q)"
    "3WQYh#QP)0`VtbqHN+TXB)fmOS,`BcM>tHn[/]:gqYt=28cU.;4TD#QfD_fMhuHaW9E8i.QN0DQ^&R'k&-.sqP5kCYNW:d6dJrA/"
    "+98)8$NQatW;t-ANrL4$1B:h`gAe&M&HF?^$ij9-M>t!a0)i'SErbM*2ufEJ])N':h>l++4o^NBOoHO(.fQ^R8,oRgs8Mfo('%85"
    "Y5^fgAcMl4c2RtInbu;a=94ch:B2+0<WEL-=9*%8F8p[h$N;=O?iZ5eNW70$4TMnj\"otJ!K`C*4\"9?pNZi;]Z[K\"VRX8j7@*<.ns"
    ">l\\I:?i[J4Nr\\PHMu]\"?3rfimmf<1`0*'8rEWDL,@/i@h-i`''KE.eI2Z`%?r;S>K!s%lk`rE+?-ib%_q#?ETHiHP8N;m2a=TJ-p"
    "-3.6LN;l'Aci6rD4oib*)ZX(B@fUlV9`WrJ+97W+ao@G%YlG+2g]%BV-3.NT8,sP./-,>B%KImVnGffo0*%mMVuQ#]aT(K(q>^?l"
    "fDc$TdJs.E@/sI1.0/f9CB,4P/c\\ZH;ue*B2?4KmA,jgRBE.#lYlKpe@fY<a*!!GI@fR5D0*%XE3<8CFmJdRp&-1;]E;ug8l2N:6"
    "WW+II+94S*?3#$HMuW8F_#Np'=8q\"T&HHJEIK()_oDb!R4TH],(]Z)e!<=,?U&^V^J,g;aSH&Ec;uaN1AH3tU)uqMjYQ&/6IfDG/"
    "!s#A$dfAY4JH+.!kl4-Rb5_G?/H@*tp&ClgmJb'(RK*-`&c]*8r;f@eGQ3!gC&_W@,6@]AA,\\@d/HCq87KBRkO8Ir:nc(ZNq>O4k"
    "6N?u`7f_WM!!'G-_uHJ3*<>a33WL9&KE'U)!<;3]PQ,(l!ru3t]`1h./HPhMd/Pa!K)g<\"'`jBr,QL+0MZ60HE;d<HpAY6qU];&."
    "'``daciDMoe,dqsrr4kU8HCjPbQ$N#BDssm!WWi6R/[NlJ,HkWU&[[`L])i)?iM\\X?NAOS%03m<]Di?@)?Ka:LAtugSc2dlI/\\Zs"
    "NrVrUdK\"7eJc?JbH3\"]\\LB(<TB)bs5DuSnuYl?cc:&pX]JH*moB`Q9U6N7Am$N>k_\"TX>Xq#=h)OoQR(5QM,kT)_pl#6:=p0`]Q#"
    "*rmnnHN62/_Z6t@I/h%`C]LI8;ZM+D63\"Lr=TFoj6NDoAg&RuL<<*g8.f]hT/cZ^gOoM'S*rp0XH2f;n\"9<'6\\H&H+\"TcdH7KB.]"
    "TDt#Q^]%757/pWp$im1)'`ag*\"TKMC'EE=VD#e5K]DqC#K`EG\")?@VRZ2g6k$NRpA;?.pA#QR!d%KP\\k9)sqNGlR12DZ@]V0*(tN"
    "X8XaQE;sGK8c[0:o`#-r!rtUe\\,X/B,6.lIN<$fq?iCuDa8^Da%fo6%LB&\\&@K8@f;ZH1b&-,r7'`bZA*WWkQhZ/Q7S,[4'#QPY@"
    "mJi:I'EB*QI/Y\\t8H<6\"RfI+$G5^\"l:B5/1M#`qCn,MVOI/l;.7/uBLe,S8('`\\L?huE-EN;q*$4oXLA7KD]Q6NE>N[f8YoWrHr9"
    "k5QJ&p&>0qRfI1'8cYmk=TIXbMZ4k#DuURQT`;P%h>ePrU&ijG.fatup\\sU[ZN%91F8pLb@0!,(:B9PX/-$=_$2k&-6id,aC&[Z%"
    "R/^h!@K;#\\XoE/:PQ1[_blH)j1BDRuOoNc-Jc7M,f)QQd@fQN1p&C?Xf`+&6gAcR$V#MtG<W<a4B`PL?IK8@-?N2VW3<5uV&HNUH"
    "?iQ#ahZ!QU!<D$W+9:s3q>][Y*WYs7+oiS_8,t(=o)InQi;`KM#QXf&p\\u35)$&=hhuE-E'*&aI'`\\O?'*&IA+9;'6o)Hc1$39u'"
    "'`\\I=nc-9%o`+skhZ!l^'`dk*q>VE7pAY-n+TMcJir9AdiVsMjoDe=[.00)Aj8\\9AUB\"0l&cr4:.KFquKE0!k[/V?N8cVQc+94\\-"
    "f`,afeGsalo`)u4F8pmn)$\"7JaT%h2NW6Nh8,ihpj8beNBE1I#*WV6\"?i]Ej(]_n^:B4Dn!!\"\\QG6\"oJr;UX7jo6(rp&>[*_>gY<"
    ".K?OM]Dq@\"gAd!0n,<Ch_>c4ih#A>o!<?4%*rp-X#QT&JKE#rl!WY%Wg&Kq0gAa>9.KIrt]DpO`.0&E1A,njp/c_ODaoB*Tmf,`V"
    "k5W!lD#c9jaT!gl#lr?P?3'Qr)Z]m;QN.Hq[/q`Va8cnS*<6'>*WY4\"qYrtapA]L>FoLn1,64,3*<>F*6iYsAa8c\\MGQ9>r#Q^%f"
    "GQ@^D)uj=G9E5(nlN+[!VZ0!`C]G1M3rdt6fDaG(2ZUeq9)tXbJ-!:`5QFjc.fV^4,QPLW2ZNjY0`Y/Pq>UKr:]REnLB'.3ir<Bc"
    "O8n2=ec7`2-NT)(OT.3>?3%D5!WW0!IfK]R2ZK6G4TCZG`W31A3</mUhu?XUO8j_1>6'K[irA!;j8\\0?p]$BVXT/n4D?%]WMu^ou"
    "#66gcQN-IS('+10\"TJl1)ZWh;nc,-Z_#H(g`W$qY0*(tNhZ*'G*WWeOE;t:cHiV:geGg6`_>haZ_#NKq+TUa+49*V+*rq<#JH4@&"
    "%0/HinGbfT'*>67nGbfTSH&3\\p&CBZ(]Yl_B`NS^hu?=L.KElV\\Gr`3O8i>_.fbV063*taA,kut2#lV9h#FAQOoU=<T)WL''EI\\'"
    "!<Bt9+941r`W$>Gjo9r4@K:fVg]-@7iVoVQ^AhpJ:]D@6*<=[jj8Zpq?N/m_i;^OkbQ#BX,60n-[f73FFTAoNmf0`r;ueWQqu?Bh"
    "ec/\\N:]E'JL]G'f8H;Tfjo6%q4TM&QRK&oYOT.6>g]363]DrQELB&Lu@fXXNBE6lg)#ubu:B9\\\\Q2[NX3<1c62ui^R;ZCJ3FoP_H"
    "5QE#/WrVYh(]Zl&SH#PfqZ#g[)$!5.IfN@H*rluT&cj6Yli,-.(BBTuec<A`g&D'PD#hQU9`Sl-L&R,5C&gEt=TIskQ2hU\"1B;+h"
    "2?3aWaoM)7d/`b;,QNJscN)#b.0+,^fDc]g<!#Sjqu1mAT`<OA!s#D&q#<kcG5ice1]ZtDa8bf5Fo^=tB`L-m5QFda1]QhB]DmN`"
    "+TYgK-NJ&aJcM,;_uIjZnc)\\j;?12,S,`iocMcc'6N@YtV>t3-+ofI\\?3!Os>6'!J#m&?P_uLkZ6N@\\uPlO>S4oeacj8T\\l<WT`1"
    "R/^1e\"ou(2Q2g(KMZ4Xsnc,HcrVc6c_#GPYdfO.];#j8gr;WPls8E'\"KE#um\\,LRN70(j;[f8Mj\"9<ZH%fh%XT)`O(F8nN*4TVG["
    "492Sc_Z+9L<rh^h&-(JcHN0oCi;]GLA,`Y2K`;be-33Q8/HF&pVuXO2?NHGm>6!+Pk5X]GZ2d]#!!%QMZi:L8/,oeRk5X*6C]NMq"
    "1B<[?8H:.=\\c;R,cMpoF\\,XhU\\Gl[43WSgPL]FOX[/\\AM'*'fg])SH(T`9TD/-$(YNrY[Lli(8kAH*8Brr6O0!WX#:oD]j3*!#g7"
    "(BF\"*GQ8of3WQkoSH.jRNrL4%Y5cZE.feT/)$\"^X#QU%fB`RQ#,ll9lXT7;Z@/n4GU];V>-NP\"`rVuEfkPp&5m/F]u/HB5[g]%EW"
    "QiGY:%KNp;hZ&oBD?#=j\"9;X+6i](Dmf+g</-&`O490a-O8jM+A,o$s>l`a]ao@\"nNrP\"9E<+#YK`E.p[Jh`XEr['X1B8KtjSrcj"
    "V>h_>\"om9U*<?'=]DmB\\0E>\\`#m$t)g]4DV^&FQ$.07TkqYjCmB)p!Q)urt<\\c:\"U%0/<e('/OX^]+B8nGcYlT)b;YeG`DI%0>kr"
    "gAZ?s3rnmQq#>U<ZiEl$2utc7li1Z!=od7V?N?f\"h#9P=Pl>4n(]W+dec,%9NrVHH-ii]8?iR_<f`.oM1&t\\\\AcVc0UAs$MU]4s+"
    "C]_!D/H6:]0`X?:<rNO-#QR^#5le+h9*!<>ec*npg]*uJOTD3V+oNVdJcK]h\\c:@]kQ%:VSH8'Snc(WL\"9J>tYlJ85%01AJU]>lE"
    "k5Wj0cMnpc_>^>4mf+=.b5[q2-33`>J,iFIcN1$E=8s6>^Au%LQ2_m*$NU&($iuRmQN,\\=4TH,r>6*jdh>]A5<WB]3<r]o4NW7E*"
    "U&aW^lMki'^]5SY!rlm5.K8`8c2TBpQMrrE;ub/C@fR8E^]:A5IK7^o,QKe(JH%n8KE09s:B<BS1'#&g[/`VqFT:\\,HiR=MN;oRO"
    ")$*nAB)f[IG5ar2h>j2KH2oZ\"jo=6=>6%M#:B2aCAH2H(c2ZDq@K6o=1B4oc5QD`&PQ:^^D?(=NPQ)[(hu@Bj0*/N]^&RX';ZPPO"
    "&chV)`;j!?;ZQRo:]f,H\\H)$sbl@D:q#BOV.fa_lV#V20gA_?WH2oi(bQ#$NWrK:&f)QHa*<<,?df1m!B)n1tV>p2f3WR2#WW*&\""
    "8-!u9ir;UN3WLZ1M>o1/qu<Gl+oluhLB#g*U&\\Eu!ru^+X8m>B_#Q:l>la!dGQ8!K49/dh1]MXum/aEjdJZ*+hZ\"r'3rgK+L&V\\b"
    "cMuSt('#QZpAYj-:]R$c4TO+36ii>KB)ulM*<13][/W2g-i_ft[f>XmiVtq;j8[.!49#Zh?3'0gJH+7&(BAsddK!PQ_>c:k])]&8"
    "J,e4$A-'OI0EGAVeH!PeGlYSYOT7rO#m&uaV?$PnZi;3L@K'%&mJZ;MD?'J4JcC&s%KVCd_Z5)cciCu^fDj:u)#tTU+TO.q\"oqa*"
    "i;Y/)(]Y-J1]XZXp]'FVh#I3Mmf2MN\"T[ZamJdLn3<7t:0E=*5!rrH(,QJ&L!!(.@lMj`^r;ZWnlMhn*qu?'`m/I7i%fl2#pAa4R"
    "rVn)BjSr*Xf)GdO)?<_:fDcQchuEWS+TNP`c2S[^'`\\I=mJg,cec5OHa8\\p8#llRY.0&B08H8noRK-\"^qu9=iU&VS$<<.RLO8nJF"
    ";ZP8G>l^l(HN(\\ZD#bp`m/Np^e,XIfDudQONW9If=9-SGj8VCFK`En/)$50cE<%lsbQ.M>%003)L&a(2\"TJr349/%T=o^S`HiN\"'"
    "FT9nk_>k&Gmf\"@09E1@Z$32RW%KGhs+ojb+)unFg+op9qkPpM@NW0@dec.i8<rb/Z\\GsPJOoNW+b5bE><W?G+kl-/51&tPZE<)U1"
    "CB(13[K-=-h#GCpJH2YL&cd=[MZEGMa8ZADL]>d%^],2OiW\"?,GQ/0RB`Hfc:]Q^Z.KIBdT`<mKf)N/Xi;WiY%0.:H$i^;/l2UPY"
    "j8X?'rVuEfkl8*kq>ViCn,G0Dq#;]As8UdP.KC1`Fo_791'!jE)?>$^_#HRu>6&(32ukT31&u\\%%0/crScA-X\"TSQ'\\,URN)Z]X4"
    "oDb]fC&f+OOoYL]Du\\nuoD]4!lMmRYpB'1Nn,Lc71'$bC])UOc56+:UI/q4cfDkC@JcO$pOT1gN?N4%,nGf9`4TO=<&cWCBnc'I,"
    "&HF`g6N@;jf)JtR#QXf&li1#d'*(,n2#q^uFTGYG2ul,BGQ5neErYA'0*\"cJI/aQS>Q=[%dK#s?[/o^qL&VheXoJt4^]6\\$I/ij="
    "kQ\"'O4oaUD63'paYQ*Y^[f6@/VuM8IM?%8hblF@9#QV43Z2itc@fEt=g](%L*<8>(RfF*%YlN#F]`/!4/cSuS)ur;*2ZWLNYlH3Q"
    "K)^u62#g&G+9;<>D#[cAHN2q''*%.ps8OJI2ZRRl%fl;&rVn)BM#K(.F9#hOnGi+[E<\"DeF8u^L.f^.]l2Sg)L]@_]H2f&ghZ,80"
    "HiUn[GQA<S#Q>87M#U?Q<rdsR'E:i.)$*5+h>`lB\\,c(!hu>M3Q2ab`+TN)SPlB,2d/J_!6NF=jo)C9A+9*/Xjo1_KoD`J)ErXMd"
    "g]610li?>NjSsW-V>o3KN<$WkC]?0kNrX%sTDr'p@fKm;\\,anU[/V$FS,\\BH(BDJUPlOkcj8\\0?WrEn9j8a]/(BD#H_Z8Wo<<*=*"
    "C]M][J,jusB)c3<U];tH8,fUjs8Qm8ZN)HTi;Y;.\\,^+@/-$=`O8gL+%g#E(HiVar'``FXU]71j@fSFfdf3JN\\c:%V560^ClMo94"
    "*WZ$8#6=`&(]]Zt`rH/@dJlW8Oo@]J-336/@K>?d]De?#%KHV3<WMFbCB0Ls)$#*c+TS59J,hq;7f_EGkl;(k0)lL`8cNN*PlP+i"
    "JH%J+FT>hMfDfdhYPpBZ*rt7!c2b9P.KBbTf`*E$491uS2#jr`8cTJ(fDfso/c_dJZ2ae&4ohDY0)nTG#6=8n$380Ih#<'0IK1\\p"
    "!s\"Pbg&M]bnc'@*;ZOc9^AirgGQ9T$4TMG]*!9jRXoH*7^An340`]K!jo5SeG5iceSc9]1WrH6&HN)UtX8g!8oDiJ&3<Cr9r;SeX"
    "OT<i1,6%uMp&AD\"rr6g8:]SrEF9$Rc_Z0*);u`'^4TI&7c2TU\"D#^\"*-i\\)br;R`82Z[%]$NZOl0`^>8'``=U5QH$.df?WQN<,\"<"
    "L]1re[JpL4>lTc`]Dp^fC]J,K6iW5Iq>Xb%MZJq>qu@Z8KE!_,UB#!.B)u9;^B!Hq7fHBgK)iC]s8O;D@fMqt7fWqt2?1>iM#c'+"
    "rVsG/70%E0s8S5^C]@fCrr:7@Erb5$D?'nADuQ%%`Vr=,AH:um'*,N?:]``Z#6;%/Zi;*Ijo4cLb5a$lp&Q!1s8Jho6iX(aFT4o3"
    "n,Heq\\Gus:\"TQpMSH(,>!WXPI4T0O)MuZQP1]Xi]8H+,>3rmt62#k)e;?74--ihZq8cXqQ>QB<Tdf-TR$N\\]SZ2\\YAq>VfCh>c4/"
    "S,O-&mf+L0K)i@Z*s%i1?Mu_]LB+1OCB)TZQ2WB8ZN1%+QiE?NLB!)0r;XJ1GlK/jec<D`qu>s]@fUiT;#e*+$3A?NU&US]>QAdE"
    "dJndu2#jEQErVp6M?-0G=TH/9%KL5D\"9?FB(]R),C]<#eLB$33.0/N16NA#)kl5Z'M#b*e;ul%\\0`^;8=TC/W\\Gqoq'*,oKc2bi`"
    "OT.`K;u[a9f)U3tRK$7eI/jNQ/ce3;$NOB1=T?eKir@p:a8T$=f`5\"PpAgEXqu70,&-0fO70%*(li2)/4oj%2_#X-,7K69e^&KV`"
    "RfDXOGlO<7IfPK/9`WlH`W(#[@K3V4\\c=Dcm/a9f>lXm*.f^\"Y'`n+1RfEBf$3.g@1&nHXD#\\tb^]9o)2ZJF0V?$8gir<Kg)$'^:"
    "4ohS^3WBKfK)gW+=8tnmWW)r!aoJgKiW%%#cMu/j0*'H$,QHKrXo>[-V>mCm!!'S/C]TUtX8l6!492&SgA^mJ2urRLrVrksPQMNu"
    "D?%EP_>eQV;#aGo0E@dH=9)_/?2jNs8H:[MZN$[!>QD)/#lk82DZ<'('`j[$]`?4UQN*KU]`<T_.feQ.!<8nrh#D3k=8mOHOT<2t"
    "1'!:6'`kN;KE-K%2ZMn>fDiM_jo.[Lg]3]@ec$'YjSaT.GQ?:l&-2G(2?:&_hu6CO/,u1@U&TrK%KH>(\\H+bliVX>gGQ'E\"8H:pR"
    "df5F.gAfV$kl1\\aoD^-;pA`87\"TTVE4941:0E;+R0`VL[%fk\\jl2Lebk5X*6nc&[k%KQ\"uhu=;hs8U[M,QKY$pA_Q#m/I4h6N@\\u"
    "/cZ[fh#A>o!s#>#)upHKo`+F\\j8TDc.KKDH-3,:k0EBr/l2T!-s8Th5n,M&?pAY*m^&I0oZN&YY;uaE.8-$7%7K<bqPlRNYoDo!n"
    ".00)A(][5/`W(5`IfD_7:B5kEK`L36#QNueeGhT1L]9X>DZA#_Z2e\\@jT*^/g]51k9E=V`XoESF>QA14,l\\kaB`KCY?N)Y[S,Z+\\"
    "B`C6rZN/YX4TIqPR/YtBAH*\\Nnc,KdNW;`QmJhn?V?$Yr/HDCB,lj,.IfTEI&HGu6bl?r-T)Y#Tjo8Qc.KFPj&HM.s/H?@_JH./\""
    "df1?g-NJi#1&i'jnGiOg+TP@>70$luHiKQ7R/`o]*WPj51B5Z\"FT8cL)ZW\\7AH3eP2?4-c)?;;f\\Gtsrci7b\\Du\\r!A,d2B_Z)q&"
    "l2R.O49#Tff)H6\\=9,H(s8Tn6A,kcmGlL,2TE\"'S>6$ti<</Bca8W.?70#:I)$\"=LR/f,FWW1ZO7f_!;5l_f'?3'[!6NBIS.fV(#"
    ";#s5g\\,QI/U]7Y\"-idKOJH*dl0)uO`&cc#53<8XM;u[R5D#]b#_#FE8]DpRakPtG[@/e4IZN,m`huRs$E;uO1])R]hFoSuOV>k32"
    "m/QJQ'*)_H-3%?PF9!ZgWrSXh.KP8'(BNb\"!Wc=%('%P=\\,Te8li1T!>5tN$F8pmnY5^E\\hZ\"MpoDcN(p&@YbGlTl*\\c7!Vn,]Ed"
    "JcGcNh#Dd%'E@_);#nQ76NDN6meo0J8-\"qTJH1?&'EJ%12#f60lMidDm/Ui#8-%!9,6;odE<&3'*!\"CdDZG:f!<4kUeGhE+U&V+l"
    "DZDQnao?M^DZB8-;ueKLN;aXo;uefVVuVq[63,sDir2CJeGrJHW;pZ47K4>-3<4a6'*&+8pAJ\"lHiOZU]Dg(T5liV<P6\";U0`Srh"
    "-ij_Wqu0XtT)Tr7[/^=1mf,!@*rm;]>Q._)=9*RF1B8X!:B#eE<r]N+MZ0s^aoOF%TDp\\I\"9>\\,L&XC<li&[@5lYHr,QA/P_Z)(d"
    "@KEM13WO7$.0/H07/fXS5le:m$NG\\WH2pS<`W*sX'ENLZ-NNW8d/S(c*!&S0[f6O2UAl56d/P*eg],CqDZG^r:B39QF9*fj$NM%E"
    "!WL:Cnc)>a:B6%IAH6lRT`9$4$NO?1f)O%qFT:e.FT3?]N;qB,s8O\\P?i\\m[ir=l7GQ2=VA,tTg9`Q\"1,QJDVIJh+b!WY[iW;kiV"
    ":]R?m%KAKj0EC#1%fqCb%fj$;^Am3m=oUefI/d7J&HE.<I/lb:*rm/ZD?)QpjoA$SeGibRJcE4Z.KHOL$NT#`lMghafDhrO[f2Hk"
    "K)cG_\"9HXE<W?&!jo>8Y^Al^_VZ;>LP5s26])XMb=T?#61Aq[_LArM!#6<W\\OT2rmZMc!IeGhi8C&kU@48uA_N;j(^56.S]QiC=j"
    "nc(KI$39;hqYcWXYl>@:;ZAQRXT?TEX8`h5p]%JtEW9hT!!\"\\QjSrTe8H0>'6NB[X.0#5*ZiG4KJ,lPKQ2h*h5QFCVBE'\"QrrC1@"
    "n,VVOmemUrU]5rH@fQl:T`9$5Nr7'#[K&&_XT6?@EW9bRo`$oO2?0`W/cc@]@/jL38,mu;$NLe=J,]fT\\GskRYQ\"\"jSGtDFT)UMF"
    "V>nU9k5S*U[/fCkg]42OR/j8fCB)lbLB4^\\N;pfrq>\\qDEr]JG7fi>`=oXZa*WTLHeH'Oe%KK]4P5fb+M>r;2\"TB#8;ZI.)gB\"8R"
    "9)kC\\-j&3(_uKo?lM`\"/\"9;^-RK!?h)ui_6MZ:Kl2$!\"B>Q3CWkQ%acSc?.uW;^9,WrMtqU&Y5p&caWd8-%?Co`--8R/bP5blJ4P"
    "XT5j1R/a>hquB(`\"9Ai0=TG;u8,qEFQN2sE7K8DKh#;?oOT3W++o`tj]E&!2o)J[fgA_fd#66FXV#VV<(')hcO8gj5#68*23WB?b"
    "MZ<GOX8\\[i*!#^4QiA92XoG!nUAgb`9`U[_^]4Q=oDiq4YlS85'*'$Q2umq!8H@-;8c\\PaVZ6Ai0`[\"0#6587(B7\\?\"98#nNrLO-"
    "B`G[D!WU%:T`DV&3ri^i-id9I!ruO)SGtDH'E:]+(]_,Ir;[?.T)cV*#lm<mN;uWPH2kSX:B.g&/c[^-2#s3J8-!-!DubpuFoP5;"
    "9`[0Q:&l.3\\,YIfbQ)tjmf,0Fs8Pss70(@,eH\"V/(&u,M./k=go)BL+`W(Mi<<)7`3rW=a,lla#'*0EZ#QDU?O8mB&('*\\$IfRCc"
    "ec1d4nGeOL,lm-.R/bh=J,[1_^]4rHV>jNr4TH2sg].9R7KEAd=T<LDiW#SO?N;#FX8^cO4TM>Y)ZU6GnG`[nrrC.?<r^/;-ik.b"
    "rrASi8H3`2SH%=Cbl<M!eGkp<!W[oS1B40NDuf5)ci-uGe,T[QhZ(Ur0E3X+?i[,)[/QNp0`PDXVuL'&-icU89E<lIK`A^bH2juG"
    "&c\\:\">lZ/N;#aAn?N>i\\kPp28NWG1?OT2-VP5qH\\L&cW%E<!?G\\c)a6SH,8^\"9CXc.f]nV\"TSr2q#:?p.f]\\P$ip,'&ch\\+fDjn2"
    "#QP&/$igk>oDe[ed/O[X(]YQVs8N]3l2MS#0EC/5]Dqd.o`#L'rr3-%hu?=L'`]fc)upBI'*-/Sq#B1MnGhnU4od)5%flP-%KQ5&"
    "kl1ngm/PN6jT\"TH1&srIqu>dXX8f7#(]j=056*26PQ.rg[K&Vo.fV:)A,rV0)ZW8+[JpC1&ch.q/H6Leq>V<4.KP,$mJis]Y5h5r"
    "I/eEk=97(T`W+3^<<&*]%KM^nli4BnYlM'/4TWk0#lt#+f`B\"jF9$Lb$32m`m/EXWV>u_X*rk*s]`4W(ir;IJ#lo;PUAg)Nq#;cB"
    "hZ%0fJcBim)uq5a$NOE3p\\t<qK`AR^r;Y%B%fc\\5li0WYP5i2o4o`t2AcS\\-h>d9L6ib:-HiR7L(]_/IK)e^JJ,gen?iaI4J,p5^"
    "/c]kjg]4)K])RomoD^]L9E<WC]`(P(a8g,XAH@nm5QDl*!!2utqYm,eAH63?\"opUa[/OD3:&m3Q^]@aB=oVM&OoK.rU&XBXLB!eH"
    "Z2Z'J]Dj#T<<,boK`Ee,B`MT@rW#puFo^\\'PQ9;7>Q>'1'`n:6:&obE(]Oa@:B33OUAf<9JcGrSr;^+'[JkFNCB(R=5QE54D#Ya\\"
    ":]TtaT)]`/gAbR]jSsT-@/rk#1&[:9<<*:(\\,Tk;jSrB_f)JeN5QD/m!W_6]^Af_`d/R_Y;u[a9\"97<Zdf)<-df8M1[f1pZ\\c=>_"
    "p\\p9U)?Cr[[Jic![fD*]!!%ZPq>]d\\@/t-E*<9+?*<7MfK`Kg+VuI/)0`g#-JH:?&C&c<Ta8b?'62rG8jT#qn\\Gp(=]E#>=7/r2E"
    "4o]j/`W*jWf)PCB])d!PjSruqRfEBfScX-9cMt'JH2eWZ9`a;T;ZHIjK)f`fli:f#k5Kf0_Z\"TU1]U/JeGnb4ZMr8PP5YXcX8a=C"
    "li?_[!!$!t(]aO9JcC<#\\Gp=E&HHtR<W<g7;ZbGIir9GfV>q_<ciBg?JH._2VZ<\"_o):HEc2_)Ljo-V-oD^EC>l[4k=TELB5lbj("
    "g]#e*DZCUSrr9D+G5j;u.0+Vn%KCbT\"TZF=<rnTd?3!=mL&f$i<WGem7KBgr-N=5L%fr+!JcIG(OoN]+,QJY]*</2%jo<U)_Z99-"
    "q>`#Go_p!71'*dCs8E-#TE#u1QN-.JYQ'I\\*rnn3'*\"'o('$/k-NA;jJcPWHciBR9rr=\\P>lY'/jSq.=q>VK9'E<acli2nE#6DU="
    "KDmt5D#g.,p]%5n)$!_;;ZPSP+p\"&2JcO[,])f_I&-/I*VuY6FeGVZ5rr4kV4oasMHN-2.*<=%Y^],V]`;_RlFT8fMNW?<`0ESie"
    "s8V*Y4TP9XVYhtEf`)?[>lQhaEW5J,'`PcF4od_Fqu:1,s8V$WEW@'Y4o]j.1'\"c^#Q^@nGl>;U('%tID#Z0g.fY5&=9&s5H3*70"
    "'*,*6^].X@RK%^9V#S\"+/cZdkO8crpEr_g4p]2-1f`/M]6iY7.cMkZ\\1&rj,<<-\"uZi3]\"Qi/H7ci.b\\F8mB]GlF<7\"o]#4rW%'@"
    ")ZadT2#uY:]Dnf09ECac,lkm_U&FQ^ZiE)dKE,3V#liNVfD]1X^&LD#KEI\\D2ZGc<<W<7'%fZh7&-(GbRf58HErOqrm/W=MRK+-("
    "ec4e3AH3SK(]\\g\\630IPM#bNo[f::Hi;_4(^&Is0QN-RV1&hdbJH!UiMuUZn%0GkpQN\"o)H2ij&N<*;bWW*8(*W@Dc?2eR=ScDXf"
    "&ccbH_Z,SoEW@ThQMq9lC&]aa\"ou.5M#gKS63,mBp&NG?VuY$@W;p'#nGblVm/S\"(6i`VS]`5YF/c]tol2C\\a<<$2&j8k>BXT5C$"
    "f)XV,?2g#e3rlYf>lUi)561]_'EFj-C'#@T2ZXEhT`4*R)ZZi9p]\"h*F8sMc63$raHiWa;e,CEgFT<ijEr[ZiiW!s!p&C6TFoScI"
    "6ib()4T?r37f^1$<W?_52#u#&$NO!&L]7tf#QKDW])VL)L]AV\"./sDML]=1McN%tcYl:p,rVh6F_Z-#'>l]KWK`LoI,QJ/N&cqS)"
    "QiHp^-ib^sU]8^?(BF%,1]YDmcN\"%I-30A3D?)3fUB!:S`rCkq-2t+Jo_o*rF9(>$q\"uoIrVmH0GQ=iGM?'[Umf/gWg]%9Ro`,j1"
    "H2iTuY5XO_:]@?n:]DaANW70$\\c*rUErdopec5CC$39r&\\,c$u/HAfPoDn(TYQ*baYPhc,qu<MmG5qL@eGl9BqYt(+;?+c;%g*jQ"
    "6iWe[cN!#+d/TI33<8RL&ceR*D#IQ<irI@(LB7#H8-&elIfC)^XT*eO])PP-S,PJLBDrMEgAP%Oh#<H9Y5dYa48rRc)#ng]X8`P-"
    "M#Se$F8p\"TG5oqk,QbFSbl=^CaSsuoblA=U?3$DnZiDHOeGYa7$NP#ErW\"SMc2b*J&-)n7j8\\6@rVuNi#lsi%)?B^8*rt!o;ud=,"
    "+ohlKo)J(V.f_F,h>csD3<1-$+op<ro)I\\Kq#;Q=$ip#$aoC`-!rt1YlMofBn,M)@mf,KOg&L:9('\"O=(BE(e+ops/\"98H&&-+ur"
    "ir:P0\"oohIqu7i?`W#u>\"TTqN('%S>2?1Yq0E=69&-.4\\'*&%5PQ/>r#68]C(B@#,r;Y=ISc9i5iW%m:n,H5bV>gi%aT!Oe;ujl:"
    "'`Y*3.0/]6I/dp]HN+ZZ!s&9!+TQ'Q=TC\\d])ST+>Q>Q?li4g$^&JuOUAmR[LAu#g!<CXL2ZMV55QK.1*<6TM:]Lq(#lr9NWW-c7"
    "70&t[m/K]Yj8V@EVZ.,,&ce3sb5]oi$NRX84TBU*eGiJJcN%e^qu>=K.f`9D9E6=<kl6VA<<2[k[Jqr]pAd#M9E9tMd/RAOc2WP!"
    "o`#*qB`IH!%fk;_!<?p9%feut<<,5`n,M)@LAp96jSoMde,Oan/,q$uaoCr2AH9OGqu;BM7fO,%p&?QC!s$pP2#u;/(BFL8JH&@E"
    "s8S2\\7f\\YO_#M.K)?<J3W;dV43WKrrC]B\\\"$ip&%('$Drnc(`Pao<[fE<,S0VuSLO$39i#H2p#,_>b\\Z@K78GoD]F'%KH5''EQY^"
    "jo:_Kk5V.ScN\"IUhuDF1.0*WQYQ)!0@/iOn;ZM=Inc.YM7KE#ZYlF.j\"TYP&.KBMM;udU4W;po:[Jpd<?N<OqJc1<&N<!u\"5QKpH"
    "?iY3I)?Bd:[/eAN<rf&snc1EFH2hpbIfEaT$32^ZScD+Xm/Z\\VEWAr:LB-W>3<5KJ[fAVm636'FR/kV6HN7UWJH3Ib+TR8t?2pMq"
    "'EEU_XoJh/EWE?Da8h8#I/s6GXT0jN@/q\\T3W[\\/li6VX[/E#cPQ4&NH3)n&;#d6hNW<5]s8R`OZiH-d560aC>6'3R/H@@%aT28<"
    "(]_)GTE!^H4ofs1N;k\"#hZ'AOg]&N!2uqA+df4Ii[K#=fqZ*Glf`1sNo)CWJ@K91(ZiAYW'`e%/\\cGG'#67j,huAc;g],It?2t!+"
    "R/cCMX8bck2Z`(A_>kYX!rtdj\\Gr9'?iRJ4DZHF0B`Ned$3)UX8cVfjg&D*RU]9QXYQ0(N4TGfg)ZY?e6iZr]SH(GFSH'&uHiL5J"
    "&cb8u:]P_>ir>DGO8r_iaoCH%70(X5<r^kQX8d_Nq#AJ9VuP'CWW1iUEWA`4D#j;09)h0Vn,F($%f]]4,lee_qYrGS[Jt(C#QWob"
    ";?,bXScI%8h#FVZ(]]ZuXT(lm70!JkI/br$)$&^sir8?F2ui@EaSt#rMu]mXZ2hH9^&P>::]HCR3<1K-!!'S1:B:@n>6$/Pb5[q3"
    "k5Qb.1B7mb4TP$PK)^)rRJi'D>6$&Nk5VdgpAZ68q>Ntd(]_AObl8[bHiKB37K=V3!Wh*VNWJDEW;q8F2ujls4TEG$2$%+cf`;-T"
    "b5Xp2NrZ<[#QZja8cSnmOT%lR<rZS.U]@t*_Z+o]:]D@68,u$X_Yte[qZ$?l+95\"5Y5hN$dJTd>\\GmWNJ,_5'[/XJ4\\GpgT:&n2m"
    "hu:\"`>l^o)W;h2G;ZEToD?\"ST&cf$5])[lk6NE\\V\\Gm<Eci%VZIK.Lk(&n76B)`PF'*-J]$NTMm^]+`C&H=3[HiI7L=9*sQ]Dmlj"
    "RfB8b?2u#GW;k!>U]4$fYQ+Y(V#Uu,b5_><_uRs\\gAbdb\\,_3_Sc@1=+92ZIJ,f?EVuR\\8D?/i!!<;Wi(]U'+$i^;.+92WGMZDr?"
    "YQ&bF2ZGK44TK@!r;T@g$3/9MA,m,?8cenje,Df:0EAcbV>uMR1]Y,err76Bg&MujZiDEQdf6cUU]<mb])ULb>Q;J='`m7mG5sN$"
    "_uM4eqZ-?h'*+3rE;up;M?,g>;#iTUjo5&S/HG2;hu=f!ErYe23!%e5OT7B@WrAFeL]H<3-33'*8cXMC'`lha+TR/oKE)qk*WT\":"
    "A,qknD>u]u0`Z\"ik5WI$Y5]4:MZ=guD?,(a/HLY+\\c9nRS,cjphuMa8SGqpU-3:UUXoItlr;MTRLB\"CVEr[Bb<r_Od.0)7+)$%_X"
    "6N9[Y2?6YU!rsPGV>p5h3<(`70`W9q'E<7Vdf;?,TDphMM#X7K4T@_Ki;Y&&VuQ#_#QIp,[fFhU\\c@]j;uoVmmJhM5.0\")`)#r.c"
    "qZ#=McMnXZT)G;]X8hA_ZiBk$jo=ZG>Q9ibIfDD.Mui,A<rbSfdf2*'jSmI*XT2E%ErRNf[fF&?;Z>t]H2gM:K)h5<b5]*S,lmW<"
    "e,Ojt2?<\"A\"p\";qqZ#=Mh>d<N!W_fk#6=JtmJln[*!#@*h#Gb$o)J1Y&HMG&&-*UK+TNA[d/WV8ir9_n!rrB&p]'mc$NTJloD][."
    "mf1u?f)H6\\kPm:;nc-W/o`#d/$31P9jSoeldf26+\"T[$O#QXAo1&q@UZi:R:&HEmQDZF8IZN(mD_>eKSOoSP_Du]2(m/T!D#Q\\]?"
    "f`.08.02[6c2U!.*WNPJqZ$*c<rff2nbt-A\"T\\/o0`Y8RO9!?$^]89PQi@-fT`D7qli37LmJl;JPQ,V%\\c=noZiAn^1]PJqOT1aL"
    "B`H]a)ZLBLD#g70rW!*%$NN!`56--3QiPS7g]%fb*!+4_+9+8!\\c5>'YlB+NB`H0SGlZ@omJjKm-NKh?IK71`8-!u94TFUF=oUYc"
    ".0'2Dh#P_\"1]YAk<rg8?L]Ba?\"ot_'HiOo^T`>;sVZ0d!!<D`k@fI5EbQ$r07K3>f;ub\\RGQ7+3\\GmKJH2nQY49./;RfFN2-31^Y"
    "d/V8h$ibSSao>cLJH'!W2ZHbWOT7cL.fe9%0E7aH:B76krr95%+TOP':B)dD)#t$D=90!6XoLW`eGjpr?3'Tr2?;h;?N<UrblRY?"
    "/-\"]2!WU=Bq#CBo])T;>f)H3[`;^PP.fc(>NWJPIoD]7#@K6`8\"om$NU]3se?N:iA*!$uY$i\\6I9E54rS,gJ,%fhgnfDjA#F9$^h"
    "X8f^0>6$_bquKq#JH0-Z1&qFX@/e\"BB`Cj.2ZV#$huC^rVZ4X9AcMN*g&C=<%0%=Jb5VD?VuOg<!<7KHPQ8Dr<<1MJhZ&E3q#8_A"
    "5QGj*aT-Ja+ohK?r;RK3>6%.n8,jG,\\GtOfC]K.h8H@QGV#Ll(70&_ToDX(:ec2lSPlK54q>[Dne,UEfci7k_lMo93QN581L&^<8"
    "p]&nG;ZQRl>6%h.K)]<\\Q2`iEs8UUKC&eJ=4TM,S+oa(n7fW)[0`WX&rVt[QN;opY)ZWG0gAj87PQ3E<0*(5;`;c>,\"onu1\\c:.X"
    "W;kKLli-tcP5sbFQN5),*WSt8rr>1]s8QR.?iNn%Zi;WX70+b9SH\"QJ*<<VLV?!LnnG`dnScD4ZOoSA[?N/.KMZ=at%KI^RCB/PX"
    "b5VVFRK'\\piW!*^d/U3I%03C.g&E/p%fk_k?iVbX&HEIDXo<hOXT*8>M>po^8H9e4V>rRUSH.OHT`:&S@K9j:Y5b^*eGl?DTDpeL"
    "qu0RoF9(J'DZGCh8-\";B3WIY/\"9=\\cV>o0I!<?@(p&E_Ef)?BadJbQq/,pdm1&tte_>d^>BE!P`1][1K8-$U-o`$]IG5i$PH2n$J"
    "7f]Cd*WNJH@fZQ.X8dSIAH7_i?3!Y!O8s;$rr?U3Erc%8PQ7'LbPr.S5QBI;1&i'iQ2sMVXT:E]!WS;^8,sk5l2Pr,iW-Ie>QC5o"
    "2#kbuM?2l>FoHUc1B0?68-$g4&,t>`NrK+[?idM3[K-\"\"Er`ED)?6]9\\c8l62ZPo=K)mY+g]'A97fOk96icr\\T)N4!f_u'TC'!W\""
    "]`7p1n,QSlZ2bI;70#CL%KFWO@fFONO8l`jIfJ7(rrB8&>lcVX\\,\\u!FoQ1W?NJORkl#H\"U&W=:r;Ob:YQ%#iY5`hKM?!n]3WS4?"
    "O8u<^(B4R=?iRG4+TVK@!!(aQM?1*a/-'8^5leY!g\\tpfc2T$gA,j@DeGl]OGlVa_Y5j^bj8N<_A,n1]_#M^]!W^@B])V0tkl:2R"
    "AcQTGS,\\0BIKB9G!<K/\"dJmn\\DZ;EkJH%>(p&E)5('+:5b5e=;.KF;c\\c*]O.fUdp.KSo9@/p$%0*(59C]DWX+TIl1C]H<m(]RA5"
    "i;eH0=T?PD\"9;*q]`:\\+%02jsJcNah!s\"J_QN-m_s8OtWfDf(Ul2RLX!<=AFU&^;T$38-I(]]<l\"p4`&B)f@@@/mG1BE'1V*<-?E"
    "%fmpU:B1CqqYuf\\4o`:sblClIU]:>n[/Yj[('8a]8H51[PlE!.I/lA06i`q[ao/aM[K5%\\Sc?J*cN(KVE<$LJ-3/Yt*WI/\\oDcE&"
    "[K\"PPo);>`WrPBbZ2]\"IO8nMF#QRHrDZEo<hZ.?inGkTMW;p!\")ZMr#Zi<;iq>\\),@fO[P:B,221B/<oU&V4n_>aT;(]`n%li/41"
    "hZ)+*mJlYT2uj![rVsb7;ZJ*Dmf3(^mJd4fl2UDUo`#m2_uCk[n,Lc7rr3T2mJe^;qu?0cir9Deli._#70!Gj$3:,+.0.`p-3+>P"
    "qYq60*!$$=jo>2WrVm`8!WWQ-+9;3:ec5%:!<C^Nj8]/Z9`Pt1Dud3EXoItm2ZQ8Jj8G,AgAi`(?NDMT:B,,1g]&8oOoH=\"Xo>d1"
    "&-)\\1mJh&'#QOi(aT#fO>6'Z`YlOP!1&s-1\\GtdmEr]JE-30h>49$]/f`1(6rW,@d5QK@8aT'lmHN/WuRf?.`>lWRYiW*]n*W^up"
    "0*?q.QN>tD[JqTS_Z*1-PlG(kIfC_pK)ijja8dal_>Ye_BE*2VZN&GS)#t'Hq#BIU+TV!23rX:%#QQ+MGlNU#%0JKh$ipY3/cb_I"
    "`W4foqu=,((&rgc])YP*LB&1lM?$cZF8qm49`GM$*WTXL)ZJju%KI^RK)tcI>62eD7f]mq%K>8b%KK$\"2ukW3+oqcF3ro'UU&bQ\""
    "#lq%+0*(;;pAZK=ciC$ERK*<e:&qX$,QPIV[JsS52?0TTo)H/u5QED9XT3SG,QR-08H3u:_Z,VtIfCGi7/pfu.08-%ci=a[(BBHp"
    "NW4S1]`6de-30),o`*_HN;kU4DukjsLAqS\\C]EAnh>_WsYl1d+UAn9p\\H$%=E<$:F^]7+0NW7<(XoJ>$[Jqo\\=TGo1lMlhD;ul.^"
    "*<;6%'`lte=oS^,<<*.%k5YAZf)N,XT)[1<aT%%rMZCp\"-ii`9Y5`,6C]N8jK)^l3d/O@O$il+a+TPC?P5s88rrC4B1&t,Nj8K5_"
    "@0!,*B`O\\(6NAM7E<'ML\"TNB?jo5Sd2#s]XD#hESQN-^ZL&d86i;MF1PQ0YBK`JO[liECP\"oqp.$NLtC>6)>9;ZJiXXSsjQAH,p8"
    ">l^Z#PlK54;u\\<IdJrn>hu5A2ci<&*[fE?+0E<U&V#s*b1]K00Nrd3\"#QTb^a8bZ.K)OC&&-:Sc+T]dcDZ@'C4TEe.:&b4p[/]4e"
    ",QVl`])k_-f`\"_J5laa^K)kZF&HS:#,li)ei;YJ0`;U&C!rpRHJ,eF*Fob)5@/p<.2?1r%<rOEIK)rF\\L]ES<=o]]DYQ*AXSH*:%"
    "ir@7$jT,/XL]HE6bl9Bskl3.6f`#ghnGf*\\hu?+FSc1GH5QFsf2ZLr$qZ(\",LAtfao)I>@#QS!,[f>Rkf)Oe1\"T^UaCB'b'k5TQ'"
    "IK2_56NG+)iVtA-Du^jY6NZ<IDZC^Vm/HSU_uC)FJ,ku;I/FWW0E>/T4T?Q)0*7^Cb5nF>bl9g)U]8\"-lMpqceGqB*63,O9=9\"Zf"
    "PlO&L-i\\Akc2W(i;#m$aU\\u)23r`aj!s!oP[/Vc[./t%_`;]o>I/[LR$34uEblD/O/cirjf`)H^bPr.S:&doeXoQ'5/-1V.pAYX%"
    "6NE,G:]G83rVdK3s8P.\\=9.\"R0*!O&CApR#0EAN]ErR]k_#L20li8O9QiU4fbQ\"L@WrE>)LAnRZPQ7BX_>eQUh>b:k7K7Q4e,N#?"
    "S,T;cDu[*B(BDPWU&V_(n,BBfAcE2?2usKgM?&2,q>nb=d/OLT,6(sLUAq(iWrH)uPQ#h-AH+Xh=90-:ir@j7JcCf3fDsn2L]BO;"
    "WW1BHcM^WA$3BJm(BI20[/QTr)?;Vo&HIgk%f]6(C]F,.huEZTGlNBroD]s6*WR&W[/lBi=9'?\?$NNEl!<@<CMZ;l>,lk=P\\,ZL."
    ";uU5+FoFW+n,N\"Z%fg2Af)Nnn9)cR)_#L#++p$[&?3Bft7fbmU<ro9!s8OtWLAp`Cb5W[d?i[,)P5cs2li1Ao=TBB@6N=^u;uqdU"
    "PlU^\\p&G'm)?;Yq\"ousK7/u]TPlb=oB)r8;h>\\;l?2q&+U]5K9b5bQDQib/)Du[<Gdep<Kf`/5WRK/<IdJkp$_>_FQS,i0]QN;C3"
    "+p6Nr1][@Oj8T2]jT\"rRrr33'*!!VNq>VE7`rFNfrVlit/-*ln!!)Kf*rlBC)ZUELp\\u66pAa\"Lh>cX;mf*q#nc.PIq>Ua$!!!N0"
    "$ih.Fq>]@PgAfq-(B>i`qu>^Vb5]`d\"98i1$io;e/H?glo`*YFir@R/#65qJci47NH2qXZ8-&\\i_Z(JR_YtPXlM\\X$g]?108cZm3"
    "q#/P>_uIFMbl8+PYlJkHdJbEk2$!\"@Ac<ADOT4MD:]HXZ,leh`n,F(&;ui3`hu@]t/c[p4CB0q*`;hOk[f2Bh\"oeo0`;_4b%015G"
    "2ZR=gci5Bm,666o2ZHMP#6c(IVZ8p]YPo19!s%<\\;u_s\\3rlSd(]`^u.KLIg@fQc7^]9Mtl2N=7V#S[>c2Vha)?7q]8H7*;1&r3m"
    "(BDqbVZ7\\:IfOuu^],8R$3@I5P5p.7&-+9^7/tL4q#=IsW;dS4)$\"IQV?!.e:&gCU5lY!fZi>.Jh>\\u*f`(aI;?1,*QiH4J560.3"
    "4TN1qErI`mJH5*;Erd<`U&Oie/-#hRIfIms*<:0]N;j+_K`J.QhZ\"#b!rrQ+,QE;or;^:+,65IW=9.1W^]6Lt*rmklK)kWG4og]F"
    "JH!Xj*!(`m1&s02fDitmF9#&9I/l5,B)kF%A-8n4/c`TccMglFT)bVdeGguud/V)eFoC_.huH.F1BH>4rVksYD?0,)&ch\"n^]'Z%"
    "p](-j[f9P0>Q&.4.fbP/lMe-hTE347OoHC$[f?U3rVnt\\NrZ?_pAbg,If`+=i;qj:g&IH>=oX'RfDc`j;?+i>,lT%g\\,_KhGlY\\\\"
    "=p,rJ8-'A(`r9KKMZKIN>lP05;uQq$C&t75q>b\")K`2_fSc9N,q>Z'HD#YmaLArt.blIeDXT&k4_>fi$9*!!2l2n3i!<I9@0E@dH"
    "r;Rf9BE1s1aT'rm&-#l7[/d-*DZ;9gD>fFnE;p%A)#XR;DZFbVRf52F$NKPo`;gtZ*WOUg]DoeL=o[pjQ2a5Rb5KZd>l\\^AquG(B"
    "[f%BMo)D#V9)aSGEW8N0I/jZU2ZSC.C&bUAG5i'P>la*f8cZ'p@KG-];?2m[^&GS@>6'HYqZ!&b#Q[9mo)CrShZ\"2g<W5hqnG]`n"
    "a8h_10E+KAs8@cR5ltKr])X8[EWPn6a8[@boD^$8Sc>hj_#H@o2?5'(CB0(g63,sDe,QBHHiR=M*!#(#>l`pdKE\"OF9*\"S`5Q?cD"
    "K`3Y*-NP1ek5IgLT`Dn.^&Y&2J,ns::]R3ibl=R?@K1ZRh#8o*@/m5+o)CfPnGo3]8H0P-\"T[0S])^[e^&L+nQN6LTJH%M-0*'W("
    "E;seUJH'Qf9E7ceFoYnMc2S@T*WPg4ao?,V\"99GB9*!!3MZ3eZjo1AAkPo)n-iZ4+W;a1(`;nNiU&]<9JH0`mG5o\\`.0&E0ir9ns"
    "TE,#mL]Lf^SGl:bD?0S5Y5i/6VuItA497>?N<*/]=o`7:TDeH`gAe>Ve,R;bB)hf2Hi,MtFo^h-:'#/3')uJA(][>3hu>qBqZ$?m"
    "3WH,ZT)VL`_#?4kcMp!,GlK/kq>dAlErX8[F9(k1/H@7$X8k0WS,^k8L]C]\\4p#'j,6@K;N;s%\\f`-U)3WRh4)#aX<g&O586ia(`"
    "j8u(Ui;K#B[Ju-`r;\\;IdJi>0WW'+%AcTaK+p+hF.fQ^RN<&8DFoMgKG5rN^a8\\d3KE(K@Z2ZNYHiPGm<W<m9=omjd8H7TI=oa6V"
    "l2UV\\f)IK(5Q?oH/-*EaC&hB:W;\\CK\"oeT']DkY.E;rE.g&3c*(')Y[j8\\?Cf)cijrVs_6g]&`'5l_Z#,6/GYg&LdG3rg#rc2Zu,"
    "g]&Arli/=41]Yl%#ls]!+TU6rl2Mt.*WQcP*rn2!+935Yq#:Nu)ZTj<\"oo/6\"TV-poD]a0$39Ppe,St<o)IkPp&>!ljo6+sqZ\"Y:"
    "f`0q1'*.G\"mJl2Go`#0spAZH>*rm;]+TZH\\<WEC+*<6NJ63#F6;#ms&GlT`%$NLe>\"9?dJO8ml3.fkG+\"9/?$k5U&6-3#b$+okOA"
    "^B\"'1kl\"<W&-99?XT+Odi;\\W6*rp`i4TP-SmJfr_eGoFG\"914YDZN!$.f_p:Mu`\\R*!$<FXoA_-$3Ck@eGj1^>6*.P:]T>N0E@L@"
    "M#SY\"qYf4Lj8X#tIK9'A0E:A<%0.IM`;f$\"/-/TLec5UJqu>CMG5lacHN:GQ0`YS^Z2Q<T^Af5T63%#dFTCM&5laa_K`?&oIK59+"
    "LArM!8,jn93rl8[&cf`H1&rR\":]O2iq#BsbFTQUaGlUS>Q2mTXEWFDbjSt8@LAs@;J,Mb9huEo\\A-!/@DuZ:+OoR6;!WZ'sD#aY="
    "B`Qfc?N;_Y4TC<=r;VcV?3\"U<RfE-^d/OFQP5j/5fDrAY>Q?5R)?;)c!!4tWqu7E3Wr;ttp\\]79(]`Inj8SuVM#\\1h3<3do3W[k5"
    "4opE>O9$*s,lj&*9`TS@f`%<@Jc)8DmJa0edfBpY^AM=;PlE<8_uC&CVuJLUHiGu(d/Q$([f1FLr;KguD?7EL494.95QRGV2#i\")"
    "ciCKPciA[tp&<VDXT-oO_?\"NQhY_a#j8SoTp&H<;<W2+\\kl!dG49$].$ihLOblEb(#Q6FY,lld$3WO1\":&eN\"hu?IQlN&U;Y5gBY"
    "bkuVaaSg#W?N6&cY6\"V%!!&ts\\,N]6i;PV6?i]$_+T>[HfDoRb^&K&OSGji5CB6HpnGK6bN;ojUkQ&d*Er^^iQ2:mhT`8^.V#W[Z"
    "a8h%tbl:lEM#T:6k5RRC0*6t0MuTURWrG?b,QQj($3;=N48sm4U]4U\"M#]70;?@U6d/OCP+omT(!WP.\\CB/qd_Z&$cP5pC>(B=jD"
    "p&I/TAc]CAOT.WHI/jQRMuZu\\/H8lQq#=k)VZ8UTrVnPN\\c?RHC]V9N`;`1*KE\"^HkQ'`EI/k)a'*7=sO8_<D?N?c\"G6+66-3+e]"
    "%KA6c(&S%4>Q:Gtm/b?/e,HcUd/`&'70#:Hp&KgLg&HO%>lGcEOo:RF>Q?kcYQ1Br+TFA#p&9XG!!(=EWrU*=jSusp!<A&Y*rp-W"
    "Q2e;loD_Sc(&ue`)usUNe,S\"ukl<sKf`-m12$.Cj_uF9IE<%9bW;lJg2#r7/h#Ma&mJ\\..T)e6XHNB$)R/jGj/c`fhU&RjfQN+/h"
    "ci-62iW&$>S,eoUEW=8_NWEDcL]F[ZhYpm`-iaVS_Z-G3f)KIbAH,p9(&uJXT`F0RN;mntIK7OjQN&91nbutt>5uhI$361f6iihX"
    "aTC)o0EA9V1B?\\=g]+Y])ZR;JY5OLaiVudU/c^>\"4T/di&chP'`r@[lScB`4\"of)5#QM45DZLRQAcV9!3WT*Y+TNtkD#UC563'j_"
    "ci8Imbl:<8%f]#uMZ.Spf)WVcWr6E,h#K>5MZMc8iW*foD#c-fj8Xu8*WWJHDu_$^,llg%g]'P>$31D5mf*dtjo5MbXT&S,\"T\\)m"
    "h#I9Oci<V:,le2N!!)cnnc/1[o)IVIli68M(B>?R$39Vr!rt=]#QR!fq>^6i+TNegkPrs0#6=5m'*'*S/-,8@o`*nM4TPN^)Z\\^o"
    "oDe%S-ibUpnc&Xj.feQ.cMmnFWrPZj>Q?__f`0A!)?K4(63.5hn,L9)2$\"a!ec3JbU&SBuP5kO]RfKhq63)*,WrV#Vg]0G9E<*3B"
    "$i_dYlMWsJP5skI%KXfSdf2`9mJs<g\"Tc=;CB'h(cMr\"e_uLJOqu<r$,QO&.r;Tk!g])m*C&iMY?iUW8+TRf.'EDYDeGt1#m/QMR"
    "p&>^*p&OL[CB0V\"561BV49FjK.fdHd<W=!<=9(\\g9E=GZDZ=>KbPr\"P6NGpA.KE3DF8d?`/cXc/[f>Cf\\Gr#u#QSZ@qYq!+/-)CD"
    "?i[G2EWOknqu@-*JH,*<:B7Ksec<Mc])H+<iW-7a$NQFlS,j6&!WgmOHN/Hoe,R2_U]C2i1]Isc8cWE(i;[6d+9G+7*WX1ZVuFX8"
    "BE04VnbuAbaT)nPoD]-tWrR,>&cafhErKhS/HD+:GQ7@9!!.?Dk5],p3rgK,PlUX[X9\"UeD#l0ej8TMf])cgMAH5*u`W,]2l2\\0j"
    "JH/CFBE4+nhu;.*\"9H^G2uf'ANrH-\\nc-0\"-3$[>iW.1$-ihcsKE&%Q(&`X_#6<*LJ,oBENrQKd!<=PK^]-Cr=TQhJZN'_\"ZN((."
    "b5TTa=TIaeaoHhj*<3bPHN/`uh#M!d%fl;%;ujE-KE59VNrL+#S,a0%bPpN$>Q7b)>6)tJB)k-r1]J3j]`1S(K)ighQ2c.0;ZG#B"
    "[/b%D]Dl[H\\,VZlNrQ]i/cb)7o)IDC3r]Eb(BApbJH+C(M#L9P'EG'3VuT<f\\Gqlq%fcV1DunMh/caT)k5H8!/cbqO-NVQn]Dj,U"
    "@/tr[\\,a&=*<CQgFT3iko)HK)56,m-B`B\"OLAuJua8c2>g&I'4U&R(PJ,fuVL&^ZB/cZmkbl8+PZ2cBTaT%t6f)M3<T`:8V3WR\\1"
    "<WIOIPlL1N\\GtLe;ul1`'`b?8\"TU(R/c_:>Sc80ZDuY(]OT1jNZiFV9NW4b5aoKli8cXDA0`MCX!s!lOVuUc:JH%>'R/bA1HN$/0"
    "mJiLP/c_=>\\,Z.$\\cBVIQN,tE.feN-ZN%iBbQ\"%30E7L@;#nW9VZ03f@fT[3QiGV9#6#nKir6[nHN2k&\\c<fP63,4/6NH$D\"opge"
    "?N4[<;#OJrh#QO9FoZjh\"94_d<roo3LAtHWrW.]QW;b]Tb5_;:JH\"s8lMoB60*!$mhYp@PRK\"r@huDU7`rN@D>Q5`E7/p-`*ro(9"
    "B)f19CAoU\\j8TAaJ,m@a2ubH0(''3kVZ'NpjoBf0;$$\"`/-'koiW,>E<WM[k'*+d.3<0]mm/DP9C&^X'q>g-fBE0gg<rp\\JT`P/n"
    "IK3:GcN!J8#QP;6k5PM`mJm.be,S_5)$'O5g]-43])NBC-32g##lk)..005El2N:7(]XR:#6=8no`#:!jo5A^gAgsJg]%?UnG`Xl"
    "\"T[T_oD]d1d/VJmqu7T8#65D;'`]uh&HDn5)Z\\Rk3<8.?\"9A#m'EIS$49-`//-,_M_#K2jW;s+%-311KA,d5BG5nH?8,r_l#67^&"
    "iW!s!^]+fEOT1^KMuTUR_uJQm2#i=2V>nO7p&D)n9)n8YL&fd(T)dgMHN+WY?i[;.&--&;pAW57IK,K1h#LFS;ZHLk6N9^Yj8T8_"
    "m/CJpO8lfk+oqcG%f]Q0f)Eno,QMlcj8YYL-NM'bc2W%iT)EI+_Z5;gIfUMh2?;5,56)5pfDh9=,QN]'j8Wcm[/Wo$rr0t<H2i[#"
    "`;lh9)Z_u!RfBeq5610RD?,q$NrN,\\Fo\\iLmf#r^l2Yi)X8g!8QN7?m;?.1-#61Ftr;VTR*<<qU,6?Kt+96iiMu_u?;?2RR*s&,:"
    "cMj75K)U`/1&ig*Q2`iEdf&D/,6'V&FT3Wf1B@RY^AlX]JH)MH5lQZ@SH\"HGV#VqFXoQiK;ZO<,I/o</SGmR0BE&>=7fYdS_uD^r"
    "6ik+'%KHJ/>Q5iG5QDQ!\"90GCOT7*9f)GmQkPu7r\\cMU,2?4?h3<(?+>6#N?9E<'3%KQ\\4+91p3IK<mW4TPN\\r;^+'])NiO4TO.6"
    "MZ7Vo&cp2S8HB+sL]=4NU]564D#XV=70)`SaT&OEjo89Z+9!Md^AqsIErW`NAH\"sr\\cH[IQi8611&u_%CB32jZiK1eI/l&'=oK]I"
    "3rjO+UB'?S_uO*B?N72.C]=S=)?G3c3WLr9aSsEaF9$%UJcLu6j8P2A^&Q+P=9!dMnGYcSqYl-I$3,b[7fWbn=9\"'V`;^bWQ2f;5"
    "OoV$P62ssbNW<Dc&cctPmJhS6NraS-49&@^T)b2XHN%j`huI*`c2cW\"^]>>SY5^'R:B.^%>lZ,Mp\\mqg&HE4>7ffsqAH,I+6N>g?"
    "5QHE:e,Z*@N;mDfrW$[5@K8\"[P5t%O,6=>8ErZ7A:B3!J?3!FoaoM#4+TDoOliG`<+oi_bL&c&je,I#ZTDqpl,6&V_!<-g8/cZag"
    "@f\\UjY6!)O4TT<tF8o&:VZ3q%4TCB?!rqch9E;?uAH7#V2#g)H,694nm/Wj\\0`RF<f`/njQN*!H+okXDAcD/unGZbo>6*gb&ccVG"
    "JcH5[7K5FKO8g*u!WZ1\"('(<6>6(c)%fjBFOoE2s.fa5_N<$NhYlN)KhYua=VuMAKaT*[gnc'^2YQ-$MC]:+0bl8CXR/[No!!)-\\"
    "c2[M;)ZWS4#QX,hp&EeHf`0Y)(]aC3!!)fojo=oO\"T\\8rkPrF!mf25F/HG5=n,EIilMidCkl1ed3<8aP)#uGm\"998=jT!$qp]'ga"
    "\"ono/$32(Hi;_O2/-$dm'EA79p&>R''`d7nmf2\\SbPrgf8H:gP,lSAUl2b]$a8U_nlMR[`AH/A(63,.-V#EXZ_#WHoU&U_anG[A,"
    "<rff29)tF[9E2*o&co$4RK,VQH2r3jZ2aUuaT&.<-3%?PSH*O-nc(!<g&Hd,K)hVH@/R,,q#\"(k2unR2Q2VKuZ2Uj)KE1fI:&m0O"
    "df]@Ep&@beOT2Tc+97)q_Z!..6iL<j\"oq?t>6;G;AH+joBE2NB70'mu1B/<n70(j;[Ju9eR/R*d!WXMH+oaG$f)YCAr;Y[S,le\\\\"
    "dJf\"$QiI6hj8TDcMZ2W8:]JlC2uU_q-2nSX:]PV<B)gumM?!_YMZ8A02?2J4L]VDn2urjVd/FIS3!%\\32ub0(o)XmOU&Xfd])T&8"
    "=8r@%EWP5$G5t88*<=do&-/C'H2d\",@K7&@<r\\$WT`@CZV>`d\\YQ(9qZ2jk&jT%.</H@-u_#Q1ifD\\JD3!%\\2^&G89T`8d-*ruQG"
    ";#gOp,lkscSH4ED')o]Hp\\oF<OoI$5k5H\"n@fSRjBE-*PF9839b5W.UDZCs\\p]9sbCB38l/cZjln,JXQ$io,^T)V4[5l^la7/pQm"
    "$3:A3@0'+'2ZG]:#QXl(AcMW,#Q]&KZ2[MtJGp,\\L]A\"eT`6nMQiI9i,lk=QSc;C_7f_QKKE-o1<<1bQ1BA-iN<\"J/*<G@&NrW#X"
    "nGYBK3<&LLZiE5h.foVL$3@F3Mu\\>,K)`4YFT9bi.fe6$s8PRhEWLdlSH$_2ir98``W8d6VZ7S8QiJrC+TPgJX8c?&FoN-V>QD24"
    "5ln@n@f`b4g]#\"hlMm[[W;pQ2HNEO7A-!eQVuMMO0ETGu$ND4J\\H$=CP5ehfbl=76:B6CUGlP\\^HN,2iRfNBdC]Hd%?2ue\\mf#$C"
    ")$%5I&HIml^]%@8\"ok\\)Rf4E/-if8-8cV-UgAf_(./m'CCB)3Ol2N^BG5gP&RfFB,3<.M.Q2k%fFTE9X+TGdK#lmTt<r_sqc2cJr"
    "_Ynl_qu7c=oDeagqu>dX$NL/,qYpa\"8c\\2W-33W:f)HQerr;Wjp](0k)up-Bci<qC*WQ3@#66O[mf3+_r;ZKj-3-:2\"9AE#$NU2+"
    "f)O_/p]!ne_Z.IPrVu6ae,SP0!<=&=*rs%Tkl:MZo)Asqk5PYdjo5D_#65D;'*&7;h>VEpMuRkuh#Dj(qYb%-8H@QE2ZF!^7KDcR"
    "fDc-W63(0hc2S.N?3'Qs49$E'UAo66\"9FJ^gAcs.8-#dl=T?tQb5_J@:&kq-WrT!pJH-em>l[Y#;u[1'%fdOJ\"TE*8OT#djbl5ui"
    "iVjMl@K<8&j8YhVn,L6*f)VrQ5Q4@Vp\\s+N^&V(3'EBQ]gAeAXA,l9(CB*`%^Aq75kPtVaX8kcj63!GS7/sLm1B0uJSH\"KH_>afB"
    "JH3.ZN;nM/*WXLb:]N!Hp\\oXBHiXEN/c^P(X8\\^k`;nfr('4@5=TK<<BE3bdI/c2,#6556J,`sX&d\"$kM?%/e(]R82ir6.[HN;n&"
    "JcG!92ZYl;C&gHt)ZT1(kPeZc@K6B.1B4ud0*1D>^]1Y@JH)tV+olQ]p&B(5=9'`JeH\"\"qZMm2h@K5Qm`rFcm3WTrpbQ#T_[/a>0"
    "NW1a4\\,b@aU]=g%4olAu-3&MoMZ;W7o`$!5Z2cKXKE1<;gAfY'D#Kt(AH?HE$i`Ts5lJ+iKE+LB/-'Vi\\GbOijT&il^],5S?iX4/"
    "h#AMt;Z7a:qu$j%W;htZ[fDZkYQ5R?@/n7F1B5Jsc2B?r.KIHfU&_CsG6!R%=olG<I/SZs0`9/p2?3m\\:&cU@!s#n3ZN!,k$NFZ;"
    "r;o:eQiPtA0)q:=p&:*R\"9=M`@K?$#0)m!oQ2jVYU]0odQN6UVAcT:>8cGjmP5dTDEW/Z5'EHJZ!ro8\")up!>G5nH>Rf4Z76NBOT"
    "7f^'uN;o%AO9+;>_uB*'W;epZ56\".RX8g?A\\cB,;/H<0ZlMtu(494LC4oeO^*Wi>@)Z]^6&c`IC&c`4<#QX>nkPt,Q*WR,Zd/Ul\\"
    ")ZV8dlMhe's8Vin+ohTC#ll4N3rfTf\"on])-NNW8i;`KMkPlt2#ls]!p]('h$39Sqp&?WEo`%qldf10b0*&`d(]YuboDeUcl2MIu"
    "!<CXLir9>c#6=`&*WR;_j8\\';[/]=g2?93Gnc+gQ^]<d%?Mt]@ec/PIirC/$nc!G+IfO]nHiR%Ep&AJ&R/dKm!rjSFb5F-s*WN)<"
    "!WT_2RfDjVKDndM>6+[&oDLlQ@0'\"$<WIdR49-o57/nP4:&fM>@fX=E^],ncqYo\"EV#X9k`;fl9GlpY=dJi;-k5\\ojDud-A!s#q4"
    "0`]i+[f;']Yl<GYE;u^5Ac=ppo)G6\\GQ7^E?iJ(G\"or37c2^]?Jc>':jo9f/j8\\HE3rmV+0E>2Tbl>EY0`Nm,1&s-2ec*ho_uBN4"
    "^]3Epm/T-GI/Tc=\"9C4V('%;6ciEJ6QN02M_#V^YU]5N;MuDW6Q2p^ZFTA*7\"p$O[MYnIo0`XfG6NG1-,5q06U&X6S^]%L=9`N!2"
    "\\c7Kc\\,J8b-38#b<W=-?FT7=#Y5kO$#l`HWnGb$>4TN=s!!'A)K)]'VQ3\"]!\\cGt6hY^LU-3;]t/-*]iir:>)D#Zg%n,ECe+TFP("
    "Ac[D]6N>(,+9/;?/H:V/j8?Fd\"TDp5rVjb9NW@&tc2?#lVuT`r4of?tqu2BR;?15,\\,[?HK`j=5Q2n#dVZ9-drVs\\40E@jJ0*&<Z"
    "@K1!;FStS-ec*;a$N]5ad/Vf\"D>W)fc2MMZ$NUD3:&Z[CZi29Mr;aq=:AuC;VZLT5,le&Jkl:/Po)Adl!!\"JK*rnG(&-*RJ'EB3T"
    "/-$Id.KK,@p]($gmf28G$312/1&rHt%KP_mrr3o;s8TS.gAh3Q1]S?mnGg]3!<Dfm#65)21][:Mn,MtY%0-h;q>YF7&ca!RrVt7E"
    "l2MV$p&>^+`rGE*:&sSZdJrP4#QU.i<<(eR[/Zm$2?81,V#XNr@/t]UPQ'J?#QP\\AC&fFXjT\"9?\?N;PU\\c=elK)gr4p\\lK==T?5;"
    "A,m/@DZH7,jT'u6kl4Z`)uqbpr;S&Ch>kRq=o^bdYQ.l,AH=XgC]FnEN<#%?E<,M.N;rDI?iO@1@/b'EaT'ZfWW7hShuDI3N;s(^"
    "4oj78dJp!@^B!3lP5ob*KE),SSc:;B,6/5T^&S`GV>oWVL]Cf])?9sAl2CbbK`Glgk5H1tp&?6:ci8n'/c[R*F8nB&1]U/Km/H\\Y"
    "_Yqm^G5dC!bQ%>;aT!7\\$in?J4950W+TS29oD\\pnao9fhQ2fD7q#9@RQN1n&Nr](V499X*BE3,SW;l_p#6@Er,lb\"G4TKg08cY@^"
    "fDdW+ErVa3-3\"tb'`chbNW60^CB*i(\\c>S-q#FS!k5]u2k5_\"P\\H%Hcc2aR<QN,82U&Pu2EW@3^OT8_g*<3\\N-NGFnWW\"jU;ZI+)"
    "eGo1@(]X[=\"p\"W%m/Ib\"(BF=3rVtFJ,lmW<\\c39B&cg,Tmf*t$q#B[[jSp\\0qZ\"k@'*&F@\"T\\K#+oo@Wjo5Mb!!!'#$39>j!rt1Y"
    "$NTo#1][.I*rspm'*&F@+TNqk3<6Dc!rsMFn,MnWqu>US.0)O3!!)]l$ioo!#6=GsZMuNV;?5DN('%tI\\c4;^QiMj@;#au)h#ET:"
    "QiR*b)ur\\5o)HT-5QGO!ci5Nr\"9EH@B`T1QJH$2\\S,[j7GlQ_%o)PikT`7=X<rddNF8u1=X8e@_df?`S\"oqL\"hZ-aY]Dq0r%05Sl"
    ")$&OpY5cH?\?N@&)M>pTV;#\\lBl2RFV\"oruM'EBH[ec.r:J,jWjT`Fid+9AD>Erk>#$iauC.fZIHD?'D1=odXadf@&[)$*b;RK1Y4"
    "7f`Db^&LP$f)JqTmf!@jM?*VU:B3QY$NMCOci6N8.fY;(5lZiC.KN<EG5kJ@^&O8s>Q;G<%KD%ZQ2ke%2?/I3\"p\"K!.0/c8s8Nr:"
    "%KJ?d,QRK:mf2MN)?B:,c2[>6('#$KmJlMPn,F1(%05Ae/-$(Yp&?iK;#p.d(BF71.0(=frVn)B)$'O5)?BO3'EBifqu7B263-`Z"
    "*rl]LpAY<sk5Qq3mJko?2ZOTn-NN6-#64c)lMhV\"*<>F*V#DJ8WrF\"=kPe]eC]M3Kc2]X$:B:.gR/`o\\$NPk\\cMkZ[0ELkGp]%r+"
    ",lo.h:&h^(:&uR=kl1,P6ib1*:B@?nJ,sTgBDqr3ZiOJ4N;m5a7faq9;#sMn8c\\kiec9:]`rN+>%KKE-HiP`!XoCfh6i`t^g&LjI"
    "j8YMH'*&==0)u1V*rts5nG`Xlnc'j70E<?u\\,REJlMhOu2?4Hlir9Pi\"TSQ''*.Y(-NGCl/-,>Bs8OtW!W`9#7f_QK.f]eSq>ViC"
    "\"ooM@rVu*]\"oo#2$ihm[/HEllrr;Zkmf*q##64i+%KQ/$h>dNT6N@Pq'EB?X-NL4IpAY[($38'F/HG8>.0/c8pAasg#lr]Zq>V*."
    "$ioDho)AppqYqrDn,EXn\"TTeJ(]XU;0ECSA)?;o#gA`](&-2+th>b7inGf`mhuDC0.ffGGqYqN8'*._*q#<e`&cghhrr;He%06A,"
    "l2T-1&HF!T1'$kE\"TT>=ci<_=mJf`X,lm0/q#A;4;ZIp?!W_oneGnM-(B>?R)Z[_S!!(LJ+93Ye%ff*\"ec5.=mJe1,*WY@&)Z]p<"
    "irAKI,66Ku+oqZCoD]U,n,N(\\qu6j#!W_`il2OEWrVn_Tnc/:^s8U:Bm/R\"`,67W@mJkc;\"9AE#$io>fm/Qq^mJm1cjo6\"p$38r_"
    "mf+.)p&EbG/cb2:!rrW-0*)\"Oqu>IO8H98$li.4j3<0<b+TMfK#QPbCo)BC(bQ$l-!!(jTq>VE763%Jqg]-O<m/IXtj8[p7i;``T"
    "h>]51%04EJ*!$!<pAa:TiVru[&HH5>&-*LH*rlEDk5PM`oD^`LhZ)U8r;Q`s$NU#&b5W:Y3WKZj)ZUiX'`]T]!<=MJh>]//!!)cn"
    "mf*Rn+TO.qrVml<]Dq[+$igY8rr3r<+TN)S&HE[KlMpDS%fch7\"98E%q#B.L4ojmJq#:X#,60J!i;WiY#lsl&o`+%QoDdMD-ij)C"
    "r;S#Bl2U,Mjo<O(%flY08cUIDir:J.$ip5*%0-t?p]'FV*WQ0?p\\u04#lrKT/H@4\"mJjNm\"p\"K!jSoA`bl8mfq#:U\"h>d$F+92ZI"
    "c2S4QlMhS!,lmfA\"op+Q!<>7_n,F\"#r;Qm\"70)lX_>iTr#lla]s8N`4%fd(>nc/1[g&LL?oDeC]#65qJ%0-\\7*rt-s(BDPVh#HpE"
    "gA`5prr:^PjSpJ*!rtdjirAWM[f73F#QXGqbQ$r/*rm/Y(]Z/gm/I[ul2Mh*-3,Fo%KP#Y(')DT#lkG8T`5l0*<6<Ek5Q(p.0.Wm"
    "#lsc#-320f&c`FBoDcT*#lsGohu>tBrVm$$'*&==li6)Hp&@2U\"99/:$in'B\"T[H[$ih^V*rs1Xp]'=S-3+&H$31),k5XE?h#@EU"
    "q#C!dl2M\\&(]a(*.KI`nlMh@p\"ootMhZ!]Y\"9>Y*dJll?(]a4.%KI1C'*/(4\\GmHI0*(A=li6q`pAa%McMuc$)ZU`U`;f$#!!!`6"
    "k5XQCkl:S\\q>VW=$igA0g],h(!rr?%&-*OI%fe'ZpA`eF-NG4gnG`Oio`*)61][\"E&-2V-!!(sWs8NQ/m/ICmm/Qn]*!#:(aT!.Y"
    "70)3E1'$eC/H?Ufo`$*8s8O&=fDkaJ+TUU'l2M:p#6=>p+TO.qkPlh.m/Q#D(]a(*'*/%3;?.C2s8VZi!!!9)o`*hK5QD]&pAZ*4"
    "6NH6J0E<6r!s$RFqu?Bis8V<_p&FU_nc.MHf)H`jj8TMf'*&sO+op$j$31e@%KPSiq#:X#r;YaU8c\\M`!!!E-&-2_0-33Q8iVs#\\"
    "l2NsJ$NL2-jo>>[lMpk`h#@]]%ff#urr<#u-NF;Mf)GgPl2U)L3<8[Nm/QAN.KBYQli6e\\l2NdE%fdLJ!W_'Vp&Fac&caZekPtP]"
    "q>UKr!rsVIrr3!!nc&mqq>]d\\fDkC@li.Uu#QP)0&c`UGo`$B@(')_]q>]^ZmJd.d'EAL@;udO2pA`hG!W`,tl2Ltghu=Po4TP*R"
    "#QX)g)ZUWRkl:GX2ujcqli.=m#6=T\"c2[D8lMiU>r;Y%A!WX#:qu8q^$NNKn)ZU*C!<>+[)up3Do`#6ujo7LE_>b&H,6/bbirA*>"
    "q>^!b!WYgm'`dk*/-$IdjSono+oq05\"p!EX*WQBE'*->Xjo5\\g'EA::&-1Ga%fk>`qu6p%[Jq3HqYqW;iVs2a<r`F)pAY3p\"ooPA"
    "mJlt]i;X>g3WKcm!!\"ML'*.Y(dJq8e$NL>1rVtgU\"98r4#6:h)f`0\\*(BFF6*rtp4gAgsJ'EHqg'EB-R(]Z)e2ZQ)C('+%-m/IUs"
    "ci<)+kl:>Uq>U^#$39VrbQ%#1p]&qHf`(sP9)oS)l2T]AiVs&]\"T[9V$395g&chV)!<<E+'`]!Lkl1Y`n,MVO!<E-!,lmN9p&>^+"
    "!<<l8\"T\\Q%q#:U\"*<?!:$31;2qu6s&mf*Rn_#O30mf*=gg].*Lq>V93^&Rm-hu=;h'*._*g&DE[9`X/P)Z\\Li8,tXM*<6*?f`+5;"
    "rr4/B.0)U5o)JXf0E;.Sf`)0Vb5\\mLg]-jE$NM(F)Z]O1$31S:'*&@>&c`@@!rsDC$NMXVmJm1cr;SYTs8N-#+oiV`0`W!iqu?!^"
    "$ign?\"9?C?('*=n5laRY%0/Hi\"ooM@'*.J##lkV=jSo>_Zi:@4Zi=>3pAYI\"0`W?s8HA&Uci=\"Ej8U%u'*&\"4-iil=rr:XNWrMSg"
    "/-,/=$NLh?)ZUTQ-33W:q>V!+5QK:52?5'(0`^hFrr30&rVmE/WW*2'!!)*[$31Y<qu7**n,F=,pAYm.hZ)g>('+=5_#LkCqu70,"
    "%04]Rs8P7_q#B%I)Z].&!rt+WkPl:tm/Qk\\o)I>Aao<.Wnc.>C\"TU4Vn,M;F-ihTnqZ#OS'`^2n$NT\\rqu7oA*<7,\\/-#tV1'%+L"
    "g]-sHp\\uoIp\\uN>+opa)\"p!of)upEJiVsnu-3+PV%fl\"s\\,WB+mJe4-\"oo,5nGh&=mJe[:gAg@9,lksb\"9A2r#65;8f)Nkl%KImW"
    "%0-V5p&>a,i;X5dr;RE1!!)fo3rn1<)#sX:pAajdir@p9rVm$$(B>NW\"98o3+oq'2f)H0Z$39)c'EA.6s8OAF'*(#mmf*as'*&F@"
    "-NFq_'`^Dthu=buiVshs#ls)e\"oo/6jSp+un,G*B2#nHn&cgG]*WRPf)Z[8F!<<H,&chk0;ud\"#V#MM:mJl\\Up\\ulHm/I.f3ro3Y"
    "pAa.PcMnd_q>U^#)Z]O1h#HI8g&DE[0`V=V!W^aMg&DBZ%0/$]p&>^+$31S:ir8uYhuE0FlMh(h)ZVSm.fei6aoDA?%KJNi70\"G1"
    "oD]F'qYq--m/I7i&caB]p]'IW.KK5CgA`/npAY0o'EB`c+9:d.!<=&=56/Ftn,F\"#q#:<o*rmhl,65IX'EA^FrVu!Zmf*q#!!\"/B"
    "mf1Z6\"99;>0`XcF,67*1!<<?)f)PLEnGhtW('\"X@f)H<^&HFWf)?A^qlMh+i)ZTj<p]'=S3WK?al2M\"h('#*Mq>VuGgAgI<p]'se"
    "hZ$4Krr;6_s8UUK)#tHQ\"ooSB-33c>2?<IN\"TUXb!<=)>'*&gK\"TTG@f)HTf!s%rm&HKfMqu73-0*(,6!W`9#huDm>o)IhOo`+^d"
    "ir9ep&ch_,'*.q0p\\t?rlMpGT0`Wd*b5X'o#lkJ9*WY$rh#I'I+TUj.e,TIJrVu'\\q#C$e'EIFumJe+*lMpna*<<qUf`)!QdJrq?"
    "rVmr>`r?/ArVtLL56)N#p&>U(_uD:g!!)rs2#u&(+92TGdJkKm&HFfk\"9:\"Rrr4AHqZ$$acN!D6_#G&J$NL/,d/W\\:h#A,imf*n\""
    "*<=al1'$&.cMn[\\!!(XNpAaaaqu>IOqu7rBo)JXfn,F7*'EH/Q(BEUtgAf+kb5_)5b5_;;s8U%;pAZE=%flY0*<=:_rr3E-f)I6#"
    "jo6(r%fdpV\"TT8;kl:)NcMnd_r;Rl>\"9@lir;Qp#\"TYY(li.\\\"/HGhNq>]4L$NLP7)$'X8+TMWFbQ$#jo)J:\\l2U\\],QJhbp&Fmg"
    "o`$6<o`#X+i;Xo\"2urOLo)E5#\"9@cfr;RT6*rt0to)IMFjo>;Z!<CaOq#;W?o`#C$rVm-'&-2;$#QP54&HEjP49,`h#QP;6\"oo58"
    "l2T02h#A#f)#u#anGgf6i;_^7!rrf2hZ!o_qYq<2#lsr(p&FO]ir9epn,MGJ^&K/S&-2D')?:ENp&?NB!s%QboDdGBp](!f.f]eS"
    "\"992;%0.:Hf`*T)nGi%Y+opa)#QQpd.KK)?+ohTCcN!A5nc(6BnGap;'*&mMe,T(?q#:d'g&LC<#6=8nq>]m_#QW?Rbl?`'&ca0W"
    "p&>3r\"T[Q^p&Fsin,MYP7fWPi$iobr2ukW4ec4q7,QR32m/I%c)Z[nXkPt5T%fe*[FTBSa&-%.W:]O&dci0..0*)F[7f[Q/7KShS"
    "-i[$B9)on-g](=S9`F8VIK(Jkh>Ob^g]$L;NW48%j8ZCbjT\"rQr;H]r?N(63+TF\\,BE-K^L]A%g<WBB(^]/$KP5c9s<rq1ZPlD$g"
    "[/7N8W;r(]ErV*tL&MhhgAm3456$lIMZ:?hM>uf?UB%=p4TWt2e,X:`hZ$OS2ZV2(X8gEDW<&Ig>5sQ]62j1M,65LY`W49_aT!pp"
    "9)tI^P5ft25lf@6=8uY-?N780!<?.\"'``%LkPq=WN;kd9qu5LQTE+cflMVFt!W\\tqA,nFdmJfcYO8o[hf)OD&,lh<Qao7\"p@K8Ul"
    "D?/#`9E6491&k2Q2?@Xp$NKJmk5ZP(hZ$LSX8sUISH8Kc:B3QY632*+ci1r`TDr'ogAmWAli0-K2#aTWL]E;3JH4m6=T>?\"@fMtu"
    "%0.CL(]a@1rVq!>O9(4>JH-Dcf)K^h]E%s2)?\?'&jT#/XU]@1llMdRX%K7sW/HEln*ro19;u^P8\"p&TCb5SgJ>R/7H*r63DXT.Sc"
    "(AlG[o)>on0E6.t@K1rW\\Glj<L]>*foDre12[4:(IK0KN*s@r10`\\rf[/VZVSH4!82ZO`r<W_gl:B<o^TDrU(JH:H(&-53\"pAPF!"
    "<WI.?#QRU$df3)Air:J-63)!+r;NSmhu>501'*pFN;inV=9XugK_tfLr;ZNkSGbYQAcE5=a8^Mf%KC8A_uF]UbPsX&0`e?Vg];j,"
    "CB2ia/HSZIkl1tj5l`eCQ3#;15le.gQiG2,)Z__mq#<#Ij8SBDjSl7]nGiUil2W^B*rt:$bPuJZDZEu?^]\"Q?]E!`e;ZNHk&HKQF"
    "?N90f8-$O,pA?KB:B6IVlMFie;uc@eE<%BdXoIqj>lT'Le,VQ0q#C0ir;[?.^AhI=2#t8hCB%-2&HK6=[f;6aZN&>Pm/C>mWrUlQ"
    "0`[C9V#XTt&cach_Z)[tWrT't7fRr:%fs<C@fSCe#QdNsjSs6%a8]oRli>Z:k5U)7_Z(,HXoI_eT`>o03W5$=oDlf/qu:@09)hll"
    ",6\"D<&-+!Sh#DKrV#Q#H/c`$Rc2VJXq#BLU8,ufm,ll0hirDIHec/;AEW3!<c2U34k5Zt3lMoiBg]42O*<>d4&cYf14T:-:P5tX`"
    "E<%fr+TTO^jo:eK\\H&&t)#qSTR/WEQb5]6W.076bpAbI#/-*oq-30tD>Q:&j(B5*Mb5^o1=oWI@49(iM9)^1;QN*WZ8cV?]%0)\"^"
    "#QQse!<>pq5ln(e[fBV4YQ+t1df4ark5SfhZN!>l?3'0gK`LTDE;oG,GlUtEPl-C=lMmUX4ogH=JcBZgd/L*G?N<UpTDO]MjSnHE"
    "6N(0kL&gfE+ojk.])N<>Y5]19\\cB)9U&Go1SH6(r4TND\"H3+6NXT(6[`W0uXYlIl)V>oKRSH&Kh&HQkLmJpAh'EPWADZFq[2un\"\""
    "AH3\\MV#\\sENrQcj;?+!$#Q92QNW8SJW;i7e$37%*IK+<ecN'@2NVj+_pA`S@bPfE\\3<,6DaT*aiV#VnA`W,$!@fRMJIK+Nm@KWA*"
    "=9&F'_?3F3nGa.%huJH2,loXtE<!HJ3<75(6NMK4nbs^36NW/F)Z\\puIK+-`?i[G2eGnY1-2fq(.06OMiVfPPM?*YUmJl8I])W3>"
    ",lgaA3<JdO>lOj+WrNt:2#f3/C&_TAdf9.Bc2M)MKE2hi%fcS-AH(3[L&Y?WT`@U`<<+-A!<W#qQ2c^A+9+V*)?<e=ir>DI6i^ft"
    "2uq>)B`ZfbHiAKn+TUX)qu;KQb5Y6;ZN'%bm/Em^XoF.Unc/dmM?)W8_#N3jO8u<[56\"L\\[f8#\\N;iqZ<WC#>(B=F8ZMtjEM#V#c"
    "%01nY(B>?QFoa;sF8tD'2?:&_9E2m0oDb!SB)bC%hYZ:3T)\\Zdj8_4@N<,^QeH!SgdJs:J_Z..H2$!UUFo^_**ro\"6q>ie]2?5!&"
    "q#A21*rn.u2unF-\"99PEq#?-K)?:r\\=T;\\-h#Ob\\A,qAbAcTmO\\,]J,D?'Y9OoJD\\XoQB>=oUS`3W9coX8OgS8cNE'VuKft2?4Qp"
    "p&OU\\@fRML_#J$I=95c-JH*Ld4T>QbYPk*m0EAW_\"9?(6WW5NhUA[=W+ofLZ%KA?ej8YYMOoSS_H2qCS@K0a8SH.^MD#Qs)k5GJa"
    "7K+h<RK7L1klCAU:]@NtRfL5(f`6!jir<Nh+9?Ta,QJ;SBE9F\\OoU%5C]N)e])[<Z(]P<P7fOV3;#sAjK)YrRe,V$!p]%Jt:]P)-"
    "7f`PgN;t+%GlU,0b5O0rk56t72ZF]qs8T2#9)h!R)$$W9QN1=kh>\\DoCB/8P[K\"ALaSg_l*ru'7l2]lD$N<9jW;sm:4T?N'_>oMo"
    "<<0B**<D3%gAe_`BE'F_%KX!;pAVE!;ZPDM#loMV;?3fsB`P46;usT2df0OP!s!*9aoAICDuP7dh#NK8a8a-Y=TC;Y;#iQUf`0.q"
    "rVoXli;WiY:B/!,g&MZa9)f4u2un[5+okUBjT#tp.f^(\\2uq)#EWBDF9*,e.b5ZG]Q2m?RC&jP!l2Q>7C&m>o@fSIiliDe=O9(.;"
    "=ob/oVZ1l?GlX]@@K7MO,ll0hAcH`MZMm>n4TNY(9)f;\",63/k$37.,1B8'gNW>FG@fL*ARK##A4oYukli4Wu,Q6L\"@fW8(q>fm^"
    "K)T3ZR/[g!K`FC>8H:dOZN.N9hu@fu\"U,A9Er[Wg%fdsVkl3I>VuP*C])W!8%KJco`r<UN_#PqbPlF2P,l^O=;?<Qm8HHs7NrO\"t"
    "k5f#iqu<SoAcO[gWrCWLV#]9NMZ;*(4om#3.K9_T]`9S_'EE1S`rCYj2uu>Gg]%W^H3!gAT`6JB'*-YaJGX$[PQ9_A5l\\\\$^A`id"
    "@K*>.6it@._uRaTVu9j\"rVsS2d/V_u:&f&0\"TU(R)#ZJq`W(&]KE&mj!Wbso.K\\`3MZ0^V@K0a7_u;Cl;#b81)?6o@YQ([(li9f]"
    "rr>^nW;mG.dJmSS,62ugXSoL+li(/gq#;rIhZ0h[_>cn'#QG86YQ&D=ir;4EqZ\">0Sc5PecN*&)pAg$M56;Q#KDs'n^&O/n(]mJ4"
    "=T?qOe,TIJj8Y_OBE&MBgAa;9V>f`Zdf2r>l2M1mK)^W,CB'4mIfCktDubmtZ2i_]ec66\\(''9oD#\\JSh>M$fm/MD4$ND4L+94_-"
    "JcM,:ec07]?iWq%5QG^&RK-%]DuTh<li(#eL&esg[K%r[p&7)R)?@5GdJd2IcMp!,S,^G-'*#QCA-#X07/u-D4922WaT#fNCB$-j"
    "df6-C2ZH2GdJn.b8-%?CFT<0WS,`iq=9)8#(BGESdf,m>8-!K,H2u7kD?!K5mJh&([/X_<-NJ2fe,]1AEWC[jZi:O9q>XCo?iQ#a"
    "A,s1>?2h2162sa]r;mQ24oiJ\"#ljl%&H3FFAH'@DZ2hlEZiJPTOT0%q!s$:=]`7p19E=>Wnc6,p;uh[R;#l.H&cofJ+ohfI0`WL\""
    "6ND]<!W1UN3rkZKK`53UFTAfL>lag%mJ\\pAQN)L81&c:op\\m,P%frO,i;pgp_Z!I61]W(,VuNIk8H:UJ8H=\\Kf`4VD_Z5Dk^Ad6o"
    "=o[1U7K9+_GlSEVQ2f#-3WNak[/di=4TIkMh>cd?KE)ki4TIG@eGj=aqYjh$ErLXj$ij</VZ$Dl5lWM;n,G*B\\cCIbQ2`E9hu>\\:"
    "-iMNq`<)2%[/L@2AH6?C`rMq9>6%_(9`G1o?N7qC(BNe#mJj9g[f?d:5lTaB!!5Uh*W]RJ]DbM)8,i/[:&hs,496H%OT<N'IfGo<"
    "-3'A5FoPtP$itqZ,QNW#@K4ON!WXGE<<)=biW#tZ\"p!*MDu^4Fdf3SRMuKINXoK4;m/Ih$\"ot\"iQ2fD7=oRggi;Yk>-NGUq^Aph,"
    "rr4>GH3!^=[K)fte,EPP2ZTcUNW14'L]6Z>(]_MSk5QP((]T9j.0&u>^]\"rJ*!\"gp7/rMP^Ae]DH2^\\A^B\"*/k5Q(o;#mKmB)P*t"
    "VuOj=rr23^AcFOcM?)91D?(7Jd/Qi@kPo>t@/nXS3;tf91'$kDGl]i(lMi42HiR^X=TH&9(B-/j/-0klf_cfk>lQ\\^huB,HmJlMN"
    "`rFHe4THW%-2ZNu4950WA,SRkX8a:C,lkOX<;hpW/,h^6p&H06iVfYSA,oR-/HAuTquL@/0`Y>V+932YG6!0mi;^:ff`6g/j8b/="
    "5ldYY$ij<-\\G_9b&HH;@kl3UA<ra'=./lC0Erhp20E\"-:7fQ'Z/HC_1.0'_T:&i$0q>ZcXW;P$C?3!RtWr2u$d/I#EC]I!+7fR#u"
    "q>f[VWW!,!nboBbncHE&*<8S0bQ0g+8H>XgZ2[Dr:]V(*&-\"iq\\H33Akl3@:C]RZ;W;q/BKE%tOB`A)5*roID_>cLqNrehQj8f&U"
    "G5o\\a,6704$N`m\"&cb#p&HI4UnGj(\"GlQ\\$YlD*2li+0idf!t^EWPe5-iTe=@f?</DZDj!_u0Q9B`DQAbl>9Tp]94N4oeL\\M>q\\u"
    "!!#mrbl=@:JH+X2qZ-*cT)bA\\_ZC&Cb5I.rFT>nPqZ\"\\;D?.EMlMjZ\\-iaAM0`X97:B7p)jSg/#nGX=+AH-NGQN'VY3<'rugAV<W"
    ";?5,Fq#<>TNrW#VfDd)tTDrd0\"92U+5le:lFT5bL0`Wm-X8`%t>lQV]!<=;CNWA_O2ZMP4c2aI:'`c,Na8aNdjo8fkg&>Ua]`0&S"
    "h>a\\YM#V/gB)e\"o@fa.@IfO-^)uq&]UAo`AZ2hH7jo;jk>lP<6#llpa\"TIljd/P6i'EBif9``65.KRBc$NN0eW;t`Q1B=0Kn,Ci;"
    "3WBEc#698RRfDOL!!%*>!W^@A%fdFH`;[dV]Dp1WB`EkgFT@j10*80R/-+`0`;^#B9`TbFR/_7.QN3BPh#1U\\3WM8@Q2oqDb5[.q"
    "V#U)dD#aqB2ujQkg\\qlej8Id8SH*j7WW0^5f)?loQN,qDq>W>RO8u<[\"TVC!kPn!NOTPF]jo;@]`rAm9(BD&G*WWGFq#N;Qg&kR["
    "]`7s/3<Xs6h#48RoDbB^!s%9Zo`%Vee,QiV>QUc$L&N\"k(')8OGQ9,m$NP_X9)m$6aT/C@bl2JZL];PtrW#\"]nc6-\"NW9Xk`r:Ab"
    "5Q@__qu7lA[f7-E.0;a7mJijZ1]gbZjSo_j)?>Bj@/uGgZi@`=R/nc<DZSDgXo97<FTZdd3<(]5[f7ZS('*Cp.0*$B7K+t?Nro=\\"
    "i;_+')ZV,a&-;V,3<5*>\"onZ*J-\"C(K`8U`/-)1>M>tj#r;Vu]AH,%!.fV(!qu7'*bQ!=r`;[.E&d(W(9E=bcNWF>)%0RLJSGsc5"
    "h>^XZ*WYL*FoniJT`=0Q$ioJji;k##KE&^d2?8F3h#B\\@o_qbgCB+_Aqu5dX.0-FKAcUfh`rOHc[fBP1<rc.tU]1DsQ2g\"I?ie.E"
    "0E7sMX8e(Xr;H`ul2MCspAZ'4Dub(]=8lq7h#H\"+b5ZS`jo9c/iW%X31B:SWhu$^Zh#CUZ\"TZaHDuq3`li+0hnc)GdMZBp\\V?!Cl"
    "nc)AbNrWGdM?&2-9`Ji.%0*F.>Q>Q>`;aWQ0`XlIec3qmZN0@m%0=?HW;qYQAcVK&DZG1bmfD8G[/c3f9`Mg+<WI1@;u`Wn#QTY\\"
    "G5_sO,66Ku#6;mG-31CPq#D'/ScD.YZMo^[\"p)^CM?)-*70$Nldf8P2g&P=VXT)2u)ZZB,&-:_iYPuT@Y5fI@-NJAk&HUScNrOe5"
    "jo68#0`V[`ErS6%+93Ma5QAV%S,hUN\\c5M,M#W82qu\"e>=oW@?J,l/>aT#<AZiA2JErVj5rVnPOiW(V3?iZDj,lhi_o)H)tScOKE"
    "PQ0_CW;a^7HiE\"(\\Gr6%>QEgap&>m0[/W2fYlT=R49-&qHN7@P;ZHXpZi=kBT)X<@UA^\\`!s,G&pA[bc-3&&eQN6%G$iuarm/I:h"
    "_>A3P`W3=F'*7Fu`;_Ch#lq[=]Dni/>l^o*]`6(R^Ag:onGe\"<4osO@oDamPA,l0\"`;^GMdf-oZ_uH8,iW&EI\\c4ho0EB8q^&k53"
    "DZ<uBK`Et1)Z^-C#6:k+nc.bO.fQgT.f^(Z9`IK[GlOZANrR3$=obr0nG`Xk*rpKbc2Z8n@fN\\51B/Nu`;_%^P5iN#*!\"4_J,m4^"
    ")upKLf)Ok4N<#=GdfDo<m/K?LC]OM9d/S^uq>VrF&-1\\hf)P:?8cN6!]Ds\\eRf>)B.KGA+D?0/*$ilgt5leh&dJgEN1]W%*$ij6,"
    "ZMuZ[ec3_k_>e!F\"9=YcoD]4!B`RK!5lTO<Rf?t\"?3#`\\9`UjeR/gn$/-,VJWrTI+?iZf!3WLf6eGnJ,'*+O%\"9F)So)EY/7f_$<"
    "=odX`E<*cR?N<%cmJ_;0,QQNu>6+!h#QX>nEr_:%$iohso)HQ+irCJ-JH&:Ci;`3EnGbWO!W\\>^.f]\\P]Dppj%0-e:IfO3_$31nC"
    ":B0&J]DtG%M>nn%:&m``R/f>LGQ@13fDe)75la:QKE'[*8-!-\",65=TYlD`CV?$Mn-ihEjHiYl#\\GtLei;cgWhZ\"Mn`rF3^d/_5f"
    "pASh,>6)nI563#0bQ!:r[K$7,-ND?jV#X9jN;n#$+9++s)$\"dYWW7bQ.0%Wn`rDM-L&X=;gAa;9E<)U2Y5eCur;SSR%fqprl2\\!f"
    "<WPel*<2'!&cPf2('&jairFW11]TK8P6'YBAH8n5P5kdeci+[[ErSB)Y5`eKkl6P?rrB>)*s\"_/`rTiRec-rrRK%O3+93qm\"T[Ta"
    "ec0%X4o]O&IK*.DN;n)%pAa[_MZ82-c2W:nGlSZ`qu6]sF9'J`4oW_,]`BqiJ-'uroDm2:+oj=t'`e\"-hZ(@jU]7IrE<%ZmCB&JX"
    "NW@-\">Q>*2QN(7krr92%-32-fh#B84M#cuC&c`(8/HAQH:&i?8nGl8_B)itRbl9'kPQ.0R#6F#fM#RMVn,ERlMZ<2GXT)H(IK56+"
    "cMq,L8cQd0490$oQN.m'f`LF<$39)cZN'q(gAnqeR/cXT2#p5JR/`3I!rjnRL]GBn-3/>k:]H+J+TO>!\"TXYbU]C>nDudKMblIG:"
    "j8[s9JcJgOO8m?%2ZSU4NW8&=.0$4G[/c6e?2m@o5QD)j)#u>k8,lcm('\"mGGQ8leir9JgHN7d\\,64qJEWA6&=oUhh[/baX6ia[q"
    "'*+j.QiC%bkl3I>VZ&g\\9`Pn-RfA!?j8[I*bQ,3R*rlNHf`.HArr3K/_#OB5dJkBjkl7me!<<Q.!!%uY=TC>[(''?pFTHadZN'=l"
    "1]Y2go`'sNn,ID-$im.(QN5,+3WS.=lMouGD?-()W;fltQ2\\Z#.fW?G=o]uOXT6$6AcV5u:]NHTlMk>n<rlA&*WT1?jo9B$'`YH<"
    ",66U$2ZXs!?iZ5er;ZNk'*4!k\\GqEc!<E]2(B8%J\\,aqViW&iT=T@af%KL&>rVpC.GQ=uK\\Gm?FE<'ML_Z,;h9*\"niH3+!Eci72L"
    "FoTG\\KE#E^\"9<'7/-+E'\"p!Q\\i;_p>qu91e<WAZi@fJdq\\,O/ATE!sOeGg`mVuKcr%KA$\\?iQ>i>Q5iH!<3`4_Z00.UAmX^:B/lC"
    "C&\\\\EoDg'81B''0YlO1joDdkNR/uXR=TBiMK`K?tli12iIfK-AT)f<#GQ@aCc2T[\"bQ)2RkPmF@,QMoc>6$#M+9/2=_u5;hPlGLs"
    "FSu:BE;h]oB)omNlMsZ[K)\\+9OoM!P`r6tY.fhO.^An<9I/ketJcE^i)uu0%aS]<C\\cBJFUAsld'**R_'*.n/_>p));?0Dkr;SVS"
    "g&H'kci6B8R/hC2,6=D9*WaL`63+1gp\\u<8kPgA>K`LuK&HFrp[fJVmIKHhTf`\"nOq#9a`9`ZmI]`>SB8,jq9Xo[nhgA`#j?3/XW"
    "$ND^Y*rhZ/0E;.S[K#^oBDlWIDZF\\Vr;GLNGQCS?:]Q\"GXo9CA,QJ\\^GQ/EY<rfi2>6'Q^`;j3Fci@JSRf^t:VZ22HRK+!$;#b),"
    "WW+RM1]X$G\\c67AkPt;XC'$6mB`JkH0E3g-XoD/s\\Gm]O`W0iT'EA^FC&jM!ErY;$XoHiN7/q*(\"9;s4!;sh:8c]S*m/SU8k5RgL"
    "$NSKP3rd\"r\\c7rp/c]ql1&s?65Q;As.0.HhdfEtZWrWk5GQI\".Z2e53YlH<Srr5dp[/^I4T`?PCE<&'#;?5VS(B@P:S,Y;EV#SpE"
    "'EO^(/ca?\"A-)9$1]YGn`;haqU]=d&0*#P`U&`L>5l_Ap'E@@t.0+/b#65\\C'`\\[CM#U0L\\c39ALAuf)0`\\!K/-+`2C]G^\\9)g+9"
    "3<;;CP5mWD6NC!aFoON&B`N\\a)usUMJH/:BXoIki`r8+$PlL\"KZMu!F)$&k\"o`*,8F9#YK.KH:F$NT;g/c`<[('$DtLAhP[[/cTo"
    "X8VYiT`BcH=TNXE\"p)gF`;f-&*<54$R/^Im<rh4ZE<)(!C&m/lL&a^DCB6[\"2?;\\7Q2e2jbl8dc]DiiM=9!^KOT.BBO8iJcVuiCf"
    "-NQg>Er\\o6%08froD^KEnGdS2!</_oklA$hrr-C-3!*\"ZBE*Vb%KL)?GQ:Y?df%bsLB-N<`W4'Y?i_t^_uE%'kPp/7dJrY8;?7[8"
    "QN)X;NWAVK56?cDNWJ/>@fUrXZ2U[$oDW5\"q#H3Mh>b\"bZiFY;'`fNZfDn\\G)?'mA'*-5U,lkCSpAi#04oj\"2)$!2-C]@?5(]d>2"
    "a8[gnE;tOj@K:$?k5Tr28,pC(?iYHOfDcNbpAY6q/HG;?\?N<1dL&O@<!s%9ZQN(7jWW9:(g]!K=%fu;%)$\"7Kh>`Q9Q2O5R9E=)P"
    "7K@H-_#RR;=oTlM\"9<!5EW:.]o)BX.WW2/\\d/S:i$NQLl.KNHJo`$EAQ2WT?VuKQn'EGK>mf4:.^&U=s1&k_`-33Z;oDbZd\"oq'l"
    "V>q2.63(g$;ud1(MZB\"C_>o#a3<9fpkQ(&L%Kc2#g&@!3.fG/&-314KblH#g8c\\2WRK%d9XoDu5W;h>I%KS?c56%#M4TA+Ub5bB>"
    "(B?o)0E+6;df'm[]De]-rVuNg<W?k7!<3Q0r;[E0PlLpfkPm7;'EGB;ErS`3U&aca[fA\\n-iggYH2q=P=9)5\"o)ED(_Z&p%@fMDe"
    "2ZB*DcN\"CS<rf]0q#?!IWW-r;cMpE6RK%O4l2\\p+U&SL#SGugn)uk-^FT>qP(BAIUT)dRF.KAE-,60M\"!rs;?gAlL#\"ok4paT&FE"
    "(]\\=OYl?`a/caT'UApJYUAlM>)ZNe;kl+riSc>\\h4TPH]L&^TBTDa3;;#ke?70!l!HiQS7o`+%Q5lZ?60E@+5(&q_C_#O-.XT:]h"
    "L&`e*4ojRAh>`c@$33Wtq>X:liW$mt/HD1<K)`%T8-#dls8R0?jT\"oQ#QP&/AH=\"T)ZUHNZiI*+jSfqqQ2_6mao<F_=9-SF5QG-k"
    ",60=r])Oek3<8^N>lcDT&ci=>9`_R\"('!@p8,n#;9)tpkJc>iP!!\"\\Q_uVaqd/J1g0*()6M#^o`g&FhJ)?BC/nGb<F$i`ctiVjSm"
    "VuN@hir;dS-N>_!OoU[GEWDd3Sc>>_:]T;NYQ#jJT`5]+qYqlA*rlBC:]Q:Nf`.39mf.P5/cSZIB`\\>9HN9Z<!ri9$p&?\?=*!!,@"
    "'*,oLDZLs]2ZVS3;?5t\\VZ5*Ec2Z,i,llQsg&Qg+%0.7GYl?3RC]GRX.0%Zo\"TXG[?iX+*490[+iW!QkR/TVUSH,DaDZ>Ik$i`9g"
    "@K8dr(BCN9Sc>8\\cMqkag&F><\\c48^FoP;<63%Psi;Ye;<;ct#0`E^*kl52o#lp1h2?,]:jo<a.JH&FG&cf3;5QHoHXoK%6bQ($2"
    "$34uDZi:gAmf3@g[JpF2!!)9_'**%PPlL:R=TF'SM?\"1fOT.9?PlN*0n,P*A[/^[:2#uM6o`*G@-32El=9+6ZlMp\\[LAm&/+TOb-"
    "g&G:Ws8Mio)Zd2CJ,o'<AcN):Rf@g:<<8Bb$id7+DZBV6;#b)+K`C]EJH&dQdJlc<cMrk(fDeMEH2e-M`rJ.\"EW@Eb'`]`a^&Ub*"
    "[JtaW#loVXC]I]?Y5Z?>NrQ0Z8H0h6AH/M+M>s^XDZIKO-i_ft63&qEGQBW#[f:mX%g(#Tg&]\"h%KB6(_>fGn2ucVPYQ10n$3/ZX"
    "^&UP$S,d[1XoKFBk5H\\-@K4sZR/^UqG5mg-KE,!P7KAeSWW*Y3$i^S7W;hYRP5pdH56.JZli5--XT\":]OT54X<rYqrYQ+\\('*'6W"
    "+TR]+('&CS-39\\<k5VO__Z.aX`W'TN_Z(JRg&I?;p]&54NrL7&R/d3dh>]/08H:UJ6NHNR!WNB)D#i#a3rja1c2`@p`W)5(-3+qa"
    "-ibt$p]\"7nRf:e9@K>is2#pSU8H@uT>QC/lj8JfR^]+cD,626R*rmMcN;qH.(]^c?rVu`oPlH13GQPDU0)ph0Oo\\efi;V[7M#S@n"
    "f)HEaDuahV.f^:a+9;6<.0'#@*WWePWrDVh(BBa$,64_C7KBgrfDhrRmf1u?*WSn7;ui]n`W)\\4nGdn:'EE@Wr;T7elN\"<lmf+I2"
    "'*'H]1]XWXgAaeGB`N,P_>aiBs8Qs9/H0hnAcH]LlM^tg)ZD&`3<A1?V#UDnr;WbrRJr]S;#p.drr1=FHiVdun,M\\Q-ife;G5jB!"
    "(BEn(0)ttOE;r6),6-'j+99+S70$cr1]Z2.L&`S$YlM]Bmf28G!<<H*dJs1F+oo[`Z2`,K_>fDn\"9;U*qYtd?j8Uh63<\"m:rW+,A"
    "AH,.\"`r>u;A,m/@4984XL]FOVG6#M[D>b:OIfE4D(BCQ;SGoViCB)HVi;[9dE;t4`)#l#b'**mggAqHX9`eT$,64/5pAa\"MM>iJ7"
    "8H')\"$NP5IMZ/M7F9!0X#QR9n4oq>V,QQBrWW7AF_uN+*Mu]s[>Q5ZA_#^D5o)[MEg&<T'k5f8sCB6Qu,QLgD*rrPF0E8ZbPQ!?="
    ";ZQdrp]#gF?N2AQbPu/TlMl\\?PPu?u@K?!\"o)Q`/K)t'5<WMgm>Q=d)g]5_$2ZJj=Y5`>=qu7T7`rMD*B)loM#QZ.LpAagb&cdLa"
    "Er]SGb5SdJF8jYg^&L(n!<@6BVZ6&`0)lOa+orne49-E&5l`/1('-c&JGq5&P5k.RbPhSD[JtdX]DohM9E9G=<rdRH0**9t`;gnY"
    "ZN0:jPQ1R]cMui&%feTkF8laMqu:j>gAm<63WNdla8Z2@])[*U,l`SuJH$Ab$ig8.TE!\"4nGhbR%KUtX8,lcnIK,$$PQ%!N<<:5B"
    "HN6kAM#c'*_>c\"cir;(@&-1qonbtWOmJgVo9)u$nB`B7VDumQMC&\\eGo`3D>ir<oqjSfhmfDYpSl2W^CYlJP>1B.FX!!&YiYlBgb"
    "#6=`&k5aNAV#XKrJGtQ.ZiB[sC&\\5649'4!:]Q\"F%f\\uu'`]]`&c\\U+K)[M)OT#aiec$ZjY5][G=T>?#^]3$fVuMkY6ic?J'EB]b"
    "UAl25<WG/[9`Vs.2#`a?9E8u1jo1VIaoKN_H2s62#lc.M=9+!SM#W82a8\\.!NrUR/=TFH^s8VTg!!&,]TDq\"R_#X3/O9!i3lMgkb"
    "MZ:WqQN'q`4o_ee6iRGlg&P7UmJkE09`W05=9-A@)$%_Xli1/hH2oo'eH,IF,lm-/qZ)-GNrF2&\\H.NdY5j[bD#aS9eGiqW=TLG]"
    "mK%,&cMt0L'*0N][/T4fW;cr\"(')&Kkl2G!!s(%T\\GmoTT`>N%,Q8/Q9`NcF!rrQ+9E51p8-$X/]Dq9ucN$uFhZ#>3@fSan&HKiN"
    ",lo\"dNrYCDO8n2=MZ@YqWW)r!(]P`\\l2LbaeGq-#JH;DC?i]Ej'E849!<?m98HJA])up`SN;mqu;#Uh&+TTgg=T<4<o)B!reGl$<"
    "`W#W256/h+g&Hg-df6WQ2Z>]:9E,\"lV#IRu/cYtRdJl'(E<!TMcMqtd63+e$:&u+1GQ05pFT<`g56-E;>laBo>6!FY`W,f7+ok16"
    "QiD@3D#cg#V#Qe]rr;'Z#lfDRg]5:mHN7CP;#p4f9)oY*+TF7t3rl_hXoDK&_#M4N\"oqBtN;]\"?i;^:e1'!L;7f]gnd/X(E:B<ob"
    "\\c61>q>W2M@K@,C0E<^*0`\\BW\\Gm'?8-!o7pAWP@huD\"%.KNcS+olri\\c0GF,63Q!2ZPu?Wr?u<&clDAf`-R)E<,D+g]'_AI/h+a"
    "'ECi-li2,-=T:tnO8f4[m/M_<UB!gaI/iF1ErTtV6iY%(&-)t9K)Wdhq#C!do)IDCU]0re$iniXir52CH2s'-OT/#TZN5(G>Q@t."
    "@fK4(@K4.D/H,JG_>^),n,Ib749's5blD/PVuPEL_Z.\"D8H:[LMu[Jio`%PaK`IVCo`.,T>l`a]!rtXehu=5g;?&KS[f>@g1]W=2"
    "NW.i9W<\"sXL]HfA9`N05W;`(_c2_/NQiO2f_uG;f7K=P2q>_lB@K1]SGQ=uJY5\\b-s8SkpC&`nf#QWc^rr<i7MZ<bWU]5rH.fc[N"
    "\\cHmQA,dnWOT0Y,'`_\\CXoColr;M0GD#f1h:&mHVJH.V0r;S\\UGlMR[L]8CpqYjXuMu_E-PlCU\\3rg3\"FT@I&joDsl$NOQ7U&WsK"
    "V#M>58-%$<6N4e#eGnV0.0((_[f<]7&-\"lo2ZJ4+aT),9lMpn`M#Ys))$$**@f\\+\\<ra<B)ZdbR-ih6dr;S8IWrL?DiW%[4h#H=5"
    "XT3,:>6*1Qjo6\"q]`%R(_>Zt*A,re4W;me9qu5^Wqu:=0k5Y/TLB(!Jr;YOOL&pH:n,GTPJcHMbJcBfl\\,RuZrVgm=;u[R5FT9tm"
    "V>oo_XT,R*])NcN@fW;([/[N5li0NVa8^_hMuT+CXoID\\:B,S>M#b!apAYs0NrP4Anc($;2ZU#[,QD<U2?31GaT&mP')kK'a8Z,>"
    "2ZW7Fr;[9,W;i+^P5baf;ud@-!WXePScFuR\\,cF+.f^st(]W\"cIK.Fh9*\"\\c9`ULY_>k)G1]FBS3WM#;D#i_u9*\"tkEr_O+N;j+_"
    "!W[EE(]\\+H*<4an70&SPl2E@:@K8Fg)?=\"AD#`\\u,61sKYl>@:q#@c%&HFlm-32Em%fbAcR/io[[Jr2dC&ccaTDqRbkl:#L'EB]b"
    "ec,XM0*##Q6NG+*g&;li+oj.n\"TSQ'?N7_=0)uO`70)iWec(X0li/a@Mu_r=li=a!+TKI^iVserY5gE[UAl)2WW,0_:At\\%oD^uR"
    "8H:RI#ls,f_uNa:U]2A8\\,Zg8,6'e+A,qnpKE1cH%0'0)Q2h*fQiML5\"TV'm.0'q[pAb<q(]^3/G5l%PE<!KKW;[M4*s(!n>6\"a*"
    "7KI]52#l_=ZiH9h_#K&e[f6=-1]H#-*WVN+(&orfD?,^uf`-F$8-+qTcMh;QlMdsdC]T=kjo<:!TDteg1B=i_#lcRY'EJ\"0Rf=Z6"
    "#lq+-UB*gb8,oFc+oePBY5eM$o`%tl&cNpR?2mY\"#QUq)!<<i6/HL+s9`XJZ>lc)IfDl*U8cKt7J,cMK!<;oqci7nap]'1OjSpP+"
    "9E6mL1'\"EUT`F'P2Z_2':]EQXf)^@#7fWDd.f\\N.L]G0iYQ/D;2?<OP7fR$\"0)eWHM?)Q7V#Q8NR/\\c=!W_il])]eLK)kcJlMc_B"
    "!s%3WQ2i-/'`W^`FoRd-ciC]X0`a04JcO=#C]DTX9)gjNOoJG_$3490QN&E67/t.)kl4*OkPo)mm/I.fQN,),R/iNQ9)];#Q2e5k"
    "HN+BRT`LJZhu?RR0E=$4AH(fm9`V!h('(E7YlO@p*<;l7*<6`P9E;?ubl?2m$389K8H6R,;#n-+3<2nV_>pY;L&cJuG5qsMgApI;"
    "`W*UN63\"Rs9`]tK+TRi/c2U66YlEkckPu\\(;uc@fh>`c@$inZS!WNK,49)5Y?3\"%,.fZLJWrGBb'E:Q&'`ijcn,EgsRK/cUqYtF5"
    "Er^CaFoS*7>Q5ZCMZ3q^bPs^)JcMGBVuFg<<<&0^-32ZtjT\"WIh#C+K_Z(MSAcOmlY5a%PZN'7jmf6ntAcOso70-!\\o)GNb)?C<J"
    "\\c6.>DuTh<*!&e6kPln0K)kKB_uBrDT)lD\"TE$eH_>X`Bh>[KSgAXVEMu`t\\liIn#'a4[<?i.eA\"p\"Asl27ad(B:N9Y5hZ,m/GT6"
    "M#bd\"BE>.2!<S5[>Qb36Q2nZ\"9*45TRK%p?$ii*bi;eB+62sd]_>oJo.09>CBE-ZaE;qru_#Q7m63!AP@K7MN\\c9MHErHOKN;q6&"
    "'E+U)nG`stp\\uH=!s#(qjStbL(][P6Gl6n-_uD4ee,)`=JGcPL>6(](_>\\HQqYsh#n,H,^490I'2?L&^N<%T1hZ:7gNrN>a*WMi6"
    "56-uJe,T1C;ZGVT9EMBq&HGN)h>sPS1'$G9kPo]*ir9JgYQ)<:D>r8hVZ4O4h#9/3`;_aq7KI?,nGhnU\\,SGgGlQ.j1][.IpAcuK"
    "`W%gs#loDUs8RHGT)\\Wc\"TT&5L&bT]B)Z'9<WW'rd/OUV.0(.a?i\\+ET`939o)SIaJcJpR2ZT3FQN:h$eGho8lN$DRs8MBbgA`l-"
    "&HMA$,ll[\"MZ?NQ)#r1f(]fa!]`3if3rh_M=TAg0.f]bRLAo-kg&LaFpAccFmJnpAgAhrf[JqlZ.K?^RmJ`LQScE-u!WJYiV#MnC"
    "P5kFZQiM()QiPA2Q2iN=/cZplH2eHUdJl`;PQ-47YlCBr[f6F/S,UM0AH3MH'EAdHRfGMOE;pdQ(BT!_XT(Has8VEch#=)K\\c6OJ"
    "C]LO9;ZK#Y1BDq(jSa<(j8HRjLA`(mEW>V0A,dAEf)H?`U&VS#?iYiZh>X>R62qZ\"K`Bs00`Z4o3r]<`6N:m&!<<*\"Y5ulLL&d/1"
    "_##V\\GQNm*aSphkPl<cGZ2g9l<WHP/\"TU(QXT7/TSH!7&`rE+=(B=mFqu6ZsRK-@f-3/&_0`<^+$3-Rs)>t-IG5o)P9E:acRfAfR"
    "pA[DY[fDiqdK%VoR/iZU@K7qZblA%M@/rgt1]TN9mf.J1=oN:?;$!*d>6.%jp&==VIfS@*VZ:uBg&L+4A,u)uDu]e96iDl@Z2c-L"
    "N;o1D;#j#bL]8_%!WaJG561W^1]]T:m/GN9)#lc\"lMb>p4ogNApAY6p>QE:Q:]MaAo);>^;#Wi`QiD70N;uNMdJpBJ56TpFL]>9l"
    "4odG>p],[A4ob$P^]5)Jci/+eec6<__#:G749(WI*WYC(:B/-0F8nu5_>dU:V>cn_5lc63MZK(CeGgHhLB'L9$NCh@`W,#udfBsZ"
    "O8ibl8cRTHb5`F[T)`'qVuW\"]`rAm9l2S?p.KXAcC&lT[h#CLXU]5<5lMg2M[/B%d!rseQM?(To$j#Vn#QaAm3W_SI=T(_i[fA)_"
    "'`]idQiKDP=of07ao;DB])VO)?iY*Dg&FVC4953X0E=oK3rj7\"493G$DZLp[=TBuQkQ!(4h#R?QOT85YiW(&#AH7PeiW&cSU]8dB"
    "=T*LEgAh!L7fX>*!WYgmfDq3:XoKgLo)BL*dK.#]HiMh\"DZ@<J.KA'\"F8sej%fk2\\jo<R(63$f](BFO:E<&B--30A5WrEJ,;uji:"
    "kPlJ$1B0uGi;l=I*WC]l%/h1HG5ruhS,_^O2ZP<+\"TdKZGQ/<VkPd.8Du]8+_Z-,+qZ!\\tV>h\\<mJi1J-ihftA,dDH!<JYjC]H!c"
    "]DicNd/TR6M#[5K9E@EZVuKQndf2B-[fGFf)ZaLM?ii@hcMs10AcN/=\"9@]dnc,lp8,uNf/ch%76iYp?;ulmsWrLQLnc'g5B)Yp4"
    "ZiK4fbQ.S?_uF]U=TH><&-/s8joDL^<WE=(o)=XMZN%N;-33<1[K(aU%KFiUPlEfEL];Ms$ior#WW,lsOT>+T9`J`+$ip;,Fo\\`G"
    "HiK-,9E<ZD>Q814%fh@b#6:\"g2?4Qo=TC#P$NLY:,62fb2uo6D!rt4[V>^o'aT\"m5FT@a-$3:nBY5hE#kl5r/kPr-o$38!Dkl9K="
    "AcVH&VZ9'cKE0O%0*,/T\"TW<;,67fFdf1iu!s\"D_:B76k$ibMRP5gaGV#O$d0`]r-;#io]b5Y*6gAg:7I/kr$+TPpN?3&1K$NCJ6"
    "n,GiX!rh!TK)g`.^]7@73W:?)RK!Qnk5XcHHN:PT?3$)f%KKE-Ig%2\"df>X4k5\\lg\"or!1qZ(.+<<2LgU&_4m\\,c.$=T>E%q>O(f"
    "=T<OF'EPH<AH5$uF8lRI\"T_6n_>r`t5QFpd4TK^+IfP]6ec-Zj+9:I'T`<sM%03.'=ocJ?6N7JoPlTM;W;[5,K`K*lPQ)g,&HG&r"
    "V>D/1`rFNf?iNFm=T=6XkPjE?>ld@o.0&E.>6,97rVj&$IK,o>U]9QX1B<722Z5?1`W'fT$j$S4fD_!7SH#Meli!1N(]P*IR/`QR"
    "DZEB056,I\"k5R49L&Zc)<<0-#6NAS87fYFIoDbrn^Ajr-B)cHCJc@A&NW/\\NQ2a2Nq#I;m,QNi)O9'e1ci>Qq-i\\btC]G\"GpAZ?;"
    "OoaVD)$%>KH2s`@*WYd1A,pKG[K#XnY5t-m;um($]Dt%p=oYi.KE($2)ZQE/rr6s;kl2e+fDl0XC]^1-<WNU.J,eg6%f[:E!W[0="
    "qZ\"J5K)g8u/cN*Xb5S%5A,ssUL]5R!/,pLe%fj`P<<1\\PQiGY:JcCl4WW+sZ494XG_uGSn\"TVs2nGkZN'`aEsl2TN<5lmPV>Q;kG"
    "k5T/r,leqc[fBA+=T90:$ij*'3WKWi1]U2K\\,T2'3!!ao/-%@(1]Xc\\aSo<Bo`)&m[K$F1C]EMs,6.'1\\c4SgHN2.eY5b*nd/XaZ"
    "KE&X`df)Q5Xo4Obj8P/@+ohN@)#agAkPl\"l%fj$;\"998=df2r=*W@,\\cMmA6&cnF$/HAZJ&-#i5:&eAs^&PkI0E>P]*WSG$!rrE'"
    ">l[e&%040Cn,G!>DZ<</oDZQ+gA(LD1B?A5#lk//.fdEd[K!-(=oU5WDZE$$<WL_O/H7p7;uj0&k5Kc.M#WhA@fL-BfDc*W.f_F,"
    "?3$2h>6#N?n,N@bmf.P31]Z&*o`&_,\\,]V1)Z]I/#QQLXE<%]n568b(Q2g+K`W(\\nq>UQsa8^kp<WArsT`<[E.0+/aU\\q4oM>gEQ"
    "'EHS]kQ!O@U]2kF,QKP!aSo0='`u_]'E:Z*AH.MeK`BL$3rnFCJ,`pU./tgu#Q^Coao?bj;?/l[8H<c1L],9oir>8@*W\\%t5QD,j"
    "'`\\=8P6'V>RJX&b&HC)Va8MD+I/Vt(8cYplVuELkg],Lt5QCHS9E1U`K``:o^AsT\"DunVmH2eW[)uuT2mJ[7gSc5hpT`N794TL38"
    "MuS;+.K[fn<rW't(BE%do`+1UC]?X$M#J@oL&\\(J;Z4K5KE'3rAcQ`MH2rm(p&B172ZUDg-NG\"a\\H8)t)uu`6bl8@XDZA\\qL]B73"
    "W;]*_RfI+$QN1e#D>uEl$38NS0*&?X]E\"u2U]8@87KDHJ2ZL2eklB97joMdfZN((,5l]O;G6$Y&jo46>N;tU3(]^H5M?.Sp2#tbu"
    "/cSECoDdYHrVuir?N72/cMuPtpAXU^p&A4r497>?7KC.&(BA7PL]I;O<rb2[8,oLeKE.8:8H7ZJGlL&._#Hq)irAuVnGrIe4TDM`"
    "IK3(BNrC:'rVhcVPQ/T%B)cWGb5VbJ)ZW&$J,mgmM?(NnFoXE#'`V_ED>kUS?Mn:5a8_k4WrJLe^Aokc49*\"p;ZYJJ:Ab4pP6(LZ"
    "&,jQMbQ\"pK5lb-hT`8g*&--nQ<r`7!aSqn64p(EV/caB#AceP(mJl/FYQ)E=B`T\"L.0&K4!!48EXoOL^\\c5k3)$.SRgA`c*-3+tc"
    "@K==GF9&uSO8oUeM?'OP3rO+\"3WCc1ci?Z;(]]Tr_Z*I5*s+Y)Gl<'j/,uOJgAT1rOoKe/.04\\nU&K$2[f9A/56,NtTDa*:1'(td"
    ".fa2]ErdTg4934tM>rG5O9!W*OoJ/Y?3'9lWrYQeZN&k^N<%3&hu:Il$NPq]'EC>sec1d3$NU#%QiKMQN;eY6)?DPn]Dei0LB'\"+"
    "+oiS_E<3oQWW&4`qu'[uf`'A#7K9^oAcK4;-3*rC=o[jhbPlGZir0\\n$NDUYiW!0_VuVMOhuZgW8H4AB*WJM+3rlJdO9!?'B`H?W"
    "2?#**gB%!I/H;XH`r?\\Q^]-LuP5ppK9)m`HFTDODKE0'mD?+>M,lt[Y(]^Z;1B<:5g&JM\\70#IN%KY&Y.f`'>TDh+V$ilt#3<6bm"
    "Zi>IQVZ)>M9)t.U7fTXliW#qX2ZWLK=oT9<)ufp<Oo3].dJi\\:T)]`/,6/ke[/dN38cW<#M#V]\"#68H<<rb5\\<WIgPWW5<b7f]4^"
    "0E<F\"7K@$#LAr\\&JcE%V:B8N9ci4UX#6<$KX8kB`2#tJnP5q$Nn,N+^RK+W6L&OXDpA`eFLB*J;&H=?^:&WTA$NPMS_Z-;/0*&0U"
    "K)e%7/-#YM/cWB]eGdbo]Do,8OT0b/ZN'_!b5XI%r;V-DB`J8:NrBst!WZR+jo'0\"^Ai]^WW?9'9E5t3?N7V:OT79>mf2DKDu^[S"
    "$NNTrq#=k*BE&GASH*m6VZ*atCB5LV2$)#'d/`Y8rr8>bXoM,pLB-fCScHh3RK.4(;Z<j%7KJAIAHGm4b5hSAe,\\b5NW/\\P(]^iA"
    "#lp\\!2#nm&Fo_+5491lJIJol?2uh5'#69/Nq>ab#_#I+.RfH@eE<&r<T`KK?.0(.b'`aU$fDfXe(]`OoYQ#+47fXS1:&k=q>61r-"
    "#QXPt1]YVs_uRLNI/gVU+99+Rd/PQtBEBCZ!Wj>A>l[_#g]\"\\^/H7s8pA^BXi;]PO-i`T66NDH4(]i@j7faP/blBHtM?\"In]DilO"
    "d/R_Y;?4N4j8]GcIfK'?#QW0MF9&HDE<(anhZ%!`W;s4&F9(e0h>NlEYlA;9-idENRfF-$g])j*P5cU'PlRlb.0,S4XoS:tPlMO!"
    "aT\"X-RK2FK4TU9:3rn:@;?..*q#5%/9E$1:c2XsHM#RSXR/irZc2Y0Np&E273WLE*:&c:8PQ57o,6-g*d/WD255hkh%05Ym%KHS2"
    "PQ.KZP5bR`RfHLi\"T\\>tT)aTG%055b!!Q'sTE'9;AH-`NHN<sCXT,@$@/uJk7K>gVp]-c`C]Ml_RK&0E/cT>^oDjmM_#GV[3WK]k"
    "Q2o>1;ujf8;ulLg2ug5aOT;fh49+OETE#W+*<:!XlMhIs#6=T\"YQ'X_i;XGjQN3`\\WW4pWCB+D9n,=7+[JO#)kPs?=GQ1,4hu9SS"
    "*<2W1B*#I@!ro%q)uuT1aT!Fanc7VK_>e$H!Wfn41]7a_]`2pMjSh%;fDk1;ci;)d*WHQJ/cXl1;?4-*WW%/CR/]PSS,_[OW;pH."
    "KE,TadJk`tm/O!a%frF)E;stY^]8QY`W2;&C]D?R0`[R?f`*8sOT<]+aSrdO[/f(_p\\m8T9E/c-[K1FL&HVS)'`VbFn,EUm2?=Bh"
    "]`1.o2?<dW=TIUbrr4)@[K%-Ekl18U%05#[\"p(Furr5Ce@/s[8RK1#$;#il_kQ#N$L&f'i_Z65-$39AkPl;R\"@/r%`Du[<Fh>d'F"
    "IfS=)Q2n>l$j!%$E;rB._>q4I>Q5]DnGWapblDDVL&[YBLB$B7XT,s5M#RSX7f\\bQL&V/S^&Z@VZ2f(K$ipq?\"9A&n2ZT<G=TDA#"
    "R/abtCB,%Kh>\\5ii;a/ap]\"\\%QN6aZ9E<`F/cb&6iqt8*0*&`dPQ2I!k5PYd.KDd8ir=K-'`\\=9mJgo$QN,81bQ#W_pAYj,e,d\\l"
    "*rqW,$NS0Gg]'kGq#1a'\"TS]+g])-jp&@hgE<\"qtf)VuS%KNs;bl2nf#6-:SZi@3-`rG0#;?3lrC&hcE$NTAhP5o(m])R6\\^].mG"
    "&c^2XZMHBX+TVNAJcEdjD?-X9oD`A%@/gE2joDafa8`OHIfDk:])R-W_#\\TVrVml<j8`Zi2#j3KT`FN\\rVogrScC\\KU](`'4T@_J"
    ",65a`L&^fG5lbj'm/Jg@('#od('(rGAcNGDXoF[dkPl\"l$im1)=9(Yg_Z+o^XT1<[J,iCG=oLG^FoUt1+TV-6!!%?E5QJk*#lsSs"
    "H2m[>HNLn\\'`]idb5VeKblCT@jo5biPQ4\\^AH.2[1'-#,qu7?149:<>K`XaB`Vg)CkPsoL=TH#6l2Lhcjo9&m$NQOnF9%-t-3.*I"
    "2?<7HMuR8edf9pZ!!&,[`r7Ff$iiHl!<4qV,6146O8fXh+92ZJMuU3ciW&<EqYq0-YlC0nqYre^+oY+7blI/2blCZB(B:Q;mf'Kl"
    "$380ID#hQTp\\tg*FT9eg:'0k`@fX=E&cjumdf7es2?7\"^8cW<#9)q-To`'sP=TCP_H2oPtT)\\H_9E9D?[/ZEj_>XZ?[fGmsp\\kd*"
    "FT:M'L]AY!GQ?It;?(nB,65=T<<)psKE#E^rr3r<0)lahOT,(U?2i=R$39)c?N>$F8H@rTrVm*&YlDN;T)Q.uLAr1lXoEeLiVudT"
    "_#KAjMZCcq+p-Br%fhpqA,X.DH2f/mmf']r&HAj39`7]fI/p8Iq>JS<8cV$Tq>Up))?St\"!<=eRMZ63JV>jWs^&Q=V8HDlnOoaVD"
    "HiOKQ!!LFD7/iJP/-%U/dJp0FmJl#Dg&U=9b5`XadJWS8rVrDbV#YH8o)Qc.U&T]CkQ&!hHN.OUrr4eS?2ckdp\\rYCOT<#n\\,UpT"
    "n,/j\\_#SQW*ra\"V1'&0k2ulPNDuo#!i;^[pPlDX&:B4JocN!hB,6Did`W8a5!<<]1CBN>kLAib):]D.1+95dKWW0:*q#1[$L]PEl"
    "lMkSua8bN+2#u&)FoWff\"9:piWW=RJf`)K_*<-3Cli(8lPl:^b:&i'/B)ciL$ie<J_#I\"+MuN)D_#ZXur;Tt$V#Ze_>Q`d^o`$uQ"
    "0E2sjZ2`kbeH$!Y&cr\"2])S,t3<DkS%fbenPlI0P/cZ7[NW>IHPl\\2j=o]KAIfB$?/c]A\\4TFODVuV>H3WO.!YlIl*WW+sY*<*eS"
    "Sc@aO8H5[io)Aak2?:u%)utotjo8`hGlP8R[K#Ij/-$7^df10`LAt*M=TBfLT`<aF(]^$*f)LO+p&7M`J,]`RLAq;TJH,KG@fK%#"
    ",6.lI[fA_n6iU?j.0,k<-NHpA#QR9ncMr\"d;ZQ+_k5X?=o)AsqNW9OhU&\\3oq>V-._uE@0-NM3e/c_1;,le,Lk5Qt48H?F&D#Yd]"
    "')qb-*WRqp%0.CKZ2\\D82uqn:U]4g(%KJ<bf)B(X]Dq!n0`T&j;ukhU3WS7@j8[m64919>\"TeH!jT/oiao<%T4TFpNZiIW;L]>*h"
    "ci:r_X8i(sS,k&=YlI;o)#p</\\c?@C2?<[T+TQ-S)#c]!ci?91-NDNn\\,]A+.ffSKE<$.C(B=^@>6+Bt%KK*\"aT&.>+9:0tg]'55"
    "IK/.($3I1+-2psGNrNhof`/2Uqu;l]^&W3Sb6#W]l2EC;oD`n3YlHT[li06NlMnNr=8uD'N<!PjIK.[o(B-T!b5[7tIfMY4'*,uN"
    ")#_q`\\Gt1\\BE(d._uKi=mf+4+`rEaPQiBGR%fp2@#lo)H3WPcQ[/`Gm5ln.h=TP?!jT,8Z!rnqn&HKrQ)?:ENr;W5enc1KHV?\"1+"
    "]`+#m:B7KrhuH@L\"TV!lpA[ec491KDGlVd\\RK2+B_uEm=`rEdRp&Ak/nc'F*\"TD[+IfEFKl2P;pcN#'f!WX#:Q2k1jkl5DtXoLli"
    "huB\\Up&CZbSH)Cd_Z40HW;p]5HN49NIJt,b?N<b\"*rm#Uk5R@>Du^ON49.bKJH3gm@K;DgOoPL_M?\".e'`c#K-icO4!s\"to7/p9f"
    "p]\"h)V#O-hP5n\\a.0/?*e,ZNKQiFGnq#@#fb5XX*1]TfA=TJ$k;uhsZg]%Q\\?3$&d>Q>H<%03j:!WT+unc/UfL&YEY#QYtH`;oT2"
    "mJeU8EWCmna8_,!S,f2^7fZBd.KBbTFo^D!ao<sm63+Cn^],/OpAj=TWrI>E#QVI;('+C73rgf3gAdlI\\c4npc2WCq0`RgGK)aC$"
    "L&^$00`Y)OO8nqR:B3Z[;#iTV(]`h#3<8=D$N^k>$NS9Je,WGJAH:il\\,`0$L]IDR*WX:]Du`Q3?iL0-!Wd`MM#S.hn,M\\Q>5pDZ"
    "aoA1:W;cAf_#K`#&HHAB3<>HG]`0M_!<;!W%KLbS'*/.6d/UiZeGbR/fDdu5^]3Eq&-->AfDbRF<<\"QO\\c3!9<WN$sl2Z/1=9#i1"
    "IfQ,?\?iGr`kPc\\+>6)bEK`E(mQ2k@nqYtF5/-\"]2N;rJK7/rGNJcLN*>6&=;`rD2$?iP*G/-/cN8c[$6*Wba0$NEd\"!!*Z3mf*dt"
    "/-*fl+98qOe,LBdo`)2r6icWSqYtX:p&CW`?N6GpL]G$c[JpO5)ubNj,laM:c2b6PL&EJ$Z2Z]^3<7k7&-+op!<>%XSH'K,@fIhV"
    "/-=Q*^AjT#6iZl[H2ig&q>X4j[JuKlmf+m=*s#+:AH4OeiW&6DHiTT70*\"`Ijo<R)<<'i87f`&Y@fXLJq>UNsDZE]8'EAF>a8ZkU"
    "-NIKQ/H8fP+omc*SH3L+])TSH]`.j/+ofL\\JcPcLjo5Pc-33$(XoR;X8cP+WY5hB!.fb)!Y5b6rI/j6Io`)l1!!%rX+99[ckl4-Q"
    "$il1c+TU3qn,L*%\\c:Fa=9(bi!<;HdM#Xm^_#N^\"8H9Y/#lq1/JcB3[n,H&^K)`L`cN*hA:&ioH`W/\"!49.PF!!+8D0)u(S>lW4O"
    "2ur\"='`cJWec.*!6NB^YWW7#<])Q=AS,^8'^]9>n,65(N:]P&+Fo[@!.0/l;-NHmBpAaX^>6%P$1&lFs3WR8%:&kk+l2Ltg\\c8f3"
    "('*k(-ig^VbPubd70!Di0`OK?BE3,RIfKBH\"Ta2TOT<l2#lju+OoXqL_uKc:kQ&d*qu=M4li>`=Yl5gIM>pHRf`,.TqZ4;/KDu,T"
    "rr3r<aoKTaj8X9%Z2U[$56))mKE107X8r_1h#AJs?2mV!fDt:=bQ!\"k=TF?Z*WW>B*!#4&8,r_kS,],]J,i+=*WL9_#QNia8-$d3"
    "nc+LI+9;ND)$!)*o`*SDU]7q+;ZEs$\"TeW&1B8$g#lnZ>dJl*(h#H+,&cbK&h#BtE(B@&,YQ,^Edf0FMRfJlUOoNT)\"98T*<W=cP"
    "PlMKukPm\"3LB3>5nGj=)i;`<H[/VWUrVp^6Sc>tr\"p!fa%KM4`\"on>r+odE\"MuQZTaSsfkli:YtQiK)Fg&KCu.K>&$G5uFZ9EL\"M"
    "p\\kU%`W'NL<WM1\\8cVll_uHY6TDtJ_p&H!22?BBKjT(GEFT2aMdJo(',liu)LAmG<,6766;#q1,Q2iuHeGg!YhuA3+%0-_8pAZ*5"
    "-NMKk'`bN=aoC,r!s-aJC]FhD@/]]s+on/5bl8\"Mo)AmoL&bBWW;t6DK`MDZec,+=hZ!uaU&[siLB)T!!rtplFoS-8kQ'H=#QZX["
    "TDscLhu?\"C^&[U$eGgNh#li<O=TDD#560^Cbl/X`bl8[`6ND`;VuPfW1B9fCoD`k1GlXN=Du^FL%KjNI#65kH^AeN?jSqdOl2TiE"
    "k5SK^.fc(>70\"\\8GlWHrXoD/s*<=4]MZ@8f-NN0+$ih:H&cddh_Z/$`;ZBMmdJo=.K`DnhF9\"f2f`6m0EW>b4=TJ-p2uk$\"B)j(T"
    "1B7sd@K.5GRK\"?/P5p4:JcJ^JkQ%^b:B<3M<<6_4[/cfu]`/rO:&mugErXelci<D4!!(LJ+onM?,62KZ(]Uf@jo=KCj8cUfV>p2f"
    "dJkZr:B243@K=gU)#q_X])Sc1f)O+sK`?H\"k5RpO-id6Ij8`'X4TL'65lfU<;ZI.)?2l_]8,sM-O8jD&rr8kqYl97Sk5VjhYQ,C<"
    "?iZSpMubX5U&OHZs8Th5j8UA)OT04u]DqL&L&^rLciD5g)?<e:aSn^/a8a!UWW19CAcOmn@/pW7.0!BLc2UK;_Z/?kd/QZ<q#AnF"
    "=o:Jb[/XqBeGhc6c2Vkcqu?\?h[JqNRE<,b5ZMu`])Z]!u9E3K@B`=t1/co>Za8jil2ur%>s8IZOBE2?<_Z(bZWrG]lXoC6Y1B9cC"
    "R/cRR$NO0+R/h^9\\Gq6_qu?QnkPrd,>QE[]J,^hq/c_.9huDR5U]3d`K)g5us80t>`;f9+=TJ-p=9%jkl2MV$'`chc,lmoD56(6T"
    "$35SSPlD*k\\c7*X^]XH57KBFf*<H!9A,cQ0!<CRJ_Z)k$X8gHEPQ51nWW7YOAcM`/gAf1m\\H#,!)?<2+qu76.JH'QgaoA@?2#eTs"
    "j8X3$$32^ZR/i*FVuU0)5lU6P%fl;&GQ:85hu<]W_uCDN#lk/0A,r>'#69)Me,O\"ZYlAD<4oi_)qZ8q]=on$jo_p3<1&tqeW;k]R"
    "`r?nV?N<7iYQ-BXo)RGC/-)gPs8O_Pqu=/*,60_(!<A_k0EC,5!!)Ti7/n,)b5_>;>6%\"j:&o24/H@F(&-\"?a2ZW.C&-*XKiVtk;"
    "$NMdZSc@CC=8ra1G6!-o/c]Pa.KCt![/f^rk5b5U<<1tWL&X\"1Sc<!r`rHkT/HC+sNrL!sHiK?1^&D(5K`G6UW;epZ1]Ue\\+omQ%"
    "lMn-iZN#j`&ceL&]`7-on,HVl4TMhg]Dk1s1B:GU7KAVO`;a$Ao)C0=l2M7oL&_V^q#BLU2ukB-*WTpS/c[R*MZ;r@ir>5B*rm#U"
    "Yl>=95Q<56jo=fLnGg<(OoQ3s3raX-&HH;?0)nZH,6.66:B6CTB`;B=V#]$F[/Wc!Xo=Ud*<9FHM>qc\"7fUU00*'f-7f_`P$inNP"
    "K)f`gc2S1PjT!@$IK5u>*ru6=5l`#,WrI>E'`X[&f)P[Jd/Om\\7K5gW\"9@rkY5Vo17KBUj>liITg]4>Rec14#>QC)g;?')c,QI64"
    "eGg6`3WPTJOT/nmoD^ZKkl:V^L&[_E<<+3CPlU7POT.?@FT5_JFoRI$s8R?Ebl:fG2ZQAKp]#[Bp]%Dr`;fE.)?;Yq(BF%+C&fdb"
    "!rsPGp]\"Fr:&mug:&oM<$ND@O2?0`WT)Wp51&uh(ao@4ug&DlgIfDG/UAn?rL&h8Rci7JT/-#)<V#R%d!!(RM%fh+[bl<Y&*<63B"
    "q#>pF8c[!5`;bAg>Q@n,?N<=kbl9X&'*'-SUAt8nmf3.`kPm49IK6#@F8pLao)E>&*<8,#L]=XZ,leY[hZ\"8iFT<B]]Dl\"6quMu\\"
    "qYq0.b5_SB.00&@U&J'm;ZO3)^].gE&cZ_J)uu3'\"orH>#lo&I>6(c*T`;V'h>c@3[/[?0YlD-20`Y/Qq#AbAaT,oQ4TP<Y7fW\\m"
    "%fcq:bl=44VuHu%*ru0;=9%\"SaT'llS,^/$9`HUC`;`I11]T?4q#>F9@K=.B&HF9\\AH0\"9kl7aa3</gSnc0.\"!!#pt%0'i;VZ<dt"
    "jSq.<V#QMVVZ.8/0*'/p#QXl'9`V[&GlJ$KA,nmq<WJfm\"99A@56/Ct.0'_U2#uJ4jo=3;XoB:>^&L+m@fSLh;ZJ'C)?<2*$ij''"
    "*WSM,7fY\"=V>k<1ec=+tJcGcNY5a\"P%fb#X3s+\"5iVt>,*WUKdWr\\gkG5p%lV#QnbS,[L.;#r`YrVpL1AHA1uT`>,p,QLmFMuXXo"
    "1'%(LN;k4)Hi\\Nnl2PQ\";u^n=g&KS$eGhl9P5fe.d/Rn\\;#mNn<r_1Y#6-4TZN.313<62]=TM:uS,_:Di;`0D9E8)nNrNnq[fEZ5"
    "4TAmk(B@>5]`89;AcS8\"LB%&LFoR$nqYuHR>6+6no`2,pYQ%Auh#=h`o`#m2>loHS]`27;TE#`,(]X[=U&P`*s8T(uq>YC66NB.K"
    "k5Vsk$37%)&ch4r#62=9L&X(38,oal56#6qA,tHcr;YIMfDg*qMZ>\"&8-%3@T)T#qU&R1S`W1>bOT8/W!<<9',QAS\\m/N+Ga8e[0"
    "+TQ0WSH&Wh5Q?`CpAZoKir=6&5l_l)+9?N_9E4G[MuO=g(]`e!W;k<G7KI3'S,^\"u[f7`U;#c(GM>q5hg]%Z^L&\\.P_>be]i;g1`"
    ")?@8H:B7U!%KM%[Fo];WjT'#q_Z)\"aK)Q#T*<?'=(B=jDo)LTI;?-7f[f7HM;#k))H2t,Jh>UOVC&iP[Rf@I03rn1<B`JqLo)J+W"
    "-3,_\"Y5apj4903tG6%L?O8o:]NW>^ONrM'=df3t\\o)<J+2#k>jf`1aHg]%-N!!'>)Zi@$)o)CHFDu[oZ\"oa/T.0*WRp&Ak.eG^0^"
    "r;Uj=+oe&3Q2p+JcMoQu@/olu_>kq^DZM0b^&MpKe,S/&c2S\"J)uu$!AcT=?P5nJ\\:B522e,Osu0E>ti/-(;&8H2'X!<.6DAcV5u"
    "L&a[BTDp&7JcHekI0&O1U]>-/hu>h><re3[1B?G7q#<VZ4TJ:W,QKb&=o]$4fDcuo[f8o!%fd^P-N4/KYQ0meKE1oK0``$idJj7J"
    "+9AbJ2uo6Fk5Zh/rVsq<-31IR?N4(,aT/CA;ual:&HI@^SGpJ,<r]E'VZ=\"%l2N+2iW#GJG5p(lci9(,XT,L)G5r9Ui;['_\"T`38"
    "OoQp2!<CRJ,QGIV*rspmp]$fb7/oOQ3WK?a_#X<2*WY0u9`Ujd;#al&+oh`Gq>lZXdJt-bj8XT.MZ=1d2$!4IC&di*(]Yc\\L&\\@U"
    "mJf$EYQ+7o[Jo7ef)HNc2Z;)(e,Y+#DZGRmFT8iMg&K(mgAiQ#70&MOB)eS*FTK\\c/,pLf])N<@?iW=i&ca$S\"TT>=*<7_m_>rKn"
    "2#tYrOoV3U)$%VU8-&)XH2rBo/HBA^@fUcR&ceX*0E<$l-iYn$1]ZY;;ZDjZT)a3<1&s<7L]7kb5QBL<a8Z2@7KCR1&-3RInc&Le"
    "_uCeY`W.ptHiQ>1:&j/P\\Glg6!<B\"t56.8Rnc-r8rVodrNW:U1#QS<6#QYP<m/K?N[/f1ce,IVmp\\tj+nc-c3BE78r+op-lBE75q"
    "3<0EeAH.DaD#_$F3WRY/f`)rlAcUE^eGdPh`W$qYZi:U;ZiA,HC&b76A,mhS5la^\\.K4kuHN2Lp,QD-N\"os5TaT(,t=8siOV>hh@"
    "d/VPo/cZ=\\-3+\\ZV#H/L*<9.?d/`D1\"95V*@K5Bf>QDS>_uE.*&--_NR/l@KX8qnmV#O3j3<8RL`rP#s'`a9pQN&<4OT6L(Zi?a!"
    "ao>NE?i\\p\\0)niM\\c:IbL&_2Rl2KiFR/b/,g])a&hZ2+)SH$/\"&c]NCkl:AVMZC!]Fo`Zb5Q6iGNW/VNbl;ebqu.9/])QmP@fWY3"
    "R/fk\\:B1Frnc.SJh>`$+<rbGbeGk4$S,kPKK)hhG]DiiNjSp/!kPhO_p]#44\"9,%rhZ(4f+TI)pirDXNK`LrJaSg>`FT=c/p&7hg"
    "Zi=D5(][nA9)mKB<<(kU%KIdT.0.Hh$ibYUGlJrf$ih(C(BB6jp&@P_kl52oL&d87N<#FJ5lf(-8-%fP;?5JO3W9cn&HE+;S,c=_"
    "V#LGr3rfHcXT41YRK\"?/g]3K;G6!0n\\,T5()ZRnYXoOUbErJ]2f`,=Z1]LDSS,^e6f)Nhl5QBmG0E>&O+oj+n>QE1O:&rH:_>[X="
    "$NQUp+TS28K)\\:?aoC],LB(6QM?(Kng]*]B493Y+'*.7rI/bu&^]8NX$ii-`+opX',66[%PlSl)h>d<Mj8LS0+TTO^2ZKfX5QB@8"
    "('%&/ir.:*70(s>1&o/l'EA::o`(H^FT)7?,li,g1'\"Z\\3<87BOoHU+V#T!F%02puGlYnbG5p%lbPr%P9E=;V)up]Rmf1u?Duf>+"
    "3WRb2e,N,A.feB*-ipFL\\c;!rec3JcWW3n9_Z,/emJ^Vr/HON(0E58V7fV0A!W_Qd/HEll$ilar0E9>tOoPmj1&r^&?i]$]GQ>nd"
    "q#<S[=9''9^&M.6!<9\"trVn8FE<*]PY5Z]GX8`5$=9.%Sh>[uc%06#!:B9PW)uuu</-%$tSGtJI1B>i%=o_(nCB3MsX8i5!1]Na?"
    "M>t`u,QRuI5lhi'p&P*lL]B:4NW9[o?2r.M1'0]>jSVgS`W'3CU&^qgX8d;B\\Gtdn/HIp2./rK2JcGKE!!)EfT)XQHFoZdfMZ7Dh"
    "&cbr4[Jt(D+9:p3^&XT%\"9;U*fDfmk3WNmog])Br^&QR\\g&C+5ScDpq^As5nnGb'<9)eG^R/['a$NEEln,MDI<WKc4OT&tnr;q?G"
    ":]HLV]DnQ)-id0IH2u1h=TEsQ.KZ4AhuC7e-ij8H!<5^mi;]\\SeGm_m*<)'\"iW!3b_uD1cPPls29`PY'8,u'Y]`A$2IKYH,eGj\"Y"
    "70\"\\9:]Rs'f`<Z)lN+-dMu\\J/Vujg8o_oI':&s/Okl86p8,je6B)b:!g]1g`%027bdJq)_\"9CXbRfDRN.0.]lli-;O]`/E@('&@S"
    "SGsi6WW/(]df@quT)c%o\\GoM.K`E4q0)s?\"irBVj+9:d.P5pL@R/^:hMuTUQGPa],JH'fnJ,o]Oq#R/h\\,V!Yr;\\>J6NU6f+TN)S"
    "'*&sOOoULA7KBt!>Q5N?1&s33\"T\\E!WW0=*n,I2's8SVgnc.SK;uhUPO8opol2U5P(]`q&4oguN2#qXs)umGJKE!\"n2?<%Ba8Z8B"
    "memt&=9!^L)ZZT3/H?=^NrZro$iiTohZ%g\"W;oKiL&h&Ke,9XSn,TuuaSu\\LnGhnUQN0PV9`aGXYlSnGMu]@I_>or&RfN'\\eGmYj"
    "WW$]6NW8qUjScId9)gjN_Z)=i-3/#eq>`GRf`+nM*WZ3>KE'j/I/g5I\"p')O9E9bI'EOEu$36=k[f9Y2aT)/;NW?oqQ2p@Q<WEX1"
    "*WN#:WrTO/huK>JZ2aIt%KP#Y*!#g7GQ9&j[/j#&$3,h^PlTbA!!!6&B`FS&^&KS_NW=A(#6;76!WeJaGl]Ap0*%C?mJkN46NE5L"
    "li0*If)YdMr;J&C9EDL#oDcT+OT8>\\=o^/Tn,M)@_uJQoU]AC6h#<Q<1B=NW!WS,Y8H9k5PlHL<^]+N?BE0^daSuDE\"9A)oKE4.7"
    "M#]R:9`PV&@/r\"^1'\"-No`#!nQN%s*9`Lda[/do?rW#@fnc./>!<L(:[f;`pm/K3KMuNbWciEh?7f^:'fDfmla8Rsr?i]<gD#d60"
    ")ZZ6)]DpdgMZB\"A=9+H_kl5)j(]asD&-#<''EDtM[/YCNc2VY\\ZN-a\"\"Tkn-`;g>IoDd;>=9.7Y/-(S.BE0^d[/]k\"QN\",ghuEiZ"
    "mJ_nA?2qD9U&]]EHiOf[(B5lb,60k,*rZfRGlVRZDZF#BmJk<.565p-aT!7\\!rtUe$35#GM?0[UXT1'UirD7C3rhMGFoN*T<<2[k"
    "&cgbf=9-#6QiI?l$NCM8ZiH*d)ZZ9*H2m(-])^I_:B2gC8-!9%[K&et%KYenW;utu\"oq9r+TQK]MZ@Gk\\c:Lcs8R$<f`)B[1]Yi$"
    "lMo$,6i`PRRK%L2GlVpd2?8^9%07=H`;a-DUAkf*Er[ZhB)mJ__uDk\"&HMe0_#WQrh#CIU9E@3URfGMM&-7pn/-+W/_uBH38H/el"
    ".KFeqj8W!W'*-)R\"99bKOoHC#M#TjBV#R\"cH2l\"fi;X\\qdf4gt[f>dq'E@4p('$o+*<8S0s8U%;qZ!&b\\c3fQPQ9eFJ,l)=eGeA*"
    "BE2B?Zi:1/'ECi-DZJSl=THPD_Z-/);#pOp>5q\\)li?2JT`Fid9)q'Rj8O0$&-+9_L&g]B&HV8!<<\"BI7K>CIb5SXD!rlI*pASS'"
    "NW8PL4TO7:r;W,_#ldBp)Z\\ap[f5Fi&HGr6V#]$F=TJ0oW;u,]PQ0)1*rh#rmf8.DlMo-/TE0$4e,I)\\?N<Cl]DlRF3WU]1PlG4m"
    "lN\"NrQN(4j/-)RJ!WZs83rlklli0?Qf)Ld1:]LY!G6\"H=BE*,S6i^0cL]F7O%KManbQ,rgf)Ld1*<6lUZMuHU4TIYGbQ\"(4AH,$t"
    ":&lC9OT0_/C]<5j1B>MrHiF*GK)_qP(B?5k/HDsRh>aVW$36@k%KPqsDuZ(&$NU)(o)G`iEW7?b,lm*-qZ$6h3<7_3<r`a/ErX&W"
    "H2o>n56))l\"ootL[K\"eWcMsU<-NKk?HN96/\\Gm0Ali0i_;ZJBKW;i^o\"9<BA2ujHhci;YuhZ',Gli/U<.f_C+D>tXW3rctqli5'+"
    ".0.']<rY8^3WSdObl53Rg&NQ$iW!*^O8sk3%fjlS$34oCErUIb8H9q7rr26`JH/sT!<CFFk5XE>[fF_REW>S/.f_F,)$-9/cMnFU"
    ",66s-ci<V;mJfi[)$%n]D#b\"F\"p$7TJc@\"qTE\"`e=oa$O!rpjO)?<J44TMefblEP!7K@$#Z2_rF8-/M`iVn3)$ikkZ@fRPO5QF[]"
    "0`]#iOTMBY$37j@5lcoEi;W?KVZ?>g'*\"@#j8K>`l2Gf+FoR-pC&Xq.D?!i@@fS(\\:B6%KNWg7\"fDh3<+96TaDZF,F&-8=&HiX-D"
    "]`0;XR0*-_XT$]K'EF^)nGg0%U]2A87K6ZnYlXk'Z2]CTp&?iJ+93hk\"TV$m*WXXf#63Q[r;`nu)?ISPbl@D;\\c3?DPlO5Qnc6N+"
    "l2RX\\]DsPa^AcdbJcH5[&-1qo%KKf89E,A\"YlAeE>5XN_L]<&.[fHC->6'9UMZBFM[K.6GD>tRU]`219$NP>MC&lW['**:X+TMNC"
    "Y5l06*!\"^mg]-=6cN!M9jo<9ud/RVVNrZWhYQ,sLP5mNApAaR\\9)tpk_>fGoPQ(jfp&@G\\=o]39+9:O'&cNCCkl80mp&Fge;#h1."
    ":]R'dFoXu2)$'+)/HEH`N;s:cK`9C!@K1<Hnc)/\\nc/Oe#6;:8l2KiF&HZDAc2QAqkPked&--\\L&cflMKE$2sTDrU(PQ::SG5lO^"
    "Oo`H$LB+IV;#r'EDZM$[;u]8dF8uIFi;pFfSGpV0f)K=^*<3,>dJlT7e,WMNlN!CQbl;2QblKU%lN,<1WW,ZjhZ%$b^\\pP#MuUTl"
    "`rGl6*rsUe\\c=A`U&j``[f,gt;ZNBgBE,1:('$W#a8Z\\Oh#DHriW!Wl_>iZt?NP$FY5`#6&-3CD('&:QX8_;^[/]Im*s(-r!Wb@_"
    "nGaI.%0*p>OT1%8T`:2SKE,ohK`>TaO8o%W3WbKE+TNqk\\cUplA,g]O>Q<FX+94P)UAo<97KC:)EWA6&(]J(J'*-5U+oc-Q2?3dY"
    "i;Yb:PQ6mIiW&oVq#@f&[f8)`hZ'k]8cZ-s_#MsbeGta4[Jr&`D?0#'C&f4RfDd].B)_l34oe=Xao>WFPlU%I[/[`;)$%VV^Aq(1"
    "L&XC<B`S)2*rsI`S,_.A#lr0KX8gZJ'EG!0_#G#HDZC+Eq>V$,^]7=5-3081.0'PP)$#cu=o^be_#O',,la21;u^8+:B9/MD#bp`"
    "W;Q_s.00>HnbrptPQ3E<=o_G#D#iYr%fu(tY5agfS,`Zl9`V3p;ud:*@/pQ55lp]ZL]9@7m/Zk[/H@s7(BF:2M#bp%-NT>0p&JP%"
    "WW6?*+93nl+96!Q(B?Ms-33i@_Z.(E\\,`l8bPrpiI/jfY'*)\\Fmf1`8*WRVho`)l0*!\"gp0E8]c=THD?lMoH8:&rT>DZ@iYkPp;;"
    "#QRj)qu@N5qZ\"G44TGZd!rtLb=o]rNrVt\"?3rg`1YlOY#ScHA&JH(6&:]VmDSH0&t'*%Y*o)>3\\[/Wl$ir?%Z1'\"ue=9*XG,QBY%"
    "gApjG%KK3'$if&`o)SUc7/ojXT`@R_qZ1O6B)]+9'`dS#3WIS/OoHI&8HA#Tci6$*XoF+UY5NeL\"TMd-GlUhE`Vj`SrVmc9B)aC]"
    "C]LgAg&K@udf=@f!s!NF-NHd>)?B+(PQ2X&UAkQ#*rm\\hL]I,J0`V4T[f6L22$*.Fh>a#DOoQX)]`IEu!Wg(8A,e\"YblGia\"9?OC"
    "%KQ>)EW6aQ@fUEH0*(8:HiSp$MZDQ6C]>7PEW/]5\"9=bg55prLmf![r.0*u\\>lZ#JPQ,J!j8U\\2ir9PiE<$IK_>eER[f?C,PQ+bc"
    "huBVShu<ZVN;l*@e,TIK,6@W?&HJ@$'EI=r\\,c4%A,_/];?2@L2?4<fNrRW/jSoPeOT04uV#TBQ'EGlJ!!%6CV#S(+aoHVcK`>ri"
    "0E<m/1&h4R:B'&Km/I+en,E@fK)Z_g;#k809E0/8O8ojmf`(sPli18jf)JJFmf0!]lMjEU1B=BOV#T-J%KJosmf2VQo`$ZH$33*e"
    "p&>F#C]=eCVZ9!^/-,_MqYr;N!<?!sZ2^6l'`]EX_>bYYcN!D6!W^=A\"T\\N$8-&#V4ok3Shu>>0*WR_k3ro*VOT.iM=TC,U\"op4T"
    "1B>VuX8`D)FT;gL!rr`0qu>RS<<)ps6i]gZ(]^]<V>uAN[Jpm?DuWN2561Z^2?,oA9)qH^B)mkjj8[.!3WS%:B)o+8T`7R`r;T@h"
    "4ocW(1',Z#O8s\"pjo=]I0*$J%d/XLRPlRT['*-P^a8jon]Dn)pD>ro%l2P5oh>W`?i;];HL]9C8d/U6K$38f[T)V.X8-\"YMCB1+/"
    "d/W5.#lqgAci9(,$NM\"DoDY-X)?:iZDu['C<rPMf2ZNs\\WrRJIo)EG)bPjO&?MpMs/HDRHblECrIfJ1%'*.\"k;ZJ`VIK,<-3rm>%"
    "j8U\\2NrUp60*!C#>6$,Q.KPq:li.1iqZ\"nA<<+QM)?@,CiW!6b+TO\"m;uldphZ%Nol2M=qG5rW`jo6%qo`!/89)q3W]E$4V&H<%:"
    "<;tYPrr5dn6iVrB)ZZl<@K?6(1]Y8i*rinQ+TTggm/QANWW!8*\"TGk0>5uJ>'EHhdgA_BY(]_GP\"9D'lhYe`#AH4UhF91.r0`VR^"
    "q>[/h/H?mn;ZNHjGQ4E;/,pUhXT)N+WW;hnh#A;nIf:5b\\H(.Z63,..c2k6N%fd:Da8_b1P5\\G]HN;(d_#Hn'k5S0X_Z<=.8-1RI"
    ">63@U-ia2G<<\"6EVuQo\"\"9A;u*rt:$L&dnHdfCNiSGi0]\"oq-nTE*@;V?#!C(B>c_.KM^5!s%`g=TK09>6\"Etn,ID.OT7]J\"98f0"
    "(&mk)(]_DP/,tY/0*).Tm/QGP$36@j8,ihp[K'V6/-%7%/HE?_B)jRa5QQE9SH.jQ;Z>eXD#X\\>('*Ru-NNT7kPrC!KDmD%kl=]^"
    "WW,Qj.fer9U&]-2'`biGqu9CkVZ8\"CE<,J,q#JqE0E<R%[f<r>fDt^IDuf&#\\,I?J[/UU93rlkm3r_GFg]&c(]DsJ`n,Et\"VZ1**"
    "+ooR]S,Y/CL]NS:$ij*&)?=gXc2]!f[/^m@OoM?[&ce3sA,dYNV#:c'df8Y5'*&dJ)?@SQ?2o`[?3!Ip)#t<M:B8`@b5W1V494UF"
    "!W\\>_LAu>qDuenurr;EdHiS9iVZ5`WVZ<e!U&Iad2?4BjYl=h,XoBgM\\GoM.^&W<U?iWau-ikXpIfDV3)$&n#'`^2n`;ol:f`6X)"
    "*<9^O)$$c<5QE)1-ic:.ZiE>k3rnaLI/nBh^Ai0Q)ZVnuq#?obL]@PXeGh6')#uc\"fDcKah#HO:h>\\Ps;?1tA56*26!!&Jf[Jp[9"
    "g&LRAli0f]qZ>IN/c[*rP5tFYOT=JB^&Ncd4TISEI/s*CSGsf6*rmPd_Z.XU`rO!V]Dmum!Wc7\":B/92BE6$O,6(@;_Z-tBXoOUa"
    "(BE_\"\\Gs_ON<\")\"$NWj!D?/Ai\\,^XNjo3@$f`1XEKE1!2I/e!_NrZ-Y?iS4IlMjTY6N:EnaoJ[GGl[:5H2qFS.fYA*aT#?@h>JZ#"
    "0*0W'd/Os`J,\\+#GlWNt:]SK7\\Gq0]0E;CZkl@%M6NE#Dec1:&mf-8cB)kL&q#<)MUAm.PPQ+;VPQ,M#K)j'o=TI(Rrr5dp49,ik"
    "]`.O%`W+HfnGfoq=TA9u+TMoN\\c:%U=T<[IO9\"bMhZ%3g5QDT#OT0k3IfKBI/caB#T)[RFci?W;XT7G^a8a0ZaT&=@<<*m:T`BZD"
    "RK18*^]3m)&ch\\*>Q9uh&ccMDm/Iq'f)Ot6])NNG49-]-l2T`Bs8VKd5lgoa3<.t:5QKsHScE'rB`Ri+g&DZbiW\"c6I/gJO=9,6\""
    "8H8hmQi@HoH2l\"d7f_'>(]_e[2uaHij8M@Fo`*,7F8rlPVuQ>e;?.R7.fd6_a8cYLp&F^b@K=XP`W+$Z'*-G\\jSo2[m/O$ad/W,*"
    "0E<[*Zi;'H[f8,_0)uUbo`'RDYl>%1:]M(,Yl>.4pAb0mq>^$b_?/fu7fXA+g&F\\Fo`$B@rr4kVg]'86@fS1_OT-m4pA\\4pK)b`J"
    "o`(H]gA`,mKE,0U=9.Rbo)Hu7^]/NY3<56BO8nVI!WY^jJ,d^lScJ`hZ2b%.&ch>\"?iX\"';?2LQ,QK1l\\H%$Xkl3^E.fcXLg&Dff"
    "!<D-ZfDd9!^B-Isl2TiEh>_g%+TP4:cMtoa0`Yne3<6Gd=90HCi;fMMOoY%P:&oD92#h=kp\\u?9*WW\\L1]Y8iZ2Xn+kl=HY^]+96"
    "s8Th6*<7GeqYpTsTDp,9_>cXt8H5@_3<5?E'`]leli22/;ZPnY.f`6B&-28#B`J27Q2g.LWrK!sKE2&P>Q$G[f`-9tci:l^I/l#&"
    "g]%HX%05bpjSiur63.r(o)B4#U&_k,Er[KdM?%u&r;T(`%006*_#H@o$33j%/c]J_iW!cq7K3r\"$NO-+;#p7f>6(#j#QPYARfJ*A"
    "AH1KcRfDaSR/^:fh>]kC&-*aO70%f:QN(Rt%09$$8H<l2l2WC;:B;sGC')]]JcM\\K@K%YTL&_Y_l2Lneci<S95lcrGb5_bI9`QdF"
    "N;l$@qu</cH2i3j9`QjI.fc[N/cUD&jSoGb<W=0Ao`#0rEWH+=-iir@B`M*4D>k.JdJnLmq>XXt_>aN99)p.9,QKk)jSqjQ=TCJ_"
    "OT4eL6NE>Or;[E/JcTB^U&Yc*;u[j<M#ZrD/cZ+Vbl84SmJi@MLAiS$D?*K4[f:XRnGhAFHN.p`@K:iV('$W!*rgNdX8gED>QFBq"
    "f)LI)DZDQnL]Gm+b5aX)`VpeVDZFq[`;ds[a8ZeQ$31Y<490U)`;jQOli1f%aT/^I\"orB<)?:WS+9=>#h>mBOnGjI-PQ)$kC&dQ\""
    "o`*8;7K>OM\\,?F0!<CUKW;lYm)up<G,QY7Okl6;8$inZSec0Uh+oi;W,Q[cA\\Gon8AH5d3a8d@a2?50+>Q=R\"^Aumcf`-C#/-$[j"
    ",6/th&cgnj9)gmOErUpq-iVs%)Z]I/qYqH61BEmD[K+8GC]NYuXT/k3'*(W)3riXfM#L!F2?;h<8H=8?AH3hQ!WX5@T`B06rVn>I"
    "r;T:elMj-Mp]&>7K`M,P`r?GIQN,P96NC<hq#=\"fb5\\F?3rn(9$NQ[rr;Z?fWrO7Bq#>:4N;qH..KHjUrV\\/F\"ou+3jSuRe$35b["
    "9`Q[D:]KMU*r[)Y3rgN+^&[j+,6%`F/,q!t^].X@!ru0u4TJ1WH2jfCMZ8,)qu;EO8cWH'_Z.[W\"of8:0E?b)7K=_7&cW=@/HGAB"
    "M?\"RqHiMXs^&LJ!UAt)im/R+c9E4M]FT:%o`;iR26i_l?P5s)3\\,OhU1'-eC>Q4j-BE(I$`;d.C4ofd,6NCQqqu;`WkQ![Es8T\"s"
    "e,KgV\\,XAHgAVcdYQ.T$p]#O>5l^6O56-H=:]DpFTDsuPLB+(K,QBCs2?8:.s8T\"s$NM7Kbl>uf7/sgtmf+[8i;[BgK)\\jN3<6Yk"
    "JH./\"!!$L.L]>^#P5e#Oci+pb56'C;!<8Ab1B?tFh#H(-WW0X2_uMt$2ZW4E=9);#WW-i9/,uCE%KMFe*WT@D?N;PUUAmsg^AgCt"
    "iVupXScHG'bl?Q\"&HG&rq>WPW*!$!<8,remRK(h;!<=GHnGc/]GlS0OE<%`of`3i/9`ThG:B+;n1'##f\"op@X49+=?2ZO$^@K6E/"
    "k5UnMG5rif7fXV2*WZ':SH(eQaT#]LL&\\O[)$$H40*(J@0E>DZT)TW.FT9\\ehu?p\\.KJi8%feKfn,GBJ:]M10^]4lF.KEuY&-1hl"
    "/cZ\"S\\GrN,QN.!bVZ:Z9hZ*o^<<0f6F8t(r])Mj4!!#\"Zf)Ot6IfSR0dJjaX'*/\"2+TT\"Oc2dA6XoCunFT>eLWrGQh;#k&)9)lU)"
    "#QW-Lec.f5GlJW]J,^DehZ)\"'3<8\";gAg47q>WMVJ,kl7-330-*<7#X!W`9#1B@+J])OklU]9f_('*\"e,6'1oCB(^A_>eER!!#\"Z"
    "2#n0fNW0+]I/n6d@0%GM^&[^'(&tE:\\GmfSqYtR9GQ8<U,66Ht:B3oc&HILanGb<GiVu4F;u[:,\\,RZQ<WK3#QN(\\!iVpOj=TE^I"
    "gAon,iVsbq`rFlp?iLT9DZFPQNrKprHiVIl`W3CHe,YU2+TRr19E;d+W;n7Fir43&\"ootM(]^oB`W%jsgAfe)D#_!Ed/OFQ7K@W4"
    "V#WFSe,Sk9M>oX;g&Kt0kPrX(VuN+aXT(3Z:B9AR(B?&f6NEPS_Z*a=70\"D0dK%ku`;bes_>b)IpAame;?6^rWW,3`o)J(VpA^N\\"
    "?N=sDi;ZFLi;`EKN<#jUT)UqR+94P)nGijqAcVE%df38HT`:kgDZE9-d/RbZP5n5UW;d8+)$&Fkk5V%Qn,IS3U]2J;-ibRoWrE_4"
    "!ruF'*<>='*<;-\"?N;2K%fnHd(]a++OT1%7q#BOW*!\"gpnGepV5QE&08cZR*o`+@ZQN+c#N;oOM$32d\\'EBifBE.l/YQ.>srr3?+"
    "kl3.5mf2JN?2u/LnGe:E\"TU[chu=Yr[K#q\"=o_1pli37Mr;S&CnGhYNK`;/Thu>M47K=n<k5R:=ec,pUg].6P+9:X*q#AD6jT#&U"
    "Y5n.nOT4hM>5tN#7K>mXdJtHk&cdjiWrGTie,LBf\\c67AcN!P:V>s!a^]64l=9)S*RK(8-O8m]/OT4nOo)=[M$NP;L\\cB8?j8Z:^"
    "c2UB8p&FphVuO@.irABFnc.)<L]HoDAH/2#XoJ%nCB3;m!<=2Aqu;'D4ok3SlM_%h^&Q1R[f>=d/cbYG&ca6Y+99UbNrXA(DuW'&"
    "CB%34RfLV2Fo\\]G,lcj'U]<:QL&^'1@/qYT:&eK!(')nb`;^YT8-&,XVuL'&+94b/YlIl+OT7NEgA_-QrVt7E1&i[&PlQdCIfOot"
    "N<$Ni_Z,r&q#C-h$NQt%E<)L.Zi;BN])P\"qf)\\/;NW:g7g&;ojB`?\?YIK-GLb5UE#WW2PhS,YPM#67$i1]M:l8,q$;<<!4(GlN?q"
    "_Z(q_\\c4emBE(O'W;j7)g&M!Mo)IYJZiASU#ljAniW\"c7r;WDhXoH]Jk5QJ&ZN/q`h#B_A,6/>W1B?51=o\\p15QA@qrr7TNB)pWa"
    "W;rdqjT$_062pudO8baNa8[gn$3Hn#o`'XGX8pWI'**@Zf`$a-hu?1HGlJT\\iW!<ddf5=-B)a+V*rr_Km/In&9*\">YEW<*?%fZb6"
    "nc-T.fDhZH:&jMZ`W+]m-NFJR;#iEQl2O*N$NSKPH2ue$QN-p`Q2i63;ud($])Q\"8oDa^J$37a=]`559C&_`EiW.O/b5ZP`1B5Z\""
    "p]!)N*WOmp&HLPbaoC<!XoEkNe,Q6E:B1e'70%0)\"oo2770)EKY5cH@;?*!_\"TW9:Sc@LFmf#fYirAfRs8Shn)$)8gcMoKs-33oB"
    "P5s88FT2=@]`/]HhZ%3fi;\\o>;uj`60`^nHOT1dLSc<.!EWG(u$NOZ:\"p!KZ+95.:])NWJ3WR\"r<W<F,>l^i(W;f9d\"TZOA'*,?<"
    "df2?.2uoEIM>mPUh#>Cpmf*n!q>UNs)#qDNir@I,R/jJk/cZ.Wq#>R=0ECbFS,_gSCB&JWEW9>E9E;j,_>e-J:&s5P'`]Q\\@/nFM"
    "ZN!#ejSo>_iW'8aB`JbGVZ8(EK`@nKjSoSe_uP\\pa8X?`o`*A>;ZE$``rPT/iW#>H+oj_+UAjcb\\Gp(=Due,_!W`T,df;Q3-3<W8"
    "'*7\"j;?0)bquC=.`;e`p560I=q>[MqYlD]BYPn\\,G5qmK)$#!a\"9AN&M?1fu[/[];-3-R:jSd=&^AfAU%027c@K9a8YlMQ>>QGfE"
    "')qq2+op0o8cUpRYlEDWj8Ue5;#d'dAH7Pe-NMj\"63+Lq/-#tVSH/B`K`Dbd,lnGTHiIFQkPuk-^]5&K*<66CJcI5\"6NBp_V>ja\""
    "p]&S?C&jt/j8Z\"V\"p&*2R/jMl;#on]kl)M$[f<6)n,G*BZ2inaaSutT9EF8S*<7MgnGfHeV>p8h:]Wf]q#=4l6NC!ahZ.TqqYpZu"
    "#67^&p]'LXk5UkLc2c8l_#^tD!!)TiL]@&IUAo04'*'<Yqu7B2O8kFE:B<ET:&g\"HFo^M%/-#YL>l\\(.Fo^J#gATJ\"df/M2<rafP"
    "irAfR0E9Z(!W]h3d/H-.#Q\\<5Fo^G#70\",'JH3=^k5X6:q>Y+.B`K7UG5j`+;uk5E=o_+n5l[GWf)HNddK#^8TDthhNrV$:;u[\"$"
    "K)kB?\"998>>QB!KD?.KQ<<1MKT)YqmhZ/H3AcID_o`$?\?*<-*@e,W>G9)qB\\dJt0c[f8;equ70+`rA.%q#DcBDu^UPH2\\0P,Q@iG"
    "YQ0O[+94;!V>d=l%09-%-id!BO8fLdVZ:*)b5dD\"FTC:uPQ0eG;Z;%B5QL<R:B67Oo)NA&JH1<%.fcpUT)a'9`Vq%],lZj(#QTSZ"
    "3r`(Wf`.]H8-)fm@/j@/g&KY'^Ak87nc+1>49#E`rVoRl;ZM[SE;pdTrVsA,N;sXmP5cF\"&H?);=TK3:(]R//(')>Q@fSLh3<7e6"
    "6NGsC`;g_T]DiNFY5_&n7K=A-nGo9`.0*]SX8o*u'**@[V#Om%5lf:3^&GD>d/V;h'EGuMn,Z5`4oe\"O@fS7aErXkn@fVPi'`brJ"
    "%07\"?rVlcq6NHKP&-;D&Erael63!>QdJrV62uf0E;#l(FjSpk4HNAj$VZ5l[c2^E9P5p(4p&BOA@fJ\"[U&QhI#lpIpOT7EB7fWGe"
    "^Ae99qZ!u&:&g[^rr8&Z7fOq<B)iVG-iR'F*rcHF7/n&'ErbS+%KQM.IK+0cQ2a#J#QSH:rr92%P5qEZ)uqJhq#>C8Jc@_1VuLW6"
    "HiPu'h>_Qr>lQ8Q:&ldEAcRqn;#gt(9)p==dJk!_d/Wk?q#;N=YlEGW;ZAHPMuPL3+93)UL]8q*HN-_?1'\"T[N;sRki;Z+DZN*&e"
    "!<Din0`M@WTE\"<YErahmpAjFWo)CKGP5pI>O8jt8irA'>GQ/?WXoJS)fDh9=q>[f%WW+7DYl>L>'EAaG_uN.))?;DjhZ*QR4T>fi"
    "'*.k.HiNsA&caNaqu8YVe,SJ/@/m#&>5r17\\c;$rTDtJ_p\\lfG4p!_Eec=M*V#ZGR2#mm^PQ3rK!WgIED>kj^4ok6T`rN^OM#U<P"
    "\"9>h0f)MQHMZ8b;SGt,?!s%om$im7+M?%,e\\,bRh%0>)\\a8aim8H=>AiVs;dkl2@tC]L[>3<50Ai;\\0)fDdi1?i^$(>6&C;[/us#"
    "JcPBAh>c[<%/sc;h>`uE%fd\"<B)m)TNr\\8@MZ?HO$NS3Hl2T'/K`F^F.0-\"@&-->CFoP8<(B=L:q#:a&!s$[IR/g4eGlV^\\+9;$5"
    "A,jdQeGgiq7K=Y5eGh6'3<0iq\"9=_eGQ3p-B`P(3+972s)uu!!Q2k1in,NLiL&fm+Hi>Dn;Z>_VEr[9^*WVo6#QKb_8,sV0Z2eS="
    "@0$-'.0(^qb5[Y*`W4oro)Grp6iV0,.f^Uj*WPa2*WR/[QN1b\"_>cRrhZ\"/faT15uqYtsD=o^tkRK)pZWW;ts`rG?(%KIFJ)usCI"
    ";#nl@,QM-M<<'o:&cgVbqZ!)c^&JWDL&g?8jo5D_U];22/c\\WG<<0f6EW>8&ao=-s^AerL:&qX$6i`)Dr;W>fA,toq]`.6taoHSa"
    "XoPj0)usCHnGs:'T`>T(5QZoEB`Fb+kl5,l0`UJ=K`ClJ_uSTn+o`be$iu@fd/]O7?iT9g$39#a-2rJq;#GM;RK.7*\\cD[.ci+7O"
    "2ZTNObl>-O*!\"Lg=oSI%ErbY.]Dq$o4o_ti?2sWu`r@^mM>og@nc'R/ci?f@@/uo!_>o\\uV>jHoVZ.&(j8dO+%fjiR$idI3#68`C"
    "_#K`$\\c5%t+ok17:B\"DuqYuKSjT!m4o`%;Z\\c*NK<WVsprW!`7,lpL9[JpU7&-0EC&cf*8^AeE<.KF,^p&G<taT(i2kl43SCB*)h"
    ",6/P\\Zi:F6h#H./NrNDc\"op4TJ,lPJT)cn28-&5\\!<UpSDZ@fXD#_QV[/]Ro#lrub(]\\OV&ced.:B1e'qu8PTfDdr4AcFOcOoXbH"
    ":]M=4/cdC$;ZPGLB`PmI)$&7fs8P%X55u,npA`G=i;a>f)#t`YEW;[3&HJa0,lePX6N:<kT`:/T9E4/S4obZb*<;3$V>j-eqZ$6g"
    "+p$O\"8cU^K!W^+;\\c2j6%fkkoT`939/c^S)C&cEVf)Lg3*WV<%:]DsF@fUrXi;Yk=gAW;s\\,ZI-8-%lR4TIMCCB)HV$NT;gYQ)68"
    "HiU8J(B>!HL&YEY?iYEOqYqT:r;LI3:]UIo\\,XJJ;ujW3/-*imHN+BQ('#'Ll2\\Hr'EB?XRK-\"];#g@k560dEo`%G^p&>s2,QJ_]"
    "'*)PC9`W*2O8h*;7fX;)b5]$PQ2`64VZ.b=c2SLY_>j`>?N<t(U&GB!HN8KpHN3pC(BC*-o`4I\\&cg,T%fd@F9)gUG2uo!<LB.2N"
    "nGd5'$3>k]L&aL>qYpj%OoOtOli65LNW?orjo6P*\"p\">r0ECtL_#KJrNW04a-iggX`;_ju=9/!mf`4;<\\H!9C4TO:;g&<T(q#</N"
    "/-)=B)ZLlYH2nETec/VLq#=Frmf,HNOoHj1AcU!Rjo9K(D#[!*^Af;UaT(<#rVnDK!s&,r$36Ur,QKCr@0!q>5le:l5l`Y>[/]:g"
    "P5t(OrVn)Bdf6*C*WTOI<WL8A`;eTlC&di*]`3Wa49,Zf?iTQoi;_L1;udX5SH'0#V?#WTYl?EXiVpgsYlAYB%fg)>qZ$Kn>5tT&"
    "'`]Z_V>a6j2?15eR/h4,=9)h3^&JK@DZB5+9E-==ZiSJP]`4l/WrSUg^]-q+m/P0,mf/XQ#m\"`>D#`Pq4oYumHiL,F?iYZU@/`[s"
    "KDpK'[f<]6df91D0)lagV>hnC7faM-]DsYdA,lZ2lMsET1B994L&W=sY5a:W\"opCYJGuPJ7fTCeec#[OB)oXGrr6m9&-%pqJH/[M"
    "=96#5gAabFqu;?L)?7eX\\Gls;)?A4c/HC8#4TC6<a8]fQAH9jP#ll[Y5l]aBs8EW2q>T4M.fhO.:]Tk^o`'.8blC04MuXLkgAca)"
    ",66!gmf1Q3<<03&V>n\"(nGbrX'E@b*iVudQFoX&nr;T1c*<;N-,QL74(]`^u&-8d1q>\\A4;#gh$hZ*!Ch#H+.iW$jr1'!aBK`K9q"
    ",lgR<o)I8?;ul+]B`K\"Nq>\\b?VZ5iZq#<ha&che.,ll6j-ie>g)$&t%*WRDb0`]2mgAf(j@0\"7H_Z(q_,leSYEW6FIC]Jh]qu=M4"
    ",6/ke$inQPh>`c@0ED+P#QWHUC]NDn?N=g?a8Z8B_>i$bf`/>ZM>uQ7-idu^d/R)Gp&FgeP5kR^rVuls;#oJQ6N?0I\"oqm.cMn:Q"
    "2?5T7g&JY`p\\tL!OT/A^f`1LA'`bK<&HH&9p&?KAp&Fac]`1D#pAY6qC&eM>.0)L2'EHkejo>&S:]LRtquC:-f)Oe1TE*LAKDu)T"
    "+op^(Zi?'bXoI\\dAH8t7mJeU8cMn1N:]KYY!<A2]%06>+K`;#PScHJ)`W.4`XoR&QVuCK5*WX%V56-cFWW.AHA,o+\"JH.\"s\\Goq9"
    "l2OHXdf8q=0E;CZGlXlEk5S?Zjo-\\/p&EMA#65;8Rf=!#ec.l7a8^bkpAYX'1BAX!&caumhZ<9I=TEgLi;ZjYT`<jJ[/XG4_>g;2"
    "p]\"n,%04<Gl2N=7*WR>`[/V6Kdf6EJqYjk&&-0!9TE%Ra#lm3j\\Grc58c\\>[q#<haI/iC1XT*SH-31g\\4od;;G6$q.\\H!$<nc(uW"
    "L]FXYSH!.#XoAh162qJrY5bj.'**gf;>rWWec:O+#lj]\"f)H6\\0`H4qdf<,CiW&NMnG\\sXec3A`&cZtR])R*Vd/T.*<ra3?\\,V'\\"
    "[JpX8\"9<NDLB,?p@/qVRf`-s3CB*u,^]/0ONW9Xkp&BgIM#]%+\"oi<:ao=^.XT5*qgA_]a@/tKN*<-'?j8[L+!rsYJ@fNb6H2uUs"
    "9`IT_*WV]0R/[<in,LW3`r@stT`4<XN;r,A?iL]<+TS)5pAi)1kQ!C=!<=>EXoMc.j8V:Cc2Vnd=odjf!W^1>]`/E@)$\"RT:]DI9"
    "!W^dN?i]m\"`;_t\"dJqVoF8usS('*.i%01>HV#T`[c2[>6\\c:[hHN.sag&H!jU&RFZ]`4`+)ZNb9f)PCBS,Zao)?B4*BE.Z)<<+3C"
    "8cUsQ'*.S'FoTef:&qO!B)l$62#oc>M?#C3\\c7im)ZUBK$igY8])O8]0*%(5pA^0QU&Q89h#Ac%%05Gg4oe\"OirBMgO8n#7ZMt^@"
    "495E]`;e3aquN2bmf62b^]0MuaoBTbC]CX>kl2G!!<<o9`W+!Y.KJ6'>Q5N?\"oiNA:B+Drl2Ja'TDo&qB`QT]!W_E`*WU*Y^&NHZ"
    "r;TCi^Ai3R(]ZGo(BCc@pA\\Y&'E;eImf,NO*WXReci4UX*!#F,EW=)Z#QQLXYQ+e+;?-[q4TYZb9`W97TE$A?+9(j2GQ6+ka8\\4$"
    "r;R''jo5G`b5dY'k5Hn3ci5-gSc<U-L]D]#3ra$sE;p.C-ib1eRK1P2ZN*]\",QQg'bPt69df7;dP5dlL@/qSRXoNYF4TEM'7fcHe"
    ">l]*K/-(k6J,]TKFT5,:@K>6`DZ6=.Gl`9mjoA`f:B:+gTE$qP)uq_n0`M:V'E8LA#QM%.mf8IL3r`ppRK.^8%KH5&*WQEFPQ.K["
    ":]Ck(1&rj*-iei!6NCs']`39WD#Y@Q[f;Nj,6796iW$%[F9(t5>lDnH[Jq0GQiQ1H*WSt963)]>U&X*OU&`XArVu![\"TUO_ec.W/"
    "70((&<<-S1U&V4pm/HVVYl4_)WW9g6eGm2]jo5;\\9)pFA!WE0$bQ$T%QN%Hq8H2*Y&HJm4NW<Jf7K@i:j8\\BDf)H'W_#GSYZN':k"
    "!<C4@huBeX\"oh?ubl?5nNr[T-VZ.G4oDb9Zc2ZZ#L]I/Kp]%]%mf,NPTE\"Q_Z2\\&/<<1VMR/c@L<<']4MZ5^;T)[1;^]2.M+TU!k"
    "ci>3hr;JAN^AX#jLAr%i?N7qC4TLZG)#sa=cN\"d^!W_<]!!(@F,67]C490m2!WYRegAgU@V>m\"cli65LBE6]bd/ZB2ci;>k!!!<*"
    "`rPf4V>m[u-NJu'o)Ho5.0*iX[f>t!hu<o]7fUp:Q2`Q=DZH:,3<2YOo`+skVZ;MQ9E7?ZVZ/CNTE\"<Y!rmWI])X;\\:B5D87KBIg"
    "l2L_`kl:)N<<(\\QNW>dQ#lob\\`W,H-bl7tKdf7r!HiTf=3rf?_.0!oZ.f^([[K#Chh#Au-X8]$sJH,uV(&r(M9E,P'_Z0K4<<#tu"
    "NW8,?\\c3?D>6*(OY5]XF4o?u6cN'sDA,oO.Pl?@:ao=^--NGt(\\cL@^M>uE3^Ak\\B%f`X1)$,BiMZG1)3WOO-k5aiJAc_W*1]ZkB"
    ";?33e8-!*!MZ5L50*#_eHN12Jj8T>`-ia_WlMoB7(BAg_]`4u4,QWPuh#F)K0*!g/4TTR&?iXg>=TImi,66^&I/l8,=9'TH\"oqF!"
    "P5lg-JH)2@;uk5E@K=CI\"TdBY*W^onM>lK5DuY4blMmIUS,TAdB`N\\ah#DEqV#Od%0E>#OHN=TVb5Rq2FT:>\"%fdpWe,V`50*%mL"
    "&-/@'NW:X0[fA\\oWr<8)Yl8/5N<$Zlbl?Z%DuV'_U]4$h^&U(krVn2E&cht3cMssFa8ZMJScJB^VuJdXhuCFj`rD&!a8aNd_uKQ4"
    "*WR2\\NrUp88-!r9`rAm9GlXlEQ2m*K<ralQiVtP2LB!>7T)UeM;uiosBE\"n2\"op1Sh#@QYAcK=?,QC%0lMgqd1BF<O_uAWpr;Z'^"
    "ZiBClf)M3<h#FGT$NP#Ds8P(ZG5hOB#lo#G?iYQSK)c\\f@fHf9Er``Mh>[ucHN5Gn/HF?$MuU*_6iS&)df3DK*<@5^,663n4TEk0"
    "'**sj'**XaPQ0A:<WVgjm/M\\<W;pZ5%faTKV?$2ep\\i25,6(@;VZ<4dQN/T;?iUQ6g]&Ds=oV>!K)aI'LB$cC,lkLV1]Rj_-32g#"
    "o`#L'&-.C`qu.T9)$.JP_>b5N<rbGb1B>f%M#X[YD?)-e+TGFA#6=f(Y5b*nhuA]9eGcWO+on89bQ#EX\"TXAZ&HM1t^]6LtPQ\"M]"
    "(]ZDnHiW.*-ia5HQN(h%VuI_:JcHqn@fIAILAuo,U&Xleli6e\\DZ;6fY5`5:rVpX5VZ31d)ZU6H,6%]EpAYR%70)*B'E<CZd/Q*+"
    ";ukJKdJul>e,Rkrrr2ru56&@s*<;6&oD`h1ec)lSS,]Yl!rt+WL]8S!MZ8V7%f]W2Duc%#$id\"%<WM+Yp&C6V;ZA6Hnc&goRK\"K3"
    "irDmUg]+te\"ok(mC]BFqd/Os`cN!_?HiFKS[f4YRcMoNs3rffl>lW7QdJrh<^Aua_rVlp!@K7qY_#MXY'`cea`W,0%g&KP$6ib[7"
    "ci4FS@K:QOgA_KZ4o_P^VZ(!(/ck\\GfDnYG<<1eRU&aZ^g&FMA55t`cao;hNRK!p#df5[7VZC3+#QQ7Q'*(E#&chq2e,O4``;[jX"
    "%fj6Ak5Wg.;?)=Mir?jp*<=sr63/\\=k5Y)RW;krY[/\\,FZMtU>h#Ds*W;e4EJcBQe+99slT)eokK)YuSdf1!]ScHn48cOYJW;kcT"
    "D?+2I@/m&&8,qQJ5lYa&H2qCS_#JZ[Er\\H*8cV6ZrVpI0+oiP^\\c3fQ2?*s_$39Pp0`\\ugWrBg5RK'u#T`D.ne,LEgo)I2=K`CN@"
    "o`*5:r;Z]q]`3oi,QKY\"^Aq14E<*QLdJrb:N;jUmQN-LTU&Y>sIf]0@ZMt:4h#J/inGpH+FT4N(o`&G%)ZOs[$32@PP5eVa!W]5\""
    "!s&5uHiVk\"ZMt[=b5ZD[o`&%n*<7Dd7/sOlec3,Y[K*3)qYa4j2un%\"=9&d1:B9YZg&H6rg&;liErZFEYlIT#&ci=>PQ0VAE;u=*"
    "UAkT$I/a0HqZ+P6GlT2lOT8eiYQ)TAaT!(WlN\"Wu_#T/h%fg/@2ZU)^SH/Wg3rn+:\"9A/qhZ*KQPQ7*O!!\"/C#QTV[2#p5LY5e(m"
    "WrGZk(BDDRmJl)Dm/LMp,QRT=56.hc0EJ6T*s&JD*!\"\"Y(BB0i2ZOEjli7@m('*_$p]!)NlMjlb(]f9i1'$84E`ebhG,c-6!qa\\q"
    "jUV_YB0`XZHD(F\"rJ;1IPEO-K3HKs8S3Mfgk'3@SbfD_&.Ssk>]3@3QG]/O\".]Nq;!4g00Vsqee(Kd@i8\\6i=EgoTY4oo@V)/h>j"
    "f-1S^:F&=eQ97;iqp6-<YYEG%ms9FB#*1W#(Ak*j;P=7QL+X,RT)<aD.,kXCmd<CCne[8'CD7!JIe?ImNRn3Hm/CN58^cZ-b0?'p"
    "s2DXja:uDam+]51%+]:qT`*R,<VG)@kQ77s*9QPO7b\\pG_WL+dq\\L+n#5=ML8-RW2aj9/Q#MQ34o>Xf7oZkbFg[EY9cLl>u]]^U."
    "2!6CUU@1V8I.q(\\,5D':*=)uT3qZ&YD=?$?L\\P'LBa6O'-L6*W<r;If_#aH0(B1E(Gm4cZ0F+lT<!CJHp']ab#R3j\"..aP8B)\\Uo"
    "S,LG*L'%Ileb9:?W;=C3oa*MLSbk&5L\\rgohYQ1348*+R@bLPaV#;tK\"q#hPG69;[h!lZp,83QY0D@O-JGmD/U\\0rZ(_DE!'acMm"
    "#lR0m3W:f:=p*+hIKc_X[KgRU#l3`f6O+;;_#5ecjS_%:dhGpkmgB:*NW1O8s$&!uA-J5&%HLUqh$c4MSJ6>E)YtcS_>SQWj8/BQ"
    "+pq$ED#K@`!VBVIb5lhTb8#$`Z/@A:L'-H4=Sc+ue,(9lBE$B]+9`DUp'VrESb`WqV>?ANQ.VT73;`:OkQ/[.-MuR(RKKr-!Pn[6"
    "mcgYP\"q1J2J-*ddL&dV=r=X8Kr;=b4B(\\LqqY-utV$T6PT(N^!7g)]lJGm4a1?fk9h#:1KTBLk?3<>iNd16EE4sir.!uN-dTB-Ft"
    "]EmWm8JAWA1[9,I?1XTP(&%VF+koH]Fns5k%cb89IJMjkZjoh*X!W#VcRE00&0M/B9_H[U;\\U5h@`T_:EXZg;&^sS-@I#]<On^p9"
    ">mSslC#X%4oaj[i:B**\\g>@Jn!PfBo0c)2K6MrDCh$[9rQ-rq?CCs5R$3sE)+7B1//a=>llOLW,s$-9\"p$nUC?iAF0jNZ@.BB>fn"
    "bi!pP[fO,;isoVkJ*7-qdJ5BoWu1'N!!=\"sCBZF;3#lT$IJ!451>TPCr>j2S\\02OT_#dXW:_8R!B`PCD2Xg#<2$U>gk2nH\"XnHfQ"
    "IQ;i<3Z\".`aQO39O8Tjt'E[2!cNr.geEkT_`V+$HN=#^Vdfbp?g'1I,$Ok#O)>a@9R-o@pn.!\\4Qj)FHU$t,HA]cS2')t2u=T$VQ"
    "!PnCACBS&J[L:@YbObH%H.\\hS7/3YU<=$51q?r/P3sIhDGl_=O#mG5C-Ml^7=Md$*9)($_GUb6OkRgcG3Zj%SQiac.*SF]=!s5h@"
    "oBX76<o$Xh-n2e;L^S,\".N8BNi:>;$`;3-chu^eIAM\\)XEVaq`=!Oa!HfO/^$3rcm]As\".-i!3(\\+`,uedn&q-6+c<N:?f&QJTq$"
    "W<eslY2?#\\?6M`7FU:_KCBT(s2@SR@(\\:WA_\\)2/RJk_?p&-iI?jAq%63,sHU%jQ/L]:ZcF;\\Tamf8@OnJ]:FYl\\V90`f/onaj*i"
    ".0;@1lj.M;3=Ts*YQ\"S5(^V_kCBH7;LAmS<h#_!h]_/<9VX`OJh#7l_;u:M/jpS.$,m1OWT*;Y0V[!k>s$&UI!Pmpli!Z^T`oQn9"
    "`!DCtA.C4)bl2_W>R/UXr;BP9V\"D#.&f=77L%W=GU\\WpZlP'4C2%[\\@!=Gh!\"Ser(\"o/05=5h1'rV0P%T__FhXn&UlB`jj_W>T(L"
    ":Du;\"cOQB;OTE*,67mluWsU='57,UAp\\c`;c2$oR]DFq6YQ!4u;$67BV#l8]3up$Urs1C_FnGLlCBH<gA/FY8JF,;uGRUGVT()X>"
    "JGO!Drq@68mJ6eaK^e7\"=V0^\"NVat1[/@r=`qT-\"n,ceu^^L7ZNrJYECB#7'fD(O1faMEn3pf]C1#9&/B_`kV?dYMTYo8#`a;tir"
    "U]8mOUurj\"*sp0bXSo:6P6\\SaFT7!odJSt$`X!\\,_\"oJd:A2*j7fKY4I.kMgk5auNoE?KH62&(sN:t[&^\\3uo;[T#_<sk_pJ,c)F"
    "/i8:[W;trP#R2OqmL*\\1WXah%$M_aG>ljs(?2mq;V#g,s!!\"#T.JR9EJe%)Ks$)>;r=moqoDAggn*g27a7n]i+9fCQcLf`rL'r&!"
    "ncm)'W\")Sl!Phe8>P1DYAEd\\)iV`HJq\"re;-i/T%1&^nMrW!<1_A>`NI09HCVr^/OkkUAT!<i)pp[g',8b=k<6Oa\\&^'D[\\/dd1+"
    "r;nqLE!>M)BD`P2%eVOU;Ztb[jU=?=,T8o9]^?(/V#Op'OQ2u7\"7N)X(]3b5`$ACKcMLT@jpVY8oF3SI?24'iVusjLT,;tsg'DKq"
    "#mqIL*r_o4=U_>7V?Quae0FH%/I!^-KC5i9\"rV1K<r'*2kNPSCDX_rCI/1#F-jf#>H3Fj#0`bkoV>\"=XHOhn=<o/K',js.Y$3FT4"
    "2\\=$Z:`#u.TEle7bO.+QE=&cK_tDm]h#NZ6jV1qYVZ8^UD?:+`F9ncEO9;0MM=4RE[e$'dI/`j?VY,TJVt,9Q+9&DKi;Pq<QiG;9"
    "lh5Gt:]R*^0E-V4R0+N+N<EVhkP7RI0GFQ'/,EWE<:,Yi8bq'<F7M$d/c1>#)#s]QW!B=$M>q)a9_N2oL(\\+i\"9T;@.0W-.a9Ijs"
    "'*<mfZ2hcD*X>UEp]hrA9`<E;_Yr3fn+p,a3WHl!EUWW2AGYj\"n/!GHNrJJE\"RUg:<rU8>`;s!DIfleDS,da4)uV8Y.gBh4Z1/\\4"
    "f&j=AjTBra4S8%@&do<E[-aXm0Dc=ZRh3.Z`=9och=5\"Gf+\"5X!=3lIgBT52YP6la\\-3i][M%g6Z3?`o)>9O/dfP's[eB_ce.C[7"
    ";%)+S>m^Z`_#[+5*;p6UEqGdkU&,')T+m(mQ4D7?@KpTHj:7aP7IY[>5Ot0B#R-%Vk6!a<R3a^%PPITGVZ5?>ci:lTY4N=Y[gITg"
    "@f=:XQL616UB[(P7/.]#@1bNn(\\G-0!9FIk^\\Q.Ljn8_j^A3ufL]DYPbi>W2FQcL1K_'?Kjm4bu:@*c7C@XObQ2U(OmIttg_#V^a"
    "cLs<e!997HGm:tR[Ip`hK_O1AN7Y`@3>f\"7kjTo2`rN;$qY;H8J-BZV/Ic1j-k$Ih'`!C`B*ZBo4pQr@PP\"YN/GKtZD@ccu?2j!_"
    "*;CWXN=``'E#%R8T_TTTP;tbr=8foCcemmXPo6%i8dRBU#jSJ^Onl*UZh\\tUc2ES,I/FQC9+(\\`\";N$TG8$/(n0UBlCBd8TK`9aN"
    "%MApCs$'ZfLYs*]^u:^`\\gbtlmM!/(?mtRF#l7ls1&scOs4JCVbNX+)U\\iaD[e[*9,3L*K%g:f&P6^<mWnkoCp^LFK0c)hYN=K7Z"
    ")#E;?\\M9!40E=E;)>o'U&EgnC$P%h'cP=soPmI^!L?YrM!Ped3)[ufJk7em=<<=iQ2Y[[Y\\I1^sap_#dbnQrQE;2^ZCb\"-]Nt!?1"
    "$4pPVa:!)!rY!ut?2hkVQJ_lWgB4o%)=K<)QO)7@KcHWj\\.ZRWNTi(ogDMCGoG\\5*n-LHbaU'I-bSK7N)%>$[+9*>hs5Ua&nJBpf"
    ".h:pd1==,H0a[146M:d7iV_45EWu7B+SL]fnGL`ElLG,r9^obOs$)b=Hjt]:[0c$K!#6456No[YC*#D9p_UpIC(Oc9C*#;)[.'%c"
    "ang/HIfL8g?k*\\V]-<g_!s9;G)\\I*6('P0eaQ9K*L+EEX]'g!nfJm:F?mYOU+Wg%9jjni&^\"&/,2\\W\"E(skVc^%]YWBfOL%o-YCI"
    ":'?^T.j@q.aUsF>2?6#I0$Rl>eEQo=`Z+qB3;G&YM;kfb'b&:UFl#@okVDfoYRl`X$S5=)M>%T3m-l4qI/pVEIKCMhdiL(`nKdnu"
    "aRn*W>8:JnqrC*Jr!#.EN!(ct;A&s%c.SZnr:!&JhY]=P8,M$:[/n&:V!L8(2#Q4b7.MoI&e,N.\"pW]D\"V%U1EU`f/[guRLli[\\("
    "2Y>5q;Z&*KbR#^$1&Djd[IDcIK)esU!sb@Q\"o@3Z!Pk&fJeKR&!<DHj(^XR6UBFfsFo<r_qu\\D)WpZb\\UW$7/dhA_Gc4di&dOu.("
    "*#\">2jo')oU[oYj@/'m1ZhodX:@.qr!PlJ>)#lc(SesWRh#,Rkg$C!L.-!?/Qj#D8qZ&J[TGfoViUMd!`pip!\"mjV\"rW4VV'FGKD"
    "TCj?/61r/82>#hfOn@K3eG:HDL\\0I#_&lhcg&DZPOT\"tEVsdOJCB?16^>N8qSH)CpFSFYomGMF.f)<klea4G5/F0/#QhkFc@-M#)"
    "I/Xf9_tWQdIN^hrGp#Hg.lF9p3T;V%HjB?\?9^V`,=no)OPir.`([Z#.m*sPWW#aIi-/#!9.3$L`GMT,AD=&qB1!PRtQ5G,in+O<^"
    "N!)#m%)qo@C'%ibU\\JNr7//,JQIOCX2%:Sh&H345R`BIR,3BXK\\`Z!XL)5(;f*F%q%faBH4r+17*XL^3*\"j^rE!1.jD&:CZ;<ioK"
    "c5VPr,3E5--L]jc?1D@q+pASN37k.s2um4eORi/NEW30NoDR/#4qWN'Aa.V;&,[U6GK4S\"0CFH84ln<g_YA3<8)u`H!sJi/X9lc<"
    "!PgDg@eh8Ph>]YSRJ^e0!#hd13Y^!%fE#M3A0eZ%Q22Tt%h:u)Q3fSOfDNVE1DQP;/+58$#4obC74GJ0O:4VnJa]oA\\G>V&eGWeO"
    "G4Nrn!=.iC;@un*htM]`jW:ViH3ou2([`gP>kq^u5l1B#&H^/S<s$PRJHSaDR/Y;%PQjJZcN0U.*sSD--N(dZ^Aud[XSmABL]!/1"
    "(@A@1lM^JP/FRlbcj7noe`MD_n,j^=jo1#1j8NZhLZ5c@@1Mf/f)&eKn+a6^D['q_Zi5sbJ-H%i^A.p*M$Mr<0'gM0.Hn5WAFTNK"
    "P0(ZE'E?\\S__RZ9Xq-9R1_NX^[i`NJd.WLfchO[Q-0_r\\R0n6H5niGt#5A/K1tm0ZO:2X/[/ahU+>2mdAcr&CFV9*1Zha203#2u6"
    "_=Ke\\R+dZZobFGF0cuGL#q),8Fr2e7!Pi7SO6l`=l43@1qDdj@)#n[UWW!8.)?XLMs$$em[f>q&S,n-A'Ep;kZ3)3M%0A]s!;T+a"
    "MY0CC3!KQg7fC7A4S7.sQhrlM/cbYE!rAAeE!02RiUmE^i<;dSn-jR@'*^2o@JPcZA0lX&&-;%qlN:\\tHN;h&)ZR&Ll2PJoP7_\"("
    "ErgY'!Pi\"?LA5g%(D&t*<V\"?;n+0'S8GQ0cX\"D:)iQ8&*-3#atpYr.^J++R1Wqi+i-hNPe)[V`Q2Va)\\RI0VT9+?NtecpBe`!'<h"
    "D%f;()ulK5<<-D7lN>f?F;o>nQ2c7<>6aC)4o^B>a7t8[1CPoHG8O$p\\Hs2W6m$\\'%n\">qD8+[_-$:LoD+#L,l:6Fc]`HSA\\-jfH"
    "(a4)_`3&qs'j68N^gMjUQi/[!h06+aQAIU]&A9;J4.E--gkX`G3Pq4EgA!ikbD\"M+'JT&:e7=b&26M`p(iMi&$C\\Ia&Bmg.J`ERd"
    "Q\\!^HHJS$LPjXu\"3^]u.e#b>aIDiJ=nE&d\\$5jZ7CZhMDdeR,@UDjpu.L>)$UA-29mb9b;f_,?]oAq=G82f`.o`RV$aq2r!j8@%#"
    "M\"-N!ci5I'`;_Ot:_%=Gk5@dK('WY\"h=UfabNkJa:]on[D?C[SEtoAl]`2=8;uH(aI/j`UXS`#^iW4]11]`O4.0&K3;#b)+n,NFn"
    "a8j'`lHsS6!PiXEr;5jRC&\\kNl38a8o`ep\\Rg*:\"W;mP/A-'%7EppU@>mD_V<:_(>'(OEX1FJ(f0(U(nm.MItYR=;@NS&aS,6mrG"
    "h>c11h$4VmHj`UR5LPDP!Pl5qH1,t*LaZa.3qmgo=nr:(mKR\\/SdGM6$OGtq4T2_e/-:+rFTPD;DZjnXT`2h1km[G46g[&8MueG5"
    "U_!CgWtMuTs$,*5P4/YWcNhMh?3?`4HhUMR61@Cb&2n%?\?NOQlL?G'(pCK.P^ZI<FJEGVWDrL^\\m-E-mG8k]'$3hpTY7>UAGoSpd"
    "dgKUc&--&=s$+WinGsR4'G[_;Yj*A7<ogUFgA\"bH\"Y2k;WVj=)o^<:oB)HKViVsc!?leD:K(77_c1R7iKDYE/%eof$(C$HRC^(IN"
    "lLGkoJ,imas$&mLiUMEn^B1&]1'1>*GQp.rM>WqBmfBNiLB8\\0U%Kf@jSE^$iql^VM>RSXoG[)4NnONLqCc[f!Wee?P78'(`!_a^"
    "C#tTrjTc_3`9K;OWUS:8A+<8+BaiZ'HNt5ss$$Q5-2I!</ch@.kO/oaTE@df&HiOD,lbRV\"pP+D6io%D0`@dGPlMO#d/M2g3;>K&"
    "8.OMRitdU]D'#Ut,N;hf_\"q1)p&X(Dd-\\QuPn2@LSH->*C'FA-`!HI[chE(piTntj(u59AoZHD8(EI5_.iZPAUCEIM@L&,/!W3Q'"
    "e,+V9b5)eg9`7*Rs$%\\3hX+Y3gA_dF!PjNtrr6[;\";Q^e]b,>c]at\"cN<:X/CARZ)YQ1X'Q3(gIV#4g#*!^3KL&YI2D=i5_Gl-t1"
    "49.>DK(rLJ!=,7s`sI+nReQ4Lhu7]uiUQq45n`AiRKAE?_tF,HAGt9_4o!kDBDb7.OUs><!s/fDT`E=9W!'*t5lkNoZoI:G9`$\"2"
    "rq#IMq&o(X7LP1\\&/apL)Ye+9r\"K&:CB\"5tI0ZtS9*G+hD$>\"Z]`&oQ\\E0CWh&CbY7*jm'l,Q*Q3Wuklp'5:;_=uO`1YpLM=8Z.q"
    "I1/=VKF[8QRMI[e`W,,ps$,#KrsA]iZM$f`0(q[*'EBN[QNa8_L%>f]DuNH/;?@s@rrI0>Abu9*3Y\"=[N;bj3Fp(GrYQQZn:%j=q"
    "!Pm@_RdgCW*XPC)jQ*HC#m4!+c2h5LErWNJ<Y&X9cL0s#A/G81*8K]NIg]!G\"o5>0NW+Y):_<Nac2%qS2t6G6)>U!6O8cKb8dSZ'"
    "rYp17lO$Z<PiW,OTCL;TG3N'2-j\"c%s$$PkA-S=ua7GPu62kI+\\c,=F(r4nKP2o6t0'Fqh8Gcut5m/D7Bb3!30EcFpU'6#IAHIhh"
    ">Q\\O;:',P:!PlAM2?O$p*r#!t70`bdm2@tg#6M7=O7a%c4p1ocgAG\"\\9F(S!Dun;[:&GA!((()X<9Q@5!V7H>#mgPqc4@u,'Epc,"
    "#mHmr_u\"$OVX<@=L^F\"YWreCcp\\sg_MuA).DX`\\d+nkpBs$-&URep\\-'+UK4(>XE?J,%Ug%bD@Lr\"Pe(,kg=1ci)&_Ta!pZkNiL#"
    "XT-*=lN.#M4mjHkgB0kCD:)AmZO6'n_t6Y,k3knDVXbZ,X8oa;CB8eH#1WhM]'if)&deS&60,lf)Yd)/df?NN;ukhnH2Tu4+TdPs"
    "d/s\"C.f?CGl1,#m?NLf?^$`N'<;cj5C&F1fR/O&jbn38E$OAp%QnipWU%).chYXt[D?,IpErpXcILdM+dg\\#/HGop#h^LJS;>9n^"
    "V?5ZW+pQ.\"QQU(fRfhjTK_h29OTI661B2=l6gu67`!MeA6Ef-,G^^SqfZcH@IOHI)W=bU`/n/uf.p`?B=blH0(IS*aRV_\"J%1=XL"
    "SPcUT[L+QLqBA-fYKV)PY]#UdSJbs%#(J5<*Bd33rc>t@gX$Nrhpebl4!c:=H>fuN:P;8&$\\/[M9`pbHphNA`TLssQ$+#.Go#f]N"
    "#OAf^4V*l=G@G2Ejrq>r:'6_?aN$;#)QXW4Z6b,_el3qTXaq-F[AR=j+IiZrqb1fcs.O?jWQf*9e6BCAijgj)8HYtG6iUlpNrZ9b"
    "'D]QE;Yljb2ZX?bYLP*%fCp3M])l%=)$$0,mK&%B>QJBoe->q;:D(eS'D-qW.IYRNL$bfE1\\c:\\LCYg=?3XF/V?!q2a;>3he`)/S"
    "=o(kn-L*Z)KE5f^Vt(u6(^\\IF8+ZaFC),8$rlR\"u'&DgD]EXMT$jVRncdAHs1Aa3/]*URldHsI)%N:B03!;J4>R!gu?hdS'IitKo"
    "3qP0_PmHU;hW7Z4g,W^Ds$+6o$hIa07fU4&Et$h$pAQuQ?ON5*&e/1Q!Pm[n1&OlB!:K1eJ-16'q?>+MWVOj%2sZkcaV/dqXlUr%"
    "%JMaZ'`<(3`X+6op\\hE+*\"=q)/Hq1A=T(tZ5pKnCgB?.*GQ9/sJ,Rb#>Q7@qgAfM/U(%.=B`qYng*Gqm)$g'So'R54$5`m9SHI:;"
    "l2Na2jqY$<W!<_B/ad0.*qpH?rs1pkA,KpI%doD`g\\cEUW\"8nml2bTB\"lC$]UAB`DR/E3G]`nc8qt$fL#O$=RG6U59s$'0g,iP6p"
    "8G]Xj'*6,NV#4Zi6l8`.U&ZeI>n\"h!.e/]&UuFQ:9b4l0f^0Om<=*=8Gm-4qP3mr6().)Ss$%/2`sDPGAc7;N+7]dVJ,]E@9J$/T"
    "Sbr9:qWOn1FmcU3;u\"?$-5@Qd][h;d)\"&:bQh7-S2#&a%UBS[-o',Z3dll%<.JZ[N.g;7-2Z[Ltdf>!idK<bc8fGS90a43Js$)k\\"
    "kREdn_=L,*5nsOCAFu2jM\".JF,Qee_liYoJD8eF28b.-2eGI_oBF;*EGQpA2:',AfF8or34o(c[!PgSnX9)9Dli1c%;[_sn=Ur@@"
    "R3P!=\"9s\\P*=0[s/^?\?47h&bOA+Q<)L(%\\l$3s<#LAS(?dieZTSH:bk($?bFdgPR;Zg2SnQi=_c<9t\\-`X8jO#SEj9F7^d\\an7@e"
    "M[nSMfEDfS>P;&$e-@r:fE;1(:A%*SUXeJjs$)qF<W3X;DuE<$S+nQ9f,Cn2`u;P=B)AY&39b>?s$(,m'`biQSH*U3*XI$&:@C%%"
    "2#Yl#%/Ftc+UTgfi?8j.7eihpU&r:FPlTkBH1_@Ah=?I$XT\\\"q(^H*:\\DWPEo)?u>kkqCgPR7'X_$+QN3;E.W..mO(h>P84dDBB)"
    "o'bW3Y50?oGn>>dcJn47ZM0UcD@f,#>O^qXM[5\"4$kX!=D\\AE%R-0qD/.l7k]`;Y%cO_PL(tMdfL-Ljts$%M9cOEbT^?r`@`X(H1"
    "\\d!C,PS9u--j@Hq43`9S7f)<I(un9jEWbn5?e\\NN'*?D2*Sp`[_A\\^Ge+tEhldkP29iR-:\"bXQRr';Pk`k>\\B@OeHCQ%LYPs,s?F"
    "E`eep@b\"@?.W]Gj^`dteLd8U:9=V8kZ$-X@-DcS`Tsp7M);LTDk\")@6:/sg!8JUDP)8MHNjE_P*)/hZ&fU=ca+J9C_V]P4hF'.Th"
    ".tlBcAs\"UZQ)Pcg+*(`'3IEAB1-4s="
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

// Max supported Layer-1/2/3 widths (V1 & V2 unified)
constexpr int NNUE_MAX_H1   = 128;
constexpr int NNUE_MAX_H2   = 32;  // V1 uses 16, V2 uses 32
constexpr int NNUE_MAX_H3   = 16;  // V2 uses 16
constexpr int NNUE_DENSE_IN = 27;  // V1 dense features
constexpr int NNUE_SPARSE_IN = 300; // V1 sparse features (12 pieces * 25 squares)

// V2 fixed-point quantization constants (zero overflow in AVX2 madd_epi16:
//   max dot for H1=128 is 128 * 512 * 16383 = 1.073e9 < INT32_MAX = 2.147e9)
constexpr int NNUE_V2_QA      = 512; // L1/L2 CReLU fixed-point scale: 1.0f <-> 512 (i16 [0..512])
constexpr int NNUE_V2_CRELU_Q = 512; // Post-CReLU i16 max value

enum NNUEAct : uint8_t {
    NNUE_ACT_RELU   = 0,
    NNUE_ACT_CRELU  = 1,
    NNUE_ACT_SCRELU = 2
};

enum NNUEArch : uint8_t {
    NNUE_ARCH_V1         = 0, // Legacy V1 (300 -> H1 + 27 -> 16 -> 1)
    NNUE_ARCH_V2_PROTO_A = 1, // V2 Proto A: Hybrid incremental (800 -> H1 + 32 -> 32 -> 16 -> 1 + Race skip)
    NNUE_ARCH_V2_PROTO_B = 2  // V2 Proto B: Full-leaf sparse (2353 -> H1 + 24 -> 32 -> 16 -> 1 + Race skip)
};

// Binary .nnue weight file header (32 bytes, shared for version=2 (V1) and version=3 (V2))
// Version 3 layout:
//   NNUEHeader (32 bytes, version = 3, reserved_pad[0]=arch, reserved_pad[1]=h3, reserved_pad[2]=num_sparse, reserved_pad[3]=num_dense)
//   float   w_race                     (residual Race-CDF logit skip weight)
//   --- Layer 1 (num_sparse -> h1) ---
//   If w1_bits == 16:
//     int16_t w1_q[num_sparse * h1]    (fixed-point scaled by QA=254)
//   Else (w1_bits == 8):
//     float   scale_w1[num_sparse]     (per-row scale)
//     int8_t  w1_i8[num_sparse * h1]   (dequantized & rescaled by QA=254 into int16_t at load)
//   int16_t b1_q[h1]                   (fixed-point scaled by QA=254)
//   --- Layer 2 (h1 + num_dense -> h2=32) ---
//   float   scale_w2_h1[h2]
//   int8_t  w2_h1_q[h2 * h1]           (per-row int8)
//   float   scale_w2_d[h2]
//   int8_t  w2_d_q[h2 * num_dense]     (per-row int8, dequantized to float at load)
//   float   b2[h2]
//   --- Layer 3 (h2=32 -> h3=16) ---
//   float   scale_w3[h3]
//   int8_t  w3_q[h3 * h2]              (per-row int8)
//   float   b3[h3]
//   --- Output Layer (h3=16 -> 1) ---
//   float   w4[h3]
//   float   b4
struct NNUEHeader {
    uint32_t magic;       // "ENNU" = 0x554E4E45
    uint32_t version;     // 2 (V1) or 3 (V2)
    uint16_t h1;          // 64 or 128
    uint16_t h2;          // 16 (V1) or 32 (V2)
    uint8_t  act;         // 0=ReLU, 1=CReLU, 2=SCReLU
    uint8_t  num_buckets; // 1 or 4 (V1); 1 (V2)
    uint16_t w1_bits;     // 8 or 16
    uint32_t reserved_pad[4];
};
static_assert(sizeof(NNUEHeader) == 32, "NNUEHeader must be 32 bytes");

constexpr uint32_t NNUE_MAGIC = 0x554E4E45u; // "ENNU"

// Legacy V1 accumulator
struct NNUEAcc {
    float v[NNUE_MAX_H1];
};

// V2 Prototype A 8-way invariant hybrid incremental accumulator:
//   v[side: 0=RED, 1=BLUE][diag: 0=orig, 1=transposed][H1]
struct alignas(32) NNUEAccV2A {
    int16_t v[2][2][NNUE_MAX_H1];
};

struct NNUENetwork {
    bool    loaded      = false;
    uint8_t arch        = NNUE_ARCH_V1;
    int     h1          = 128;
    int     h2          = 16;
    int     h3          = 0;
    int     num_sparse  = NNUE_SPARSE_IN;
    int     num_dense   = NNUE_DENSE_IN;
    uint8_t act         = NNUE_ACT_CRELU;
    int     num_buckets = 1;

    // --- V1 float weights ---
    float w1[NNUE_SPARSE_IN * NNUE_MAX_H1]; // [300][h1] row-major
    float b1[NNUE_MAX_H1];
    float w2[16 * (NNUE_MAX_H1 + NNUE_DENSE_IN)]; // V1 H2=16
    float b2[NNUE_MAX_H2];
    float w3[4 * 16]; // V1 [num_buckets][16]
    float b3[NNUE_MAX_H3];

    // --- V2 quantized weights (aligned for scalar & AVX2 madd_epi16) ---
    float w_race = 1.0f;
    std::vector<int16_t> v2_w1_q;                       // [num_sparse * h1]
    alignas(32) int16_t  v2_b1_q[NNUE_MAX_H1];          // [h1]
    alignas(32) int16_t  v2_w2_h1_q[NNUE_MAX_H2 * NNUE_MAX_H1]; // [32][h1] in [-16383, 16383]
    float                v2_scale_w2_h1[NNUE_MAX_H2];           // pre-divided by QA=512
    float                v2_w2_d[NNUE_MAX_H2 * NUM_DENSE_V2_PROTOA]; // [32][num_dense]
    float                v2_b2[NNUE_MAX_H2];
    alignas(32) int16_t  v2_w3_q[NNUE_MAX_H3 * NNUE_MAX_H2];    // [16][32] in [-16383, 16383]
    float                v2_scale_w3[NNUE_MAX_H3];              // pre-divided by QA=512
    float                v2_b3[NNUE_MAX_H3];
    float                v2_w4[NNUE_MAX_H3];
    float                v2_b4 = 0.0f;
};

// Global active NNUE network (used by search.cpp when cfg.use_nnue == true)
bool nnue_init_from_embedded();
bool nnue_load_from_file(const char* path);
bool nnue_load_from_memory(const uint8_t* data, size_t size);
bool nnue_is_loaded();
const NNUENetwork& nnue_global();

// Load into an explicit NNUENetwork instance (used by Arena / Phase 2 showdown)
bool nnue_load_file_into(const char* path, NNUENetwork& net);
bool nnue_load_mem_into(const uint8_t* data, size_t size, NNUENetwork& net);

// Legacy V1 accumulator refresh / incremental update / eval
void nnue_refresh_acc_net(const NNUENetwork& net, const State& st,
                          NNUEAcc& acc_red, NNUEAcc& acc_blue);
void nnue_update_acc_net(const NNUENetwork& net, NNUEAcc& acc_red, NNUEAcc& acc_blue,
                         Move m, int8_t captured);
float nnue_eval_stm_net(const NNUENetwork& net, const State& st,
                        const NNUEAcc& acc_red, const NNUEAcc& acc_blue);

// V2 Prototype A hybrid incremental accumulator API (strictly 8-way invariant, 0 integer drift)
void nnue_proto_a_refresh(const NNUENetwork& net, const State& st, NNUEAccV2A& acc);
void nnue_proto_a_update(const NNUENetwork& net, const State& before_st, const State& after_st,
                         Move m, int8_t captured, NNUEAccV2A& acc);
float nnue_proto_a_eval(const NNUENetwork& net, const State& st, const NNUEAccV2A& acc);

// Unified direct leaf evaluation (auto-dispatches V1 / V2 Proto A / V2 Proto B; uses AVX2 if compiled)
float nnue_eval_direct_net(const NNUENetwork& net, const State& st);

// Fast path for V2 Proto B when caller already canonicalized (eliminates double canon8 with evalCache)
float nnue_eval_v2_proto_b_from_canon(const NNUENetwork& net,
                                      const int8_t cpos[NUM_PIECES],
                                      uint8_t mr, uint8_t mb, uint8_t canon_diag);

// Explicit scalar vs AVX2 entry points for T7 alignment & Phase 2 kernel benchmarking
float nnue_eval_v2_scalar(const NNUENetwork& net, const State& st);
float nnue_eval_v2_avx2(const NNUENetwork& net, const State& st);
bool  nnue_has_avx2_kernel();

// Deterministic 32-bit network fingerprint for evalCache isolation across models
uint32_t nnue_network_id(const NNUENetwork& net);

// Convenience wrappers using the global active network
void  nnue_refresh_acc(const State& st, NNUEAcc& acc_red, NNUEAcc& acc_blue);
void  nnue_update_acc(NNUEAcc& acc_red, NNUEAcc& acc_blue, Move m, int8_t captured);
float nnue_eval_stm(const State& st, const NNUEAcc& acc_red, const NNUEAcc& acc_blue);

} // namespace ewn
// ---------- END src/core/eval_nnue.h ----------

// ---------- BEGIN src/core/search.h ----------
namespace ewn {

// ============================================================
// Encapsulated Search Tables (TT + Leaf evalCache)
// Allows per-thread / per-engine isolation for multi-threaded offline
// solvers (opening_opt) and in-process head-to-head ablations, while
// keeping zero-overhead default global tables for single-threaded Botzone.
// ============================================================
struct TTEntry {
    uint64_t key;
    uint32_t lo_q;
    uint32_t hi_q;
    float    exact_v;
    int8_t   depth;   // -1 = empty
    uint8_t  flags;
    uint16_t age;
};
static_assert(sizeof(TTEntry) == 24, "TTEntry must be exactly 24 bytes");

struct TTBucket {
    TTEntry slot[2];
};
static_assert(sizeof(TTBucket) == 48, "TTBucket must be exactly 48 bytes");

struct EvalCacheEntry {
    uint64_t key;
    float    val;
    uint32_t eval_id;
};
static_assert(sizeof(EvalCacheEntry) == 16, "EvalCacheEntry must be 16 bytes");

struct SearchTables {
    size_t                      tt_bucket_bits  = 20; // Default: 2^20 buckets * 48 B = 48 MiB
    size_t                      eval_cache_bits = 20; // Default: 2^20 entries * 16 B = 16 MiB
    std::vector<TTBucket>       tt;
    uint16_t                    tt_age          = 1;
    std::vector<EvalCacheEntry> eval_cache;

    explicit SearchTables(size_t tt_bits = 20, size_t eval_bits = 20)
        : tt_bucket_bits(tt_bits), eval_cache_bits(eval_bits) {}

    inline size_t tt_mask() const { return (static_cast<size_t>(1) << tt_bucket_bits) - 1; }
    inline size_t eval_mask() const { return (static_cast<size_t>(1) << eval_cache_bits) - 1; }

    void ensure_tt();
    void ensure_eval_cache();
    void clear_tt();
    void clear_eval_cache();
    void new_generation();
    void warmup();
};

// Default global transposition table & leaf evalCache management (Afterstate / Chance nodes only)
void clear_search_tt();
void clear_eval_cache();
void new_search_generation();

// Pre-allocates & warms up RaceTable, 2-way Chance TT, and 16 MB evalCache pages
// (called during Keep-Running layout turn to eliminate move-1 page faults).
void warmup_search_tables();

// Legacy optional runtime loader for 2v1/1v2 endgame table (e.g., "data/tb_2v1_u16.tb")
// Note: tb_k4_load("data/tb_k4.bin") in core/tb_k4_reader.h supersedes this with complete k<=4.
bool tb_2v1_load(const std::string& path);
bool tb_2v1_is_loaded();
bool tb_2v1_probe(const State& st, float& out_val);

// Main online iterative-deepening Expectiminimax + Per-Piece + Star1/Star2 + 8-way Interval TT + evalCache
SearchResult search_best_move(const State& st, int dice, const SearchConfig& cfg,
                              const NNUENetwork* override_net = nullptr,
                              SearchTables* tables = nullptr);

// Convenience helper for CLI 4-level difficulty selection
SearchResult search_by_difficulty(const State& st, int dice, Difficulty diff,
                                  int time_limit_ms = 850);

// Deterministic fixed-depth helpers (backward compatible with V1 tests & benchmarks)
float search_chance_fixed_depth(const State& st, int depth,
                                bool use_pruning, bool use_star2,
                                bool use_tt, bool use_tb_1v1,
                                uint64_t* out_nodes = nullptr);

float search_root_fixed_depth(const State& st, int dice, int depth,
                              bool use_pruning, bool use_star2,
                              bool use_tt, bool use_tb_1v1,
                              Move& out_best,
                              uint64_t* out_nodes = nullptr);

// Extended fixed-depth helpers supporting arbitrary windows [alpha, beta], full SearchConfig,
// and optional isolated SearchTables (used by T5, opening_opt, MPC calibration, and ablations)
float search_chance_window_exact(const State& st, int depth, float alpha, float beta,
                                 const SearchConfig& cfg, bool use_pruning,
                                 const NNUENetwork* override_net = nullptr,
                                 uint64_t* out_nodes = nullptr,
                                 SearchTables* tables = nullptr);

float search_root_exact(const State& st, int dice, int depth,
                        const SearchConfig& cfg, bool use_pruning,
                        Move& out_best,
                        const NNUENetwork* override_net = nullptr,
                        uint64_t* out_nodes = nullptr,
                        SearchTables* tables = nullptr);

#ifndef _BOTZONE_ONLINE
// Offline-only thread-local hook invoked at internal Chance nodes (depth in [3,8], k >= 6)
// during real exact searches to collect unbiased calibration datasets for Phase 4D MPC.
using MpcSampleHook = void (*)(const State& st, int depth, double alpha, double beta, void* user);
void set_offline_mpc_sample_hook(MpcSampleHook hook, void* user);
#endif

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

// Formats move response with compact platform telemetry in Botzone's "debug" field
std::string format_move_response_debug(Move m, const SearchResult& sr);

// End-to-end handler: parses one JSON request line, computes layout or best move, returns JSON line.
// If override_time_ms > 0, overrides JSON time_limit for local benchmarking.
// If emit_debug is true, appends compact search telemetry ("debug":"d6/7 n820k 612ms S avx2").
std::string handle_botzone_line(const std::string& json_line, uint64_t opening_seed = 0,
                                int override_time_ms = 0, bool emit_debug = false,
                                bool use_mpc = false, int mpc_preset = 1);

} // namespace botzone
} // namespace ewn
// ---------- END src/botzone/protocol.h ----------

// ---------- BEGIN src/core/dice_table.cpp ----------
namespace ewn {

namespace {

bool             g_dice_inited = false;
PiecePair        g_movable[64][6];
DiceGroups       g_groups[64];
float            g_cover[64][6];
PieceDiceProfile g_profile[64][6];

constexpr uint8_t PROFILE_OFFSET[7] = {
    0,  // unused (forced=0)
    0,  // forced=1: choice 0..4 -> 0..4
    5,  // forced=2: choice 0..3 -> 5..8
    9,  // forced=3: choice 0..2 -> 9..11
    12, // forced=4: choice 0..1 -> 12..13
    14, // forced=5: choice 0    -> 14
    15  // forced=6: choice 0    -> 15
};

} // namespace

void init_dice_table() {
    if (g_dice_inited) return;

    std::memset(g_movable, -1, sizeof(g_movable));
    std::memset(g_groups, 0, sizeof(g_groups));
    std::memset(g_cover, 0, sizeof(g_cover));
    for (int m = 0; m < 64; ++m) {
        for (int i = 0; i < 6; ++i) {
            g_profile[m][i] = PieceDiceProfile{0, 0, 255};
        }
    }

    for (int m = 1; m < 64; ++m) {
        int cover_cnt[6]  = {0, 0, 0, 0, 0, 0};
        int forced_cnt[6] = {0, 0, 0, 0, 0, 0};
        int choice_cnt[6] = {0, 0, 0, 0, 0, 0};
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
            if (pp.p1 >= 0 && pp.p2 >= 0) {
                cover_cnt[pp.p1]++;
                cover_cnt[pp.p2]++;
                choice_cnt[pp.p1]++;
                choice_cnt[pp.p2]++;
            } else if (pp.p1 >= 0) {
                cover_cnt[pp.p1]++;
                forced_cnt[pp.p1]++;
            }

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

        // Sort equivalent dice groups by descending weight (Design2.md Section 4.1)
        // Deterministic tie-breaker: single-piece vs choice, then p1, then p2.
        std::sort(dg.groups, dg.groups + dg.count, [](const DiceGroup& a, const DiceGroup& b) {
            if (a.weight != b.weight) return a.weight > b.weight;
            if (a.p1 != b.p1) return a.p1 < b.p1;
            return a.p2 < b.p2;
        });

        for (int i = 0; i < 6; ++i) {
            g_cover[m][i] = static_cast<float>(cover_cnt[i]) / 6.0f;
            if ((m >> i) & 1) {
                uint8_t f = static_cast<uint8_t>(forced_cnt[i]);
                uint8_t c = static_cast<uint8_t>(choice_cnt[i]);
                uint8_t pid = static_cast<uint8_t>(PROFILE_OFFSET[f] + c);
                g_profile[m][i] = PieceDiceProfile{f, c, pid};
            }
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

PieceDiceProfile get_piece_dice_profile(uint8_t mask, int idx0) {
    if (!g_dice_inited) init_dice_table();
    if (mask >= 64 || idx0 < 0 || idx0 >= 6) {
        return PieceDiceProfile{0, 0, 255};
    }
    return g_profile[mask][idx0];
}

} // namespace ewn
// ---------- END src/core/dice_table.cpp ----------

// ---------- BEGIN src/core/opening.cpp ----------
namespace ewn {

namespace {

constexpr int FACT[6] = {120, 24, 6, 2, 1, 1};

// Phase 4C Exact Zero-Sum LP Nash Equilibrium Opening Pools (Design2.md Section 7.1):
//   Solved via SciPy HiGHS LP on lossless 180x720 -> 720x720 exact H64 d=4 + tb_k4 matrix
//   (Klein-4 max_sym_err = 0.0) and unanimously cross-checked on Top-40 40x160 H64 d=5,
//   Top-40 40x160 H128 d=4, and Top-5 5x20 H64 d=6 (all Gap = 0.00e+00 pure orbit saddle point).
//   Orbit 16 = {16, 108, 703, 611} (Klein-4 symmetries of {1,2,5,6,3,4}) strictly dominates
//   every other orbit for both Red and Blue; uniform 0.25 mixing across all 4 symmetries
//   achieves exact 0.0 exploitability against any of the 720 opponent layouts.
//   H64 d=4: Red Nash = 54.902% (vs Unif 60.198%), Blue Nash = 45.098% (vs Unif 51.159%).
//   H64 d=5: Red Nash = 54.361%, Blue Nash = 45.639% (+0.693% Red / +1.189% Blue over V1).
//   H64 d=6: Red Nash = 54.890%, Blue Nash = 45.110% (strictly dominates #2 Orbit 17 by +0.19% Red / +0.39% Blue).
constexpr OpeningEntry RED_OPENING_POOL[] = {
    { 16, 0.2500f}, {108, 0.2500f}, // {1,2,5,6,3,4} & diagonal mirror {1,6,4,2,3,5}
    {703, 0.2500f}, {611, 0.2500f}, // number reversal {6,5,2,1,4,3} & mirror-rev {6,1,3,5,4,2}
};

constexpr OpeningEntry BLUE_OPENING_POOL[] = {
    { 16, 0.2500f}, {108, 0.2500f}, // {1,2,5,6,3,4} & diagonal mirror {1,6,4,2,3,5}
    {703, 0.2500f}, {611, 0.2500f}, // number reversal {6,5,2,1,4,3} & mirror-rev {6,1,3,5,4,2}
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

// ---------- BEGIN src/core/race_table.cpp ----------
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
// ---------- END src/core/race_table.cpp ----------

// ---------- BEGIN src/core/board.cpp ----------
namespace ewn {

namespace {

inline int ctz8(uint8_t m) {
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_ctz(static_cast<unsigned int>(m));
#else
    int i = 0;
    while (!((m >> i) & 1u)) ++i;
    return i;
#endif
}

bool     g_zobrist_inited = false;
uint64_t g_zobrist_piece[NUM_PIECES][NUM_SQUARES];
uint64_t g_zobrist_stm = 0;

// Dedicated Zobrist tables for 8-way canonical Chance Afterstate hashing (stm=RED view)
uint64_t g_c8_red[PIECES_SIDE][NUM_SQUARES];
uint64_t g_c8_blue[PIECES_SIDE][NUM_SQUARES];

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
    for (int i = 0; i < PIECES_SIDE; ++i) {
        for (int sq = 0; sq < NUM_SQUARES; ++sq) {
            g_c8_red[i][sq]  = splitmix64(seed);
            g_c8_blue[i][sq] = splitmix64(seed);
        }
    }
    g_zobrist_inited = true;
}

} // namespace

void init_core() {
    init_dice_table();
    init_zobrist();
    init_race_table();
    init_features_v2_tables();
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

State flip_state_numbers(const State& st, uint8_t side) {
    init_core();
    State res;
    clear_state(res);
    for (int p = 0; p < NUM_PIECES; ++p) {
        int sq = st.pos[p];
        if (sq < 0) continue;
        int np = (piece_side(p) == side) ? make_piece(side, 5 - piece_idx(p)) : p;
        res.board[sq] = static_cast<int8_t>(np);
        res.pos[np]   = static_cast<int8_t>(sq);
        res.mask[piece_side(np)] |= static_cast<uint8_t>(1u << piece_idx(np));
    }
    res.stm  = st.stm;
    res.hash = compute_hash(res);
    return res;
}

uint64_t compute_canon8_hash(const State& st) {
    if (!g_zobrist_inited) init_zobrist();

    const bool is_blue = (st.stm == BLUE);
    const int my_base  = is_blue ? PIECES_SIDE : 0;
    const int opp_base = is_blue ? 0 : PIECES_SIDE;
    uint8_t my_mask    = st.mask[st.stm];
    uint8_t opp_mask   = st.mask[st.stm ^ 1u];

    uint64_t hr_fwd = 0, hr_rev = 0;
    uint64_t hr_fwd_m = 0, hr_rev_m = 0;
    while (my_mask) {
        int i = ctz8(my_mask);
        my_mask &= static_cast<uint8_t>(my_mask - 1);
        int sq = st.pos[my_base + i];
        if (is_blue) sq = rotate_sq_180(sq);
        int msq = mirror_sq_diag(sq);
        int ri  = 5 - i;
        hr_fwd   ^= g_c8_red[i][sq];
        hr_rev   ^= g_c8_red[ri][sq];
        hr_fwd_m ^= g_c8_red[i][msq];
        hr_rev_m ^= g_c8_red[ri][msq];
    }

    uint64_t hb_fwd = 0, hb_rev = 0;
    uint64_t hb_fwd_m = 0, hb_rev_m = 0;
    while (opp_mask) {
        int i = ctz8(opp_mask);
        opp_mask &= static_cast<uint8_t>(opp_mask - 1);
        int sq = st.pos[opp_base + i];
        if (is_blue) sq = rotate_sq_180(sq);
        int msq = mirror_sq_diag(sq);
        int ri  = 5 - i;
        hb_fwd   ^= g_c8_blue[i][sq];
        hb_rev   ^= g_c8_blue[ri][sq];
        hb_fwd_m ^= g_c8_blue[i][msq];
        hb_rev_m ^= g_c8_blue[ri][msq];
    }

    uint64_t h_orig = (std::min(hr_fwd, hr_rev) * 0x9E3779B97F4A7C15ULL) ^ std::min(hb_fwd, hb_rev);
    uint64_t h_diag = (std::min(hr_fwd_m, hr_rev_m) * 0x9E3779B97F4A7C15ULL) ^ std::min(hb_fwd_m, hb_rev_m);
    uint64_t h = std::min(h_orig, h_diag);
    return (h == 0) ? 1ULL : h;
}

State canonicalize_state_8way(const State& st) {
    // Normalize to stm == RED first
    int8_t base_r[6], base_b[6];
    const bool is_blue = (st.stm == BLUE);
    const int my_base  = is_blue ? PIECES_SIDE : 0;
    const int opp_base = is_blue ? 0 : PIECES_SIDE;
    for (int i = 0; i < 6; ++i) {
        int sr = st.pos[my_base + i];
        int sb = st.pos[opp_base + i];
        base_r[i] = (sr >= 0) ? static_cast<int8_t>(is_blue ? rotate_sq_180(sr) : sr) : -1;
        base_b[i] = (sb >= 0) ? static_cast<int8_t>(is_blue ? rotate_sq_180(sb) : sb) : -1;
    }

    int8_t best[12];
    bool has_best = false;

    for (int diag = 0; diag < 2; ++diag) {
        int8_t tr[6], tb[6];
        for (int i = 0; i < 6; ++i) {
            tr[i] = (diag && base_r[i] >= 0) ? static_cast<int8_t>(mirror_sq_diag(base_r[i])) : base_r[i];
            tb[i] = (diag && base_b[i] >= 0) ? static_cast<int8_t>(mirror_sq_diag(base_b[i])) : base_b[i];
        }
        // Choose lexicographically smaller of fwd vs rev independently for Red and Blue!
        bool rev_r = false;
        for (int i = 0; i < 6; ++i) {
            if (tr[5 - i] != tr[i]) {
                rev_r = (tr[5 - i] < tr[i]);
                break;
            }
        }
        bool rev_b = false;
        for (int i = 0; i < 6; ++i) {
            if (tb[5 - i] != tb[i]) {
                rev_b = (tb[5 - i] < tb[i]);
                break;
            }
        }
        int8_t cand[12];
        for (int i = 0; i < 6; ++i) {
            cand[i]     = rev_r ? tr[5 - i] : tr[i];
            cand[6 + i] = rev_b ? tb[5 - i] : tb[i];
        }
        if (!has_best || std::memcmp(cand, best, 12) < 0) {
            std::memcpy(best, cand, 12);
            has_best = true;
        }
    }

    State out;
    clear_state(out);
    for (int p = 0; p < NUM_PIECES; ++p) {
        int sq = best[p];
        if (sq >= 0) {
            out.board[sq] = static_cast<int8_t>(p);
            out.pos[p]    = static_cast<int8_t>(sq);
            out.mask[piece_side(p)] |= static_cast<uint8_t>(1u << piece_idx(p));
        }
    }
    out.stm  = RED;
    out.hash = compute_hash(out);
    return out;
}

void canonicalize_pos_8way(const State& st, int8_t out_pos[NUM_PIECES],
                           uint8_t& out_mask_r, uint8_t& out_mask_b) {
    int8_t base_r[6], base_b[6];
    const bool is_blue = (st.stm == BLUE);
    const int my_base  = is_blue ? PIECES_SIDE : 0;
    const int opp_base = is_blue ? 0 : PIECES_SIDE;
    for (int i = 0; i < 6; ++i) {
        int sr = st.pos[my_base + i];
        int sb = st.pos[opp_base + i];
        base_r[i] = (sr >= 0) ? static_cast<int8_t>(is_blue ? rotate_sq_180(sr) : sr) : -1;
        base_b[i] = (sb >= 0) ? static_cast<int8_t>(is_blue ? rotate_sq_180(sb) : sb) : -1;
    }

    int8_t cand0[12], cand1[12];
    for (int diag = 0; diag < 2; ++diag) {
        int8_t tr[6], tb[6];
        for (int i = 0; i < 6; ++i) {
            tr[i] = (diag && base_r[i] >= 0) ? static_cast<int8_t>(mirror_sq_diag(base_r[i])) : base_r[i];
            tb[i] = (diag && base_b[i] >= 0) ? static_cast<int8_t>(mirror_sq_diag(base_b[i])) : base_b[i];
        }
        bool rev_r = false;
        for (int i = 0; i < 6; ++i) {
            if (tr[5 - i] != tr[i]) { rev_r = (tr[5 - i] < tr[i]); break; }
        }
        bool rev_b = false;
        for (int i = 0; i < 6; ++i) {
            if (tb[5 - i] != tb[i]) { rev_b = (tb[5 - i] < tb[i]); break; }
        }
        int8_t* dst = (diag == 0) ? cand0 : cand1;
        for (int i = 0; i < 6; ++i) {
            dst[i]     = rev_r ? tr[5 - i] : tr[i];
            dst[6 + i] = rev_b ? tb[5 - i] : tb[i];
        }
    }

    const int8_t* best = (std::memcmp(cand1, cand0, 12) < 0) ? cand1 : cand0;
    std::memcpy(out_pos, best, 12);
    uint8_t mr = 0, mb = 0;
    for (int i = 0; i < 6; ++i) {
        if (best[i] >= 0)     mr |= static_cast<uint8_t>(1u << i);
        if (best[6 + i] >= 0) mb |= static_cast<uint8_t>(1u << i);
    }
    out_mask_r = mr;
    out_mask_b = mb;
}

} // namespace ewn
// ---------- END src/core/board.cpp ----------

// ---------- BEGIN src/core/tb_k4_reader.cpp ----------
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ewn {

namespace {

struct TbK4Mapped {
    bool            loaded = false;
    const uint8_t*  base   = nullptr;
    size_t          mapped_size = 0;

#ifdef _WIN32
    HANDLE          h_file = INVALID_HANDLE_VALUE;
    HANDLE          h_map  = nullptr;
#else
    int             fd     = -1;
#endif

    TbK4Header      hdr{};
    const uint16_t* p_2v1 = nullptr;
    const uint16_t* p_1v2 = nullptr;
    const uint16_t* p_3v1 = nullptr;
    const uint16_t* p_1v3 = nullptr;
    const uint16_t* p_2v2 = nullptr;

    std::vector<int> map_3;
    std::vector<int> map_3v1;
    std::vector<int> map_2v2;

    void unmap() {
        loaded = false;
        p_2v1 = p_1v2 = p_3v1 = p_1v3 = p_2v2 = nullptr;
#ifdef _WIN32
        if (base != nullptr) {
            UnmapViewOfFile(base);
            base = nullptr;
        }
        if (h_map != nullptr) {
            CloseHandle(h_map);
            h_map = nullptr;
        }
        if (h_file != INVALID_HANDLE_VALUE) {
            CloseHandle(h_file);
            h_file = INVALID_HANDLE_VALUE;
        }
#else
        if (base != nullptr) {
            munmap(const_cast<uint8_t*>(base), mapped_size);
            base = nullptr;
        }
        if (fd >= 0) {
            close(fd);
            fd = -1;
        }
#endif
        mapped_size = 0;
    }

    ~TbK4Mapped() {
        unmap();
    }
};

TbK4Mapped g_tbk4;

} // namespace

void tb_k4_unload() {
    g_tbk4.unmap();
}

bool tb_k4_is_loaded() {
    return g_tbk4.loaded;
}

bool tb_k4_load(const std::string& path) {
    g_tbk4.unmap();
    if (path.empty()) return false;

#ifdef _WIN32
    HANDLE hf = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER fsz{};
    if (!GetFileSizeEx(hf, &fsz) || fsz.QuadPart < static_cast<LONGLONG>(sizeof(TbK4Header))) {
        CloseHandle(hf);
        return false;
    }

    HANDLE hm = CreateFileMappingA(hf, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (hm == nullptr) {
        CloseHandle(hf);
        return false;
    }

    const void* view = MapViewOfFile(hm, FILE_MAP_READ, 0, 0, 0);
    if (view == nullptr) {
        CloseHandle(hm);
        CloseHandle(hf);
        return false;
    }

    g_tbk4.h_file      = hf;
    g_tbk4.h_map       = hm;
    g_tbk4.base        = static_cast<const uint8_t*>(view);
    g_tbk4.mapped_size = static_cast<size_t>(fsz.QuadPart);
#else
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) return false;

    struct stat st_buf{};
    if (fstat(fd, &st_buf) != 0 || st_buf.st_size < static_cast<off_t>(sizeof(TbK4Header))) {
        close(fd);
        return false;
    }

    size_t fsz = static_cast<size_t>(st_buf.st_size);
    void* view = mmap(nullptr, fsz, PROT_READ, MAP_PRIVATE, fd, 0);
    if (view == MAP_FAILED) {
        close(fd);
        return false;
    }

    g_tbk4.fd          = fd;
    g_tbk4.base        = static_cast<const uint8_t*>(view);
    g_tbk4.mapped_size = fsz;
#endif

    TbK4Header hdr{};
    std::memcpy(&hdr, g_tbk4.base, sizeof(TbK4Header));
    if (hdr.magic != TB_MAGIC_K4 || hdr.version != 1 || hdr.format != 1 ||
        hdr.total_bytes != static_cast<uint64_t>(g_tbk4.mapped_size)) {
        g_tbk4.unmap();
        return false;
    }

    if (g_tbk4.map_3.empty()) {
        int d3   = build_spatial_3_diag_map(g_tbk4.map_3);
        int d3v1 = build_spatial_3v1_diag_map(g_tbk4.map_3v1);
        int d2v2 = build_spatial_4_diag_map(g_tbk4.map_2v2);
        if (static_cast<uint32_t>(d3) != hdr.diag3_count ||
            static_cast<uint32_t>(d3v1) != hdr.diag3v1_count ||
            static_cast<uint32_t>(d2v2) != hdr.diag2v2_count) {
            g_tbk4.unmap();
            return false;
        }
    }

    // Validate section bounds
    const uint64_t bytes_2v1 = static_cast<uint64_t>(TB_NUM_PAIR_GROUPS) * hdr.diag3_count * sizeof(uint16_t);
    const uint64_t bytes_3v1 = static_cast<uint64_t>(TB_NUM_TRIPLE_GROUPS) * hdr.diag3v1_count * sizeof(uint16_t);
    const uint64_t bytes_2v2 = static_cast<uint64_t>(TB_NUM_PAIR_GROUPS * TB_NUM_PAIR_GROUPS) * hdr.diag2v2_count * sizeof(uint16_t);

    if (hdr.off_2v1 + bytes_2v1 > hdr.total_bytes ||
        hdr.off_1v2 + bytes_2v1 > hdr.total_bytes ||
        hdr.off_3v1 + bytes_3v1 > hdr.total_bytes ||
        hdr.off_1v3 + bytes_3v1 > hdr.total_bytes ||
        hdr.off_2v2 + bytes_2v2 > hdr.total_bytes) {
        g_tbk4.unmap();
        return false;
    }

    g_tbk4.hdr   = hdr;
    g_tbk4.p_2v1 = reinterpret_cast<const uint16_t*>(g_tbk4.base + hdr.off_2v1);
    g_tbk4.p_1v2 = reinterpret_cast<const uint16_t*>(g_tbk4.base + hdr.off_1v2);
    g_tbk4.p_3v1 = reinterpret_cast<const uint16_t*>(g_tbk4.base + hdr.off_3v1);
    g_tbk4.p_1v3 = reinterpret_cast<const uint16_t*>(g_tbk4.base + hdr.off_1v3);
    g_tbk4.p_2v2 = reinterpret_cast<const uint16_t*>(g_tbk4.base + hdr.off_2v2);
    g_tbk4.loaded = true;
    return true;
}

bool tb_k4_probe_raw_u16(const State& st, uint16_t& out_q) {
    if (!g_tbk4.loaded) return false;

    const uint8_t me  = st.stm;
    const uint8_t opp = static_cast<uint8_t>(me ^ 1u);
    const int c_me  = popcount6(st.mask[me]);
    const int c_opp = popcount6(st.mask[opp]);
    if (c_me + c_opp > 4 || c_me <= 0 || c_opp <= 0) return false;
    if (c_me == 1 && c_opp == 1) return false; // handled by embedded 1v1 table

    const int bm = static_cast<int>(me) * PIECES_SIDE;
    const int bo = static_cast<int>(opp) * PIECES_SIDE;
    auto gsq = [&](int p) -> int {
        int s = st.pos[p];
        return (me == RED) ? s : rotate_sq_180(s);
    };

    if (c_me == 2 && c_opp == 1) {
        int a = -1, b = -1, op = -1;
        for (int i = 0; i < PIECES_SIDE; ++i) {
            if ((st.mask[me] >> i) & 1) { if (a < 0) a = i; else b = i; }
            if ((st.mask[opp] >> i) & 1) op = bo + i;
        }
        int r1 = gsq(bm + a), r2 = gsq(bm + b), bs = gsq(op);
        PairCanon pc = canonicalize_pair(a, b);
        if (pc.swapped) std::swap(r1, r2);
        int full = tb_spatial_2v1_index(r1, r2, bs);
        size_t off = static_cast<size_t>(pc.group) * g_tbk4.hdr.diag3_count +
                     static_cast<size_t>(g_tbk4.map_3[full]);
        out_q = g_tbk4.p_2v1[off];
        return true;
    }

    if (c_me == 1 && c_opp == 2) {
        int a = -1, b = -1, mp = -1;
        for (int i = 0; i < PIECES_SIDE; ++i) {
            if ((st.mask[me] >> i) & 1) mp = bm + i;
            if ((st.mask[opp] >> i) & 1) { if (a < 0) a = i; else b = i; }
        }
        int rs = gsq(mp), b1 = gsq(bo + a), b2 = gsq(bo + b);
        PairCanon pc = canonicalize_pair(a, b);
        if (pc.swapped) std::swap(b1, b2);
        int full = tb_spatial_1v2_index(rs, b1, b2);
        size_t off = static_cast<size_t>(pc.group) * g_tbk4.hdr.diag3_count +
                     static_cast<size_t>(g_tbk4.map_3[full]);
        out_q = g_tbk4.p_1v2[off];
        return true;
    }

    if (c_me == 3 && c_opp == 1) {
        int idx[3], cnt = 0, op = -1;
        for (int i = 0; i < PIECES_SIDE; ++i) {
            if ((st.mask[me] >> i) & 1) idx[cnt++] = i;
            if ((st.mask[opp] >> i) & 1) op = bo + i;
        }
        int r1 = gsq(bm + idx[0]), r2 = gsq(bm + idx[1]), r3 = gsq(bm + idx[2]);
        int bs = gsq(op);
        TripleCanon tc = canonicalize_triple(idx[0], idx[1], idx[2]);
        if (tc.reversed) std::swap(r1, r3);
        int full = tb_spatial_3v1_index(r1, r2, r3, bs);
        size_t off = static_cast<size_t>(tc.group) * g_tbk4.hdr.diag3v1_count +
                     static_cast<size_t>(g_tbk4.map_3v1[full]);
        out_q = g_tbk4.p_3v1[off];
        return true;
    }

    if (c_me == 1 && c_opp == 3) {
        int idx[3], cnt = 0, mp = -1;
        for (int i = 0; i < PIECES_SIDE; ++i) {
            if ((st.mask[me] >> i) & 1) mp = bm + i;
            if ((st.mask[opp] >> i) & 1) idx[cnt++] = i;
        }
        int rs = gsq(mp);
        int b1 = gsq(bo + idx[0]), b2 = gsq(bo + idx[1]), b3 = gsq(bo + idx[2]);
        TripleCanon tc = canonicalize_triple(idx[0], idx[1], idx[2]);
        if (tc.reversed) std::swap(b1, b3);
        int full = tb_spatial_1v3_index(rs, b1, b2, b3);
        size_t off = static_cast<size_t>(tc.group) * g_tbk4.hdr.diag3v1_count +
                     static_cast<size_t>(g_tbk4.map_3v1[full]);
        out_q = g_tbk4.p_1v3[off];
        return true;
    }

    if (c_me == 2 && c_opp == 2) {
        int ra = -1, rb = -1, ba = -1, bb = -1;
        for (int i = 0; i < PIECES_SIDE; ++i) {
            if ((st.mask[me] >> i) & 1)  { if (ra < 0) ra = i; else rb = i; }
            if ((st.mask[opp] >> i) & 1) { if (ba < 0) ba = i; else bb = i; }
        }
        int r1 = gsq(bm + ra), r2 = gsq(bm + rb);
        int b1 = gsq(bo + ba), b2 = gsq(bo + bb);
        PairCanon pr = canonicalize_pair(ra, rb);
        PairCanon pb = canonicalize_pair(ba, bb);
        if (pr.swapped) std::swap(r1, r2);
        if (pb.swapped) std::swap(b1, b2);
        int full = tb_spatial_2v2_index(r1, r2, b1, b2);
        size_t off = static_cast<size_t>(pr.group * TB_NUM_PAIR_GROUPS + pb.group) * g_tbk4.hdr.diag2v2_count +
                     static_cast<size_t>(g_tbk4.map_2v2[full]);
        out_q = g_tbk4.p_2v2[off];
        return true;
    }

    return false;
}

bool tb_k4_probe(const State& st, float& out_val) {
    uint16_t q = 0;
    if (!tb_k4_probe_raw_u16(st, q)) return false;
    out_val = dequantize_prob_u16(q);
    return true;
}

} // namespace ewn
// ---------- END src/core/tb_k4_reader.cpp ----------

// ---------- BEGIN src/core/opening_book.cpp ----------
namespace ewn {

namespace {

struct OpeningBookHeader {
    char     magic[4];
    uint32_t version;
    uint32_t search_depth;
    uint32_t count;
    uint32_t reserved0;
    uint32_t reserved1;
};

static_assert(sizeof(OpeningBookHeader) == 24, "OpeningBookHeader must be 24 bytes");

struct OpeningBookData {
    bool                  loaded = false;
    int                   depth  = 0;
    std::vector<uint64_t> keys;
    std::vector<uint16_t> vals;
};

OpeningBookData g_book;

} // namespace

bool opening_book_load(const std::string& path) {
    opening_book_unload();
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return false;

    OpeningBookHeader hdr{};
    ifs.read(reinterpret_cast<char*>(&hdr), sizeof(hdr));
    if (!ifs) return false;
    if (std::memcmp(hdr.magic, "EWNB", 4) != 0 || hdr.version != 1u ||
        hdr.count == 0u || hdr.count > 5000000u || hdr.search_depth == 0u || hdr.search_depth > 32u) {
        return false;
    }

    std::vector<uint64_t> keys(hdr.count);
    std::vector<uint16_t> vals(hdr.count);
    ifs.read(reinterpret_cast<char*>(keys.data()),
             static_cast<std::streamsize>(keys.size() * sizeof(uint64_t)));
    ifs.read(reinterpret_cast<char*>(vals.data()),
             static_cast<std::streamsize>(vals.size() * sizeof(uint16_t)));
    if (!ifs) return false;

    // Verify strictly ascending order so std::lower_bound is always valid
    for (uint32_t i = 1; i < hdr.count; ++i) {
        if (keys[i] <= keys[i - 1]) return false;
    }

    g_book.keys   = std::move(keys);
    g_book.vals   = std::move(vals);
    g_book.depth  = static_cast<int>(hdr.search_depth);
    g_book.loaded = true;
    return true;
}

void opening_book_unload() {
    g_book.loaded = false;
    g_book.depth  = 0;
    g_book.keys.clear();
    g_book.vals.clear();
}

bool opening_book_is_loaded() {
    return g_book.loaded;
}

int opening_book_depth() {
    return g_book.depth;
}

uint32_t opening_book_size() {
    return g_book.loaded ? static_cast<uint32_t>(g_book.keys.size()) : 0u;
}

bool opening_book_probe(const State& st, float& out_val) {
    if (!g_book.loaded) return false;
    uint64_t key = compute_canon8_hash(st);
    auto it = std::lower_bound(g_book.keys.begin(), g_book.keys.end(), key);
    if (it == g_book.keys.end() || *it != key) return false;
    size_t idx = static_cast<size_t>(it - g_book.keys.begin());
    out_val = dequantize_prob_u16(g_book.vals[idx]);
    return true;
}

bool opening_book_save(const std::string& path, int search_depth,
                       const uint64_t* sorted_keys, const uint16_t* vals_q,
                       uint32_t count) {
    if (!sorted_keys || !vals_q || count == 0u || search_depth <= 0) return false;
    for (uint32_t i = 1; i < count; ++i) {
        if (sorted_keys[i] <= sorted_keys[i - 1]) return false;
    }

    OpeningBookHeader hdr{};
    std::memcpy(hdr.magic, "EWNB", 4);
    hdr.version      = 1u;
    hdr.search_depth = static_cast<uint32_t>(search_depth);
    hdr.count        = count;
    hdr.reserved0    = 0u;
    hdr.reserved1    = 0u;

    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) return false;
    ofs.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
    ofs.write(reinterpret_cast<const char*>(sorted_keys),
              static_cast<std::streamsize>(static_cast<size_t>(count) * sizeof(uint64_t)));
    ofs.write(reinterpret_cast<const char*>(vals_q),
              static_cast<std::streamsize>(static_cast<size_t>(count) * sizeof(uint16_t)));
    return static_cast<bool>(ofs);
}

} // namespace ewn
// ---------- END src/core/opening_book.cpp ----------

// ---------- BEGIN src/core/nn_features_v2.cpp ----------
namespace ewn {

namespace {

bool     g_feat_v2_inited = false;
uint32_t g_red_cone_all[NUM_SQUARES];      // all sq' != sq with r' >= r && c' >= c
uint32_t g_blue_cone_all[NUM_SQUARES];     // all sq' != sq with r' <= r && c' <= c
uint32_t g_red_cone_dist[NUM_SQUARES][4];  // dist bucket 0..3 => cheb_dist(sq, sq') in {1, 2, 3, 4}
uint32_t g_blue_cone_dist[NUM_SQUARES][4]; // dist bucket 0..3 => cheb_dist(sq, sq') in {1, 2, 3, 4}
uint32_t g_red_step_mask[NUM_SQUARES];     // 1-step forward moves for Red from sq
uint32_t g_blue_step_mask[NUM_SQUARES];    // 1-step forward moves for Blue from sq
int8_t   g_red_step_sq[NUM_SQUARES][3];    // dir 0:+col, 1:+row, 2:+row+col (-1 if OOB)
int8_t   g_blue_step_sq[NUM_SQUARES][3];   // dir 0:-col, 1:-row, 2:-row-col (-1 if OOB)
int      g_cheb_red[NUM_SQUARES];          // max(4-r, 4-c)
int      g_cheb_blue[NUM_SQUARES];         // max(r, c)
uint16_t g_pair_lut[NUM_SQUARES][NUM_SQUARES];
uint8_t  g_threat_dice_cnt[64][64]; // [alive_mask][flag_mask] -> count of dice faces in [0..6]

constexpr int FEAT_POW5[6] = {1, 5, 25, 125, 625, 3125};

inline int popcount32(uint32_t x) {
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_popcount(x);
#else
    int c = 0;
    while (x) {
        x &= (x - 1u);
        ++c;
    }
    return c;
#endif
}

inline int ctz8_feat(uint8_t m) {
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_ctz(static_cast<unsigned int>(m));
#else
    int i = 0;
    while (!((m >> i) & 1u)) ++i;
    return i;
#endif
}

inline float safe_logit(float p) {
    double pc = std::max(1e-5, std::min(1.0 - 1e-5, static_cast<double>(p)));
    return static_cast<float>(std::log(pc / (1.0 - pc)));
}

// Performs exact 8-way canonicalization identical to canonicalize_pos_8way(),
// also returning which diagonal (0 or 1) won.
inline uint8_t canonicalize_with_diag(const State& st, int8_t out_pos[NUM_PIECES],
                                      uint8_t& out_mask_r, uint8_t& out_mask_b) {
    int8_t base_r[6], base_b[6];
    const bool is_blue = (st.stm == BLUE);
    const int my_base  = is_blue ? PIECES_SIDE : 0;
    const int opp_base = is_blue ? 0 : PIECES_SIDE;
    for (int i = 0; i < 6; ++i) {
        int sr = st.pos[my_base + i];
        int sb = st.pos[opp_base + i];
        base_r[i] = (sr >= 0) ? static_cast<int8_t>(is_blue ? rotate_sq_180(sr) : sr) : -1;
        base_b[i] = (sb >= 0) ? static_cast<int8_t>(is_blue ? rotate_sq_180(sb) : sb) : -1;
    }

    int8_t cand0[12], cand1[12];
    for (int diag = 0; diag < 2; ++diag) {
        int8_t tr[6], tb[6];
        for (int i = 0; i < 6; ++i) {
            tr[i] = (diag && base_r[i] >= 0) ? static_cast<int8_t>(mirror_sq_diag(base_r[i])) : base_r[i];
            tb[i] = (diag && base_b[i] >= 0) ? static_cast<int8_t>(mirror_sq_diag(base_b[i])) : base_b[i];
        }
        bool rev_r = false;
        for (int i = 0; i < 6; ++i) {
            if (tr[5 - i] != tr[i]) { rev_r = (tr[5 - i] < tr[i]); break; }
        }
        bool rev_b = false;
        for (int i = 0; i < 6; ++i) {
            if (tb[5 - i] != tb[i]) { rev_b = (tb[5 - i] < tb[i]); break; }
        }
        int8_t* dst = (diag == 0) ? cand0 : cand1;
        for (int i = 0; i < 6; ++i) {
            dst[i]     = rev_r ? tr[5 - i] : tr[i];
            dst[6 + i] = rev_b ? tb[5 - i] : tb[i];
        }
    }

    uint8_t diag_choice = (std::memcmp(cand1, cand0, 12) < 0) ? 1u : 0u;
    const int8_t* best = diag_choice ? cand1 : cand0;
    std::memcpy(out_pos, best, 12);
    uint8_t mr = 0, mb = 0;
    for (int i = 0; i < 6; ++i) {
        if (best[i] >= 0)     mr |= static_cast<uint8_t>(1u << i);
        if (best[6 + i] >= 0) mb |= static_cast<uint8_t>(1u << i);
    }
    out_mask_r = mr;
    out_mask_b = mb;
    return diag_choice;
}

} // namespace

void init_features_v2_tables() {
    if (g_feat_v2_inited) return;
    init_dice_table();
    init_race_table();

    std::memset(g_red_cone_all, 0, sizeof(g_red_cone_all));
    std::memset(g_blue_cone_all, 0, sizeof(g_blue_cone_all));
    std::memset(g_red_cone_dist, 0, sizeof(g_red_cone_dist));
    std::memset(g_blue_cone_dist, 0, sizeof(g_blue_cone_dist));
    std::memset(g_red_step_mask, 0, sizeof(g_red_step_mask));
    std::memset(g_blue_step_mask, 0, sizeof(g_blue_step_mask));
    std::memset(g_red_step_sq, -1, sizeof(g_red_step_sq));
    std::memset(g_blue_step_sq, -1, sizeof(g_blue_step_sq));
    std::memset(g_pair_lut, 0, sizeof(g_pair_lut));

    for (int sq = 0; sq < NUM_SQUARES; ++sq) {
        int r = sq_row(sq);
        int c = sq_col(sq);
        g_cheb_red[sq]  = std::max(4 - r, 4 - c);
        g_cheb_blue[sq] = std::max(r, c);

        // 1-step forward moves
        if (c + 1 < BOARD_SIZE) {
            int to = make_sq(r, c + 1);
            g_red_step_sq[sq][0] = static_cast<int8_t>(to);
            g_red_step_mask[sq] |= (1u << to);
        }
        if (r + 1 < BOARD_SIZE) {
            int to = make_sq(r + 1, c);
            g_red_step_sq[sq][1] = static_cast<int8_t>(to);
            g_red_step_mask[sq] |= (1u << to);
        }
        if (r + 1 < BOARD_SIZE && c + 1 < BOARD_SIZE) {
            int to = make_sq(r + 1, c + 1);
            g_red_step_sq[sq][2] = static_cast<int8_t>(to);
            g_red_step_mask[sq] |= (1u << to);
        }

        if (c > 0) {
            int to = make_sq(r, c - 1);
            g_blue_step_sq[sq][0] = static_cast<int8_t>(to);
            g_blue_step_mask[sq] |= (1u << to);
        }
        if (r > 0) {
            int to = make_sq(r - 1, c);
            g_blue_step_sq[sq][1] = static_cast<int8_t>(to);
            g_blue_step_mask[sq] |= (1u << to);
        }
        if (r > 0 && c > 0) {
            int to = make_sq(r - 1, c - 1);
            g_blue_step_sq[sq][2] = static_cast<int8_t>(to);
            g_blue_step_mask[sq] |= (1u << to);
        }

        // Collision cones
        for (int sq2 = 0; sq2 < NUM_SQUARES; ++sq2) {
            if (sq2 == sq) continue;
            int r2 = sq_row(sq2);
            int c2 = sq_col(sq2);
            int d  = std::max(std::abs(r2 - r), std::abs(c2 - c));
            int db = std::min(3, d - 1); // 0..3 for d in {1,2,3,4}

            if (r2 >= r && c2 >= c) {
                g_red_cone_all[sq] |= (1u << sq2);
                g_red_cone_dist[sq][db] |= (1u << sq2);
            }
            if (r2 <= r && c2 <= c) {
                g_blue_cone_all[sq] |= (1u << sq2);
                g_blue_cone_dist[sq][db] |= (1u << sq2);
            }
        }
    }

    for (int a = 0; a < NUM_SQUARES; ++a) {
        for (int b = 0; b < NUM_SQUARES; ++b) {
            if (a == b) {
                g_pair_lut[a][b] = 0;
            } else {
                int lo = (a < b) ? a : b;
                int hi = (a < b) ? b : a;
                g_pair_lut[a][b] = static_cast<uint16_t>(lo * (49 - lo) / 2 + (hi - lo - 1));
            }
        }
    }

    for (int am = 0; am < 64; ++am) {
        uint8_t dice_pm[6];
        for (int d = 1; d <= 6; ++d) {
            PiecePair pr = get_movable_pieces(static_cast<uint8_t>(am), d);
            uint8_t pm = 0u;
            if (pr.p1 >= 0) pm |= static_cast<uint8_t>(1u << pr.p1);
            if (pr.p2 >= 0) pm |= static_cast<uint8_t>(1u << pr.p2);
            dice_pm[d - 1] = pm;
        }
        for (int fm = 0; fm < 64; ++fm) {
            uint8_t cnt = 0;
            for (int d = 0; d < 6; ++d) {
                if (dice_pm[d] & static_cast<uint8_t>(fm)) ++cnt;
            }
            g_threat_dice_cnt[am][fm] = cnt;
        }
    }

    g_feat_v2_inited = true;
}

int square_pair_index(int sq_a, int sq_b) {
    if (!g_feat_v2_inited) init_features_v2_tables();
    return static_cast<int>(g_pair_lut[sq_a][sq_b]);
}

uint8_t canonical_diag_choice(const State& st) {
    int8_t cpos[NUM_PIECES];
    uint8_t mr = 0, mb = 0;
    return canonicalize_with_diag(st, cpos, mr, mb);
}

uint8_t canonicalize_pos_8way_with_diag(const State& st, int8_t out_pos[NUM_PIECES],
                                        uint8_t& out_mask_r, uint8_t& out_mask_b) {
    return canonicalize_with_diag(st, out_pos, out_mask_r, out_mask_b);
}

void extract_features_v2(const State& st, FeaturesV2& out) {
    int8_t cpos[NUM_PIECES];
    uint8_t mr = 0, mb = 0;
    uint8_t diag = canonicalize_with_diag(st, cpos, mr, mb);
    extract_features_v2_from_canon(cpos, mr, mb, diag, out);
}

void extract_features_v2_from_canon(const int8_t cpos[NUM_PIECES], uint8_t mr, uint8_t mb,
                                    uint8_t canon_diag, FeaturesV2& out) {
    if (!g_feat_v2_inited) init_features_v2_tables();
    out.canon_diag = canon_diag;

    uint32_t red_occ  = 0u;
    uint32_t blue_occ = 0u;
    uint32_t red_by_dist[5]  = {0u, 0u, 0u, 0u, 0u};
    uint32_t blue_by_dist[5] = {0u, 0u, 0u, 0u, 0u};
    int nr = 0, nb = 0;
    int min_dr = 4, min_db = 4;
    int race_r = 0, race_b = 0;
    uint32_t red_fwd_union = 0u;

    uint16_t* sp = out.sparse_idx;
    int nsp = 0;

    // 1. Scan alive Red (stm) & Blue (opp) pieces: build bitboards, race indices, profiles, piece slots & tiers
    {
        uint8_t m = mr;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            int sq = cpos[i];
            uint32_t sq_bit = (1u << sq);
            red_occ |= sq_bit;
            red_fwd_union |= g_red_cone_all[sq];
            ++nr;
            int d = g_cheb_red[sq];
            red_by_dist[d] |= sq_bit;
            if (d < min_dr) min_dr = d;
            race_r += d * FEAT_POW5[i];
            uint8_t pid = get_piece_dice_profile(mr, i).profile_id;
            sp[nsp++] = static_cast<uint16_t>(FEAT_V2_PROFILE_OFF + sq * 16 + pid);
            sp[nsp++] = static_cast<uint16_t>(FEAT_V2_PIECE_OFF + i * 25 + sq);
            int tier = (i < 5 - i) ? i : (5 - i); // 0:{1,6}, 1:{2,5}, 2:{3,4}
            sp[nsp++] = static_cast<uint16_t>(FEAT_V2_TIER_OFF + sq * 3 + tier);
        }
    }
    {
        uint8_t m = mb;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            int sq = cpos[6 + i];
            uint32_t sq_bit = (1u << sq);
            blue_occ |= sq_bit;
            ++nb;
            int d = g_cheb_blue[sq];
            blue_by_dist[d] |= sq_bit;
            if (d < min_db) min_db = d;
            race_b += d * FEAT_POW5[i];
            uint8_t pid = get_piece_dice_profile(mb, i).profile_id;
            sp[nsp++] = static_cast<uint16_t>(FEAT_V2_PROFILE_OFF + 400 + sq * 16 + pid);
            sp[nsp++] = static_cast<uint16_t>(FEAT_V2_PIECE_OFF + 150 + i * 25 + sq);
            int tier = (i < 5 - i) ? i : (5 - i);
            sp[nsp++] = static_cast<uint16_t>(FEAT_V2_TIER_OFF + 75 + sq * 3 + tier);
        }
    }

    // 2. Enemy & Friendly Collision Cones + 1-Step Tactical Contacts (O(1) bitmask ops)
    //    Also track per-piece flags for Threat Dice Aggregates
    const uint32_t all_occ       = red_occ | blue_occ;
    const uint32_t red_key_mask  = red_by_dist[min_dr];
    const uint32_t blue_key_mask = blue_by_dist[min_db];
    uint8_t  r_can_win     = 0u;
    uint8_t  r_can_cap_e   = 0u;
    uint8_t  r_can_self    = 0u;
    uint8_t  r_can_cap_key = 0u;
    uint8_t  b_can_win     = 0u;
    uint8_t  b_can_cap_e   = 0u;
    uint8_t  b_can_self    = 0u;
    uint8_t  b_can_cap_key = 0u;

    // Red pieces: cones + contacts + per-piece threat flags
    {
        uint8_t m = mr;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            int sq = cpos[i];

            // Enemy collision cones (Red -> Blue) with O(1) empty-cone skip
            if (blue_occ & g_red_cone_all[sq]) {
                for (int db = 0; db < 4; ++db) {
                    if (blue_occ & g_red_cone_dist[sq][db]) {
                        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_ECONE_OFF + sq * 4 + db);
                    }
                }
            }
            // Friendly cones (Red fwd 0..3, bwd 4..7) with O(1) empty-cone skip
            if (red_occ & g_red_cone_all[sq]) {
                for (int db = 0; db < 4; ++db) {
                    if (red_occ & g_red_cone_dist[sq][db]) {
                        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_FCONE_OFF + sq * 8 + db);
                    }
                }
            }
            if (red_occ & g_blue_cone_all[sq]) {
                for (int db = 0; db < 4; ++db) {
                    if (red_occ & g_blue_cone_dist[sq][db]) {
                        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_FCONE_OFF + sq * 8 + 4 + db);
                    }
                }
            }
            // 1-step contacts (types 0: R->B, 2: R->R) with O(1) empty-contact skip
            const uint32_t sm = g_red_step_mask[sq];
            if (sm & all_occ) {
                for (int dir = 0; dir < 3; ++dir) {
                    int to = g_red_step_sq[sq][dir];
                    if (to < 0) continue;
                    uint32_t bit = (1u << to);
                    if (blue_occ & bit) {
                        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_CONTACT_OFF + sq * 12 + dir * 4 + 0);
                    }
                    if (red_occ & bit) {
                        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_CONTACT_OFF + sq * 12 + dir * 4 + 2);
                    }
                }
            }

            if ((sm & (1u << RED_GOAL_SQ)) || (nb == 1 && (sm & blue_occ))) {
                r_can_win |= static_cast<uint8_t>(1u << i);
            }
            if (sm & blue_occ)      r_can_cap_e   |= static_cast<uint8_t>(1u << i);
            if (sm & red_occ)       r_can_self    |= static_cast<uint8_t>(1u << i);
            if (sm & blue_key_mask) r_can_cap_key |= static_cast<uint8_t>(1u << i);
        }
    }

    // Blue pieces: cones + contacts + per-piece threat flags
    {
        uint8_t m = mb;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            int sq = cpos[6 + i];

            // Enemy collision cones (Blue -> Red) with O(1) empty-cone skip
            if (red_occ & g_blue_cone_all[sq]) {
                for (int db = 0; db < 4; ++db) {
                    if (red_occ & g_blue_cone_dist[sq][db]) {
                        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_ECONE_OFF + 100 + sq * 4 + db);
                    }
                }
            }
            // Friendly cones (Blue fwd 0..3, bwd 4..7) with O(1) empty-cone skip
            if (blue_occ & g_blue_cone_all[sq]) {
                for (int db = 0; db < 4; ++db) {
                    if (blue_occ & g_blue_cone_dist[sq][db]) {
                        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_FCONE_OFF + 200 + sq * 8 + db);
                    }
                }
            }
            if (blue_occ & g_red_cone_all[sq]) {
                for (int db = 0; db < 4; ++db) {
                    if (blue_occ & g_red_cone_dist[sq][db]) {
                        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_FCONE_OFF + 200 + sq * 8 + 4 + db);
                    }
                }
            }
            // 1-step contacts (types 1: B->R, 3: B->B) with O(1) empty-contact skip
            const uint32_t sm = g_blue_step_mask[sq];
            if (sm & all_occ) {
                for (int dir = 0; dir < 3; ++dir) {
                    int to = g_blue_step_sq[sq][dir];
                    if (to < 0) continue;
                    uint32_t bit = (1u << to);
                    if (red_occ & bit) {
                        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_CONTACT_OFF + sq * 12 + dir * 4 + 1);
                    }
                    if (blue_occ & bit) {
                        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_CONTACT_OFF + sq * 12 + dir * 4 + 3);
                    }
                }
            }

            if ((sm & (1u << BLUE_GOAL_SQ)) || (nr == 1 && (sm & red_occ))) {
                b_can_win |= static_cast<uint8_t>(1u << i);
            }
            if (sm & red_occ)      b_can_cap_e   |= static_cast<uint8_t>(1u << i);
            if (sm & blue_occ)     b_can_self    |= static_cast<uint8_t>(1u << i);
            if (sm & red_key_mask) b_can_cap_key |= static_cast<uint8_t>(1u << i);
        }
    }

    // 3. Shared-Choice Gap Edges (gap > 0) & Immediate Adjacent-Number Edges (gap == 0)
    //    Both strictly reversal-invariant unordered square pairs!
    {
        int prev = -1;
        uint8_t m = mr;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            if (prev >= 0) {
                int gap = i - prev - 1;
                uint16_t pidx = g_pair_lut[cpos[prev]][cpos[i]];
                if (gap > 0) {
                    uint16_t idx = static_cast<uint16_t>(FEAT_V2_GAP_OFF + pidx);
                    for (int g = 0; g < gap; ++g) sp[nsp++] = idx;
                } else {
                    sp[nsp++] = static_cast<uint16_t>(FEAT_V2_ADJ_OFF + pidx);
                }
            }
            prev = i;
        }
    }
    {
        int prev = -1;
        uint8_t m = mb;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            if (prev >= 0) {
                int gap = i - prev - 1;
                uint16_t pidx = g_pair_lut[cpos[6 + prev]][cpos[6 + i]];
                if (gap > 0) {
                    uint16_t idx = static_cast<uint16_t>(FEAT_V2_GAP_OFF + 300 + pidx);
                    for (int g = 0; g < gap; ++g) sp[nsp++] = idx;
                } else {
                    sp[nsp++] = static_cast<uint16_t>(FEAT_V2_ADJ_OFF + 300 + pidx);
                }
            }
            prev = i;
        }
    }

    // 4. Global Sparse Features
    const bool decoupled = ((red_fwd_union & blue_occ) == 0u);
    if (nr >= 1 && nb >= 1) {
        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_COUNT_OFF + (nr - 1) * 6 + (nb - 1));
        int dr_c = std::max(1, std::min(4, min_dr));
        int db_c = std::max(1, std::min(4, min_db));
        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_LEAD_OFF + (dr_c - 1) * 4 + (db_c - 1));
    }
    if (decoupled) {
        sp[nsp++] = static_cast<uint16_t>(FEAT_V2_DECOUPLED_OFF);
    }
    out.num_sparse = nsp;

    // 5. Threat Dice Aggregates via O(1) 4 KB LUT (8-way invariant, bit-exact)
    const int d_r_win  = g_threat_dice_cnt[mr][r_can_win];
    const int d_r_cap  = g_threat_dice_cnt[mr][r_can_cap_e];
    const int d_r_self = g_threat_dice_cnt[mr][r_can_self];
    const int d_r_key  = g_threat_dice_cnt[mr][r_can_cap_key];
    const int d_b_win  = g_threat_dice_cnt[mb][b_can_win];
    const int d_b_cap  = g_threat_dice_cnt[mb][b_can_cap_e];
    const int d_b_self = g_threat_dice_cnt[mb][b_can_self];
    const int d_b_key  = g_threat_dice_cnt[mb][b_can_cap_key];

    // 6. Dense 24 Features + Unscaled logit_race
    const float p_race = race_win_prob_idx(race_r, race_b);
    const float l_race = safe_logit(p_race);
    const float* fr = race_cdf_row(race_r);
    const float* fb = race_cdf_row(race_b);
    const float er  = race_expected_turns(race_r);
    const float eb  = race_expected_turns(race_b);

    out.logit_race = l_race;
    float* d = out.dense;
    d[0]  = p_race;
    d[1]  = l_race * 0.1f;
    d[2]  = fr[1];
    d[3]  = fr[2];
    d[4]  = fr[3];
    d[5]  = fr[4];
    d[6]  = fb[1];
    d[7]  = fb[2];
    d[8]  = fb[3];
    d[9]  = fb[4];
    d[10] = (eb - er) * 0.125f;
    d[11] = static_cast<float>(d_r_win)  * (1.0f / 6.0f);
    d[12] = static_cast<float>(d_b_win)  * (1.0f / 6.0f);
    d[13] = static_cast<float>(d_r_cap)  * (1.0f / 6.0f);
    d[14] = static_cast<float>(d_b_cap)  * (1.0f / 6.0f);
    d[15] = static_cast<float>(d_r_self) * (1.0f / 6.0f);
    d[16] = static_cast<float>(d_b_self) * (1.0f / 6.0f);
    d[17] = static_cast<float>(d_b_key)  * (1.0f / 6.0f); // Red's key piece threatened by Blue
    d[18] = static_cast<float>(d_r_key)  * (1.0f / 6.0f); // Blue's key piece threatened by Red
    d[19] = decoupled ? 1.0f : 0.0f;
    d[20] = static_cast<float>(nr) * (1.0f / 6.0f);
    d[21] = static_cast<float>(nb) * (1.0f / 6.0f);
    d[22] = static_cast<float>(nr - nb) * (1.0f / 6.0f);
    d[23] = static_cast<float>(min_db - min_dr) * 0.25f;
}

void extract_dense_proto_a(const State& st, float out_dense[NUM_DENSE_V2_PROTOA],
                           float& out_logit_race, uint8_t& out_canon_diag) {
    if (!g_feat_v2_inited) init_features_v2_tables();

    int8_t cpos[NUM_PIECES];
    uint8_t mr = 0, mb = 0;
    out_canon_diag = canonicalize_with_diag(st, cpos, mr, mb);

    uint32_t red_occ  = 0u;
    uint32_t blue_occ = 0u;
    int nr = 0, nb = 0;
    int min_dr = 4, min_db = 4;
    int race_r = 0, race_b = 0;
    uint32_t red_fwd_union = 0u;

    {
        uint8_t m = mr;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            int sq = cpos[i];
            red_occ |= (1u << sq);
            red_fwd_union |= g_red_cone_all[sq];
            ++nr;
            int d = g_cheb_red[sq];
            if (d < min_dr) min_dr = d;
            race_r += d * FEAT_POW5[i];
        }
    }
    {
        uint8_t m = mb;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            int sq = cpos[6 + i];
            blue_occ |= (1u << sq);
            ++nb;
            int d = g_cheb_blue[sq];
            if (d < min_db) min_db = d;
            race_b += d * FEAT_POW5[i];
        }
    }

    uint32_t red_key_mask = 0u, blue_key_mask = 0u;
    uint8_t r_can_win = 0u, r_can_cap_e = 0u, r_can_self = 0u, r_can_cap_key = 0u;
    uint8_t b_can_win = 0u, b_can_cap_e = 0u, b_can_self = 0u, b_can_cap_key = 0u;

    int r_econe_d1 = 0, r_econe_d2 = 0, b_econe_d1 = 0, b_econe_d2 = 0;
    int r_fcone_d1 = 0, b_fcone_d1 = 0, r_gap_sum = 0, b_gap_sum = 0;

    {
        uint8_t m = mr;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            if (g_cheb_red[cpos[i]] == min_dr) red_key_mask |= (1u << cpos[i]);
        }
    }
    {
        uint8_t m = mb;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            if (g_cheb_blue[cpos[6 + i]] == min_db) blue_key_mask |= (1u << cpos[6 + i]);
        }
    }

    {
        int prev = -1;
        uint8_t m = mr;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            int sq = cpos[i];
            if (prev >= 0 && i - prev > 1) r_gap_sum += (i - prev - 1);
            prev = i;

            r_econe_d1 += popcount32(blue_occ & g_red_cone_dist[sq][0]);
            r_econe_d2 += popcount32(blue_occ & g_red_cone_dist[sq][1]);
            r_fcone_d1 += popcount32(red_occ  & g_red_cone_dist[sq][0]);

            uint32_t sm = g_red_step_mask[sq];
            if ((sm & (1u << RED_GOAL_SQ)) || (nb == 1 && (sm & blue_occ))) r_can_win |= static_cast<uint8_t>(1u << i);
            if (sm & blue_occ)      r_can_cap_e   |= static_cast<uint8_t>(1u << i);
            if (sm & red_occ)       r_can_self    |= static_cast<uint8_t>(1u << i);
            if (sm & blue_key_mask) r_can_cap_key |= static_cast<uint8_t>(1u << i);
        }
    }
    {
        int prev = -1;
        uint8_t m = mb;
        while (m) {
            int i = ctz8_feat(m);
            m &= static_cast<uint8_t>(m - 1);
            int sq = cpos[6 + i];
            if (prev >= 0 && i - prev > 1) b_gap_sum += (i - prev - 1);
            prev = i;

            b_econe_d1 += popcount32(red_occ  & g_blue_cone_dist[sq][0]);
            b_econe_d2 += popcount32(red_occ  & g_blue_cone_dist[sq][1]);
            b_fcone_d1 += popcount32(blue_occ & g_blue_cone_dist[sq][0]);

            uint32_t sm = g_blue_step_mask[sq];
            if ((sm & (1u << BLUE_GOAL_SQ)) || (nr == 1 && (sm & red_occ))) b_can_win |= static_cast<uint8_t>(1u << i);
            if (sm & red_occ)      b_can_cap_e   |= static_cast<uint8_t>(1u << i);
            if (sm & blue_occ)     b_can_self    |= static_cast<uint8_t>(1u << i);
            if (sm & red_key_mask) b_can_cap_key |= static_cast<uint8_t>(1u << i);
        }
    }

    int d_r_win = 0, d_r_cap = 0, d_r_self = 0, d_r_key = 0;
    int d_b_win = 0, d_b_cap = 0, d_b_self = 0, d_b_key = 0;
    for (int dice = 1; dice <= 6; ++dice) {
        PiecePair pr = get_movable_pieces(mr, dice);
        uint8_t pm_r = 0u;
        if (pr.p1 >= 0) pm_r |= static_cast<uint8_t>(1u << pr.p1);
        if (pr.p2 >= 0) pm_r |= static_cast<uint8_t>(1u << pr.p2);
        if (pm_r & r_can_win)     ++d_r_win;
        if (pm_r & r_can_cap_e)   ++d_r_cap;
        if (pm_r & r_can_self)    ++d_r_self;
        if (pm_r & r_can_cap_key) ++d_r_key;

        PiecePair pb = get_movable_pieces(mb, dice);
        uint8_t pm_b = 0u;
        if (pb.p1 >= 0) pm_b |= static_cast<uint8_t>(1u << pb.p1);
        if (pb.p2 >= 0) pm_b |= static_cast<uint8_t>(1u << pb.p2);
        if (pm_b & b_can_win)     ++d_b_win;
        if (pm_b & b_can_cap_e)   ++d_b_cap;
        if (pm_b & b_can_self)    ++d_b_self;
        if (pm_b & b_can_cap_key) ++d_b_key;
    }

    const bool decoupled = ((red_fwd_union & blue_occ) == 0u);
    const float p_race = race_win_prob_idx(race_r, race_b);
    const float l_race = safe_logit(p_race);
    const float* fr = race_cdf_row(race_r);
    const float* fb = race_cdf_row(race_b);
    const float er  = race_expected_turns(race_r);
    const float eb  = race_expected_turns(race_b);

    out_logit_race = l_race;
    float* d = out_dense;
    d[0]  = p_race;
    d[1]  = l_race * 0.1f;
    d[2]  = fr[1];
    d[3]  = fr[2];
    d[4]  = fr[3];
    d[5]  = fr[4];
    d[6]  = fb[1];
    d[7]  = fb[2];
    d[8]  = fb[3];
    d[9]  = fb[4];
    d[10] = (eb - er) * 0.125f;
    d[11] = static_cast<float>(d_r_win)  * (1.0f / 6.0f);
    d[12] = static_cast<float>(d_b_win)  * (1.0f / 6.0f);
    d[13] = static_cast<float>(d_r_cap)  * (1.0f / 6.0f);
    d[14] = static_cast<float>(d_b_cap)  * (1.0f / 6.0f);
    d[15] = static_cast<float>(d_r_self) * (1.0f / 6.0f);
    d[16] = static_cast<float>(d_b_self) * (1.0f / 6.0f);
    d[17] = static_cast<float>(d_b_key)  * (1.0f / 6.0f);
    d[18] = static_cast<float>(d_r_key)  * (1.0f / 6.0f);
    d[19] = decoupled ? 1.0f : 0.0f;
    d[20] = static_cast<float>(nr) * (1.0f / 6.0f);
    d[21] = static_cast<float>(nb) * (1.0f / 6.0f);
    d[22] = static_cast<float>(nr - nb) * (1.0f / 6.0f);
    d[23] = static_cast<float>(min_db - min_dr) * 0.25f;
    // 8 lightweight tactical cone/gap summaries for Prototype A
    d[24] = static_cast<float>(r_econe_d1) * 0.25f;
    d[25] = static_cast<float>(r_econe_d2) * 0.25f;
    d[26] = static_cast<float>(b_econe_d1) * 0.25f;
    d[27] = static_cast<float>(b_econe_d2) * 0.25f;
    d[28] = static_cast<float>(r_fcone_d1) * 0.25f;
    d[29] = static_cast<float>(b_fcone_d1) * 0.25f;
    d[30] = static_cast<float>(r_gap_sum)  * 0.25f;
    d[31] = static_cast<float>(b_gap_sum)  * 0.25f;
}

} // namespace ewn
// ---------- END src/core/nn_features_v2.cpp ----------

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
// ---------- END src/core/eval_heuristic.cpp ----------

// ---------- BEGIN src/core/eval_nnue.cpp ----------
#if defined(__AVX2__)
#include <immintrin.h>
#define EWN_HAS_AVX2_KERNEL 1
#define EWN_AVX2_TARGET
#elif (defined(__GNUC__) || defined(__clang__)) && defined(__x86_64__)
#include <immintrin.h>
#define EWN_HAS_AVX2_KERNEL 1
#define EWN_RUNTIME_AVX2 1
#define EWN_AVX2_TARGET __attribute__((target("avx2")))
#elif defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace ewn {

namespace {

NNUENetwork g_nnue_net{};

#ifdef EWN_RUNTIME_AVX2
inline bool cpu_supports_avx2() {
    static const bool supported = []() -> bool {
        __builtin_cpu_init();
        return __builtin_cpu_supports("avx2") != 0;
    }();
    return supported;
}
#endif

// Legacy V1 canonical piece-square feature indices for Red & Blue perspectives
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

inline int16_t clamp_i16(int v) {
    if (v < -32767) return -32767;
    if (v >  32767) return  32767;
    return static_cast<int16_t>(v);
}

// Minimal RFC-1924 / ASCII85-style Base85 decoder (alphabet '!' (33) .. 'u' (117))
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

// ============================================================
// V2 Scalar & AVX2 Quantized Inference Kernels (QA=512, int16 madd_epi16)
//   L1: int16_t accumulation (QA = 512), CReLU -> i16 [0..512] (zero shift/rounding loss!)
//   L2: i16[H1] * i16[H2, H1] (int32 dot via madd_epi16) + float[D] * float[H2, D] -> CReLU i16[0..512]
//   L3: i16[H2=32] * i16[H3=16, 32] (int32 dot via 2x madd_epi16) -> CReLU float[H3]
//   L4: float[H3] * w4 + b4 + w_race * logit_race -> sigmoid clamped [EVAL_MIN, EVAL_MAX]
// ============================================================

#if defined(__SSE2__)
inline int32_t hsum_epi32_sse2(__m128i v) {
    __m128i shuf = _mm_shuffle_epi32(v, _MM_SHUFFLE(1, 0, 3, 2));
    v = _mm_add_epi32(v, shuf);
    shuf = _mm_shuffle_epi32(v, _MM_SHUFFLE(0, 1, 0, 1));
    v = _mm_add_epi32(v, shuf);
    return _mm_cvtsi128_si32(v);
}

// Universal x86-64 SSE2 kernel for H1=64, H2=32, H3=16, D=24 (zero XMM register spills!)
inline float v2_head_h64_d24_sse2(const NNUENetwork& net, const int16_t* acc_i16,
                                  const float* dense, float logit_race) {
    constexpr int H1 = 64;
    constexpr int H2 = 32;
    constexpr int H3 = 16;
    constexpr int D  = NUM_DENSE_V2; // 24

    alignas(16) int16_t u1[H1];
    const __m128i vzero = _mm_setzero_si128();
    const __m128i vmaxq = _mm_set1_epi16(static_cast<short>(NNUE_V2_QA));
    for (int i = 0; i < H1; i += 8) {
        __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(acc_i16 + i));
        a = _mm_min_epi16(_mm_max_epi16(a, vzero), vmaxq);
        _mm_store_si128(reinterpret_cast<__m128i*>(u1 + i), a);
    }

    alignas(16) int16_t u2[H2];
    for (int j = 0; j < H2; ++j) {
        const int16_t* w_h1 = net.v2_w2_h1_q + j * H1;
        __m128i s0 = _mm_madd_epi16(_mm_load_si128(reinterpret_cast<const __m128i*>(u1 + 0)),  _mm_loadu_si128(reinterpret_cast<const __m128i*>(w_h1 + 0)));
        __m128i s1 = _mm_madd_epi16(_mm_load_si128(reinterpret_cast<const __m128i*>(u1 + 8)),  _mm_loadu_si128(reinterpret_cast<const __m128i*>(w_h1 + 8)));
        __m128i s2 = _mm_madd_epi16(_mm_load_si128(reinterpret_cast<const __m128i*>(u1 + 16)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(w_h1 + 16)));
        __m128i s3 = _mm_madd_epi16(_mm_load_si128(reinterpret_cast<const __m128i*>(u1 + 24)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(w_h1 + 24)));
        s0 = _mm_add_epi32(s0, s1);
        s2 = _mm_add_epi32(s2, s3);
        __m128i s4 = _mm_madd_epi16(_mm_load_si128(reinterpret_cast<const __m128i*>(u1 + 32)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(w_h1 + 32)));
        __m128i s5 = _mm_madd_epi16(_mm_load_si128(reinterpret_cast<const __m128i*>(u1 + 40)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(w_h1 + 40)));
        __m128i s6 = _mm_madd_epi16(_mm_load_si128(reinterpret_cast<const __m128i*>(u1 + 48)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(w_h1 + 48)));
        __m128i s7 = _mm_madd_epi16(_mm_load_si128(reinterpret_cast<const __m128i*>(u1 + 56)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(w_h1 + 56)));
        s4 = _mm_add_epi32(s4, s5);
        s6 = _mm_add_epi32(s6, s7);
        int32_t idot = hsum_epi32_sse2(_mm_add_epi32(_mm_add_epi32(s0, s2), _mm_add_epi32(s4, s6)));

        const float* w_d = net.v2_w2_d + j * D;
        __m128 f0 = _mm_mul_ps(_mm_loadu_ps(dense + 0),  _mm_loadu_ps(w_d + 0));
        __m128 f1 = _mm_mul_ps(_mm_loadu_ps(dense + 4),  _mm_loadu_ps(w_d + 4));
        __m128 f2 = _mm_mul_ps(_mm_loadu_ps(dense + 8),  _mm_loadu_ps(w_d + 8));
        __m128 f3 = _mm_mul_ps(_mm_loadu_ps(dense + 12), _mm_loadu_ps(w_d + 12));
        __m128 f4 = _mm_mul_ps(_mm_loadu_ps(dense + 16), _mm_loadu_ps(w_d + 16));
        __m128 f5 = _mm_mul_ps(_mm_loadu_ps(dense + 20), _mm_loadu_ps(w_d + 20));
        f0 = _mm_add_ps(_mm_add_ps(f0, f1), _mm_add_ps(f2, f3));
        f0 = _mm_add_ps(f0, _mm_add_ps(f4, f5));
        __m128 fsh = _mm_shuffle_ps(f0, f0, _MM_SHUFFLE(2, 3, 0, 1));
        f0 = _mm_add_ps(f0, fsh);
        fsh = _mm_movehl_ps(fsh, f0);
        f0 = _mm_add_ss(f0, fsh);

        float sum = net.v2_b2[j] + static_cast<float>(idot) * net.v2_scale_w2_h1[j] + _mm_cvtss_f32(f0);
        float c = (sum < 0.0f) ? 0.0f : (sum > 1.0f ? 1.0f : sum);
        int q = static_cast<int>(c * static_cast<float>(NNUE_V2_QA) + 0.5f);
        if (q > NNUE_V2_QA) q = NNUE_V2_QA;
        u2[j] = static_cast<int16_t>(q);
    }

    const __m128i xu2_0 = _mm_load_si128(reinterpret_cast<const __m128i*>(u2 + 0));
    const __m128i xu2_1 = _mm_load_si128(reinterpret_cast<const __m128i*>(u2 + 8));
    const __m128i xu2_2 = _mm_load_si128(reinterpret_cast<const __m128i*>(u2 + 16));
    const __m128i xu2_3 = _mm_load_si128(reinterpret_cast<const __m128i*>(u2 + 24));
    float res_logit = net.v2_b4;
    for (int k = 0; k < H3; ++k) {
        const int16_t* w3 = net.v2_w3_q + k * H2;
        __m128i p0 = _mm_madd_epi16(xu2_0, _mm_loadu_si128(reinterpret_cast<const __m128i*>(w3 + 0)));
        __m128i p1 = _mm_madd_epi16(xu2_1, _mm_loadu_si128(reinterpret_cast<const __m128i*>(w3 + 8)));
        __m128i p2 = _mm_madd_epi16(xu2_2, _mm_loadu_si128(reinterpret_cast<const __m128i*>(w3 + 16)));
        __m128i p3 = _mm_madd_epi16(xu2_3, _mm_loadu_si128(reinterpret_cast<const __m128i*>(w3 + 24)));
        int32_t idot = hsum_epi32_sse2(_mm_add_epi32(_mm_add_epi32(p0, p1), _mm_add_epi32(p2, p3)));
        float sum = net.v2_b3[k] + static_cast<float>(idot) * net.v2_scale_w3[k];
        float c = (sum < 0.0f) ? 0.0f : (sum > 1.0f ? 1.0f : sum);
        res_logit += net.v2_w4[k] * c;
    }

    float total_logit = net.w_race * logit_race + res_logit;
    float prob = 1.0f / (1.0f + std::exp(-total_logit));
    return std::max(EVAL_MIN, std::min(EVAL_MAX, prob));
}
#endif

// Pure C++17 compile-time specialized fast path for locked Student V2 Proto B H1=64:
// Uses SSE2 _mm_madd_epi16 on x86-64 (bit-exact with scalar & AVX2) and scalar fallback elsewhere.
inline float v2_head_h64_d24_scalar(const NNUENetwork& net, const int16_t* acc_i16,
                                    const float* dense, float logit_race) {
#if defined(__SSE2__)
    return v2_head_h64_d24_sse2(net, acc_i16, dense, logit_race);
#else
    constexpr int H1 = 64;
    constexpr int H2 = 32;
    constexpr int H3 = 16;
    constexpr int D  = NUM_DENSE_V2; // 24

    alignas(16) int16_t u1[H1];
    for (int i = 0; i < H1; ++i) {
        int16_t v = acc_i16[i];
        v = (v < 0) ? static_cast<int16_t>(0) : (v > NNUE_V2_QA ? static_cast<int16_t>(NNUE_V2_QA) : v);
        u1[i] = v;
    }

    alignas(16) int16_t u2[H2];
    for (int j = 0; j < H2; ++j) {
        const int16_t* w_h1 = net.v2_w2_h1_q + j * H1;
        int32_t idot = 0;
        for (int i = 0; i < H1; ++i) {
            idot += static_cast<int32_t>(u1[i]) * static_cast<int32_t>(w_h1[i]);
        }
        float sum = net.v2_b2[j] + static_cast<float>(idot) * net.v2_scale_w2_h1[j];
        const float* w_d = net.v2_w2_d + j * D;
        for (int k = 0; k < D; ++k) {
            sum += w_d[k] * dense[k];
        }
        float c = (sum < 0.0f) ? 0.0f : (sum > 1.0f ? 1.0f : sum);
        int q = static_cast<int>(c * static_cast<float>(NNUE_V2_QA) + 0.5f);
        if (q > NNUE_V2_QA) q = NNUE_V2_QA;
        u2[j] = static_cast<int16_t>(q);
    }

    float res_logit = net.v2_b4;
    for (int k = 0; k < H3; ++k) {
        const int16_t* w3 = net.v2_w3_q + k * H2;
        int32_t idot = 0;
        for (int j = 0; j < H2; ++j) {
            idot += static_cast<int32_t>(u2[j]) * static_cast<int32_t>(w3[j]);
        }
        float sum = net.v2_b3[k] + static_cast<float>(idot) * net.v2_scale_w3[k];
        float c = (sum < 0.0f) ? 0.0f : (sum > 1.0f ? 1.0f : sum);
        res_logit += net.v2_w4[k] * c;
    }

    float total_logit = net.w_race * logit_race + res_logit;
    float prob = 1.0f / (1.0f + std::exp(-total_logit));
    return std::max(EVAL_MIN, std::min(EVAL_MAX, prob));
#endif
}

inline float v2_head_from_acc_scalar(const NNUENetwork& net, const int16_t* acc_i16,
                                     const float* dense, float logit_race) {
    if (net.h1 == 64 && net.h2 == 32 && net.h3 == 16 && net.num_dense == NUM_DENSE_V2) {
        return v2_head_h64_d24_scalar(net, acc_i16, dense, logit_race);
    }
    const int H1 = net.h1;
    const int H2 = net.h2; // 32
    const int H3 = net.h3; // 16
    const int D  = net.num_dense;

    int16_t u1[NNUE_MAX_H1];
    for (int i = 0; i < H1; ++i) {
        int v = static_cast<int>(acc_i16[i]);
        if (v <= 0) u1[i] = 0;
        else if (v >= NNUE_V2_QA) u1[i] = static_cast<int16_t>(NNUE_V2_QA);
        else u1[i] = static_cast<int16_t>(v);
    }

    int16_t u2[NNUE_MAX_H2];
    for (int j = 0; j < H2; ++j) {
        const int16_t* w_h1 = net.v2_w2_h1_q + static_cast<size_t>(j) * H1;
        int32_t idot = 0;
        for (int i = 0; i < H1; ++i) {
            idot += static_cast<int32_t>(u1[i]) * static_cast<int32_t>(w_h1[i]);
        }
        float sum = net.v2_b2[j] + static_cast<float>(idot) * net.v2_scale_w2_h1[j];
        const float* w_d = net.v2_w2_d + static_cast<size_t>(j) * D;
        for (int k = 0; k < D; ++k) {
            sum += w_d[k] * dense[k];
        }
        float c = (sum < 0.0f) ? 0.0f : (sum > 1.0f ? 1.0f : sum);
        int q = static_cast<int>(c * static_cast<float>(NNUE_V2_QA) + 0.5f);
        if (q > NNUE_V2_QA) q = NNUE_V2_QA;
        u2[j] = static_cast<int16_t>(q);
    }

    float res_logit = net.v2_b4;
    for (int k = 0; k < H3; ++k) {
        const int16_t* w3 = net.v2_w3_q + static_cast<size_t>(k) * H2;
        int32_t idot = 0;
        for (int j = 0; j < H2; ++j) {
            idot += static_cast<int32_t>(u2[j]) * static_cast<int32_t>(w3[j]);
        }
        float sum = net.v2_b3[k] + static_cast<float>(idot) * net.v2_scale_w3[k];
        float c = (sum < 0.0f) ? 0.0f : (sum > 1.0f ? 1.0f : sum);
        res_logit += net.v2_w4[k] * c;
    }

    float total_logit = net.w_race * logit_race + res_logit;
    float prob = 1.0f / (1.0f + std::exp(-total_logit));
    return std::max(EVAL_MIN, std::min(EVAL_MAX, prob));
}

#ifdef EWN_HAS_AVX2_KERNEL
EWN_AVX2_TARGET inline int32_t hsum_epi32_avx2(__m256i v) {
    __m128i vlow  = _mm256_castsi256_si128(v);
    __m128i vhigh = _mm256_extracti128_si256(v, 1);
    vlow = _mm_add_epi32(vlow, vhigh);
    __m128i shuf = _mm_shuffle_epi32(vlow, _MM_SHUFFLE(1, 0, 3, 2));
    vlow = _mm_add_epi32(vlow, shuf);
    shuf = _mm_shuffle_epi32(vlow, _MM_SHUFFLE(0, 1, 0, 1));
    vlow = _mm_add_epi32(vlow, shuf);
    return _mm_cvtsi128_si32(vlow);
}

EWN_AVX2_TARGET inline float v2_head_from_acc_avx2(const NNUENetwork& net, const int16_t* acc_i16,
                                                   const float* dense, float logit_race) {
    const int H1 = net.h1; // 64 or 128
    const int H2 = net.h2; // 32
    const int H3 = net.h3; // 16
    const int D  = net.num_dense;

    // 1. Exact CReLU clamp(acc, 0, 512) -> int16_t [0..512] (zero rounding/pack overhead!)
    alignas(32) int16_t u1[NNUE_MAX_H1];
    const __m256i vzero = _mm256_setzero_si256();
    const __m256i vmaxq = _mm256_set1_epi16(static_cast<short>(NNUE_V2_QA));
    for (int i = 0; i < H1; i += 16) {
        __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(acc_i16 + i));
        a = _mm256_min_epi16(_mm256_max_epi16(a, vzero), vmaxq);
        _mm256_store_si256(reinterpret_cast<__m256i*>(u1 + i), a);
    }

    // 2. Layer 2: i16[H1] * i16[H2, H1] via madd_epi16 (1 instruction per 16 weights, zero overflow!)
    alignas(32) int16_t u2[NNUE_MAX_H2];
    for (int j = 0; j < H2; ++j) {
        const int16_t* w_h1 = net.v2_w2_h1_q + static_cast<size_t>(j) * H1;
        __m256i acc32 = _mm256_setzero_si256();
        for (int i = 0; i < H1; i += 16) {
            __m256i xu = _mm256_load_si256(reinterpret_cast<const __m256i*>(u1 + i));
            __m256i wi = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(w_h1 + i));
            acc32 = _mm256_add_epi32(acc32, _mm256_madd_epi16(xu, wi));
        }
        int32_t idot = hsum_epi32_avx2(acc32);
        const float* w_d = net.v2_w2_d + static_cast<size_t>(j) * D;
        float dsum = 0.0f;
        if (D == 24) {
            __m256 f0 = _mm256_mul_ps(_mm256_loadu_ps(w_d + 0),  _mm256_loadu_ps(dense + 0));
            __m256 f1 = _mm256_mul_ps(_mm256_loadu_ps(w_d + 8),  _mm256_loadu_ps(dense + 8));
            __m256 f2 = _mm256_mul_ps(_mm256_loadu_ps(w_d + 16), _mm256_loadu_ps(dense + 16));
            __m256 s  = _mm256_add_ps(_mm256_add_ps(f0, f1), f2);
            __m128 lo = _mm256_castps256_ps128(s);
            __m128 hi = _mm256_extractf128_ps(s, 1);
            lo = _mm_add_ps(lo, hi);
            __m128 sh = _mm_shuffle_ps(lo, lo, _MM_SHUFFLE(2, 3, 0, 1));
            lo = _mm_add_ps(lo, sh);
            sh = _mm_movehl_ps(sh, lo);
            lo = _mm_add_ss(lo, sh);
            dsum = _mm_cvtss_f32(lo);
        } else {
            for (int k = 0; k < D; ++k) dsum += w_d[k] * dense[k];
        }
        float sum = net.v2_b2[j] + static_cast<float>(idot) * net.v2_scale_w2_h1[j] + dsum;
        float c = (sum < 0.0f) ? 0.0f : (sum > 1.0f ? 1.0f : sum);
        int q = static_cast<int>(c * static_cast<float>(NNUE_V2_QA) + 0.5f);
        if (q > NNUE_V2_QA) q = NNUE_V2_QA;
        u2[j] = static_cast<int16_t>(q);
    }

    // 3. Layer 3: H2 == 32 => 2x madd_epi16 per neuron!
    const __m256i xu2_0 = _mm256_load_si256(reinterpret_cast<const __m256i*>(u2));
    const __m256i xu2_1 = _mm256_load_si256(reinterpret_cast<const __m256i*>(u2 + 16));
    float res_logit = net.v2_b4;
    for (int k = 0; k < H3; ++k) {
        const int16_t* w3 = net.v2_w3_q + static_cast<size_t>(k) * H2;
        __m256i p0 = _mm256_madd_epi16(xu2_0, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(w3)));
        __m256i p1 = _mm256_madd_epi16(xu2_1, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(w3 + 16)));
        int32_t idot = hsum_epi32_avx2(_mm256_add_epi32(p0, p1));
        float sum = net.v2_b3[k] + static_cast<float>(idot) * net.v2_scale_w3[k];
        float c = (sum < 0.0f) ? 0.0f : (sum > 1.0f ? 1.0f : sum);
        res_logit += net.v2_w4[k] * c;
    }

    float total_logit = net.w_race * logit_race + res_logit;
    float prob = 1.0f / (1.0f + std::exp(-total_logit));
    return std::max(EVAL_MIN, std::min(EVAL_MAX, prob));
}
#endif

// Helper: Proto A feature index for piece on side perspective + diagonal
inline int proto_a_feat_idx(bool is_my_piece, int sq, uint8_t profile_id) {
    return (is_my_piece ? 0 : 400) + sq * 16 + static_cast<int>(profile_id);
}

inline void acc_add_row(int16_t* dst, const int16_t* row, int H1) {
#ifdef __AVX2__
    for (int i = 0; i < H1; i += 16) {
        __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(dst + i));
        __m256i b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + i));
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i), _mm256_add_epi16(a, b));
    }
#else
    for (int i = 0; i < H1; ++i) dst[i] = static_cast<int16_t>(dst[i] + row[i]);
#endif
}

inline void acc_sub_row(int16_t* dst, const int16_t* row, int H1) {
#ifdef __AVX2__
    for (int i = 0; i < H1; i += 16) {
        __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(dst + i));
        __m256i b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + i));
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i), _mm256_sub_epi16(a, b));
    }
#else
    for (int i = 0; i < H1; ++i) dst[i] = static_cast<int16_t>(dst[i] - row[i]);
#endif
}

// Pure standard C++17 compile-time specialized fast path for legacy V1 H1=64, SCReLU, single-head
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

bool load_v3_mem(const uint8_t* data, size_t size, const NNUEHeader& hdr, NNUENetwork& net) {
    const uint8_t arch = static_cast<uint8_t>(hdr.reserved_pad[0]);
    const int h1       = static_cast<int>(hdr.h1);
    const int h2       = static_cast<int>(hdr.h2);
    const int h3       = static_cast<int>(hdr.reserved_pad[1]);
    const int n_sp     = static_cast<int>(hdr.reserved_pad[2]);
    const int n_d      = static_cast<int>(hdr.reserved_pad[3]);

    if (arch != NNUE_ARCH_V2_PROTO_A && arch != NNUE_ARCH_V2_PROTO_B) return false;
    if ((h1 != 64 && h1 != 128) || h2 != 32 || h3 != 16) return false;
    if (arch == NNUE_ARCH_V2_PROTO_A && (n_sp != NUM_SPARSE_V2_PROTOA || n_d != NUM_DENSE_V2_PROTOA)) return false;
    if (arch == NNUE_ARCH_V2_PROTO_B && (n_sp != NUM_SPARSE_V2 || n_d != NUM_DENSE_V2)) return false;
    if (hdr.w1_bits != 8 && hdr.w1_bits != 16) return false;

    const size_t w1_cnt    = static_cast<size_t>(n_sp) * static_cast<size_t>(h1);
    const size_t w2_h1_cnt = static_cast<size_t>(h2) * static_cast<size_t>(h1);
    const size_t w2_d_cnt  = static_cast<size_t>(h2) * static_cast<size_t>(n_d);
    const size_t w3_cnt    = static_cast<size_t>(h3) * static_cast<size_t>(h2);

    const size_t w1_bytes = (hdr.w1_bits == 16)
        ? (w1_cnt * sizeof(int16_t))
        : (static_cast<size_t>(n_sp) * sizeof(float) + w1_cnt * sizeof(int8_t));

    const size_t needed = sizeof(NNUEHeader) +
                          sizeof(float) + // w_race
                          w1_bytes + static_cast<size_t>(h1) * sizeof(int16_t) +
                          static_cast<size_t>(h2) * sizeof(float) + w2_h1_cnt * sizeof(int16_t) +
                          static_cast<size_t>(h2) * sizeof(float) + w2_d_cnt * sizeof(int16_t) +
                          static_cast<size_t>(h2) * sizeof(float) +
                          static_cast<size_t>(h3) * sizeof(float) + w3_cnt * sizeof(int16_t) +
                          static_cast<size_t>(h3) * sizeof(float) +
                          static_cast<size_t>(h3) * sizeof(float) + sizeof(float);
    if (size < needed) return false;

    const uint8_t* ptr = data + sizeof(NNUEHeader);
    auto read_bytes = [&](void* dst, size_t nbytes) {
        std::memcpy(dst, ptr, nbytes);
        ptr += nbytes;
    };

    net.arch        = arch;
    net.h1          = h1;
    net.h2          = h2;
    net.h3          = h3;
    net.num_sparse  = n_sp;
    net.num_dense   = n_d;
    net.act         = hdr.act;
    net.num_buckets = 1;

    read_bytes(&net.w_race, sizeof(float));

    net.v2_w1_q.resize(w1_cnt);
    if (hdr.w1_bits == 16) {
        read_bytes(net.v2_w1_q.data(), w1_cnt * sizeof(int16_t));
    } else {
        std::vector<float> scale_w1(static_cast<size_t>(n_sp));
        std::vector<int8_t> qw1(w1_cnt);
        read_bytes(scale_w1.data(), static_cast<size_t>(n_sp) * sizeof(float));
        read_bytes(qw1.data(), w1_cnt * sizeof(int8_t));
        for (int r = 0; r < n_sp; ++r) {
            float sc = scale_w1[r] * static_cast<float>(NNUE_V2_QA);
            for (int c = 0; c < h1; ++c) {
                int v = static_cast<int>(std::lround(static_cast<float>(qw1[static_cast<size_t>(r) * h1 + c]) * sc));
                net.v2_w1_q[static_cast<size_t>(r) * h1 + c] = clamp_i16(v);
            }
        }
    }
    read_bytes(net.v2_b1_q, static_cast<size_t>(h1) * sizeof(int16_t));

    // Layer 2 (H1 int16 + Dense int16 -> float)
    read_bytes(net.v2_scale_w2_h1, static_cast<size_t>(h2) * sizeof(float));
    for (int j = 0; j < h2; ++j) {
        net.v2_scale_w2_h1[j] /= static_cast<float>(NNUE_V2_CRELU_Q);
    }
    read_bytes(net.v2_w2_h1_q, w2_h1_cnt * sizeof(int16_t));

    float scale_w2_d[NNUE_MAX_H2];
    std::vector<int16_t> qw2_d(w2_d_cnt);
    read_bytes(scale_w2_d, static_cast<size_t>(h2) * sizeof(float));
    read_bytes(qw2_d.data(), w2_d_cnt * sizeof(int16_t));
    for (int j = 0; j < h2; ++j) {
        float sc = scale_w2_d[j];
        for (int k = 0; k < n_d; ++k) {
            net.v2_w2_d[static_cast<size_t>(j) * n_d + k] =
                static_cast<float>(qw2_d[static_cast<size_t>(j) * n_d + k]) * sc;
        }
    }
    read_bytes(net.v2_b2, static_cast<size_t>(h2) * sizeof(float));

    // Layer 3 (H2=32 -> H3=16 int16)
    read_bytes(net.v2_scale_w3, static_cast<size_t>(h3) * sizeof(float));
    for (int k = 0; k < h3; ++k) {
        net.v2_scale_w3[k] /= static_cast<float>(NNUE_V2_CRELU_Q);
    }
    read_bytes(net.v2_w3_q, w3_cnt * sizeof(int16_t));
    read_bytes(net.v2_b3, static_cast<size_t>(h3) * sizeof(float));

    // Layer 4 (H3=16 -> 1 float32)
    read_bytes(net.v2_w4, static_cast<size_t>(h3) * sizeof(float));
    read_bytes(&net.v2_b4, sizeof(float));

    net.loaded = true;
    return true;
}

} // namespace

bool nnue_load_mem_into(const uint8_t* data, size_t size, NNUENetwork& net) {
    net.loaded = false;
    if (!data || size < sizeof(NNUEHeader)) return false;

    NNUEHeader hdr{};
    std::memcpy(&hdr, data, sizeof(NNUEHeader));
    if (hdr.magic != NNUE_MAGIC) return false;

    if (hdr.version == 3) {
        return load_v3_mem(data, size, hdr, net);
    }
    if (hdr.version != 2) return false;

    // Legacy V1 (version == 2)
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

    net.arch        = NNUE_ARCH_V1;
    net.h1          = static_cast<int>(h1);
    net.h2          = static_cast<int>(h2);
    net.h3          = 0;
    net.num_sparse  = NNUE_SPARSE_IN;
    net.num_dense   = NNUE_DENSE_IN;
    net.act         = hdr.act;
    net.num_buckets = static_cast<int>(nb);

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

    float scale_w2[16];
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

// ============================================================
// Legacy V1 Accumulator & Eval
// ============================================================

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

float nnue_eval_stm_net(const NNUENetwork& net, const State& st,
                        const NNUEAcc& acc_red, const NNUEAcc& acc_blue) {
    if (net.arch != NNUE_ARCH_V1) {
        return nnue_eval_direct_net(net, st);
    }

    const float* acc = (st.stm == RED) ? acc_red.v : acc_blue.v;
    if (net.h1 == 64 && net.h2 == 16 && net.act == NNUE_ACT_SCRELU && net.num_buckets == 1) {
        return eval_h64_screlu_b1(net, st, acc);
    }

    const int H1    = net.h1;
    const int H2    = net.h2;
    const int l2_in = H1 + NNUE_DENSE_IN;
    const uint8_t act = net.act;

    float x2[NNUE_MAX_H1 + NNUE_DENSE_IN];
    for (int i = 0; i < H1; ++i) {
        x2[i] = apply_act(acc[i], act);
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
    d[24] = static_cast<float>(my_cnt) / 6.0f;
    d[25] = static_cast<float>(op_cnt) / 6.0f;
    d[26] = static_cast<float>(my_cnt + op_cnt) / 12.0f;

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

// ============================================================
// V2 Prototype A Hybrid Incremental Accumulator (4 views: side x diag)
// ============================================================

void nnue_proto_a_refresh(const NNUENetwork& net, const State& st, NNUEAccV2A& acc) {
    const int H1 = net.h1;
    const int16_t* w1 = net.v2_w1_q.data();
    for (int s = 0; s < 2; ++s) {
        for (int d = 0; d < 2; ++d) {
            std::memcpy(acc.v[s][d], net.v2_b1_q, static_cast<size_t>(H1) * sizeof(int16_t));
        }
    }

    for (int p = 0; p < NUM_PIECES; ++p) {
        int sq = st.pos[p];
        if (sq < 0) continue;
        uint8_t pside = piece_side(p);
        int pidx = piece_idx(p);
        uint8_t pid = get_piece_dice_profile(st.mask[pside], pidx).profile_id;

        // Red view (stm == RED)
        int r_sq0 = sq;
        int r_sq1 = mirror_sq_diag(r_sq0);
        bool r_mine = (pside == RED);
        acc_add_row(acc.v[RED][0], w1 + static_cast<size_t>(proto_a_feat_idx(r_mine, r_sq0, pid)) * H1, H1);
        acc_add_row(acc.v[RED][1], w1 + static_cast<size_t>(proto_a_feat_idx(r_mine, r_sq1, pid)) * H1, H1);

        // Blue view (stm == BLUE)
        int b_sq0 = rotate_sq_180(sq);
        int b_sq1 = mirror_sq_diag(b_sq0);
        bool b_mine = (pside == BLUE);
        acc_add_row(acc.v[BLUE][0], w1 + static_cast<size_t>(proto_a_feat_idx(b_mine, b_sq0, pid)) * H1, H1);
        acc_add_row(acc.v[BLUE][1], w1 + static_cast<size_t>(proto_a_feat_idx(b_mine, b_sq1, pid)) * H1, H1);
    }
}

void nnue_proto_a_update(const NNUENetwork& net, const State& before_st, const State& after_st,
                         Move m, int8_t captured, NNUEAccV2A& acc) {
    const int H1 = net.h1;
    const int16_t* w1 = net.v2_w1_q.data();

    auto sub_piece = [&](uint8_t pside, int sq, uint8_t pid) {
        int r0 = sq, r1 = mirror_sq_diag(r0);
        bool rm = (pside == RED);
        acc_sub_row(acc.v[RED][0],  w1 + static_cast<size_t>(proto_a_feat_idx(rm, r0, pid)) * H1, H1);
        acc_sub_row(acc.v[RED][1],  w1 + static_cast<size_t>(proto_a_feat_idx(rm, r1, pid)) * H1, H1);
        int b0 = rotate_sq_180(sq), b1 = mirror_sq_diag(b0);
        bool bm = (pside == BLUE);
        acc_sub_row(acc.v[BLUE][0], w1 + static_cast<size_t>(proto_a_feat_idx(bm, b0, pid)) * H1, H1);
        acc_sub_row(acc.v[BLUE][1], w1 + static_cast<size_t>(proto_a_feat_idx(bm, b1, pid)) * H1, H1);
    };
    auto add_piece = [&](uint8_t pside, int sq, uint8_t pid) {
        int r0 = sq, r1 = mirror_sq_diag(r0);
        bool rm = (pside == RED);
        acc_add_row(acc.v[RED][0],  w1 + static_cast<size_t>(proto_a_feat_idx(rm, r0, pid)) * H1, H1);
        acc_add_row(acc.v[RED][1],  w1 + static_cast<size_t>(proto_a_feat_idx(rm, r1, pid)) * H1, H1);
        int b0 = rotate_sq_180(sq), b1 = mirror_sq_diag(b0);
        bool bm = (pside == BLUE);
        acc_add_row(acc.v[BLUE][0], w1 + static_cast<size_t>(proto_a_feat_idx(bm, b0, pid)) * H1, H1);
        acc_add_row(acc.v[BLUE][1], w1 + static_cast<size_t>(proto_a_feat_idx(bm, b1, pid)) * H1, H1);
    };

    uint8_t mside = piece_side(m.piece);
    int midx      = piece_idx(m.piece);

    if (captured < 0) {
        // Fast path (~75% of moves): alive masks unchanged, only 1 piece moved!
        uint8_t pid = get_piece_dice_profile(before_st.mask[mside], midx).profile_id;
        sub_piece(mside, m.from, pid);
        add_piece(mside, m.to, pid);
        return;
    }

    uint8_t cside = piece_side(captured);
    int cidx      = piece_idx(captured);

    // Update captured side: remove captured piece, update profile_id for any changed survivors
    uint8_t old_cm = before_st.mask[cside];
    uint8_t new_cm = after_st.mask[cside];
    sub_piece(cside, m.to, get_piece_dice_profile(old_cm, cidx).profile_id);
    for (int i = 0; i < PIECES_SIDE; ++i) {
        if (!((new_cm >> i) & 1u)) continue;
        int p = make_piece(cside, i);
        uint8_t old_pid = get_piece_dice_profile(old_cm, i).profile_id;
        uint8_t new_pid = get_piece_dice_profile(new_cm, i).profile_id;
        if (p == static_cast<int>(m.piece)) {
            // Self-capture: moving piece changed both square and possibly profile_id
            sub_piece(cside, m.from, old_pid);
            add_piece(cside, m.to, new_pid);
        } else if (old_pid != new_pid) {
            int sq = after_st.pos[p];
            sub_piece(cside, sq, old_pid);
            add_piece(cside, sq, new_pid);
        }
    }

    if (cside != mside) {
        // Enemy capture: moving piece's side mask did not change
        uint8_t pid = get_piece_dice_profile(before_st.mask[mside], midx).profile_id;
        sub_piece(mside, m.from, pid);
        add_piece(mside, m.to, pid);
    }
}

float nnue_proto_a_eval(const NNUENetwork& net, const State& st, const NNUEAccV2A& acc) {
    float dense[NUM_DENSE_V2_PROTOA];
    float logit_race = 0.0f;
    uint8_t cdiag = 0;
    extract_dense_proto_a(st, dense, logit_race, cdiag);
#ifdef __AVX2__
    return v2_head_from_acc_avx2(net, acc.v[st.stm][cdiag], dense, logit_race);
#else
    return v2_head_from_acc_scalar(net, acc.v[st.stm][cdiag], dense, logit_race);
#endif
}

// ============================================================
// V2 Direct Leaf Evaluation (Scalar & AVX2)
// ============================================================

float nnue_eval_v2_scalar(const NNUENetwork& net, const State& st) {
    const int H1 = net.h1;
    const int16_t* w1 = net.v2_w1_q.data();
    alignas(32) int16_t acc[NNUE_MAX_H1];
    std::memcpy(acc, net.v2_b1_q, static_cast<size_t>(H1) * sizeof(int16_t));

    if (net.arch == NNUE_ARCH_V2_PROTO_B) {
        FeaturesV2 f;
        extract_features_v2(st, f);
        if (H1 == 64) {
#if defined(__SSE2__)
            __m128i a0 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 0));
            __m128i a1 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 8));
            __m128i a2 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 16));
            __m128i a3 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 24));
            __m128i a4 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 32));
            __m128i a5 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 40));
            __m128i a6 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 48));
            __m128i a7 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 56));
            for (int k = 0; k < f.num_sparse; ++k) {
                const int16_t* row = w1 + static_cast<size_t>(f.sparse_idx[k]) * 64;
                a0 = _mm_add_epi16(a0, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 0)));
                a1 = _mm_add_epi16(a1, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 8)));
                a2 = _mm_add_epi16(a2, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 16)));
                a3 = _mm_add_epi16(a3, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 24)));
                a4 = _mm_add_epi16(a4, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 32)));
                a5 = _mm_add_epi16(a5, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 40)));
                a6 = _mm_add_epi16(a6, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 48)));
                a7 = _mm_add_epi16(a7, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 56)));
            }
            _mm_store_si128(reinterpret_cast<__m128i*>(acc + 0),  a0);
            _mm_store_si128(reinterpret_cast<__m128i*>(acc + 8),  a1);
            _mm_store_si128(reinterpret_cast<__m128i*>(acc + 16), a2);
            _mm_store_si128(reinterpret_cast<__m128i*>(acc + 24), a3);
            _mm_store_si128(reinterpret_cast<__m128i*>(acc + 32), a4);
            _mm_store_si128(reinterpret_cast<__m128i*>(acc + 40), a5);
            _mm_store_si128(reinterpret_cast<__m128i*>(acc + 48), a6);
            _mm_store_si128(reinterpret_cast<__m128i*>(acc + 56), a7);
            return v2_head_h64_d24_sse2(net, acc, f.dense, f.logit_race);
#else
            for (int k = 0; k < f.num_sparse; ++k) {
                const int16_t* row = w1 + static_cast<size_t>(f.sparse_idx[k]) * 64;
                for (int i = 0; i < 64; ++i) {
                    acc[i] = static_cast<int16_t>(acc[i] + row[i]);
                }
            }
            return v2_head_h64_d24_scalar(net, acc, f.dense, f.logit_race);
#endif
        }
        for (int k = 0; k < f.num_sparse; ++k) {
            const int16_t* row = w1 + static_cast<size_t>(f.sparse_idx[k]) * H1;
            for (int i = 0; i < H1; ++i) {
                acc[i] = static_cast<int16_t>(acc[i] + row[i]);
            }
        }
        return v2_head_from_acc_scalar(net, acc, f.dense, f.logit_race);
    }

    // Proto A direct leaf eval
    int8_t cpos[NUM_PIECES];
    uint8_t mr = 0, mb = 0;
    canonicalize_pos_8way(st, cpos, mr, mb);
    for (int p = 0; p < PIECES_SIDE; ++p) {
        if ((mr >> p) & 1u) {
            uint8_t pid = get_piece_dice_profile(mr, p).profile_id;
            const int16_t* row = w1 + static_cast<size_t>(cpos[p] * 16 + pid) * H1;
            for (int i = 0; i < H1; ++i) acc[i] = static_cast<int16_t>(acc[i] + row[i]);
        }
    }
    for (int p = 0; p < PIECES_SIDE; ++p) {
        if ((mb >> p) & 1u) {
            uint8_t pid = get_piece_dice_profile(mb, p).profile_id;
            const int16_t* row = w1 + static_cast<size_t>(400 + cpos[6 + p] * 16 + pid) * H1;
            for (int i = 0; i < H1; ++i) acc[i] = static_cast<int16_t>(acc[i] + row[i]);
        }
    }
    float dense[NUM_DENSE_V2_PROTOA];
    float logit_race = 0.0f;
    uint8_t cdiag = 0;
    extract_dense_proto_a(st, dense, logit_race, cdiag);
    return v2_head_from_acc_scalar(net, acc, dense, logit_race);
}

#ifdef EWN_HAS_AVX2_KERNEL
EWN_AVX2_TARGET static float nnue_eval_v2_proto_b_from_features_avx2(
    const NNUENetwork& net, const FeaturesV2& f) {
    const int H1 = net.h1;
    const int16_t* w1 = net.v2_w1_q.data();
    alignas(32) int16_t acc[NNUE_MAX_H1];
    std::memcpy(acc, net.v2_b1_q, static_cast<size_t>(H1) * sizeof(int16_t));

    if (H1 == 64) {
        __m256i a0 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 0));
        __m256i a1 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 16));
        __m256i a2 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 32));
        __m256i a3 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 48));
        for (int k = 0; k < f.num_sparse; ++k) {
            const int16_t* row = w1 + static_cast<size_t>(f.sparse_idx[k]) * 64;
            a0 = _mm256_add_epi16(a0, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 0)));
            a1 = _mm256_add_epi16(a1, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 16)));
            a2 = _mm256_add_epi16(a2, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 32)));
            a3 = _mm256_add_epi16(a3, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 48)));
        }
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 0),  a0);
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 16), a1);
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 32), a2);
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 48), a3);
    } else {
        __m256i a0 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 0));
        __m256i a1 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 16));
        __m256i a2 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 32));
        __m256i a3 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 48));
        __m256i a4 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 64));
        __m256i a5 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 80));
        __m256i a6 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 96));
        __m256i a7 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 112));
        for (int k = 0; k < f.num_sparse; ++k) {
            const int16_t* row = w1 + static_cast<size_t>(f.sparse_idx[k]) * 128;
            a0 = _mm256_add_epi16(a0, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 0)));
            a1 = _mm256_add_epi16(a1, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 16)));
            a2 = _mm256_add_epi16(a2, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 32)));
            a3 = _mm256_add_epi16(a3, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 48)));
            a4 = _mm256_add_epi16(a4, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 64)));
            a5 = _mm256_add_epi16(a5, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 80)));
            a6 = _mm256_add_epi16(a6, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 96)));
            a7 = _mm256_add_epi16(a7, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 112)));
        }
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 0),   a0);
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 16),  a1);
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 32),  a2);
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 48),  a3);
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 64),  a4);
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 80),  a5);
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 96),  a6);
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 112), a7);
    }
    return v2_head_from_acc_avx2(net, acc, f.dense, f.logit_race);
}

EWN_AVX2_TARGET static float nnue_eval_v2_proto_a_avx2(const NNUENetwork& net, const State& st) {
    const int H1 = net.h1;
    const int16_t* w1 = net.v2_w1_q.data();
    alignas(32) int16_t acc[NNUE_MAX_H1];
    std::memcpy(acc, net.v2_b1_q, static_cast<size_t>(H1) * sizeof(int16_t));
    int8_t cpos[NUM_PIECES];
    uint8_t mr = 0, mb = 0;
    canonicalize_pos_8way(st, cpos, mr, mb);
    for (int p = 0; p < PIECES_SIDE; ++p) {
        if ((mr >> p) & 1u) {
            uint8_t pid = get_piece_dice_profile(mr, p).profile_id;
            const int16_t* row = w1 + static_cast<size_t>(cpos[p] * 16 + pid) * H1;
            for (int i = 0; i < H1; i += 16) {
                __m256i a = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + i));
                __m256i b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + i));
                _mm256_store_si256(reinterpret_cast<__m256i*>(acc + i), _mm256_add_epi16(a, b));
            }
        }
    }
    for (int p = 0; p < PIECES_SIDE; ++p) {
        if ((mb >> p) & 1u) {
            uint8_t pid = get_piece_dice_profile(mb, p).profile_id;
            const int16_t* row = w1 + static_cast<size_t>(400 + cpos[6 + p] * 16 + pid) * H1;
            for (int i = 0; i < H1; i += 16) {
                __m256i a = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + i));
                __m256i b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + i));
                _mm256_store_si256(reinterpret_cast<__m256i*>(acc + i), _mm256_add_epi16(a, b));
            }
        }
    }
    float dense[NUM_DENSE_V2_PROTOA];
    float logit_race = 0.0f;
    uint8_t cdiag = 0;
    extract_dense_proto_a(st, dense, logit_race, cdiag);
    return v2_head_from_acc_avx2(net, acc, dense, logit_race);
}
#endif

float nnue_eval_v2_avx2(const NNUENetwork& net, const State& st) {
#ifdef EWN_HAS_AVX2_KERNEL
#ifdef EWN_RUNTIME_AVX2
    if (!cpu_supports_avx2()) {
        return nnue_eval_v2_scalar(net, st);
    }
#endif
    if (net.arch == NNUE_ARCH_V2_PROTO_B) {
        FeaturesV2 f;
        extract_features_v2(st, f);
        return nnue_eval_v2_proto_b_from_features_avx2(net, f);
    }
    return nnue_eval_v2_proto_a_avx2(net, st);
#else
    return nnue_eval_v2_scalar(net, st);
#endif
}

bool nnue_has_avx2_kernel() {
#if defined(__AVX2__)
    return true;
#elif defined(EWN_RUNTIME_AVX2)
    return cpu_supports_avx2();
#else
    return false;
#endif
}

float nnue_eval_v2_proto_b_from_canon(const NNUENetwork& net,
                                      const int8_t cpos[NUM_PIECES],
                                      uint8_t mr, uint8_t mb, uint8_t canon_diag) {
    FeaturesV2 f;
    extract_features_v2_from_canon(cpos, mr, mb, canon_diag, f);

#ifdef EWN_HAS_AVX2_KERNEL
#ifdef EWN_RUNTIME_AVX2
    if (cpu_supports_avx2()) {
        return nnue_eval_v2_proto_b_from_features_avx2(net, f);
    }
#else
    return nnue_eval_v2_proto_b_from_features_avx2(net, f);
#endif
#endif

    const int H1 = net.h1;
    const int16_t* w1 = net.v2_w1_q.data();
    alignas(32) int16_t acc[NNUE_MAX_H1];
    std::memcpy(acc, net.v2_b1_q, static_cast<size_t>(H1) * sizeof(int16_t));
    if (H1 == 64) {
#if defined(__SSE2__)
        __m128i a0 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 0));
        __m128i a1 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 8));
        __m128i a2 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 16));
        __m128i a3 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 24));
        __m128i a4 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 32));
        __m128i a5 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 40));
        __m128i a6 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 48));
        __m128i a7 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 56));
        for (int k = 0; k < f.num_sparse; ++k) {
            const int16_t* row = w1 + static_cast<size_t>(f.sparse_idx[k]) * 64;
            a0 = _mm_add_epi16(a0, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 0)));
            a1 = _mm_add_epi16(a1, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 8)));
            a2 = _mm_add_epi16(a2, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 16)));
            a3 = _mm_add_epi16(a3, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 24)));
            a4 = _mm_add_epi16(a4, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 32)));
            a5 = _mm_add_epi16(a5, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 40)));
            a6 = _mm_add_epi16(a6, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 48)));
            a7 = _mm_add_epi16(a7, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 56)));
        }
        _mm_store_si128(reinterpret_cast<__m128i*>(acc + 0),  a0);
        _mm_store_si128(reinterpret_cast<__m128i*>(acc + 8),  a1);
        _mm_store_si128(reinterpret_cast<__m128i*>(acc + 16), a2);
        _mm_store_si128(reinterpret_cast<__m128i*>(acc + 24), a3);
        _mm_store_si128(reinterpret_cast<__m128i*>(acc + 32), a4);
        _mm_store_si128(reinterpret_cast<__m128i*>(acc + 40), a5);
        _mm_store_si128(reinterpret_cast<__m128i*>(acc + 48), a6);
        _mm_store_si128(reinterpret_cast<__m128i*>(acc + 56), a7);
        return v2_head_h64_d24_sse2(net, acc, f.dense, f.logit_race);
#else
        for (int k = 0; k < f.num_sparse; ++k) {
            const int16_t* row = w1 + static_cast<size_t>(f.sparse_idx[k]) * 64;
            for (int i = 0; i < 64; ++i) {
                acc[i] = static_cast<int16_t>(acc[i] + row[i]);
            }
        }
        return v2_head_h64_d24_scalar(net, acc, f.dense, f.logit_race);
#endif
    }
    for (int k = 0; k < f.num_sparse; ++k) {
        const int16_t* row = w1 + static_cast<size_t>(f.sparse_idx[k]) * H1;
        for (int i = 0; i < H1; ++i) {
            acc[i] = static_cast<int16_t>(acc[i] + row[i]);
        }
    }
    return v2_head_from_acc_scalar(net, acc, f.dense, f.logit_race);
}

float nnue_eval_direct_net(const NNUENetwork& net, const State& st) {
    if (net.arch != NNUE_ARCH_V1) {
#ifdef EWN_HAS_AVX2_KERNEL
        return nnue_eval_v2_avx2(net, st);
#else
        return nnue_eval_v2_scalar(net, st);
#endif
    }

    // Legacy V1 direct leaf evaluation
    const int H1 = net.h1;
    NNUEAcc acc{};
    std::memcpy(acc.v, net.b1, static_cast<size_t>(H1) * sizeof(float));

    const bool is_red = (st.stm == RED);
    for (int p = 0; p < NUM_PIECES; ++p) {
        int sq = st.pos[p];
        if (sq < 0) continue;
        int fidx = is_red ? feat_idx_red(p, sq) : feat_idx_blue(p, sq);
        const float* w = net.w1 + static_cast<size_t>(fidx) * H1;
        if (H1 == 64) {
            for (int i = 0; i < 64; ++i) acc.v[i] += w[i];
        } else {
            for (int i = 0; i < H1; ++i) acc.v[i] += w[i];
        }
    }

    if (net.h1 == 64 && net.h2 == 16 && net.act == NNUE_ACT_SCRELU && net.num_buckets == 1) {
        return eval_h64_screlu_b1(net, st, acc.v);
    }
    return nnue_eval_stm_net(net, st, acc, acc);
}

uint32_t nnue_network_id(const NNUENetwork& net) {
    if (!net.loaded) return 0u;
    uint32_t h = 2166136261u;
    auto mix_u32 = [&](uint32_t v) {
        h ^= v;
        h *= 16777619u;
    };
    mix_u32(static_cast<uint32_t>(net.arch));
    mix_u32(static_cast<uint32_t>(net.h1));
    mix_u32(static_cast<uint32_t>(net.h2));
    mix_u32(static_cast<uint32_t>(net.h3));
    mix_u32(static_cast<uint32_t>(net.act));
    mix_u32(static_cast<uint32_t>(net.num_buckets));
    if (net.arch == NNUE_ARCH_V1) {
        for (int i = 0; i < 16; ++i) {
            uint32_t bits = 0;
            std::memcpy(&bits, &net.w1[i * 19], sizeof(bits));
            mix_u32(bits);
            std::memcpy(&bits, &net.w3[i % net.h2], sizeof(bits));
            mix_u32(bits);
        }
    } else {
        uint32_t bits = 0;
        std::memcpy(&bits, &net.w_race, sizeof(bits));
        mix_u32(bits);
        std::memcpy(&bits, &net.v2_b4, sizeof(bits));
        mix_u32(bits);
        const size_t n = net.v2_w1_q.size();
        for (size_t i = 0; i < 32 && n > 0; ++i) {
            mix_u32(static_cast<uint32_t>(static_cast<uint16_t>(net.v2_w1_q[(i * 997) % n])));
        }
        for (int i = 0; i < net.h3; ++i) {
            std::memcpy(&bits, &net.v2_w4[i], sizeof(bits));
            mix_u32(bits);
        }
    }
    return (h < 16u) ? (h + 16u) : h;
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
// Legacy Optional 2v1/1v2 Runtime Table Loader (kept for backwards compatibility)
// ============================================================
struct Tb2v1Runtime {
    bool                  loaded     = false;
    uint32_t              format     = 0; // 0=f32, 1=u16
    uint32_t              diag_count = 0;
    std::vector<int>      full_to_diag;
    std::vector<float>    f32_2v1;
    std::vector<float>    f32_1v2;
    std::vector<uint16_t> u16_2v1;
    std::vector<uint16_t> u16_1v2;

    void init_diag_map() {
        if (!full_to_diag.empty()) return;
        build_spatial_3_diag_map(full_to_diag);
    }
};

Tb2v1Runtime g_tb21;

// ============================================================
// 2-way Interval-Intersection Chance Transposition Table (Design2.md Section 4.1)
// - 24 bytes/entry, 2 slots/bucket (48 B/bucket)
// - 2^20 buckets = 2,097,152 entries = 48 MiB (within 32-64 MB budget)
// - Conservative [lo_q, hi_q] in [0, 10^9]: lo=floor, hi=ceil (zero false cutoffs)
// - Same-key same-depth overwrite intersects intervals: [max(lo), min(hi)]
// - Slot 0: depth/age preferred; Slot 1: always replace
// - Keyed ONLY by Chance Afterstate hash (8-way canonical or raw), NEVER Decision nodes
// ============================================================
constexpr double   TT_SCALE       = 1000000000.0;
constexpr double   TT_INV_SCALE   = 1.0 / TT_SCALE;
constexpr uint32_t TT_MAX_Q       = 1000000000u;

constexpr uint8_t TT_FLAG_MPC   = 1u << 0; // Entry produced with MPC pruning (ignored by exact search)
constexpr uint8_t TT_FLAG_EXACT = 1u << 1; // exact_v holds exact float value

SearchTables g_tables(20, 20); // Default global tables: 48 MiB TT + 16 MiB evalCache

#ifndef _BOTZONE_ONLINE
thread_local MpcSampleHook g_mpc_sample_hook = nullptr;
thread_local void*         g_mpc_sample_user = nullptr;
#endif

inline uint64_t mix_salt64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

inline uint64_t hash_canon_pos12(const int8_t cpos[NUM_PIECES]) {
    uint64_t lo = 0;
    uint32_t hi = 0;
    std::memcpy(&lo, cpos, 8);
    std::memcpy(&hi, cpos + 8, 4);
    uint64_t h = mix_salt64(lo ^ (static_cast<uint64_t>(hi) * 0x9E3779B97F4A7C15ULL));
    return (h == 0ULL) ? 1ULL : h;
}

inline uint32_t quantize_lo(double v) {
    if (v <= 0.0) return 0u;
    if (v >= 1.0) return TT_MAX_Q;
    uint32_t q = static_cast<uint32_t>(std::floor(v * TT_SCALE));
    if (q > TT_MAX_Q) q = TT_MAX_Q;
    while (q > 0u && static_cast<double>(q) * TT_INV_SCALE > v) --q;
    return q;
}

inline uint32_t quantize_hi(double v) {
    if (v <= 0.0) return 0u;
    if (v >= 1.0) return TT_MAX_Q;
    uint32_t q = static_cast<uint32_t>(std::ceil(v * TT_SCALE));
    if (q > TT_MAX_Q) q = TT_MAX_Q;
    while (q < TT_MAX_Q && static_cast<double>(q) * TT_INV_SCALE < v) ++q;
    return q;
}

inline void tt_store_interval(SearchTables& tbl, uint64_t key, int depth, uint32_t lo_q, uint32_t hi_q,
                              bool is_exact, float exact_v, bool is_mpc) {
    TTBucket& b = tbl.tt[key & tbl.tt_mask()];
    const uint8_t mpc_bit = is_mpc ? TT_FLAG_MPC : 0u;
    const uint8_t new_flags = static_cast<uint8_t>(mpc_bit | (is_exact ? TT_FLAG_EXACT : 0u));

    // 1. Check both slots for same key
    for (int s = 0; s < 2; ++s) {
        TTEntry& e = b.slot[s];
        if (e.depth >= 0 && e.key == key) {
            if (e.depth == depth && (e.flags & TT_FLAG_MPC) == mpc_bit) {
                // Same key & same depth & same exact/mpc class -> interval intersection!
                uint32_t merged_lo = std::max(e.lo_q, lo_q);
                uint32_t merged_hi = std::min(e.hi_q, hi_q);
                if (merged_lo <= merged_hi) {
                    e.lo_q = merged_lo;
                    e.hi_q = merged_hi;
                    if (is_exact) {
                        e.exact_v = exact_v;
                        e.flags  |= TT_FLAG_EXACT;
                    }
                    e.age = tbl.tt_age;
                } else {
                    // Safety guard (cannot happen for bit-exact 8-way invariant evaluators)
                    e.lo_q    = lo_q;
                    e.hi_q    = hi_q;
                    e.exact_v = exact_v;
                    e.flags   = new_flags;
                    e.age     = tbl.tt_age;
                }
                return;
            }
            // Overwrite if deeper, stale age, or exact upgrading MPC entry
            bool exact_upgrades_mpc = (!is_mpc && (e.flags & TT_FLAG_MPC));
            if (depth > e.depth || e.age != tbl.tt_age || exact_upgrades_mpc) {
                e.key     = key;
                e.lo_q    = lo_q;
                e.hi_q    = hi_q;
                e.exact_v = exact_v;
                e.depth   = static_cast<int8_t>(depth);
                e.flags   = new_flags;
                e.age     = tbl.tt_age;
            }
            return;
        }
    }

    // 2. Miss: Slot 0 is depth/age-preferred; Slot 1 is always-replace
    TTEntry& s0 = b.slot[0];
    TTEntry& s1 = b.slot[1];
    if (s0.depth < 0 || s0.age != tbl.tt_age || depth >= s0.depth) {
        if (s0.depth >= 0) {
            s1 = s0; // demote displaced Slot 0 into always-replace Slot 1
        }
        s0.key     = key;
        s0.lo_q    = lo_q;
        s0.hi_q    = hi_q;
        s0.exact_v = exact_v;
        s0.depth   = static_cast<int8_t>(depth);
        s0.flags   = new_flags;
        s0.age     = tbl.tt_age;
    } else {
        s1.key     = key;
        s1.lo_q    = lo_q;
        s1.hi_q    = hi_q;
        s1.exact_v = exact_v;
        s1.depth   = static_cast<int8_t>(depth);
        s1.flags   = new_flags;
        s1.age     = tbl.tt_age;
    }
}

inline void tt_store_exact(SearchTables& tbl, uint64_t key, int depth, double val, bool is_mpc) {
    float fv = static_cast<float>(val);
    tt_store_interval(tbl, key, depth, quantize_lo(val), quantize_hi(val), true, fv, is_mpc);
}

inline void tt_store_lower(SearchTables& tbl, uint64_t key, int depth, double lb, bool is_mpc) {
    tt_store_interval(tbl, key, depth, quantize_lo(lb), TT_MAX_Q, false, 0.0f, is_mpc);
}

inline void tt_store_upper(SearchTables& tbl, uint64_t key, int depth, double ub, bool is_mpc) {
    tt_store_interval(tbl, key, depth, 0u, quantize_hi(ub), false, 0.0f, is_mpc);
}

// Probe TT for move ordering hint (any depth >= 0, returns midpoint in [0,1])
inline bool tt_probe_hint(const SearchTables& tbl, uint64_t key, bool allow_mpc, double& out_hint) {
    const TTBucket& b = tbl.tt[key & tbl.tt_mask()];
    int best_depth = -1;
    double best_v  = 0.5;
    for (int s = 0; s < 2; ++s) {
        const TTEntry& e = b.slot[s];
        if (e.depth < 0 || e.key != key) continue;
        if (!allow_mpc && (e.flags & TT_FLAG_MPC)) continue;
        if (e.depth > best_depth) {
            best_depth = e.depth;
            if (e.flags & TT_FLAG_EXACT) {
                best_v = static_cast<double>(e.exact_v);
            } else {
                best_v = 0.5 * (static_cast<double>(e.lo_q) + static_cast<double>(e.hi_q)) * TT_INV_SCALE;
            }
        }
    }
    if (best_depth >= 0) {
        out_hint = best_v;
        return true;
    }
    return false;
}

// ============================================================
// Move Ordering (Tiered: immediate win > TT hint > 1-ply Race-CDF > static tactical)
// ============================================================
inline int cheb_dist(int sq, uint8_t side) {
    int r = sq_row(sq);
    int c = sq_col(sq);
    return (side == RED) ? std::max(4 - r, 4 - c) : std::max(r, c);
}

inline int score_move_static(const State& st, Move m) {
    const uint8_t me  = st.stm;
    const uint8_t opp = static_cast<uint8_t>(me ^ 1u);
    const int goal_sq = (me == RED) ? RED_GOAL_SQ : BLUE_GOAL_SQ;

    if (m.to == goal_sq) return 1000000;

    int8_t cap = st.board[m.to];
    if (cap >= 0) {
        if (piece_side(cap) == opp) {
            if (popcount6(st.mask[opp]) == 1) return 1000000;
            int opp_d = cheb_dist(m.to, opp);
            return 20000 + (5 - opp_d) * 3000;
        }
        int my_d  = cheb_dist(m.from, me);
        int cap_d = cheb_dist(m.to, me);
        return (cap_d >= my_d) ? 2000 : 1000;
    }

    int diff = std::abs(static_cast<int>(m.to) - static_cast<int>(m.from));
    int my_new_d = cheb_dist(m.to, me);
    int base = (diff == 6) ? 10000 : 5000;
    return base + (5 - my_new_d) * 400;
}

inline void sort_moves_by_scores(Move moves[6], int scores[6], int count) {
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

inline void sort_moves_static(const State& st, Move moves[6], int count) {
    int scores[6];
    for (int i = 0; i < count; ++i) {
        scores[i] = score_move_static(st, moves[i]);
    }
    sort_moves_by_scores(moves, scores, count);
}

// ============================================================
// Search Context & Core Expectiminimax / Per-Piece / Star1 / Star2 Engine
// ============================================================
constexpr int MAX_SEARCH_PLY = 32;
constexpr double WIN_EPS     = 1e-12; // Conservative double epsilon (zero false bounds)

// ============================================================
// Phase 4D Logit-Space Heavy-Tail Calibrated Multi-ProbCut Tables
// Calibrated on 161,000 exact-labeled real 1.0s internal Chance nodes
// (strict_exact_depth_tt=true, Huber line + empirical tail quantiles, 0 exact-endpoint violations).
// Indexed by [depth - 3 (0..5)][k_bucket (0: k=6..7, 1: k=8..9, 2: k=10..12)].
// Permanently disabled for k <= 5 and offline exact search.
// ============================================================
struct MpcCalibEntry {
    int8_t d_shallow;
    float  a;
    float  b;
    float  m_lo; // Lower residual tail margin (Beta ProbCut)
    float  m_hi; // Upper residual tail margin (Alpha ProbCut)
};

// Preset 0: FAST_P005 (safe p=0.005 empirical tail + z>=2.58 MAD floor, fast shallow probes)
constexpr MpcCalibEntry MPC_TABLE_FAST_P005[6][3] = {
    { {1, 1.01157f, -0.00035f, 0.5694f, 0.6408f}, {1, 1.02374f,  0.00692f, 0.2471f, 0.2680f}, {1, 1.03256f, -0.00005f, 0.1630f, 0.1644f} }, // depth=3
    { {1, 1.01292f, -0.00593f, 0.5466f, 0.7748f}, {1, 1.02483f,  0.02122f, 0.2953f, 0.3369f}, {1, 1.04632f,  0.01790f, 0.2081f, 0.2093f} }, // depth=4
    { {3, 1.00261f, -0.00187f, 0.1098f, 0.1374f}, {1, 1.02436f,  0.01158f, 0.2963f, 0.3217f}, {1, 1.05756f,  0.00072f, 0.2174f, 0.2305f} }, // depth=5
    { {3, 1.00245f, -0.00260f, 0.1174f, 0.1271f}, {2, 1.01929f, -0.00225f, 0.1988f, 0.2161f}, {2, 1.04761f,  0.00442f, 0.1611f, 0.1766f} }, // depth=6
    { {3, 1.00168f, -0.00142f, 0.0994f, 0.1304f}, {2, 1.02206f, -0.00648f, 0.2012f, 0.2204f}, {2, 1.05492f, -0.00866f, 0.1603f, 0.2018f} }, // depth=7
    { {4, 1.00146f, -0.00009f, 0.0616f, 0.0777f}, {3, 1.00869f,  0.01364f, 0.1307f, 0.1627f}, {3, 1.00869f,  0.01364f, 0.1307f, 0.1627f} }, // depth=8
};

// Preset 1: BAL_P005 (safe p=0.005, deeper same-parity shallow probes for tighter margins)
constexpr MpcCalibEntry MPC_TABLE_BAL_P005[6][3] = {
    { {1, 1.01157f, -0.00035f, 0.5694f, 0.6408f}, {1, 1.02374f,  0.00692f, 0.2471f, 0.2680f}, {1, 1.03256f, -0.00005f, 0.1630f, 0.1644f} }, // depth=3
    { {2, 1.00630f,  0.00035f, 0.2350f, 1.1537f}, {2, 1.01577f,  0.00011f, 0.1631f, 0.1784f}, {2, 1.02906f,  0.00310f, 0.1134f, 0.1197f} }, // depth=4
    { {3, 1.00261f, -0.00187f, 0.1098f, 0.1374f}, {2, 1.01545f, -0.00645f, 0.1745f, 0.2164f}, {2, 1.03794f, -0.01398f, 0.1435f, 0.1719f} }, // depth=5
    { {3, 1.00245f, -0.00260f, 0.1174f, 0.1271f}, {2, 1.01929f, -0.00225f, 0.1988f, 0.2161f}, {2, 1.04761f,  0.00442f, 0.1611f, 0.1766f} }, // depth=6
    { {3, 1.00168f, -0.00142f, 0.0994f, 0.1304f}, {3, 1.01254f,  0.00770f, 0.1427f, 0.1583f}, {3, 1.04201f,  0.00567f, 0.1320f, 0.1297f} }, // depth=7
    { {4, 1.00146f, -0.00009f, 0.0616f, 0.0777f}, {4, 1.00704f, -0.00036f, 0.0828f, 0.1095f}, {4, 1.00704f, -0.00036f, 0.0828f, 0.1095f} }, // depth=8
};

// Preset 2: FAST_P002 (strict p=0.002 empirical tail + z>=2.88 MAD floor, near-zero false cutoffs)
constexpr MpcCalibEntry MPC_TABLE_FAST_P002[6][3] = {
    { {1, 1.01157f, -0.00035f, 1.9176f, 1.3988f}, {1, 1.02374f,  0.00692f, 0.2926f, 0.3118f}, {1, 1.03256f, -0.00005f, 0.1963f, 0.2044f} }, // depth=3
    { {2, 1.00630f,  0.00035f, 0.3267f, 1.9352f}, {1, 1.02483f,  0.02122f, 0.3607f, 0.4171f}, {1, 1.04632f,  0.01790f, 0.2617f, 0.2499f} }, // depth=4
    { {3, 1.00261f, -0.00187f, 0.1539f, 0.1991f}, {1, 1.02436f,  0.01158f, 0.3657f, 0.3814f}, {1, 1.05756f,  0.00072f, 0.2543f, 0.2912f} }, // depth=5
    { {3, 1.00245f, -0.00260f, 0.1683f, 0.2485f}, {2, 1.01929f, -0.00225f, 0.2366f, 0.2632f}, {2, 1.04761f,  0.00442f, 0.1856f, 0.2128f} }, // depth=6
    { {3, 1.00168f, -0.00142f, 0.1351f, 0.1694f}, {2, 1.02206f, -0.00648f, 0.2569f, 0.2756f}, {2, 1.05492f, -0.00866f, 0.1860f, 0.2438f} }, // depth=7
    { {4, 1.00146f, -0.00009f, 0.0888f, 0.1219f}, {3, 1.00869f,  0.01364f, 0.1527f, 0.1959f}, {3, 1.00869f,  0.01364f, 0.1527f, 0.1959f} }, // depth=8
};

inline const MpcCalibEntry& get_mpc_calib(int preset, int depth, int k_bucket) {
    const int d_idx = depth - 3;
    if (preset == 1) return MPC_TABLE_BAL_P005[d_idx][k_bucket];
    if (preset == 2) return MPC_TABLE_FAST_P002[d_idx][k_bucket];
    return MPC_TABLE_FAST_P005[d_idx][k_bucket];
}

inline double mpc_logit(double v) {
    return std::log(v / (1.0 - v));
}

inline double mpc_sigmoid(double z) {
    if (z >= 20.0) return 1.0;
    if (z <= -20.0) return 0.0;
    return 1.0 / (1.0 + std::exp(-z));
}

struct GroupProbe {
    Move   moves[6];
    int    cnt       = 0;
    bool   has_moves = false;
    bool   probed    = false;
    bool   is_exact  = false;
    bool   is_lower  = false;
    bool   is_upper  = false;
    bool   is_mpc    = false;
    double val       = 0.0;
};

struct SearchCtx {
    bool   use_pruning           = true;
    bool   use_star2             = true;
    bool   use_per_piece         = true;
    bool   use_tt                = true;
    bool   use_canon8_tt         = true;
    bool   use_canon8_eval_cache = true;
    bool   use_eval_cache        = true;
    bool   use_tb_1v1            = true;
    bool   use_tb_2v1            = true;
    bool   use_tb_k4             = true;
    bool   use_race_eval         = false;
    bool   use_mpc               = false; // Always false in Phase 1-3 / offline exact search
    int    mpc_preset            = 0;
    double mpc_margin_scale      = 1.0;
    bool   in_mpc_probe          = false; // Disables nested MPC & MPC TT reads during shallow ProbCut probes
    bool   strict_exact_depth_tt = false; // If true, TT cutoff requires e.depth == depth
    bool   use_internal_pvs      = false;
    bool   use_eval_cache_order  = false;
    bool   use_history_order     = false;

    const NNUENetwork* nnue    = nullptr;
    SearchTables*      tables  = &g_tables;
    uint32_t           eval_id = 1u;
    uint64_t           tt_salt = 0ULL;

    bool has_deadline = false;
    std::chrono::steady_clock::time_point deadline;
    bool     aborted          = false;
    uint64_t nodes            = 0;
    uint64_t next_check_nodes = 1024;

    // Diagnostic counters (zero allocation, minimal overhead)
    uint64_t leaf_evals      = 0;
    uint64_t tt_hits         = 0;
    uint64_t eval_cache_hits = 0;
    uint64_t tb_hits         = 0;
    uint64_t star2_cutoffs   = 0;
    uint64_t mpc_probes      = 0;
    uint64_t mpc_cutoffs     = 0;

    // Lightweight per-piece history heuristic (1.2 KB, L1 resident)
    int32_t  history[NUM_PIECES][NUM_SQUARES]{};

    inline void configure_eval_id() {
        if (use_race_eval) {
            eval_id = 2u;
        } else if (nnue != nullptr) {
            eval_id = nnue_network_id(*nnue);
        } else {
            eval_id = 1u;
        }
        uint64_t tb_bits = (use_tb_1v1 ? 1ULL : 0ULL) |
                           (use_tb_2v1 ? 2ULL : 0ULL) |
                           (use_tb_k4  ? 4ULL : 0ULL);
        tt_salt = mix_salt64((static_cast<uint64_t>(eval_id) << 8) | tb_bits);
    }

    inline uint64_t tt_key(const State& st) const {
        uint64_t base = use_canon8_tt ? compute_canon8_hash(st) : st.hash;
        return base ^ tt_salt;
    }

    inline bool eval_cache_probe_hint(const State& st, double& out_hint) const {
        if (!use_eval_cache) return false;
        uint64_t key = 0ULL;
        if (!use_canon8_eval_cache) {
            key = st.hash;
        } else if (nnue != nullptr && !use_race_eval && nnue->arch == NNUE_ARCH_V2_PROTO_B) {
            int8_t cpos[NUM_PIECES];
            uint8_t mr = 0, mb = 0;
            canonicalize_pos_8way_with_diag(st, cpos, mr, mb);
            key = hash_canon_pos12(cpos);
        } else {
            key = compute_canon8_hash(st);
        }
        const EvalCacheEntry& e = tables->eval_cache[key & tables->eval_mask()];
        if (e.key == key && e.eval_id == eval_id) {
            out_hint = static_cast<double>(e.val);
            return true;
        }
        return false;
    }

    inline double eval_leaf_uncached(const State& st) {
        ++leaf_evals;
        if (use_race_eval) {
            return static_cast<double>(eval_race_stm(st));
        }
        if (nnue != nullptr) {
            if (nnue->arch == NNUE_ARCH_V1 && (use_canon8_tt || use_canon8_eval_cache)) {
                // Legacy V1 NNUE is not 8-way invariant natively; canonicalize first
                State cst;
                canonicalize_pos_8way(st, cst.pos, cst.mask[RED], cst.mask[BLUE]);
                cst.stm = RED;
                return static_cast<double>(nnue_eval_direct_net(*nnue, cst));
            }
            // V2 NNUE natively performs 8-way canonicalization inside extract_features_v2
            return static_cast<double>(nnue_eval_direct_net(*nnue, st));
        }
        return static_cast<double>(eval_heuristic_stm(st));
    }

    inline double eval_leaf(const State& st) {
        if (!use_eval_cache) {
            return eval_leaf_uncached(st);
        }
        if (!use_canon8_eval_cache) {
            // O(1) incremental Zobrist evalCache: zero hashing cost on hit, single canon8 on miss
            const uint64_t key = st.hash;
            EvalCacheEntry& e = tables->eval_cache[key & tables->eval_mask()];
            if (e.key == key && e.eval_id == eval_id) {
                ++eval_cache_hits;
                return static_cast<double>(e.val);
            }
            double v = eval_leaf_uncached(st);
            e.key     = key;
            e.val     = static_cast<float>(v);
            e.eval_id = eval_id;
            return v;
        }
        if (nnue != nullptr && !use_race_eval && nnue->arch == NNUE_ARCH_V2_PROTO_B) {
            // Single-pass 8-way canonicalization shared between evalCache key and V2 Proto B features!
            int8_t cpos[NUM_PIECES];
            uint8_t mr = 0, mb = 0;
            uint8_t diag = canonicalize_pos_8way_with_diag(st, cpos, mr, mb);
            const uint64_t key = hash_canon_pos12(cpos);
            EvalCacheEntry& e = tables->eval_cache[key & tables->eval_mask()];
            if (e.key == key && e.eval_id == eval_id) {
                ++eval_cache_hits;
                return static_cast<double>(e.val);
            }
            ++leaf_evals;
            double v = static_cast<double>(nnue_eval_v2_proto_b_from_canon(*nnue, cpos, mr, mb, diag));
            e.key     = key;
            e.val     = static_cast<float>(v);
            e.eval_id = eval_id;
            return v;
        }
        const uint64_t key = compute_canon8_hash(st);
        EvalCacheEntry& e = tables->eval_cache[key & tables->eval_mask()];
        if (e.key == key && e.eval_id == eval_id) {
            ++eval_cache_hits;
            return static_cast<double>(e.val);
        }
        double v = eval_leaf_uncached(st);
        e.key     = key;
        e.val     = static_cast<float>(v);
        e.eval_id = eval_id;
        return v;
    }

    inline bool check_timeout() {
        ++nodes;
        if (has_deadline && nodes >= next_check_nodes) {
            next_check_nodes = nodes + 1024;
            if (std::chrono::steady_clock::now() >= deadline) {
                aborted = true;
            }
        }
        return aborted;
    }

    inline bool check_deadline_now() {
        if (has_deadline && std::chrono::steady_clock::now() >= deadline) {
            aborted = true;
        }
        return aborted;
    }

    inline bool probe_endgame_tb(const State& st, double& out_val) {
        const int c0 = popcount6(st.mask[0]);
        const int c1 = popcount6(st.mask[1]);
        if (c0 + c1 > 4) return false;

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
            out_val = static_cast<double>(tb_1v1_lookup(st.pos[p_stm], st.pos[p_opp], st.stm));
            ++tb_hits;
            return true;
        }
        if (use_tb_k4 && tb_k4_is_loaded()) {
            float v = 0.0f;
            if (tb_k4_probe(st, v)) {
                out_val = static_cast<double>(v);
                ++tb_hits;
                return true;
            }
        }
        if (use_tb_2v1 && g_tb21.loaded && ((c0 == 2 && c1 == 1) || (c0 == 1 && c1 == 2))) {
            float v = 0.0f;
            if (tb_2v1_probe(st, v)) {
                out_val = static_cast<double>(v);
                ++tb_hits;
                return true;
            }
        }
        return false;
    }

    inline bool is_immediate_win(const State& st, Move m) const {
        const uint8_t me  = st.stm;
        const uint8_t opp = static_cast<uint8_t>(me ^ 1u);
        const int goal_sq = (me == RED) ? RED_GOAL_SQ : BLUE_GOAL_SQ;
        if (m.to == goal_sq) return true;
        int8_t cap = st.board[m.to];
        return (cap >= 0 && piece_side(cap) == opp && popcount6(st.mask[opp]) == 1);
    }

    // Tiered move ordering for internal nodes (depth >= 2, zero extra NNUE evals):
    //   1. Immediate 1-step win
    //   2. TT value hint (depth >= 3)
    //   3. evalCache NNUE hint (depth >= 3, O(1) lookup, 0 extra NNUE inference)
    //   4. 1-ply Race-CDF + capture + per-piece history (depth >= 3), or static + history (depth == 2)
    inline void order_group_moves(State& st, Move moves[6], int count, int depth) const {
        if (count <= 1) return;
        if (depth < 3) {
            if (!use_history_order) {
                sort_moves_static(st, moves, count);
                return;
            }
            int scores[6];
            for (int i = 0; i < count; ++i) {
                Move m = moves[i];
                int sc = score_move_static(st, m);
                int hb = history[m.piece][m.to] * 4;
                if (hb > 8000) hb = 8000;
                scores[i] = sc + hb;
            }
            sort_moves_by_scores(moves, scores, count);
            return;
        }

        int scores[6];
        for (int i = 0; i < count; ++i) {
            Move m = moves[i];
            if (is_immediate_win(st, m)) {
                scores[i] = 2000000;
                continue;
            }
            Undo u;
            make_move(st, m, u);
            double hint = 0.5;
            if (use_tt && tt_probe_hint(*tables, tt_key(st), use_mpc && !in_mpc_probe, hint)) {
                scores[i] = 650000 + static_cast<int>((1.0 - hint) * 400000.0);
            } else if (use_eval_cache_order && eval_cache_probe_hint(st, hint)) {
                scores[i] = 420000 + static_cast<int>((1.0 - hint) * 200000.0);
            } else {
                double rp = 1.0 - static_cast<double>(race_win_prob(st));
                scores[i] = 100000 + static_cast<int>(rp * 250000.0);
                if (u.captured >= 0) {
                    uint8_t moved_side = piece_side(m.piece);
                    if (piece_side(u.captured) != moved_side) {
                        scores[i] += 25000;
                    }
                }
                if (use_history_order) {
                    int hb = history[m.piece][m.to] * 2;
                    if (hb > 15000) hb = 15000;
                    scores[i] += hb;
                }
            }
            unmake_move(st, m, u);
        }
        sort_moves_by_scores(moves, scores, count);
    }

    // Pure unpruned Expectiminimax (reference ground truth for T5)
    double search_chance_unpruned(State& st, int depth) {
        if (check_timeout()) return 0.5;

        double tb_val = 0.0;
        if (probe_endgame_tb(st, tb_val)) return tb_val;
        if (depth <= 0) return eval_leaf(st);

        const DiceGroups& dg = get_chance_groups(st.mask[st.stm]);
        double sum_v = 0.0;
        for (uint8_t i = 0; i < dg.count; ++i) {
            double v = search_decision_unpruned(st, dg.groups[i], depth);
            if (aborted) return 0.5;
            sum_v += static_cast<double>(dg.groups[i].weight) * v;
        }
        return static_cast<double>(static_cast<float>(sum_v / 6.0));
    }

    double search_decision_unpruned(State& st, const DiceGroup& grp, int depth) {
        Move moves[6];
        int cnt = gen_group_moves(st, grp, moves);
        double best = 0.0;
        for (int i = 0; i < cnt; ++i) {
            Move m = moves[i];
            if (is_immediate_win(st, m)) return 1.0;
            Undo u;
            make_move(st, m, u);
            double val = 1.0 - search_chance_unpruned(st, depth - 1);
            unmake_move(st, m, u);
            if (aborted) return 0.5;
            if (val > best) best = val;
        }
        return best;
    }

    // Depth-1 Per-Piece Factoring (Design2.md Section 4.1(1)) + Early Beta Cutoff:
    // Computes each alive piece's best 1-ply value AT MOST ONCE (lazily on demand),
    // checks enemy-capture/diagonal moves and cached/TB moves first, and immediately
    // triggers a bit-exact Star1 beta cutoff as soon as any move proves sum_v + w*val >= 6*beta!
    double search_chance_depth1(State& st, double alpha, double beta, uint64_t key) {
        const uint8_t me  = st.stm;
        const uint8_t opp = static_cast<uint8_t>(me ^ 1u);
        const DiceGroups& dg = get_chance_groups(st.mask[me]);
        const double beta6   = 6.0 * beta;
        const double alpha6  = 6.0 * alpha;

        double piece_val[PIECES_SIDE];
        bool   piece_done[PIECES_SIDE] = {false, false, false, false, false, false};

        auto eval_piece = [&](int p_idx, double cur_sum, int w, bool& hit_beta) -> double {
            hit_beta = false;
            if (piece_done[p_idx]) {
                if (cur_sum + static_cast<double>(w) * piece_val[p_idx] >= beta6) {
                    hit_beta = true;
                }
                return piece_val[p_idx];
            }
            Move moves[3];
            int cnt = gen_piece_moves(st, make_piece(me, p_idx), moves);
            for (int i = 0; i < cnt; ++i) {
                if (is_immediate_win(st, moves[i])) {
                    piece_val[p_idx]  = 1.0;
                    piece_done[p_idx] = true;
                    if (cur_sum + static_cast<double>(w) >= beta6) {
                        hit_beta = true;
                    }
                    return 1.0;
                }
            }
            // Cheaply promote enemy capture or diagonal move to index 0 for earlier beta cutoffs
            if (cnt >= 2) {
                int best_i = 0;
                int best_p = 0;
                for (int i = 0; i < cnt; ++i) {
                    int8_t cap = st.board[moves[i].to];
                    int prio = 0;
                    if (cap >= 0 && piece_side(cap) == opp) {
                        prio = 3;
                    } else if (std::abs(static_cast<int>(moves[i].to) - static_cast<int>(moves[i].from)) == 6) {
                        prio = 2;
                    } else if (cap < 0) {
                        prio = 1;
                    }
                    if (prio > best_p) {
                        best_p = prio;
                        best_i = i;
                    }
                }
                if (best_i > 0) std::swap(moves[0], moves[best_i]);
            }

            const bool can_cutoff = (cur_sum + static_cast<double>(w) >= beta6);
            double best = 0.0;
            bool   done_move[3] = {false, false, false};

            // Fast O(1) cached-move probe when beta cutoff is reachable: avoids NNUE eval if a cached move already cuts!
            if (can_cutoff && cnt >= 2 && use_eval_cache && !use_canon8_eval_cache) {
                for (int i = 0; i < cnt; ++i) {
                    Undo u;
                    make_move(st, moves[i], u);
                    double child_v = 0.0;
                    bool got = probe_endgame_tb(st, child_v);
                    if (!got) {
                        const EvalCacheEntry& e = tables->eval_cache[st.hash & tables->eval_mask()];
                        if (e.key == st.hash && e.eval_id == eval_id) {
                            ++eval_cache_hits;
                            child_v = static_cast<double>(e.val);
                            got = true;
                        }
                    }
                    unmake_move(st, moves[i], u);
                    if (got) {
                        done_move[i] = true;
                        double val = 1.0 - child_v;
                        if (val > best) best = val;
                        if (cur_sum + static_cast<double>(w) * val >= beta6) {
                            hit_beta = true;
                            return val; // Immediate exact beta cutoff; do NOT mark piece_done!
                        }
                    }
                }
            }

            for (int i = 0; i < cnt; ++i) {
                if (done_move[i]) continue;
                if (check_timeout()) return 0.5;
                Move m = moves[i];
                Undo u;
                make_move(st, m, u);
                double child_v = 0.0;
                if (!probe_endgame_tb(st, child_v)) {
                    child_v = eval_leaf(st);
                }
                unmake_move(st, m, u);
                double val = 1.0 - child_v;
                if (val > best) best = val;
                if (can_cutoff && (cur_sum + static_cast<double>(w) * val >= beta6)) {
                    hit_beta = true;
                    return val; // Immediate exact beta cutoff; skip remaining moves of this piece!
                }
            }
            piece_val[p_idx]  = best;
            piece_done[p_idx] = true;
            return best;
        };

        double sum_v = 0.0;
        int    rem_w = 6;
        for (uint8_t i = 0; i < dg.count; ++i) {
            const auto& grp = dg.groups[i];
            const int w = grp.weight;
            rem_w -= w;

            bool hit_beta = false;
            double v_i = eval_piece(grp.p1, sum_v, w, hit_beta);
            if (aborted) return 0.5;
            if (hit_beta) {
                double lb = (sum_v + static_cast<double>(w) * v_i) / 6.0;
                if (use_tt) tt_store_lower(*tables, key, 1, lb, false);
                return lb;
            }
            if (grp.p2 >= 0 && v_i < 1.0) {
                double v2 = eval_piece(grp.p2, sum_v, w, hit_beta);
                if (aborted) return 0.5;
                if (hit_beta) {
                    double lb = (sum_v + static_cast<double>(w) * v2) / 6.0;
                    if (use_tt) tt_store_lower(*tables, key, 1, lb, false);
                    return lb;
                }
                if (v2 > v_i) v_i = v2;
            }
            sum_v += static_cast<double>(w) * v_i;

            if (sum_v + static_cast<double>(rem_w) <= alpha6) {
                double ub = (sum_v + static_cast<double>(rem_w)) / 6.0;
                if (use_tt) tt_store_upper(*tables, key, 1, ub, false);
                return ub;
            }
            if (sum_v >= beta6) {
                double lb = sum_v / 6.0;
                if (use_tt) tt_store_lower(*tables, key, 1, lb, false);
                return lb;
            }
        }

        double E = static_cast<double>(static_cast<float>(sum_v / 6.0));
        if (use_tt) tt_store_exact(*tables, key, 1, E, false);
        return E;
    }

    // Pruned Negamax Expectiminimax + Per-Piece + Star2 Reuse + Star1 + 2-way Interval TT + Isolated Logit-MPC
    double search_chance(State& st, int depth, double alpha, double beta, int ply, bool& out_is_mpc) {
        out_is_mpc = false;
        if (check_timeout()) return 0.5;

        // 1. Exact endgame table lookup (embedded 1v1 + optional mmap tb_k4 / tb_2v1)
        double tb_val = 0.0;
        if (probe_endgame_tb(st, tb_val)) return tb_val;

        // 2. Leaf evaluation (16 MB 8-way canonical evalCache)
        if (depth <= 0) return eval_leaf(st);

        // 3. 2-way Interval-Intersection Chance TT lookup (NEVER accessed by Decision nodes)
        //    Strict isolation: exact searches and shallow MPC probes NEVER read TT_FLAG_MPC entries.
        const bool allow_mpc_here = (use_mpc && !in_mpc_probe);
        bool node_is_mpc = false;
        const uint64_t key = use_tt ? tt_key(st) : 0ULL;
        if (use_tt) {
            const TTBucket& b = tables->tt[key & tables->tt_mask()];
            for (int s = 0; s < 2; ++s) {
                const TTEntry& e = b.slot[s];
                if (e.key != key) continue;
                if (strict_exact_depth_tt ? (e.depth != depth) : (e.depth < depth)) continue;
                const bool entry_mpc = ((e.flags & TT_FLAG_MPC) != 0);
                if (!allow_mpc_here && entry_mpc) continue;

                ++tt_hits;
                if (e.flags & TT_FLAG_EXACT) {
                    out_is_mpc = entry_mpc;
                    return static_cast<double>(e.exact_v);
                }
                double lo = static_cast<double>(e.lo_q) * TT_INV_SCALE;
                double hi = static_cast<double>(e.hi_q) * TT_INV_SCALE;
                if (lo >= beta)  { out_is_mpc = entry_mpc; return lo; }
                if (hi <= alpha) { out_is_mpc = entry_mpc; return hi; }
                if (lo > alpha)  { alpha = lo; if (entry_mpc) node_is_mpc = true; }
                if (hi < beta)   { beta  = hi; if (entry_mpc) node_is_mpc = true; }
                if (lo >= hi)    { out_is_mpc = entry_mpc; return lo; }
                break;
            }
        }

        // 4. Depth-1 Per-Piece Factoring (strictly bit-exact; never runs MPC)
        if (depth == 1 && use_per_piece) {
            return search_chance_depth1(st, alpha, beta, key);
        }

#ifndef _BOTZONE_ONLINE
        if (g_mpc_sample_hook != nullptr && depth >= 3 && depth <= 8) {
            const int total_k = popcount6(st.mask[0]) + popcount6(st.mask[1]);
            if (total_k >= 6) {
                g_mpc_sample_hook(st, depth, alpha, beta, g_mpc_sample_user);
            }
        }
#endif

        // 4b. Phase 4D Logit-Space Heavy-Tail Calibrated Multi-ProbCut (Design2.md Section 4.2):
        //     - Online-only (use_mpc=true), strictly depth in [3,8], total_pieces >= 6 (k<=5 permanently exact)
        //     - Strictly interior bounds (1e-4, 1-1e-4) so MPC NEVER proves exact 0.0 / 1.0
        //     - Shallow probe runs with in_mpc_probe=true (no nested MPC, no MPC TT reads)
        //     - Cutoff sets out_is_mpc=true and stores TT_FLAG_MPC=1 (strictly ignored by exact search)
        if (allow_mpc_here && depth >= 3 && depth <= 8) {
            const int total_k = popcount6(st.mask[0]) + popcount6(st.mask[1]);
            if (total_k >= 6) {
                const bool can_beta  = (beta  > 1e-4 && beta  < 1.0 - 1e-4);
                const bool can_alpha = (alpha > 1e-4 && alpha < 1.0 - 1e-4);
                if (can_beta || can_alpha) {
                    const int kb = (total_k <= 7) ? 0 : ((total_k <= 9) ? 1 : 2);
                    const MpcCalibEntry& mp = get_mpc_calib(mpc_preset, depth, kb);
                    if (mp.d_shallow > 0 && mp.d_shallow < depth) {
                        const double inv_a = 1.0 / static_cast<double>(mp.a);
                        const double b_off = static_cast<double>(mp.b);
                        const double m_lo  = static_cast<double>(mp.m_lo) * mpc_margin_scale;
                        const double m_hi  = static_cast<double>(mp.m_hi) * mpc_margin_scale;

                        double beta_cut  = 1.0;
                        bool   try_beta  = false;
                        if (can_beta) {
                            beta_cut = mpc_sigmoid((mpc_logit(beta) - b_off + m_lo) * inv_a);
                            try_beta = (beta_cut > 1e-5 && beta_cut < 1.0 - 1e-5);
                        }
                        double alpha_cut = 0.0;
                        bool   try_alpha = false;
                        if (can_alpha) {
                            alpha_cut = mpc_sigmoid((mpc_logit(alpha) - b_off - m_hi) * inv_a);
                            try_alpha = (alpha_cut > 1e-5 && alpha_cut < 1.0 - 1e-5);
                        }

                        if (try_beta || try_alpha) {
                            in_mpc_probe = true;
                            if (try_beta) {
                                ++mpc_probes;
                                bool dummy_mpc = false;
                                const double p_lo = std::max(0.0, beta_cut - 1e-7);
                                double vs = search_chance(st, mp.d_shallow, p_lo, beta_cut, ply, dummy_mpc);
                                if (aborted) { in_mpc_probe = false; return 0.5; }
                                if (vs >= beta_cut) {
                                    in_mpc_probe = false;
                                    ++mpc_cutoffs;
                                    out_is_mpc = true;
                                    if (use_tt) tt_store_lower(*tables, key, depth, beta, true);
                                    return beta;
                                }
                                // If zero-window beta probe already returned an upper bound <= alpha_cut, Alpha ProbCut holds!
                                if (try_alpha && alpha_cut < p_lo && vs <= alpha_cut) {
                                    in_mpc_probe = false;
                                    ++mpc_cutoffs;
                                    out_is_mpc = true;
                                    if (use_tt) tt_store_upper(*tables, key, depth, alpha, true);
                                    return alpha;
                                }
                            }
                            if (try_alpha) {
                                ++mpc_probes;
                                bool dummy_mpc = false;
                                const double p_hi = std::min(1.0, alpha_cut + 1e-7);
                                double vs = search_chance(st, mp.d_shallow, alpha_cut, p_hi, ply, dummy_mpc);
                                if (aborted) { in_mpc_probe = false; return 0.5; }
                                if (vs <= alpha_cut) {
                                    in_mpc_probe = false;
                                    ++mpc_cutoffs;
                                    out_is_mpc = true;
                                    if (use_tt) tt_store_upper(*tables, key, depth, alpha, true);
                                    return alpha;
                                }
                            }
                            in_mpc_probe = false;
                        }
                    }
                }
            }
        }

        const DiceGroups& dg = get_chance_groups(st.mask[st.stm]);
        GroupProbe gp[6];

        // 5. Star2 probing (depth >= 2): probe moves[0] per weight-descending group,
        //    cache moves & probe bounds so Star1 reuses them and skips re-probing moves[0]!
        if (use_star2 && depth >= 2 && beta > 0.0) {
            double sum_probe = 0.0;
            int    rem_w     = 6;
            bool   star2_mpc = node_is_mpc;

            for (uint8_t i = 0; i < dg.count; ++i) {
                const auto& grp = dg.groups[i];
                const int w = grp.weight;
                rem_w -= w;

                gp[i].cnt       = gen_group_moves(st, grp, gp[i].moves);
                gp[i].has_moves = true;

                bool imm_win = false;
                for (int k = 0; k < gp[i].cnt; ++k) {
                    if (is_immediate_win(st, gp[i].moves[k])) {
                        imm_win = true;
                        break;
                    }
                }

                double pv = 0.0;
                if (imm_win) {
                    pv = 1.0;
                    gp[i].probed   = true;
                    gp[i].is_exact = true;
                    gp[i].is_mpc   = false;
                    gp[i].val      = 1.0;
                } else {
                    order_group_moves(st, gp[i].moves, gp[i].cnt, depth);
                    Move m = gp[i].moves[0];

                    double raw_pA = (6.0 * beta - sum_probe - static_cast<double>(rem_w)) / w;
                    double raw_pB = (6.0 * beta - sum_probe) / w;
                    double pA = std::max(0.0, raw_pA - WIN_EPS);
                    double pB = std::min(1.0, raw_pB + WIN_EPS);
                    if (pB <= pA) pB = std::min(1.0, pA + WIN_EPS);

                    Undo u;
                    make_move(st, m, u);
                    bool child_mpc = false;
                    double opp_v = search_chance(st, depth - 1, 1.0 - pB, 1.0 - pA, ply + 1, child_mpc);
                    unmake_move(st, m, u);
                    if (aborted) return 0.5;
                    pv = 1.0 - opp_v;

                    gp[i].probed = true;
                    gp[i].is_mpc = child_mpc;
                    gp[i].val    = pv;
                    if (pv <= pA && pA > 0.0) {
                        gp[i].is_upper = true;
                        // pv is an upper bound <= pA; cannot reach beta with remaining groups -> stop Star2
                        break;
                    } else if (pv >= pB && pB < 1.0) {
                        gp[i].is_lower = true;
                    } else {
                        gp[i].is_exact = true;
                    }
                    star2_mpc = star2_mpc || child_mpc;
                }

                // Here gp[i] is exact or lower bound => V(group_i) >= V(m) >= pv
                sum_probe += static_cast<double>(w) * pv;
                if (sum_probe >= 6.0 * beta) {
                    ++star2_cutoffs;
                    double lb = sum_probe / 6.0;
                    out_is_mpc = star2_mpc;
                    if (use_tt) tt_store_lower(*tables, key, depth, lb, out_is_mpc);
                    return lb;
                }
                if (sum_probe + static_cast<double>(rem_w) < 6.0 * beta) {
                    break;
                }
            }
        }

        // 6. Star1 loop over weight-descending equivalent dice groups (reusing Star2 probes!)
        double sum_v = 0.0;
        int    rem_w = 6;
        bool   star1_mpc = node_is_mpc;
        for (uint8_t i = 0; i < dg.count; ++i) {
            const auto& grp = dg.groups[i];
            const int w = grp.weight;
            rem_w -= w;

            double raw_A = (6.0 * alpha - sum_v - static_cast<double>(rem_w)) / w;
            double raw_B = (6.0 * beta  - sum_v) / w;

            double A_i = std::max(0.0, raw_A - WIN_EPS);
            double B_i = std::min(1.0, raw_B + WIN_EPS);
            if (B_i <= A_i) B_i = std::min(1.0, A_i + WIN_EPS);

            bool dec_mpc = false;
            double v_i = search_decision(st, grp, depth, A_i, B_i, ply, gp[i], dec_mpc);
            if (aborted) return 0.5;
            star1_mpc = star1_mpc || dec_mpc;

            sum_v += static_cast<double>(w) * v_i;

            if (sum_v + static_cast<double>(rem_w) <= 6.0 * alpha) {
                double ub = (sum_v + static_cast<double>(rem_w)) / 6.0;
                out_is_mpc = star1_mpc;
                if (use_tt) tt_store_upper(*tables, key, depth, ub, out_is_mpc);
                return ub;
            }
            if (sum_v >= 6.0 * beta) {
                double lb = sum_v / 6.0;
                out_is_mpc = star1_mpc;
                if (use_tt) tt_store_lower(*tables, key, depth, lb, out_is_mpc);
                return lb;
            }
        }

        // Every group returned an exact value (any fail-low/fail-high strictly triggered cutoff above)
        double E = static_cast<double>(static_cast<float>(sum_v / 6.0));
        out_is_mpc = star1_mpc;
        if (use_tt) tt_store_exact(*tables, key, depth, E, out_is_mpc);
        return E;
    }

    // Decision node (NEVER reads or writes TT)
    double search_decision(State& st, const DiceGroup& grp, int depth,
                           double alpha, double beta, int ply, GroupProbe& gp, bool& out_dec_mpc) {
        out_dec_mpc = false;
        if (!gp.has_moves) {
            gp.cnt = gen_group_moves(st, grp, gp.moves);
            gp.has_moves = true;
            if (gp.cnt <= 0) return 0.0;
            for (int i = 0; i < gp.cnt; ++i) {
                if (is_immediate_win(st, gp.moves[i])) return 1.0;
            }
            order_group_moves(st, gp.moves, gp.cnt, depth);
        } else {
            if (gp.cnt <= 0) return 0.0;
            if (gp.probed && gp.is_exact && !gp.is_mpc && gp.val == 1.0) return 1.0;
        }

        int    start_idx = 0;
        double best      = -1.0;
        double cur_alpha = alpha;
        bool   any_mpc   = false;

        // Reuse Star2 probe result for moves[0] with strict is_mpc propagation
        if (gp.probed) {
            if (gp.is_exact) {
                best = gp.val;
                if (best > cur_alpha) cur_alpha = best;
                if (best >= beta) {
                    out_dec_mpc = gp.is_mpc;
                    return best;
                }
                any_mpc   = any_mpc || gp.is_mpc;
                start_idx = 1; // Skip moves[0]!
            } else if (gp.is_lower) {
                if (gp.val >= beta) {
                    out_dec_mpc = gp.is_mpc;
                    return gp.val; // Immediate beta cutoff, skip entire group!
                }
                if (gp.val > cur_alpha) {
                    best      = gp.val;
                    cur_alpha = gp.val;
                    any_mpc   = any_mpc || gp.is_mpc;
                }
                // Must still search moves[0] in [cur_alpha, beta] to determine exact value if > gp.val
            } else if (gp.is_upper) {
                if (gp.val <= alpha) {
                    best      = gp.val; // Valid upper bound <= alpha
                    any_mpc   = any_mpc || gp.is_mpc;
                    start_idx = 1;      // Skip moves[0]!
                }
            }
        }

        for (int i = start_idx; i < gp.cnt; ++i) {
            Move m = gp.moves[i];
            Undo u;
            make_move(st, m, u);
            const double opp_alpha = 1.0 - beta;
            const double opp_beta  = 1.0 - cur_alpha;
            double opp_v = 0.0;
            bool child_mpc = false;
            if (use_internal_pvs && depth >= 3 && i > 0 && (opp_beta - opp_alpha) > 1e-6) {
                // Exact Scout/PVS probe: if opp_v >= opp_beta, move is strictly <= cur_alpha;
                // if opp_v < opp_beta, re-search in full [opp_alpha, opp_beta] for exact value.
                const double scout_alpha = std::max(opp_alpha, opp_beta - 1e-7);
                opp_v = search_chance(st, depth - 1, scout_alpha, opp_beta, ply + 1, child_mpc);
                if (!aborted && opp_v < opp_beta) {
                    opp_v = search_chance(st, depth - 1, opp_alpha, opp_beta, ply + 1, child_mpc);
                }
            } else {
                opp_v = search_chance(st, depth - 1, opp_alpha, opp_beta, ply + 1, child_mpc);
            }
            unmake_move(st, m, u);
            if (aborted) return 0.5;

            double val = 1.0 - opp_v;
            if (val > best) {
                best = val;
                if (val > cur_alpha) {
                    cur_alpha = val;
                }
                if (val >= beta) {
                    if (use_history_order && depth >= 2) {
                        int32_t& h = history[m.piece][m.to];
                        h += depth * depth;
                        if (h > 100000) {
                            for (int p = 0; p < NUM_PIECES; ++p) {
                                for (int s = 0; s < NUM_SQUARES; ++s) {
                                    history[p][s] >>= 1;
                                }
                            }
                        }
                    }
                    out_dec_mpc = child_mpc;
                    return val;
                }
            }
            any_mpc = any_mpc || child_mpc;
        }
        out_dec_mpc = any_mpc;
        return best;
    }
};

} // namespace

void SearchTables::ensure_tt() {
    const size_t n = static_cast<size_t>(1) << tt_bucket_bits;
    if (tt.size() != n) {
        TTEntry empty{0ULL, 0u, TT_MAX_Q, 0.0f, -1, 0u, 0u};
        tt.assign(n, TTBucket{{empty, empty}});
        tt_age = 1;
    }
}

void SearchTables::ensure_eval_cache() {
    const size_t n = static_cast<size_t>(1) << eval_cache_bits;
    if (eval_cache.size() != n) {
        eval_cache.assign(n, EvalCacheEntry{0ULL, 0.0f, 0u});
    }
}

void SearchTables::clear_tt() {
    ensure_tt();
    TTEntry empty{0ULL, 0u, TT_MAX_Q, 0.0f, -1, 0u, 0u};
    std::fill(tt.begin(), tt.end(), TTBucket{{empty, empty}});
    tt_age = 1;
}

void SearchTables::clear_eval_cache() {
    ensure_eval_cache();
    std::fill(eval_cache.begin(), eval_cache.end(), EvalCacheEntry{0ULL, 0.0f, 0u});
}

void SearchTables::new_generation() {
    ensure_tt();
    ++tt_age;
    if (tt_age == 0) {
        clear_tt();
    }
}

void SearchTables::warmup() {
    ensure_tt();
    ensure_eval_cache();
    for (size_t i = 0; i < tt.size(); i += 64) {
        tt[i].slot[0].depth = -1;
    }
    for (size_t i = 0; i < eval_cache.size(); i += 256) {
        eval_cache[i].eval_id = 0u;
    }
}

void clear_search_tt() {
    g_tables.clear_tt();
}

void clear_eval_cache() {
    g_tables.clear_eval_cache();
}

void new_search_generation() {
    g_tables.new_generation();
}

void warmup_search_tables() {
    init_core(); // Ensures DiceTable, Zobrist, and 5^6 x 26 RaceTable are built
    g_tables.warmup();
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
            if ((st.mask[me] >> i) & 1) { if (a < 0) a = i; else b = i; }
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
            if ((st.mask[opp] >> i) & 1) { if (a < 0) a = i; else b = i; }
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

float search_chance_window_exact(const State& st, int depth, float alpha, float beta,
                                 const SearchConfig& cfg, bool use_pruning,
                                 const NNUENetwork* override_net,
                                 uint64_t* out_nodes,
                                 SearchTables* tables) {
    init_core();
    SearchTables& tbl = tables ? *tables : g_tables;
    if (cfg.use_tt) tbl.ensure_tt();
    if (cfg.use_eval_cache) tbl.ensure_eval_cache();

    SearchCtx ctx;
    ctx.use_pruning           = use_pruning;
    ctx.use_star2             = cfg.use_star2;
    ctx.use_per_piece         = cfg.use_per_piece;
    ctx.use_tt                = cfg.use_tt;
    ctx.use_canon8_tt         = cfg.use_canon8_tt;
    ctx.use_canon8_eval_cache = cfg.use_canon8_eval_cache;
    ctx.use_eval_cache        = cfg.use_eval_cache;
    ctx.use_tb_1v1            = cfg.use_tb_1v1;
    ctx.use_tb_2v1            = cfg.use_tb_2v1;
    ctx.use_tb_k4             = cfg.use_tb_k4;
    ctx.use_race_eval         = cfg.use_race_eval;
    ctx.use_mpc               = false;
    ctx.strict_exact_depth_tt = cfg.strict_exact_depth_tt;
    ctx.use_internal_pvs      = use_pruning && cfg.use_internal_pvs;
    ctx.use_eval_cache_order  = use_pruning && cfg.use_eval_cache_order;
    ctx.use_history_order     = use_pruning && cfg.use_history_order;
    ctx.tables                = &tbl;

    if (cfg.use_nnue) {
        if (override_net && override_net->loaded) ctx.nnue = override_net;
        else if (nnue_is_loaded()) ctx.nnue = &nnue_global();
    }
    ctx.configure_eval_id();

    State work = st;
    bool dummy_mpc = false;
    double v = use_pruning
                   ? ctx.search_chance(work, depth, static_cast<double>(alpha), static_cast<double>(beta), 0, dummy_mpc)
                   : ctx.search_chance_unpruned(work, depth);
    if (out_nodes) *out_nodes = ctx.nodes;
    return static_cast<float>(v);
}

float search_root_exact(const State& st, int dice, int depth,
                        const SearchConfig& cfg, bool use_pruning,
                        Move& out_best,
                        const NNUENetwork* override_net,
                        uint64_t* out_nodes,
                        SearchTables* tables) {
    init_core();
    SearchTables& tbl = tables ? *tables : g_tables;
    if (cfg.use_tt) tbl.ensure_tt();
    if (cfg.use_eval_cache) tbl.ensure_eval_cache();

    Move moves[6];
    int cnt = gen_legal_moves(st, dice, moves);
    if (cnt <= 0) {
        out_best = Move{0, 0, 0};
        return 0.0f;
    }

    SearchCtx ctx;
    ctx.use_pruning           = use_pruning;
    ctx.use_star2             = cfg.use_star2;
    ctx.use_per_piece         = cfg.use_per_piece;
    ctx.use_tt                = cfg.use_tt;
    ctx.use_canon8_tt         = cfg.use_canon8_tt;
    ctx.use_canon8_eval_cache = cfg.use_canon8_eval_cache;
    ctx.use_eval_cache        = cfg.use_eval_cache;
    ctx.use_tb_1v1            = cfg.use_tb_1v1;
    ctx.use_tb_2v1            = cfg.use_tb_2v1;
    ctx.use_tb_k4             = cfg.use_tb_k4;
    ctx.use_race_eval         = cfg.use_race_eval;
    ctx.use_mpc               = false;
    ctx.strict_exact_depth_tt = cfg.strict_exact_depth_tt;
    ctx.use_internal_pvs      = use_pruning && cfg.use_internal_pvs;
    ctx.use_eval_cache_order  = use_pruning && cfg.use_eval_cache_order;
    ctx.use_history_order     = use_pruning && cfg.use_history_order;
    ctx.tables                = &tbl;

    if (cfg.use_nnue) {
        if (override_net && override_net->loaded) ctx.nnue = override_net;
        else if (nnue_is_loaded()) ctx.nnue = &nnue_global();
    }
    ctx.configure_eval_id();

    for (int i = 0; i < cnt; ++i) {
        if (ctx.is_immediate_win(st, moves[i])) {
            out_best = moves[i];
            if (out_nodes) *out_nodes = 1;
            return 1.0f;
        }
    }

    State work = st;
    if (use_pruning && cnt > 1) {
        ctx.order_group_moves(work, moves, cnt, depth);
    }

    double best_v = -1.0;
    double alpha  = 0.0;
    out_best = moves[0];

    for (int i = 0; i < cnt; ++i) {
        Move m = moves[i];
        Undo u;
        make_move(work, m, u);
        double opp_v = 0.0;
        bool dummy_mpc = false;
        if (!use_pruning) {
            opp_v = ctx.search_chance_unpruned(work, depth - 1);
        } else if (cfg.use_root_pvs && depth >= 3 && i > 0 && alpha > 0.0 && alpha < 1.0 - 1e-7) {
            const double opp_beta    = 1.0 - alpha;
            const double scout_alpha = std::max(0.0, opp_beta - 1e-7);
            opp_v = ctx.search_chance(work, depth - 1, scout_alpha, opp_beta, 1, dummy_mpc);
            if (opp_v < opp_beta) {
                opp_v = ctx.search_chance(work, depth - 1, 0.0, opp_beta, 1, dummy_mpc);
            }
        } else {
            opp_v = ctx.search_chance(work, depth - 1, 0.0, 1.0 - alpha, 1, dummy_mpc);
        }
        unmake_move(work, m, u);

        double val = 1.0 - opp_v;
        if (val > best_v) {
            best_v   = val;
            out_best = m;
            if (use_pruning && val > alpha) {
                alpha = val;
            }
        }
    }
    if (out_nodes) *out_nodes = ctx.nodes;
    return static_cast<float>(best_v);
}

float search_chance_fixed_depth(const State& st, int depth,
                                bool use_pruning, bool use_star2,
                                bool use_tt, bool use_tb_1v1,
                                uint64_t* out_nodes) {
    SearchConfig cfg{};
    cfg.use_nnue       = false;
    cfg.use_star2      = use_star2;
    cfg.use_per_piece  = use_pruning;
    cfg.use_tt         = use_tt;
    cfg.use_canon8_tt  = use_tt;
    cfg.use_eval_cache = use_pruning;
    cfg.use_tb_1v1     = use_tb_1v1;
    cfg.use_tb_2v1     = false;
    cfg.use_tb_k4      = false;
    return search_chance_window_exact(st, depth, 0.0f, 1.0f, cfg, use_pruning, nullptr, out_nodes);
}

float search_root_fixed_depth(const State& st, int dice, int depth,
                              bool use_pruning, bool use_star2,
                              bool use_tt, bool use_tb_1v1,
                              Move& out_best,
                              uint64_t* out_nodes) {
    SearchConfig cfg{};
    cfg.use_nnue       = false;
    cfg.use_star2      = use_star2;
    cfg.use_per_piece  = use_pruning;
    cfg.use_tt         = use_tt;
    cfg.use_canon8_tt  = use_tt;
    cfg.use_eval_cache = use_pruning;
    cfg.use_tb_1v1     = use_tb_1v1;
    cfg.use_tb_2v1     = false;
    cfg.use_tb_k4      = false;
    return search_root_exact(st, dice, depth, cfg, use_pruning, out_best, nullptr, out_nodes);
}

SearchResult search_best_move(const State& st, int dice, const SearchConfig& cfg,
                              const NNUENetwork* override_net,
                              SearchTables* tables) {
    init_core();
    auto t0 = std::chrono::steady_clock::now();

    const NNUENetwork* active_nnue = nullptr;
    if (cfg.use_nnue && !cfg.use_race_eval) {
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

    SearchTables& tbl = tables ? *tables : g_tables;
    if (cfg.use_tt) tbl.ensure_tt();
    if (cfg.use_eval_cache) tbl.ensure_eval_cache();

    SearchCtx ctx;
    ctx.use_pruning           = true;
    ctx.use_star2             = cfg.use_star2;
    ctx.use_per_piece         = cfg.use_per_piece;
    ctx.use_tt                = cfg.use_tt;
    ctx.use_canon8_tt         = cfg.use_canon8_tt;
    ctx.use_canon8_eval_cache = cfg.use_canon8_eval_cache;
    ctx.use_eval_cache        = cfg.use_eval_cache;
    ctx.use_tb_1v1            = cfg.use_tb_1v1;
    ctx.use_tb_2v1            = cfg.use_tb_2v1;
    ctx.use_tb_k4             = cfg.use_tb_k4;
    ctx.use_race_eval         = cfg.use_race_eval;
    ctx.use_mpc               = cfg.use_mpc;
    ctx.mpc_preset            = cfg.mpc_preset;
    ctx.mpc_margin_scale      = static_cast<double>(cfg.mpc_margin_scale);
    ctx.strict_exact_depth_tt = cfg.strict_exact_depth_tt;
    ctx.use_internal_pvs      = cfg.use_internal_pvs;
    ctx.use_eval_cache_order  = cfg.use_eval_cache_order;
    ctx.use_history_order     = cfg.use_history_order;
    ctx.nnue                  = active_nnue;
    ctx.tables                = &tbl;
    ctx.configure_eval_id();

    auto fill_diag = [&](SearchStopReason reason) {
        res.leaf_evals      = ctx.leaf_evals;
        res.tt_hits         = ctx.tt_hits;
        res.eval_cache_hits = ctx.eval_cache_hits;
        res.tb_hits         = ctx.tb_hits;
        res.star2_cutoffs   = ctx.star2_cutoffs;
        res.mpc_probes      = ctx.mpc_probes;
        res.mpc_cutoffs     = ctx.mpc_cutoffs;
        res.stop_reason     = reason;
        res.elapsed_ms      = std::chrono::duration<double, std::milli>(
                                  std::chrono::steady_clock::now() - t0).count();
    };

    // Early exit 1: only 1 legal move
    if (cnt == 1) {
        res.best_move       = moves[0];
        res.completed_depth = 1;
        res.attempted_depth = 1;
        res.nodes           = 1;
        res.root_move_count = 1;
        res.root_moves[0]   = moves[0];
        if (ctx.is_immediate_win(st, moves[0])) {
            res.score        = 1.0f;
            res.exact_proven = true;
        } else {
            State tmp = st;
            Undo u;
            make_move(tmp, moves[0], u);
            double child_v = 0.0;
            if (ctx.probe_endgame_tb(tmp, child_v)) {
                res.score        = static_cast<float>(1.0 - child_v);
                res.exact_proven = (res.score == 0.0f || res.score == 1.0f);
            } else {
                res.score = static_cast<float>(1.0 - ctx.eval_leaf(tmp));
            }
        }
        res.root_move_q[0] = res.score;
        fill_diag(SearchStopReason::SINGLE_MOVE);
        return res;
    }

    // Early exit 2: immediate 1-step winning move at root
    for (int i = 0; i < cnt; ++i) {
        if (ctx.is_immediate_win(st, moves[i])) {
            res.best_move       = moves[i];
            res.score           = 1.0f;
            res.completed_depth = 1;
            res.attempted_depth = 1;
            res.nodes           = 1;
            res.exact_proven    = true;
            res.root_move_count = 1;
            res.root_moves[0]   = moves[i];
            res.root_move_q[0]  = 1.0f;
            fill_diag(SearchStopReason::IMMEDIATE_WIN);
            return res;
        }
    }

    // Early exit 3: ALL root children hit exact k<=4 endgame tablebase => 0 ms exact decision!
    {
        bool all_tb = true;
        double best_tb = -1.0;
        Move best_tb_move = moves[0];
        float tb_qs[6] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
        State tmp = st;
        for (int i = 0; i < cnt; ++i) {
            Undo u;
            make_move(tmp, moves[i], u);
            double child_v = 0.0;
            bool hit = ctx.probe_endgame_tb(tmp, child_v);
            unmake_move(tmp, moves[i], u);
            if (!hit) {
                all_tb = false;
                break;
            }
            double val = 1.0 - child_v;
            tb_qs[i] = static_cast<float>(val);
            if (val > best_tb) {
                best_tb      = val;
                best_tb_move = moves[i];
            }
        }
        if (all_tb) {
            res.best_move       = best_tb_move;
            res.score           = static_cast<float>(best_tb);
            res.completed_depth = cfg.max_depth;
            res.attempted_depth = 0;
            res.nodes           = static_cast<uint64_t>(cnt);
            res.exact_proven    = true;
            res.root_move_count = static_cast<uint8_t>(cnt);
            for (int i = 0; i < cnt; ++i) {
                res.root_moves[i]  = moves[i];
                res.root_move_q[i] = tb_qs[i];
            }
            fill_diag(SearchStopReason::ALL_TB_EXACT);
            return res;
        }
    }

    // Early exit 4: Optional k >= 10 deep opening book (Design2.md Section 7.2)
    // Only returns 0-ms book move when ALL legal root children hit; falls back seamlessly otherwise.
    if (cfg.use_opening_book && opening_book_is_loaded()) {
        int total_pieces = popcount6(st.mask[0]) + popcount6(st.mask[1]);
        if (total_pieces >= 10) {
            bool all_book = true;
            double best_bk = -1.0;
            Move best_bk_move = moves[0];
            float bk_qs[6] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
            State tmp = st;
            for (int i = 0; i < cnt; ++i) {
                Undo u;
                make_move(tmp, moves[i], u);
                float child_v = 0.0f;
                bool hit = opening_book_probe(tmp, child_v);
                unmake_move(tmp, moves[i], u);
                if (!hit) {
                    all_book = false;
                    break;
                }
                double val = 1.0 - static_cast<double>(child_v);
                bk_qs[i] = static_cast<float>(val);
                if (val > best_bk) {
                    best_bk      = val;
                    best_bk_move = moves[i];
                }
            }
            if (all_book) {
                res.best_move       = best_bk_move;
                res.score           = static_cast<float>(best_bk);
                res.completed_depth = opening_book_depth() + 1;
                res.attempted_depth = res.completed_depth;
                res.nodes           = static_cast<uint64_t>(cnt);
                res.exact_proven    = false;
                res.root_move_count = static_cast<uint8_t>(cnt);
                for (int i = 0; i < cnt; ++i) {
                    res.root_moves[i]  = moves[i];
                    res.root_move_q[i] = bk_qs[i];
                }
                fill_diag(SearchStopReason::OPENING_BOOK);
                return res;
            }
        }
    }

    if (cfg.use_tt) {
        tbl.new_generation();
    }

    State work = st;
    ctx.order_group_moves(work, moves, cnt, 3);

    // Safe time management (Design2.md Section 4.2):
    //   - Configurable hard budget for 1000 ms limit (780..850 ms, safe against Botzone tail jitter)
    //   - Configurable soft cutoff (fixed 65% vs dynamic EBF+PV-stability)
    int hard_budget_ms = 0;
    double soft_budget_ms = 0.0;
    if (cfg.time_limit_ms > 0) {
        const int cap_1s = std::max(500, std::min(850, cfg.hard_budget_ms_1s));
        if (cfg.time_limit_ms >= 500) {
            const int margin_ms = 1000 - cap_1s;
            const double frac   = static_cast<double>(cap_1s) / 1000.0;
            hard_budget_ms = std::min(cfg.time_limit_ms - margin_ms,
                                      static_cast<int>(cfg.time_limit_ms * frac));
            if (hard_budget_ms < 1) hard_budget_ms = 1;
        } else {
            hard_budget_ms = std::max(1, static_cast<int>(cfg.time_limit_ms * 0.80));
        }
        soft_budget_ms   = static_cast<double>(hard_budget_ms) * 0.65;
        ctx.has_deadline = true;
        ctx.deadline     = t0 + std::chrono::milliseconds(hard_budget_ms);
    }

    Move   best_move_overall  = moves[0];
    Move   prev_best_move     = moves[0];
    double best_score_overall = 0.0;
    bool   overall_exact_proven = false;
    int    completed_depth    = 0;
    int    attempted_depth    = 0;
    double iter_ms[MAX_SEARCH_PLY]{};
    double last_root_qs[6] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    SearchStopReason stop_reason = SearchStopReason::MAX_DEPTH;

    const int max_d = std::max(1, std::min(cfg.max_depth, MAX_SEARCH_PLY - 2));

    for (int depth = 1; depth <= max_d; ++depth) {
        attempted_depth = depth;
        const uint64_t iter_start_nodes = ctx.nodes;
        const auto iter_t0 = std::chrono::steady_clock::now();

        // Put previous iteration's PV move first, and keep remaining root moves sorted descending by last score
        if (completed_depth > 0) {
            int pv_idx = 0;
            for (int i = 0; i < cnt; ++i) {
                if (moves[i] == best_move_overall) {
                    pv_idx = i;
                    break;
                }
            }
            if (pv_idx > 0) {
                std::swap(moves[0], moves[pv_idx]);
                std::swap(last_root_qs[0], last_root_qs[pv_idx]);
            }
            for (int i = 2; i < cnt; ++i) {
                Move km = moves[i];
                double ks = last_root_qs[i];
                int j = i - 1;
                while (j >= 1 && last_root_qs[j] < ks) {
                    moves[j + 1]        = moves[j];
                    last_root_qs[j + 1] = last_root_qs[j];
                    --j;
                }
                moves[j + 1]        = km;
                last_root_qs[j + 1] = ks;
            }
        }

        bool saved_deadline = ctx.has_deadline;
        if (depth == 1) ctx.has_deadline = false; // Always finish depth 1 cleanly

        double iter_best_val     = -1.0;
        Move   iter_best_move    = moves[0];
        bool   iter_best_is_mpc  = false;
        bool   iter_any_mpc      = false;
        double alpha             = 0.0;
        bool   pv_verified       = false;
        bool   improved_after_pv = false;
        float  iter_qs[6]        = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
        ctx.aborted              = false;

        for (int i = 0; i < cnt; ++i) {
            if (i > 0 && ctx.check_deadline_now()) break;
            Move m = moves[i];
            double opp_v = 0.0;
            bool move_mpc = false;

            if (i == 0 && cfg.use_aspiration && depth >= 4 && completed_depth >= 3 &&
                best_score_overall > 0.0 && best_score_overall < 1.0) {
                // Exact Root Aspiration Window with progressive widening and strict opp_v boundary check
                double cur_delta = std::max(0.005, static_cast<double>(cfg.aspiration_delta));
                double asp_lo    = std::max(0.0, best_score_overall - cur_delta);
                double asp_hi    = std::min(1.0, best_score_overall + cur_delta);
                int    retries   = 0;
                while (true) {
                    const double opp_alpha = 1.0 - asp_hi;
                    const double opp_beta  = 1.0 - asp_lo;
                    Undo u;
                    make_move(work, m, u);
                    opp_v = ctx.search_chance(work, depth - 1, opp_alpha, opp_beta, 1, move_mpc);
                    unmake_move(work, m, u);
                    if (ctx.aborted) break;

                    const bool fail_low  = (asp_lo > 0.0 && opp_v >= opp_beta - 1e-12);
                    const bool fail_high = (asp_hi < 1.0 && opp_v <= opp_alpha + 1e-12);
                    if (!fail_low && !fail_high) {
                        break; // Strictly interior (or full boundary) => bit-exact!
                    }
                    ++retries;
                    if (retries >= 2) {
                        asp_lo = 0.0;
                        asp_hi = 1.0;
                    } else {
                        const double cur_val = 1.0 - opp_v;
                        cur_delta *= 4.0;
                        if (fail_low) {
                            asp_hi = std::min(1.0, std::max(asp_lo + 1e-4, cur_val + 1e-4));
                            asp_lo = (cur_delta >= 0.45) ? 0.0 : std::max(0.0, cur_val - cur_delta);
                        } else {
                            asp_lo = std::max(0.0, std::min(asp_hi - 1e-4, cur_val - 1e-4));
                            asp_hi = (cur_delta >= 0.45) ? 1.0 : std::min(1.0, cur_val + cur_delta);
                        }
                    }
                    if (ctx.check_deadline_now()) break;
                }
            } else if (i > 0 && cfg.use_root_pvs && depth >= 3 && alpha > 0.0 && alpha < 1.0 - 1e-7) {
                // Exact Root PVS / Scout: probe [alpha, alpha + 1e-7], full [alpha, 1.0] re-search iff opp_v < opp_beta
                const double opp_beta    = 1.0 - alpha;
                const double scout_alpha = std::max(0.0, opp_beta - 1e-7);
                Undo u;
                make_move(work, m, u);
                opp_v = ctx.search_chance(work, depth - 1, scout_alpha, opp_beta, 1, move_mpc);
                if (!ctx.aborted && opp_v < opp_beta) {
                    opp_v = ctx.search_chance(work, depth - 1, 0.0, opp_beta, 1, move_mpc);
                }
                unmake_move(work, m, u);
            } else {
                Undo u;
                make_move(work, m, u);
                double opp_beta = (i == 0) ? 1.0 : (1.0 - alpha);
                opp_v = ctx.search_chance(work, depth - 1, 0.0, opp_beta, 1, move_mpc);
                unmake_move(work, m, u);
            }

            if (ctx.aborted) break;

            iter_any_mpc = iter_any_mpc || move_mpc;
            double val = 1.0 - opp_v;
            iter_qs[i]      = static_cast<float>(val);
            last_root_qs[i] = val;
            if (i == 0) {
                pv_verified      = true;
                iter_best_val    = val;
                iter_best_move   = m;
                iter_best_is_mpc = move_mpc;
                if (val > alpha) alpha = val;
            } else if (val > iter_best_val) {
                // Strictly proven better than verified PV in full window [alpha, 1.0]
                iter_best_val     = val;
                iter_best_move    = m;
                iter_best_is_mpc  = move_mpc;
                improved_after_pv = true;
                if (val > alpha) alpha = val;
            }
            if (val >= 1.0 && !move_mpc) {
                break;
            }
        }

        ctx.has_deadline = saved_deadline;

        if (ctx.aborted) {
            res.aborted_nodes = ctx.nodes - iter_start_nodes;
            stop_reason = SearchStopReason::HARD_TIMEOUT;
            // Safe partial-iteration timeout control (Design2.md Section 4.2(3)):
            // ONLY adopt partial-iteration result when PV move was fully verified AND
            // a subsequent move was strictly proven better in a full window; otherwise fall back.
            if (pv_verified && improved_after_pv) {
                best_move_overall    = iter_best_move;
                best_score_overall   = iter_best_val;
                overall_exact_proven = (iter_best_val >= 1.0 && !iter_best_is_mpc);
            }
            break;
        }

        const bool stable_pv = (completed_depth >= 3 && iter_best_move == prev_best_move);
        prev_best_move       = iter_best_move;
        best_move_overall    = iter_best_move;
        best_score_overall   = iter_best_val;
        completed_depth      = depth;
        res.root_move_count  = static_cast<uint8_t>(cnt);
        for (int i = 0; i < cnt; ++i) {
            res.root_moves[i]  = moves[i];
            res.root_move_q[i] = iter_qs[i];
        }

        // Strict MPC isolation: ONLY mark exact_proven if the proof did NOT depend on any MPC cutoff!
        const bool proven_win  = (best_score_overall >= 1.0 && !iter_best_is_mpc);
        const bool proven_loss = (best_score_overall <= 0.0 && !iter_any_mpc);
        if (proven_win || proven_loss) {
            overall_exact_proven = true;
            res.exact_proven = true;
            stop_reason = SearchStopReason::EXACT_PROVEN;
            break;
        }

        const auto now_tp = std::chrono::steady_clock::now();
        iter_ms[depth] = std::chrono::duration<double, std::milli>(now_tp - iter_t0).count();

        if (ctx.has_deadline) {
            const double elapsed_ms = std::chrono::duration<double, std::milli>(now_tp - t0).count();
            const double rem_ms     = static_cast<double>(hard_budget_ms) - elapsed_ms;
            bool should_stop = false;

            if (cfg.soft_cutoff_mode == 0) {
                // Mode 0: Phase 4A fixed 65% soft cutoff
                should_stop = (elapsed_ms >= soft_budget_ms);
            } else if (cfg.soft_cutoff_mode == 1) {
                // Mode 1: Balanced EBF + PV-stability
                //   - Sprint up to 85% if next iteration is predicted to finish within hard budget
                //   - Early stop after 50% if next iteration is clearly unwinnable (> 1.8x / 2.5x rem)
                if (elapsed_ms >= static_cast<double>(hard_budget_ms) * 0.85) {
                    should_stop = true;
                } else if (depth >= 4 && iter_ms[depth - 1] >= 0.5) {
                    double ratio = iter_ms[depth] / iter_ms[depth - 1];
                    ratio = std::max(1.3, std::min(8.0, ratio));
                    double pred_next = iter_ms[depth] * ratio;
                    if (pred_next <= rem_ms * 1.15) {
                        should_stop = false;
                    } else if (elapsed_ms >= static_cast<double>(hard_budget_ms) * 0.50) {
                        double mult = stable_pv ? 1.8 : 2.5;
                        should_stop = (pred_next > rem_ms * mult);
                    }
                } else if (elapsed_ms >= soft_budget_ms) {
                    should_stop = true;
                }
            } else if (cfg.soft_cutoff_mode == 2) {
                // Mode 2: Sprint-Focused EBF (maximize completed depth on independent per-move clock)
                if (elapsed_ms >= static_cast<double>(hard_budget_ms) * 0.85) {
                    should_stop = true;
                } else if (depth >= 4 && iter_ms[depth - 1] >= 0.5) {
                    double ratio = iter_ms[depth] / iter_ms[depth - 1];
                    ratio = std::max(1.3, std::min(8.0, ratio));
                    double pred_next = iter_ms[depth] * ratio;
                    if (pred_next <= rem_ms * 1.35) {
                        should_stop = false;
                    } else if (elapsed_ms >= static_cast<double>(hard_budget_ms) * 0.60) {
                        double mult = stable_pv ? 2.5 : 3.5;
                        should_stop = (pred_next > rem_ms * mult);
                    }
                } else if (elapsed_ms >= static_cast<double>(hard_budget_ms) * 0.72) {
                    should_stop = true;
                }
            } else {
                // Mode 3: Strict Waste-Cutting EBF (minimizes aborted_node_fraction while sprinting finishable depths)
                if (elapsed_ms >= static_cast<double>(hard_budget_ms) * 0.82) {
                    should_stop = true;
                } else if (depth >= 4 && iter_ms[depth - 1] >= 0.5) {
                    double ratio = iter_ms[depth] / iter_ms[depth - 1];
                    ratio = std::max(1.3, std::min(8.0, ratio));
                    double pred_next = iter_ms[depth] * ratio;
                    if (pred_next <= rem_ms * 1.05) {
                        should_stop = false;
                    } else if (elapsed_ms >= static_cast<double>(hard_budget_ms) * 0.35) {
                        double mult = stable_pv ? 1.4 : 2.0;
                        should_stop = (pred_next > rem_ms * mult);
                    }
                } else if (elapsed_ms >= static_cast<double>(hard_budget_ms) * 0.55) {
                    should_stop = true;
                }
            }

            if (should_stop) {
                stop_reason = SearchStopReason::SOFT_BUDGET;
                break;
            }
        }
    }

    res.best_move       = best_move_overall;
    res.score           = static_cast<float>(best_score_overall);
    res.completed_depth = completed_depth;
    res.attempted_depth = attempted_depth;
    res.nodes           = ctx.nodes;
    res.exact_proven    = overall_exact_proven;
    fill_diag(stop_reason);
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
            cfg.use_tb_k4     = false;
            break;
        case Difficulty::MEDIUM:
            cfg.max_depth     = 3;
            cfg.time_limit_ms = std::min(time_limit_ms, 300);
            cfg.use_star2     = false;
            cfg.use_tt        = true;
            cfg.use_tb_1v1    = true;
            cfg.use_tb_2v1    = false;
            cfg.use_tb_k4     = false;
            break;
        case Difficulty::HARD:
            cfg.max_depth     = 5;
            cfg.time_limit_ms = std::min(time_limit_ms, 500);
            cfg.use_nnue      = nnue_is_loaded();
            cfg.use_star2     = true;
            cfg.use_tt        = true;
            cfg.use_tb_1v1    = true;
            cfg.use_tb_2v1    = false;
            cfg.use_tb_k4     = false;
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
            cfg.use_tb_k4     = true;
            cfg.use_opening_book = true;
            break;
    }
    return search_best_move(st, dice, cfg);
}

#ifndef _BOTZONE_ONLINE
void set_offline_mpc_sample_hook(MpcSampleHook hook, void* user) {
    g_mpc_sample_hook = hook;
    g_mpc_sample_user = user;
}
#endif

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

static char stop_reason_code(SearchStopReason r) {
    switch (r) {
        case SearchStopReason::SINGLE_MOVE:   return '1';
        case SearchStopReason::IMMEDIATE_WIN: return 'W';
        case SearchStopReason::ALL_TB_EXACT:  return 'T';
        case SearchStopReason::EXACT_PROVEN:  return 'P';
        case SearchStopReason::MAX_DEPTH:     return 'M';
        case SearchStopReason::SOFT_BUDGET:   return 'S';
        case SearchStopReason::HARD_TIMEOUT:  return 'H';
        case SearchStopReason::OPENING_BOOK:  return 'B';
        case SearchStopReason::NONE:
        default:                              return '?';
    }
}

std::string format_move_response_debug(Move m, const SearchResult& sr) {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    sq_to_bz(m.from, x0, y0);
    sq_to_bz(m.to, x1, y1);
    std::ostringstream oss;
    oss << "{\"response\":{\"x0\":" << x0
        << ",\"y0\":" << y0
        << ",\"x1\":" << x1
        << ",\"y1\":" << y1
        << "},\"debug\":\"d" << sr.completed_depth << "/" << sr.attempted_depth
        << " n" << (sr.nodes / 1000ULL) << "k "
        << static_cast<int>(sr.elapsed_ms + 0.5) << "ms "
        << stop_reason_code(sr.stop_reason)
        << (nnue_has_avx2_kernel() ? " avx2" : " sse2");
    if (sr.mpc_cutoffs > 0) {
        oss << " mpc" << (sr.mpc_cutoffs / 1000ULL) << "k";
    }
    oss << "\"}";
    return oss.str();
}

std::string handle_botzone_line(const std::string& json_line, uint64_t opening_seed,
                                int override_time_ms, bool emit_debug,
                                bool use_mpc, int mpc_preset) {
    BotzoneRequest req{};
    std::string err;
    if (!parse_botzone_input(json_line, req, err)) {
        return "{\"response\":{},\"debug\":\"" + err + "\"}";
    }

    if (req.phase == RequestPhase::LAYOUT) {
        // Warm up RaceTable, 2-way Chance TT, and 16 MB evalCache during the 2 s layout turn
        warmup_search_tables();
        int code = sample_opening_code(req.color, opening_seed);
        return format_layout_response(code);
    }

    SearchConfig cfg{};
    cfg.max_depth             = 16;
    cfg.time_limit_ms         = (override_time_ms > 0) ? override_time_ms : req.time_limit_ms;
    cfg.use_nnue              = nnue_is_loaded();
    cfg.use_star2             = true;
    cfg.use_per_piece         = true;
    cfg.use_tb_1v1            = true;
    cfg.use_tb_2v1            = true;
    cfg.use_tb_k4             = true;
    cfg.use_opening_book      = true;
    cfg.use_tt                = true;
    cfg.use_canon8_tt         = false;
    cfg.use_canon8_eval_cache = false;
    cfg.use_eval_cache        = true;
    cfg.use_mpc               = use_mpc;
    cfg.mpc_preset            = mpc_preset;
    cfg.mpc_margin_scale      = 1.0f;
    cfg.use_aspiration        = true;
    cfg.aspiration_delta      = 0.06f;
    cfg.use_root_pvs          = true;
    cfg.use_internal_pvs      = false;
    cfg.use_eval_cache_order  = true;
    cfg.use_history_order     = true;
    cfg.hard_budget_ms_1s     = 840;
    cfg.soft_cutoff_mode      = 3;

    SearchResult sr = search_best_move(req.state, req.dice, cfg);
    return emit_debug ? format_move_response_debug(sr.best_move, sr)
                      : format_move_response(sr.best_move);
}

} // namespace botzone
} // namespace ewn
// ---------- END src/botzone/protocol.cpp ----------

// ---------- BEGIN src/botzone/main_botzone.cpp ----------
int main(int argc, char** argv) {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);

#ifdef EWN_BOTZONE_SINGLE_TURN
    bool keep_running = false;
#else
    bool keep_running = true; // Default Keep-Running mode (Design2.md Section 4.2)
#endif
    int         override_time_ms = 0;
    bool        load_tb          = true;
    bool        load_book        = true;
    bool        use_mpc          = false; // Gated on Phase 4D 1,000-game 1.0s CRN verdict
    int         mpc_preset       = 1;     // Preset 1 = BAL_P005 (best in Phase 4D 200-pos benchmark)
#ifdef _BOTZONE_ONLINE
    bool        emit_debug       = true; // Compact Botzone Log telemetry (d6/7 n820k 612ms S avx2)
#else
    bool        emit_debug       = false;
#endif
    std::string tb_path;
    std::string book_path;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--single-turn") {
            keep_running = false;
        } else if (arg == "--keep-running") {
            keep_running = true;
        } else if (arg == "--no-tb") {
            load_tb = false;
        } else if (arg == "--no-book") {
            load_book = false;
        } else if (arg == "--debug") {
            emit_debug = true;
        } else if (arg == "--no-debug") {
            emit_debug = false;
        } else if (arg == "--mpc") {
            use_mpc = true;
        } else if (arg == "--no-mpc") {
            use_mpc = false;
        } else if (arg == "--mpc-preset" && i + 1 < argc) {
            mpc_preset = std::atoi(argv[++i]);
        } else if (arg == "--tb" && i + 1 < argc) {
            tb_path = argv[++i];
        } else if (arg == "--book" && i + 1 < argc) {
            book_path = argv[++i];
        } else if (arg == "--time-ms" && i + 1 < argc) {
            override_time_ms = std::atoi(argv[++i]);
        }
    }

    ewn::init_core();
    ewn::nnue_init_from_embedded();

    // Optional mmap k<=4 endgame tablebase (zero-error smooth fallback to embedded 1v1 when absent)
    if (load_tb) {
        bool ok = false;
        if (!tb_path.empty()) {
            ok = ewn::tb_k4_load(tb_path);
        } else {
            const char* k4_paths[] = {"data/tb_k4.bin", "/data/tb_k4.bin", "tb_k4.bin"};
            for (const char* p : k4_paths) {
                if (ewn::tb_k4_load(p)) {
                    ok = true;
                    break;
                }
            }
        }
        if (!ok) {
            ewn::tb_2v1_load("data/tb_2v1_u16.tb");
        }
    }

    // Optional k >= 10 deep opening book (zero-error smooth fallback to normal search when absent)
    if (load_book) {
        if (!book_path.empty()) {
            ewn::opening_book_load(book_path);
        } else {
            const char* bk_paths[] = {"data/opening_book.bin", "/data/opening_book.bin", "opening_book.bin"};
            for (const char* p : bk_paths) {
                if (ewn::opening_book_load(p)) break;
            }
        }
    }

    std::string line;
    if (keep_running) {
        while (std::getline(std::cin, line)) {
            if (line.empty()) continue;
            std::cout << ewn::botzone::handle_botzone_line(line, 0, override_time_ms, emit_debug, use_mpc, mpc_preset) << "\n"
                      << ">>>BOTZONE_REQUEST_KEEP_RUNNING<<<\n"
                      << std::flush;
        }
    } else {
        std::string input;
        while (std::getline(std::cin, line)) {
            if (!line.empty()) {
                input = line;
                break;
            }
        }
        if (!input.empty()) {
            std::cout << ewn::botzone::handle_botzone_line(input, 0, override_time_ms, emit_debug, use_mpc, mpc_preset) << "\n"
                      << std::flush;
        }
    }
    return 0;
}
// ---------- END src/botzone/main_botzone.cpp ----------

