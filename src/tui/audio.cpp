#include "tui/audio.h"
#include <miniaudio.h>
#include <cmath>

namespace ewn::local {
struct Audio::Device {
    ma_device handle{};
    std::atomic<int> event{0};
    std::atomic<bool> music{false};
    bool initialized=false;
    unsigned long long clock=0;
    int type=0,age=0;
    ~Device(){if(initialized)ma_device_uninit(&handle);}
    static void mix(ma_device* dev,void* output,const void*,ma_uint32 count){
        auto& d=*static_cast<Device*>(dev->pUserData);
        if(int e=d.event.exchange(0)){d.type=e;d.age=0;}
        auto samples=static_cast<float*>(output);
        bool play=d.music.load();
        // 原创分解和弦。所有声音均由设备回调实时合成。
        static constexpr double notes[]={196,293.66,392,493.88,220,329.63,415.30,554.37,246.94,293.66,440,587.33,174.61,261.63,349.23,440};
        constexpr double tau=6.283185307179586;
        for(unsigned i=0;i<count;++i){
            double sample=0;
            if(play){
                double t=double(d.clock%28800)/48000;
                double f=notes[(d.clock/28800)%16];
                sample=0.025*std::sin(tau*f*t)*std::sin(tau*t/1.2);++d.clock;
            }
            if(d.type){
                double length=d.type==4?0.48:d.type==1?0.18:0.09;
                double t=double(d.age++)/48000;
                double f=d.type==1?310:d.type==2?520:d.type==3?235:780;
                if(t>=length)d.type=0;
                else sample+=0.09*std::sin(tau*t*(f+(d.type==4?420:-380)*t))*std::exp(-5*t/length);
            }
            samples[i]=float(sample);
        }
    }
};
Audio::Audio()=default;
Audio::~Audio()=default;
std::string Audio::update(bool music,bool sound,int effect){
    if(unavailable)return {};
    if(!music && !sound){device.reset();return {};}
    if(!device){
        auto d=std::make_unique<Device>();
        auto cfg=ma_device_config_init(ma_device_type_playback);
        cfg.playback.channels=1;cfg.playback.format=ma_format_f32;cfg.sampleRate=48000;
        cfg.dataCallback=Device::mix;cfg.pUserData=d.get();
        d->initialized=ma_device_init(nullptr,&cfg,&d->handle)==MA_SUCCESS;
        if(!d->initialized || ma_device_start(&d->handle)!=MA_SUCCESS){unavailable=true;return "音频设备不可用，已静音";}
        device=std::move(d);
    }
    device->music=music;if(sound && effect)device->event=effect;
    return {};
}
}
