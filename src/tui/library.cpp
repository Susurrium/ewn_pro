#include "tui/controller.h"

namespace ewn::local {
void Controller::saveAs(){
    require(game.exists(),"当前没有可保存的对局");
    ask("输入存档名称",[this](string s){
        Entry dest{0,0,"手动",clean_name(s),{}, {}};
        for(auto& e:db.list("手动"))if(e.name==dest.name) dest=e;
        auto save=[this,dest]{auto result=db.save(game,dest);message="已保存 #"+to_string(result.id)+"  "+dest.name;};
        if(dest.id)confirm("覆盖存档「"+dest.name+"」？",save);else save();
    });
}
void Controller::openLibrary(string k){
    if(page!=Library){navigate(Library);filter.clear();}
    kind=k;entries=db.list(kind,filter);
    if(ascending)std::reverse(entries.begin(),entries.end());
    index=std::clamp(index,0,int(entries.size()));
}
void Controller::showEntry(Entry e){
    auto m=db.read(e.id);chosen=e;preview=std::move(m);navigate(Detail);
}
void Controller::loadEntry(Entry e){
    auto m=db.read(e.id);
    if(m.winner>=0 || e.kind=="导入"){openReplay(m);return;}
    auto load=[this,m,e]{replace(m,e.kind=="自动"?e:Entry{});};
    if(game.has_active_game() || !dirty.empty())confirm("切换对局？"+(dirty.empty()?"当前进度已自动保存":dirty+lastSaved),load);else load();
}
void Controller::importFile(fs::path path){
    imports=db.preview(path);navigate(Import);
}
void Controller::exportGames(bool csv){
    ask(csv?"CSV 路径":"JSON 路径",[this,csv](string name){
        auto dest=fs::u8path(name);bool overwrite=fs::exists(dest);
        auto write=[this,dest,csv,overwrite]{
            if(page==Batch || page==Observe)export_file(dest,games,csv,overwrite);
            else export_file(dest,{page==Detail?preview:review},csv,overwrite);
            message="已导出 "+dest.u8string();
        };
        if(overwrite)confirm("覆盖 "+name+"？",write);else write();
    });
}
void Controller::storageView(Screen& v){
    if(page==Import){
        v.title="导入预览";
        v.heading="有效 "+to_string(imports.games.size())+"   重复 "+to_string(imports.duplicates)+"   错误 "+to_string(imports.errors.size());
        v.add("n","取消",[this]{imports={};back();});
        v.notes=imports.errors;
        if(!imports.games.empty()){
            auto& first=imports.games.front().second;
            v.notes.insert(v.notes.begin(),first.origin+" · "+first.summary());
            if(first.origin.find("V1")==0)v.notes.push_back("旧存档续局使用新骰序。中途起点仅能回放其后的走法。");
            v.add("y","导入全部有效棋局",[this]{
                db.commit(imports);int count=int(imports.games.size());imports={};back();message="成功导入 "+to_string(count)+" 局";
            });
            v.add("s","按预览序号导入单局",[this]{ask("有效棋局序号",[this](string s){
                Imports one;one.games.push_back(imports.games.at(integer(s,1,int(imports.games.size()))-1));
                db.commit(one);imports={};back();message="导入成功";
            });});
            int n=0;for(auto& item:imports.games)v.notes.push_back(to_string(++n)+"  "+item.first);
        }
        return;
    }
    if(page==Detail){
        auto e=chosen;v.title="存档 #"+to_string(e.id);v.heading=e.name;v.board=preview.state;v.die=preview.current_dice;
        v.notes={e.summary,e.kind+" · "+e.time,preview.origin,preview.layoutName,preview.parent};
        if(!preview.matchId.empty()){
            v.notes.push_back("比赛 "+preview.matchId);
            v.notes.push_back("批次 "+to_string(preview.batch)+" · "+preview.opponent+" · "+preview.color);
        }
        if(preview.has_active_game())v.add("1","读取",[this,e]{loadEntry(e);});
        v.add("2","复盘",[this]{openReplay(preview);});
        v.add("3","重命名",[this,e]{ask("输入新名称",[this,e](string s){
            require(e.id!=slot.id,"正在使用的恢复记录无法改名");db.change(e,s,false);back();
        });});
        if(e.kind!="比赛")v.add("4","删除",[this,e]{require(e.id!=slot.id,"请保留当前恢复记录");confirm("删除「"+e.name+"」？",[this,e]{db.change(e,"",true);back();});});
        v.add("5","导出 JSON",[this]{exportGames(false);});return;
    }
    v.title="存档与棋谱  /  "+(kind.empty()?"全部":kind);
    v.heading=to_string(entries.size())+" 局  "+filter;
    v.hint="F 检索   T 类型   O 排序   I 导入   数字为存档 ID";
    for(auto& e:entries)v.add(to_string(e.id),e.name+"  "+e.summary+"  "+e.time,[this,e]{showEntry(e);});
    v.add("f","检索对手、执色、胜负、手数、日期、比赛编号",[this]{ask("关键词，留空清除",[this](string s){filter=s;index=0;openLibrary(kind);});});
    v.add("t","切换类型",[this]{static const Lines kinds={"","自动","手动","终局","导入","比赛"};auto it=std::find(kinds.begin(),kinds.end(),kind);index=0;openLibrary(kinds[(it-kinds.begin()+1)%kinds.size()]);});
    v.add("o","按时间反向排序",[this]{ascending=!ascending;openLibrary(kind);});
    v.add("i","导入 .ewn 或 .json",[this]{ask("输入本地路径",[this](string s){importFile(fs::u8path(s));});});
}
}
