// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "combat.hpp"
#include "simulation.hpp"

namespace combat {
// Private worker input. The mod only receives translated identities.
enum class Signal { member, begin, end, contact, gap, join, kill, retreat, roster_size, art_report, bonus, reaction, origin, unchanged, chain, rescue_origin, simulation, target, barrier, effect, status_mask, join_hp, unity_origin, self_origin, level_origin };
enum class ChainPhase : std::uint8_t { invalid, intro, selection, result, dismissal, resumed };
// One queue record. Actor handles stay inside the host.
struct RescueActors {
    std::array<std::uint64_t,8> helpers{};
    std::uint32_t count{};
};
struct Sample {
    Signal signal{};
    ApplicationV1 value{};
    std::uint32_t enemy_key{}, loss{UINT32_MAX}, cancels{UINT32_MAX};
    std::uint32_t slot{}, member_id{};
    std::uint64_t actors{},queue_slot{};
    std::uint32_t reaction_kind{};
    std::uint32_t heal_art{};
    bool field_heal{};
    bool self_damage{};
    bool level_refill{};
    std::uint32_t aura{}; // Future Redeemed summon index, never a roster ID
    ChainPhase phase{};
    bool pilot_returned{};
    PartyStats stats{};
    EnemyV1 enemy{};
    BattleModeV2 mode{};
    SimulationStep step{};
    std::uint32_t chain_total=UINT32_MAX;
    RescueActors rescue{};
};
struct Roster {
    struct Member { std::uint64_t actor{}; std::uint32_t id{}; PartyStats stats{}; };
    std::array<Member,32> members{};
    std::uint32_t lookup(std::uint64_t actor) const {
        if (actor) for (const auto& m : members) if (m.actor == actor) return m.id;
        return 0;
    }
    bool update(std::uint32_t slot, std::uint64_t actor, std::uint32_t id, PartyStats stats={}) {
        if (slot >= members.size()) return false;
        if (!actor || !id) {
            members[slot] = {};
            return !actor && !id;
        }
        for (auto& m : members) if (m.actor == actor || m.id == id) m = {};
        members[slot] = {actor,id,stats};
        return true;
    }
};
}
