#include "core/dice_table.h"

#include <algorithm>
#include <cstring>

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
