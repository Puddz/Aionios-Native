// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "adapter.hpp"
#include <unordered_map>

namespace combat {
// A join can precede battle start. Preserve it until the global end marker.
// Keys are local to the producer and are unrelated to the HP actor handles.
class Opponents {
    enum class State { present, defeated, returned };
    struct Member { State state; EnemyV1 enemy; };
    std::unordered_map<std::uint32_t,Member> members;
    EnemiesV1 roster{};
    bool unknown{};
    bool ambiguous{};
public:
    bool killed(std::uint32_t key) const {
        auto it=members.find(key);
        return it!=members.end() && it->second.state==State::defeated;
    }
    bool matches(std::uint32_t key,EnemyV1 enemy) const {
        auto it=members.find(key);
        return !ambiguous && it!=members.end() && enemy.species && enemy.level &&
               it->second.enemy.species==enemy.species && it->second.enemy.level==enemy.level;
    }
    const EnemiesV1* identities() const {
        return !unknown && !ambiguous && roster.count && roster.count==members.size()?&roster:nullptr;
    }
    void observe(Signal signal, std::uint32_t key, EnemyV1 enemy={}) {
        if (signal == Signal::join) {
            auto [it,added] = members.emplace(key,Member{State::present,enemy});
            if (added) {
                if(!enemy.species || !enemy.level || roster.count>=roster.entries.size()) unknown=true;
                else roster.entries[roster.count++]=enemy;
            } else {
                if(it->second.state!=State::present) ambiguous=true;
                auto prior=it->second.enemy;
                if(prior.species!=enemy.species || prior.level!=enemy.level) unknown=true;
            }
            return;
        }
        auto it = members.find(key);
        if (it == members.end()) { ambiguous = true; return; }
        const auto next = signal == Signal::kill ? State::defeated : State::returned;
        if (it->second.state != State::present && it->second.state != next) ambiguous = true;
        it->second.state = next;
    }
    bool has_defeat() const {
        if(ambiguous) return false;
        for(const auto& entry:members)
            if(entry.second.state==State::defeated) return true;
        return false;
    }
    EndingV1 finish(std::uint32_t loss) {
        EndingV1 result{};
        for (const auto& entry : members) {
            ++result.joined;
            if (entry.second.state == State::defeated) ++result.defeated;
            if (entry.second.state == State::returned) ++result.returned;
        }
        result.consistent = !ambiguous && loss <= 1;
        if (result.consistent && loss == 0 && result.joined && result.defeated == result.joined)
            result.outcome = Outcome::victory;
        if (result.consistent && loss == 1 && result.defeated < result.joined)
            result.outcome = Outcome::defeat;
        if (result.consistent && loss == 0 && result.joined && result.returned == result.joined)
            result.outcome = Outcome::escape;
        // Mixed outcomes remain unknown until verified.
        members.clear();
        roster={};
        unknown=false;
        ambiguous = false;
        return result;
    }
};
}
