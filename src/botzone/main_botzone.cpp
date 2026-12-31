#include "botzone/protocol.h"
#include "core/board.h"
#include "core/eval_nnue.h"
#include "core/opening_book.h"
#include "core/search.h"
#include "core/tb_k4_reader.h"

#include <cstdlib>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);

#ifdef EWN_BOTZONE_SINGLE_TURN
    bool keep_running = false;
#else
    bool keep_running = true; // Default Keep-Running mode (Design2.md Section 4.2)
#endif
    int         override_time_ms = 0;
    bool        load_tb          = true;
    bool        load_book        = true;
    bool        use_mpc          = false; // Gated on Phase 4D 1,000-game 1.0s CRN verdict
    int         mpc_preset       = 1;     // Preset 1 = BAL_P005 (best in Phase 4D 200-pos benchmark)
#ifdef _BOTZONE_ONLINE
    bool        emit_debug       = true; // Compact Botzone Log telemetry (d6/7 n820k 612ms S avx2)
#else
    bool        emit_debug       = false;
#endif
    std::string tb_path;
    std::string book_path;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--single-turn") {
            keep_running = false;
        } else if (arg == "--keep-running") {
            keep_running = true;
        } else if (arg == "--no-tb") {
            load_tb = false;
        } else if (arg == "--no-book") {
            load_book = false;
        } else if (arg == "--debug") {
            emit_debug = true;
        } else if (arg == "--no-debug") {
            emit_debug = false;
        } else if (arg == "--mpc") {
            use_mpc = true;
        } else if (arg == "--no-mpc") {
            use_mpc = false;
        } else if (arg == "--mpc-preset" && i + 1 < argc) {
            mpc_preset = std::atoi(argv[++i]);
        } else if (arg == "--tb" && i + 1 < argc) {
            tb_path = argv[++i];
        } else if (arg == "--book" && i + 1 < argc) {
            book_path = argv[++i];
        } else if (arg == "--time-ms" && i + 1 < argc) {
            override_time_ms = std::atoi(argv[++i]);
        }
    }

    ewn::init_core();
    ewn::nnue_init_from_embedded();

    // Optional mmap k<=4 endgame tablebase (zero-error smooth fallback to embedded 1v1 when absent)
    if (load_tb) {
        bool ok = false;
        if (!tb_path.empty()) {
            ok = ewn::tb_k4_load(tb_path);
        } else {
            const char* k4_paths[] = {"data/tb_k4.bin", "/data/tb_k4.bin", "tb_k4.bin"};
            for (const char* p : k4_paths) {
                if (ewn::tb_k4_load(p)) {
                    ok = true;
                    break;
                }
            }
        }
        if (!ok) {
            ewn::tb_2v1_load("data/tb_2v1_u16.tb");
        }
    }

    // Optional k >= 10 deep opening book (zero-error smooth fallback to normal search when absent)
    if (load_book) {
        if (!book_path.empty()) {
            ewn::opening_book_load(book_path);
        } else {
            const char* bk_paths[] = {"data/opening_book.bin", "/data/opening_book.bin", "opening_book.bin"};
            for (const char* p : bk_paths) {
                if (ewn::opening_book_load(p)) break;
            }
        }
    }

    std::string line;
    if (keep_running) {
        while (std::getline(std::cin, line)) {
            if (line.empty()) continue;
            std::cout << ewn::botzone::handle_botzone_line(line, 0, override_time_ms, emit_debug, use_mpc, mpc_preset) << "\n"
                      << ">>>BOTZONE_REQUEST_KEEP_RUNNING<<<\n"
                      << std::flush;
        }
    } else {
        std::string input;
        while (std::getline(std::cin, line)) {
            if (!line.empty()) {
                input = line;
                break;
            }
        }
        if (!input.empty()) {
            std::cout << ewn::botzone::handle_botzone_line(input, 0, override_time_ms, emit_debug, use_mpc, mpc_preset) << "\n"
                      << std::flush;
        }
    }
    return 0;
}
