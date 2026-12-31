#pragma once

#include "core/eval_nnue.h"
#include "core/types.h"
#include <string>
#include <vector>
#include <atomic>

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

SearchConfig difficulty_config(Difficulty diff, int time_limit_ms = 850);
#ifndef _BOTZONE_ONLINE
extern thread_local const std::atomic_bool* local_search_cancel;
#endif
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
