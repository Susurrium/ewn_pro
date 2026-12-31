#include "app/game_session.h"
#include "core/board.h"
#include "core/dice_table.h"
#include "core/opening.h"

#include <chrono>
#include <cstring>

namespace ewn {
namespace cli {

GameSession::GameSession() {
    init_core();
    clear_state(state);
    std::random_device rd;
    auto now = static_cast<uint64_t>(
        std::chrono::high_resolution_clock::now().time_since_epoch().count());
    rng.seed((static_cast<uint64_t>(rd()) << 32) ^ rd() ^ now);
}

bool GameSession::start_new_game(uint8_t human_s, Difficulty diff,
                                 const int red_layout[6], const int blue_layout[6],
                                 uint8_t first_side) {
    if (human_s != RED && human_s != BLUE) return false;
    if (first_side != RED && first_side != BLUE) return false;
    if (!setup_state(state, red_layout, blue_layout, first_side)) return false;

    human_side   = human_s;
    difficulty   = diff;
    has_rolled   = false;
    current_dice = 0;
    winner       = -1;
    initial_stm  = first_side;
    std::memcpy(init_red_layout, red_layout, sizeof(init_red_layout));
    std::memcpy(init_blue_layout, blue_layout, sizeof(init_blue_layout));
    has_initial_layouts = true;
    history.clear();
    phase = SessionPhase::NEED_ROLL;
    return true;
}

int GameSession::roll_dice(int forced_dice) {
    if (phase == SessionPhase::ROLLED_WAIT_MOVE && has_rolled) {
        return current_dice; // Dice is strictly frozen!
    }
    if (phase != SessionPhase::NEED_ROLL) {
        return 0;
    }

    if (forced_dice >= 1 && forced_dice <= 6) {
        current_dice = forced_dice;
    } else {
        // 舍弃不足六个的尾段，固定跨标准库的骰序。
        uint64_t value;
        do { value = rng(); } while (value >= UINT64_MAX - UINT64_MAX % 6);
        current_dice = int(value % 6) + 1;
    }
    has_rolled = true;
    phase = SessionPhase::ROLLED_WAIT_MOVE;
    return current_dice;
}

bool GameSession::pause_to_menu() {
    if (phase == SessionPhase::NEED_ROLL || phase == SessionPhase::ROLLED_WAIT_MOVE) {
        phase = SessionPhase::PAUSED_MENU;
        return true;
    }
    return false;
}

bool GameSession::resume_from_menu() {
    if (phase != SessionPhase::PAUSED_MENU) return false;
    phase = has_rolled ? SessionPhase::ROLLED_WAIT_MOVE : SessionPhase::NEED_ROLL;
    return true;
}

bool GameSession::apply_human_move_cli(int x1, int y1, int x2, int y2,
                                       MoveRecord& out_rec, std::string& err_reason) {
    if (phase != SessionPhase::ROLLED_WAIT_MOVE || !has_rolled) {
        err_reason = "当前不在等待走棋状态。";
        return false;
    }
    if (!cli_coords_valid(x1, y1)) {
        err_reason = "起点坐标超出棋盘范围（x 与 y 均必须在 1 到 5 之间）。";
        return false;
    }
    if (!cli_coords_valid(x2, y2)) {
        err_reason = "终点坐标超出棋盘范围（x 与 y 均必须在 1 到 5 之间）。";
        return false;
    }

    int from_sq = cli_to_sq(x1, y1);
    int to_sq   = cli_to_sq(x2, y2);
    Move m{0, 0, 0};
    if (!is_legal_move_squares(state, current_dice, from_sq, to_sq, m, err_reason)) {
        return false;
    }
    return apply_move(m, out_rec, err_reason);
}

bool GameSession::apply_move(Move m, MoveRecord& out_rec, std::string& err_reason) {
    if (phase != SessionPhase::ROLLED_WAIT_MOVE || !has_rolled) {
        err_reason = "当前不在等待走棋状态。";
        return false;
    }
    if (!is_legal_move(state, current_dice, m, err_reason)) {
        return false;
    }

    uint8_t mover = state.stm;
    int dice_used = current_dice;
    Undo u{};
    make_move(state, m, u);

    out_rec.ply      = static_cast<int>(history.size()) + 1;
    out_rec.side     = mover;
    out_rec.dice     = dice_used;
    out_rec.move     = m;
    out_rec.captured = u.captured;
    history.push_back(out_rec);

    // Clear rolled state for next turn
    has_rolled   = false;
    current_dice = 0;

    int w = check_winner(state);
    if (w >= 0) {
        winner = w;
        phase  = SessionPhase::GAME_OVER;
    } else {
        phase  = SessionPhase::NEED_ROLL;
    }
    return true;
}

} // namespace cli
} // namespace ewn
