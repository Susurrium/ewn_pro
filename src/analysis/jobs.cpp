#include "analysis/jobs.h"
#include <cmath>
#include <utility>

namespace ewn::local {
namespace {
bool canceled(){return local_search_cancel && local_search_cancel->load();}
bool opponent_win(const State& s) {
    for(int die=1;die<=6;++die) for(auto m:legal(s,die)) {
        State child=s; Undo u;
        make_move(child,m,u);
        if(check_winner(child)>=0) return true;
    }
    return false;
}
}
Analysis evaluate(const State& s,int die,int depth,SearchTables& tables,const Move* played) {
    require(die>=1 && die<=6 && depth>0 && depth<=16 && check_winner(s)<0,"请指定非终局、骰点及分析深度");
    auto cfg=difficulty_config(Difficulty::ULTIMATE);
    cfg.strict_exact_depth_tt=true; cfg.use_mpc=false; cfg.use_opening_book=false;
    Analysis out; out.die=die; out.depth=depth;
    // 同一枚棋子在不同骰点下的着法具有相同的后继局面。
    std::array<double,25*25> scores;
    scores.fill(-1);
    for(int k=0;k<6;++k) {
        int d=(die-1+k)%6+1;
        double best=0;
        for(auto m:legal(s,d)) {
            State child=s; Undo u;
            make_move(child,m,u);
            bool win=check_winner(child)>=0;
            auto& q=scores[m.from*25+m.to];
            if(q<0) q=win?1:1.0-search_chance_window_exact(child,depth-1,0,1,cfg,true,nullptr,nullptr,&tables);
            if(canceled()) return out;
            best=std::max(q,best);
            if(d==die) {
                out.choices.push_back({m,q,win,!win && opponent_win(child)});
                if(played && *played==m) out.played=q;
            }
        }
        out.before+=best/6;
        if(d==die) out.best=best;
    }
    std::stable_sort(out.choices.begin(),out.choices.end(),[](auto& a,auto& b){return a.value>b.value;});
    out.complete=true;
    return out;
}
Worker::Worker():thread([this]{
    for(;;) {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock,[this]{return closing || bool(pending);});
        if(closing) return;
        auto task=std::exchange(pending,{});
        lock.unlock();
        task();
    }
}){}
Worker::~Worker(){
    revoke();
    {std::lock_guard<std::mutex> lock(mutex);closing=true;notify={};}
    cv.notify_all();thread.join();
}
void Worker::wake(std::function<void()> f){std::lock_guard<std::mutex> lock(mutex);notify=std::move(f);}
void Worker::post(JobResult r){
    std::lock_guard<std::mutex> lock(mutex);
    results.push_back(std::move(r));
    if(notify) notify();
}
std::deque<JobResult> Worker::take(){
    std::lock_guard<std::mutex> lock(mutex);
    return std::exchange(results,{});
}
void Worker::interrupt(){
    std::lock_guard<std::mutex> lock(mutex);
    if(cancel)cancel->store(true);
}
void Worker::revoke(){
    std::lock_guard<std::mutex> lock(mutex);
    if(cancel) cancel->store(true);
    pending={};
}
void Worker::submit(uint64_t id,std::function<void(Token)> fn){
    revoke();
    std::lock_guard<std::mutex> lock(mutex);
    cancel=std::make_shared<std::atomic_bool>(false);
    pending=[this,id,token=cancel,work=std::move(fn)]{
        local_search_cancel=token.get();
        JobResult r; r.id=id; r.done=true;
        try {work(token);} catch(const std::exception& e){r.error=e.what();}
        local_search_cancel=nullptr;
        post(std::move(r));
    };
    cv.notify_one();
}
void Worker::ai(uint64_t id,State s,int die,int level){
    submit(id,[=](Token token){
        JobResult r; r.id=id;
        auto cfg=difficulty_config(Difficulty(level));
        r.search=search_best_move(s,die,cfg,nullptr,&live);
        if(!*token) post(std::move(r));
    });
}
void Worker::analyze(uint64_t id,const Match& m,int index,int die,int depth,bool all){
    submit(id,[=](Token token){
        SearchTables tables;
        for(int i=all?0:index;i<(all?int(m.history.size()):index+1) && !*token;++i){
            const MoveRecord* rec=i<int(m.history.size())?&m.history.at(i):nullptr;
            JobResult r; r.id=id;
            r.analysis=evaluate(m.frames.at(i),rec?rec->dice:die,depth,tables,rec?&rec->move:nullptr);
            r.analysis.ply=i;
            post(std::move(r));
        }
    });
}
void Worker::pairs(uint64_t id,int a,int b,int count,int ms,uint64_t seed,int offset){
    submit(id,[=](Token token){
        SearchTables tables[2];
        for(int i=offset;i<count*2 && !*token;++i){
            for(auto& t:tables){t.clear_tt();t.clear_eval_cache();}
            Match game;
            game.origin="配对赛";game.batch=i/2+1;
            game.ai={i%2?b:a,i%2?a:b};
            std::mt19937_64 rng(seed+i/2);
            auto red=opening(0,rng()),blue=opening(1,rng());
            game.setup(red,blue,RED,rng());
            while(game.has_active_game()) {
                require(game.history.size()<100,"超出步数限制");
                int c=game.state.stm;
                int die=game.roll_dice();
                auto cfg=difficulty_config(Difficulty(game.ai[c]),ms);
                auto res=search_best_move(game.state,die,cfg,nullptr,&tables[c]);
                if(*token) return;
                game.play(res.best_move,{res.elapsed_ms,0,res});
            }
            JobResult r; r.id=id; r.game=std::make_shared<Match>(std::move(game));
            post(std::move(r));
        }
    });
}
}
