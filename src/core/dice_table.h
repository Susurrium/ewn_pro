#pragma once

#include "core/types.h"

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
