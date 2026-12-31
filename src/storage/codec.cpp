#include "storage/store.h"
#include "cli/save_load.h"
#include <csv.h>
#include <climits>
#include <fstream>
#include <map>
#ifdef _WIN32
#include <windows.h>
#endif

namespace ewn::local {
namespace {
int num(const Json& v,int lo,int hi) {
    require(v.is_number_integer() && v>=lo && v<=hi,"数值越界 "+v.dump());
    return v.get<int>();
}
Board board(const Json& j) {
    require(j.is_array() && j.size()==25,"棋盘尺寸错误");
    Board b;
    for(int i=0;i<25;++i) b[i]=num(j.at(i),-1,11);
    return b;
}
int signed_piece(int p){return p<0?0:p<6?p+1:5-p;}
Match botzone(const Json& j) {
    Match m;
    m.origin="Botzone"; m.ai={4,4}; m.layoutName="比赛布阵";
    m.matchId=clean_name(j.at("match_id").get<string>());
    m.opponent=clean_name(j.at("opponent").get<string>());
    m.batch=j.at("batch"); m.color=j.at("v1_color");
    require(m.color=="red" || m.color=="blue","执色无效");
    auto layout=[&](string c){
        Layout l;
        auto& v=j.at(c+"_layout");
        require(v.size()==6,"布阵长度错误");
        for(int i=0;i<6;++i) l[i]=num(v.at(i),1,6);
        require(is_valid_layout(l.data()) && encode_layout_code(l.data())==j.at(c+"_layout_code"),"布阵编码错误");
        return l;
    };
    m.setup(layout("red"),layout("blue"),RED,0);
    const auto& moves=j.at("moves");
    require(moves.is_array() && moves.size()==j.at("plies"),"手数不符");
    for(auto& r:moves) {
        string err="第 "+to_string(m.history.size()+1)+" 手";
        require(r.at("verdict")=="OK" && r.at("ply")==m.history.size()+1 && r.at("color")==m.state.stm && m.has_active_game(),err+" 行动记录错误");
        auto& b=r.at("board_before");
        require(b.size()==5,"棋盘行数错误");
        for(int k=0;k<25;++k) require(b.at(k/5).size()==5 && b.at(k/5).at(k%5)==signed_piece(m.state.board[k]),err+" 棋盘不符");
        auto sq=[&](string i){return uint8_t(make_sq(num(r.at("x"+i),0,4),num(r.at("y"+i),0,4)));};
        auto from=sq("0"),to=sq("1");
        int p=m.state.board[from];
        require(p>=0 && signed_piece(p)==r.at("piece") && signed_piece(m.state.board[to])==r.at("captured"),err+" 棋子不符");
        m.roll_dice(num(r.at("dice"),1,6));
        m.play({uint8_t(p),from,to},{r.at("time_ms").get<double>(),r.at("memory_kb").get<int>(),{}});
    }
    require(m.winner>=0 && j.at("winner_color")== (m.winner==RED?"red":"blue"),"胜者不符");
    m.externalRolls=int(m.history.size());
    return m;
}
Match legacy(const fs::path& path) {
    cli::GameSession old;
    string error;
    if(!cli::load_game(old,path.u8string(),error)) throw std::runtime_error(error);
    Match m;
    m.ai[old.human_side]=0; m.ai[1-old.human_side]=int(old.difficulty);
    m.origin="V1"; m.layoutName="旧存档";
    State s=old.state;
    if(old.has_initial_layouts) setup_state(s,old.init_red_layout,old.init_blue_layout,old.initial_stm);
    else m.origin="V1 中途起点";
    m.start(s,old.has_initial_layouts?0:old.current_dice,old.rng());
    if(old.has_initial_layouts) {
        for(auto& r:old.history) {m.roll_dice(r.dice); m.play(r.move);}
        if(old.current_dice) m.roll_dice(old.current_dice);
        m.externalRolls=int(m.history.size())+old.has_rolled;
    }
    return m;
}
}
Json encode(const Match& m) {
    require(m.exists(),"没有对局");
    Json j={{"version",1},{"seed",m.seed},{"ai",m.ai},{"auto",m.autoRoll},{"origin",m.origin},
        {"layout",m.layoutName},{"parent",m.parent},{"match",m.matchId},{"opponent",m.opponent},
        {"color",m.color},{"batch",m.batch},{"first",board_of(m.frames.front())},{"start",m.frames.front().stm},
        {"initial",m.initialDie},{"external",m.externalRolls},{"board",board_of(m.state)},{"turn",m.state.stm},
        {"die",m.current_dice},{"phase",int(m.phase)},{"winner",m.winner},{"resigned",m.resigned},
        {"resignDie",m.resignDie},{"ms",m.pendingMs},{"count",m.history.size()},{"moves",Json::array()}};
    for(auto& r:m.history) {
        auto& info=m.stats.at(r.ply-1); auto& s=info.search;
        j["moves"].push_back({r.ply,r.side,r.dice,r.move.piece,r.move.from,r.move.to,r.captured,info.ms,info.memory,
            s.score,s.completed_depth,s.nodes,s.tt_hits,s.tb_hits,int(s.stop_reason),s.exact_proven});
    }
    return j;
}
Match decode(const Json& j) {
    Match m;
    require(j.at("version")==1 && j.at("seed").is_number_unsigned(),"未知版本或种子无效");
    m.start(position(board(j.at("first")),num(j.at("start"),0,1)),num(j.at("initial"),0,6),j.at("seed"));
    m.ai={num(j.at("ai").at(0),0,4),num(j.at("ai").at(1),0,4)};
    m.origin=j.at("origin"); m.layoutName=j.at("layout"); m.parent=j.at("parent"); m.autoRoll=j.at("auto");
    m.matchId=j.at("match"); m.opponent=j.at("opponent"); m.color=j.at("color"); m.batch=j.at("batch");
    auto& rows=j.at("moves");
    require(rows.is_array() && rows.size()==j.at("count") && rows.size()<=100,"手数不符");
    m.externalRolls=num(j.at("external"),0,int(rows.size())+1);
    require(!m.externalRolls || m.origin=="V1" || m.origin=="Botzone","随机流记录错误");
    auto replay=[&](int d){
        int k=int(m.history.size());
        require(m.roll_dice(k<m.externalRolls?d:0)==d,"第 "+to_string(k+1)+" 手骰点不符");
    };
    for(auto& r:rows) {
        require(r.is_array() && r.size()==16 && r.at(0)==m.history.size()+1 && r.at(1)==m.state.stm,"手数或行动方错误");
        replay(num(r.at(2),1,6));
        Move mv{uint8_t(num(r.at(3),0,11)),uint8_t(num(r.at(4),0,24)),uint8_t(num(r.at(5),0,24))};
        require(m.state.board[mv.to]==r.at(6),"吃子记录错误");
        Info i; i.ms=r.at(7); i.memory=num(r.at(8),0,INT_MAX); auto& s=i.search;
        require(i.ms>=0 && i.ms<1e15,"用时无效");
        s.best_move=mv; s.elapsed_ms=i.ms; s.score=r.at(9); s.completed_depth=r.at(10); s.nodes=r.at(11);
        s.tt_hits=r.at(12); s.tb_hits=r.at(13); s.stop_reason=SearchStopReason(num(r.at(14),0,8)); s.exact_proven=r.at(15);
        m.play(mv,i);
    }
    int d=num(j.at("die"),0,6), resigned=num(j.at("resignDie"),0,6);
    if(d || resigned) replay(d?d:resigned);
    if(j.at("resigned").get<bool>()) m.resign();
    m.pendingMs=j.at("ms");
    require(m.externalRolls<=int(rows.size())+int(d!=0 || resigned!=0),"随机流进度超出实际手数");
    require(m.pendingMs>=0 && m.pendingMs<1e15 && encode(m)==j,"重演与快照、骰点或终局不符");
    return m;
}
Imports Store::preview(const fs::path& file) {
    Imports out;
    if(file.extension()==".ewn") {
        out.games.emplace_back(file.stem().u8string(),legacy(file));
        return out;
    }
    std::ifstream stream(file,std::ios::binary);
    require(bool(stream),"无法读取 "+file.u8string());
    Json data=Json::parse(stream);
    auto& games=data.at("games");
    require(games.is_array(),"棋谱数组缺失");
    std::map<string,Json> seen;
    for(auto& e:list("导入")) {
        Match m=read(e.id); seen.emplace(m.matchId,encode(m));
    }
    int index=0;
    for(auto& g:games) {
        ++index;
        try {
            auto m=data.contains("ewn")?decode(g):botzone(g);
            if(!m.matchId.empty()) {
                auto pair=seen.emplace(m.matchId,encode(m));
                if(!pair.second) {
                    require(pair.first->second==encode(m),"比赛 ID 冲突 "+m.matchId);
                    ++out.duplicates; continue;
                }
            }
            string name=m.matchId.empty()?file.stem().u8string()+" #"+to_string(index):m.opponent+" "+m.matchId;
            out.games.emplace_back(clean_name(name),std::move(m));
        } catch(const std::exception& e) {out.errors.push_back(to_string(index)+" · "+e.what());}
    }
    return out;
}
void export_file(const fs::path& dest,const std::vector<Match>& games,bool csv,bool overwrite) {
    require(!games.empty(),"无可导出对局");
    require(dest.extension()==(csv?".csv":".json"),"请选择 .csv 或 .json 文件");
    fs::path tmp=dest; tmp+=".part-"+to_string(std::random_device{}());
    require(!fs::exists(tmp),"临时文件已存在");
    try {
        std::ofstream f;
        f.exceptions(std::ios::badbit|std::ios::failbit); f.open(tmp,std::ios::binary);
        if(csv) {
            f<<"game,red,blue,winner,plies,seed,time_ms,opponent"<<std::endl;
            int i=0;
            for(auto& m:games) {
                double ms=0; for(auto& info:m.stats) ms+=info.ms;
                string quoted(2*m.opponent.size()+2,' ');
                quoted.resize(csv_write(quoted.data(),quoted.size(),m.opponent.data(),m.opponent.size()));
                f<<++i<<','<<m.ai[0]<<','<<m.ai[1]<<','<<m.winner<<','<<m.history.size()<<','<<m.seed<<','<<ms<<','<<quoted<<std::endl;
            }
        } else {
            Json j={{"ewn",1},{"games",Json::array()}};
            for(auto& m:games) j["games"].push_back(encode(m));
            f<<j.dump(2);
        }
        f.close();
#ifdef _WIN32
        require(MoveFileExW(tmp.c_str(),dest.c_str(),MOVEFILE_WRITE_THROUGH|(overwrite?MOVEFILE_REPLACE_EXISTING:0)),"替换文件失败");
#else
        require(overwrite || !fs::exists(dest),"文件已存在");
        fs::rename(tmp,dest);
#endif
    } catch(...) {fs::remove(tmp); throw;}
}
}
