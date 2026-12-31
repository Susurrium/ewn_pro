#include "core/board.h"
#include "core/dice_table.h"
#include "core/nn_features_v2.h"
#include "core/opening.h"
#include "core/race_table.h"

#include <algorithm>
#include <cstring>
#include <sstream>

namespace ewn {

namespace {

inline int ctz8(uint8_t m) {
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_ctz(static_cast<unsigned int>(m));
#else
    int i = 0;
    while (!((m >> i) & 1u)) ++i;
    return i;
#endif
}

bool     g_zobrist_inited = false;
uint64_t g_zobrist_piece[NUM_PIECES][NUM_SQUARES];
uint64_t g_zobrist_stm = 0;

// Dedicated Zobrist tables for 8-way canonical Chance Afterstate hashing (stm=RED view)
uint64_t g_c8_red[PIECES_SIDE][NUM_SQUARES];
uint64_t g_c8_blue[PIECES_SIDE][NUM_SQUARES];

uint64_t splitmix64(uint64_t& x) {
    uint64_t z = (x += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

void init_zobrist() {
    if (g_zobrist_inited) return;
    uint64_t seed = 0xE157E14C0FFEE123ULL;
    for (int p = 0; p < NUM_PIECES; ++p) {
        for (int sq = 0; sq < NUM_SQUARES; ++sq) {
            g_zobrist_piece[p][sq] = splitmix64(seed);
        }
    }
    g_zobrist_stm = splitmix64(seed);
    for (int i = 0; i < PIECES_SIDE; ++i) {
        for (int sq = 0; sq < NUM_SQUARES; ++sq) {
            g_c8_red[i][sq]  = splitmix64(seed);
            g_c8_blue[i][sq] = splitmix64(seed);
        }
    }
    g_zobrist_inited = true;
}

} // namespace

void init_core() {
    init_dice_table();
    init_zobrist();
    init_race_table();
    init_features_v2_tables();
}

void clear_state(State& st) {
    std::memset(st.board, -1, sizeof(st.board));
    std::memset(st.pos, -1, sizeof(st.pos));
    st.mask[0] = 0;
    st.mask[1] = 0;
    st.stm = RED;
    st.hash = 0;
}

uint64_t compute_hash(const State& st) {
    if (!g_zobrist_inited) init_zobrist();
    uint64_t h = 0;
    for (int p = 0; p < NUM_PIECES; ++p) {
        if (st.pos[p] >= 0 && st.pos[p] < NUM_SQUARES) {
            h ^= g_zobrist_piece[p][st.pos[p]];
        }
    }
    if (st.stm == BLUE) {
        h ^= g_zobrist_stm;
    }
    return h;
}

bool setup_state(State& st, const int red_layout[6], const int blue_layout[6], uint8_t stm) {
    init_core();
    if (!is_valid_layout(red_layout) || !is_valid_layout(blue_layout)) {
        return false;
    }
    if (stm != RED && stm != BLUE) {
        return false;
    }

    clear_state(st);
    for (int i = 0; i < 6; ++i) {
        int r_piece = red_layout[i] - 1;       // 0..5
        int r_sq    = RED_START_SQ[i];
        st.board[r_sq]   = static_cast<int8_t>(r_piece);
        st.pos[r_piece]  = static_cast<int8_t>(r_sq);
        st.mask[RED]    |= static_cast<uint8_t>(1u << r_piece);

        int b_idx   = blue_layout[i] - 1;      // 0..5
        int b_piece = PIECES_SIDE + b_idx;     // 6..11
        int b_sq    = BLUE_START_SQ[i];
        st.board[b_sq]   = static_cast<int8_t>(b_piece);
        st.pos[b_piece]  = static_cast<int8_t>(b_sq);
        st.mask[BLUE]   |= static_cast<uint8_t>(1u << b_idx);
    }
    st.stm  = stm;
    st.hash = compute_hash(st);
    return true;
}

bool build_state_from_board(State& st, const int8_t board_25[NUM_SQUARES], uint8_t stm) {
    init_core();
    if (stm != RED && stm != BLUE) return false;

    clear_state(st);
    bool seen[NUM_PIECES] = {};
    for (int sq = 0; sq < NUM_SQUARES; ++sq) {
        int8_t val = board_25[sq];
        if (val == -1) continue;
        if (val < 0 || val >= NUM_PIECES) return false;
        if (seen[val]) return false;
        seen[val] = true;
        st.board[sq] = val;
        st.pos[val]  = static_cast<int8_t>(sq);
        st.mask[piece_side(val)] |= static_cast<uint8_t>(1u << piece_idx(val));
    }
    st.stm  = stm;
    st.hash = compute_hash(st);
    return true;
}

int gen_piece_moves(const State& st, int piece, Move* out) {
    int sq = st.pos[piece];
    if (sq < 0) return 0;

    int row = sq_row(sq);
    int col = sq_col(sq);
    int cnt = 0;

    if (piece_side(piece) == RED) {
        // Red moves right (+col), down (+row), down-right (+row,+col)
        if (col + 1 < BOARD_SIZE) {
            out[cnt++] = Move{static_cast<uint8_t>(piece),
                              static_cast<uint8_t>(sq),
                              static_cast<uint8_t>(sq + 1)};
        }
        if (row + 1 < BOARD_SIZE) {
            out[cnt++] = Move{static_cast<uint8_t>(piece),
                              static_cast<uint8_t>(sq),
                              static_cast<uint8_t>(sq + BOARD_SIZE)};
        }
        if (row + 1 < BOARD_SIZE && col + 1 < BOARD_SIZE) {
            out[cnt++] = Move{static_cast<uint8_t>(piece),
                              static_cast<uint8_t>(sq),
                              static_cast<uint8_t>(sq + BOARD_SIZE + 1)};
        }
    } else {
        // Blue moves left (-col), up (-row), up-left (-row,-col)
        if (col > 0) {
            out[cnt++] = Move{static_cast<uint8_t>(piece),
                              static_cast<uint8_t>(sq),
                              static_cast<uint8_t>(sq - 1)};
        }
        if (row > 0) {
            out[cnt++] = Move{static_cast<uint8_t>(piece),
                              static_cast<uint8_t>(sq),
                              static_cast<uint8_t>(sq - BOARD_SIZE)};
        }
        if (row > 0 && col > 0) {
            out[cnt++] = Move{static_cast<uint8_t>(piece),
                              static_cast<uint8_t>(sq),
                              static_cast<uint8_t>(sq - BOARD_SIZE - 1)};
        }
    }
    return cnt;
}

int gen_legal_moves(const State& st, int dice, Move out[6]) {
    uint8_t side = st.stm;
    PiecePair pp = get_movable_pieces(st.mask[side], dice);
    int cnt = 0;
    if (pp.p1 >= 0) {
        cnt += gen_piece_moves(st, make_piece(side, pp.p1), out + cnt);
    }
    if (pp.p2 >= 0) {
        cnt += gen_piece_moves(st, make_piece(side, pp.p2), out + cnt);
    }
    return cnt;
}

int gen_group_moves(const State& st, const DiceGroup& grp, Move out[6]) {
    uint8_t side = st.stm;
    int cnt = 0;
    if (grp.p1 >= 0) {
        cnt += gen_piece_moves(st, make_piece(side, grp.p1), out + cnt);
    }
    if (grp.p2 >= 0) {
        cnt += gen_piece_moves(st, make_piece(side, grp.p2), out + cnt);
    }
    return cnt;
}

bool is_legal_move_squares(const State& st, int dice, int from_sq, int to_sq,
                           Move& out_move, std::string& err_reason) {
    if (dice < 1 || dice > 6) {
        err_reason = "骰点非法（必须为 1-6）。";
        return false;
    }
    if (from_sq < 0 || from_sq >= NUM_SQUARES || to_sq < 0 || to_sq >= NUM_SQUARES) {
        err_reason = "起点或终点超出棋盘范围。";
        return false;
    }

    int8_t piece = st.board[from_sq];
    if (piece < 0) {
        err_reason = "起点位置没有棋子。";
        return false;
    }
    if (piece_side(piece) != st.stm) {
        err_reason = (st.stm == RED) ? "起点棋子不是红方棋子。" : "起点棋子不是蓝方棋子。";
        return false;
    }

    PiecePair pp = get_movable_pieces(st.mask[st.stm], dice);
    int idx0 = piece_idx(piece);
    if (idx0 != pp.p1 && idx0 != pp.p2) {
        std::ostringstream oss;
        oss << "该棋子（" << (st.stm == RED ? "R" : "B") << (idx0 + 1)
            << "）不符合当前骰点 " << dice << " 的选子规则，本回合只可移动：";
        if (pp.p1 >= 0) oss << (st.stm == RED ? "R" : "B") << (pp.p1 + 1);
        if (pp.p2 >= 0) oss << " 或 " << (st.stm == RED ? "R" : "B") << (pp.p2 + 1);
        oss << "。";
        err_reason = oss.str();
        return false;
    }

    int drow = sq_row(to_sq) - sq_row(from_sq);
    int dcol = sq_col(to_sq) - sq_col(from_sq);
    if (drow == 0 && dcol == 0) {
        err_reason = "终点不能与起点相同（不允许原地不动或跳过回合）。";
        return false;
    }

    if (st.stm == RED) {
        if (!((drow == 0 || drow == 1) && (dcol == 0 || dcol == 1))) {
            err_reason = "移动方向或步长非法：红方只能向右、向下或向右下移动一格。";
            return false;
        }
    } else {
        if (!((drow == 0 || drow == -1) && (dcol == 0 || dcol == -1))) {
            err_reason = "移动方向或步长非法：蓝方只能向左、向上或向左上移动一格。";
            return false;
        }
    }

    out_move = Move{static_cast<uint8_t>(piece),
                    static_cast<uint8_t>(from_sq),
                    static_cast<uint8_t>(to_sq)};
    err_reason.clear();
    return true;
}

bool is_legal_move(const State& st, int dice, Move m, std::string& err_reason) {
    Move checked{0, 0, 0};
    if (!is_legal_move_squares(st, dice, m.from, m.to, checked, err_reason)) {
        return false;
    }
    if (checked.piece != m.piece) {
        err_reason = "指定的棋子编号与起点格上的棋子不匹配。";
        return false;
    }
    return true;
}

void make_move(State& st, Move m, Undo& u) {
    if (!g_zobrist_inited) init_zobrist();

    u.prev_hash = st.hash;
    int8_t cap  = st.board[m.to];
    u.captured  = cap;

    uint64_t h = st.hash;
    h ^= g_zobrist_piece[m.piece][m.from];
    st.board[m.from] = -1;

    if (cap >= 0) {
        h ^= g_zobrist_piece[cap][m.to];
        st.pos[cap] = -1;
        st.mask[piece_side(cap)] &= static_cast<uint8_t>(~(1u << piece_idx(cap)));
    }

    st.board[m.to]   = static_cast<int8_t>(m.piece);
    st.pos[m.piece]  = static_cast<int8_t>(m.to);
    h ^= g_zobrist_piece[m.piece][m.to];

    st.stm ^= 1u;
    h ^= g_zobrist_stm;
    st.hash = h;
}

void unmake_move(State& st, Move m, const Undo& u) {
    st.stm ^= 1u;
    st.hash = u.prev_hash;

    st.board[m.from] = static_cast<int8_t>(m.piece);
    st.pos[m.piece]  = static_cast<int8_t>(m.from);

    st.board[m.to] = u.captured;
    if (u.captured >= 0) {
        st.pos[u.captured] = static_cast<int8_t>(m.to);
        st.mask[piece_side(u.captured)] |= static_cast<uint8_t>(1u << piece_idx(u.captured));
    }
}

int check_winner(const State& st) {
    if (st.mask[BLUE] == 0) return RED;
    if (st.board[RED_GOAL_SQ] >= 0 && piece_side(st.board[RED_GOAL_SQ]) == RED) {
        return RED;
    }
    if (st.mask[RED] == 0) return BLUE;
    if (st.board[BLUE_GOAL_SQ] >= 0 && piece_side(st.board[BLUE_GOAL_SQ]) == BLUE) {
        return BLUE;
    }
    return -1;
}

State rotate_state_180(const State& st) {
    init_core();
    State res;
    clear_state(res);
    for (int p = 0; p < NUM_PIECES; ++p) {
        if (st.pos[p] >= 0) {
            int np  = (p < PIECES_SIDE) ? (p + PIECES_SIDE) : (p - PIECES_SIDE);
            int nsq = rotate_sq_180(st.pos[p]);
            res.board[nsq] = static_cast<int8_t>(np);
            res.pos[np]    = static_cast<int8_t>(nsq);
            res.mask[piece_side(np)] |= static_cast<uint8_t>(1u << piece_idx(np));
        }
    }
    res.stm  = static_cast<uint8_t>(st.stm ^ 1u);
    res.hash = compute_hash(res);
    return res;
}

State mirror_state_diag(const State& st) {
    init_core();
    State res;
    clear_state(res);
    for (int p = 0; p < NUM_PIECES; ++p) {
        if (st.pos[p] >= 0) {
            int nsq = mirror_sq_diag(st.pos[p]);
            res.board[nsq] = static_cast<int8_t>(p);
            res.pos[p]     = static_cast<int8_t>(nsq);
            res.mask[piece_side(p)] |= static_cast<uint8_t>(1u << piece_idx(p));
        }
    }
    res.stm  = st.stm;
    res.hash = compute_hash(res);
    return res;
}

State flip_state_numbers(const State& st, uint8_t side) {
    init_core();
    State res;
    clear_state(res);
    for (int p = 0; p < NUM_PIECES; ++p) {
        int sq = st.pos[p];
        if (sq < 0) continue;
        int np = (piece_side(p) == side) ? make_piece(side, 5 - piece_idx(p)) : p;
        res.board[sq] = static_cast<int8_t>(np);
        res.pos[np]   = static_cast<int8_t>(sq);
        res.mask[piece_side(np)] |= static_cast<uint8_t>(1u << piece_idx(np));
    }
    res.stm  = st.stm;
    res.hash = compute_hash(res);
    return res;
}

uint64_t compute_canon8_hash(const State& st) {
    if (!g_zobrist_inited) init_zobrist();

    const bool is_blue = (st.stm == BLUE);
    const int my_base  = is_blue ? PIECES_SIDE : 0;
    const int opp_base = is_blue ? 0 : PIECES_SIDE;
    uint8_t my_mask    = st.mask[st.stm];
    uint8_t opp_mask   = st.mask[st.stm ^ 1u];

    uint64_t hr_fwd = 0, hr_rev = 0;
    uint64_t hr_fwd_m = 0, hr_rev_m = 0;
    while (my_mask) {
        int i = ctz8(my_mask);
        my_mask &= static_cast<uint8_t>(my_mask - 1);
        int sq = st.pos[my_base + i];
        if (is_blue) sq = rotate_sq_180(sq);
        int msq = mirror_sq_diag(sq);
        int ri  = 5 - i;
        hr_fwd   ^= g_c8_red[i][sq];
        hr_rev   ^= g_c8_red[ri][sq];
        hr_fwd_m ^= g_c8_red[i][msq];
        hr_rev_m ^= g_c8_red[ri][msq];
    }

    uint64_t hb_fwd = 0, hb_rev = 0;
    uint64_t hb_fwd_m = 0, hb_rev_m = 0;
    while (opp_mask) {
        int i = ctz8(opp_mask);
        opp_mask &= static_cast<uint8_t>(opp_mask - 1);
        int sq = st.pos[opp_base + i];
        if (is_blue) sq = rotate_sq_180(sq);
        int msq = mirror_sq_diag(sq);
        int ri  = 5 - i;
        hb_fwd   ^= g_c8_blue[i][sq];
        hb_rev   ^= g_c8_blue[ri][sq];
        hb_fwd_m ^= g_c8_blue[i][msq];
        hb_rev_m ^= g_c8_blue[ri][msq];
    }

    uint64_t h_orig = (std::min(hr_fwd, hr_rev) * 0x9E3779B97F4A7C15ULL) ^ std::min(hb_fwd, hb_rev);
    uint64_t h_diag = (std::min(hr_fwd_m, hr_rev_m) * 0x9E3779B97F4A7C15ULL) ^ std::min(hb_fwd_m, hb_rev_m);
    uint64_t h = std::min(h_orig, h_diag);
    return (h == 0) ? 1ULL : h;
}

State canonicalize_state_8way(const State& st) {
    // Normalize to stm == RED first
    int8_t base_r[6], base_b[6];
    const bool is_blue = (st.stm == BLUE);
    const int my_base  = is_blue ? PIECES_SIDE : 0;
    const int opp_base = is_blue ? 0 : PIECES_SIDE;
    for (int i = 0; i < 6; ++i) {
        int sr = st.pos[my_base + i];
        int sb = st.pos[opp_base + i];
        base_r[i] = (sr >= 0) ? static_cast<int8_t>(is_blue ? rotate_sq_180(sr) : sr) : -1;
        base_b[i] = (sb >= 0) ? static_cast<int8_t>(is_blue ? rotate_sq_180(sb) : sb) : -1;
    }

    int8_t best[12];
    bool has_best = false;

    for (int diag = 0; diag < 2; ++diag) {
        int8_t tr[6], tb[6];
        for (int i = 0; i < 6; ++i) {
            tr[i] = (diag && base_r[i] >= 0) ? static_cast<int8_t>(mirror_sq_diag(base_r[i])) : base_r[i];
            tb[i] = (diag && base_b[i] >= 0) ? static_cast<int8_t>(mirror_sq_diag(base_b[i])) : base_b[i];
        }
        // Choose lexicographically smaller of fwd vs rev independently for Red and Blue!
        bool rev_r = false;
        for (int i = 0; i < 6; ++i) {
            if (tr[5 - i] != tr[i]) {
                rev_r = (tr[5 - i] < tr[i]);
                break;
            }
        }
        bool rev_b = false;
        for (int i = 0; i < 6; ++i) {
            if (tb[5 - i] != tb[i]) {
                rev_b = (tb[5 - i] < tb[i]);
                break;
            }
        }
        int8_t cand[12];
        for (int i = 0; i < 6; ++i) {
            cand[i]     = rev_r ? tr[5 - i] : tr[i];
            cand[6 + i] = rev_b ? tb[5 - i] : tb[i];
        }
        if (!has_best || std::memcmp(cand, best, 12) < 0) {
            std::memcpy(best, cand, 12);
            has_best = true;
        }
    }

    State out;
    clear_state(out);
    for (int p = 0; p < NUM_PIECES; ++p) {
        int sq = best[p];
        if (sq >= 0) {
            out.board[sq] = static_cast<int8_t>(p);
            out.pos[p]    = static_cast<int8_t>(sq);
            out.mask[piece_side(p)] |= static_cast<uint8_t>(1u << piece_idx(p));
        }
    }
    out.stm  = RED;
    out.hash = compute_hash(out);
    return out;
}

void canonicalize_pos_8way(const State& st, int8_t out_pos[NUM_PIECES],
                           uint8_t& out_mask_r, uint8_t& out_mask_b) {
    int8_t base_r[6], base_b[6];
    const bool is_blue = (st.stm == BLUE);
    const int my_base  = is_blue ? PIECES_SIDE : 0;
    const int opp_base = is_blue ? 0 : PIECES_SIDE;
    for (int i = 0; i < 6; ++i) {
        int sr = st.pos[my_base + i];
        int sb = st.pos[opp_base + i];
        base_r[i] = (sr >= 0) ? static_cast<int8_t>(is_blue ? rotate_sq_180(sr) : sr) : -1;
        base_b[i] = (sb >= 0) ? static_cast<int8_t>(is_blue ? rotate_sq_180(sb) : sb) : -1;
    }

    int8_t cand0[12], cand1[12];
    for (int diag = 0; diag < 2; ++diag) {
        int8_t tr[6], tb[6];
        for (int i = 0; i < 6; ++i) {
            tr[i] = (diag && base_r[i] >= 0) ? static_cast<int8_t>(mirror_sq_diag(base_r[i])) : base_r[i];
            tb[i] = (diag && base_b[i] >= 0) ? static_cast<int8_t>(mirror_sq_diag(base_b[i])) : base_b[i];
        }
        bool rev_r = false;
        for (int i = 0; i < 6; ++i) {
            if (tr[5 - i] != tr[i]) { rev_r = (tr[5 - i] < tr[i]); break; }
        }
        bool rev_b = false;
        for (int i = 0; i < 6; ++i) {
            if (tb[5 - i] != tb[i]) { rev_b = (tb[5 - i] < tb[i]); break; }
        }
        int8_t* dst = (diag == 0) ? cand0 : cand1;
        for (int i = 0; i < 6; ++i) {
            dst[i]     = rev_r ? tr[5 - i] : tr[i];
            dst[6 + i] = rev_b ? tb[5 - i] : tb[i];
        }
    }

    const int8_t* best = (std::memcmp(cand1, cand0, 12) < 0) ? cand1 : cand0;
    std::memcpy(out_pos, best, 12);
    uint8_t mr = 0, mb = 0;
    for (int i = 0; i < 6; ++i) {
        if (best[i] >= 0)     mr |= static_cast<uint8_t>(1u << i);
        if (best[6 + i] >= 0) mb |= static_cast<uint8_t>(1u << i);
    }
    out_mask_r = mr;
    out_mask_b = mb;
}

} // namespace ewn
