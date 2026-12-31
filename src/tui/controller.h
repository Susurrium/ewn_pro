#pragma once
#include "analysis/jobs.h"
#include "storage/store.h"
#include <chrono>
#include <optional>
#include <sstream>

namespace ewn::local {
using Clock=std::chrono::steady_clock;
using Action=std::function<void()>;
using Lines=std::vector<string>;
struct Option {string key,label;Action run;};
struct Options {
    fs::path db,data,importFile;
    int load=0,scenario=0;
    bool plain=false,noColor=false,noMouse=false,noAudio=false;
    std::optional<uint64_t> seed;
    string resources,signature;
};
enum Page {Home,Setup,Pass,Play,End,Library,Detail,Replay,Study,Editor,Observe,Batch,Settings,Help,Review,Trend,Import,Pause};
struct Screen {
    string title,hint,heading;
    Lines notes;
    std::vector<Option> items;
    std::optional<State> board;
    int die=0,from=-1,to=-1;
    void add(string key,string text,Action fn){items.push_back({key,text,fn});}
};
struct Prompt {
    string title;
    std::function<void(string)> accept;
    std::vector<Option> buttons;
    int index=0;
    bool open()const{return !title.empty();}
};
struct Draft {
    int mode=0,first=0,level=4,blue=4,placing=0;
    bool autoRoll=false;
    uint64_t seed=0;
    std::mt19937_64 rng;
    Layout layout[2]{};
    string how[2];
};
struct ViewState {Page page;int index,cursor,selected;bool grid;};
struct Controller {
    Options opt;
    Store db;
    Worker worker;
    Json prefs;
    Page page=Home;
    std::vector<ViewState> stack;
    Match game,review,edit,preview,source;
    std::vector<std::pair<Match,Entry>> branches;
    string exercise;
    Entry slot,chosen;
    std::vector<Entry> entries;
    Imports imports;
    string filter,kind,message,dirty,lastSaved;
    bool ascending=false,quit=false,grid=false,small=false,blocked=false;
    int index=0,cursor=0,selected=-1,panel=0,effect=0;
    Prompt prompt;
    Draft draft;
    Board board{};
    int turn=0,die=0,paint=0;
    int ply=0,speed=1,analysisIndex=0;
    bool before=false,playing=false,paused=false,single=false,busy=false,failed=false;
    int64_t version=0;
    State pendingState{};
    int pendingDie=0;
    int64_t pendingVersion=0;
    uint64_t generation=0;
    int job=0;
    std::vector<Analysis> lines;
    std::vector<Match> games;
    int a=4,b=1,pairs=10,ms=50;
    uint64_t seriesSeed=0;
    string series,cacheKey;
    Clock::time_point due{},tickAt=Clock::now();
    explicit Controller(Options o);
    Screen view();
    void navigate(Page next,bool focus=false);
    void root(Page next);
    void back();
    void ask(string title,std::function<void(string)> fn);
    void confirm(string title,Action fn);
    void command(string cmd);
    void activate(int i);
    void submit(string s);
    void cell(int sq,int drag=-1);
    void autoSave();
    void saveAs();
    void replace(Match m,Entry e={});
    void practice(Match m);
    void setup(int mode);
    void layout(int c,int type);
    void arrange(int c,int pos,int number);
    void start();
    void roll();
    void move(Move m,bool interactive);
    void commitMove(Move m,Info info);
    void ready();
    void tick();
    void accountTime();
    void cancel();
    void requestExit();
    void openLibrary(string k="");
    void showEntry(Entry e);
    void loadEntry(Entry e);
    void importFile(fs::path path);
    void exportGames(bool csv);
    void openReplay(const Match& m);
    void editor(const Match& m);
    void analyze(const Match& m,int at,int d,bool all);
    void startBatch(bool resume);
    void storageView(Screen&);
    void analysisView(Screen&);
    void setupView(Screen&);
    void matchView(Screen&);
    void settingsView(Screen&);
    void setPref(string key,int value);
    int pref(string key)const{return prefs.at(key).get<int>();}
    uint64_t randomSeed() const;
    bool automatic()const;
};
int integer(const string&,int lo,int hi);
uint64_t seedNumber(const string&);
string percent(double v);
string trim(string);
Lines odds(const State&,int candidate=-1);
string diagnostics(const Info&);
void runTui(Controller&);
void runPlain(Controller&);
}
