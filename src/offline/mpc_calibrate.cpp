#include "core/board.h"
#include "core/dice_table.h"
#include "core/eval_nnue.h"
#include "core/opening.h"
#include "core/search.h"
#include "core/tb_k4_reader.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

using namespace ewn;

namespace {

constexpr uint32_t MPC_DATA_MAGIC   = 0x43504D45u; // "EMPC"
constexpr uint32_t MPC_DATA_VERSION = 1u;

struct MpcDataHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t count;
    uint32_t record_bytes;
};

struct MpcNodeRecord {
    int8_t  pos[NUM_PIECES];
    uint8_t stm;
    uint8_t depth;
    uint8_t nr;
    uint8_t nb;
    uint8_t contact_flag;
    uint8_t topup_flag;
    uint8_t pad[2];
    float   alpha;
    float   beta;
    float   v_deep;
    float   v_d0;
    float   v_d1;
    float   v_d2;
    float   v_d3;
    float   v_d4;
    float   v_d5;
    float   v_d6;
};
static_assert(sizeof(MpcNodeRecord) == 60, "MpcNodeRecord must be 60 bytes");

struct RawSample {
    State   st;
    int     depth;
    float   alpha;
    float   beta;
    uint8_t topup_flag;
};

struct Pos200Rec {
    int8_t  pos[NUM_PIECES];
    uint8_t stm;
    uint8_t dice;
    uint8_t pad[2];
};
static_assert(sizeof(Pos200Rec) == 16, "Pos200Rec must be 16 bytes");

inline int k_to_bucket(int k) {
    if (k <= 7) return 0; // k in {6, 7}
    if (k <= 9) return 1; // k in {8, 9}
    return 2;             // k in {10, 11, 12}
}

inline int bucket_index(int depth, int k) {
    return (depth - 3) * 3 + k_to_bucket(k);
}

inline uint8_t has_enemy_contact(const State& st) {
    // True if any Red piece (r_r, c_r) and Blue piece (r_b, c_b) satisfy r_r <= r_b && c_r <= c_b
    for (int r = 0; r < PIECES_SIDE; ++r) {
        if (!((st.mask[RED] >> r) & 1)) continue;
        int rr = sq_row(st.pos[r]);
        int rc = sq_col(st.pos[r]);
        for (int b = 0; b < PIECES_SIDE; ++b) {
            if (!((st.mask[BLUE] >> b) & 1)) continue;
            int br = sq_row(st.pos[PIECES_SIDE + b]);
            int bc = sq_col(st.pos[PIECES_SIDE + b]);
            if (rr <= br && rc <= bc) return 1u;
        }
    }
    return 0u;
}

inline State rebuild_state(const int8_t pos[NUM_PIECES], uint8_t stm) {
    State st{};
    std::memset(st.board, -1, sizeof(st.board));
    st.mask[RED]  = 0;
    st.mask[BLUE] = 0;
    st.stm        = stm;
    for (int p = 0; p < NUM_PIECES; ++p) {
        st.pos[p] = pos[p];
        if (pos[p] >= 0 && pos[p] < NUM_SQUARES) {
            st.board[pos[p]] = static_cast<int8_t>(p);
            if (p < PIECES_SIDE) st.mask[RED]  |= static_cast<uint8_t>(1u << p);
            else                 st.mask[BLUE] |= static_cast<uint8_t>(1u << (p - PIECES_SIDE));
        }
    }
    st.hash = compute_hash(st);
    return st;
}

struct ThreadCollector {
    std::vector<RawSample> buckets[18];
    uint64_t               seen_counts[18]{};
    uint64_t               rng_state = 0x123456789ABCDEFULL;
    size_t                 per_thread_cap[18]{};

    inline uint64_t next_u64() {
        uint64_t x = rng_state;
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        rng_state = x;
        return x * 0x2545F4914F6CDD1DULL;
    }

    void on_node(const State& st, int depth, double alpha, double beta) {
        if (depth < 3 || depth > 8) return;
        const int k = popcount6(st.mask[0]) + popcount6(st.mask[1]);
        if (k < 6) return;
        // Skip trivial full-open nodes only? No: include both windowed and non-windowed nodes,
        // but prefer real pruned nodes (where alpha > 0 or beta < 1) since MPC only fires when bounded!
        if (alpha <= 1e-4 && beta >= 1.0 - 1e-4) return;

        const int b = bucket_index(depth, k);
        const size_t cap = per_thread_cap[b];
        if (cap == 0) return;

        uint64_t n = ++seen_counts[b];
        if (buckets[b].size() < cap) {
            buckets[b].push_back(RawSample{st, depth, static_cast<float>(alpha), static_cast<float>(beta), 0u});
        } else {
            uint64_t j = next_u64() % n;
            if (j < cap) {
                buckets[b][static_cast<size_t>(j)] =
                    RawSample{st, depth, static_cast<float>(alpha), static_cast<float>(beta), 0u};
            }
        }
    }
};

void sample_hook_trampoline(const State& st, int depth, double alpha, double beta, void* user) {
    reinterpret_cast<ThreadCollector*>(user)->on_node(st, depth, alpha, beta);
}

SearchConfig make_exact_1s_cfg(int time_ms) {
    SearchConfig cfg{};
    cfg.max_depth             = 16;
    cfg.time_limit_ms         = time_ms;
    cfg.use_nnue              = nnue_is_loaded();
    cfg.use_star2             = true;
    cfg.use_per_piece         = true;
    cfg.use_tb_1v1            = true;
    cfg.use_tb_2v1            = true;
    cfg.use_tb_k4             = true;
    cfg.use_opening_book      = false;
    cfg.use_tt                = true;
    cfg.use_canon8_tt         = false;
    cfg.use_canon8_eval_cache = false;
    cfg.use_eval_cache        = true;
    cfg.use_mpc               = false;
    cfg.strict_exact_depth_tt = false;
    cfg.use_aspiration        = true;
    cfg.aspiration_delta      = 0.06f;
    cfg.use_root_pvs          = true;
    cfg.use_internal_pvs      = false;
    cfg.use_eval_cache_order  = true;
    cfg.use_history_order     = true;
    cfg.hard_budget_ms_1s     = 840;
    cfg.soft_cutoff_mode      = 3;
    return cfg;
}

SearchConfig make_strict_exact_cfg() {
    SearchConfig cfg{};
    cfg.max_depth             = 16;
    cfg.time_limit_ms         = 0;
    cfg.use_nnue              = nnue_is_loaded();
    cfg.use_star2             = true;
    cfg.use_per_piece         = true;
    cfg.use_tb_1v1            = true;
    cfg.use_tb_2v1            = true;
    cfg.use_tb_k4             = true;
    cfg.use_opening_book      = false;
    cfg.use_tt                = true;
    cfg.use_canon8_tt         = false;
    cfg.use_canon8_eval_cache = false;
    cfg.use_eval_cache        = true;
    cfg.use_mpc               = false;
    cfg.strict_exact_depth_tt = true; // Strict exact depth TT isolation (Design2.md Section 4.1 & 4.2)
    cfg.use_aspiration        = false;
    cfg.use_root_pvs          = false;
    cfg.use_internal_pvs      = false;
    cfg.use_eval_cache_order  = true;
    cfg.use_history_order     = true;
    return cfg;
}

int run_collect(int num_games, int num_root_searches, int search_ms, int sample_threads,
                int label_threads, uint64_t seed, const int caps[18], const std::string& out_path) {
    auto t_start = std::chrono::steady_clock::now();
    std::cout << "[mpc_calibrate] Step 1: Generating " << num_games
              << " realistic games (H64 d=4 + TB4, seed=" << seed << ")...\n" << std::flush;

    struct RootPos {
        State st;
        int   dice;
    };

    // Play games in parallel to harvest diverse real midgame/opening root positions (k in [6..12])
    std::vector<std::vector<RootPos>> per_game_roots(num_games);
    std::atomic<int> game_idx{0};
    const int play_threads = std::min(label_threads, std::max(1, num_games));
    std::vector<std::thread> play_workers;
    for (int t = 0; t < play_threads; ++t) {
        play_workers.emplace_back([&, t]() {
            SearchTables tbl(17, 17);
            SearchConfig play_cfg = make_strict_exact_cfg();
            play_cfg.strict_exact_depth_tt = false;
            play_cfg.use_root_pvs = true;
            while (true) {
                int g = game_idx.fetch_add(1);
                if (g >= num_games) break;
                std::mt19937_64 rng(seed + static_cast<uint64_t>(g) * 0x9E3779B97F4A7C15ULL);
                int r_code = (g % 2 == 0) ? sample_opening_code(RED, rng()) : static_cast<int>(rng() % 720);
                int b_code = (g % 2 == 0) ? sample_opening_code(BLUE, rng()) : static_cast<int>(rng() % 720);
                int rl[6], bl[6];
                decode_layout_code(r_code, rl);
                decode_layout_code(b_code, bl);
                State st{};
                setup_state(st, rl, bl, RED);
                std::uniform_int_distribution<int> d6(1, 6);
                int ply = 0;
                while (check_winner(st) < 0 && ply < 180) {
                    int dice = d6(rng);
                    int k = popcount6(st.mask[0]) + popcount6(st.mask[1]);
                    if (k >= 6) {
                        Move mvs[6];
                        int cnt = gen_legal_moves(st, dice, mvs);
                        if (cnt > 1) {
                            per_game_roots[g].push_back(RootPos{st, dice});
                        }
                    }
                    tbl.new_generation();
                    Move best{};
                    // Mild exploration on first 2 plies to diversify early openings
                    if (ply < 2 && (rng() % 3 == 0)) {
                        Move mvs[6];
                        int cnt = gen_legal_moves(st, dice, mvs);
                        best = mvs[rng() % cnt];
                    } else {
                        search_root_exact(st, dice, 4, play_cfg, true, best, nullptr, nullptr, &tbl);
                    }
                    Undo u{};
                    make_move(st, best, u);
                    ++ply;
                }
            }
        });
    }
    for (auto& w : play_workers) w.join();

    // Stratify root positions across k=6..7, k=8..9, k=10..12
    std::vector<RootPos> roots_by_kb[3];
    for (auto& v : per_game_roots) {
        for (const auto& rp : v) {
            int k = popcount6(rp.st.mask[0]) + popcount6(rp.st.mask[1]);
            roots_by_kb[k_to_bucket(k)].push_back(rp);
        }
    }
    std::mt19937_64 shuf_rng(seed ^ 0xA5A5A5A5ULL);
    for (int kb = 0; kb < 3; ++kb) {
        std::shuffle(roots_by_kb[kb].begin(), roots_by_kb[kb].end(), shuf_rng);
    }

    // Balance root searches: 15% k=6..7, 35% k=8..9, 50% k=10..12
    // (k=6..7 visits ~100x more internal nodes per search than k=10..12)
    std::vector<RootPos> selected_roots;
    int quota[3] = {
        (num_root_searches * 15) / 100,
        (num_root_searches * 35) / 100,
        num_root_searches - (num_root_searches * 15) / 100 - (num_root_searches * 35) / 100
    };
    for (int kb = 0; kb < 3; ++kb) {
        int take = std::min(quota[kb], static_cast<int>(roots_by_kb[kb].size()));
        for (int i = 0; i < take; ++i) selected_roots.push_back(roots_by_kb[kb][i]);
    }
    std::shuffle(selected_roots.begin(), selected_roots.end(), shuf_rng);

    std::cout << "[mpc_calibrate] Harvested roots: k6-7=" << roots_by_kb[0].size()
              << ", k8-9=" << roots_by_kb[1].size()
              << ", k10-12=" << roots_by_kb[2].size()
              << " | Running " << selected_roots.size() << " real " << search_ms
              << "ms exact searches across " << sample_threads << " threads...\n" << std::flush;

    // Step 2: Run real 1.0s exact searches to harvest genuine internal Chance nodes
    std::vector<ThreadCollector> collectors(sample_threads);
    for (int t = 0; t < sample_threads; ++t) {
        collectors[t].rng_state = seed + 10007ULL * static_cast<uint64_t>(t + 1);
        for (int b = 0; b < 18; ++b) {
            if (caps[b] <= 0) {
                collectors[t].per_thread_cap[b] = 0;
            } else {
                // Oversample 2.5x per thread before global canon8 deduplication
                size_t raw = static_cast<size_t>((caps[b] * 5 + 2 * sample_threads - 1) / (2 * sample_threads));
                collectors[t].per_thread_cap[b] = std::max<size_t>(256, raw);
            }
        }
    }

    std::atomic<size_t> root_idx{0};
    std::vector<std::thread> sample_workers;
    for (int t = 0; t < sample_threads; ++t) {
        sample_workers.emplace_back([&, t]() {
            SearchTables tbl(19, 19); // 24 MiB TT + 8 MiB evalCache per sampler thread
            SearchConfig cfg = make_exact_1s_cfg(search_ms);
            set_offline_mpc_sample_hook(sample_hook_trampoline, &collectors[t]);
            while (true) {
                size_t i = root_idx.fetch_add(1);
                if (i >= selected_roots.size()) break;
                tbl.clear_tt();
                tbl.clear_eval_cache();
                search_best_move(selected_roots[i].st, selected_roots[i].dice, cfg, nullptr, &tbl);
            }
            set_offline_mpc_sample_hook(nullptr, nullptr);
        });
    }
    for (auto& w : sample_workers) w.join();

    // Merge & deduplicate per bucket by canon8 hash; top up deep buckets from real 1.0s
    // internal Chance nodes of the SAME k_bucket (tagged topup_flag=1) so every deep bucket
    // meets large-sample quantile calibration requirements while keeping native nodes identifiable.
    std::vector<RawSample> tasks;
    int bucket_native[18]{};
    int bucket_total[18]{};
    uint64_t bucket_seen_total[18]{};
    std::vector<RawSample> pool_by_kb[3];
    for (int b = 0; b < 18; ++b) {
        int kb = b % 3;
        for (int t = 0; t < sample_threads; ++t) {
            bucket_seen_total[b] += collectors[t].seen_counts[b];
            if (b < 6) { // d=3,4 real internal Chance nodes form rich pool for same k_bucket top-up
                pool_by_kb[kb].insert(pool_by_kb[kb].end(),
                                      collectors[t].buckets[b].begin(),
                                      collectors[t].buckets[b].end());
            }
        }
    }
    for (int kb = 0; kb < 3; ++kb) {
        std::shuffle(pool_by_kb[kb].begin(), pool_by_kb[kb].end(), shuf_rng);
    }

    for (int b = 0; b < 18; ++b) {
        int d = 3 + b / 3;
        int kb = b % 3;
        std::vector<RawSample> merged;
        for (int t = 0; t < sample_threads; ++t) {
            merged.insert(merged.end(), collectors[t].buckets[b].begin(), collectors[t].buckets[b].end());
        }
        std::shuffle(merged.begin(), merged.end(), shuf_rng);
        std::unordered_set<uint64_t> seen_h;
        seen_h.reserve(static_cast<size_t>(caps[b]) * 2 + 16);
        int taken = 0;
        for (const auto& s : merged) {
            if (taken >= caps[b]) break;
            uint64_t ch = compute_canon8_hash(s.st);
            if (seen_h.insert(ch).second) {
                tasks.push_back(s);
                ++taken;
            }
        }
        bucket_native[b] = taken;
        if (taken < caps[b]) {
            for (const auto& s : pool_by_kb[kb]) {
                if (taken >= caps[b]) break;
                uint64_t ch = compute_canon8_hash(s.st);
                if (seen_h.insert(ch).second) {
                    RawSample ts = s;
                    ts.depth      = d;
                    ts.topup_flag = 1u;
                    tasks.push_back(ts);
                    ++taken;
                }
            }
        }
        bucket_total[b] = taken;
    }

    auto t_s2 = std::chrono::steady_clock::now();
    double s2_sec = std::chrono::duration<double>(t_s2 - t_start).count();
    std::cout << "[mpc_calibrate] Step 2 done in " << std::fixed << std::setprecision(1) << s2_sec
              << "s. Harvested unique internal Chance nodes (total=" << tasks.size() << "):\n";
    const char* kb_names[3] = {"k6-7", "k8-9", "k10-12"};
    for (int d = 3; d <= 8; ++d) {
        std::cout << "  d=" << d << ": ";
        for (int kb = 0; kb < 3; ++kb) {
            int b = (d - 3) * 3 + kb;
            std::cout << kb_names[kb] << "=" << bucket_total[b]
                      << "(nat=" << bucket_native[b] << ",seen=" << bucket_seen_total[b] << ")  ";
        }
        std::cout << "\n";
    }
    std::cout << std::flush;

    // Shuffle tasks so heavy d=6/7/8 nodes are evenly distributed across threads!
    std::shuffle(tasks.begin(), tasks.end(), shuf_rng);

    // Step 3: Exact Ground-Truth Labeling (strict_exact_depth_tt=true, use_mpc=false, full window [0,1])
    std::cout << "[mpc_calibrate] Step 3: Exact labeling " << tasks.size()
              << " nodes across " << label_threads << " threads (strict_exact_depth_tt=true)...\n"
              << std::flush;
    auto t_lbl0 = std::chrono::steady_clock::now();

    std::vector<MpcNodeRecord> records(tasks.size());
    std::atomic<size_t> next_task{0};
    std::atomic<size_t> done_cnt{0};
    std::mutex print_mtx;

    std::vector<std::thread> lbl_workers;
    for (int t = 0; t < label_threads; ++t) {
        lbl_workers.emplace_back([&]() {
            SearchTables tbl(18, 18); // 12 MiB TT + 4 MiB evalCache per worker
            SearchConfig exact_cfg = make_strict_exact_cfg();

            while (true) {
                size_t i = next_task.fetch_add(1);
                if (i >= tasks.size()) break;

                const RawSample& rs = tasks[i];
                const int d = rs.depth;

                // Isolated fresh TT generation per node, strict exact depth matching
                tbl.new_generation();

                float v_deep = search_chance_window_exact(rs.st, d, 0.0f, 1.0f, exact_cfg, true, nullptr, nullptr, &tbl);
                float v_d0   = search_chance_window_exact(rs.st, 0, 0.0f, 1.0f, exact_cfg, true, nullptr, nullptr, &tbl);
                float v_d1   = search_chance_window_exact(rs.st, 1, 0.0f, 1.0f, exact_cfg, true, nullptr, nullptr, &tbl);
                float v_d2   = search_chance_window_exact(rs.st, 2, 0.0f, 1.0f, exact_cfg, true, nullptr, nullptr, &tbl);
                float v_d3   = (d > 3) ? search_chance_window_exact(rs.st, 3, 0.0f, 1.0f, exact_cfg, true, nullptr, nullptr, &tbl) : -1.0f;
                float v_d4   = (d > 4) ? search_chance_window_exact(rs.st, 4, 0.0f, 1.0f, exact_cfg, true, nullptr, nullptr, &tbl) : -1.0f;
                float v_d5   = (d > 5) ? search_chance_window_exact(rs.st, 5, 0.0f, 1.0f, exact_cfg, true, nullptr, nullptr, &tbl) : -1.0f;
                float v_d6   = (d > 6) ? search_chance_window_exact(rs.st, 6, 0.0f, 1.0f, exact_cfg, true, nullptr, nullptr, &tbl) : -1.0f;

                MpcNodeRecord rec{};
                std::memcpy(rec.pos, rs.st.pos, NUM_PIECES);
                rec.stm          = rs.st.stm;
                rec.depth        = static_cast<uint8_t>(d);
                rec.nr           = static_cast<uint8_t>(popcount6(rs.st.mask[RED]));
                rec.nb           = static_cast<uint8_t>(popcount6(rs.st.mask[BLUE]));
                rec.contact_flag = has_enemy_contact(rs.st);
                rec.topup_flag   = rs.topup_flag;
                rec.alpha        = rs.alpha;
                rec.beta         = rs.beta;
                rec.v_deep       = v_deep;
                rec.v_d0         = v_d0;
                rec.v_d1         = v_d1;
                rec.v_d2         = v_d2;
                rec.v_d3         = v_d3;
                rec.v_d4         = v_d4;
                rec.v_d5         = v_d5;
                rec.v_d6         = v_d6;
                records[i] = rec;

                size_t done = done_cnt.fetch_add(1) + 1;
                if (done % 5000 == 0 || done == tasks.size()) {
                    std::lock_guard<std::mutex> lk(print_mtx);
                    double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_lbl0).count();
                    double rate = done / std::max(1e-6, el);
                    double eta = (tasks.size() - done) / std::max(1e-6, rate);
                    std::cout << "  [label] " << done << "/" << tasks.size()
                              << " (" << std::fixed << std::setprecision(1) << el << "s, "
                              << std::setprecision(0) << rate << " nodes/s, ETA "
                              << std::setprecision(1) << eta << "s)\n" << std::flush;
                }
            }
        });
    }
    for (auto& w : lbl_workers) w.join();

    // Write binary output
    std::ofstream ofs(out_path, std::ios::binary);
    if (!ofs) {
        std::cerr << "[mpc_calibrate] ERROR: Failed to open output file: " << out_path << "\n";
        return 1;
    }
    MpcDataHeader hdr{MPC_DATA_MAGIC, MPC_DATA_VERSION, static_cast<uint32_t>(records.size()),
                      static_cast<uint32_t>(sizeof(MpcNodeRecord))};
    ofs.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
    if (!records.empty()) {
        ofs.write(reinterpret_cast<const char*>(records.data()),
                  static_cast<std::streamsize>(records.size() * sizeof(MpcNodeRecord)));
    }
    ofs.close();

    double tot_sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start).count();
    std::cout << "[mpc_calibrate] Saved " << records.size() << " exact-labeled nodes ("
              << (sizeof(hdr) + records.size() * sizeof(MpcNodeRecord)) / 1024.0
              << " KB) to " << out_path << " in " << std::fixed << std::setprecision(1)
              << tot_sec << "s total.\n";
    return 0;
}

int run_bench_200pos(const std::string& pos_path, int fixed_depth, int time_ms, bool mpc_on,
                     int mpc_preset, float mpc_scale) {
    std::ifstream ifs(pos_path, std::ios::binary);
    if (!ifs) {
        std::cerr << "[mpc_calibrate] ERROR: Cannot open " << pos_path << "\n";
        return 1;
    }
    std::vector<Pos200Rec> recs;
    Pos200Rec r{};
    while (ifs.read(reinterpret_cast<char*>(&r), sizeof(r))) {
        recs.push_back(r);
    }
    if (recs.empty()) {
        std::cerr << "[mpc_calibrate] ERROR: Empty pos file " << pos_path << "\n";
        return 1;
    }

    SearchTables tbl(20, 20);
    SearchConfig cfg = make_exact_1s_cfg(time_ms);
    cfg.use_mpc          = mpc_on;
    cfg.mpc_preset       = mpc_preset;
    cfg.mpc_margin_scale = mpc_scale;
    if (fixed_depth > 0) {
        cfg.max_depth     = fixed_depth;
        cfg.time_limit_ms = 0;
    }

    // Also run exact reference for fixed-depth decision accuracy & proven-win audit
    SearchTables tbl_ref(20, 20);
    SearchConfig cfg_ref = make_strict_exact_cfg();

    struct BucketStat {
        int      count          = 0;
        int      nontrivial     = 0;
        double   sum_depth      = 0.0;
        uint64_t nodes          = 0;
        uint64_t aborted_nodes  = 0;
        uint64_t mpc_probes     = 0;
        uint64_t mpc_cutoffs    = 0;
        double   sum_ms         = 0.0;
        int      hard_timeouts  = 0;
    };
    BucketStat bs[4]{}; // 0: k<=5, 1: k=6..7, 2: k=8..9, 3: k=10..12

    int decision_diff = 0;
    int proven_win_ref = 0;
    int proven_win_lost = 0;
    int blunder_02 = 0;
    int blunder_05 = 0;
    double sum_regret = 0.0;
    double max_regret = 0.0;

    auto t0 = std::chrono::steady_clock::now();
    for (size_t idx = 0; idx < recs.size(); ++idx) {
        State st = rebuild_state(recs[idx].pos, recs[idx].stm);
        int dice = recs[idx].dice;
        int k = popcount6(st.mask[0]) + popcount6(st.mask[1]);
        int b = (k <= 5) ? 0 : (k <= 7 ? 1 : (k <= 9 ? 2 : 3));

        tbl.clear_tt();
        tbl.clear_eval_cache();
        SearchResult sr = search_best_move(st, dice, cfg, nullptr, &tbl);

        bs[b].count++;
        bs[b].nodes += sr.nodes;
        bs[b].aborted_nodes += sr.aborted_nodes;
        bs[b].mpc_probes += sr.mpc_probes;
        bs[b].mpc_cutoffs += sr.mpc_cutoffs;
        bs[b].sum_ms += sr.elapsed_ms;
        if (sr.stop_reason == SearchStopReason::HARD_TIMEOUT) bs[b].hard_timeouts++;
        bool trivial = (sr.stop_reason == SearchStopReason::SINGLE_MOVE ||
                        sr.stop_reason == SearchStopReason::IMMEDIATE_WIN ||
                        sr.stop_reason == SearchStopReason::ALL_TB_EXACT);
        if (!trivial) {
            bs[b].nontrivial++;
            bs[b].sum_depth += sr.completed_depth;
        }

        if (fixed_depth > 0 && mpc_on && !trivial) {
            // Evaluate exact regret at fixed_depth for all legal root moves
            Move mvs[6];
            int cnt = gen_legal_moves(st, dice, mvs);
            double best_q = -1.0;
            double chosen_q = -1.0;
            tbl_ref.clear_tt();
            tbl_ref.clear_eval_cache();
            for (int i = 0; i < cnt; ++i) {
                State tmp = st;
                Undo u{};
                make_move(tmp, mvs[i], u);
                double q = 1.0 - static_cast<double>(
                    search_chance_window_exact(tmp, fixed_depth - 1, 0.0f, 1.0f, cfg_ref, true, nullptr, nullptr, &tbl_ref));
                if (q > best_q) best_q = q;
                if (mvs[i] == sr.best_move) chosen_q = q;
            }
            double reg = std::max(0.0, best_q - chosen_q);
            sum_regret += reg;
            if (reg > max_regret) max_regret = reg;
            if (reg > 1e-6) decision_diff++;
            if (reg > 0.02) blunder_02++;
            if (reg > 0.05) blunder_05++;
            if (best_q >= 1.0 - 1e-9) {
                proven_win_ref++;
                if (chosen_q < 1.0 - 1e-9) proven_win_lost++;
            }
        }
    }
    double total_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

    uint64_t tot_nodes = 0, tot_abort = 0, tot_mp_p = 0, tot_mp_c = 0;
    int tot_nt = 0, tot_ht = 0;
    double tot_depth = 0.0, tot_search_ms = 0.0;
    int k612_nt = 0;
    double k612_depth = 0.0;
    uint64_t k612_nodes = 0;
    for (int b = 0; b < 4; ++b) {
        tot_nodes     += bs[b].nodes;
        tot_abort     += bs[b].aborted_nodes;
        tot_mp_p      += bs[b].mpc_probes;
        tot_mp_c      += bs[b].mpc_cutoffs;
        tot_nt        += bs[b].nontrivial;
        tot_ht        += bs[b].hard_timeouts;
        tot_depth     += bs[b].sum_depth;
        tot_search_ms += bs[b].sum_ms;
        if (b >= 1) {
            k612_nt    += bs[b].nontrivial;
            k612_depth += bs[b].sum_depth;
            k612_nodes += bs[b].nodes;
        }
    }

    const char* bnames[4] = {"k<=5", "k=6..7", "k=8..9", "k=10..12"};
    std::cout << "=== Bench 200pos (fixed_depth=" << fixed_depth
              << ", time_ms=" << time_ms << ", mpc=" << (mpc_on ? "ON" : "OFF")
              << ", preset=" << mpc_preset << ", scale=" << std::fixed << std::setprecision(2) << mpc_scale << ") ===\n";
    std::cout << "  Total nodes=" << tot_nodes
              << " | k6..12 nodes=" << k612_nodes
              << " | search_ms=" << std::fixed << std::setprecision(1) << tot_search_ms
              << " (wall " << total_ms << "ms)"
              << " | NPS=" << std::setprecision(0) << (tot_nodes / std::max(1e-6, tot_search_ms / 1000.0))
              << " | NT avg_d=" << std::setprecision(3) << (tot_depth / std::max(1, tot_nt))
              << " | k6..12 NT avg_d=" << (k612_depth / std::max(1, k612_nt))
              << " | abort_frac=" << std::setprecision(4) << (static_cast<double>(tot_abort) / std::max<uint64_t>(1, tot_nodes))
              << " | hard_to=" << tot_ht
              << " | mpc=" << tot_mp_c << "/" << tot_mp_p
              << " (" << std::setprecision(1) << (100.0 * tot_mp_c / std::max<uint64_t>(1, tot_mp_p)) << "%)\n";
    for (int b = 0; b < 4; ++b) {
        std::cout << "    " << std::setw(8) << bnames[b]
                  << ": n=" << std::setw(3) << bs[b].count
                  << " nt=" << std::setw(3) << bs[b].nontrivial
                  << " avg_d=" << std::fixed << std::setprecision(2) << (bs[b].sum_depth / std::max(1, bs[b].nontrivial))
                  << " nodes=" << std::setw(10) << bs[b].nodes
                  << " avg_ms=" << std::setprecision(1) << (bs[b].sum_ms / std::max(1, bs[b].count))
                  << " abort%=" << std::setprecision(1) << (100.0 * bs[b].aborted_nodes / std::max<uint64_t>(1, bs[b].nodes))
                  << "%\n";
    }
    if (fixed_depth > 0 && mpc_on) {
        std::cout << "  Exact Regret Audit (vs exact d=" << fixed_depth << "):\n"
                  << "    decision_diff=" << decision_diff << "/" << tot_nt
                  << " (" << std::setprecision(2) << (100.0 * decision_diff / std::max(1, tot_nt)) << "%)"
                  << " | mean_regret=" << std::setprecision(6) << (sum_regret / std::max(1, tot_nt))
                  << " | max_regret=" << max_regret
                  << " | >0.02=" << blunder_02
                  << " | >0.05=" << blunder_05
                  << " | proven_win_lost=" << proven_win_lost << "/" << proven_win_ref << "\n";
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    init_core();
    nnue_init_from_embedded();

    std::string mode = "collect";
    std::string tb_path = "data/tb_k4.bin";
    std::string out_path = "work/datasets/mpc_calib_nodes.bin";
    std::string pos_path = "work/datasets/phase4b_200pos.bin";
    int num_games = 120;
    int num_root_searches = 320;
    int search_ms = 1000;
    int sample_threads = 8;
    int label_threads = 24;
    uint64_t seed = 20264401ULL;

    int cap_d3 = 12000;
    int cap_d4 = 12000;
    int cap_d5 = 11000;
    int cap_d6_lo = 10500;
    int cap_d6_mid = 10500;
    int cap_d6_hi = 4000;
    int cap_d7_lo = 10500; // k=6..7
    int cap_d7_mid = 2500; // k=8..9
    int cap_d7_hi = 400;   // k=10..12
    int cap_d8_lo = 3000;  // k=6..7
    int cap_d8_mid = 300;  // k=8..9
    int cap_d8_hi = 0;     // k=10..12

    int bench_depth = 0;
    int bench_time_ms = 1000;
    bool bench_mpc = false;
    int mpc_preset = 0;
    float mpc_scale = 1.0f;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--collect") mode = "collect";
        else if (a == "--bench-200pos") mode = "bench200";
        else if (a == "--tb" && i + 1 < argc) tb_path = argv[++i];
        else if (a == "--out" && i + 1 < argc) out_path = argv[++i];
        else if (a == "--pos" && i + 1 < argc) pos_path = argv[++i];
        else if (a == "--games" && i + 1 < argc) num_games = std::atoi(argv[++i]);
        else if (a == "--roots" && i + 1 < argc) num_root_searches = std::atoi(argv[++i]);
        else if (a == "--search-ms" && i + 1 < argc) search_ms = std::atoi(argv[++i]);
        else if (a == "--sample-threads" && i + 1 < argc) sample_threads = std::atoi(argv[++i]);
        else if (a == "--threads" && i + 1 < argc) label_threads = std::atoi(argv[++i]);
        else if (a == "--seed" && i + 1 < argc) seed = std::stoull(argv[++i]);
        else if (a == "--cap-d3" && i + 1 < argc) cap_d3 = std::atoi(argv[++i]);
        else if (a == "--cap-d4" && i + 1 < argc) cap_d4 = std::atoi(argv[++i]);
        else if (a == "--cap-d5" && i + 1 < argc) cap_d5 = std::atoi(argv[++i]);
        else if (a == "--cap-d6" && i + 1 < argc) { int v = std::atoi(argv[++i]); cap_d6_lo = cap_d6_mid = cap_d6_hi = v; }
        else if (a == "--cap-d6-lo" && i + 1 < argc) cap_d6_lo = std::atoi(argv[++i]);
        else if (a == "--cap-d6-mid" && i + 1 < argc) cap_d6_mid = std::atoi(argv[++i]);
        else if (a == "--cap-d6-hi" && i + 1 < argc) cap_d6_hi = std::atoi(argv[++i]);
        else if (a == "--cap-d7-lo" && i + 1 < argc) cap_d7_lo = std::atoi(argv[++i]);
        else if (a == "--cap-d7-mid" && i + 1 < argc) cap_d7_mid = std::atoi(argv[++i]);
        else if (a == "--cap-d7-hi" && i + 1 < argc) cap_d7_hi = std::atoi(argv[++i]);
        else if (a == "--cap-d8-lo" && i + 1 < argc) cap_d8_lo = std::atoi(argv[++i]);
        else if (a == "--cap-d8-mid" && i + 1 < argc) cap_d8_mid = std::atoi(argv[++i]);
        else if (a == "--cap-d8-hi" && i + 1 < argc) cap_d8_hi = std::atoi(argv[++i]);
        else if (a == "--depth" && i + 1 < argc) bench_depth = std::atoi(argv[++i]);
        else if (a == "--time-ms" && i + 1 < argc) bench_time_ms = std::atoi(argv[++i]);
        else if (a == "--mpc") bench_mpc = true;
        else if (a == "--no-mpc") bench_mpc = false;
        else if (a == "--mpc-preset" && i + 1 < argc) mpc_preset = std::atoi(argv[++i]);
        else if (a == "--mpc-scale" && i + 1 < argc) mpc_scale = static_cast<float>(std::atof(argv[++i]));
    }

    if (!tb_path.empty() && tb_path != "none") {
        if (tb_k4_load(tb_path)) {
            std::cout << "[mpc_calibrate] Loaded TB4: " << tb_path << "\n";
        } else {
            std::cerr << "[mpc_calibrate] WARNING: Failed to load TB4: " << tb_path << "\n";
        }
    }

    if (mode == "bench200") {
        return run_bench_200pos(pos_path, bench_depth, bench_time_ms, bench_mpc, mpc_preset, mpc_scale);
    }

    int caps[18] = {
        cap_d3,    cap_d3,     cap_d3,
        cap_d4,    cap_d4,     cap_d4,
        cap_d5,    cap_d5,     cap_d5,
        cap_d6_lo, cap_d6_mid, cap_d6_hi,
        cap_d7_lo, cap_d7_mid, cap_d7_hi,
        cap_d8_lo, cap_d8_mid, cap_d8_hi
    };
    return run_collect(num_games, num_root_searches, search_ms, sample_threads, label_threads, seed, caps, out_path);
}
