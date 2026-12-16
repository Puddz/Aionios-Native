// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "combat.hpp"
#include <algorithm>
#include <unordered_map>
#include <vector>

namespace combat {
// Worker only. Keep target transitions for joined enemies. A short pre-roll
// covers the first selection when it precedes the global battle marker.
class TargetTracker {
    using Tick=std::uint64_t;
    struct Observation { Tick at{}; std::uint32_t actor{}; };
    struct Enemy {
        Tick joined{},closed{};
        std::vector<Observation> changes;
        Tick last{};
    };
    std::unordered_map<std::uint32_t,Observation> recent;
    std::unordered_map<std::uint32_t,Enemy> enemies;
    Tick start{};
    bool invalid{};
    std::size_t count{};
    std::vector<WindowV1> gaps;
    static constexpr Tick tolerance=250000;
public:
    void begin(Tick at){
        if(start || !at) invalid=true;
        start=at;
    }
    void gap(){ invalid=true; }
    void join(std::uint32_t key,Tick at){
        if(enemies.contains(key)) return;
        if(enemies.size()>=256){ gap(); return; }
        auto& enemy=enemies[key];
        enemy.joined=at;
        auto it=recent.find(key);
        if(it!=recent.end() && it->second.at<=at && at-it->second.at<=tolerance)
            observe(key,it->second.actor,it->second.at);
    }
    void observe(std::uint32_t key,std::uint32_t actor,Tick at){
        if(invalid) return;
        const auto it=enemies.find(key);
        if(it==enemies.end()){
            if(recent.size()>=512) recent.clear();
            recent[key]={at,actor};
            return;
        }
        auto& e=it->second;
        if(e.closed) return;
        if(!at || actor==UINT32_MAX || at<e.last){ gap(); return; }
        if(e.last && at-e.last>tolerance){
            if(gaps.size()>=4096){ gap(); return; }
            gaps.push_back({e.last,at});
        }
        if(e.changes.empty() || e.changes.back().actor!=actor){
            if(e.last==at || ++count>4096){ gap(); return; }
            e.changes.push_back({at,actor});
        }
        e.last=at;
    }
    void close(std::uint32_t key,Tick at){
        auto it=enemies.find(key);
        if(it==enemies.end()){ gap(); return; }
        if(!it->second.closed) it->second.closed=at;
    }
    // Union the active intervals per actor. Simultaneous enemies
    // targeting the same member must not multiply their uptime.
    bool finish(Tick end,TargetTimesV1& result,const TimingV1& timing) const {
        if(invalid || !start || end<=start || enemies.empty()) return false;
        if(timing.start!=start || timing.pause_count>timing.pauses.size() ||
           timing.chain_count>timing.chains.size()) return false;
        // Project timestamps onto the active clock. An opening tutorial
        // or a chain can suspend target updates without losing active time.
        std::vector<WindowV1> holds(timing.pauses.begin(),timing.pauses.begin()+timing.pause_count);
        holds.insert(holds.end(),timing.chains.begin(),timing.chains.begin()+timing.chain_count);
        std::sort(holds.begin(),holds.end(),[](auto a,auto b){return a.begin<b.begin;});
        for(auto w:holds) if(w.begin<start || w.end>end || w.begin>=w.end) return false;
        auto active=[&](Tick at){
            Tick value{},cursor=start;
            for(auto w:holds){
                if(w.begin>=at) break;
                if(w.begin>cursor) value+=w.begin-cursor;
                cursor=(std::max)(cursor,w.end);
            }
            return value+(at>cursor?at-cursor:0);
        };
        for(auto w:gaps) if(active(w.end)-active(w.begin)>tolerance) return false;
        struct Span { std::uint32_t actor; Tick from,to; };
        std::vector<Span> spans;
        for(const auto& pair:enemies){
            const auto& e=pair.second;
            const auto from=(std::max)(start,e.joined),to=e.closed?e.closed:end;
            if(!e.joined || to>end || from>to || e.changes.empty() ||
               active(e.changes.front().at)>active(from)+tolerance || e.last>to ||
               active(to)-active(e.last)>tolerance) return false;
            for(std::size_t i=0;i<e.changes.size();++i){
                auto [at,actor]=e.changes[i];
                auto stop=i+1<e.changes.size()?e.changes[i+1].at:to;
                // Count only observed time. Never fill an unseen opening.
                const auto a=active((std::max)(from,at)),b=active(stop);
                if(actor && b>a) spans.push_back({actor,a,b});
            }
        }
        std::sort(spans.begin(),spans.end(),[](const Span& a,const Span& b){
            return a.actor!=b.actor?a.actor<b.actor:a.from<b.from;
        });
        result={};
        result.start=start;
        result.end=end;
        Tick cursor{};
        for(const auto& span:spans){
            if(!result.count || result.entries[result.count-1].member!=span.actor){
                if(result.count>=result.entries.size()) return false;
                result.entries[result.count++].member=span.actor;
                cursor=0;
            }
            auto from=(std::max)(cursor,span.from);
            if(span.to>from) result.entries[result.count-1].duration+=span.to-from;
            cursor=(std::max)(cursor,span.to);
        }
        return result.count!=0;
    }
};
}
