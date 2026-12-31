#pragma once

#include "core/types.h"
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace ewn {
namespace cli {

// 1-based CLI coordinates: x_cli = col + 1 (1..5), y_cli = row + 1 (1..5)
inline constexpr bool cli_coords_valid(int x_cli, int y_cli) {
    return x_cli >= 1 && x_cli <= BOARD_SIZE && y_cli >= 1 && y_cli <= BOARD_SIZE;
}

inline constexpr int cli_to_sq(int x_cli, int y_cli) {
    return make_sq(y_cli - 1, x_cli - 1);
}

inline constexpr void sq_to_cli(int sq, int& x_cli, int& y_cli) {
    x_cli = sq_col(sq) + 1;
    y_cli = sq_row(sq) + 1;
}

enum class SessionPhase {
    NO_GAME = 0,
    NEED_ROLL,
    ROLLED_WAIT_MOVE,
    PAUSED_MENU,
    SETUP,
    GAME_OVER
};

struct MoveRecord {
    int     ply      = 0;
    uint8_t side     = RED;
    int     dice     = 0;
    Move    move{0, 0, 0};
    int8_t  captured = -1; // -1 if none, 0..11 otherwise (including friendly)
};

struct GameSession {
    SessionPhase phase        = SessionPhase::NO_GAME;
    State        state{};
    uint8_t      human_side   = RED;
    Difficulty   difficulty   = Difficulty::ULTIMATE;
    bool         has_rolled   = false;
    int          current_dice = 0; // 1..6 when has_rolled == true, else 0
    int          winner       = -1;

    // Initial board info for full replay
    uint8_t      initial_stm = RED;
    int          init_red_layout[6]  = {1, 2, 3, 4, 5, 6};
    int          init_blue_layout[6] = {1, 2, 3, 4, 5, 6};
    bool         has_initial_layouts = false;

    std::vector<MoveRecord> history;
    std::mt19937_64         rng;

    GameSession();

    bool has_active_game() const {
        return phase == SessionPhase::NEED_ROLL || phase == SessionPhase::ROLLED_WAIT_MOVE ||
               phase == SessionPhase::PAUSED_MENU;
    }

    bool start_new_game(uint8_t human_s, Difficulty diff,
                        const int red_layout[6], const int blue_layout[6],
                        uint8_t first_side = RED);

    // Rolls a 1..6 die if phase == NEED_ROLL; returns frozen die if already rolled.
    // Pass forced_dice in [1,6] for deterministic testing; 0 uses RNG.
    int roll_dice(int forced_dice = 0);

    // Pause / resume preserving frozen dice and side-to-move
    bool pause_to_menu();
    bool resume_from_menu();

    // Attempts to apply a move specified in 1-based CLI coordinates (x1,y1)->(x2,y2).
    // On failure, state & frozen dice are completely preserved and err_reason is populated.
    bool apply_human_move_cli(int x1, int y1, int x2, int y2,
                              MoveRecord& out_rec, std::string& err_reason);

    // Applies an already-validated core Move (e.g. from AI)
    bool apply_move(Move m, MoveRecord& out_rec, std::string& err_reason);
};

} // namespace cli
} // namespace ewn
