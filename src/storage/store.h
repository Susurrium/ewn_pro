#pragma once
#include "app/match.h"
#include <filesystem>
#include <memory>
#include <nlohmann/json.hpp>
#include <sqlite3.h>

namespace ewn::local {
using Json=nlohmann::json;
namespace fs=std::filesystem;
struct Entry {
    int id=0, revision=0;
    string kind,name,time,summary;
};
struct Imports {
    std::vector<std::pair<string,Match>> games;
    std::vector<string> errors;
    int duplicates=0;
};
Json encode(const Match& m);
Match decode(const Json& j);
string clean_name(string name);
void export_file(const fs::path&,const std::vector<Match>&,bool csv,bool overwrite);
class Store {
    std::unique_ptr<sqlite3,decltype(&sqlite3_close)> db{nullptr,sqlite3_close};
    Entry write(const Match&,Entry);
public:
    explicit Store(const fs::path& file);
    std::vector<Entry> list(const string& kind="",const string& filter="");
    Match read(int id);
    Entry save(const Match&,Entry);
    void savePair(const Match&,const string&,int);
    void change(Entry,const string& name,bool erase);
    Imports preview(const fs::path& file);
    void commit(const Imports&);
    void put(const string& table,const string& key,const Json& value);
    Json get(const string& table,const string& key);
    std::vector<string> keys(const string& table);
};
}
