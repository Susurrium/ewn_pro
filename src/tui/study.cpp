#include "tui/controller.h"
#include <cmath>

namespace ewn::local {
Lines odds(const State& s,int candidate){
    Lines out;
    for(int c=0;c<2;++c){
        out.push_back(side(c)+"   可动  必选  可选");
        int mask=s.mask[c];
        if(!mask)continue;
        for(int i=0;i<6;++i)if(mask&(1<<i)){
            auto p=get_piece_dice_profile(mask,i);
            int n=int(std::round(get_piece_coverage(mask,i)*6));
            string row=piece(c*6+i)+"     "+to_string(n)+"/6   "+to_string(p.forced)+"/6   "+to_string(p.choice)+"/6";
            if(candidate>=0 && piece_side(candidate)==c){
                int after=mask & ~(1<<piece_idx(candidate));
                row+=" → "+to_string(after?int(std::round(get_piece_coverage(after,i)*6)):0)+"/6";
            }
            out.push_back(row);
        }
        string mapping;
        for(int d=1;d<=6;++d){auto p=get_movable_pieces(mask,d);mapping+=to_string(d)+"→"+to_string(p.p1+1)+(p.p2>=0?"/"+to_string(p.p2+1):"")+" ";
            if(d%3==0){out.push_back(mapping);mapping.clear();}}
    }
    return out;
}
void Controller::openReplay(const Match& m){
    review=m;ply=int(m.history.size());before=false;navigate(Replay);
}
void Controller::editor(const Match& m){
    edit=m;board=board_of(m.state);turn=m.state.stm;die=m.current_dice;paint=0;exercise=m.origin;navigate(Editor,true);
}
namespace {
struct Sample {string label;int die;std::vector<std::pair<int,int>> pieces;};
const std::vector<Sample> samples={
    {"双候选 · R3 或 R6",4,{{12,2},{13,5},{5,7},{19,11}}},
    {"单侧替代 · 只可走 R3",6,{{10,0},{12,2},{22,8}}},
    {"边界 · R1 只能向下",1,{{4,0},{19,6}}},
    {"自吃 · R3 可吃 R6",4,{{12,2},{13,5},{5,7},{19,11}}},
    {"进角 · R2 走至 (5,5)",2,{{18,1},{22,9}}},
    {"全歼 · R5 吃掉 B1",5,{{6,4},{7,6}}},
    {"1v1 · R6 覆盖全部骰点",3,{{7,5},{17,6}}},
    {"2v2 · R1 或 R5",2,{{6,0},{10,4},{15,8},{18,9}}},
    {"恢复 · 保存后仍为 5 点",5,{{6,4},{20,1},{18,11}}}
};
string ratio(int a,int n){return n?percent(double(a)/n):"暂无";}
void batchView(Controller& c,Screen& v){
    auto n=int(c.games.size());int red=0,wins=0,ar=0,ab=0,plies=0;double time=0;
    for(int i=0;i<n;++i){auto& m=c.games[i];red+=m.winner==0;wins+=m.winner==i%2;
        ar+=i%2==0 && m.winner==0;ab+=i%2==1 && m.winner==1;
        plies+=int(m.history.size());for(auto& x:m.stats)time+=x.ms;}
    v.title="同骰换边配对赛";
    v.heading=to_string(n)+" / "+to_string(c.pairs*2)+" 盘   完整配对 "+to_string(n/2)+"   未配对 "+to_string(n%2);
    v.notes={"A 胜率 "+ratio(wins,n)+"   B 胜率 "+ratio(n-wins,n),"红胜 "+ratio(red,n)+"   蓝胜 "+ratio(n-red,n),
        "A 执红 "+ratio(ar,(n+1)/2)+"  执蓝 "+ratio(ab,n/2),"B 执红 "+ratio(n/2-ab,n/2)+"  执蓝 "+ratio((n+1)/2-ar,(n+1)/2),
        "平均手数 "+(n?to_string(double(plies)/n):"暂无")+"   平均搜索 "+(plies?to_string(int(time/plies))+" ms":"暂无")};
    if(c.busy)v.add("p","暂停",[&c]{c.cancel();c.paused=true;});
    else if(n<c.pairs*2)v.add("r","继续未完成比赛",[&c]{c.startBatch(true);});
    v.add("x","停止并保留结果",[&c]{c.cancel();c.paused=false;c.message="已停止，未完成的单局不计分";});
    if(n){v.add("c","导出 CSV",[&c]{c.exportGames(true);});v.add("j","导出 JSON",[&c]{c.exportGames(false);});}
    for(int i=0;i<n;++i)v.add(to_string(i+1),c.games[i].summary(),[&c,i]{c.openReplay(c.games.at(i));});
}
}
void Controller::analysisView(Screen& v){
    if(page==Observe){
        v.title="AI 对战";v.heading="每对交换执色，固定布阵与骰序";
        v.add("1","单局观战",[this]{setup(2);});
        auto budget=[this](int n){int t=difficulty_config(Difficulty(n),ms).time_limit_ms;return "AI"+to_string(n)+(t?" · "+to_string(t)+" ms":" · 固定一层");};
        v.add("2","策略 A   "+budget(a),[this]{a=a%4+1;});v.add("3","策略 B   "+budget(b),[this]{b=b%4+1;});
        v.add("4","配对数   "+to_string(pairs),[this]{ask("配对数 1–200",[this](string s){pairs=integer(s,1,200);});});
        v.add("5","预算   "+to_string(ms)+" ms",[this]{ask("每手 10–1000 ms",[this](string s){ms=integer(s,10,1000);});});
        v.add("6","种子   "+to_string(seriesSeed),[this]{ask("种子",[this](string s){seriesSeed=seedNumber(s);});});
        v.add("g","开始配对赛",[this]{startBatch(false);});
        for(const auto& key:db.keys("matches")){
            v.add("#"+key,"查看比赛 "+key,[this,key]{
                auto config=db.get("matches",key);
                std::vector<Match> loaded;
                for(int i=1;i<=2*config.at(2).get<int>();++i){
                    auto row=db.get("match_games",key+"-"+to_string(i));
                    if(row.is_null())break;
                    loaded.push_back(db.read(row.at(2)));
                }
                a=config.at(0);b=config.at(1);pairs=config.at(2);ms=config.at(3);seriesSeed=config.at(4);
                games=std::move(loaded);series=key;navigate(Batch);
            });
        }
        return;
    }
    if(page==Batch){batchView(*this,v);return;}
    if(page==Study){
        v.title="研究  /  练习局面";int id=0;
        for(auto& s:samples)v.add(to_string(++id),s.label,[this,s]{
            Board b;b.fill(-1);for(auto [sq,p]:s.pieces)b.at(sq)=p;
            Match m;m.start(position(b,0),s.die,randomSeed());m.origin=s.label;editor(m);
        });
        v.add("0","空盘编辑",[this]{Match m;clear_state(m.state);m.origin="自由摆局";editor(m);});
        if(game.exists())v.add("c","从当前局面编辑",[this]{editor(game);});
        for(auto& name:db.keys("scenarios"))v.add(to_string(++id),name,[this,name]{editor(decode(db.get("scenarios",name)));});
        return;
    }
    if(page==Editor){
        v.title="自由摆局";v.heading=exercise;State raw{};clear_state(raw);
        std::copy(board.begin(),board.end(),raw.board);raw.stm=turn;
        try{raw=position(board,turn);v.die=die;if(check_winner(raw)>=0)v.notes.push_back("终局 · 仅展示");else for(auto m:legal(raw,die))v.notes.push_back(notation(m,board[m.to]));}
        catch(const std::exception& e){v.notes.push_back(e.what());}
        v.board=raw;v.hint="Tab 棋盘   方向键移动   Enter 放置   Del 移除   T 换方   D 骰点";
        auto make=[this]{Match m;m.start(position(board,turn),die,randomSeed());m.ai={0,0};m.ai[1-turn]=pref("难度");m.origin="练习";m.layoutName=exercise;return m;};
        v.add("p","棋托  "+piece(paint),[this]{paint=(paint+1)%12;});
        v.add("e","按坐标编辑",[this]{ask("棋子 x y，例如 R3 3 3 或 . 3 3",[this](string s){std::istringstream in(s);string p,t;int x,y;
            require(bool(in>>p>>x>>y)&&!(in>>t)&&cli::cli_coords_valid(x,y),"格式或坐标无效");
            int sq=cli::cli_to_sq(x,y);if(p=="."){board[sq]=-1;return;}
            require(p.size()==2 && (p[0]=='R'||p[0]=='B'),"编号无效");paint=(p[0]=='B'?6:0)+integer(p.substr(1),1,6)-1;cell(sq);
        });});
        v.add("t","行动方  "+side(turn),[this]{turn^=1;});v.add("d","骰点  "+(die?to_string(die):"未掷"),[this]{die=(die+1)%7;});
        v.add("r","重置",[this]{board=board_of(edit.state);turn=edit.state.stm;die=edit.current_dice;});
        v.add("a","分析",[this,make]{auto m=make();analyze(m,0,die,false);});
        v.add("s","保存局面",[this,make]{auto m=make();ask("练习名称",[this,m](string s){s=clean_name(s);auto save=[this,m,s]{db.put("scenarios",s,encode(m));message="已保存";};if(db.get("scenarios",s).is_null())save();else confirm("覆盖局面？",save);});});
        v.add("g","开始练习",[this,make]{practice(make());});return;
    }
    if(page==Replay){
        int n=int(review.history.size());int at=ply-(before && ply>0);
        v.title="棋谱  /  "+review.origin;v.heading=to_string(ply)+" / "+to_string(n)+(before?"  落子前":"  落子后")+"   ×"+to_string(speed);
        v.board=review.frames.at(at);v.die=at<n && before && ply?review.history[at].dice:at==n?review.current_dice:at==0?review.initialDie:0;
        v.hint="← → 逐手   Home / End 首尾   G 跳转   B 前后   Space 播放   Esc 返回";
        if(ply){
            auto& r=review.history[ply-1];v.from=r.move.from;v.to=r.move.to;
            auto& info=review.stats[ply-1];v.notes={record(r),diagnostics(info)};
            if(info.memory)v.notes.push_back("内存 "+to_string(info.memory)+" KB");
        }
        if(at==n)v.notes.push_back(review.result());
        v.add("prev","上一手",[this]{ply=std::max(0,ply-1);});v.add("next","下一手",[this,n]{ply=std::min(n,ply+1);});
        v.add("g","跳至指定手",[this,n]{ask("手数 0–"+to_string(n),[this,n](string s){ply=integer(s,0,n);});});
        v.add("b","切换落子前后",[this]{before=!before;});
        v.add("r",playing?"暂停":"自动播放",[this,n]{if(ply==n)ply=0;playing=!playing;due=Clock::now();});
        v.add("+","加速",[this]{speed=std::min(speed*2,8);});v.add("-","减速",[this]{speed=std::max(speed/2,1);});
        if(ply)v.add("a","分析本手",[this]{analyze(review,ply-1,review.history[ply-1].dice,false);});
        v.add("w","整局分析",[this]{analyze(review,0,0,true);});
        v.add("e","从这里编辑局面",[this,at,d=v.die]{Match m;m.start(review.frames.at(at),d,randomSeed());editor(m);});
        v.add("f","从这里练习",[this,at,d=v.die]{
            Match m;m.start(review.frames.at(at),d,randomSeed());require(m.winner<0,"终局不能继续");
            m.ai={0,0};m.ai[1-m.state.stm]=pref("难度");m.origin="练习";m.layoutName="复盘分支";
            m.parent=review.origin+" "+review.matchId+" #"+to_string(ply)+(before?" 前":" 后");
            practice(m);
        });
        v.add("j","导出 JSON",[this]{exportGames(false);});
        v.add("l","其他棋谱",[this]{back();if(page==Detail)back();openLibrary();});
        for(auto& r:review.history)v.add(to_string(r.ply),record(r),[this,k=r.ply]{ply=k;playing=false;});
        return;
    }
    v.title=page==Trend?"整局分析  /  红方视角":"候选走法  /  行动方视角";
    v.heading="深度 "+to_string(pref("深度"))+(busy?"   计算中…":"   已计算 "+to_string(lines.size())+" 手");
    if(page==Trend){
        v.notes={"手数   骰前   骰后   实走   骰点变化   决策损失"};
        double largest=-1;int critical=0;
        for(auto& r:lines){
            if(!r.complete)continue;
            auto& rec=source.history.at(r.ply);auto red=[&](double x){return percent(rec.side?1-x:x);};
            double luck=(r.best-r.before)*(rec.side?-1:1);
            string label=to_string(r.ply+1)+"  "+red(r.before)+"  "+red(r.best)+"  "+red(r.played)+"  "+(luck>0?"+":"")+percent(luck)+"  "+percent(r.best-r.played);
            bool safe=false,win=false,lost=false;
            for(auto& c:r.choices){safe|=!c.exposed;win|=c.immediate;if(c.move==rec.move)lost=c.exposed;}
            if(win && r.played<1)label+=" 错失直接胜";
            if(safe && lost)label+=" 可避险";
            auto count=[&](int k){auto& s=source.frames.at(k);return popcount6(s.mask[0])+popcount6(s.mask[1]);};
            if(count(r.ply)>4 && count(r.ply+1)<=4)label+=" 残局";
            if(std::abs(r.before-r.played)>largest){largest=std::abs(r.before-r.played);critical=r.ply+1;}
            v.add(to_string(r.ply+1),label,[this,p=r.ply]{back();ply=p+1;before=true;});
        }
        if(critical)v.notes.push_back("最大变化 · 第 "+to_string(critical)+" 手");
    } else {
        auto& s=source.frames.at(analysisIndex);v.board=s;
        if(!lines.empty()){
            auto& r=lines.front();v.die=r.die;
            v.heading+="   "+side(s.stm)+" 骰点 "+to_string(r.die);
            int k=0;
            for(auto& c:r.choices){auto m=c.move;bool actual=analysisIndex<int(source.history.size()) && source.history[analysisIndex].move==m;
                string label=notation(m,s.board[m.to])+"  "+percent(c.value)+(actual?" 实走":"")+(r.complete && c.value==r.best?" 推荐":"")+(c.immediate?" 直接胜":"");
                if(r.complete)label+=" 差 "+percent(r.best-c.value);
                v.add(to_string(k+1),label,[this,k]{index=k;});++k;
            }
            if(index>=0 && index<k){auto m=r.choices[index].move;v.from=m.from;v.to=m.to;v.notes=odds(s,s.board[m.to]);}
        }
    }
    if(busy)v.add("x","取消分析并保留已完成结果",[this]{
        worker.interrupt();message="已请求停止 · 只展示已完成的计算";
    });
    if(!lines.empty() && !lines.back().complete)v.heading+=" · 未完整计算";
    v.add("0","返回",[this]{back();});
}
}
