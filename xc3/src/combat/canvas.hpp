// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace combat {
// Borrowed for one render callback. Colours are RRGGBBAA, coordinates are pixels.
struct CanvasV1 {
    std::uint32_t version=1,size=sizeof(CanvasV1),width{},height{};
    std::uint64_t time_us{};
    const void* context{};
    void (*quad)(const void*,float,float,float,float,float,float,float,float,std::uint32_t){};
    void (*text)(const void*,float,float,float,std::uint32_t,const char*){};
    float (*measure)(const void*,float,const char*){};
};
using DrawV1 = int (*)(void*,const CanvasV1*) noexcept;

// Optional extension. The host lends game portraits to the current draw
// only. No texture handles, game bytes or paths cross the plug-in boundary.
struct CanvasV2 {
    std::uint32_t version=2,size=sizeof(CanvasV2);
    CanvasV1 base{};
    const void* portraits{};
    bool (*portrait)(const void*,std::uint32_t,float,float,float,float,std::uint32_t) noexcept{};
};
using DrawV2 = int (*)(void*,const CanvasV2*) noexcept;

// Both callbacks borrow base.portraits for this draw. Live portraits
// reflect the current party and must never be used for earlier fights.
struct CanvasV3 {
    std::uint32_t version=3,size=sizeof(CanvasV3);
    CanvasV2 base{};
    decltype(CanvasV2::portrait) live_portrait{};
};
using DrawV3 = int (*)(void*,const CanvasV3*) noexcept;

template<class Hud>
CanvasV1 canvas(const Hud& hud,std::uint64_t time) {
    CanvasV1 c;
    c.width=hud.width; c.height=hud.height; c.time_us=time; c.context=&hud;
    c.quad=[](const void* p,float a,float b,float d,float e,float f,float g,float h,float i,std::uint32_t rgba){
        static_cast<const Hud*>(p)->quad_filled(a,b,d,e,f,g,h,i,rgba);
    };
    c.text=[](const void* p,float x,float y,float size,std::uint32_t rgba,const char* s){
        static_cast<const Hud*>(p)->text(x,y,size,rgba,s);
    };
    c.measure=[](const void* p,float size,const char* s){
        float w{},h{};
        static_cast<const Hud*>(p)->measure_text(size,s,&w,&h);
        return w;
    };
    return c;
}
}
