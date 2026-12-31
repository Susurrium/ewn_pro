#include "botzone/protocol.h"
#include "cli/game_session.h"
#include "cli/save_load.h"
#include "core/board.h"
#include "core/dice_table.h"
#include "core/eval_heuristic.h"
#include "core/eval_nnue.h"
#include "core/nn_features_v2.h"
#include "core/opening.h"
#include "core/opening_book.h"
#include "core/race_table.h"
#include "core/search.h"
#include "core/tb_1v1_embed.h"
#include "core/tb_common.h"
#include "core/tb_k4_reader.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using namespace ewn;
using namespace ewn::cli;
using namespace ewn::botzone;

namespace {

int g_failures = 0;

#define CHECK(cond, msg)                                                                   \
    do {                                                                                   \
        if (!(cond)) {                                                                     \
            std::cerr << "  [FAIL] " << __FILE__ << ":" << __LINE__ << " : " << (msg)      \
                      << "\n";                                                             \
            ++g_failures;                                                                  \
            return false;                                                                  \
        }                                                                                  \
    } while (0)

// Helper: generate a random valid non-terminal board with given piece counts
State make_random_state(std::mt19937_64& rng, int n_red, int n_blue, uint8_t stm,
                        int min_red_row = 0, int max_blue_row = 4) {
    State st{};
    std::uniform_int_distribution<int> d_sq(0, 24);
    std::uniform_int_distribution<int> d_p(0, 5);

    while (true) {
        int8_t b[25];
        std::memset(b, -1, sizeof(b));

        // Choose distinct Red piece IDs
        std::vector<int> rp = {0, 1, 2, 3, 4, 5};
        std::shuffle(rp.begin(), rp.end(), rng);
        std::vector<int> bp = {0, 1, 2, 3, 4, 5};
        std::shuffle(bp.begin(), bp.end(), rng);

        bool ok = true;
        for (int i = 0; i < n_red; ++i) {
            int tries = 0;
            int sq = -1;
            while (tries++ < 200) {
                int cand = d_sq(rng);
                if (cand == RED_GOAL_SQ) continue;
                if (sq_row(cand) < min_red_row) continue;
                if (b[cand] != -1) continue;
                sq = cand;
                break;
            }
            if (sq < 0) { ok = false; break; }
            b[sq] = static_cast<int8_t>(rp[i]);
        }
        if (!ok) continue;

        for (int i = 0; i < n_blue; ++i) {
            int tries = 0;
            int sq = -1;
            while (tries++ < 200) {
                int cand = d_sq(rng);
                if (cand == BLUE_GOAL_SQ) continue;
                if (sq_row(cand) > max_blue_row) continue;
                if (b[cand] != -1) continue;
                sq = cand;
                break;
            }
            if (sq < 0) { ok = false; break; }
            b[sq] = static_cast<int8_t>(PIECES_SIDE + bp[i]);
        }
        if (!ok) continue;

        if (build_state_from_board(st, b, stm) && check_winner(st) < 0) {
            return st;
        }
    }
}

// Helper: flip piece numbers i -> 5 - i for one side
State flip_side_numbers(const State& st, uint8_t side) {
    int8_t b[25];
    std::memset(b, -1, sizeof(b));
    for (int sq = 0; sq < 25; ++sq) {
        int8_t p = st.board[sq];
        if (p < 0) continue;
        if (piece_side(p) == side) {
            int nidx = 5 - piece_idx(p);
            b[sq] = static_cast<int8_t>(make_piece(side, nidx));
        } else {
            b[sq] = p;
        }
    }
    State res{};
    build_state_from_board(res, b, st.stm);
    return res;
}

// ============================================================
// T1: Dice selection & equivalent dice groups table
// ============================================================
bool test_T1_dice_table() {
    init_core();
    int checked = 0;

    for (uint8_t mask = 1; mask < 64; ++mask) {
        int brute_cov[6] = {};
        std::vector<std::pair<int, int>> brute_pairs;

        for (int dice = 1; dice <= 6; ++dice) {
            int d = dice - 1;
            int exp_p1 = -1, exp_p2 = -1;
            if ((mask >> d) & 1) {
                exp_p1 = d;
            } else {
                int lo = -1, hi = -1;
                for (int i = d - 1; i >= 0; --i) {
                    if ((mask >> i) & 1) { lo = i; break; }
                }
                for (int i = d + 1; i < 6; ++i) {
                    if ((mask >> i) & 1) { hi = i; break; }
                }
                if (lo >= 0 && hi >= 0) { exp_p1 = lo; exp_p2 = hi; }
                else if (lo >= 0)       { exp_p1 = lo; }
                else                    { exp_p1 = hi; }
            }

            PiecePair pp = get_movable_pieces(mask, dice);
            CHECK(pp.p1 == exp_p1 && pp.p2 == exp_p2,
                  "Dice table mismatch vs brute-force");
            if (exp_p1 >= 0) brute_cov[exp_p1]++;
            if (exp_p2 >= 0) brute_cov[exp_p2]++;
            brute_pairs.emplace_back(exp_p1, exp_p2);
            ++checked;
        }

        const DiceGroups& dg = get_chance_groups(mask);
        int sum_w = 0;
        std::vector<std::pair<int, int>> expanded;
        for (uint8_t i = 0; i < dg.count; ++i) {
            CHECK(dg.groups[i].weight >= 1 && dg.groups[i].weight <= 6,
                  "Invalid group weight");
            sum_w += dg.groups[i].weight;
            for (uint8_t w = 0; w < dg.groups[i].weight; ++w) {
                expanded.emplace_back(dg.groups[i].p1, dg.groups[i].p2);
            }
        }
        CHECK(sum_w == 6, "DiceGroup weights must sum to 6");
        // Verify weights are sorted descending (Design2.md Section 4.1)
        for (uint8_t i = 1; i < dg.count; ++i) {
            CHECK(dg.groups[i - 1].weight >= dg.groups[i].weight,
                  "DiceGroup weights must be sorted descending");
        }
        std::sort(brute_pairs.begin(), brute_pairs.end());
        std::sort(expanded.begin(), expanded.end());
        CHECK(brute_pairs == expanded, "Expanded DiceGroups multiset mismatch");

        // Verify (forced, choice, profile_id) profiles & reversal symmetry
        uint8_t rev_mask = 0;
        for (int i = 0; i < 6; ++i) {
            if ((mask >> i) & 1) rev_mask |= static_cast<uint8_t>(1u << (5 - i));
        }
        int brute_forced[6] = {}, brute_choice[6] = {};
        for (const auto& pr : brute_pairs) {
            if (pr.second >= 0) {
                brute_choice[pr.first]++;
                brute_choice[pr.second]++;
            } else if (pr.first >= 0) {
                brute_forced[pr.first]++;
            }
        }
        for (int i = 0; i < 6; ++i) {
            float exp_cov = static_cast<float>(brute_cov[i]) / 6.0f;
            CHECK(std::abs(get_piece_coverage(mask, i) - exp_cov) < 1e-6f,
                  "Piece coverage mismatch");
            PieceDiceProfile prof = get_piece_dice_profile(mask, i);
            if ((mask >> i) & 1) {
                CHECK(prof.forced == brute_forced[i] && prof.choice == brute_choice[i],
                      "PieceDiceProfile (forced, choice) mismatch");
                CHECK(prof.profile_id < NUM_DICE_PROFILES, "profile_id out of [0..15]");
                PieceDiceProfile rprof = get_piece_dice_profile(rev_mask, 5 - i);
                CHECK(rprof.forced == prof.forced && rprof.choice == prof.choice &&
                      rprof.profile_id == prof.profile_id,
                      "PieceDiceProfile reversal symmetry failed");
            } else {
                CHECK(prof.profile_id == 255, "Dead piece must have profile_id == 255");
            }
        }
    }

    // Verify all 16 valid (forced, choice) profiles are covered across 63 masks
    bool seen_prof[NUM_DICE_PROFILES] = {};
    for (uint8_t mask = 1; mask < 64; ++mask) {
        for (int i = 0; i < 6; ++i) {
            if ((mask >> i) & 1) seen_prof[get_piece_dice_profile(mask, i).profile_id] = true;
        }
    }
    for (int p = 0; p < NUM_DICE_PROFILES; ++p) {
        CHECK(seen_prof[p], "Missing valid dice profile in [0..15]");
    }

    CHECK(checked == 378, "Expected 63*6 = 378 checks");
    std::cout << "[PASS] T1: Dice selection, descending weights & 16 (forced,choice) profiles ("
              << checked << "/378 exact, sum_w==6)\n";
    return true;
}

// ============================================================
// T2: Rules boundary, self-capture, win detection, state machine & atomic save/load
// ============================================================
bool test_T2_rules_and_session() {
    init_core();

    // 2a. Asymmetric dice selection rule: pieces {3, 6} alive, roll 4 -> both 3 and 6 legal
    {
        int8_t b[25];
        std::memset(b, -1, sizeof(b));
        b[make_sq(1, 1)] = 2; // R3
        b[make_sq(2, 1)] = 5; // R6
        b[make_sq(4, 3)] = 6; // B1
        State st{};
        CHECK(build_state_from_board(st, b, RED), "build_state failed");

        Move moves[6];
        int cnt = gen_legal_moves(st, 4, moves);
        CHECK(cnt == 6, "Both R3 and R6 should have 3 legal moves each");

        // Self-capture: R3 at (1,1) moves down onto R6 at (2,1) -> LEGAL!
        Move sc{2, static_cast<uint8_t>(make_sq(1, 1)), static_cast<uint8_t>(make_sq(2, 1))};
        std::string err;
        CHECK(is_legal_move(st, 4, sc, err), "Friendly self-capture must be legal");

        Undo u{};
        make_move(st, sc, u);
        CHECK(u.captured == 5, "Captured friendly piece should be R6 (5)");
        CHECK(st.pos[5] == -1 && st.pos[2] == make_sq(2, 1), "Self-capture pos update failed");
        CHECK(st.mask[RED] == (1u << 2), "Self-capture mask update failed");
        CHECK(check_winner(st) == -1, "Self-capture should not end game");
    }

    // 2b. Edge boundary moves & illegal directions
    {
        int8_t b[25];
        std::memset(b, -1, sizeof(b));
        b[make_sq(4, 2)] = 0; // R1 on bottom edge -> can only move right (+col)
        b[make_sq(0, 3)] = 6; // B1 on top edge -> can only move left (-col)
        State st{};
        CHECK(build_state_from_board(st, b, RED), "build edge state");
        Move moves[6];
        CHECK(gen_legal_moves(st, 1, moves) == 1, "Red on bottom edge has only 1 move");
        CHECK(moves[0].to == make_sq(4, 3), "Red edge move must be (4,3)");

        // Backward / stay-in-place / 2-step rejected
        std::string err;
        Move m_out{};
        CHECK(!is_legal_move_squares(st, 1, make_sq(4, 2), make_sq(4, 1), m_out, err), "Red moving left must be illegal");
        CHECK(!is_legal_move_squares(st, 1, make_sq(4, 2), make_sq(3, 2), m_out, err), "Red moving up must be illegal");
        CHECK(!is_legal_move_squares(st, 1, make_sq(4, 2), make_sq(4, 2), m_out, err), "Zero-step move must be illegal");
        CHECK(!is_legal_move_squares(st, 1, make_sq(4, 2), make_sq(4, 4), m_out, err), "2-step move must be illegal");
    }

    // 2c. Immediate win on corner entry & full elimination
    {
        int8_t b[25];
        std::memset(b, -1, sizeof(b));
        b[make_sq(3, 3)] = 0; // R1
        b[make_sq(1, 1)] = 6; // B1
        State st{};
        build_state_from_board(st, b, RED);
        Undo u{};
        make_move(st, Move{0, static_cast<uint8_t>(make_sq(3, 3)), RED_GOAL_SQ}, u);
        CHECK(check_winner(st) == RED, "Red reaching (4,4) must win immediately");
    }
    {
        int8_t b[25];
        std::memset(b, -1, sizeof(b));
        b[make_sq(2, 2)] = 0; // R1
        b[make_sq(3, 3)] = 6; // B1 (last blue)
        State st{};
        build_state_from_board(st, b, RED);
        Undo u{};
        make_move(st, Move{0, static_cast<uint8_t>(make_sq(2, 2)), static_cast<uint8_t>(make_sq(3, 3))}, u);
        CHECK(check_winner(st) == RED, "Capturing opponent's last piece must win immediately");
    }

    // 2d. Session state machine, dice freeze across invalid inputs, pause/resume & atomic save/load
    {
        GameSession sess;
        int rl[6] = {1, 2, 3, 4, 5, 6};
        int bl[6] = {6, 5, 4, 3, 2, 1};
        CHECK(sess.start_new_game(RED, Difficulty::ULTIMATE, rl, bl, RED), "start_new_game");
        CHECK(sess.phase == SessionPhase::NEED_ROLL, "phase should be NEED_ROLL");

        int d = sess.roll_dice(5); // R5 is at RED_START_SQ[4] = (1,1) -> CLI (2,2)
        CHECK(d == 5 && sess.phase == SessionPhase::ROLLED_WAIT_MOVE && sess.has_rolled,
              "roll_dice should freeze dice=5");
        CHECK(sess.roll_dice(2) == 5, "Second roll_dice must preserve frozen dice=5");

        // Invalid moves must NOT alter dice or state
        State snap = sess.state;
        MoveRecord rec{};
        std::string err;
        CHECK(!sess.apply_human_move_cli(1, 1, 2, 2, rec, err), "Wrong piece (R1 instead of R5)");
        CHECK(!err.empty() && sess.current_dice == 5 && sess.phase == SessionPhase::ROLLED_WAIT_MOVE,
              "Frozen dice lost on wrong piece");
        CHECK(!sess.apply_human_move_cli(0, 1, 2, 2, rec, err), "Out-of-bounds CLI coord");
        CHECK(!sess.apply_human_move_cli(2, 2, 1, 1, rec, err), "Wrong direction for Red");
        CHECK(std::memcmp(&snap, &sess.state, sizeof(State)) == 0, "State mutated on illegal move");

        // Pause & resume keeps frozen dice=5
        CHECK(sess.pause_to_menu() && sess.phase == SessionPhase::PAUSED_MENU, "pause_to_menu");
        CHECK(sess.current_dice == 5 && sess.has_rolled, "dice lost on pause");
        CHECK(sess.resume_from_menu() && sess.phase == SessionPhase::ROLLED_WAIT_MOVE, "resume");
        CHECK(sess.current_dice == 5, "dice lost on resume");

        // Save while rolled (dice=5 frozen) and load into fresh session
        std::string tmp_save = "test_tmp_save.ewn";
        CHECK(save_game(sess, tmp_save, err), "save_game failed");

        GameSession loaded;
        CHECK(load_game(loaded, tmp_save, err), "load_game failed");
        CHECK(loaded.phase == SessionPhase::ROLLED_WAIT_MOVE &&
              loaded.has_rolled && loaded.current_dice == 5 &&
              loaded.human_side == RED && loaded.difficulty == Difficulty::ULTIMATE,
              "Loaded session metadata/frozen dice mismatch");
        CHECK(std::memcmp(&loaded.state, &sess.state, sizeof(State)) == 0,
              "Loaded state mismatch");

        // Legal move on loaded session using frozen dice 5: R5 CLI (2,2)->(3,3)
        CHECK(loaded.apply_human_move_cli(2, 2, 3, 3, rec, err), "Legal move after load failed");
        CHECK(loaded.phase == SessionPhase::NEED_ROLL && !loaded.has_rolled && loaded.state.stm == BLUE,
              "Turn transition after legal move failed");

        // Atomic validation against corrupted saves: live `loaded` must stay untouched!
        State live_before = loaded.state;
        int live_hist = static_cast<int>(loaded.history.size());

        std::string bad_file = "test_tmp_bad.ewn";
        auto expect_reject = [&](const std::string& content, const char* label) -> bool {
            {
                std::ofstream ofs(bad_file, std::ios::trunc);
                ofs << content;
            }
            std::string e;
            bool ok = load_game(loaded, bad_file, e);
            if (ok) {
                std::cerr << "  [FAIL] Corrupted save unexpectedly accepted: " << label << "\n";
                ++g_failures;
                return false;
            }
            if (std::memcmp(&live_before, &loaded.state, sizeof(State)) != 0 ||
                static_cast<int>(loaded.history.size()) != live_hist) {
                std::cerr << "  [FAIL] Live session corrupted on failed load: " << label << "\n";
                ++g_failures;
                return false;
            }
            return true;
        };

        CHECK(expect_reject("BAD_HEADER\n", "bad header"), "reject bad header");
        CHECK(expect_reject(
            "EWN_SAVE_V1\nHUMAN_SIDE 0\nDIFFICULTY 4\nSTM 0\nHAS_ROLLED 1\nDICE 0\n"
            "HAS_INIT_LAYOUT 0\nINITIAL_STM 0\nINIT_RED 1 2 3 4 5 6\nINIT_BLUE 1 2 3 4 5 6\n"
            "PIECES 12\nR 1 1 1\nR 2 -1 -1\nR 3 -1 -1\nR 4 -1 -1\nR 5 -1 -1\nR 6 -1 -1\n"
            "B 1 5 5\nB 2 -1 -1\nB 3 -1 -1\nB 4 -1 -1\nB 5 -1 -1\nB 6 -1 -1\n"
            "HISTORY 0\nEND_SAVE\n", "rolled=1 but dice=0"), "reject dice=0");
        CHECK(expect_reject(
            "EWN_SAVE_V1\nHUMAN_SIDE 0\nDIFFICULTY 4\nSTM 0\nHAS_ROLLED 0\nDICE 0\n"
            "HAS_INIT_LAYOUT 0\nINITIAL_STM 0\nINIT_RED 1 2 3 4 5 6\nINIT_BLUE 1 2 3 4 5 6\n"
            "PIECES 12\nR 1 2 2\nR 2 2 2\nR 3 -1 -1\nR 4 -1 -1\nR 5 -1 -1\nR 6 -1 -1\n"
            "B 1 5 5\nB 2 -1 -1\nB 3 -1 -1\nB 4 -1 -1\nB 5 -1 -1\nB 6 -1 -1\n"
            "HISTORY 0\nEND_SAVE\n", "overlapping pieces"), "reject overlap");
        CHECK(expect_reject(
            "EWN_SAVE_V1\nHUMAN_SIDE 0\nDIFFICULTY 4\nSTM 0\nHAS_ROLLED 0\nDICE 0\n"
            "HAS_INIT_LAYOUT 0\nINITIAL_STM 0\nINIT_RED 1 2 3 4 5 6\nINIT_BLUE 1 2 3 4 5 6\n"
            "PIECES 12\nR 1 5 5\nR 2 -1 -1\nR 3 -1 -1\nR 4 -1 -1\nR 5 -1 -1\nR 6 -1 -1\n"
            "B 1 4 4\nB 2 -1 -1\nB 3 -1 -1\nB 4 -1 -1\nB 5 -1 -1\nB 6 -1 -1\n"
            "HISTORY 0\nEND_SAVE\n", "terminal position"), "reject terminal");
        CHECK(expect_reject(
            "EWN_SAVE_V1\nHUMAN_SIDE 0\nDIFFICULTY 4\nSTM 0\nHAS_ROLLED 0\nDICE 0\n"
            "HAS_INIT_LAYOUT 0\nINITIAL_STM 0\nINIT_RED 1 2 3 4 5 6\nINIT_BLUE 1 2 3 4 5 6\n"
            "PIECES 12\nR 1 1 1\nR 2 -1 -1\nR 3 -1 -1\nR 4 -1 -1\nR 5 -1 -1\nR 6 -1 -1\n"
            "B 1 -1 -1\nB 2 -1 -1\nB 3 -1 -1\nB 4 -1 -1\nB 5 -1 -1\nB 6 -1 -1\n"
            "HISTORY 0\nEND_SAVE\n", "blue has 0 pieces"), "reject zero pieces");

        std::filesystem::remove(tmp_save);
        std::filesystem::remove(bad_file);
    }

    std::cout << "[PASS] T2: Rules boundaries, self-capture, win detection, dice freeze & atomic save/load\n";
    return true;
}

// ============================================================
// T3: Make/Unmake & Zobrist incremental hash (100,000 random steps)
// ============================================================
bool test_T3_make_unmake_zobrist() {
    init_core();
    std::mt19937_64 rng(0x123456789ABCDEFULL);
    std::uniform_int_distribution<int> d6(1, 6);

    int steps_done = 0;
    const int TARGET_STEPS = 100000;

    while (steps_done < TARGET_STEPS) {
        int rl[6], bl[6];
        decode_layout_code(static_cast<int>(rng() % 720), rl);
        decode_layout_code(static_cast<int>(rng() % 720), bl);
        State st{};
        setup_state(st, rl, bl, static_cast<uint8_t>(rng() & 1));
        CHECK(st.hash == compute_hash(st), "Initial Zobrist mismatch");

        std::vector<State> saved_states;
        std::vector<Move>  played_moves;
        std::vector<Undo>  undos;

        while (check_winner(st) < 0 && steps_done < TARGET_STEPS) {
            int dice = d6(rng);
            Move moves[6];
            int cnt = gen_legal_moves(st, dice, moves);
            CHECK(cnt >= 1 && cnt <= 6, "Invalid legal move count");
            Move m = moves[rng() % cnt];

            saved_states.push_back(st);
            Undo u{};
            make_move(st, m, u);
            CHECK(st.hash == compute_hash(st), "Incremental Zobrist hash mismatch after make_move");

            played_moves.push_back(m);
            undos.push_back(u);
            ++steps_done;
        }

        // Unwind entire game stack backwards and verify byte-for-byte state restoration
        for (int i = static_cast<int>(played_moves.size()) - 1; i >= 0; --i) {
            unmake_move(st, played_moves[i], undos[i]);
            CHECK(std::memcmp(&st, &saved_states[i], sizeof(State)) == 0,
                  "Byte-for-byte state mismatch after unmake_move");
            CHECK(st.hash == compute_hash(st), "Zobrist mismatch after unmake_move");
        }
    }

    // Verify 8-way canonical hash & canonical state invariance across 2,000 random states
    for (int i = 0; i < 2000; ++i) {
        int nr = 1 + static_cast<int>(rng() % 6);
        int nb = 1 + static_cast<int>(rng() % 6);
        State st = make_random_state(rng, nr, nb, static_cast<uint8_t>(rng() & 1));
        uint64_t h0 = compute_canon8_hash(st);
        State    c0 = canonicalize_state_8way(st);
        CHECK(h0 != 0, "canon8 hash must be non-zero");
        CHECK(compute_canon8_hash(rotate_state_180(st)) == h0, "canon8 hash rot180 mismatch");
        State cr = canonicalize_state_8way(rotate_state_180(st));
        CHECK(std::memcmp(c0.pos, cr.pos, NUM_PIECES) == 0, "canon8 state rot180 mismatch");

        for (int sym = 0; sym < 8; ++sym) {
            State t = st;
            if (sym & 1) t = mirror_state_diag(t);
            if (sym & 2) t = flip_state_numbers(t, RED);
            if (sym & 4) t = flip_state_numbers(t, BLUE);
            CHECK(compute_canon8_hash(t) == h0, "canon8 hash 8-way symmetry mismatch");
            State ct = canonicalize_state_8way(t);
            CHECK(std::memcmp(c0.pos, ct.pos, NUM_PIECES) == 0, "canon8 state 8-way mismatch");
        }
    }

    std::cout << "[PASS] T3: Make/Unmake & Zobrist incremental hash (" << steps_done
              << " steps, zero byte/hash diff + 2000x8 canon8 invariance)\n";
    return true;
}

// ============================================================
// T4: Exact 5^6 x 26 RaceTable + 8-way Symmetry + NNUE Incremental Accumulator
// ============================================================
bool test_T4_nnue_incremental() {
    init_core();
    CHECK(race_table_is_inited(), "RaceTable must be initialized by init_core()");

    // 4a. Exhaustive RaceTable invariants: zero truncation F[v][25]==1, monotonicity, analytic 1-piece
    for (int v = 1; v < RACE_NUM_STATES; ++v) {
        CHECK(race_cdf(v, 0) == 0.0f, "RaceTable F[v][0] must be 0.0");
        CHECK(race_cdf(v, RACE_MAX_STEPS) == 1.0f, "RaceTable F[v][25] must be 1.0 (zero truncation)");
        for (int t = 1; t <= RACE_MAX_STEPS; ++t) {
            float prev = race_cdf(v, t - 1);
            float cur  = race_cdf(v, t);
            CHECK(cur >= prev - 1e-7f && cur <= 1.0f + 1e-7f, "RaceTable CDF monotonicity failed");
        }
    }
    const int pow5[6] = {1, 5, 25, 125, 625, 3125};
    for (int p = 0; p < 6; ++p) {
        for (int d = 1; d <= 4; ++d) {
            int v = d * pow5[p];
            for (int t = 0; t <= RACE_MAX_STEPS; ++t) {
                float exp_v = (t >= d) ? 1.0f : 0.0f;
                CHECK(race_cdf(v, t) == exp_v, "1-piece analytic RaceTable CDF mismatch");
            }
            CHECK(std::abs(race_expected_turns(v) - static_cast<float>(d)) < 1e-6f,
                  "1-piece analytic RaceTable expected turns mismatch");
        }
    }

    // Verify 8-way symmetry (strictly 0.0 diff) for RaceTable & Heuristic across 500 random states
    {
        std::mt19937_64 rrng(0x52414345ULL);
        double max_race_sym = 0.0;
        double max_heur_sym = 0.0;
        for (int i = 0; i < 500; ++i) {
            State st = make_random_state(rrng, 1 + static_cast<int>(rrng() % 6),
                                         1 + static_cast<int>(rrng() % 6),
                                         static_cast<uint8_t>(rrng() & 1));
            float r0 = race_win_prob(st);
            float h0 = eval_heuristic_stm(st);
            CHECK(r0 >= 0.0f && r0 <= 1.0f, "race_win_prob out of [0,1]");
            CHECK(h0 >= EVAL_MIN && h0 <= EVAL_MAX, "eval_heuristic out of [EVAL_MIN, EVAL_MAX]");
            CHECK(race_win_prob(rotate_state_180(st)) == r0, "race_win_prob rot180 mismatch");
            CHECK(eval_heuristic_stm(rotate_state_180(st)) == h0, "eval_heuristic rot180 mismatch");
            for (int sym = 0; sym < 8; ++sym) {
                State t = st;
                if (sym & 1) t = mirror_state_diag(t);
                if (sym & 2) t = flip_state_numbers(t, RED);
                if (sym & 4) t = flip_state_numbers(t, BLUE);
                max_race_sym = std::max(max_race_sym, std::abs(static_cast<double>(race_win_prob(t)) - r0));
                max_heur_sym = std::max(max_heur_sym, std::abs(static_cast<double>(eval_heuristic_stm(t)) - h0));
            }
        }
        CHECK(max_race_sym == 0.0, "RaceTable 8-way symmetry must be bit-exact 0.0");
        CHECK(max_heur_sym == 0.0, "Heuristic 8-way symmetry must be bit-exact 0.0");

        // 4b. Verify FeaturesV2 & ProtoA 8-way symmetry (strictly bit-exact 0.0) across 500 random states
        double max_f2_dense_diff = 0.0;
        double max_pa_dense_diff = 0.0;
        for (int i = 0; i < 500; ++i) {
            State st = make_random_state(rrng, 1 + static_cast<int>(rrng() % 6),
                                         1 + static_cast<int>(rrng() % 6),
                                         static_cast<uint8_t>(rrng() & 1));
            FeaturesV2 f0{};
            extract_features_v2(st, f0);
            CHECK(f0.num_sparse > 0 && f0.num_sparse <= MAX_ACTIVE_SPARSE_V2,
                  "FeaturesV2 num_sparse out of bounds");
            for (int k = 0; k < f0.num_sparse; ++k) {
                CHECK(f0.sparse_idx[k] < NUM_SPARSE_V2, "FeaturesV2 sparse_idx out of range");
            }
            float pa0[NUM_DENSE_V2_PROTOA], lr0 = 0.0f;
            uint8_t cd0 = 0;
            extract_dense_proto_a(st, pa0, lr0, cd0);
            CHECK(lr0 == f0.logit_race && cd0 == f0.canon_diag, "ProtoA vs FeaturesV2 logit/diag mismatch");

            auto check_same = [&](const State& t) -> bool {
                FeaturesV2 ft{};
                extract_features_v2(t, ft);
                if (ft.num_sparse != f0.num_sparse) return false;
                if (std::memcmp(ft.sparse_idx, f0.sparse_idx,
                                static_cast<size_t>(f0.num_sparse) * sizeof(uint16_t)) != 0) return false;
                if (ft.logit_race != f0.logit_race) return false;
                for (int k = 0; k < NUM_DENSE_V2; ++k) {
                    max_f2_dense_diff = std::max(max_f2_dense_diff,
                                                 std::abs(static_cast<double>(ft.dense[k]) - f0.dense[k]));
                }
                float pat[NUM_DENSE_V2_PROTOA], lrt = 0.0f;
                uint8_t cdt = 0;
                extract_dense_proto_a(t, pat, lrt, cdt);
                if (lrt != lr0) return false;
                for (int k = 0; k < NUM_DENSE_V2_PROTOA; ++k) {
                    max_pa_dense_diff = std::max(max_pa_dense_diff,
                                                 std::abs(static_cast<double>(pat[k]) - pa0[k]));
                }
                return true;
            };

            CHECK(check_same(rotate_state_180(st)), "FeaturesV2 rot180 symmetry failed");
            for (int sym = 0; sym < 8; ++sym) {
                State t = st;
                if (sym & 1) t = mirror_state_diag(t);
                if (sym & 2) t = flip_state_numbers(t, RED);
                if (sym & 4) t = flip_state_numbers(t, BLUE);
                CHECK(check_same(t), "FeaturesV2 8-way symmetry failed");
            }
        }
        CHECK(max_f2_dense_diff == 0.0, "FeaturesV2 dense 8-way diff must be 0.0");
        CHECK(max_pa_dense_diff == 0.0, "ProtoA dense 8-way diff must be 0.0");

        // 4c. Verify V2 Prototype A incremental accumulator exactness (0 integer drift) + 8-way invariance
        {
            NNUENetwork pnet{};
            pnet.loaded     = true;
            pnet.arch       = NNUE_ARCH_V2_PROTO_A;
            pnet.h1         = 64;
            pnet.h2         = 32;
            pnet.h3         = 16;
            pnet.num_sparse = NUM_SPARSE_V2_PROTOA;
            pnet.num_dense  = NUM_DENSE_V2_PROTOA;
            pnet.w_race     = 1.0f;
            pnet.v2_w1_q.resize(static_cast<size_t>(NUM_SPARSE_V2_PROTOA) * 64);
            std::uniform_int_distribution<int> dw1(-64, 64);
            for (auto& v : pnet.v2_w1_q) v = static_cast<int16_t>(dw1(rrng));
            for (int i = 0; i < 64; ++i) pnet.v2_b1_q[i] = static_cast<int16_t>(dw1(rrng));
            for (int i = 0; i < 32 * 64; ++i) pnet.v2_w2_h1_q[i] = static_cast<int16_t>(dw1(rrng));
            for (int j = 0; j < 32; ++j) {
                pnet.v2_scale_w2_h1[j] = 1e-4f;
                pnet.v2_b2[j] = 0.25f;
                for (int k = 0; k < NUM_DENSE_V2_PROTOA; ++k) pnet.v2_w2_d[j * NUM_DENSE_V2_PROTOA + k] = 0.01f;
            }
            for (int i = 0; i < 16 * 32; ++i) pnet.v2_w3_q[i] = static_cast<int16_t>(dw1(rrng));
            for (int k = 0; k < 16; ++k) {
                pnet.v2_scale_w3[k] = 1e-4f;
                pnet.v2_b3[k] = 0.25f;
                pnet.v2_w4[k] = 0.05f;
            }
            pnet.v2_b4 = 0.0f;

            std::uniform_int_distribution<int> d6(1, 6);
            int pa_steps = 0;
            for (int g = 0; g < 100 && pa_steps < 3000; ++g) {
                int rl[6], bl[6];
                decode_layout_code(static_cast<int>(rrng() % 720), rl);
                decode_layout_code(static_cast<int>(rrng() % 720), bl);
                State st{};
                setup_state(st, rl, bl, static_cast<uint8_t>(rrng() & 1));
                NNUEAccV2A inc{};
                nnue_proto_a_refresh(pnet, st, inc);
                while (check_winner(st) < 0 && pa_steps < 3000) {
                    Move moves[6];
                    int cnt = gen_legal_moves(st, d6(rrng), moves);
                    Move m = moves[rrng() % cnt];
                    State before = st;
                    Undo u{};
                    make_move(st, m, u);
                    nnue_proto_a_update(pnet, before, st, m, u.captured, inc);

                    NNUEAccV2A ref{};
                    nnue_proto_a_refresh(pnet, st, ref);
                    for (int s = 0; s < 2; ++s) {
                        for (int d = 0; d < 2; ++d) {
                            for (int i = 0; i < 64; ++i) {
                                CHECK(inc.v[s][d][i] == ref.v[s][d][i],
                                      "ProtoA incremental int16 accumulator drift != 0");
                            }
                        }
                    }
                    float v_inc = nnue_proto_a_eval(pnet, st, inc);
                    float v_dir = nnue_eval_direct_net(pnet, st);
                    CHECK(std::abs(v_inc - v_dir) < 1e-6f, "ProtoA incremental vs direct eval mismatch");
                    ++pa_steps;
                }
            }
        }
    }

    CHECK(nnue_init_from_embedded(), "nnue_init_from_embedded() failed");
    CHECK(nnue_is_loaded(), "nnue_is_loaded() must be true after init");

    const NNUENetwork& net = nnue_global();
    const int H1 = net.h1;
    CHECK(H1 == 64 || H1 == 128, "Unexpected NNUE H1 width");

    std::mt19937_64 rng(0x74747474ULL);
    std::uniform_int_distribution<int> d6(1, 6);

    double max_acc_diff  = 0.0;
    double max_eval_diff = 0.0;
    int steps = 0;

    if (net.arch == NNUE_ARCH_V1) {
        for (int g = 0; g < 200; ++g) {
            int rl[6], bl[6];
            decode_layout_code(static_cast<int>(rng() % 720), rl);
            decode_layout_code(static_cast<int>(rng() % 720), bl);
            State st{};
            setup_state(st, rl, bl, static_cast<uint8_t>(rng() & 1));

            NNUEAcc inc_r{}, inc_b{};
            nnue_refresh_acc(st, inc_r, inc_b);

            while (check_winner(st) < 0 && steps < 10000) {
                Move moves[6];
                int cnt = gen_legal_moves(st, d6(rng), moves);
                Move m = moves[rng() % cnt];
                Undo u{};
                make_move(st, m, u);
                nnue_update_acc(inc_r, inc_b, m, u.captured);

                NNUEAcc ref_r{}, ref_b{};
                nnue_refresh_acc(st, ref_r, ref_b);
                for (int i = 0; i < H1; ++i) {
                    double dr = std::abs(static_cast<double>(inc_r.v[i]) - static_cast<double>(ref_r.v[i]));
                    double db = std::abs(static_cast<double>(inc_b.v[i]) - static_cast<double>(ref_b.v[i]));
                    if (dr > max_acc_diff) max_acc_diff = dr;
                    if (db > max_acc_diff) max_acc_diff = db;
                }

                float v_inc = nnue_eval_stm(st, inc_r, inc_b);
                float v_ref = nnue_eval_stm(st, ref_r, ref_b);
                CHECK(v_inc >= EVAL_MIN && v_inc <= EVAL_MAX, "NNUE eval out of isolation range");
                double de = std::abs(static_cast<double>(v_inc) - static_cast<double>(v_ref));
                if (de > max_eval_diff) max_eval_diff = de;
                ++steps;
            }
        }
        CHECK(max_acc_diff < 1e-5, "Incremental accumulator drifted >= 1e-5");
        CHECK(max_eval_diff < 1e-5, "Incremental NNUE eval drifted >= 1e-5");
    } else {
        // Embedded V2 network: verify bit-exact 8-way invariance & scalar==avx2 across 500 states
        double max_v2_sym = 0.0;
        double max_v2_sa  = 0.0;
        for (int i = 0; i < 500; ++i) {
            State st = make_random_state(rng, 1 + static_cast<int>(rng() % 6),
                                         1 + static_cast<int>(rng() % 6),
                                         static_cast<uint8_t>(rng() & 1));
            float vs = nnue_eval_v2_scalar(net, st);
            float va = nnue_eval_v2_avx2(net, st);
            CHECK(vs >= EVAL_MIN && vs <= EVAL_MAX, "V2 NNUE eval out of isolation range");
            max_v2_sa = std::max(max_v2_sa, std::abs(static_cast<double>(vs) - va));
            if (net.arch == NNUE_ARCH_V2_PROTO_B) {
                int8_t cpos[NUM_PIECES];
                uint8_t mr = 0, mb = 0;
                uint8_t diag = canonicalize_pos_8way_with_diag(st, cpos, mr, mb);
                float vc = nnue_eval_v2_proto_b_from_canon(net, cpos, mr, mb, diag);
                CHECK(vc == va, "V2 Proto B from_canon must be bit-identical to direct eval");
            }
            CHECK(nnue_eval_direct_net(net, rotate_state_180(st)) == va, "V2 NNUE rot180 failed");
            for (int sym = 0; sym < 8; ++sym) {
                State t = st;
                if (sym & 1) t = mirror_state_diag(t);
                if (sym & 2) t = flip_state_numbers(t, RED);
                if (sym & 4) t = flip_state_numbers(t, BLUE);
                max_v2_sym = std::max(max_v2_sym, std::abs(static_cast<double>(nnue_eval_direct_net(net, t)) - va));
            }
            ++steps;
        }
        CHECK(max_v2_sym == 0.0, "V2 embedded NNUE 8-way symmetry must be 0.0");
        CHECK(max_v2_sa < 1e-6, "V2 scalar vs AVX2 mismatch");
    }

    // Verify 180-deg perspective invariance: eval(st) == eval(rotate_180(st))
    for (int i = 0; i < 100; ++i) {
        State st = make_random_state(rng, 1 + static_cast<int>(rng() % 6),
                                     1 + static_cast<int>(rng() % 6),
                                     static_cast<uint8_t>(rng() & 1));
        State rot = rotate_state_180(st);
        NNUEAcc ar1{}, ab1{}, ar2{}, ab2{};
        nnue_refresh_acc(st, ar1, ab1);
        nnue_refresh_acc(rot, ar2, ab2);
        float v1 = nnue_eval_stm(st, ar1, ab1);
        float v2 = nnue_eval_stm(rot, ar2, ab2);
        CHECK(std::abs(v1 - v2) < 1e-5f, "NNUE 180-deg perspective invariance failed");
    }

    std::cout << "[PASS] T4: RaceTable (15625x26 exact, 8-way sym==0.0) & NNUE incremental (H1=" << H1
              << ", " << steps << " steps, max_acc_diff=" << std::scientific << max_acc_diff
              << ", max_eval_diff=" << max_eval_diff << std::fixed << " < 1e-5)\n";
    return true;
}

// ============================================================
// T5: Extended Bit-Exact Equivalence (Design2.md Section 8.1):
//     Per-Piece + Star2 reuse + 2-way Interval TT + 8-way Chance TT + 16 MB evalCache
//     vs Unpruned Expectiminimax across 500 states x 8 transforms x multi-depth x multi-window
//     Pass criterion: max error STRICTLY == 0.0
// ============================================================
bool test_T5_star1_star2_tt_equivalence() {
    init_core();
    clear_search_tt();
    clear_eval_cache();

    std::mt19937_64 rng(0x57A257A2ULL);
    std::uniform_int_distribution<int> d6(1, 6);

    double max_full_diff = 0.0;
    double max_root_diff = 0.0;
    uint64_t total_unpruned_nodes = 0;
    uint64_t total_pruned_nodes   = 0;

    SearchConfig cfg_pruned{};
    cfg_pruned.use_nnue              = false;
    cfg_pruned.use_star2             = true;
    cfg_pruned.use_per_piece         = true;
    cfg_pruned.use_tt                = true;
    cfg_pruned.use_canon8_tt         = true;
    cfg_pruned.use_canon8_eval_cache = true;
    cfg_pruned.use_eval_cache        = true;
    cfg_pruned.use_tb_1v1            = true;
    cfg_pruned.use_tb_2v1            = false;
    cfg_pruned.use_tb_k4             = false;

    SearchConfig cfg_unpruned = cfg_pruned;
    cfg_unpruned.use_star2      = false;
    cfg_unpruned.use_per_piece  = false;
    cfg_unpruned.use_tt         = false;
    cfg_unpruned.use_eval_cache = false;

    const float sub_windows[4][2] = {
        {0.0f, 0.5f},
        {0.5f, 1.0f},
        {0.2f, 0.8f},
        {0.4f, 0.6f}
    };

    const int NUM_POS = 500;
    for (int i = 0; i < NUM_POS; ++i) {
        int nr = 1 + static_cast<int>(rng() % 6);
        int nb = 1 + static_cast<int>(rng() % 6);
        uint8_t stm = static_cast<uint8_t>(rng() & 1);
        State st = make_random_state(rng, nr, nb, stm);

        // Multi-depth coverage: d=1, d=2, d=3, and d=4 batch
        int depth = (i < 50) ? 1 : ((i < 150) ? 2 : ((i < 440) ? 3 : 4));

        // Periodically clear TT to test cold start & warm multi-transform persistence
        if (i % 50 == 0) {
            clear_search_tt();
            clear_eval_cache();
        }

        uint64_t nu = 0;
        float v_true = search_chance_window_exact(st, depth, 0.0f, 1.0f, cfg_unpruned, false, nullptr, &nu);
        total_unpruned_nodes += nu;

        // Stress-test ALL 8 symmetry transforms + multiple sub-windows sharing the SAME live 8-way interval TT!
        for (int sym = 0; sym < 8; ++sym) {
            State t = st;
            if (sym & 1) t = mirror_state_diag(t);
            if (sym & 2) t = flip_state_numbers(t, RED);
            if (sym & 4) t = flip_state_numbers(t, BLUE);

            // Sub-window checks (populates TT with LOWER & UPPER bounds and triggers interval intersection!)
            if (sym < 4) {
                float a = sub_windows[sym][0];
                float b = sub_windows[sym][1];
                float vw = search_chance_window_exact(t, depth, a, b, cfg_pruned, true);
                if (v_true > a && v_true < b) {
                    double d = std::abs(static_cast<double>(vw) - static_cast<double>(v_true));
                    if (d != 0.0) {
                        std::cerr << "  [FAIL] Sub-window exact mismatch at i=" << i << " d=" << depth
                                  << " sym=" << sym << " [" << a << "," << b << "] true=" << v_true
                                  << " got=" << vw << " diff=" << d << "\n";
                        ++g_failures;
                        return false;
                    }
                } else if (v_true <= a) {
                    CHECK(vw <= a && vw >= v_true - 1e-7f, "Sub-window upper bound violated");
                } else {
                    CHECK(vw >= b && vw <= v_true + 1e-7f, "Sub-window lower bound violated");
                }
            }

            // Full-window check across ALL 8 transforms: MUST be strictly == 0.0!
            uint64_t np_sym = 0;
            float vp = search_chance_window_exact(t, depth, 0.0f, 1.0f, cfg_pruned, true, nullptr, &np_sym);
            if (sym == 0) total_pruned_nodes += np_sym;
            double diff = std::abs(static_cast<double>(vp) - static_cast<double>(v_true));
            if (diff > max_full_diff) max_full_diff = diff;
            if (diff != 0.0) {
                std::cerr << "  [FAIL] Chance mismatch at i=" << i << " d=" << depth
                          << " sym=" << sym << " unpruned=" << v_true << " pruned=" << vp
                          << " diff=" << diff << "\n";
                ++g_failures;
                return false;
            }
        }

        // Root decision equivalence check
        int dice = d6(rng);
        Move best_u{0, 0, 0}, best_p{0, 0, 0};
        float rv_u = search_root_exact(st, dice, depth, cfg_unpruned, false, best_u);
        float rv_p = search_root_exact(st, dice, depth, cfg_pruned, true, best_p);
        double rdiff = std::abs(static_cast<double>(rv_u) - static_cast<double>(rv_p));
        if (rdiff > max_root_diff) max_root_diff = rdiff;
        if (rdiff != 0.0) {
            std::cerr << "  [FAIL] Root mismatch at i=" << i << " d=" << depth
                      << " unpruned=" << rv_u << " pruned=" << rv_p << " diff=" << rdiff << "\n";
            ++g_failures;
            return false;
        }
    }

    // Also verify bit-exact 0.0 equivalence with canonicalized NNUE (+ TB4 if loaded) AND Race-CDF evaluators,
    // plus strict_exact_depth_tt, cold-vs-warm cache, and cross-model TT isolation on shared SearchTables!
    CHECK(nnue_init_from_embedded(), "nnue init for T5");
    tb_k4_load("data/tb_k4.bin"); // Optional: if present, exercises full H64 + TB4 combination
    for (int mode = 0; mode < 2; ++mode) {
        clear_search_tt();
        clear_eval_cache();
        SearchConfig cp = cfg_pruned;
        SearchConfig cu = cfg_unpruned;
        cp.use_nnue      = (mode == 0);
        cu.use_nnue      = (mode == 0);
        cp.use_race_eval = (mode == 1);
        cu.use_race_eval = (mode == 1);
        cp.use_tb_k4     = tb_k4_is_loaded();
        cu.use_tb_k4     = tb_k4_is_loaded();
        cp.strict_exact_depth_tt = true;
        for (int i = 0; i < 60; ++i) {
            State st = make_random_state(rng, 1 + static_cast<int>(rng() % 6),
                                         1 + static_cast<int>(rng() % 6),
                                         static_cast<uint8_t>(rng() & 1));
            int depth = (i < 45) ? 3 : 2;
            float vu = search_chance_window_exact(st, depth, 0.0f, 1.0f, cu, false);
            for (int sym = 0; sym < 8; ++sym) {
                State t = st;
                if (sym & 1) t = mirror_state_diag(t);
                if (sym & 2) t = flip_state_numbers(t, RED);
                if (sym & 4) t = flip_state_numbers(t, BLUE);
                float vp = search_chance_window_exact(t, depth, 0.0f, 1.0f, cp, true);
                if (vp != vu) {
                    std::cerr << "  [FAIL] T5 mode=" << mode << " mismatch at i=" << i
                              << " sym=" << sym << " vu=" << vu << " vp=" << vp << "\n";
                    ++g_failures;
                    return false;
                }
            }
        }
    }

    // Phase 4A T5 extensions:
    // (a) Multi-depth sequential visits (d=3 then d=2) with strict_exact_depth_tt=true on warm TT
    // (b) Cross-model alternating calls (H64 NNUE <-> Race-CDF <-> Heuristic) on SAME SearchTables
    // (c) Cold vs warm isolated SearchTables exactness
    {
        SearchTables shared_tbl(16, 16);
        shared_tbl.warmup();
        SearchConfig cfg_h64 = cfg_pruned;
        cfg_h64.use_nnue              = true;
        cfg_h64.use_tb_k4             = tb_k4_is_loaded();
        cfg_h64.strict_exact_depth_tt = true;

        SearchConfig cfg_race = cfg_pruned;
        cfg_race.use_nnue              = false;
        cfg_race.use_race_eval         = true;
        cfg_race.use_tb_k4             = tb_k4_is_loaded();
        cfg_race.strict_exact_depth_tt = true;

        SearchConfig cfg_heur = cfg_pruned;
        cfg_heur.use_nnue              = false;
        cfg_heur.use_race_eval         = false;
        cfg_heur.use_tb_k4             = false;
        cfg_heur.strict_exact_depth_tt = true;

        for (int i = 0; i < 40; ++i) {
            State st = make_random_state(rng, 2 + static_cast<int>(rng() % 5),
                                         2 + static_cast<int>(rng() % 5),
                                         static_cast<uint8_t>(rng() & 1));
            // Populate shared_tbl at depth=3 with H64, then query depth=2 with strict_exact_depth_tt=true
            float h64_d3 = search_chance_window_exact(st, 3, 0.0f, 1.0f, cfg_h64, true, nullptr, nullptr, &shared_tbl);
            float h64_d2_warm = search_chance_window_exact(st, 2, 0.0f, 1.0f, cfg_h64, true, nullptr, nullptr, &shared_tbl);
            float h64_d2_ref  = search_chance_window_exact(st, 2, 0.0f, 1.0f, cfg_h64, false);
            CHECK(h64_d2_warm == h64_d2_ref, "T5 strict_exact_depth_tt d3->d2 mismatch");

            // Alternate Race-CDF and Heuristic on the EXACT SAME warm shared_tbl without clearing!
            float race_d2_warm = search_chance_window_exact(st, 2, 0.0f, 1.0f, cfg_race, true, nullptr, nullptr, &shared_tbl);
            float race_d2_ref  = search_chance_window_exact(st, 2, 0.0f, 1.0f, cfg_race, false);
            CHECK(race_d2_warm == race_d2_ref, "T5 cross-model Race vs H64 TT pollution");

            float heur_d2_warm = search_chance_window_exact(st, 2, 0.0f, 1.0f, cfg_heur, true, nullptr, nullptr, &shared_tbl);
            float heur_d2_ref  = search_chance_window_exact(st, 2, 0.0f, 1.0f, cfg_heur, false);
            CHECK(heur_d2_warm == heur_d2_ref, "T5 cross-model Heur vs H64 TT pollution");

            // Re-query H64 d3 on warm shared_tbl -> must still match cold reference
            float h64_d3_again = search_chance_window_exact(st, 3, 0.0f, 1.0f, cfg_h64, true, nullptr, nullptr, &shared_tbl);
            CHECK(h64_d3_again == h64_d3, "T5 warm H64 d3 drift after cross-model calls");
        }
    }

    // Phase 4B T5 extensions:
    // (d) Raw Zobrist TT / evalCache + Single-pass canon8 + Internal PVS + evalCache/history ordering (H64 + TB4)
    // (e) Root Aspiration Window (delta=0.02 & 0.04) + Root PVS/Scout + Internal PVS via search_best_move
    //     vs unpruned search_root_exact across depth 4 (strictly == 0.0!)
    {
        SearchTables tbl_raw(16, 16);
        SearchTables tbl_c8(16, 16);
        tbl_raw.warmup();
        tbl_c8.warmup();

        SearchConfig cfg_4b_raw{};
        cfg_4b_raw.use_nnue              = true;
        cfg_4b_raw.use_star2             = true;
        cfg_4b_raw.use_per_piece         = true;
        cfg_4b_raw.use_tt                = true;
        cfg_4b_raw.use_canon8_tt         = false;
        cfg_4b_raw.use_canon8_eval_cache = false;
        cfg_4b_raw.use_eval_cache        = true;
        cfg_4b_raw.use_tb_1v1            = true;
        cfg_4b_raw.use_tb_2v1            = false;
        cfg_4b_raw.use_tb_k4             = tb_k4_is_loaded();
        cfg_4b_raw.strict_exact_depth_tt = true;
        cfg_4b_raw.use_aspiration        = true;
        cfg_4b_raw.aspiration_delta      = 0.02f; // Tight delta to force frequent aspiration re-searches!
        cfg_4b_raw.use_root_pvs          = true;
        cfg_4b_raw.use_internal_pvs      = true;
        cfg_4b_raw.use_eval_cache_order  = true;
        cfg_4b_raw.use_history_order     = true;
        cfg_4b_raw.time_limit_ms         = 0;

        SearchConfig cfg_4b_c8 = cfg_4b_raw;
        cfg_4b_c8.use_canon8_eval_cache = true;
        cfg_4b_c8.aspiration_delta      = 0.04f;

        SearchConfig cfg_ref = cfg_4b_raw;
        cfg_ref.use_star2             = false;
        cfg_ref.use_per_piece         = false;
        cfg_ref.use_tt                = false;
        cfg_ref.use_eval_cache        = false;
        cfg_ref.use_aspiration        = false;
        cfg_ref.use_root_pvs          = false;
        cfg_ref.use_internal_pvs      = false;
        cfg_ref.use_eval_cache_order  = false;
        cfg_ref.use_history_order     = false;

        for (int i = 0; i < 60; ++i) {
            State st = make_random_state(rng, 2 + static_cast<int>(rng() % 5),
                                         2 + static_cast<int>(rng() % 5),
                                         static_cast<uint8_t>(rng() & 1));
            int depth = (i < 40) ? 3 : 4;
            int dice  = d6(rng);

            // Chance node exactness with internal PVS + raw Zobrist + single-pass canon8
            float ref_ch = search_chance_window_exact(st, depth, 0.0f, 1.0f, cfg_ref, false);
            float p_raw  = search_chance_window_exact(st, depth, 0.0f, 1.0f, cfg_4b_raw, true, nullptr, nullptr, &tbl_raw);
            float p_c8   = search_chance_window_exact(st, depth, 0.0f, 1.0f, cfg_4b_c8, true, nullptr, nullptr, &tbl_c8);
            CHECK(p_raw == ref_ch, "T5 Phase 4B raw-Zobrist + internal PVS chance mismatch");
            CHECK(p_c8  == ref_ch, "T5 Phase 4B single-pass canon8 + internal PVS chance mismatch");

            // Sub-window checks with internal PVS
            if (i < 25) {
                for (int w = 0; w < 4; ++w) {
                    float a = sub_windows[w][0], b = sub_windows[w][1];
                    float vw = search_chance_window_exact(st, depth, a, b, cfg_4b_raw, true, nullptr, nullptr, &tbl_raw);
                    if (ref_ch > a && ref_ch < b) {
                        CHECK(vw == ref_ch, "T5 Phase 4B sub-window internal PVS exact mismatch");
                    } else if (ref_ch <= a) {
                        CHECK(vw <= a && vw >= ref_ch - 1e-7f, "T5 Phase 4B sub-window upper bound violated");
                    } else {
                        CHECK(vw >= b && vw <= ref_ch + 1e-7f, "T5 Phase 4B sub-window lower bound violated");
                    }
                }
            }

            // Root exactness via search_root_exact (with root PVS + internal PVS)
            Move bm_ref{0, 0, 0}, bm_p{0, 0, 0};
            float ref_rt = search_root_exact(st, dice, depth, cfg_ref, false, bm_ref);
            float p_rt   = search_root_exact(st, dice, depth, cfg_4b_raw, true, bm_p, nullptr, nullptr, &tbl_raw);
            CHECK(p_rt == ref_rt, "T5 Phase 4B search_root_exact PVS mismatch");

            // Full iterative-deepening Root Aspiration + Root PVS + Internal PVS via search_best_move!
            cfg_4b_raw.max_depth = depth;
            cfg_4b_c8.max_depth  = depth;
            SearchResult sr_raw = search_best_move(st, dice, cfg_4b_raw, nullptr, &tbl_raw);
            SearchResult sr_c8  = search_best_move(st, dice, cfg_4b_c8, nullptr, &tbl_c8);
            if (sr_raw.stop_reason != SearchStopReason::ALL_TB_EXACT &&
                sr_raw.stop_reason != SearchStopReason::SINGLE_MOVE) {
                if (sr_raw.score != ref_rt || sr_c8.score != ref_rt) {
                    std::cerr << "  [FAIL] T5 4B Aspiration+PVS i=" << i << " d=" << depth
                              << " stop=" << static_cast<int>(sr_raw.stop_reason)
                              << " ref=" << std::setprecision(9) << ref_rt
                              << " raw=" << sr_raw.score << " c8=" << sr_c8.score << "\n";
                }
                CHECK(sr_raw.score == ref_rt, "T5 Phase 4B search_best_move Aspiration(0.02)+PVS mismatch");
                CHECK(sr_c8.score  == ref_rt, "T5 Phase 4B search_best_move Aspiration(0.04)+PVS mismatch");
            }
        }
    }

    // Phase 4D T5 extension: Strict Logit-MPC isolation & zero TT/exact_proven pollution
    {
        SearchTables shared_mpc_tbl(17, 17);
        shared_mpc_tbl.warmup();

        SearchConfig cfg_mpc{};
        cfg_mpc.max_depth             = 5;
        cfg_mpc.time_limit_ms         = 0;
        cfg_mpc.use_nnue              = true;
        cfg_mpc.use_star2             = true;
        cfg_mpc.use_per_piece         = true;
        cfg_mpc.use_tt                = true;
        cfg_mpc.use_canon8_tt         = false;
        cfg_mpc.use_canon8_eval_cache = false;
        cfg_mpc.use_eval_cache        = true;
        cfg_mpc.use_tb_1v1            = true;
        cfg_mpc.use_tb_k4             = tb_k4_is_loaded();
        cfg_mpc.use_aspiration        = true;
        cfg_mpc.aspiration_delta      = 0.06f;
        cfg_mpc.use_root_pvs          = true;
        cfg_mpc.use_eval_cache_order  = true;
        cfg_mpc.use_history_order     = true;
        cfg_mpc.use_mpc               = true;
        cfg_mpc.mpc_preset            = 0;
        cfg_mpc.mpc_margin_scale      = 1.0f;

        SearchConfig cfg_exact = cfg_mpc;
        cfg_exact.use_mpc               = false;
        cfg_exact.strict_exact_depth_tt = true;

        SearchConfig cfg_unp = cfg_exact;
        cfg_unp.use_star2      = false;
        cfg_unp.use_per_piece  = false;
        cfg_unp.use_tt         = false;
        cfg_unp.use_eval_cache = false;

        uint64_t total_mpc_cutoffs = 0;
        for (int i = 0; i < 40; ++i) {
            // k in [6..12] states: run MPC first to populate TT_FLAG_MPC entries in shared_mpc_tbl
            int nr = 3 + static_cast<int>(rng() % 4);
            int nb = 3 + static_cast<int>(rng() % 4);
            State st = make_random_state(rng, nr, nb, static_cast<uint8_t>(rng() & 1));
            int dice = d6(rng);
            SearchResult sr_m = search_best_move(st, dice, cfg_mpc, nullptr, &shared_mpc_tbl);
            total_mpc_cutoffs += sr_m.mpc_cutoffs;

            // Immediately run EXACT search at d=3 on the EXACT SAME warm TT: MUST ignore TT_FLAG_MPC and match unpruned 0.0!
            float v_unp = search_chance_window_exact(st, 3, 0.0f, 1.0f, cfg_unp, false);
            float v_ex  = search_chance_window_exact(st, 3, 0.0f, 1.0f, cfg_exact, true, nullptr, nullptr, &shared_mpc_tbl);
            CHECK(v_ex == v_unp, "T5 Phase 4D MPC polluted exact TT lookup!");
        }
        CHECK(total_mpc_cutoffs > 0, "T5 Phase 4D MPC should trigger cutoffs on k>=6 d=5 states");

        // Verify k <= 5 NEVER triggers MPC (0 probes, bit-exact match with use_mpc=false)
        for (int i = 0; i < 30; ++i) {
            int nr = (i % 2 == 0) ? 3 : 2;
            int nb = (i % 2 == 0) ? 2 : 3; // k = 5
            State st = make_random_state(rng, nr, nb, static_cast<uint8_t>(rng() & 1));
            int dice = d6(rng);
            shared_mpc_tbl.clear_tt();
            cfg_mpc.max_depth   = 4;
            cfg_exact.max_depth = 4;
            cfg_exact.strict_exact_depth_tt = false;
            SearchResult sr_m = search_best_move(st, dice, cfg_mpc, nullptr, &shared_mpc_tbl);
            shared_mpc_tbl.clear_tt();
            SearchResult sr_e = search_best_move(st, dice, cfg_exact, nullptr, &shared_mpc_tbl);
            CHECK(sr_m.mpc_probes == 0 && sr_m.mpc_cutoffs == 0, "T5 Phase 4D MPC must never fire for k<=5");
            CHECK(sr_m.score == sr_e.score && sr_m.best_move == sr_e.best_move,
                  "T5 Phase 4D k<=5 with use_mpc=true must be bit-identical to use_mpc=false");
        }
    }

    double reduction = static_cast<double>(total_unpruned_nodes) /
                       std::max<double>(1.0, static_cast<double>(total_pruned_nodes));
    std::cout << "[PASS] T5: Per-Piece + Star2 + Aspiration + Root/Internal PVS + Interval TT + evalCache ("
              << NUM_POS << "x8 states + 4B exact suite, max_full_diff=" << std::scientific
              << max_full_diff << ", max_root_diff=" << max_root_diff << std::fixed
              << " == 0.0, node_reduction=" << std::setprecision(2) << reduction << "x)\n";
    return true;
}

// ============================================================
// T6: Endgame tables symmetry, endpoint preservation & brute-force cross-check
// ============================================================
bool test_T6_endgame_tables() {
    init_core();
    std::mt19937_64 rng(0xE1D6A3EULL);

    // 6a. 1v1 embedded table: all 553 states strictly {0,1}, diagonal symmetry, Bellman exactness
    {
        for (int r = 0; r < 24; ++r) {
            for (int b = 1; b < 25; ++b) {
                if (r == b) continue;
                float v = tb_1v1_lookup(r, b, RED);
                CHECK(v == 0.0f || v == 1.0f, "1v1 table must contain only exact 0.0f or 1.0f");

                float vm = tb_1v1_lookup(mirror_sq_diag(r), mirror_sq_diag(b), RED);
                CHECK(v == vm, "1v1 diagonal symmetry failed");

                float vrot = tb_1v1_lookup(rotate_sq_180(r), rotate_sq_180(b), BLUE);
                CHECK(v == vrot, "1v1 180-deg rotation symmetry failed");
            }
        }

        // Cross-check 80 random 1v1 positions against independent brute-force Expectiminimax (no TB!)
        for (int i = 0; i < 80; ++i) {
            uint8_t stm = static_cast<uint8_t>(rng() & 1);
            State st = make_random_state(rng, 1, 1, stm);
            int p_stm = -1, p_opp = -1;
            for (int p = 0; p < 12; ++p) {
                if (st.pos[p] >= 0) {
                    if (piece_side(p) == stm) p_stm = p;
                    else p_opp = p;
                }
            }
            float tb_v = tb_1v1_lookup(st.pos[p_stm], st.pos[p_opp], stm);
            float bf_v = search_chance_fixed_depth(st, 20, false, false, false, false);
            CHECK(std::abs(tb_v - bf_v) < 1e-6f, "1v1 table vs brute-force search mismatch");
        }
    }

    // 6b. Optional legacy 2v1 / 1v2 f32-vs-u16 cross-check (if offline intermediate files are present)
    {
        std::string f32_path = "train/workspace/tb/tb_2v1_f32.tb";
        std::string u16_path = "train/workspace/tb/tb_2v1_u16.tb";
        if (std::filesystem::exists(f32_path) && std::filesystem::exists(u16_path)) {

        // Read raw arrays to check EVERY SINGLE entry for endpoint preservation & error bound
        std::ifstream f32_in(f32_path, std::ios::binary);
        std::ifstream u16_in(u16_path, std::ios::binary);
        TbFileHeader h32{}, h16{};
        f32_in.read(reinterpret_cast<char*>(&h32), sizeof(h32));
        u16_in.read(reinterpret_cast<char*>(&h16), sizeof(h16));
        CHECK(h32.magic == TB_MAGIC_2V1 && h16.magic == TB_MAGIC_2V1, "Bad 2v1 magic");
        CHECK(h32.format == 0 && h16.format == 1, "Bad 2v1 formats");
        CHECK(h32.states_per_group == h16.states_per_group, "2v1 group size mismatch");

        size_t total = 2ULL * h32.num_groups * h32.states_per_group;
        std::vector<float>    v32(total);
        std::vector<uint16_t> v16(total);
        f32_in.read(reinterpret_cast<char*>(v32.data()), static_cast<std::streamsize>(total * sizeof(float)));
        u16_in.read(reinterpret_cast<char*>(v16.data()), static_cast<std::streamsize>(total * sizeof(uint16_t)));

        double max_u16_err = 0.0;
        int exact_0 = 0, exact_1 = 0, interior = 0;
        for (size_t i = 0; i < total; ++i) {
            float p = v32[i];
            uint16_t q = v16[i];
            if (p == 0.0f) {
                CHECK(q == 0u, "True 0.0 must map strictly to u16 == 0");
                ++exact_0;
            } else if (p == 1.0f) {
                CHECK(q == 65535u, "True 1.0 must map strictly to u16 == 65535");
                ++exact_1;
            } else {
                CHECK(q >= 1u && q <= 65534u, "Interior (0,1) prob must map strictly to [1,65534]");
                ++interior;
            }
            double err = std::abs(static_cast<double>(p) - static_cast<double>(dequantize_prob_u16(q)));
            if (err > max_u16_err) max_u16_err = err;
        }
        CHECK(max_u16_err <= 1.53e-5, "u16 quantization error exceeded 1.53e-5");

        // Test runtime tb_2v1_probe across symmetries & brute-force Expectiminimax
        CHECK(tb_2v1_load(f32_path), "tb_2v1_load(f32) failed");
        for (int i = 0; i < 200; ++i) {
            bool is_2v1 = (i % 2 == 0);
            uint8_t stm = static_cast<uint8_t>(rng() & 1);
            int nr = (stm == RED) ? (is_2v1 ? 2 : 1) : (is_2v1 ? 1 : 2);
            int nb = 3 - nr;
            State st = make_random_state(rng, nr, nb, stm);

            float v0 = -1.0f, vm = -1.0f, vr = -1.0f, vf0 = -1.0f, vf1 = -1.0f;
            CHECK(tb_2v1_probe(st, v0), "tb_2v1_probe failed");
            CHECK(tb_2v1_probe(mirror_state_diag(st), vm), "mirror probe failed");
            CHECK(tb_2v1_probe(rotate_state_180(st), vr), "rot180 probe failed");
            CHECK(tb_2v1_probe(flip_side_numbers(st, RED), vf0), "red flip probe failed");
            CHECK(tb_2v1_probe(flip_side_numbers(st, BLUE), vf1), "blue flip probe failed");

            CHECK(std::abs(v0 - vm) < 1e-6f, "2v1/1v2 diagonal symmetry mismatch");
            CHECK(std::abs(v0 - vr) < 1e-6f, "2v1/1v2 180-deg rotation mismatch");
            CHECK(std::abs(v0 - vf0) < 1e-6f, "2v1/1v2 Red number reversal mismatch");
            CHECK(std::abs(v0 - vf1) < 1e-6f, "2v1/1v2 Blue number reversal mismatch");
        }

        // Cross-check 40 near-endgame 2v1/1v2 states against independent brute-force Expectiminimax!
        for (int i = 0; i < 40; ++i) {
            bool is_2v1 = (i % 2 == 0);
            uint8_t stm = static_cast<uint8_t>(rng() & 1);
            int nr = (stm == RED) ? (is_2v1 ? 2 : 1) : (is_2v1 ? 1 : 2);
            int nb = 3 - nr;
            State st = make_random_state(rng, nr, nb, stm, 2, 2); // close to goal for fast exact BF
            float tb_v = -1.0f;
            CHECK(tb_2v1_probe(st, tb_v), "tb_2v1_probe failed");
            float bf_v = search_chance_fixed_depth(st, 20, false, false, false, false);
            CHECK(std::abs(tb_v - bf_v) < 1e-5f, "2v1/1v2 table vs brute-force search mismatch");
        }

        // Also reload u16 table to confirm runtime u16 probe works seamlessly
        CHECK(tb_2v1_load(u16_path), "tb_2v1_load(u16) failed");

        std::cout << "  [T6 detail] 2v1/1v2 u16 verified: total=" << total
                  << " (0:" << exact_0 << ", 1:" << exact_1 << ", mid:" << interior
                  << "), max_err=" << std::scientific << max_u16_err << std::fixed << "\n";
        }
    }

    // 6c. Optional legacy 2v2 f32 table check (if offline intermediate file is present)
    {
        std::string p22 = "train/workspace/tb/tb_2v2_f32.tb";
        if (std::filesystem::exists(p22)) {
        std::ifstream ifs(p22, std::ios::binary);
        TbFileHeader hdr{};
        ifs.read(reinterpret_cast<char*>(&hdr), sizeof(hdr));
        CHECK(hdr.magic == TB_MAGIC_2V2 && hdr.version == 1 && hdr.format == 0 && hdr.num_groups == 81,
              "Invalid tb_2v2_f32.tb header");

        // Build shared canonical diag map for 2v2
        std::vector<int> full_to_diag;
        int cnt = build_spatial_4_diag_map(full_to_diag);
        CHECK(cnt == static_cast<int>(hdr.states_per_group), "2v2 diag count mismatch");

        auto probe_2v2 = [&](const State& st) -> float {
            uint8_t me = st.stm;
            uint8_t opp = static_cast<uint8_t>(me ^ 1u);
            int ra = -1, rb = -1, ba = -1, bb = -1;
            for (int i = 0; i < 6; ++i) {
                if ((st.mask[me] >> i) & 1)  { if (ra < 0) ra = i; else rb = i; }
                if ((st.mask[opp] >> i) & 1) { if (ba < 0) ba = i; else bb = i; }
            }
            auto gsq = [&](uint8_t side, int idx) {
                int s = st.pos[make_piece(side, idx)];
                return (me == RED) ? s : rotate_sq_180(s);
            };
            int r1 = gsq(me, ra), r2 = gsq(me, rb);
            int b1 = gsq(opp, ba), b2 = gsq(opp, bb);
            PairCanon pr = canonicalize_pair(ra, rb);
            PairCanon pb = canonicalize_pair(ba, bb);
            if (pr.swapped) std::swap(r1, r2);
            if (pb.swapped) std::swap(b1, b2);
            int full = tb_spatial_2v2_index(r1, r2, b1, b2);
            uint64_t idx = static_cast<uint64_t>(pr.group * 9 + pb.group) * hdr.states_per_group +
                           static_cast<uint64_t>(full_to_diag[full]);
            ifs.seekg(static_cast<std::streamoff>(sizeof(hdr) + idx * sizeof(float)));
            float val = 0.0f;
            ifs.read(reinterpret_cast<char*>(&val), sizeof(float));
            return val;
        };

        // Check all 8 symmetry transformations + 180-deg rotation on 150 random 2v2 positions
        for (int i = 0; i < 150; ++i) {
            State st = make_random_state(rng, 2, 2, static_cast<uint8_t>(rng() & 1));
            float base = probe_2v2(st);
            CHECK(base >= 0.0f && base <= 1.0f, "2v2 value out of [0,1]");
            CHECK(std::abs(base - probe_2v2(rotate_state_180(st))) < 1e-6f, "2v2 rot180 mismatch");

            for (int sym = 0; sym < 8; ++sym) {
                State t = st;
                if (sym & 1) t = mirror_state_diag(t);
                if (sym & 2) t = flip_side_numbers(t, RED);
                if (sym & 4) t = flip_side_numbers(t, BLUE);
                CHECK(std::abs(base - probe_2v2(t)) < 1e-6f, "2v2 8x symmetry mismatch");
            }
        }

        // Cross-check 25 near-endgame 2v2 positions against independent full-depth brute-force!
        for (int i = 0; i < 25; ++i) {
            State st = make_random_state(rng, 2, 2, static_cast<uint8_t>(rng() & 1), 3, 1);
            float tb_v = probe_2v2(st);
            float bf_v = search_chance_fixed_depth(st, 20, false, false, false, false);
            CHECK(std::abs(tb_v - bf_v) < 1e-5f, "2v2 table vs brute-force search mismatch");
        }
        }
    }

    // 6d. Complete k <= 4 unified mmap tablebase (data/tb_k4.bin): 2v1/1v2 + 3v1/1v3 + 2v2 + fallback
    {
        // Graceful fallback when file missing
        CHECK(!tb_k4_load("nonexistent_tb_k4_file.bin"), "Missing tb_k4 file must return false");
        CHECK(!tb_k4_is_loaded(), "tb_k4_is_loaded must be false after failed load");

        std::string pk4 = std::filesystem::exists("data/tb_k4.bin")
                              ? "data/tb_k4.bin"
                              : "train/workspace/tb/tb_k4.bin";
        CHECK(std::filesystem::exists(pk4), "Missing data/tb_k4.bin (run endgame_solver first)");
        CHECK(tb_k4_load(pk4), "tb_k4_load(tb_k4.bin) failed");
        CHECK(tb_k4_is_loaded(), "tb_k4_is_loaded must be true");

        // Optional exact f32 3v1 reference check if intermediate file is present
        std::string p31 = "train/workspace/tb/tb_3v1_f32.tb";
        bool has_f31 = std::filesystem::exists(p31);
        std::vector<int> map3v1;
        int d3v1 = 0;
        std::vector<float> f31, f13;
        if (has_f31) {
            std::ifstream f31_in(p31, std::ios::binary);
            TbFileHeader h31{};
            f31_in.read(reinterpret_cast<char*>(&h31), sizeof(h31));
            CHECK(h31.magic == TB_MAGIC_3V1 && h31.version == 1 && h31.num_groups == TB_NUM_TRIPLE_GROUPS,
                  "Bad tb_3v1_f32.tb header");
            d3v1 = build_spatial_3v1_diag_map(map3v1);
            CHECK(d3v1 == static_cast<int>(h31.states_per_group), "3v1 diag count mismatch");
            size_t cnt31 = static_cast<size_t>(h31.num_groups) * h31.states_per_group;
            f31.resize(cnt31);
            f13.resize(cnt31);
            f31_in.read(reinterpret_cast<char*>(f31.data()), static_cast<std::streamsize>(cnt31 * sizeof(float)));
            f31_in.read(reinterpret_cast<char*>(f13.data()), static_cast<std::streamsize>(cnt31 * sizeof(float)));
        }

        // Check 8-way symmetry + 180-deg rotation + endpoint preservation across 500 random 2v1/1v2/3v1/1v3/2v2 states
        double max_k4_err = 0.0;
        for (int i = 0; i < 500; ++i) {
            int kind = i % 5; // 0: 3v1, 1: 1v3, 2: 2v2, 3: 2v1, 4: 1v2
            uint8_t stm = static_cast<uint8_t>(rng() & 1);
            int nr = 2, nb = 2;
            if (kind == 0) { nr = (stm == RED) ? 3 : 1; nb = 4 - nr; }
            else if (kind == 1) { nr = (stm == RED) ? 1 : 3; nb = 4 - nr; }
            else if (kind == 3) { nr = (stm == RED) ? 2 : 1; nb = 3 - nr; }
            else if (kind == 4) { nr = (stm == RED) ? 1 : 2; nb = 3 - nr; }
            State st = make_random_state(rng, nr, nb, stm);

            float v0 = -1.0f;
            uint16_t q0 = 0;
            CHECK(tb_k4_probe(st, v0) && tb_k4_probe_raw_u16(st, q0), "tb_k4_probe failed");
            CHECK(v0 >= 0.0f && v0 <= 1.0f, "tb_k4 value out of [0,1]");
            CHECK((q0 == 0u) == (v0 == 0.0f), "tb_k4 u16==0 endpoint consistency failed");
            CHECK((q0 == 65535u) == (v0 == 1.0f), "tb_k4 u16==65535 endpoint consistency failed");

            float vr = -1.0f;
            CHECK(tb_k4_probe(rotate_state_180(st), vr), "tb_k4 rot180 probe failed");
            CHECK(v0 == vr, "tb_k4 180-deg rotation symmetry must be exact");

            for (int sym = 0; sym < 8; ++sym) {
                State t = st;
                if (sym & 1) t = mirror_state_diag(t);
                if (sym & 2) t = flip_state_numbers(t, RED);
                if (sym & 4) t = flip_state_numbers(t, BLUE);
                float vt = -1.0f;
                CHECK(tb_k4_probe(t, vt), "tb_k4 sym probe failed");
                CHECK(vt == v0, "tb_k4 8-way symmetry must be exact 0.0 diff");
            }

            if (has_f31 && (kind == 0 || kind == 1)) {
                uint8_t me = st.stm, opp = static_cast<uint8_t>(me ^ 1u);
                auto gsq = [&](uint8_t side, int idx0) {
                    int s = st.pos[make_piece(side, idx0)];
                    return (me == RED) ? s : rotate_sq_180(s);
                };
                float ref = 0.0f;
                if (kind == 0) {
                    int idx[3], c = 0, op = 0;
                    for (int k = 0; k < 6; ++k) {
                        if ((st.mask[me] >> k) & 1) idx[c++] = k;
                        if ((st.mask[opp] >> k) & 1) op = k;
                    }
                    int r1 = gsq(me, idx[0]), r2 = gsq(me, idx[1]), r3 = gsq(me, idx[2]), b = gsq(opp, op);
                    TripleCanon tc = canonicalize_triple(idx[0], idx[1], idx[2]);
                    if (tc.reversed) std::swap(r1, r3);
                    ref = f31[static_cast<size_t>(tc.group) * d3v1 + map3v1[tb_spatial_3v1_index(r1, r2, r3, b)]];
                } else {
                    int idx[3], c = 0, mp = 0;
                    for (int k = 0; k < 6; ++k) {
                        if ((st.mask[me] >> k) & 1) mp = k;
                        if ((st.mask[opp] >> k) & 1) idx[c++] = k;
                    }
                    int r = gsq(me, mp), b1 = gsq(opp, idx[0]), b2 = gsq(opp, idx[1]), b3 = gsq(opp, idx[2]);
                    TripleCanon tc = canonicalize_triple(idx[0], idx[1], idx[2]);
                    if (tc.reversed) std::swap(b1, b3);
                    ref = f13[static_cast<size_t>(tc.group) * d3v1 + map3v1[tb_spatial_1v3_index(r, b1, b2, b3)]];
                }
                if (ref == 0.0f) CHECK(q0 == 0u, "3v1/1v3 true 0.0 must map strictly to u16==0");
                else if (ref == 1.0f) CHECK(q0 == 65535u, "3v1/1v3 true 1.0 must map strictly to u16==65535");
                else CHECK(q0 >= 1u && q0 <= 65534u, "3v1/1v3 interior prob aliased endpoint!");
                max_k4_err = std::max(max_k4_err, std::abs(static_cast<double>(v0) - static_cast<double>(ref)));
            }
        }
        CHECK(max_k4_err <= 1.53e-5, "tb_k4 u16 quantization error exceeded 1.53e-5");

        // Independent brute-force Expectiminimax cross-check directly against data/tb_k4.bin across 2v1/1v2, 3v1/1v3, 2v2!
        double max_bf_err = 0.0;
        for (int i = 0; i < 60; ++i) {
            int kind = i % 5;
            uint8_t stm = static_cast<uint8_t>(rng() & 1);
            int nr = 2, nb = 2;
            if (kind == 0) { nr = (stm == RED) ? 3 : 1; nb = 4 - nr; }
            else if (kind == 1) { nr = (stm == RED) ? 1 : 3; nb = 4 - nr; }
            else if (kind == 3) { nr = (stm == RED) ? 2 : 1; nb = 3 - nr; }
            else if (kind == 4) { nr = (stm == RED) ? 1 : 2; nb = 3 - nr; }
            State st = make_random_state(rng, nr, nb, stm, 3, 1);
            float tb_v = -1.0f;
            uint16_t q0 = 0;
            CHECK(tb_k4_probe(st, tb_v) && tb_k4_probe_raw_u16(st, q0), "tb_k4_probe failed in BF cross-check");
            float bf_v = search_chance_fixed_depth(st, 20, false, false, false, false);
            if (bf_v == 0.0f) CHECK(q0 == 0u, "tb_k4 BF true 0.0 must map to u16==0");
            else if (bf_v == 1.0f) CHECK(q0 == 65535u, "tb_k4 BF true 1.0 must map to u16==65535");
            double err = std::abs(static_cast<double>(tb_v) - static_cast<double>(bf_v));
            if (err > max_bf_err) max_bf_err = err;
            CHECK(err <= 2e-5, "tb_k4 vs brute-force search mismatch");
        }
        tb_k4_unload();
        std::cout << "  [T6 detail] Complete k<=4 mmap " << pk4 << " (1v1/2v1/1v2/3v1/1v3/2v2) verified, "
                  << "max_bf_err=" << std::scientific << max_bf_err << std::fixed << "\n";
    }

    std::cout << "[PASS] T6: Complete k<=4 endgame tables (1v1/2v1/3v1/2v2 symmetry, u16 endpoints, mmap & BF cross-check)\n";
    return true;
}

// ============================================================
// T8: Dual-end coordinate mapping, 720 code/layout bijection & Botzone JSON protocol
// ============================================================
bool test_T8_coords_and_protocol() {
    init_core();

    // 8a. Exhaustive 25-square coordinate mapping: core(row,col) <-> cli(x=col+1,y=row+1) <-> bz(x=row,y=col)
    for (int row = 0; row < 5; ++row) {
        for (int col = 0; col < 5; ++col) {
            int sq = make_sq(row, col);
            int x_cli = 0, y_cli = 0;
            sq_to_cli(sq, x_cli, y_cli);
            CHECK(x_cli == col + 1 && y_cli == row + 1, "CLI coordinate mapping mismatch");
            CHECK(cli_to_sq(x_cli, y_cli) == sq, "CLI inverse mapping mismatch");

            int x_bz = 0, y_bz = 0;
            sq_to_bz(sq, x_bz, y_bz);
            CHECK(x_bz == row && y_bz == col, "Botzone coordinate mapping mismatch");
            CHECK(bz_to_sq(x_bz, y_bz) == sq, "Botzone inverse mapping mismatch");
        }
    }

    // Verify corners explicitly
    CHECK(cli_to_sq(5, 5) == RED_GOAL_SQ && bz_to_sq(4, 4) == RED_GOAL_SQ, "Red goal corner mismatch");
    CHECK(cli_to_sq(1, 1) == BLUE_GOAL_SQ && bz_to_sq(0, 0) == BLUE_GOAL_SQ, "Blue goal corner mismatch");

    // 8b. Exhaustive 720 code <-> layout bijection & lexicographical ordering
    {
        int perm[6] = {1, 2, 3, 4, 5, 6};
        int idx = 0;
        do {
            int dec[6] = {};
            CHECK(decode_layout_code(idx, dec), "decode_layout_code failed");
            for (int i = 0; i < 6; ++i) {
                CHECK(dec[i] == perm[i], "Lexicographical permutation mismatch");
            }
            CHECK(encode_layout_code(perm) == idx, "encode_layout_code roundtrip mismatch");
            ++idx;
        } while (std::next_permutation(perm, perm + 6));
        CHECK(idx == 720, "Expected 720 permutations");
        CHECK(!decode_layout_code(-1, perm) && !decode_layout_code(720, perm), "Out-of-range code accepted");
    }

    // 8c. Botzone JSON protocol: layout phase (Red & Blue)
    {
        std::string req_red =
            R"({"requests":[{"phase":"layout","color":0,"region":[[0,0],[0,1],[0,2],[1,0],[1,1],[2,0]]}],"responses":[],"time_limit":2,"memory_limit":256})";
        BotzoneRequest br{};
        std::string err;
        CHECK(parse_botzone_input(req_red, br, err), "parse layout red failed");
        CHECK(br.phase == RequestPhase::LAYOUT && br.color == RED && br.time_limit_ms == 2000,
              "layout red fields mismatch");

        std::string out_red = handle_botzone_line(req_red, 42);
        CHECK(out_red.find("{\"response\":{\"code\":") == 0, "Invalid layout JSON format");

        std::string req_blue =
            R"({"requests":[{"phase":"layout","color":1,"region":[[4,4],[4,3],[4,2],[3,4],[3,3],[2,4]]}],"responses":[],"time_limit":null,"memory_limit":256})";
        CHECK(parse_botzone_input(req_blue, br, err), "parse layout blue failed");
        CHECK(br.phase == RequestPhase::LAYOUT && br.color == BLUE && br.time_limit_ms == 2000,
              "layout blue null time_limit should default to 2000ms on turn 0");
    }

    // 8d. Botzone JSON protocol: asymmetric move phase (detects ANY row/col transpose bug!)
    // Place Red piece R3 at row=1, col=4 (x_bz=1, y_bz=4 -> only legal move is down to row=2, col=4 -> x1=2, y1=4!)
    // Place Blue piece B2 at row=4, col=0 (x_bz=4, y_bz=0)
    {
        std::string req_move =
            R"({"requests":[{"phase":"layout","color":0},{"phase":"move","color":0,"dice":3,"red_code":0,"blue_code":0,"opp_code":0,"board":[[0,0,0,0,0],[0,0,0,0,3],[0,0,0,0,0],[0,0,0,0,0],[-2,0,0,0,0]]}],"responses":[{"code":0}],"time_limit":1,"memory_limit":256})";
        BotzoneRequest br{};
        std::string err;
        CHECK(parse_botzone_input(req_move, br, err), "parse move request failed");
        CHECK(br.phase == RequestPhase::MOVE && br.color == RED && br.dice == 3 &&
              br.time_limit_ms == 1000 && br.turn_index == 1, "move request fields mismatch");
        CHECK(br.state.pos[2] == make_sq(1, 4), "R3 must be at (row=1, col=4)");
        CHECK(br.state.pos[7] == make_sq(4, 0), "B2 must be at (row=4, col=0)");

        std::string resp = handle_botzone_line(req_move);
        CHECK(resp == R"({"response":{"x0":1,"y0":4,"x1":2,"y1":4}})",
              "Expected exact move (x0=1,y0=4)->(x1=2,y1=4), got: " + resp);
    }

    // Also check Blue asymmetric move: B4 at row=0, col=3 (only legal move is left to row=0, col=2 -> x1=0, y1=2!)
    {
        std::string req_blue_move =
            R"({"phase":"move","color":1,"dice":4,"board":[[0,0,0,-4,0],[0,0,0,0,0],[0,0,0,0,0],[0,0,0,0,0],[1,0,0,0,0]],"time_limit":0.8})";
        BotzoneRequest br{};
        std::string err;
        CHECK(parse_botzone_input(req_blue_move, br, err), "parse direct keep-running blue move failed");
        CHECK(br.time_limit_ms == 800, "fractional seconds time_limit failed");
        std::string resp = handle_botzone_line(req_blue_move);
        CHECK(resp == R"({"response":{"x0":0,"y0":3,"x1":0,"y1":2}})",
              "Expected exact blue move (x0=0,y0=3)->(x1=0,y1=2), got: " + resp);
        std::string resp_dbg = handle_botzone_line(req_blue_move, 0, 0, true);
        CHECK(resp_dbg.find(R"({"response":{"x0":0,"y0":3,"x1":0,"y1":2},"debug":"d)") == 0,
              "Expected compact debug telemetry in Botzone move response, got: " + resp_dbg);
    }

    // 8e. Phase 4C Opening pool (Orbit 16 Klein-4) & optional k>=10 opening book roundtrip/fallback
    {
        int seen_r[4] = {0, 0, 0, 0};
        int seen_b[4] = {0, 0, 0, 0};
        const int o16[4] = {16, 108, 703, 611};
        for (uint64_t s = 1; s <= 128; ++s) {
            int cr = sample_opening_code(RED, s * 10007ULL);
            int cb = sample_opening_code(BLUE, s * 10009ULL);
            int ir = -1, ib = -1;
            for (int k = 0; k < 4; ++k) {
                if (cr == o16[k]) ir = k;
                if (cb == o16[k]) ib = k;
            }
            CHECK(ir >= 0 && ib >= 0, "Opening pool returned code outside Orbit 16 Klein-4");
            if (ir >= 0) ++seen_r[ir];
            if (ib >= 0) ++seen_b[ib];
        }
        for (int k = 0; k < 4; ++k) {
            CHECK(seen_r[k] > 0 && seen_b[k] > 0, "All 4 Klein-4 symmetries must be sampled");
        }

        // Verify opening_book save/load, 8-way canonical hit, all-children-hit trigger, and fallback
        int rl[6], bl[6];
        decode_layout_code(16, rl);
        decode_layout_code(16, bl);
        State st0{};
        setup_state(st0, rl, bl, RED);
        Move ms[6];
        int cnt = gen_legal_moves(st0, 3, ms);
        CHECK(cnt == 3, "Expected 3 legal moves for piece 3 at start");

        std::vector<std::pair<uint64_t, uint16_t>> entries;
        for (int i = 0; i < cnt; ++i) {
            State ch = st0;
            Undo u;
            make_move(ch, ms[i], u);
            // Make move index 1 best for Red => lowest opp_v (0.35f)
            float opp_v = (i == 1) ? 0.35f : 0.48f;
            entries.push_back({compute_canon8_hash(ch), quantize_prob_u16(opp_v)});
        }
        std::sort(entries.begin(), entries.end());
        std::vector<uint64_t> ks;
        std::vector<uint16_t> vs;
        for (auto& kv : entries) { ks.push_back(kv.first); vs.push_back(kv.second); }

        const std::string tmp_bk = "tmp_test_opening_book.bin";
        CHECK(opening_book_save(tmp_bk, 7, ks.data(), vs.data(), static_cast<uint32_t>(ks.size())),
              "opening_book_save failed");
        CHECK(opening_book_load(tmp_bk), "opening_book_load failed");
        CHECK(opening_book_is_loaded() && opening_book_depth() == 7 && opening_book_size() == 3u,
              "opening_book metadata mismatch");

        SearchConfig bcfg{};
        bcfg.max_depth        = 3;
        bcfg.time_limit_ms    = 0;
        bcfg.use_nnue         = nnue_is_loaded();
        bcfg.use_opening_book = true;
        SearchResult br1 = search_best_move(st0, 3, bcfg);
        CHECK(br1.stop_reason == SearchStopReason::OPENING_BOOK, "Expected OPENING_BOOK stop reason");
        CHECK(br1.best_move == ms[1] && br1.completed_depth == 8, "Expected book move ms[1] at d=8");
        CHECK(std::fabs(br1.score - 0.65f) < 1e-4f, "Expected book score ~0.65");

        // Dice 1 has children NOT in our 3-entry test book => must fall back cleanly to normal search!
        SearchResult br2 = search_best_move(st0, 1, bcfg);
        CHECK(br2.stop_reason != SearchStopReason::OPENING_BOOK, "Partial/miss must fall back to search");

        opening_book_unload();
        std::remove(tmp_bk.c_str());
        CHECK(!opening_book_is_loaded(), "opening_book_unload failed");
    }

    std::cout << "[PASS] T8: Dual-end coordinates (25 sq), 720 code/layout bijection & Botzone JSON protocol\n";
    return true;
}

} // namespace

int main() {
    std::cout << "================ EWN_PRO Automated Test Suite ================\n";
    bool ok = true;
    ok &= test_T1_dice_table();
    ok &= test_T2_rules_and_session();
    ok &= test_T3_make_unmake_zobrist();
    ok &= test_T4_nnue_incremental();
    ok &= test_T5_star1_star2_tt_equivalence();
    ok &= test_T6_endgame_tables();
    ok &= test_T8_coords_and_protocol();

    std::cout << "==============================================================\n";
    if (ok && g_failures == 0) {
        std::cout << "ALL AUTOMATED TESTS (T1-T6, T8) PASSED (0 failures)!\n";
        return 0;
    }
    std::cerr << "TESTS FAILED (" << g_failures << " failures)!\n";
    return 1;
}
