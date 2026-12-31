#include "core/opening.h"

#include <chrono>
#include <random>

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
