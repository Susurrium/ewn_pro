// Offline Exact 720x720 (Lossless 180x720 4-Group Symmetry) Opening Matrix & Nash Solver
// Phase 4A/4C upgraded version:
//   - Explicitly loads locked Student V2 NNUE (embedded default or --nnue <path>) + optional tb_k4
//   - Uses search_chance_window_exact with full SearchConfig (Per-Piece, Star2, strict_exact_depth_tt, MPC OFF)
//   - Strictly thread-isolated per-worker SearchTables (zero data races on TT / evalCache)
//   - Lossless 4-group Klein symmetry {I, M, R, MR} reduces 720x720 (518,400) -> 180x720 (129,600)
//     and verifies 0.0f exact symmetry error on random pairs before computing
//   - Saves full 720x720 float32 matrix + JSON metadata for downstream LP Nash solver (SciPy)

#include "core/board.h"
#include "core/dice_table.h"
#include "core/eval_nnue.h"
#include "core/opening.h"
#include "core/opening_book.h"
#include "core/search.h"
#include "core/tb_common.h"
#include "core/tb_k4_reader.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace ewn;

namespace {

// Main diagonal mirror: (r,c) <-> (c,r)
// Region indices: 0:(0,0), 1:(0,1), 2:(0,2), 3:(1,0), 4:(1,1), 5:(2,0)
int mirror_layout_code(int code) {
    int lay[6], mir[6];
    decode_layout_code(code, lay);
    mir[0] = lay[0];
    mir[1] = lay[3];
    mir[2] = lay[5];
    mir[3] = lay[1];
    mir[4] = lay[4];
    mir[5] = lay[2];
    return encode_layout_code(mir);
}

// Piece number reversal: p -> 7 - p (valid ONLY when applied simultaneously to BOTH Red and Blue!)
int reverse_layout_code(int code) {
    int lay[6], rev[6];
    decode_layout_code(code, lay);
    for (int i = 0; i < 6; ++i) rev[i] = 7 - lay[i];
    return encode_layout_code(rev);
}

int mirror_reverse_layout_code(int code) {
    return mirror_layout_code(reverse_layout_code(code));
}

float eval_opening_pair(int red_code, int blue_code, int depth,
                        const SearchConfig& cfg, const NNUENetwork* net,
                        SearchTables& tables) {
    int rl[6], bl[6];
    decode_layout_code(red_code, rl);
    decode_layout_code(blue_code, bl);
    State st{};
    setup_state(st, rl, bl, RED);
    return search_chance_window_exact(st, depth, 0.0f, 1.0f, cfg, true, net, nullptr, &tables);
}

struct EquilibriumResult {
    std::vector<double> red_dist;
    std::vector<double> blue_dist;
    double              game_val = 0.5;
    double              v_red    = 0.0; // min_j (p^T M)_j (Red guarantee)
    double              v_blue   = 1.0; // max_i (M q)_i   (Blue cap)
    double              gap      = 1.0; // v_blue - v_red
};

void compute_exploitability(const std::vector<float>& M, int N,
                            const std::vector<double>& p,
                            const std::vector<double>& q,
                            double& out_val, double& out_vred, double& out_vblue) {
    double val = 0.0;
    std::vector<double> col_pay(N, 0.0);
    double max_row = -1e9;
    for (int r = 0; r < N; ++r) {
        double row_pay = 0.0;
        const float* row = &M[static_cast<size_t>(r) * N];
        for (int b = 0; b < N; ++b) {
            double m = static_cast<double>(row[b]);
            row_pay += m * q[b];
            col_pay[b] += p[r] * m;
        }
        val += p[r] * row_pay;
        if (row_pay > max_row) max_row = row_pay;
    }
    double min_col = *std::min_element(col_pay.begin(), col_pay.end());
    out_val   = val;
    out_vred  = min_col;
    out_vblue = max_row;
}

EquilibriumResult solve_zero_sum_nash(const std::vector<float>& M, int N, int iters = 8000) {
    std::vector<double> wr(N, 1.0 / N);
    std::vector<double> wb(N, 1.0 / N);
    std::vector<double> avg_r(N, 0.0);
    std::vector<double> avg_b(N, 0.0);
    std::vector<double> pr(N, 0.0);
    std::vector<double> pb(N, 0.0);

    const double eta = std::sqrt(2.0 * std::log(static_cast<double>(N)) / static_cast<double>(iters)) * 1.5;

    for (int t = 1; t <= iters; ++t) {
        std::fill(pr.begin(), pr.end(), 0.0);
        std::fill(pb.begin(), pb.end(), 0.0);
        for (int r = 0; r < N; ++r) {
            double acc = 0.0;
            const float* row = &M[static_cast<size_t>(r) * N];
            for (int b = 0; b < N; ++b) {
                double m = static_cast<double>(row[b]);
                acc += m * wb[b];
                pb[b] += wr[r] * (1.0 - m);
            }
            pr[r] = acc;
        }

        double max_r = *std::max_element(pr.begin(), pr.end());
        double max_b = *std::max_element(pb.begin(), pb.end());
        double sum_r = 0.0, sum_b = 0.0;
        for (int i = 0; i < N; ++i) {
            wr[i] *= std::exp(eta * (pr[i] - max_r));
            wb[i] *= std::exp(eta * (pb[i] - max_b));
            sum_r += wr[i];
            sum_b += wb[i];
        }
        for (int i = 0; i < N; ++i) {
            wr[i] /= sum_r;
            wb[i] /= sum_b;
            avg_r[i] += wr[i];
            avg_b[i] += wb[i];
        }
    }

    for (int i = 0; i < N; ++i) {
        avg_r[i] /= iters;
        avg_b[i] /= iters;
    }

    EquilibriumResult res{};
    res.red_dist  = std::move(avg_r);
    res.blue_dist = std::move(avg_b);
    compute_exploitability(M, N, res.red_dist, res.blue_dist, res.game_val, res.v_red, res.v_blue);
    res.gap = res.v_blue - res.v_red;
    return res;
}

std::vector<int> parse_code_list(const std::string& spec) {
    std::vector<int> out;
    std::string text = spec;
    if (!spec.empty() && spec[0] == '@') {
        std::ifstream ifs(spec.substr(1));
        if (!ifs) {
            std::cerr << "[opening_opt] FATAL: cannot open code list file: " << spec.substr(1) << "\n";
            return {};
        }
        std::ostringstream oss;
        oss << ifs.rdbuf();
        text = oss.str();
    }
    for (char& ch : text) {
        if (ch == ',' || ch == ';' || ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
    }
    std::istringstream iss(text);
    int c = 0;
    while (iss >> c) {
        if (c >= 0 && c < 720) out.push_back(c);
    }
    return out;
}

} // namespace

int main(int argc, char** argv) {
    init_core();

    int         depth        = 4;
    int         top_k        = 6;
    int         threads      = std::max(1, static_cast<int>(std::thread::hardware_concurrency()));
    std::string nnue_path    = ""; // Empty => use embedded Student V2 weights
    std::string tb_path      = "data/tb_k4.bin";
    std::string out_matrix    = "";
    std::string red_list_arg  = "";
    std::string blue_list_arg = "";
    std::string build_book    = "";
    std::string ply2_red_arg  = "";
    std::string ply2_blue_arg = "";
    bool        verify_only   = false;
    bool        canon8_tt     = false;
    int         verify_pairs  = 32;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--depth" && i + 1 < argc) depth = std::stoi(argv[++i]);
        else if (a == "--top-k" && i + 1 < argc) top_k = std::stoi(argv[++i]);
        else if (a == "--threads" && i + 1 < argc) threads = std::stoi(argv[++i]);
        else if (a == "--nnue" && i + 1 < argc) nnue_path = argv[++i];
        else if (a == "--tb" && i + 1 < argc) tb_path = argv[++i];
        else if (a == "--out-matrix" && i + 1 < argc) out_matrix = argv[++i];
        else if (a == "--red-list" && i + 1 < argc) red_list_arg = argv[++i];
        else if (a == "--blue-list" && i + 1 < argc) blue_list_arg = argv[++i];
        else if (a == "--build-book" && i + 1 < argc) build_book = argv[++i];
        else if (a == "--ply2-red" && i + 1 < argc) ply2_red_arg = argv[++i];
        else if (a == "--ply2-blue" && i + 1 < argc) ply2_blue_arg = argv[++i];
        else if (a == "--canon8-tt") canon8_tt = true;
        else if (a == "--verify-only") verify_only = true;
        else if (a == "--verify-pairs" && i + 1 < argc) verify_pairs = std::stoi(argv[++i]);
    }

    // 1. Explicitly load NNUE (never silently fall back to heuristic!)
    NNUENetwork net{};
    std::string model_label;
    if (!nnue_path.empty()) {
        if (!nnue_load_file_into(nnue_path.c_str(), net)) {
            std::cerr << "[opening_opt] FATAL: failed to load NNUE file: " << nnue_path << "\n";
            return 1;
        }
        model_label = nnue_path;
    } else {
        if (!nnue_init_from_embedded()) {
            std::cerr << "[opening_opt] FATAL: failed to load embedded NNUE weights!\n";
            return 1;
        }
        net = nnue_global();
        model_label = "embedded_student_v2";
    }

    bool tb_loaded = false;
    if (!tb_path.empty()) {
        tb_loaded = tb_k4_load(tb_path);
    }

    SearchConfig cfg{};
    cfg.max_depth             = depth;
    cfg.time_limit_ms         = 0;
    cfg.use_nnue              = true;
    cfg.use_race_eval         = false;
    cfg.use_star2             = true;
    cfg.use_per_piece         = true;
    cfg.use_tb_1v1            = true;
    cfg.use_tb_2v1            = false;
    cfg.use_tb_k4             = tb_loaded;
    cfg.use_tt                = true;
    cfg.use_canon8_tt         = canon8_tt;
    cfg.use_canon8_eval_cache = false;
    cfg.use_eval_cache        = true;
    cfg.use_mpc               = false;
    cfg.strict_exact_depth_tt = true; // Strict exact fixed-depth semantics!

    std::cout << "[opening_opt] model=" << model_label
              << " (arch=" << static_cast<int>(net.arch)
              << ", h1=" << net.h1 << ", sparse=" << net.num_sparse << ")"
              << " tb_k4=" << (tb_loaded ? "loaded" : "none")
              << " depth=" << depth << " threads=" << threads
              << " canon8_tt=" << (canon8_tt ? "true" : "false")
              << " strict_exact_depth_tt=true mpc=false\n";

    // 2. Verify exact 4-group Klein symmetry {I, M, R, MR} on random pairs before running
    {
        SearchTables vtbl(16, 16);
        vtbl.warmup();
        std::mt19937_64 rng(20260401ULL);
        float max_sym_err = 0.0f;
        int v_depth = std::min(depth, 3);
        for (int i = 0; i < verify_pairs; ++i) {
            int rc = static_cast<int>(rng() % 720);
            int bc = static_cast<int>(rng() % 720);
            float v0  = eval_opening_pair(rc, bc, v_depth, cfg, &net, vtbl);
            float vm  = eval_opening_pair(mirror_layout_code(rc), mirror_layout_code(bc), v_depth, cfg, &net, vtbl);
            float vr  = eval_opening_pair(reverse_layout_code(rc), reverse_layout_code(bc), v_depth, cfg, &net, vtbl);
            float vmr = eval_opening_pair(mirror_reverse_layout_code(rc), mirror_reverse_layout_code(bc), v_depth, cfg, &net, vtbl);
            max_sym_err = std::max(max_sym_err, std::fabs(v0 - vm));
            max_sym_err = std::max(max_sym_err, std::fabs(v0 - vr));
            max_sym_err = std::max(max_sym_err, std::fabs(v0 - vmr));
        }
        std::cout << "[opening_opt] 4-group symmetry self-check (" << verify_pairs
                  << " pairs @ d=" << v_depth << "): max_err=" << std::scientific << max_sym_err
                  << std::defaultfloat << "\n";
        if (max_sym_err > 1e-6f) {
            std::cerr << "[opening_opt] FATAL: 4-group symmetry check failed!\n";
            return 2;
        }
        if (verify_only) {
            std::cout << "[opening_opt] --verify-only passed cleanly.\n";
            return 0;
        }
    }

    // 2a. Optional deep k>=10 opening book builder (--build-book <path>)
    if (!build_book.empty()) {
        std::vector<int> reds  = parse_code_list(red_list_arg);
        std::vector<int> blues = parse_code_list(blue_list_arg);
        std::vector<int> p2r   = parse_code_list(ply2_red_arg);
        std::vector<int> p2b   = parse_code_list(ply2_blue_arg);
        if (reds.empty() || blues.empty()) {
            std::cerr << "[opening_opt/book] FATAL: --red-list and --blue-list required for --build-book\n";
            return 6;
        }

        std::unordered_map<uint64_t, State> uniq;
        auto add_children_ply1 = [&](int rc, int bc) {
            int rl[6], bl[6];
            decode_layout_code(rc, rl);
            decode_layout_code(bc, bl);
            State st{};
            setup_state(st, rl, bl, RED);
            for (int p = 0; p < 6; ++p) {
                Move ms[3];
                int n = gen_piece_moves(st, p, ms);
                for (int i = 0; i < n; ++i) {
                    State ch = st;
                    Undo u;
                    make_move(ch, ms[i], u);
                    uint64_t k = compute_canon8_hash(ch);
                    uniq.emplace(k, ch);
                }
            }
        };
        auto add_children_ply2 = [&](int rc, int bc) {
            int rl[6], bl[6];
            decode_layout_code(rc, rl);
            decode_layout_code(bc, bl);
            State st{};
            setup_state(st, rl, bl, RED);
            for (int pr = 0; pr < 6; ++pr) {
                Move ms1[3];
                int n1 = gen_piece_moves(st, pr, ms1);
                for (int i = 0; i < n1; ++i) {
                    State ch1 = st;
                    Undo u1;
                    make_move(ch1, ms1[i], u1);
                    uniq.emplace(compute_canon8_hash(ch1), ch1);
                    for (int pb = 6; pb < 12; ++pb) {
                        if (!(ch1.mask[BLUE] & (1u << (pb - 6)))) continue;
                        Move ms2[3];
                        int n2 = gen_piece_moves(ch1, pb, ms2);
                        for (int j = 0; j < n2; ++j) {
                            State ch2 = ch1;
                            Undo u2;
                            make_move(ch2, ms2[j], u2);
                            uniq.emplace(compute_canon8_hash(ch2), ch2);
                        }
                    }
                }
            }
        };

        for (int r : reds) {
            for (int b : blues) add_children_ply1(r, b);
        }
        size_t ply1_count = uniq.size();
        for (int r : p2r) {
            for (int b : p2b) add_children_ply2(r, b);
        }

        std::vector<std::pair<uint64_t, State>> items;
        items.reserve(uniq.size());
        for (auto& kv : uniq) items.push_back(kv);
        std::sort(items.begin(), items.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });

        const uint32_t total = static_cast<uint32_t>(items.size());
        std::cout << "[opening_opt/book] Unique canon8 children: ply1=" << ply1_count
                  << " total=" << total << " | evaluating @ exact depth=" << depth
                  << " (root equiv d=" << (depth + 1) << ") on " << threads << " threads...\n" << std::flush;

        std::vector<uint64_t> sorted_keys(total);
        std::vector<uint16_t> vals_q(total, 0u);
        auto t0 = std::chrono::steady_clock::now();
        std::atomic<uint32_t> next_i{0};
        std::atomic<uint32_t> done_i{0};
        const uint32_t step = std::max<uint32_t>(1u, total / 20u);

        std::vector<std::thread> workers;
        workers.reserve(threads);
        for (int t = 0; t < threads; ++t) {
            workers.emplace_back([&]() {
                const uint32_t tbl_bits = (depth >= 6) ? 18u : 17u;
                SearchTables tbl(tbl_bits, tbl_bits);
                tbl.warmup();
                while (true) {
                    uint32_t idx = next_i.fetch_add(1, std::memory_order_relaxed);
                    if (idx >= total) break;
                    sorted_keys[idx] = items[idx].first;
                    float v = search_chance_window_exact(items[idx].second, depth, 0.0f, 1.0f,
                                                         cfg, true, &net, nullptr, &tbl);
                    vals_q[idx] = quantize_prob_u16(v);
                    uint32_t d = done_i.fetch_add(1, std::memory_order_relaxed) + 1;
                    if (d % step == 0 || d == total) {
                        double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                        std::cout << "[opening_opt/book] progress " << d << "/" << total
                                  << " (" << std::fixed << std::setprecision(1) << sec << "s)\n" << std::flush;
                    }
                }
            });
        }
        for (auto& w : workers) w.join();
        double elapsed_sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();

        if (!opening_book_save(build_book, depth, sorted_keys.data(), vals_q.data(), total)) {
            std::cerr << "[opening_opt/book] FATAL: failed to save opening book to " << build_book << "\n";
            return 7;
        }
        std::string meta_path = build_book + ".meta.json";
        std::ofstream mfs(meta_path);
        mfs << "{\n"
            << "  \"book_path\": \"" << build_book << "\",\n"
            << "  \"model\": \"" << model_label << "\",\n"
            << "  \"child_search_depth\": " << depth << ",\n"
            << "  \"root_equiv_depth\": " << (depth + 1) << ",\n"
            << "  \"entries\": " << total << ",\n"
            << "  \"ply1_entries\": " << ply1_count << ",\n"
            << "  \"tb_k4_loaded\": " << (tb_loaded ? "true" : "false") << ",\n"
            << "  \"strict_exact_depth_tt\": true,\n"
            << "  \"mpc\": false,\n"
            << "  \"elapsed_sec\": " << std::fixed << std::setprecision(2) << elapsed_sec << "\n"
            << "}\n";
        std::cout << "[opening_opt/book] Saved " << total << " entries (" << (24 + total * 10)
                  << " bytes) to " << build_book << " in " << elapsed_sec << "s.\n";
        return 0;
    }

    // 2b. Optional exact submatrix mode (--red-list and --blue-list) for Top-40 H64 d=5 / H128 d=4 cross-check
    if (!red_list_arg.empty() || !blue_list_arg.empty()) {
        std::vector<int> reds  = parse_code_list(red_list_arg);
        std::vector<int> blues = parse_code_list(blue_list_arg);
        if (reds.empty() || blues.empty()) {
            std::cerr << "[opening_opt] FATAL: both --red-list and --blue-list must be non-empty in subset mode!\n";
            return 5;
        }
        const int R = static_cast<int>(reds.size());
        const int B = static_cast<int>(blues.size());
        std::vector<float> Msub(static_cast<size_t>(R) * B, -1.0f);
        auto t0 = std::chrono::steady_clock::now();
        std::atomic<int> next_cell{0};
        std::atomic<int> done_cells{0};
        const int total_cells = R * B;
        const int report_step = std::max(1, total_cells / 20);
        std::vector<std::thread> workers;
        workers.reserve(threads);
        for (int t = 0; t < threads; ++t) {
            workers.emplace_back([&]() {
                // Larger per-thread table for d=5 cross-checks (17 bits TT = 6 MiB, 17 bits evalCache = 2 MiB)
                const uint32_t tbl_bits = (depth >= 5) ? 17u : 16u;
                SearchTables tbl(tbl_bits, tbl_bits);
                tbl.warmup();
                while (true) {
                    int idx = next_cell.fetch_add(1, std::memory_order_relaxed);
                    if (idx >= total_cells) break;
                    int r_i = idx / B;
                    int b_i = idx % B;
                    float v = eval_opening_pair(reds[r_i], blues[b_i], depth, cfg, &net, tbl);
                    Msub[static_cast<size_t>(idx)] = v;
                    int d = done_cells.fetch_add(1, std::memory_order_relaxed) + 1;
                    if (d % report_step == 0 || d == total_cells) {
                        double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                        std::cout << "[opening_opt/subset] progress " << d << "/" << total_cells
                                  << " (" << std::fixed << std::setprecision(1) << sec << "s)\n" << std::flush;
                    }
                }
            });
        }
        for (auto& w : workers) w.join();
        double elapsed_sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::cout << "[opening_opt/subset] Computed " << R << "x" << B << " = " << total_cells
                  << " exact matchups @ d=" << depth << " in "
                  << std::fixed << std::setprecision(2) << elapsed_sec << " s.\n";

        if (!out_matrix.empty()) {
            std::ofstream ofs(out_matrix, std::ios::binary);
            ofs.write(reinterpret_cast<const char*>(Msub.data()),
                      static_cast<std::streamsize>(Msub.size() * sizeof(float)));
            ofs.close();

            std::string meta_path = out_matrix + ".meta.json";
            std::ofstream mfs(meta_path);
            mfs << "{\n"
                << "  \"shape\": [" << R << ", " << B << "],\n"
                << "  \"dtype\": \"float32\",\n"
                << "  \"model\": \"" << model_label << "\",\n"
                << "  \"arch\": " << static_cast<int>(net.arch) << ",\n"
                << "  \"h1\": " << net.h1 << ",\n"
                << "  \"num_sparse\": " << net.num_sparse << ",\n"
                << "  \"depth\": " << depth << ",\n"
                << "  \"tb_k4_loaded\": " << (tb_loaded ? "true" : "false") << ",\n"
                << "  \"strict_exact_depth_tt\": true,\n"
                << "  \"mpc\": false,\n"
                << "  \"threads\": " << threads << ",\n"
                << "  \"elapsed_sec\": " << std::fixed << std::setprecision(2) << elapsed_sec << ",\n"
                << "  \"red_codes\": [";
            for (int i = 0; i < R; ++i) mfs << (i ? "," : "") << reds[i];
            mfs << "],\n  \"blue_codes\": [";
            for (int i = 0; i < B; ++i) mfs << (i ? "," : "") << blues[i];
            mfs << "]\n}\n";
            std::cout << "[opening_opt/subset] Saved " << R << "x" << B << " matrix to " << out_matrix
                      << " and metadata to " << meta_path << "\n";
        }
        return 0;
    }

    // 3. Collect the 180 exact 4-group orbit representatives of 0..719
    std::vector<int> orb_reps;
    orb_reps.reserve(180);
    for (int c = 0; c < 720; ++c) {
        int mc  = mirror_layout_code(c);
        int rc  = reverse_layout_code(c);
        int mrc = mirror_reverse_layout_code(c);
        if (c <= mc && c <= rc && c <= mrc) {
            orb_reps.push_back(c);
        }
    }
    if (orb_reps.size() != 180) {
        std::cerr << "[opening_opt] FATAL: expected 180 4-group orbits, got " << orb_reps.size() << "\n";
        return 3;
    }

    // Precompute symmetry maps for fast reconstruction
    int map_m[720], map_r[720], map_mr[720];
    for (int c = 0; c < 720; ++c) {
        map_m[c]  = mirror_layout_code(c);
        map_r[c]  = reverse_layout_code(c);
        map_mr[c] = mirror_reverse_layout_code(c);
    }

    // Full lossless 720x720 matrix (computed via 180x720 = 129,600 exact evaluations)
    std::vector<float> M720(720ULL * 720ULL, -1.0f);
    auto t0 = std::chrono::steady_clock::now();

    std::atomic<int> next_idx{0};
    std::atomic<int> done_rows{0};
    std::vector<std::thread> workers;
    workers.reserve(threads);

    for (int t = 0; t < threads; ++t) {
        workers.emplace_back([&]() {
            // Strictly per-thread SearchTables (3 MiB TT + 1 MiB evalCache) -> zero data races!
            SearchTables tbl(16, 16);
            tbl.warmup();
            while (true) {
                int idx = next_idx.fetch_add(1, std::memory_order_relaxed);
                if (idx >= 180) break;
                const int r0  = orb_reps[idx];
                const int rm  = map_m[r0];
                const int rr  = map_r[r0];
                const int rmr = map_mr[r0];

                for (int b = 0; b < 720; ++b) {
                    float v = eval_opening_pair(r0, b, depth, cfg, &net, tbl);
                    M720[static_cast<size_t>(r0)  * 720 + b]        = v;
                    M720[static_cast<size_t>(rm)  * 720 + map_m[b]] = v;
                    M720[static_cast<size_t>(rr)  * 720 + map_r[b]] = v;
                    M720[static_cast<size_t>(rmr) * 720 + map_mr[b]] = v;
                }
                int d = done_rows.fetch_add(1, std::memory_order_relaxed) + 1;
                if (d % 15 == 0 || d == 180) {
                    double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                    std::cout << "[opening_opt] progress " << d << "/180 orbits ("
                              << std::fixed << std::setprecision(1) << sec << "s)\n" << std::flush;
                }
            }
        });
    }
    for (auto& w : workers) w.join();

    double elapsed_sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    for (float v : M720) {
        if (v < 0.0f) {
            std::cerr << "[opening_opt] FATAL: unfilled cell detected in 720x720 matrix!\n";
            return 4;
        }
    }
    std::cout << "[opening_opt] Computed 180x720 = 129,600 exact matchups -> full 720x720 matrix in "
              << std::fixed << std::setprecision(2) << elapsed_sec << " s.\n";

    // Optional binary dump of full 720x720 float32 matrix + JSON metadata
    if (!out_matrix.empty()) {
        std::ofstream ofs(out_matrix, std::ios::binary);
        ofs.write(reinterpret_cast<const char*>(M720.data()),
                  static_cast<std::streamsize>(M720.size() * sizeof(float)));
        ofs.close();

        std::string meta_path = out_matrix + ".meta.json";
        std::ofstream mfs(meta_path);
        mfs << "{\n"
            << "  \"shape\": [720, 720],\n"
            << "  \"dtype\": \"float32\",\n"
            << "  \"model\": \"" << model_label << "\",\n"
            << "  \"arch\": " << static_cast<int>(net.arch) << ",\n"
            << "  \"h1\": " << net.h1 << ",\n"
            << "  \"num_sparse\": " << net.num_sparse << ",\n"
            << "  \"depth\": " << depth << ",\n"
            << "  \"tb_k4_loaded\": " << (tb_loaded ? "true" : "false") << ",\n"
            << "  \"strict_exact_depth_tt\": true,\n"
            << "  \"mpc\": false,\n"
            << "  \"threads\": " << threads << ",\n"
            << "  \"elapsed_sec\": " << std::fixed << std::setprecision(2) << elapsed_sec << "\n"
            << "}\n";
        std::cout << "[opening_opt] Saved 720x720 matrix to " << out_matrix
                  << " and metadata to " << meta_path << "\n";
    }

    // Build 360x360 diagonal-mirror symmetrized matrix M360 from exact M720
    std::vector<int> canon_codes;
    std::vector<int> mirror_codes;
    canon_codes.reserve(360);
    mirror_codes.reserve(360);
    for (int c = 0; c < 720; ++c) {
        int mc = map_m[c];
        if (c < mc) {
            canon_codes.push_back(c);
            mirror_codes.push_back(mc);
        }
    }
    const int N = static_cast<int>(canon_codes.size());
    std::vector<float> M360(static_cast<size_t>(N) * N, 0.5f);
    for (int r = 0; r < N; ++r) {
        int rc = canon_codes[r];
        for (int b = 0; b < N; ++b) {
            float v1 = M720[static_cast<size_t>(rc) * 720 + canon_codes[b]];
            float v2 = M720[static_cast<size_t>(rc) * 720 + mirror_codes[b]];
            M360[static_cast<size_t>(r) * N + b] = 0.5f * (v1 + v2);
        }
    }

    auto eq = solve_zero_sum_nash(M360, N, 8000);
    std::cout << "[opening_opt] 360x360 Hedge Nash Red winrate="
              << std::setprecision(4) << (eq.game_val * 100.0) << "% "
              << "(V_red=" << (eq.v_red * 100.0) << "%, V_blue=" << (eq.v_blue * 100.0)
              << "%, Gap=" << std::setprecision(5) << (eq.gap * 100.0) << "%)\n";

    auto print_pool = [&](const char* label, const std::vector<double>& dist, bool is_red) {
        std::vector<int> order(N);
        std::iota(order.begin(), order.end(), 0);
        std::sort(order.begin(), order.end(),
                  [&](int a, int b) { return dist[a] > dist[b]; });

        std::cout << "\n--- " << label << " Top-" << top_k << " Canonical (x2 mirror = "
                  << (2 * top_k) << " codes) ---\n";
        double top_sum = 0.0;
        for (int k = 0; k < std::min(top_k, N); ++k) top_sum += dist[order[k]];

        for (int k = 0; k < std::min(top_k, N); ++k) {
            int idx = order[k];
            int c = canon_codes[idx];
            int mc = mirror_codes[idx];
            int lay[6];
            decode_layout_code(c, lay);
            double w_half = (top_sum > 0.0) ? (dist[idx] / top_sum * 0.5) : (0.5 / top_k);

            double avg_vs_unif = 0.0;
            for (int j = 0; j < N; ++j) {
                double m = is_red ? M360[static_cast<size_t>(idx) * N + j]
                                  : (1.0 - M360[static_cast<size_t>(j) * N + idx]);
                avg_vs_unif += m;
            }
            avg_vs_unif /= N;

            std::cout << "  {" << std::setw(3) << c << ", " << std::fixed << std::setprecision(4)
                      << w_half << "f}, {" << std::setw(3) << mc << ", " << w_half << "f}, // {"
                      << lay[0] << "," << lay[1] << "," << lay[2] << ","
                      << lay[3] << "," << lay[4] << "," << lay[5] << "} "
                      << "nash_w=" << std::setprecision(3) << dist[idx]
                      << " avg_vs_unif=" << std::setprecision(2) << (avg_vs_unif * 100.0) << "%\n";
        }
    };

    print_pool("RED (first player)", eq.red_dist, true);
    print_pool("BLUE (second player)", eq.blue_dist, false);
    return 0;
}
