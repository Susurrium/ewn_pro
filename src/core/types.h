#pragma once

#include <cstdint>
#include <cstddef>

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
