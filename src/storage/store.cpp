#include "storage/store.h"
#include <set>

namespace ewn::local {
namespace {
void run(sqlite3* db,const string& sql) {
    if(sqlite3_exec(db,sql.c_str(),nullptr,nullptr,nullptr)!=SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(db));
}
struct Transaction {
    sqlite3* db;
    explicit Transaction(sqlite3* d):db(d) { run(db,"BEGIN IMMEDIATE"); }
    void commit(){run(db,"COMMIT");}
    ~Transaction(){
        if(!sqlite3_get_autocommit(db) && sqlite3_exec(db,"ROLLBACK",nullptr,nullptr,nullptr)!=SQLITE_OK)
            std::terminate();
    }
};
class Query {
    sqlite3* db;
    std::unique_ptr<sqlite3_stmt,decltype(&sqlite3_finalize)> stmt{nullptr,sqlite3_finalize};
public:
    Query(sqlite3* d,const string& sql,std::initializer_list<string> args={}):db(d) {
        sqlite3_stmt* raw=nullptr;
        if(sqlite3_prepare_v2(db,sql.c_str(),-1,&raw,nullptr)!=SQLITE_OK)
            throw std::runtime_error(sqlite3_errmsg(db));
        stmt.reset(raw);
        int n=0;
        for(auto& a:args) if(sqlite3_bind_text(raw,++n,a.data(),int(a.size()),SQLITE_TRANSIENT)!=SQLITE_OK)
            throw std::runtime_error(sqlite3_errmsg(db));
    }
    bool step(){
        int rc=sqlite3_step(stmt.get());
        if(rc!=SQLITE_ROW && rc!=SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(db));
        return rc==SQLITE_ROW;
    }
    string col(int i){
        auto p=sqlite3_column_text(stmt.get(),i);
        require(p!=nullptr,"缺少数据库字段");
        return string(reinterpret_cast<const char*>(p),sqlite3_column_bytes(stmt.get(),i));
    }
    int number(int i){return sqlite3_column_int(stmt.get(),i);}
};
const std::set<string> tables={"settings","layouts","scenarios","matches","match_games","move_analysis"};
}
string clean_name(string name) {
    for(unsigned char c:name) require(c>=32 && c!=127,"名称含有控制字符");
    auto a=name.find_first_not_of(' ');
    require(a!=string::npos && name.size()<=240,"名称为空或过长");
    return name.substr(a,name.find_last_not_of(' ')-a+1);
}
Store::Store(const fs::path& file) {
    sqlite3* raw=nullptr;
    int rc=sqlite3_open(file.u8string().c_str(),&raw);
    db.reset(raw);
    require(rc==SQLITE_OK,"无法打开数据库 "+file.u8string());
    sqlite3_busy_timeout(raw,500);
    run(raw,"PRAGMA foreign_keys=ON");
    Transaction tx(raw);
    Query v(raw,"PRAGMA user_version");
    require(v.step() && v.number(0)<=1,"数据库版本过新");
    if(v.number(0)==0) {
        Query count(raw,"SELECT count(*) FROM sqlite_master WHERE type='table'");
        require(count.step() && count.number(0)==0,"无法识别的数据库，保留原文件");
        run(raw,R"sql(
            CREATE TABLE games(id INTEGER PRIMARY KEY AUTOINCREMENT, rev INTEGER NOT NULL,
                kind TEXT NOT NULL,name TEXT NOT NULL,stamp TEXT NOT NULL,summary TEXT NOT NULL,
                meta TEXT NOT NULL,source_id TEXT UNIQUE, UNIQUE(kind,name)) STRICT;
            CREATE TABLE moves(game INTEGER REFERENCES games(id) ON DELETE CASCADE,
                ply INTEGER NOT NULL,body TEXT NOT NULL,PRIMARY KEY(game,ply)) STRICT;
        )sql");
        for(auto& name:tables) run(raw,"CREATE TABLE "+name+"(key TEXT PRIMARY KEY,value TEXT NOT NULL) STRICT");
        run(raw,"PRAGMA user_version=1");
    }
    tx.commit();
}
std::vector<Entry> Store::list(const string& kind,const string& filter) {
    Query q(db.get(),"SELECT id,rev,kind,name,datetime(stamp,'localtime'),summary FROM games "
        "WHERE (?1='' OR kind=?1) AND instr(name||' '||summary||' '||datetime(stamp,'localtime')||' '||coalesce(source_id,''),?2)>0 "
        "ORDER BY stamp DESC,id DESC",{kind,filter});
    std::vector<Entry> result;
    while(q.step()) result.push_back({q.number(0),q.number(1),q.col(2),q.col(3),q.col(4),q.col(5)});
    return result;
}
Match Store::read(int id) {
    Query q(db.get(),"SELECT meta FROM games WHERE id=?",{to_string(id)});
    require(q.step(),"找不到存档 #"+to_string(id));
    Json j=Json::parse(q.col(0));
    j["moves"]=Json::array();
    Query r(db.get(),"SELECT ply,body FROM moves WHERE game=? ORDER BY ply",{to_string(id)});
    while(r.step()) {
        require(r.number(0)==int(j.at("moves").size()+1),"历史断号");
        j["moves"].push_back(Json::parse(r.col(1)));
    }
    return decode(j);
}
Entry Store::write(const Match& game,Entry e) {
    auto raw=db.get();
    e.name=clean_name(e.name);
    auto data=encode(game);
    auto rows=std::move(data["moves"]);
    data.erase("moves");
    e.summary=game.summary()+" "+game.opponent+" "+game.color;
    if(e.id) {
        Query(raw,"UPDATE games SET rev=rev+1,kind=?,name=?,stamp=strftime('%Y-%m-%d %H:%M:%f','now'),summary=?,meta=? "
            "WHERE id=? AND rev=? AND kind NOT IN ('导入','比赛')",
            {e.kind,e.name,e.summary,data.dump(),to_string(e.id),to_string(e.revision)}).step();
        require(sqlite3_changes(raw)==1,"存档已变化或只读，请刷新列表");
        Query(raw,"DELETE FROM moves WHERE game=?",{to_string(e.id)}).step();
    } else {
        Query(raw,"INSERT INTO games(rev,kind,name,stamp,summary,meta,source_id) VALUES(1,?,?,strftime('%Y-%m-%d %H:%M:%f','now'),?,?,nullif(?,''))",
              {e.kind,e.name,e.summary,data.dump(),e.kind=="导入"?game.matchId:""}).step();
        e.id=int(sqlite3_last_insert_rowid(raw));
    }
    ++e.revision;
    int ply=0;
    for(auto& row:rows) Query(raw,"INSERT INTO moves VALUES(?,?,?)",{to_string(e.id),to_string(++ply),row.dump()}).step();
    return e;
}
Entry Store::save(const Match& game,Entry e) {
    Transaction tx(db.get());
    e=write(game,e);
    tx.commit();
    return e;
}
void Store::savePair(const Match& m,const string& series,int n) {
    Transaction tx(db.get());
    auto key=series+"-"+to_string(n);
    auto e=write(m,{0,0,"比赛",key,{}, {}});
    put("match_games",key,{series,n,e.id,m.winner});
    tx.commit();
}
void Store::change(Entry e,const string& name,bool erase) {
    Query(db.get(),erase?"DELETE FROM games WHERE id=?1 AND rev=?2":
        "UPDATE games SET name=?3,rev=rev+1 WHERE id=?1 AND rev=?2",
        erase?std::initializer_list<string>{to_string(e.id),to_string(e.revision)}:
              std::initializer_list<string>{to_string(e.id),to_string(e.revision),clean_name(name)}).step();
    require(sqlite3_changes(db.get())==1,"记录已变化，请刷新");
}
void Store::commit(const Imports& data) {
    Transaction tx(db.get());
    for(auto& [name,g]:data.games) write(g,{0,0,g.matchId.empty()?"手动":"导入",name,{},{}});
    tx.commit();
}
void Store::put(const string& t,const string& key,const Json& v) {
    require(tables.count(t),"表名错误");
    Query(db.get(),"INSERT INTO "+t+" VALUES(?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value",{key,v.dump()}).step();
}
Json Store::get(const string& t,const string& key) {
    require(tables.count(t),"表名错误");
    Query q(db.get(),"SELECT value FROM "+t+" WHERE key=?",{key});
    return q.step()?Json::parse(q.col(0)):Json(nullptr);
}
std::vector<string> Store::keys(const string& t) {
    require(tables.count(t),"表名错误");
    Query q(db.get(),"SELECT key FROM "+t+" ORDER BY key");
    std::vector<string> out;
    while(q.step()) out.push_back(q.col(0));
    return out;
}
}
