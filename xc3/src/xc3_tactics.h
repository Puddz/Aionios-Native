// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace xc3::tactics {
constexpr uint8_t kFocus = 1, kFollow = 2, kCycle = 4, kFusion = 8;
constexpr uint8_t kToggles = kFocus | kFollow | kFusion;

struct Orders {
    uint8_t flags = 0, combo = 0;
    int encode() const { return flags | (combo << 4); }
    static Orders decode(int64_t value) {
        if (value < 0 || value > 0x2b || (value & kCycle)) return {};
        return {static_cast<uint8_t>(value & kToggles), static_cast<uint8_t>(value >> 4)};
    }

    // Keep only the choices the player touched. Bit 2 cycles a separate selector.
    void accept(uint8_t pressed, uint8_t result, uint8_t choice, bool fr) {
        const auto mask = pressed & kToggles;
        flags = (flags & ~mask) | (result & mask);
        if (!fr && (pressed & kCycle) && choice <= 2) combo = choice;
    }
    void apply(uint8_t& active, uint8_t& choice, bool fr, bool fusion_locked) const {
        active |= flags & (fusion_locked ? kFocus | kFollow : kToggles);
        if (!fr && !choice) choice = combo;
    }
};

// A Hero can visit one pair at a time. Only follow that pair through
// transformation, a change of pilot and the eventual return to the field.
struct FieldReturn {
    uint32_t pilot = 0, hero = 0;
};

struct Visit {
    enum Phase { Request, Starting, Switching, Controlling, Returning, AfterBattle };
    enum Action { Cancel, Wait, TakeForm, RestoreHero, ReturnField };
    uint32_t hero = 0;
    int pair = 0;
    Phase phase = Request;
    unsigned waiting = 0;
    uint64_t battle = 0;
    uint8_t first = 0, second = 0;
    uint32_t field_pilot = 0;

    static unsigned pilot(unsigned native, bool a, bool b) {
        return native ? native : a ? 1u : b ? 2u : 0u;
    }

    Action next(bool fighting, bool active, bool changing, bool on_form, bool on_hero, uint8_t slot, bool locked) {
        field_pilot = 0;
        if (phase == Request) return Cancel;   // the game skipped the input this tick
        if (phase == Starting || phase == Switching) {
            if (!on_form) {
                // Lanz and Sena can take 84 updates just to finish transforming.
                if (!fighting || !on_hero || (!active && !changing) || ++waiting > 180) return Cancel;
                return phase == Starting && !changing && !locked ? TakeForm : Wait;
            }
            phase = Controlling;
            waiting = 0;
        }
        if (!on_form && slot != first && slot != second) return Cancel;
        if (fighting && on_form && phase == Controlling) return Wait;
        if (fighting && !on_form && active && !changing) return Cancel;
        // A busy pilot can spend most of the battle retry window finishing an Art.
        // Give the field its own bounded wait for the victory sequence to finish.
        if (phase == AfterBattle && fighting) return Cancel;
        if (!fighting && phase != AfterBattle) waiting = 0;
        phase = fighting ? Returning : AfterBattle;
        if (++waiting > 90) return Cancel;
        // After teardown the battle lock stays set. Wait for the game to finish
        // changing back to a pilot, then ask the field controller to switch.
        if (!fighting && !active && !changing && !on_form) return ReturnField;
        return changing || locked ? Wait : RestoreHero;
    }
};

inline int pair_for(uint32_t dpad) {
    return dpad == 0x1000 ? 0 : dpad == 0x4000 ? 1 : dpad == 0x8000 ? 2 : -1;
}
}  // namespace xc3::tactics

struct Ctx;
namespace nxrt::gfx { struct HudCanvas; }
namespace nxrt::hud { struct Root; }

bool xc3_hero_fighter(Ctx* c, uint64_t fighter);
xc3::tactics::FieldReturn xc3_field_return(uint64_t battle);
void xc3_cancel_visit();
bool xc3_change_leader(Ctx* c, uint64_t battle, uint64_t from, uint32_t target, bool form);
bool xc3_hero_tactics();
uint32_t xc3_hero_pairs();
void xc3_draw_pairs(const nxrt::gfx::HudCanvas& canvas, bool zh, const nxrt::hud::Root& root);   // xc3_pairs_panel.cpp
void xc3_pairs_panel_install(uint64_t base);
void xc3_tactics_end_tick(Ctx* c, uint64_t leader);
void xc3_tactics_install(uint64_t base);
