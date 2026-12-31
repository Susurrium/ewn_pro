#include "storage/store.h"
#include <iostream>
using namespace ewn::local;
using namespace ewn;
int main(int argc,char** argv) try {
    Store db(":memory:");
    if(argc>1) {
        auto in=db.preview(fs::u8path(argv[1]));
        for(size_t i=0;i<std::min<size_t>(in.errors.size(),8);++i) std::cerr<<in.errors[i]<<std::endl;
        require(in.errors.empty() && in.games.size()==340,"棋谱数量错误 "+to_string(in.games.size()));
        db.commit(in);
        int count=0,self=0;
        for(auto& e:db.list()) {
            auto m=db.read(e.id);
            for(auto& r:m.history) {
                ++count;
                if(r.captured>=0 && piece_side(r.captured)==r.side) ++self;
            }
        }
        require(count==5425 && self==1197,"吃子或手数错误");
        require(db.preview(fs::u8path(argv[1])).duplicates==340,"去重失败");
        std::cout<<"340 games, "<<count<<" moves, "<<self<<" friendly captures"<<std::endl;
        return 0;
    }
    Match m;
    m.setup(opening(0,1),opening(1,2),0,0);
    Entry e{0,0,"手动","中文 存档",{}, {}};
    while(m.has_active_game()) {
        e=db.save(m,e);
        auto copy=db.read(e.id);
        require(copy.roll_dice()==m.roll_dice(),"骰序不一致");
        e=db.save(m,e);
        m=db.read(e.id);
        require(m.current_dice==copy.current_dice,"待用骰点变化");
        m.play(legal(m.state,m.current_dice).front());
    }
    require(decode(encode(m)).winner==m.winner,"终局错误");
    auto j=encode(m);
    j["moves"][0][6]=99;
    try {decode(j);return 2;} catch(const std::runtime_error& ex){std::cout<<ex.what()<<std::endl;}
    Entry stale=e;
    db.change(e,"测试",false);
    try {db.save(m,stale);return 3;} catch(const std::runtime_error& ex){std::cout<<ex.what()<<std::endl;}
    require(db.read(e.id).winner<0,"旧版本覆盖错误");
    return 0;
} catch(const std::exception& e){std::cerr<<e.what()<<std::endl;return 1;}
