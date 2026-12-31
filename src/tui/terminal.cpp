#include "tui/controller.h"
#include "tui/audio.h"
#include <ftxui/component/app.hpp>
#include <ftxui/component/component.hpp>
#include <ftxui/component/component_options.hpp>
#include <ftxui/dom/elements.hpp>
#include <ftxui/screen/string.hpp>
#include <utility>

namespace ewn::local {
namespace {
using namespace ftxui;
const Color mint=Color::RGB(107,224,197),gold=Color::RGB(255,200,109),fog=Color::RGB(165,186,205);
const Color coral=Color::RGB(255,131,112),blue=Color::RGB(125,194,255),ink=Color::RGB(15,24,38);
string fit(string s,int width){
    for(auto& c:s) if(static_cast<unsigned char>(c)<32 || c==127)c=' ';
    if(string_width(s)<=width)return s;
    string result;int n=0;
    for(auto& glyph:Utf8ToGlyphs(s)){
        n+=string_width(glyph);if(n>width-2)break;result+=glyph;
    }
    return result+"..";
}
struct TerminalView {
    Controller& c;
    Audio audio;
    Component input;
    string edit;
    bool typing=false,colors=true;
    int w=80,h=24,scroll=0,drag=-1,first=0;
    Page previous=Home;
    Box squares[31],menuBox;
    std::vector<Box> rows,buttons;
    explicit TerminalView(Controller& controller):c(controller){
        InputOption opts;opts.multiline=false;input=Input(&edit,opts);
    }
    Element tint(Element e,Color fg){return colors?e|color(fg):e;}
    Element accent(string s,Color fg){return tint(text(s)|bold,fg);}
    Element line(string s,int cols){return text(fit(s,cols));}
    Element card(Element e){return c.pref("基础边框")?e|borderEmpty:e|borderRounded;}
    Element boardView(const Screen& v,int width){
        auto& s=*v.board;
        bool large=h>=28 && w>=96;
        int bw=(width-4)/5;
        Elements grid,labels{text("    ")};
        for(int x=1;x<=5;++x)labels.push_back(tint(text(std::to_string(x)),fog)|hcenter|size(WIDTH,EQUAL,bw));
        grid.push_back(hbox(labels));
        auto moves=legal(s,v.die);
        for(int y=0;y<5;++y){
            Elements cells{tint(text(" "+std::to_string(y+1)+"  "),fog)|vcenter};
            for(int x=0;x<5;++x){
                int sq=make_sq(y,x),p=s.board[sq];
                bool source=false,target=false;
                for(auto m:moves){source|=m.from==sq;target|=m.from==c.selected && m.to==sq;}
                string tag=c.selected==sq?"◆":source?"*":sq==v.from?"<":sq==v.to?">":sq==0||sq==24?"+":" ";
                if(target && c.pref("走法提示"))tag=p<0?"•":piece_side(p)==s.stm?"!":"×";
                bool focusCell=c.grid && sq==c.cursor;
                auto e=hbox({accent(tag,gold),accent(p<0?" .":piece(p),p<0?fog:p<6?coral:blue),text(" ")})|center|size(WIDTH,EQUAL,bw)|size(HEIGHT,EQUAL,large?3:2);
                if(colors)e=e|bgcolor(c.selected==sq?Color::RGB(95,73,35):(x+y)%2?Color::RGB(32,48,67):Color::RGB(42,61,83));
                if(focusCell)e=e|inverted;
                cells.push_back(e|reflect(squares[sq]));
            }
            grid.push_back(hbox(cells));
        }
        if(c.page==Setup){
            Elements tray{text("托  ")};
            auto& l=c.draft.layout[c.draft.placing];
            for(int i=0;i<6;++i)tray.push_back(accent(std::count(l.begin(),l.end(),i+1)?" ·  ":" "+std::to_string(i+1)+"  ",mint)|reflect(squares[25+i]));
            grid.push_back(hbox(tray));
        }else grid.push_back(tint(line("*可动 ◆选中 •落点 ×吃子 !自吃",width),fog));
        return vbox(grid)|size(WIDTH,EQUAL,width)|vcenter;
    }
    Element menu(const Screen& v,int cols,int height){
        Elements list;
        int n=int(v.items.size());c.index=std::clamp(c.index,0,std::max(0,n-1));
        first=std::clamp(c.index-height/2,0,std::max(0,n-height));
        rows.assign(std::min(height,n),{});
        for(int i=first;i<std::min(n,first+height);++i){
            auto& item=v.items[i];bool chosen=i==c.index && !c.grid;
            auto e=hbox({accent(" "+fit(item.key,5),mint)|size(WIDTH,EQUAL,6),line(item.label,cols-7),filler()});
            if(chosen)e=colors?e|bgcolor(mint)|color(ink)|bold:e|inverted;
            list.push_back(e|reflect(rows[i-first]));
        }
        if(n>height)list.push_back(tint(text("  "+std::to_string(c.index+1)+" / "+std::to_string(n)+"   ↑ ↓"),fog));
        return vbox(list)|reflect(menuBox);
    }
    Element notes(const Lines& lines,int cols,int count){
        Elements list;
        scroll=std::clamp(scroll,0,std::max(0,int(lines.size())-count));
        for(int i=scroll;i<std::min(int(lines.size()),scroll+count);++i)list.push_back(tint(line(lines[i],cols),i==scroll?gold:fog));
        if(int(lines.size())>count)list.push_back(tint(text("PgUp / PgDn  "+std::to_string(scroll+1)+" / "+std::to_string(lines.size())),mint));
        return vbox(list);
    }
    Element dialog(){
        Elements el;
        string part;
        for(auto& glyph:Utf8ToGlyphs(c.prompt.title)){
            if(string_width(part)+string_width(glyph)>std::min(70,w-12)){
                el.push_back(accent(part,gold));part.clear();
            }
            part+=glyph;
            if(int(el.size())>=h-10)break;
        }
        el.push_back(accent(part,gold));el.push_back(text(""));
        auto& options=c.prompt.buttons;
        buttons.resize(options.size());
        for(int i=0;i<int(options.size());++i){
            auto e=line("  "+options[i].key+"   "+options[i].label,w-14);
            if(c.prompt.index==i)e=e|inverted;
            el.push_back(e|reflect(buttons[i]));
        }
        if(c.prompt.accept)el.push_back(input->Render());
        el.push_back(text(""));el.push_back(tint(text("Enter 确认   Esc 取消"),fog));
        auto e=vbox(el)|size(WIDTH,EQUAL,std::min(72,w-10));
        if(colors)e=e|bgcolor(ink);
        return card(e)|clear_under|center;
    }
    Element render(){
        auto sz=Terminal::Size();
        if(w!=sz.dimx || h!=sz.dimy)drag=-2;
        w=sz.dimx;h=sz.dimy;
        colors=c.pref("彩色") && !c.opt.noColor;
        if(w<80 || h<24){
            c.small=true;c.blocked=true;
            return vbox({text("至少需要 80 × 24"),text("S 自动保存   Q 退出"),text(fit(c.message,w))})|center;
        }
        c.small=false;
        if(c.blocked)return text("窗口已恢复 · 按 Enter 继续")|center;
        if(previous!=c.page){scroll=0;drag=-2;previous=c.page;}
        auto v=c.view();int width=w-4,height=h-8;
        auto title=hbox({accent("  E / 5  ",mint),text("   "),text(fit(v.title,w-34))|bold,filler(),tint(text("F1 帮助   Esc 返回  "),fog)});
        Element body;
        if(v.board){
            bool wide=w>=120 && h>=34 && c.page!=Setup && c.page!=Editor;
            int bw=wide?44:w>=96?39:34;
            int sideWidth=width-bw-(wide?28:0)-2;
            int noteRows=std::min(int(v.notes.size()),std::max(3,height/2-2));
            Elements cols;
            if(wide){
                Elements stats{accent("骰点覆盖",mint),text("")};
                for(auto& s:odds(*v.board,v.to>=0?v.board->board[v.to]:-1))stats.push_back(line(s,26));
                cols.push_back(vbox(stats)|size(WIDTH,EQUAL,28)|vcenter);
            }
            cols.push_back(boardView(v,bw));cols.push_back(text("  "));
            cols.push_back(vbox({notes(v.notes,sideWidth,noteRows),text(""),menu(v,sideWidth,std::max(2,height-noteRows-4))})|flex|vcenter);
            body=hbox(cols);
        }else if(c.page==Home){
            body=hbox({vbox({accent("  爱 恩 斯 坦 棋",gold),text(""),notes(v.notes,width/2-3,6)})|size(WIDTH,EQUAL,width/2)|vcenter,
                       menu(v,width/2-4,12)|flex|vcenter});
        }else{
            int n=std::min(int(v.notes.size()),std::max(4,height-6));
            Elements parts;
            if(c.page==Trend && !c.lines.empty() && w>=96){
                auto curve=graph([this](int cols,int rows){std::vector<int> out;
                    for(int i=0;i<cols;++i){auto& r=c.lines.at(i*c.lines.size()/cols);double val=c.source.frames[r.ply].stm?1-r.played:r.played;out.push_back(int(rows*val));}return out;
                })|size(HEIGHT,EQUAL,4);
                parts.push_back(tint(curve,mint));height-=4;
            }
            parts.push_back(notes(v.notes,width,n));parts.push_back(text(""));parts.push_back(menu(v,width,height-n-3));body=vbox(parts);
        }
        string status=c.message;
        if(c.page==Play && Clock::now()<c.due && c.pref("动画")){
            auto left=std::chrono::duration_cast<std::chrono::milliseconds>(c.due-Clock::now()).count();
            status=(c.game.current_dice?"掷骰":"走子")+string(1+left/55%4,'.')+"   "+status;
        }
        if(!c.dirty.empty())status=c.dirty+" "+status;
        auto footer=typing?hbox({accent("  > ",mint),input->Render()|flex}):tint(line("  "+v.hint,w),fog);
        auto screen=vbox({title,accent(fit("  "+v.heading,w),gold),card(body|flex)|flex,tint(line("  "+status,w),mint),footer});
        if(colors)screen=screen|bgcolor(ink)|color(Color::RGB(235,242,246));
        if(c.prompt.open())return dbox({screen,dialog()});
        return screen;
    }
    void mouse(Mouse m){
        if(!c.pref("鼠标") || c.opt.noMouse)return;
        if(c.prompt.open()){
            if(m.button==Mouse::Left && m.motion==Mouse::Released)for(int i=0;i<int(buttons.size());++i)if(buttons[i].Contain(m.x,m.y)){c.prompt.index=i;c.submit("");break;}
            return;
        }
        if(typing)return;
        if(m.button==Mouse::WheelUp || m.button==Mouse::WheelDown){
            int delta=m.button==Mouse::WheelUp?-1:1;
            if(c.page==Replay)c.command(delta>0?"next":"prev");else if(menuBox.Contain(m.x,m.y)){c.index+=delta;c.grid=false;}else scroll+=delta;
            return;
        }
        if(m.button!=Mouse::Left)return;
        int target=-1;
        if(c.page==Setup || c.page==Editor || c.page==Play)for(int i=0;i<(c.page==Setup?31:25);++i)if(squares[i].Contain(m.x,m.y))target=i;
        if(m.motion==Mouse::Pressed){drag=target;return;}
        if(m.motion!=Mouse::Released)return;
        int start=std::exchange(drag,-1);
        if(start==-2)return;
        if(start>=0){
            if(target<0)return;
            if(target>=25 && c.page==Setup){
                int side=c.draft.placing;auto p=side?BLUE_START_SQ:RED_START_SQ;
                if(start<25)c.arrange(side,int(std::find(p,p+6,start)-p),0);
                else c.selected=target;
                return;
            }
            c.grid=true;c.cursor=target;
            if(c.selected>=25 && c.page==Setup)c.cell(target,c.selected);else c.cell(target,start==target?-1:start);
            return;
        }
        for(int i=0;i<int(rows.size());++i)if(rows[i].Contain(m.x,m.y)){c.grid=false;c.index=first+i;c.activate(c.index);break;}
    }
    void key(Event e){
        if(e==Event::CtrlC){typing=false;edit.clear();c.prompt={};c.requestExit();return;}
        if(c.small){
            if(e==Event::s){c.autoSave();c.message=!c.game.exists()?"没有可保存的对局":c.dirty.empty()?"已保存":c.dirty;}
            if(e==Event::q){c.autoSave();if(c.dirty.empty())c.quit=true;else c.message=c.dirty;}
            return;
        }
        if(c.blocked){if(e==Event::Return)c.blocked=false;return;}
        if(e.is_mouse()){mouse(e.mouse());return;}
        if(c.prompt.accept || typing){
            if(e==Event::Escape){edit.clear();typing=false;c.prompt={};}
            else if(e==Event::Return){auto s=std::exchange(edit,{});typing=false;c.command(s);}
            else input->OnEvent(e);
            return;
        }
        if(e==Event::Escape){if(c.prompt.open())c.prompt={};else if(c.selected>=0 && c.grid)c.selected=-1;else c.back();return;}
        if(c.prompt.open()){
            auto& p=c.prompt;
            if(e==Event::ArrowUp || e==Event::TabReverse)p.index=std::max(0,p.index-1);
            if(e==Event::ArrowDown || e==Event::Tab)p.index=std::min(int(p.buttons.size())-1,p.index+1);
            if(e==Event::Return)c.submit("");
            else if(e.is_character())for(int i=0;i<int(p.buttons.size());++i)if(p.buttons[i].key==e.character()){
                if(p.buttons[0].key=="1")p.index=i;else c.submit(e.character());break;
            }
            return;
        }
        if(e==Event::F1){c.command("help");return;}
        if(e==Event::F2){
            auto v=c.view();
            c.prompt={v.heading.empty()?v.title:v.heading,{},{{"n","关闭",[] {}}},0};
            return;
        }
        if(e==Event::PageUp || e==Event::PageDown){scroll+=e==Event::PageUp?-4:4;return;}
        if(e==Event::Tab || e==Event::TabReverse){if(c.page==Setup || c.page==Play || c.page==Editor)c.grid=!c.grid;return;}
        if(c.page==Replay){
            if(e==Event::ArrowLeft){c.command("prev");return;}if(e==Event::ArrowRight){c.command("next");return;}
            if(e==Event::Home){c.ply=0;return;}if(e==Event::End){c.ply=int(c.review.history.size());return;}
        }
        if(c.grid){
            int x=c.cursor%5,y=c.cursor/5;
            if(e==Event::ArrowUp)--y;
            if(e==Event::ArrowDown)++y;
            if(e==Event::ArrowLeft)--x;
            if(e==Event::ArrowRight)++x;
            if(in_bounds(y,x))c.cursor=make_sq(y,x);
            if(e==Event::Return){c.cell(c.cursor);return;}
            if(c.page==Setup && (e==Event::Delete || (e.is_character() && e.character().size()==1 && e.character()[0]>='1' && e.character()[0]<='6'))){
                int side=c.draft.placing;auto p=side?BLUE_START_SQ:RED_START_SQ;
                c.arrange(side,int(std::find(p,p+6,c.cursor)-p),e==Event::Delete?0:e.character()[0]-'0');return;
            }
            if(c.page==Editor && e==Event::Delete){c.board[c.cursor]=-1;return;}
        }else{
            if(e==Event::ArrowDown)c.index=std::min(int(c.view().items.size())-1,c.index+1);
            if(e==Event::ArrowUp)c.index=std::max(0,c.index-1);
            if(e==Event::Return){c.activate(c.index);return;}
        }
        if(!e.is_character())return;
        auto s=e.character();
        if(s==":" || (c.page==Play && !c.game.bot() && (s=="(" || (s.size()==1 && std::isdigit((unsigned char)s[0]))))){
            typing=true;edit.clear();if(s!=":")input->OnEvent(e);return;
        }
        c.command(s==" "?"r":s);
    }
};
}
void runTui(Controller& c){
    auto app=ftxui::App::Fullscreen();app.TrackMouse(!c.opt.noMouse && c.pref("鼠标"));app.ForceHandleCtrlC(false);
    TerminalView view(c);
    auto base=ftxui::Renderer(view.input,[&]{return view.render();});
    std::atomic_bool animate{true};
    auto component=ftxui::CatchEvent(base,[&](ftxui::Event e){
        try{
            c.accountTime();
            if(e!=ftxui::Event::Custom)view.key(e);
            if(!view.typing)c.tick();
            auto error=view.audio.update(!c.opt.noAudio && c.pref("音乐"),!c.opt.noAudio && c.pref("音效"),std::exchange(c.effect,0));
            if(!error.empty())c.message=error;
        }catch(const std::exception& err){c.message=string("提示 · ")+err.what();}
        animate=!view.typing && !c.blocked && !c.prompt.open() &&
            ((c.page==Play && (Clock::now()<c.due || (c.automatic() && !c.busy))) || (c.page==Replay && c.playing));
        if(c.quit)app.Exit();
        return true;
    });
    auto wake=[&]{app.PostEvent(ftxui::Event::Custom);};
    c.worker.wake(wake);
    std::atomic_bool stop{false};
    std::thread clock([&]{
        auto last=ftxui::Terminal::Size();
        while(!stop){
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            auto sz=ftxui::Terminal::Size();
            if(!stop && (animate || sz.dimx!=last.dimx || sz.dimy!=last.dimy))wake();
            last=sz;
        }
    });
    auto close=[&]{stop=true;clock.join();c.worker.wake({});c.cancel();};
    try{app.Loop(component);}catch(...){close();throw;}
    close();
}
}
