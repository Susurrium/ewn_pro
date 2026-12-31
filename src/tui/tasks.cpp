#include "tui/controller.h"
#include <utility>

namespace ewn::local {
namespace {
Json pack(const Analysis& r){
    Json choices=Json::array();
    for(auto& c:r.choices)choices.push_back({c.move.piece,c.move.from,c.move.to,c.value,c.immediate,c.exposed});
    return {r.ply,r.die,r.depth,r.before,r.best,r.played,r.complete,choices};
}
Analysis unpack(const Json& j,const Match& m){
    Analysis r;
    r.ply=j.at(0);r.die=j.at(1);r.depth=j.at(2);r.before=j.at(3);r.best=j.at(4);r.played=j.at(5);r.complete=j.at(6);
    auto& s=m.frames.at(r.ply);
    for(auto& a:j.at(7)){
        Candidate c{{a.at(0),a.at(1),a.at(2)},a.at(3),a.at(4),a.at(5)};
        string err;require(is_legal_move(s,r.die,c.move,err),"无效分析缓存");r.choices.push_back(c);
    }
    require(r.complete && r.choices.size()==legal(s,r.die).size(),"分析缓存不完整");return r;
}
}
void Controller::analyze(const Match& m,int at,int d,bool all){
    require(all?!m.history.empty():d>0,"请先掷骰或选择有记录的棋谱");
    source=m;analysisIndex=at;int depth=pref("深度");lines.clear();
    auto fingerprint=encode(m);
    fingerprint.erase("ms");
    cacheKey=opt.signature+"/"+to_string(depth)+"/"+(all?"all":to_string(at)+"/"+to_string(d))+"/"+fingerprint.dump();
    auto cached=db.get("move_analysis",cacheKey);
    if(!cached.is_null()) for(auto& j:cached)lines.push_back(unpack(j,source));
    navigate(all?Trend:Review);
    if(!lines.empty()){message="已读取相同配置的分析";return;}
    busy=true;job=2;worker.analyze(++generation,source,at,d,depth,all);
}
void Controller::startBatch(bool resume){
    if(!resume){
        games.clear();series=to_string(Clock::now().time_since_epoch().count());
        db.put("matches",series,{a,b,pairs,ms,seriesSeed});navigate(Batch);
    }
    require(!busy && int(games.size())<pairs*2,"比赛已完成或正在进行");
    busy=true;job=3;paused=false;
    worker.pairs(++generation,a,b,pairs,ms,seriesSeed,int(games.size()));
}
bool Controller::automatic() const {
    if(prompt.open() || blocked || small || (failed && page==Play) || quit)return false;
    if(page==Play)return !paused && (game.bot() || (game.autoRoll && !game.current_dice));
    return (page==Replay && playing) || ((page==Review || page==Trend || page==Batch) && busy);
}
void Controller::accountTime(){
    auto now=Clock::now();
    if(page==Play && !game.bot() && !paused && !small && !blocked && !prompt.open() && now>due)
        game.pendingMs+=std::chrono::duration<double,std::milli>(now-std::max(tickAt,due)).count();
    tickAt=now;
}
void Controller::tick(){
    accountTime();
    auto now=Clock::now();
    if(prompt.open() || small || blocked || quit || page==Help || page==Pause || (paused && page==Play))return;
    if(now<due && page==Play)return;
    for(auto& r:worker.take()){
        if(r.id!=generation)continue;
        if(!r.error.empty()){failed=page==Play;cancel();message=r.error;return;}
        if(r.done){
            busy=false;
            if(job==2 && !lines.empty() && lines.back().complete && (page!=Trend || lines.size()==source.history.size())){
                Json rows=Json::array();for(auto& item:lines)rows.push_back(pack(item));
                db.put("move_analysis",cacheKey,rows);
            }
            job=0;continue;
        }
        if(job==1 && page==Play && game.bot()){
            busy=false;job=0;
            if(pendingVersion!=version || pendingDie!=game.current_dice || pendingState.stm!=game.state.stm ||
               board_of(pendingState)!=board_of(game.state))continue;
            try{commitMove(r.search.best_move,{r.search.elapsed_ms,0,r.search});}
            catch(const std::exception& e){failed=true;message=string("搜索结果错误 · ")+e.what();}
            return;
        }
        if(job==2)lines.push_back(std::move(r.analysis));
        if(job==3 && r.game){
            try{
                db.savePair(*r.game,series,int(games.size())+1);
                games.push_back(*r.game);
            }catch(...){cancel();throw;}
        }
    }
    if(!automatic() || busy)return;
    if(page==Replay && playing && now>=due){
        if(ply<int(review.history.size()))++ply;
        else playing=false;
        due=now+std::chrono::milliseconds(1000/speed);
    }else if(page==Play){
        if(!game.current_dice){roll();return;}
        if(game.bot()){
            job=1;busy=true;pendingState=game.state;pendingVersion=version;pendingDie=game.current_dice;
            worker.ai(++generation,game.state,game.current_dice,game.ai[game.state.stm]);
        }
    }
}
}
