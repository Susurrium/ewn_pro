#include "tui/controller.h"
#include <charconv>
#include <iomanip>
#include <utility>

namespace ewn::local {
string trim(string s) {
    auto a=s.find_first_not_of(" \t\r\n");
    return a==string::npos?"":s.substr(a,s.find_last_not_of(" \t\r\n")-a+1);
}
uint64_t seedNumber(const string& s) {
    uint64_t n=0;
    auto r=std::from_chars(s.data(),s.data()+s.size(),n);
    require(r.ec==std::errc{} && r.ptr==s.data()+s.size(),"请输入十进制非负整数");
    return n;
}
int integer(const string& s,int lo,int hi) {
    auto n=seedNumber(s);
    require(n>=uint64_t(lo) && n<=uint64_t(hi),"请输入 "+to_string(lo)+" 至 "+to_string(hi));
    return int(n);
}
string percent(double v) {
    std::ostringstream os;os<<std::fixed<<std::setprecision(1)<<100*v<<'%';return os.str();
}
uint64_t Controller::randomSeed() const {
    if(opt.seed) return *opt.seed;
    std::random_device rd;return (uint64_t(rd())<<32)^rd();
}
Controller::Controller(Options o):opt(std::move(o)),db(opt.db) {
    prefs={{"彩色",1},{"基础边框",0},{"鼠标",1},{"动画",1},{"音乐",0},{"音效",1},
           {"自动掷骰",0},{"自吃提醒",1},{"难度",4},{"深度",5},{"走法提示",1}};
    auto saved=db.get("settings","user");
    if(!saved.is_null()) for(auto& p:prefs.items()) if(saved.contains(p.key())) {
        int val=saved.at(p.key()).get<int>();
        bool level=p.key()=="难度" || p.key()=="深度";
        require(val>=int(level) && val<=(p.key()=="难度"?4:p.key()=="深度"?12:1),"设置无效 "+p.key());
        p.value()=val;
    }
    entries=db.list("自动");
    seriesSeed=randomSeed();
    if(opt.load) {
        auto all=db.list();
        auto it=std::find_if(all.begin(),all.end(),[&](auto& e){return e.id==opt.load;});
        require(it!=all.end(),"找不到指定存档"); loadEntry(*it);
    } else if(opt.scenario) {navigate(Study);command(to_string(opt.scenario));}
    else if(!opt.importFile.empty()) importFile(opt.importFile);
    else if(!opt.plain && !entries.empty()){
        auto recent=entries.front();
        confirm("继续最近的对局？  "+recent.time+"  "+recent.summary,[this,recent]{loadEntry(recent);});
    }
}
void Controller::setPref(string key,int val){auto p=prefs;p[key]=val;db.put("settings","user",p);prefs=p;}
void Controller::ask(string title,std::function<void(string)> fn){prompt={std::move(title),std::move(fn),{},0};}
void Controller::confirm(string title,Action fn){prompt={std::move(title),{},{{"n","取消",[]{}},{"y","确认",fn}},0};}
void Controller::cancel(){worker.revoke();++generation;busy=false;job=0;}
void Controller::navigate(Page next,bool focus){
    if(next!=Help && next!=Pause && next!=Settings) cancel();
    stack.push_back({page,index,cursor,selected,grid});
    page=next;index=0;selected=-1;cursor=0;grid=focus;playing=false;
    tickAt=Clock::now();
}
void Controller::root(Page next){
    cancel();stack.clear();page=next;index=cursor=0;selected=-1;grid=next==Play;
    playing=failed=single=paused=false;due={};tickAt=Clock::now();
    if(next==Home) entries=db.list("自动");
}
void Controller::back(){
    if(prompt.open()){prompt={};return;}
    if(page==Home){requestExit();return;}
    if(page==Play){autoSave();navigate(Pause);return;}
    if(page==Batch && busy){confirm("停止配对赛并保留完整对局？",[this]{cancel();back();});return;}
    if(page!=Help && page!=Pause && page!=Settings) cancel();
    if(stack.empty()){root(Home);return;}
    auto v=stack.back();stack.pop_back();
    page=v.page;index=v.index;cursor=v.cursor;selected=v.selected;grid=v.grid;
    playing=false;tickAt=Clock::now();
    if(page==Library) openLibrary(kind);
    if(page==Home) entries=db.list("自动");
    if(page==Batch && !busy && int(games.size())<2*pairs)paused=true;
}
void Controller::requestExit(){
    auto exit=[this]{cancel();quit=true;};
    if(game.has_active_game() || !dirty.empty()) autoSave();
    if(!dirty.empty() || busy || game.has_active_game()) confirm(dirty.empty()?"退出程序并停止后台任务？":"进度未保存 · "+lastSaved+" 仍要退出？",exit);
    else exit();
}
void Controller::autoSave(){
    if(!game.exists()) return;
    try {
        auto dest=slot;
        dest.kind=game.winner<0?"自动":"终局";
        if(!dest.id) dest.name="对局 "+to_string(Clock::now().time_since_epoch().count());
        slot=db.save(game,dest);
        dirty.clear(); lastSaved="上次保存 · "+game.summary();
    } catch(const std::exception& e){dirty=string("未保存 · ")+e.what();}
}
void Controller::practice(Match m){
    require(m.winner<0,"终局不能继续");
    if(game.exists()) branches.emplace_back(game,slot);
    replace(std::move(m));
}
void Controller::replace(Match m,Entry e){
    require(m.exists(),"空对局");
    ++version;
    root(m.winner<0?Play:End);game=std::move(m);slot=e;lastSaved="尚未保存";panel=0;
    autoSave();ready();
    paused=game.ai[0] && game.ai[1];
    message=game.layoutName+" · "+side(game.frames.front().stm)+"先手 · 种子 "+to_string(game.seed);
}
void Controller::ready(){
    selected=-1;
    if(game.current_dice){
        auto v=legal(game.state,game.current_dice);
        require(!v.empty(),"当前骰点没有合法走法");
        cursor=v.front().from;
        if(!game.bot() && cursor==v.back().from) selected=cursor;
    }
}
void Controller::roll(){
    require(game.phase==SessionPhase::NEED_ROLL,"已掷骰，请沿用当前点数");
    game.roll_dice();++version;ready();autoSave();effect=1;
    due=Clock::now()+std::chrono::milliseconds(opt.plain || !pref("动画")?0:450/speed);
}
void Controller::commitMove(Move m,Info info){
    game.play(m,info);++version;
    message=record(game.history.back());
    effect=game.winner>=0?4:game.history.back().captured>=0?3:2;
    cursor=m.to;selected=-1;index=0;autoSave();
    if(game.winner>=0){root(End);return;}
    if(single){single=false;paused=true;}
    due=Clock::now()+std::chrono::milliseconds(opt.plain?0:(game.ai[0]&&game.ai[1]?850:pref("动画")?200:0)/speed);
    tickAt=Clock::now();
}
void Controller::move(Move m,bool interactive){
    require(page==Play && !game.bot() && game.current_dice,"请等待玩家回合并先掷骰");
    string err;
    if(!is_legal_move(game.state,game.current_dice,m,err)) throw std::runtime_error(err);
    int cap=game.state.board[m.to];
    auto play=[this,m]{commitMove(m,{game.pendingMs,0,{}});};
    if(cap>=0 && piece_side(cap)==game.state.stm){
        if(interactive) for(auto v:legal(game.state,game.current_dice)) if(v.from==m.to){
            prompt={"选择操作",{},{{"n","取消",[]{}},{"c","改选 "+piece(cap),[this,m]{selected=cursor=m.to;}},{"y",notation(m,cap),play}},0};return;
        }
        if(pref("自吃提醒")){confirm(notation(m,cap)+"？",play);return;}
    }
    play();
}
void Controller::cell(int sq,int drag){
    require(sq>=0 && sq<25,"格子越界");
    if(page==Setup){
        int c=draft.placing;auto p=c?BLUE_START_SQ:RED_START_SQ;
        int pos=int(std::find(p,p+6,sq)-p);
        require(pos<6,"请选择己方出发格");
        if(drag>=25){arrange(c,pos,drag-24);return;}
        int from=drag>=0?drag:selected;
        if(from>=0){
            auto src=std::find(p,p+6,from);require(src!=p+6,"请选择己方出发格");
            std::swap(draft.layout[c][pos],draft.layout[c][src-p]);draft.how[c]="手动";selected=-1;
        }else if(draft.layout[c][pos]) selected=sq;
        else for(int i=1;i<=6;++i) if(std::count(draft.layout[c].begin(),draft.layout[c].end(),i)==0){arrange(c,pos,i);break;}
        return;
    }
    if(page==Editor){
        if(drag>=0) std::swap(board[sq],board[drag]);
        else {for(auto& p:board) if(p==paint) p=-1;board[sq]=paint;}
        return;
    }
    require(page==Play && !game.bot() && game.current_dice,"请先掷骰或等待电脑");
    int from=drag>=0?drag:selected;
    if(from==sq){selected=-1;return;}
    auto moves=legal(game.state,game.current_dice);
    for(auto m:moves) if(m.from==from && m.to==sq){move(m,true);return;}
    if(drag<0) for(auto m:moves) if(m.from==sq){selected=sq;return;}
    throw std::runtime_error("请选择可动棋子或其合法落点");
}
void Controller::submit(string s){
    auto p=prompt;
    if(p.accept){prompt={};p.accept(trim(s));return;}
    if(s.empty()) s=p.buttons.at(p.index).key;
    for(auto& item:p.buttons) if(s==item.key){prompt={};item.run();return;}
    throw std::runtime_error("请选择对话框中的选项");
}
void Controller::activate(int i){
    auto viewData=view();require(i>=0 && i<int(viewData.items.size()),"选项越界");
    viewData.items[i].run();
}
void Controller::command(string cmd){
    message.clear();cmd=trim(cmd);
    if(prompt.open()){if(cmd=="back")prompt={};else submit(cmd);return;}
    if(cmd=="back"){back();return;}
    if(cmd=="help" || cmd=="?"){if(page!=Help) navigate(Help);return;}
    if(cmd=="save") cmd=page==Home?"3":"s";
    if(cmd=="history") cmd="h";
    if(cmd=="moves") cmd="l";
    if(cmd=="roll") cmd="r";
    if(page==Play && cmd=="r" && game.current_dice && !game.bot())
        throw std::runtime_error("已掷骰，当前骰点为 "+to_string(game.current_dice));
    if(cmd=="menu" || cmd=="pause" || cmd=="q" || cmd=="quit") cmd="m";
    if(cmd.size()==1 && cmd[0]>='A' && cmd[0]<='Z') cmd[0]+='a'-'A';
    auto v=view();
    if(cmd.empty() && page==Play){require(!game.current_dice && !game.bot(),"请输入走法");roll();return;}
    if(cmd.empty() && page==Import){back();return;}
    if(cmd.empty() && !v.items.empty()){activate(index);return;}
    for(auto& item:v.items) if(item.key==cmd){item.run();return;}
    if(page==Play){
        for(char& c:cmd) if(c==',' || c=='(' || c==')') c=' ';
        std::istringstream in(cmd); int x,y,u,w;string tail;
        require(bool(in>>x>>y>>u>>w) && !(in>>tail),"请输入四个坐标 x1 y1 x2 y2");
        require(cli::cli_coords_valid(x,y) && cli::cli_coords_valid(u,w),"坐标越界，应为 1 至 5");
        Move m;string err;
        if(!is_legal_move_squares(game.state,game.current_dice,cli::cli_to_sq(x,y),cli::cli_to_sq(u,w),m,err)) throw std::runtime_error(err);
        move(m,false);return;
    }
    throw std::runtime_error("无效选项，输入 help 查看说明");
}
}
