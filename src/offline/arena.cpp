#include "core/board.h"
#include "core/dice_table.h"
#include "core/eval_heuristic.h"
#include "core/eval_nnue.h"
#include "core/opening.h"
#include "core/search.h"

#include <chrono>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <random>
#include <string>
#include <vector>

using namespace ewn;

namespace {

struct EngineSpec {
    std::string  name;
    SearchConfig cfg;
    NNUENetwork  net{};
    bool         has_net     = false;
    bool         random_move = false;
};

Move select_move(const State& st, int dice, const EngineSpec& spec, std::mt19937_64& rng,
                 uint64_t& total_nodes, double& total_ms, int& total_depth, int& move_cnt) {
    if (spec.random_move) {
        Move moves[6];
        int cnt = gen_legal_moves(st, dice, moves);
        std::uniform_int_distribution<int> dist(0, cnt - 1);
        ++move_cnt;
        return moves[dist(rng)];
    }
    SearchResult r = search_best_move(st, dice, spec.cfg, spec.has_net ? &spec.net : nullptr);
    total_nodes += r.nodes;
    total_ms    += r.elapsed_ms;
    total_depth += r.completed_depth;
    ++move_cnt;
    return r.best_move;
}

void play_crn_pair(const EngineSpec& A, const EngineSpec& B, uint64_t seed,
                   int& a_wins, int& b_wins,
                   uint64_t& a_nodes, double& a_ms, int& a_depth, int& a_moves,
                   uint64_t& b_nodes, double& b_ms, int& b_depth, int& b_moves) {
    std::mt19937_64 rng(seed);
    int code_red  = static_cast<int>(rng() % 720);
    int code_blue = static_cast<int>(rng() % 720);
    int red_lay[6], blue_lay[6];
    decode_layout_code(code_red, red_lay);
    decode_layout_code(code_blue, blue_lay);

    std::vector<int> dice_seq(256);
    std::uniform_int_distribution<int> d6(1, 6);
    for (int& d : dice_seq) d = d6(rng);

    for (int swap = 0; swap < 2; ++swap) {
        State st;
        setup_state(st, red_lay, blue_lay, RED);
        clear_search_tt();

        int ply = 0;
        while (check_winner(st) < 0 && ply < 250) {
            int dice = dice_seq[ply % dice_seq.size()];
            bool a_turn = (swap == 0) ? (st.stm == RED) : (st.stm == BLUE);
            // Clear TT between turns when two different eval engines play on same process!
            clear_search_tt();
            Move m = a_turn
                         ? select_move(st, dice, A, rng, a_nodes, a_ms, a_depth, a_moves)
                         : select_move(st, dice, B, rng, b_nodes, b_ms, b_depth, b_moves);
            Undo u;
            make_move(st, m, u);
            ++ply;
        }
        int winner = check_winner(st);
        bool a_won = (swap == 0) ? (winner == RED) : (winner == BLUE);
        if (a_won) ++a_wins;
        else ++b_wins;
    }
}

void run_matchup(const EngineSpec& A, const EngineSpec& B, int pairs, uint64_t base_seed = 0xCAFE0000ULL) {
    int a_wins = 0, b_wins = 0;
    uint64_t a_nodes = 0, b_nodes = 0;
    double   a_ms = 0.0,  b_ms = 0.0;
    int      a_depth = 0, b_depth = 0;
    int      a_moves = 0, b_moves = 0;

    for (int p = 0; p < pairs; ++p) {
        play_crn_pair(A, B, base_seed + static_cast<uint64_t>(p) * 1315423911ULL,
                      a_wins, b_wins,
                      a_nodes, a_ms, a_depth, a_moves,
                      b_nodes, b_ms, b_depth, b_moves);
    }

    int total = a_wins + b_wins;
    double wr = 100.0 * a_wins / std::max(1, total);
    double nps_a = (a_ms > 0.0) ? (static_cast<double>(a_nodes) / (a_ms / 1000.0)) : 0.0;
    double nps_b = (b_ms > 0.0) ? (static_cast<double>(b_nodes) / (b_ms / 1000.0)) : 0.0;
    double avg_da = (a_moves > 0) ? (static_cast<double>(a_depth) / a_moves) : 0.0;
    double avg_db = (b_moves > 0) ? (static_cast<double>(b_depth) / b_moves) : 0.0;

    std::cout << "[Arena] " << A.name << " vs " << B.name
              << " (" << total << "g CRN): "
              << a_wins << "-" << b_wins
              << " (" << std::fixed << std::setprecision(1) << wr << "%)"
              << " | A(d=" << std::setprecision(2) << avg_da << ", NPS=" << std::setprecision(0) << nps_a << ")"
              << " | B(d=" << std::setprecision(2) << avg_db << ", NPS=" << std::setprecision(0) << nps_b << ")\n";
}

bool configure_engine(const std::string& spec_str, int time_ms, int max_depth, EngineSpec& out) {
    out = EngineSpec{};
    out.cfg.max_depth     = max_depth;
    out.cfg.time_limit_ms = time_ms;
    out.cfg.use_star2     = true;
    out.cfg.use_tb_1v1    = true;
    out.cfg.use_tb_2v1    = tb_2v1_is_loaded();
    out.cfg.use_tt        = true;

    if (spec_str == "random") {
        out.name = "Random";
        out.random_move = true;
        return true;
    }
    if (spec_str == "heur" || spec_str == "heuristic") {
        out.name = "Heur(" + (time_ms > 0 ? std::to_string(time_ms) + "ms" : "D" + std::to_string(max_depth)) + ")";
        out.cfg.use_nnue = false;
        return true;
    }
    if (spec_str == "embed") {
        out.name = "EmbedNNUE(" + (time_ms > 0 ? std::to_string(time_ms) + "ms" : "D" + std::to_string(max_depth)) + ")";
        out.cfg.use_nnue = nnue_is_loaded();
        return out.cfg.use_nnue;
    }
    // Otherwise load .nnue file
    if (!nnue_load_file_into(spec_str.c_str(), out.net)) {
        std::cerr << "[Arena] Failed to load NNUE file: " << spec_str << "\n";
        return false;
    }
    out.has_net = true;
    out.cfg.use_nnue = true;
    std::string short_name = spec_str;
    auto slash = short_name.find_last_of("/\\");
    if (slash != std::string::npos) short_name = short_name.substr(slash + 1);
    out.name = short_name + "(H1=" + std::to_string(out.net.h1) + "," +
               (time_ms > 0 ? std::to_string(time_ms) + "ms" : "D" + std::to_string(max_depth)) + ")";
    return true;
}

void bench_end_to_end_nps(const std::string& spec_str, int time_ms, int num_positions) {
    EngineSpec eng{};
    if (!configure_engine(spec_str, time_ms, 16, eng)) return;

    std::mt19937_64 rng(0xB1BEEF01ULL);
    std::uniform_int_distribution<int> d6(1, 6);
    uint64_t total_nodes = 0;
    double   total_ms    = 0.0;
    int      total_depth = 0;

    for (int i = 0; i < num_positions; ++i) {
        int rl[6], bl[6];
        decode_layout_code(static_cast<int>(rng() % 720), rl);
        decode_layout_code(static_cast<int>(rng() % 720), bl);
        State st{};
        setup_state(st, rl, bl, RED);
        // Play 4..10 random plies to reach realistic midgame positions
        int skip = 4 + static_cast<int>(rng() % 7);
        for (int p = 0; p < skip && check_winner(st) < 0; ++p) {
            Move mv[6];
            int cnt = gen_legal_moves(st, d6(rng), mv);
            Undo u{};
            make_move(st, mv[rng() % cnt], u);
        }
        if (check_winner(st) >= 0) { --i; continue; }

        clear_search_tt();
        SearchResult sr = search_best_move(st, d6(rng), eng.cfg, eng.has_net ? &eng.net : nullptr);
        total_nodes += sr.nodes;
        total_ms    += sr.elapsed_ms;
        total_depth += sr.completed_depth;
    }

    double nps = (total_ms > 0.0) ? (static_cast<double>(total_nodes) / (total_ms / 1000.0)) : 0.0;
    double avg_d = static_cast<double>(total_depth) / std::max(1, num_positions);
    std::cout << "[NPS Bench] " << eng.name
              << " (" << num_positions << " midgame pos): "
              << "NPS=" << std::fixed << std::setprecision(0) << nps
              << " | avg_depth=" << std::setprecision(2) << avg_d
              << " | avg_ms=" << std::setprecision(1) << (total_ms / num_positions) << "\n";
}

} // namespace

int main(int argc, char** argv) {
    init_core();
    nnue_init_from_embedded();

    int pairs = 50;
    int time_ms = 50;
    int max_depth = 16;
    std::string tb21_path = "train/workspace/tb/tb_2v1_u16.tb";
    std::string spec_a;
    std::string spec_b;
    std::string bench_spec;
    int bench_pos = 30;
    uint64_t seed = 0xCAFE0000ULL;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--pairs" && i + 1 < argc) pairs = std::stoi(argv[++i]);
        else if (arg == "--time-ms" && i + 1 < argc) time_ms = std::stoi(argv[++i]);
        else if (arg == "--depth" && i + 1 < argc) max_depth = std::stoi(argv[++i]);
        else if (arg == "--tb21" && i + 1 < argc) tb21_path = argv[++i];
        else if (arg == "--a" && i + 1 < argc) spec_a = argv[++i];
        else if (arg == "--b" && i + 1 < argc) spec_b = argv[++i];
        else if (arg == "--bench" && i + 1 < argc) bench_spec = argv[++i];
        else if (arg == "--bench-pos" && i + 1 < argc) bench_pos = std::stoi(argv[++i]);
        else if (arg == "--seed" && i + 1 < argc) seed = std::stoull(argv[++i]);
    }

    if (tb21_path != "none" && tb_2v1_load(tb21_path)) {
        std::cout << "[Arena] Loaded 2v1/1v2 table: " << tb21_path << "\n";
    } else {
        std::cout << "[Arena] Running with embedded 1v1 table only.\n";
    }

    if (!bench_spec.empty()) {
        bench_end_to_end_nps(bench_spec, time_ms, bench_pos);
        return 0;
    }

    if (!spec_a.empty() && !spec_b.empty()) {
        EngineSpec A{}, B{};
        if (!configure_engine(spec_a, time_ms, max_depth, A)) return 1;
        if (!configure_engine(spec_b, time_ms, max_depth, B)) return 1;
        run_matchup(A, B, pairs, seed);
        return 0;
    }

    // Default diagnostic suite
    EngineSpec eng_rand{}, eng_d1{}, eng_d3{}, eng_star2{};
    configure_engine("random", 0, 1, eng_rand);
    configure_engine("heur", 0, 1, eng_d1);
    eng_d1.cfg.use_star2 = false; eng_d1.cfg.use_tt = false; eng_d1.cfg.use_tb_1v1 = false;
    configure_engine("heur", 0, 3, eng_d3);
    configure_engine(nnue_is_loaded() ? "embed" : "heur", time_ms, 16, eng_star2);

    run_matchup(eng_d1, eng_rand, pairs);
    run_matchup(eng_d3, eng_d1, pairs);
    run_matchup(eng_star2, eng_d3, pairs);
    return 0;
}
