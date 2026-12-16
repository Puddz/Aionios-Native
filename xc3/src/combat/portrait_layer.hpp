// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "canvas.hpp"
#include "portraits.hpp"
#include <atomic>
#include <thread>

namespace combat::xc3 {
// Archive access runs independently of both the combat queue and HUD.
// The renderer owns the uploaded texture until overlay shutdown.
class PortraitLayer {
    std::optional<Portraits> atlas;
    std::atomic<bool> ready{};
    std::uint64_t texture{};
    std::jthread loader;
    std::array<std::atomic<unsigned>,44> selected{};
    template<class Hud> struct Frame {
        const Hud& hud;
        const Portraits& atlas;
        std::uint64_t texture;
        const PortraitLayer& layer;
    };
    template<class Hud,bool Live>
    static bool paint(const void* p,std::uint32_t member,float x,float y,float w,float h,
                      std::uint32_t tint) noexcept {
        if(!p || !(w>0 && h>0) || !std::isfinite(x+w) || !std::isfinite(y+h)) return false;
        const auto& f=*static_cast<const Frame<Hud>*>(p);
        auto rect=f.atlas.uv(member);
        if constexpr(Live){
            if(rect){
                auto cell=f.layer.selected[member-1].load(std::memory_order_relaxed);
                if(auto variant=f.atlas.uv(member,cell)) rect=variant;
            }
        }
        if(!rect) return false;
        f.hud.image_rounded(f.texture,x,y,x+w,y+h,rect->u0,rect->v0,rect->u1,rect->v1,
                            (std::min)(w,h)*0.16f,tint);
        return true;
    }
public:
    PortraitLayer(){ reset(); }
    void reset() noexcept {
        for(auto& cell:selected) cell.store(Portraits::cell_count,std::memory_order_relaxed);
    }
    void select(unsigned member,unsigned cell) noexcept {
        if(member && member<=selected.size())
            selected[member-1].store(cell,std::memory_order_relaxed);
    }
    void start(const std::filesystem::path& root) noexcept {
        if(root.empty() || loader.joinable()) return;
        try {
            loader=std::jthread([this,root]{
                atlas=Portraits::load(root);
                ready.store(true,std::memory_order_release);
            });
        } catch (...) {} // Text fallback remains available.
    }
    void stop(){
        if(loader.joinable()) loader.join();
        ready.store(false);
        atlas.reset();
        texture=0;
        reset();
    }
    bool loaded() const { return ready.load(std::memory_order_acquire); }
    template<class Hud,class Plugin,class Upload>
    bool draw(const Hud& hud,Plugin& plugin,std::uint64_t now,Upload upload){
        auto base=canvas(hud,now);
        if(!plugin.supports_portraits() || !loaded() || !atlas) return plugin.draw(base);
        if(!texture){
            try { texture=upload(atlas->width,atlas->height,atlas->bc7.data(),atlas->bc7.size()); }
            catch (...) { texture=0; }
            std::vector<std::uint8_t>().swap(atlas->bc7);
            if(!texture){ atlas.reset(); return plugin.draw(base); }
        }
        Frame<Hud> frame{hud,*atlas,texture,*this};
        CanvasV3 view;
        view.base.base=base;
        view.base.portraits=&frame;
        view.base.portrait=paint<Hud,false>;
        view.live_portrait=paint<Hud,true>;
        return plugin.draw(view);
    }
};
}
