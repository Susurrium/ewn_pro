#pragma once

#include "core/types.h"
#include <string>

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
