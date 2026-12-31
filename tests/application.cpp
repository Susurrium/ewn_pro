#include "tui/controller.h"
#include "cli/save_load.h"
#include "core/tb_k4_reader.h"
#include "core/eval_nnue.h"
#include <iostream>
#include <cmath>
using namespace ewn;
using namespace ewn::local;

namespace {
void finish(Controller& c) {
    auto deadline=Clock::now()+std::chrono::seconds(15);
    while(c.automatic() && Clock::now()<deadline){c.tick();std::this_thread::sleep_for(std::chrono::milliseconds(2));}
    require(!c.busy && !c.failed && !c.automatic(),"任务未正常结束 "+c.message);
}
void rejected(const Action& call) {
    try {call();}catch(const std::runtime_error& e){std::cout<<"已拒绝 · "<<e.what()<<std::endl;return;}
    throw std::runtime_error("错误操作未拒绝");
}
void interactions(Controller& c) {
    rejected([&]{c.command("2");});rejected([&]{c.command("3");});
    c.command("1");c.command("9");rejected([&]{c.command("g");});
    c.command("8");c.command("1 2 3 4 5 6");c.command("2");
    require(c.draft.placing==BLUE && c.draft.layout[1][0]==1,"换边丢失草稿");
    c.command("g");c.tick();c.tick();require(c.busy,"AI 应开始搜索");
    c.command("s");std::this_thread::sleep_for(std::chrono::milliseconds(75));c.tick();
    require(c.game.history.empty(),"保存时 AI 越权落子");c.command("中文测试");
    c.command("m");c.command("8");c.command("1");c.command("g");c.tick();
    require(c.game.history.empty() && c.game.current_dice==4,"旧任务影响新对局");
    auto frozen=encode(c.game);
    for(auto s:{"roll","0 0 1 1","3 3 3 3","3 3 2 2","3 3 4 4 x","5 5 2 3"}){
        rejected([&]{c.command(s);});require(encode(c.game)==frozen,"错误输入改变了局面");
    }
    c.cell(12);c.cell(13);require(c.prompt.buttons.size()==3,"缺少改选");
    c.submit("c");require(c.selected==13 && encode(c.game)==frozen,"应改选红6");
    c.cell(12);c.cell(13);c.submit("n");require(encode(c.game)==frozen,"取消错误");
    c.command("3 3 4 3");c.submit("y");require(c.game.history.back().captured==5,"自吃记录错误");
    finish(c);require(c.game.history.size()==2,"电脑未应答");
    c.command("h");c.command("prev");c.command("b");c.command("a");finish(c);
    require(c.lines.size()==1 && c.lines[0].choices.size()==6,"双候选分析缺失");
    c.back();c.command("w");finish(c);require(c.lines.size()==2,"整局分析中断");
    c.back();c.command("w");require(!c.busy && c.lines.size()==2,"缓存未复用");c.back();
    c.command("f");require(c.game.current_dice==4 && c.game.history.empty(),"分支骰点无效");
    c.command("u");require(c.game.history.size()==2,"原局丢失");
    c.command("u");require(c.game.has_active_game() && c.game.bot(),"嵌套练习丢失实战");c.command("m");
    c.command("1");c.command("1");c.command("g");require(c.page==Pass && !c.view().board,"双人泄露布阵");
    c.command("1");c.command("g");require(c.prompt.open(),"替换实战前必须确认");
    c.command("y");require(c.game.ai[0]==0 && c.game.ai[1]==0,"双人控制错误");
    c.command("roll");c.command("p");c.command("x");c.command("y");
    require(c.game.winner==1 && c.db.read(c.slot.id).resigned,"终局认输读取错误");
    c.command("m");c.command("5");c.a=1;c.b=2;c.pairs=1;c.ms=30;c.command("g");
    c.command("p");require(!c.busy,"暂停配对赛失败");c.command("r");finish(c);
    require(c.games.size()==2,"配对数量错误");
    auto& x=c.games[0];auto& y=c.games[1];
    require(x.ai[0]==y.ai[1] && board_of(x.frames[0])==board_of(y.frames[0]),"配对阵型不同");
    for(size_t k=0;k<std::min(x.history.size(),y.history.size());++k)require(x.history[k].dice==y.history[k].dice,"骰序不同");
    c.back();c.games.clear();c.command("#"+c.series);
    require(c.games.size()==2 && c.games[0].seed==c.games[1].seed,"配对关系读档失败");
}
void evaluations() {
    Match m;m.setup(opening(0,1),opening(1,2),0,0);
    SearchTables tables;auto cfg=difficulty_config(Difficulty::ULTIMATE);cfg.strict_exact_depth_tt=true;
    for(int d=1;d<=6;++d){
        auto r=evaluate(m.state,d,3,tables);
        Move best{};float expected=search_root_exact(m.state,d,3,cfg,false,best);
        require(std::abs(expected-r.best)<1e-6,"候选最大值不符");
        for(auto& c:r.choices){State child=m.state;Undo u;make_move(child,c.move,u);
            auto q=1-search_chance_window_exact(child,2,0,1,cfg,false);
            require(std::abs(q-c.value)<1e-6,"候选估值不符");}
    }
    for(int mask=1;mask<64;++mask)for(int i=0;i<6;++i){
        int f=0,k=0;
        for(int d=1;d<=6;++d){auto p=get_movable_pieces(mask,d);if(p.p1==i || p.p2==i){if(p.count()==1)++f;else ++k;}}
        auto p=get_piece_dice_profile(mask,i);
        require(p.forced==f && p.choice==k && std::abs(get_piece_coverage(mask,i)*6-k-f)<1e-6,"骰点覆盖错误");
    }
}
}
int main() try {
    init_core();require(nnue_init_from_embedded(),"加载网络失败");require(tb_k4_load("data/tb_k4.bin"),"缺少表库");
    Options options;options.db=":memory:";options.plain=true;options.seed=0;
    Controller c(options);interactions(c);evaluations();
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<std::endl;return 1;}
