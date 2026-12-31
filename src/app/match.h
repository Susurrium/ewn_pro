#pragma once
#include "app/game_session.h"
#include "core/board.h"
#include "core/dice_table.h"
#include "core/opening.h"
#include "core/search.h"
#include <algorithm>
#include <array>
#include <stdexcept>

namespace ewn::local {
using cli::MoveRecord;
using cli::SessionPhase;
using Layout = std::array<int,6>;
using Board = std::array<int8_t,25>;
using std::string;
using std::to_string;
inline void require(bool valid, const string& reason) {
    if (!valid) throw std::runtime_error(reason);
}
inline string side(int c) { return c == RED ? "红方" : "蓝方"; }
inline string piece(int p) { return p < 0 ? "·" : string(p < 6 ? "R" : "B") + to_string(piece_num(p)); }
inline string xy(int s) { return "(" + to_string(sq_col(s)+1) + "," + to_string(sq_row(s)+1) + ")"; }
inline string notation(Move m, int cap) {
    return piece(m.piece)+" "+xy(m.from)+" → "+xy(m.to)+
        (cap<0 ? "" : (piece_side(cap)==piece_side(m.piece)?" 自吃 ":" 吃 ")+piece(cap));
}
inline string record(const MoveRecord& r) {
    return to_string(r.ply)+". 骰"+to_string(r.dice)+"  "+notation(r.move,r.captured);
}
inline Board board_of(const State& s) {
    Board b;
    std::copy_n(s.board,25,b.begin());
    return b;
}
inline std::vector<Move> legal(const State& s,int d) {
    if (!d || check_winner(s)>=0) return {};
    Move list[6];
    int n=gen_legal_moves(s,d,list);
    std::vector<Move> out(list,list+n);
    std::sort(out.begin(),out.end(),[](Move a,Move b){
        return a.piece==b.piece ? a.to<b.to : a.piece<b.piece;
    });
    return out;
}
inline Layout opening(int c,uint64_t seed) {
    Layout l;
    decode_layout_code(sample_opening_code(c,seed ? seed : 1),l.data());
    return l;
}
inline State position(const Board& b,int turn) {
    State s{};
    require((turn==0 || turn==1) && build_state_from_board(s,b.data(),turn),"编号重复、越界或行动方无效");
    bool red=!s.mask[BLUE] || (b[24]>=0 && b[24]<6);
    bool blue=!s.mask[RED] || b[0]>=6;
    require(!(red && blue),"双方不能同时获胜");
    return s;
}
struct Info {
    double ms=0;
    int memory=0;
    SearchResult search{};
};
struct Match : cli::GameSession {
    uint64_t seed=0;
    std::array<int,2> ai{0,4};
    bool autoRoll=false, resigned=false;
    int initialDie=0, externalRolls=0, resignDie=0;
    string origin="本地", parent, layoutName="智能", matchId, opponent, color;
    int batch=0;
    std::vector<State> frames;
    std::vector<Info> stats;
    double pendingMs=0;
    bool exists() const { return !frames.empty(); }
    bool bot() const { return has_active_game() && ai[state.stm]!=0; }
    string player(int c) const { return side(c)+(ai[c]?" AI"+to_string(ai[c]):" 玩家"); }
    void start(const State& first,int die,uint64_t key) {
        state=position(board_of(first),first.stm);
        winner=check_winner(state);
        require(die>=0 && die<=6 && (!die || winner<0),"初始骰点与局面矛盾");
        seed=key;
        rng.seed(seed ^ 0x4b8321dd573a9177ULL);
        frames={state}; history.clear(); stats.clear();
        initialDie=die; externalRolls=0; resigned=false; resignDie=0; pendingMs=0;
        phase=winner<0?SessionPhase::NEED_ROLL:SessionPhase::GAME_OVER;
        current_dice=0; has_rolled=false;
        if(die) roll_dice(die);
    }
    void setup(const Layout& r,const Layout& b,int first,uint64_t key) {
        State s{};
        require(setup_state(s,r.data(),b.data(),first),"双方须各有 1 至 6 号棋子各一枚");
        start(s,0,key);
    }
    void play(Move m,Info info={}) {
        string err;
        MoveRecord rec;
        if(!apply_move(m,rec,err)) throw std::runtime_error(err);
        frames.push_back(state);
        stats.push_back(info); pendingMs=0;
    }
    void resign() {
        require(has_active_game() && !bot(),"当前不能认输");
        winner=1-state.stm; resigned=true; resignDie=current_dice; phase=SessionPhase::GAME_OVER;
        // 保留已消费的骰点供重演核对，结算时不再允许使用。
        current_dice=0; has_rolled=false;
    }
    string result() const {
        if(winner<0) return player(state.stm)+(current_dice ? " 骰"+to_string(current_dice) : " 待掷骰");
        return side(winner)+"胜 · "+(resigned?"对方认输":state.mask[1-winner]?"进角":"全歼");
    }
    string summary() const {
        return player(0)+" / "+player(1)+"  "+to_string(history.size())+" 手  "+result();
    }
};
}
