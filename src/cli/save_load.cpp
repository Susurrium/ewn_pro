#include "cli/save_load.h"
#include "core/board.h"
#include "core/opening.h"

#include <cstring>
#include <fstream>
#include <filesystem>
#include <sstream>

namespace ewn {
namespace cli {

namespace {

const char* SAVE_MAGIC = "EWN_SAVE_V1";
const char* SAVE_END   = "END_SAVE";

} // namespace

#ifdef EWN_LEGACY_FIXTURE_WRITER
bool save_game(const GameSession& session, const std::string& filepath, std::string& err_msg) {
    if (!session.has_active_game()) {
        err_msg = "当前没有正在进行的对局，无法保存。";
        return false;
    }

    std::ofstream ofs(filepath, std::ios::out | std::ios::trunc);
    if (!ofs) {
        err_msg = "无法打开存档文件进行写入：" + filepath;
        return false;
    }

    ofs << SAVE_MAGIC << "\n";
    ofs << "HUMAN_SIDE " << static_cast<int>(session.human_side) << "\n";
    ofs << "DIFFICULTY " << static_cast<int>(session.difficulty) << "\n";
    ofs << "STM " << static_cast<int>(session.state.stm) << "\n";
    ofs << "HAS_ROLLED " << (session.has_rolled ? 1 : 0) << "\n";
    ofs << "DICE " << session.current_dice << "\n";
    ofs << "HAS_INIT_LAYOUT " << (session.has_initial_layouts ? 1 : 0) << "\n";
    ofs << "INITIAL_STM " << static_cast<int>(session.initial_stm) << "\n";
    ofs << "INIT_RED";
    for (int i = 0; i < 6; ++i) ofs << " " << session.init_red_layout[i];
    ofs << "\n";
    ofs << "INIT_BLUE";
    for (int i = 0; i < 6; ++i) ofs << " " << session.init_blue_layout[i];
    ofs << "\n";

    // Write all 12 pieces using 1-based (x_cli, y_cli) or (-1, -1) if captured
    ofs << "PIECES 12\n";
    for (int p = 0; p < NUM_PIECES; ++p) {
        char side_ch = (p < PIECES_SIDE) ? 'R' : 'B';
        int num = piece_num(p);
        int sq  = session.state.pos[p];
        if (sq >= 0) {
            int x_cli = 0, y_cli = 0;
            sq_to_cli(sq, x_cli, y_cli);
            ofs << side_ch << " " << num << " " << x_cli << " " << y_cli << "\n";
        } else {
            ofs << side_ch << " " << num << " -1 -1\n";
        }
    }

    ofs << "HISTORY " << session.history.size() << "\n";
    for (const auto& rec : session.history) {
        int fx = 0, fy = 0, tx = 0, ty = 0;
        sq_to_cli(rec.move.from, fx, fy);
        sq_to_cli(rec.move.to, tx, ty);
        ofs << rec.ply << " "
            << static_cast<int>(rec.side) << " "
            << rec.dice << " "
            << static_cast<int>(rec.move.piece) << " "
            << fx << " " << fy << " "
            << tx << " " << ty << " "
            << static_cast<int>(rec.captured) << "\n";
    }
    ofs << SAVE_END << "\n";

    if (!ofs.good()) {
        err_msg = "写入存档时发生 I/O 错误。";
        return false;
    }
    err_msg.clear();
    return true;
}

#endif

bool load_game(GameSession& session, const std::string& filepath, std::string& err_msg) {
    std::ifstream ifs(std::filesystem::u8path(filepath));
    if (!ifs) {
        err_msg = "存档文件不存在或无法读取：" + filepath;
        return false;
    }

    std::string header;
    if (!(ifs >> header) || header != SAVE_MAGIC) {
        err_msg = "存档格式无效：缺少有效版本头 (" + std::string(SAVE_MAGIC) + ")。";
        return false;
    }

    // Parse everything into a temporary GameSession (atomic load)
    GameSession tmp;
    tmp.rng = session.rng;

    std::string tag;
    int human_side = -1, diff = -1, stm = -1, has_rolled = -1, dice = -1;
    int has_init = 0, init_stm = 0;
    int init_red[6] = {1, 2, 3, 4, 5, 6};
    int init_blue[6] = {1, 2, 3, 4, 5, 6};

    auto expect_tag_int = [&](const char* expected, int& out) -> bool {
        if (!(ifs >> tag) || tag != expected || !(ifs >> out)) {
            err_msg = std::string("存档字段缺失或格式错误：") + expected;
            return false;
        }
        return true;
    };

    if (!expect_tag_int("HUMAN_SIDE", human_side)) return false;
    if (!expect_tag_int("DIFFICULTY", diff)) return false;
    if (!expect_tag_int("STM", stm)) return false;
    if (!expect_tag_int("HAS_ROLLED", has_rolled)) return false;
    if (!expect_tag_int("DICE", dice)) return false;
    if (!expect_tag_int("HAS_INIT_LAYOUT", has_init)) return false;
    if (!expect_tag_int("INITIAL_STM", init_stm)) return false;

    if (!(ifs >> tag) || tag != "INIT_RED") {
        err_msg = "存档缺少 INIT_RED 字段。";
        return false;
    }
    for (int i = 0; i < 6; ++i) {
        if (!(ifs >> init_red[i])) {
            err_msg = "存档 INIT_RED 数据不完整。";
            return false;
        }
    }
    if (!(ifs >> tag) || tag != "INIT_BLUE") {
        err_msg = "存档缺少 INIT_BLUE 字段。";
        return false;
    }
    for (int i = 0; i < 6; ++i) {
        if (!(ifs >> init_blue[i])) {
            err_msg = "存档 INIT_BLUE 数据不完整。";
            return false;
        }
    }

    // Validate metadata ranges
    if (human_side != 0 && human_side != 1) {
        err_msg = "存档 HUMAN_SIDE 非法（必须为 0 或 1）。";
        return false;
    }
    if (diff < 1 || diff > 4) {
        err_msg = "存档 DIFFICULTY 非法（必须为 1-4）。";
        return false;
    }
    if (stm != 0 && stm != 1) {
        err_msg = "存档 STM 非法（必须为 0 或 1）。";
        return false;
    }
    if (has_rolled != 0 && has_rolled != 1) {
        err_msg = "存档 HAS_ROLLED 非法（必须为 0 或 1）。";
        return false;
    }
    if (has_rolled == 1) {
        if (dice < 1 || dice > 6) {
            err_msg = "存档已掷骰但骰点非法（必须为 1-6）。";
            return false;
        }
    } else {
        if (dice != 0) {
            err_msg = "存档未掷骰但骰点不为 0，状态矛盾。";
            return false;
        }
    }
    if (has_init != 0 && has_init != 1) {
        err_msg = "存档 HAS_INIT_LAYOUT 非法。";
        return false;
    }
    if (has_init == 1 && (!is_valid_layout(init_red) || !is_valid_layout(init_blue))) {
        err_msg = "存档初始布阵排列非法。";
        return false;
    }
    if (init_stm != 0 && init_stm != 1) {
        err_msg = "存档 INITIAL_STM 非法。";
        return false;
    }

    // Parse PIECES
    int piece_count = 0;
    if (!expect_tag_int("PIECES", piece_count) || piece_count != NUM_PIECES) {
        err_msg = "存档 PIECES 数量必须为 12。";
        return false;
    }

    int8_t board_25[NUM_SQUARES];
    std::memset(board_25, -1, sizeof(board_25));
    bool seen_piece[NUM_PIECES] = {};

    for (int i = 0; i < NUM_PIECES; ++i) {
        std::string side_s;
        int num = 0, x = 0, y = 0;
        if (!(ifs >> side_s >> num >> x >> y)) {
            err_msg = "存档棋子记录不完整或格式错误。";
            return false;
        }
        if ((side_s != "R" && side_s != "B") || num < 1 || num > 6) {
            err_msg = "存档棋子阵营或编号非法。";
            return false;
        }
        int p = (side_s == "R" ? 0 : PIECES_SIDE) + (num - 1);
        if (seen_piece[p]) {
            err_msg = "存档包含重复棋子编号：" + side_s + std::to_string(num);
            return false;
        }
        seen_piece[p] = true;

        if (x == -1 && y == -1) {
            continue; // captured
        }
        if (!cli_coords_valid(x, y)) {
            err_msg = "存档棋子坐标越界：" + side_s + std::to_string(num) +
                      " (" + std::to_string(x) + "," + std::to_string(y) + ")";
            return false;
        }
        int sq = cli_to_sq(x, y);
        if (board_25[sq] != -1) {
            err_msg = "存档棋盘存在棋子重叠，坐标：(" + std::to_string(x) + "," + std::to_string(y) + ")";
            return false;
        }
        board_25[sq] = static_cast<int8_t>(p);
    }

    if (!build_state_from_board(tmp.state, board_25, static_cast<uint8_t>(stm))) {
        err_msg = "存档棋盘构建失败。";
        return false;
    }
    if (tmp.state.mask[RED] == 0 || tmp.state.mask[BLUE] == 0) {
        err_msg = "存档局面非法：红蓝双方均必须至少有一枚存活棋子。";
        return false;
    }
    if (check_winner(tmp.state) >= 0) {
        err_msg = "存档局面已是终局（已有棋子到达对方角点），无法作为进行中对局加载。";
        return false;
    }

    // Parse HISTORY
    int hist_cnt = 0;
    if (!expect_tag_int("HISTORY", hist_cnt) || hist_cnt < 0 || hist_cnt > 1000) {
        err_msg = "存档 HISTORY 计数非法。";
        return false;
    }
    tmp.history.reserve(static_cast<size_t>(hist_cnt));
    for (int i = 0; i < hist_cnt; ++i) {
        int ply = 0, side = 0, mdice = 0, mpiece = 0, fx = 0, fy = 0, tx = 0, ty = 0, cap = -1;
        if (!(ifs >> ply >> side >> mdice >> mpiece >> fx >> fy >> tx >> ty >> cap)) {
            err_msg = "存档走棋历史记录不完整。";
            return false;
        }
        if ((side != 0 && side != 1) || mdice < 1 || mdice > 6 ||
            mpiece < 0 || mpiece >= NUM_PIECES ||
            !cli_coords_valid(fx, fy) || !cli_coords_valid(tx, ty) ||
            cap < -1 || cap >= NUM_PIECES) {
            err_msg = "存档走棋历史记录包含非法数值。";
            return false;
        }
        MoveRecord rec{};
        rec.ply      = ply;
        rec.side     = static_cast<uint8_t>(side);
        rec.dice     = mdice;
        rec.move     = Move{static_cast<uint8_t>(mpiece),
                            static_cast<uint8_t>(cli_to_sq(fx, fy)),
                            static_cast<uint8_t>(cli_to_sq(tx, ty))};
        rec.captured = static_cast<int8_t>(cap);
        tmp.history.push_back(rec);
    }

    std::string trailer;
    if (!(ifs >> trailer) || trailer != SAVE_END) {
        err_msg = "存档文件不完整（缺少 END_SAVE 结束标记）。";
        return false;
    }

    if (ifs >> tag) {
        err_msg = "存档结束标记后存在多余内容。";
        return false;
    }
    if (has_init) {
        State replay{};
        setup_state(replay, init_red, init_blue, init_stm);
        int ply = 0;
        for (const auto& r : tmp.history) {
            if (r.ply != ++ply || r.side != replay.stm || check_winner(replay) >= 0 ||
                !is_legal_move(replay,r.dice,r.move,err_msg) || replay.board[r.move.to] != r.captured) {
                err_msg = "历史记录错误，第 " + std::to_string(ply) + " 手";
                return false;
            }
            Undo undo{};
            make_move(replay,r.move,undo);
        }
        if (replay.stm != stm || std::memcmp(replay.board,tmp.state.board,NUM_SQUARES)) {
            err_msg = "历史记录与棋盘不符。";
            return false;
        }
    }
    // Populate metadata & commit atomically
    tmp.human_side          = static_cast<uint8_t>(human_side);
    tmp.difficulty          = static_cast<Difficulty>(diff);
    tmp.has_rolled          = (has_rolled == 1);
    tmp.current_dice        = dice;
    tmp.winner              = -1;
    tmp.has_initial_layouts = (has_init == 1);
    tmp.initial_stm         = static_cast<uint8_t>(init_stm);
    std::memcpy(tmp.init_red_layout, init_red, sizeof(init_red));
    std::memcpy(tmp.init_blue_layout, init_blue, sizeof(init_blue));
    tmp.phase = tmp.has_rolled ? SessionPhase::ROLLED_WAIT_MOVE : SessionPhase::NEED_ROLL;

    session = std::move(tmp);
    err_msg.clear();
    return true;
}

} // namespace cli
} // namespace ewn
