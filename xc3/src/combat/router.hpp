// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "subscription.hpp"
#include "nxrt/input.h"
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_gamepad.h>
#include <atomic>

namespace combat {
// UI-thread routing. Direct keyboard and controller polling reads captured
// independently. The owner must also gate those paths while it is true.
struct Controls {
    int toggle_key=SDL_SCANCODE_F2,visibility_key=SDL_SCANCODE_F3;
    int modifier=SDL_GAMEPAD_BUTTON_BACK,button=SDL_GAMEPAD_BUTTON_RIGHT_STICK;
    template<class KeyUsed,class ChordUsed>
    bool conflict(KeyUsed key_used,ChordUsed chord_used) const {
        return toggle_key==visibility_key || toggle_key==SDL_SCANCODE_UNKNOWN ||
            visibility_key==SDL_SCANCODE_UNKNOWN || key_used(toggle_key) ||
            key_used(visibility_key) || modifier==button || chord_used(modifier,button);
    }
};
struct Router {
    Subscription& plugin;
    Controls controls{};
    std::atomic<bool> captured{};
    // The event thread publishes the buttons consumed by Iris before
    // handing focus back. A separate HID poll may miss the open menu
    // entirely. Match physical SDL instance IDs before merging pads.
    std::array<std::atomic<std::uint64_t>,8> held{};
    void update_buttons(std::uint32_t pad,std::uint32_t bits,bool down){
        if(!pad || !bits) return;
        const auto key=std::uint64_t(pad)<<32;
        std::atomic<std::uint64_t>* free_slot=nullptr;
        for(auto& slot:held){
            auto current=slot.load(std::memory_order_relaxed);
            if(!current && !free_slot) free_slot=&slot;
            if((current>>32)!=pad) continue;
            auto mask=std::uint32_t(current);
            mask=down?mask|bits:mask&~bits;
            slot.store(mask?key|mask:0);
            return;
        }
        if(down && free_slot) free_slot->store(key|bits);
    }
    std::uint32_t mapped_buttons(std::uint32_t pad,std::uint32_t buttons) const {
        for(auto& slot:held){
            const auto value=slot.load();
            if((value>>32)==pad) return buttons&~std::uint32_t(value);
        }
        return buttons;
    }
    std::uint32_t modifier_pad{};
    bool modifier_down{};
    bool issue(Command cmd,float x=0,float y=0) {
        const bool consumed=plugin.input(cmd,x,y);
        captured.store(plugin.input(Command::query));
        return consumed;
    }
    bool handle(const nxrt::input::Event& e,bool other_menu=false) {
        using enum nxrt::input::EventType;
        // Release tracking also runs when F1 has taken over input.
        if(e.type==GamepadRemoved) update_buttons(e.u.gamepad.id,UINT32_MAX,false);
        if(e.type==GamepadButtonUp && e.u.gpbutton.button<32)
            update_buttons(e.u.gpbutton.id,1u<<e.u.gpbutton.button,false);
        if (other_menu || e.type==WindowFocusLost) {
            modifier_down=false;
            if (captured.load()) issue(Command::close);
            return false;
        }
        const bool open=captured.load();
        if (e.type==KeyDown || e.type==KeyUp) {
            int key=e.u.key.scancode;
            bool hot=key==controls.toggle_key || key==controls.visibility_key;
            if (e.type==KeyUp || (e.flags&nxrt::input::kFlagRepeat)) return hot || open;
            if (key==controls.toggle_key) return issue(Command::toggle);
            if (key==controls.visibility_key) return issue(Command::visibility);
            if (!open) return false;
            switch(key){
            case SDL_SCANCODE_ESCAPE: return issue(Command::back);
            case SDL_SCANCODE_RETURN: return issue(Command::select);
            case SDL_SCANCODE_TAB: return issue(Command::scope);
            case SDL_SCANCODE_M: return issue(Command::metric);
            case SDL_SCANCODE_UP: return issue(Command::up);
            case SDL_SCANCODE_DOWN: return issue(Command::down);
            case SDL_SCANCODE_LEFT: return issue(Command::previous);
            case SDL_SCANCODE_RIGHT: return issue(Command::next);
            default: return true;
            }
        }
        if (e.type==GamepadRemoved && modifier_pad==e.u.gamepad.id) modifier_down=false;
        if (e.type==GamepadButtonDown || e.type==GamepadButtonUp) {
            auto pad=e.u.gpbutton.id;
            int button=e.u.gpbutton.button;
            if (button==controls.modifier) {
                if (e.type==GamepadButtonDown) { modifier_pad=pad; modifier_down=true; }
                else if (pad==modifier_pad) modifier_down=false;
            }
            if (e.type==GamepadButtonUp) return open;
            const bool toggle=button==controls.button && modifier_down && pad==modifier_pad;
            if((open || toggle) && button<32){
                auto mask=1u<<button;
                if(toggle && unsigned(controls.modifier)<32) mask|=1u<<controls.modifier;
                update_buttons(pad,mask,true);
            }
            // A fresh gameplay down also clears a release lost while
            // the window was unfocused.
            if(!open && !toggle && button<32) update_buttons(pad,1u<<button,false);
            if(toggle) return issue(Command::toggle);
            if (!open) return false;
            switch(button){
            case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return issue(Command::previous);
            case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return issue(Command::next);
            case SDL_GAMEPAD_BUTTON_DPAD_UP: return issue(Command::up);
            case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return issue(Command::down);
            case SDL_GAMEPAD_BUTTON_SOUTH: return issue(Command::select);
            case SDL_GAMEPAD_BUTTON_EAST: return issue(Command::back);
            case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return issue(Command::scope);
            case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return issue(Command::metric);
            default: return true;
            }
        }
        if (!open) return false;
        if (e.type==MouseMotion) return issue(Command::motion,e.u.motion.x,e.u.motion.y);
        if (e.type==MouseButtonUp && e.u.button.button==1) return issue(Command::release,e.u.button.x,e.u.button.y);
        if (e.type==MouseButtonDown) {
            if (e.u.button.button==1) return issue(Command::click,e.u.button.x,e.u.button.y);
            if (e.u.button.button==3) return issue(Command::back);
        }
        if (e.type==MouseWheel && e.u.wheel.dy!=0) return issue(e.u.wheel.dy>0?Command::up:Command::down);
        return e.type==MouseButtonDown || e.type==MouseButtonUp || e.type==MouseMotion ||
               e.type==MouseWheel || e.type==GamepadAxis || e.type==Text;
    }
};
}
