#include "tui/controller.h"
#include "core/tb_k4_reader.h"
#include "core/opening_book.h"
#include <iostream>
#include <climits>
#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#include <io.h>
#else
#include <unistd.h>
#endif

namespace ewn::local {
namespace {
#ifdef _WIN32
struct Console {
    UINT input=GetConsoleCP(),output=GetConsoleOutputCP();
    HANDLE in=GetStdHandle(STD_INPUT_HANDLE),out=GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD im=0,om=0;
    bool interactive=GetConsoleMode(in,&im) && GetConsoleMode(out,&om);
    Console(){if(input)SetConsoleCP(CP_UTF8);if(output)SetConsoleOutputCP(CP_UTF8);}
    ~Console(){if(input)SetConsoleCP(input);if(output)SetConsoleOutputCP(output);
        if(interactive){SetConsoleMode(in,im);SetConsoleMode(out,om);}}
};
fs::path dataHome(){
    PWSTR path=nullptr;require(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&path)),"找不到 LocalAppData");
    fs::path dir(path);CoTaskMemFree(path);return dir/"ewn_pro";
}
#else
struct Console { bool interactive=isatty(0)&&isatty(1); };
fs::path dataHome(){auto home=std::getenv("HOME");require(home,"缺少 HOME");return fs::path(home)/".local/share/ewn_pro";}
#endif
int mainApp(const Lines& args,fs::path bin){
    Console console;
    Options o;
    for(size_t i=1;i<args.size();++i){
        auto k=args[i];auto value=[&]{require(++i<args.size() && !args[i].empty(),"缺少参数 "+k);return args[i];};
        if(k=="--help" || k=="-h"){
            std::cout<<"爱恩斯坦棋 · ewn_cli [--plain] [--seed N] [--db PATH] [--data-dir PATH]"<<std::endl
                <<"[--load ID | --scenario ID | --import PATH] [--no-color] [--no-mouse] [--no-audio]"<<std::endl
                <<"坐标 x 列 y 行，1 至 5。Space 掷骰，方向键 + Enter 落子，或输入 2 2 3 3。"<<std::endl
                <<"roll 掷骰  moves 走法  s 保存  h 棋谱  m 菜单  help 帮助  back 返回"<<std::endl;return 0;
        }
        if(k=="--plain")o.plain=true;
        else if(k=="--seed")o.seed=seedNumber(value());
        else if(k=="--db")o.db=fs::absolute(fs::u8path(value()));
        else if(k=="--data-dir")o.data=fs::absolute(fs::u8path(value()));
        else if(k=="--import")o.importFile=fs::u8path(value());
        else if(k=="--load")o.load=integer(value(),1,INT_MAX);
        else if(k=="--scenario")o.scenario=integer(value(),1,INT_MAX);
        else if(k=="--no-color")o.noColor=true;
        else if(k=="--no-mouse")o.noMouse=true;
        else if(k=="--no-audio")o.noAudio=true;
        else throw std::runtime_error("未知参数 "+k);
    }
    require(int(o.load!=0)+int(o.scenario!=0)+int(!o.importFile.empty())<=1,"启动入口冲突");
    if(o.data.empty())o.data=bin/"data";else require(fs::is_directory(o.data),"数据目录不存在");
    o.plain|=!console.interactive;
#ifdef _WIN32
    if(!o.plain && (!SetConsoleMode(console.out,console.om|ENABLE_VIRTUAL_TERMINAL_PROCESSING) ||
                    !SetConsoleMode(console.in,console.im|ENABLE_VIRTUAL_TERMINAL_INPUT))){
        std::cerr<<"终端不支持 VT，请使用 --plain"<<std::endl;
        return 1;
    }
#endif
    try{
        if(o.db.empty()){auto dir=dataHome();fs::create_directories(dir);o.db=dir/"ewn.sqlite3";}
        init_core();require(nnue_init_from_embedded(),"内嵌网络初始化失败");
        o.signature=string("analysis-v1/")+__DATE__+__TIME__;
        auto resource=[&](string name,auto load)->string{
            auto p=o.data/name;
            if(!fs::is_regular_file(p)){o.signature+="/missing";return "缺失";}
            bool ok=load(p.u8string());
            o.signature+=ok?"/"+to_string(fs::last_write_time(p).time_since_epoch().count()):"/error";
            return ok?"已加载":"加载失败";
        };
        o.resources="残局库 "+resource("tb_k4.bin",tb_k4_load);
        o.resources+="   开局库 "+resource("opening_book.bin",opening_book_load);
        Controller app(o);
        if(o.plain)runPlain(app);else runTui(app);
        return app.dirty.empty()?0:1;
    }catch(const std::exception& e){std::cerr<<e.what()<<std::endl;return 1;}
}
}
}
#ifdef _WIN32
int wmain(int argc,wchar_t** argv) try {
    ewn::local::Lines args;
    for(int i=0;i<argc;++i)args.push_back(std::filesystem::path(argv[i]).u8string());
    std::wstring path(32768,0);path.resize(GetModuleFileNameW(nullptr,path.data(),DWORD(path.size())));
    return ewn::local::mainApp(args,std::filesystem::path(path).parent_path());
#else
int main(int argc,char** argv) try {
    return ewn::local::mainApp({argv,argv+argc},std::filesystem::canonical("/proc/self/exe").parent_path());
#endif
}catch(const std::exception& e){std::cerr<<e.what()<<std::endl;return 2;}
