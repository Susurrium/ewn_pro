#include "core/search.h"
#include "core/board.h"
#include "core/dice_table.h"
#include "core/eval_heuristic.h"
#include "core/eval_nnue.h"
#include "core/nn_features_v2.h"
#include "core/opening_book.h"
#include "core/race_table.h"
#include "core/tb_1v1_embed.h"
#include "core/tb_common.h"
#include "core/tb_k4_reader.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <vector>

namespace ewn {

#ifndef _BOTZONE_ONLINE
thread_local const std::atomic_bool* local_search_cancel = nullptr;
#endif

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
#ifndef _BOTZONE_ONLINE
        if ((nodes & 255) == 1 && local_search_cancel && local_search_cancel->load(std::memory_order_relaxed))
            aborted = true;
#endif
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

SearchConfig difficulty_config(Difficulty diff, int time_limit_ms) {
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
    return cfg;
}

SearchResult search_by_difficulty(const State& st, int dice, Difficulty diff, int time_limit_ms) {
    return search_best_move(st, dice, difficulty_config(diff, time_limit_ms));
}

#ifndef _BOTZONE_ONLINE
void set_offline_mpc_sample_hook(MpcSampleHook hook, void* user) {
    g_mpc_sample_hook = hook;
    g_mpc_sample_user = user;
}
#endif

} // namespace ewn
