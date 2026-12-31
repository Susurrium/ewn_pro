#pragma once
#include "app/match.h"
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <deque>
#include <memory>

namespace ewn::local {
struct Candidate { Move move; double value; bool immediate, exposed; };
struct Analysis {
    int ply=0,die=0,depth=0;
    double before=0,best=0,played=0;
    bool complete=false;
    std::vector<Candidate> choices;
};
Analysis evaluate(const State&,int die,int depth,SearchTables&,const Move* played=nullptr);
struct JobResult {
    uint64_t id=0;
    SearchResult search{};
    Analysis analysis{};
    std::shared_ptr<Match> game;
    string error;
    bool done=false;
};
class Worker {
    std::mutex mutex;
    std::condition_variable cv;
    std::function<void()> pending,notify;
    std::deque<JobResult> results;
    bool closing=false;
    std::shared_ptr<std::atomic_bool> cancel;
    std::thread thread;
    SearchTables live;
    void post(JobResult r);
public:
    using Token=std::shared_ptr<std::atomic_bool>;
    Worker();
    ~Worker();
    void wake(std::function<void()> f);
    void revoke();
    void interrupt();
    void submit(uint64_t id,std::function<void(Token)> fn);
    std::deque<JobResult> take();
    void ai(uint64_t id,State s,int die,int level);
    void analyze(uint64_t id,const Match& m,int index,int die,int depth,bool all);
    void pairs(uint64_t id,int a,int b,int count,int ms,uint64_t seed,int offset);
};
}
