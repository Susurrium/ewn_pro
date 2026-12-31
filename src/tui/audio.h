#pragma once
#include <atomic>
#include <memory>
#include <string>
namespace ewn::local {
class Audio {
    struct Device;
    std::unique_ptr<Device> device;
    bool unavailable=false;
public:
    Audio();
    ~Audio();
    std::string update(bool music,bool sound,int effect);
};
}
