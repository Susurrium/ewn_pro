#include "tui/controller.h"
#include <numeric>

namespace ewn::local {
namespace {
const Lines levels={"玩家","简单 · 1 层","中等 · 3 层","困难 · 5 层","终极 · 16 层上限"};
const Lines modes={"人机对弈","本地双人","电脑观战"};
string toggle(int value){return value?"开":"关";}
string sequence(Layout l){string s;for(int p:l)s+=p?to_string(p)+" ":"_ ";return s;}
}
void Controller::layout(int c,int type){
    auto& l=draft.layout[c];
    if(type==0) {l=opening(c,draft.rng());draft.how[c]="智能";}
    if(type==1) {std::iota(l.begin(),l.end(),1);std::shuffle(l.begin(),l.end(),draft.rng);draft.how[c]="随机";}
    if(type==2) {l.fill(0);draft.how[c]="手动";}
    selected=-1;
}
void Controller::arrange(int c,int pos,int number){
    require(pos>=0 && pos<6 && number>=0 && number<=6,"出发格或棋子编号无效");
    auto& l=draft.layout[c];
    auto it=std::find(l.begin(),l.end(),number);
    if(number && it!=l.end()) std::swap(*it,l[pos]);else l[pos]=number;
    selected=-1;draft.how[c]="手动";
}
void Controller::setup(int mode){
    draft=Draft{};draft.mode=mode;draft.seed=randomSeed();draft.rng.seed(draft.seed);
    draft.level=pref("难度");draft.autoRoll=pref("自动掷骰");
    layout(0,0);layout(1,0);navigate(Setup);
}
void Controller::start(){
    int c=draft.placing;
    auto& l=draft.layout[c];
    for(int n=1;n<=6;++n) require(std::count(l.begin(),l.end(),n)==1,"请补齐或修正 "+to_string(n)+" 号棋子");
    if(draft.mode==1 && c==0){navigate(Pass);return;}
    Match m;m.setup(draft.layout[0],draft.layout[1],draft.first,draft.seed);
    m.autoRoll=draft.autoRoll;
    if(draft.mode==0){m.ai[c]=0;m.ai[1-c]=draft.level;}
    else if(draft.mode==1)m.ai={0,0};else m.ai={draft.level,draft.blue};
    m.layoutName="红"+draft.how[0]+" / 蓝"+draft.how[1];
    auto play=[this,m]{replace(m);};
    if(game.has_active_game() || !dirty.empty())confirm("替换当前对局？"+(dirty.empty()?"原局已自动保存":dirty+lastSaved),play);else play();
}
void Controller::setupView(Screen& v){
    auto& d=draft;int c=d.placing;
    if(page==Pass){v.title="请交给蓝方玩家";v.add("1","开始蓝方布阵",[this]{back();draft.placing=1;cursor=24;selected=-1;});return;}
    v.title="新局  /  "+modes[d.mode];
    State s{};clear_state(s);
    auto l=d.layout[c];auto sq=c?BLUE_START_SQ:RED_START_SQ;
    string order,remain;
    for(int i=0;i<6;++i){
        if(l[i]) s.board[sq[i]]=make_piece(c,l[i]-1);
        order+=xy(sq[i])+" ";
        if(!std::count(l.begin(),l.end(),i+1))remain+=to_string(i+1)+" ";
    }
    v.board=s;v.heading=side(c)+" · "+d.how[c]+"  "+sequence(l);
    v.notes={"顺序  "+order,"棋托  "+(remain.empty()?"全部就位":remain),"种子  "+to_string(d.seed)};
    v.hint="Tab 棋盘 / 设置   数字放子   Enter 交换   Del 收回   G 开局";
    if(d.mode!=1 || !c){
        v.add("1","模式  "+modes[d.mode],[this]{int next=(draft.mode+1)%3;back();setup(next);});
        v.add("2",(d.mode==2?"编辑阵营  ":"执色  ")+side(c),[this,c]{
            require(draft.mode!=1,"双人按红、蓝顺序布阵");
            if(!draft.mode){std::swap(draft.layout[0],draft.layout[1]);std::swap(draft.how[0],draft.how[1]);}
            draft.placing=1-c;cursor=24-cursor;selected=-1;
        });
        if(!d.mode)v.add("x","随机执色",[this,c]{if((draft.rng()&1)!=unsigned(c))command("2");});
        v.add("3","先手  "+side(d.first),[this]{draft.first^=1;});
        if(d.mode!=1)v.add("4",string(d.mode?"红方  ":"电脑  ")+levels[d.level],[this]{draft.level=draft.level%4+1;});
        if(d.mode==2)v.add("b","蓝方  "+levels[d.blue],[this]{draft.blue=draft.blue%4+1;});
        else v.add("5","自动掷骰  "+toggle(d.autoRoll),[this]{draft.autoRoll=!draft.autoRoll;});
        v.add("z","指定种子",[this]{ask("种子 0 至 2^64−1，重新生成自动阵型",[this](string s){
            draft.seed=seedNumber(s);draft.rng.seed(draft.seed);
            for(int i=0;i<2;++i) if(draft.how[i]!="手动")layout(i,draft.how[i]=="随机");
        });});
    }
    v.add("6","智能布阵",[this,c]{layout(c,0);});v.add("7","随机布阵",[this,c]{layout(c,1);});
    v.add("8","输入排列",[this,c]{ask("按出发格顺序输入 6 个编号，以空格分隔",[this,c](string s){
        std::istringstream in(s);Layout a;string extra;
        for(auto& n:a)require(bool(in>>n),"需要六个整数");
        require(!(in>>extra) && is_valid_layout(a.data()),"编号须为 1 至 6，不能重复");
        draft.layout[c]=a; draft.how[c]="手动";selected=-1;
    });});
    v.add("9","收回全部",[this,c]{layout(c,2);});
    v.add("f","自动补齐",[this,c]{auto& l=draft.layout[c];for(int i=1;i<=6;++i)if(!std::count(l.begin(),l.end(),i))*std::find(l.begin(),l.end(),0)=i;});
    v.add("s","保存阵型",[this,l]{require(is_valid_layout(l.data()),"请补齐阵型");ask("阵型名",[this,l](string name){name=clean_name(name);auto save=[this,l,name]{db.put("layouts",name,l);message="阵型已保存";};if(db.get("layouts",name).is_null())save();else confirm("覆盖阵型？",save);});});
    v.add("l","读取阵型",[this,c]{string names;for(auto& k:db.keys("layouts"))names+=k+"  ";require(!names.empty(),"没有保存的阵型");ask("输入阵型名 · "+names,[this,c](string name){auto a=db.get("layouts",name).get<Layout>();require(is_valid_layout(a.data()),"阵型无效");draft.layout[c]=a;draft.how[c]="手动";});});
    v.add("g",d.mode==1&&!c?"确认并交接":"开始对局",[this]{start();});
}
string diagnostics(const Info& i){
    auto& s=i.search;
    static const Lines reason={"外部记录","唯一走法","立即获胜","残局表","已证明","深度上限","软时限","硬时限","开局库"};
    return to_string(int64_t(i.ms))+" ms  "+reason.at(int(s.stop_reason))+(s.stop_reason==SearchStopReason::NONE?"":
        string(s.exact_proven?" 精确 ":" 评估 ")+percent(s.score)+" · "+(s.stop_reason==SearchStopReason::OPENING_BOOK?"库深":"深度")+to_string(s.completed_depth)+"  节点 "+to_string(s.nodes)+"  TT "+to_string(s.tt_hits)+"  TB "+to_string(s.tb_hits));
}
void Controller::matchView(Screen& v){
    auto& m=game;int n=int(m.history.size());
    v.board=m.state;v.die=m.current_dice;v.heading=m.summary();
    if(n){auto& r=m.history.back();v.from=r.move.from;v.to=r.move.to;v.notes.push_back(record(r));}
    if(page==End){
        v.title="终局  /  "+m.result();
        double total=0,aiTime=0;int count=0,captures[2]{},self[2]{};
        for(auto& r:m.history){double t=m.stats[r.ply-1].ms;total+=t;if(m.ai[r.side]){aiTime+=t;++count;}
            if(r.captured>=0) ++(piece_side(r.captured)==r.side?self:captures)[r.side];}
        for(int c=0;c<2;++c)v.notes.push_back(side(c)+"  存活 "+to_string(popcount6(m.state.mask[c]))+"  吃敌 "+to_string(captures[c])+"  自吃 "+to_string(self[c]));
        v.notes.push_back("用时 "+to_string(int64_t(total/1000))+" 秒 · AI 平均 "+(count?to_string(int64_t(aiTime/count))+" ms":"—"));
        v.add("1","原设置再来一局",[this]{Match next=game;next.start(game.frames.front(),game.initialDie,randomSeed());replace(next);});
        v.add("2","交换阵营",[this]{Match next=game;std::swap(next.ai[0],next.ai[1]);next.start(game.frames.front(),game.initialDie,randomSeed());replace(next);});
    }else if(page==Pause){
        v.title="暂停";v.add("1","继续",[this]{back();});
        if(!m.bot()) v.add("x","认输",[this]{confirm("确认认输？",[this]{game.resign();autoSave();root(End);});});
    }else{
        v.title="实战  /  第 "+to_string(n+1)+" 手";
        bool watch=m.ai[0]&&m.ai[1];
        v.hint="Space 掷骰   方向键选格   Enter 确认   : 坐标   L 走法   M 菜单";
        if(watch){
            v.hint="Space 暂停 / 继续   N 单步   + / - 速度   H 回看   M 菜单";
            v.add("r",paused?"播放":"暂停",[this]{paused=!paused;single=false;});
            v.add("n","执行一手",[this]{single=true;paused=false;});
            v.add("+","加速 ×"+to_string(speed),[this]{speed=std::min(8,speed*2);});
            v.add("-","减速",[this]{speed=std::max(1,speed/2);});
        }
        if(failed)v.add("retry","重试",[this]{failed=false;});
        if(!m.current_dice && !m.bot())v.add("r","掷骰",[this]{roll();});
        if(m.current_dice){
            auto moves=legal(m.state,m.current_dice);string names;
            for(auto a:moves)if(names.find(piece(a.piece))==string::npos)names+=piece(a.piece)+" ";
            v.notes.push_back("骰点 "+to_string(m.current_dice)+"  可动 "+names+(m.state.mask[m.state.stm]&(1<<(m.current_dice-1))?"· 同号":"· 缺号替代"));
            if(!m.bot())v.add("l","走法列表",[this,moves]{
                prompt={"按编号选走法，Enter 确认",{},{},0};
                int i=0;for(auto a:moves)prompt.buttons.push_back({to_string(++i),notation(a,game.state.board[a.to]),[this,a]{move(a,false);}});
            });
            if(pref("走法提示"))for(auto a:moves)v.notes.push_back(notation(a,m.state.board[a.to]));
            v.add("a","候选分析",[this]{analyze(game,int(game.history.size()),game.current_dice,false);});
        }
        if(m.bot())v.notes.push_back(failed?"搜索失败 · 请重试":paused?"已暂停":"电脑思考中…");
        if(panel==1){v.notes.clear();for(auto& r:m.history)v.notes.push_back(record(r));}
        if(panel==2)v.notes=odds(m.state);
        if(panel==3){v.notes.clear();for(auto& r:m.history)if(m.ai[r.side])v.notes.push_back(to_string(r.ply)+"  "+diagnostics(m.stats[r.ply-1]));}
        v.add("i","切换走法 / 棋谱 / 概率 / 搜索",[this]{panel=(panel+1)%4;});
        v.add("p","暂停与认输",[this]{autoSave();navigate(Pause);});
    }
    if(!dirty.empty())v.add("t","重试自动保存",[this]{autoSave();});
    if(!branches.empty())v.add("u","返回原对局",[this]{
        auto restore=[this]{
            auto previous=branches.back();
            replace(previous.first,previous.second);
            branches.pop_back();
        };
        if(dirty.empty())restore();else confirm("练习尚未保存，放弃并返回？",restore);
    });
    v.add("s","保存",[this]{saveAs();});v.add("h","棋谱与复盘",[this]{openReplay(game);});
    v.add("m","返回主菜单",[this]{autoSave();root(Home);});
}
void Controller::settingsView(Screen& v){
    v.title="设置  /  本机";
    int i=0;
    for(auto& p:prefs.items()){
        string key=p.key();int n=pref(key);
        v.add(to_string(++i),key+"   "+(key=="难度"?levels.at(n):key=="深度"?to_string(n):toggle(n)),[this,key,n]{
            if(key=="深度")ask("固定分析深度 1–12",[this,key](string s){setPref(key,integer(s,1,12));});
            else setPref(key,key=="难度"?n%4+1:!n);
        });
    }
    v.notes={opt.resources,opt.db.u8string(),opt.data.u8string()};
}
Screen Controller::view(){
    Screen v;v.hint="方向键选择   Enter 确认   Esc 返回   F1 帮助   F2 完整标题";
    switch(page){
    case Home:
        v.title="爱恩斯坦棋";
        v.heading=game.exists()?game.summary():entries.empty()?"准备开始新对局":"最近 · "+entries.front().summary;
        v.notes={"EINSTEIN WÜRFELT NICHT","5 × 5    /    红方右下  ·  蓝方左上",opt.resources};
        if(!entries.empty())v.notes.push_back("自动保存  "+entries.front().time);
        v.add("1","开始新局",[this]{setup(0);});
        v.add("2","继续游戏",[this]{if(game.has_active_game()){root(Play);ready();}else {require(!entries.empty(),"没有可继续的对局");loadEntry(entries.front());}});
        v.add("3","保存游戏",[this]{saveAs();});v.add("4","读取与管理存档",[this]{openLibrary();});
        v.add("5","AI 对战",[this]{navigate(Observe);});v.add("6","棋谱与复盘",[this]{if(game.exists())openReplay(game);else openLibrary();});
        v.add("7","操作说明",[this]{navigate(Help);});v.add("8","棋局研究",[this]{navigate(Study);});
        v.add("9","设置",[this]{navigate(Settings);});v.add("0","退出",[this]{requestExit();});break;
    case Help:
        v.title="操作说明";
        v.notes={"坐标 x 为列，y 为行，从左上角 (1,1) 开始。","红方每手向右、下或右下一格，蓝方向左、上或左上一格。",
            "每方在六个出发格各放 1 至 6 号棋子。布阵时 Tab 进入棋盘。","每手掷骰一次。缺号时可选两侧最近的存活编号。",
            "吃子包括自吃。进目标角或吃光对方立即获胜。","按空格掷骰，方向键移动，回车选子与落子。",
            "坐标示例  2 2 3 3     走法列表 L     分析 A","S 保存   M 菜单   H 复盘   P 暂停与认输   I 切换信息",
            "复盘用左右键、Home、End、G，空格播放，B 切换落子前后。","逐行模式输入菜单编号或命令，back 返回，help 帮助。",
            "自动存档在掷骰、落子和暂停时更新。记录详情可导出 JSON。",opt.db.u8string(),opt.resources};
        if(!stack.empty())v.notes.insert(v.notes.begin(),"当前页 · "+string(stack.back().page==Setup?"数字放子，Enter 交换，Delete 收回":stack.back().page==Replay?"选中历史手数后可练习或分析":"Tab 切换焦点，Esc 逐层返回"));
        v.add("0","返回",[this]{back();});break;
    case Settings:settingsView(v);break;
    case Setup:case Pass:setupView(v);break;
    case Pause:case Play:case End:matchView(v);break;
    case Import:case Detail:case Library:storageView(v);break;
    default:analysisView(v);
    }
    return v;
}
}
