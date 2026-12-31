#include "tui/controller.h"
#include <iostream>
#ifdef _WIN32
#include <conio.h>
#include <io.h>
#endif
namespace ewn::local {
void runPlain(Controller& c){
    using std::cout;using std::endl;
    cout<<"存档 "<<c.opt.db.u8string()<<endl<<"数据 "<<c.opt.data.u8string()<<endl;
    int shownPly=-1;
    size_t shownGames=0;
    while(!c.quit){
        try{
            c.tick();
            bool waiting=c.automatic();
#ifdef _WIN32
            if(waiting && _isatty(0) && _kbhit()){
                cout<<"暂停推进，请输入操作或回车继续 > "<<std::flush;
                string action;
                if(!std::getline(std::cin,action)){c.cancel();c.autoSave();return;}
                if(!action.empty())c.command(action);
                continue;
            }
#endif
            if(waiting && c.page==Batch && shownGames!=c.games.size()){
                shownGames=c.games.size();cout<<"完成 "<<shownGames<<" / "<<c.pairs*2<<endl;
            }
            if(waiting && (c.busy || (c.page==Replay && c.ply==shownPly) || (c.page==Play && Clock::now()<c.due))){
                std::this_thread::sleep_for(std::chrono::milliseconds(10));continue;
            }
            shownPly=c.page==Replay?c.ply:-1;
            auto v=c.view();
            cout<<endl<<v.title<<"   "<<v.heading<<endl;
            if(v.board){
                cout<<"y/x   1   2   3   4   5"<<endl;
                for(int y=0;y<5;++y){cout<<' '<<y+1<<"  ";for(int x=0;x<5;++x){
                    int p=v.board->board[make_sq(y,x)];cout<<"  "<<(p<0?" .":piece(p));}cout<<endl;}
            }
            for(auto& note:v.notes)cout<<note<<endl;
            if(!c.message.empty())cout<<c.message<<endl;
            if(!c.dirty.empty())cout<<c.dirty<<endl;
            if(waiting)continue;
            if(c.prompt.open())cout<<c.prompt.title<<endl;
            for(auto& item:c.prompt.open()?c.prompt.buttons:v.items)cout<<item.key<<". "<<item.label<<endl;
            if(!c.prompt.open())cout<<"help 帮助  back 返回"<<(c.page==Play?"  输入 x1 y1 x2 y2":"")<<endl;
            cout<<"> "<<std::flush;
            string line;if(!std::getline(std::cin,line)){
                c.cancel();if(c.game.has_active_game())c.autoSave();
                if(!c.dirty.empty())std::cerr<<c.dirty<<endl;
                return;
            }
            c.tick();c.command(line);
        }catch(const std::exception& e){c.message=string("错误 · ")+e.what();}
    }
}
}
