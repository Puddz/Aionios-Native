// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "combat.hpp"
#include <cmath>

namespace combat {
struct SimulationStep {
    float seconds=-1,delta=-1;
    std::uint8_t engaged=2;
    std::uint16_t phase=256;
};

// Worker only. The game clock can slow down while combat continues. Use
// positive steps only as evidence of progression, never as wall duration.
class SimulationTracker {
    using Tick=std::uint64_t;
    static constexpr Tick max_gap=100000;
    SimulationStep prior{},before{};
    Tick before_at{};
    Tick last{},start{},paused_at{};
    bool running{},invalid{},stopped{},paused{};
    std::array<WindowV1,256> pauses{};
    std::size_t count{},phase_count{};
    // Phase starts before selection and clears after dismissal. Use it
    // to check coverage, never to reassign hits from the intro.
    std::array<WindowV1,256> phases{};
    static bool valid(const SimulationStep& step){
        return step.engaged<=1 && step.phase<256 &&
               std::isfinite(step.seconds) && step.seconds>=0 &&
               std::isfinite(step.delta) && step.delta>=0;
    }
    bool adjacent(Tick at) const {return at>last && at-last<=max_gap;}
    void transition(Tick at,bool hold){
        if(hold==paused) return;
        if(hold) paused_at=at;
        else if(at>paused_at){
            if(count==pauses.size()) invalid=true;
            else pauses[count++]={paused_at,at};
        }
        paused=hold;
    }
public:
    void begin(Tick at){begin(at,at);}
    void begin(Tick at,Tick first){
        if(running){invalid=true;return;}
        running=true;
        start=first;
        stopped=paused=false;
        count=phase_count=0;
        invalid=!valid(prior) || prior.engaged!=1 || prior.seconds!=0 ||
                prior.phase!=0 || !adjacent(at);
        if(first>at) invalid=true;
        // A pulling hit may precede both the first engaged update and the
        // start notification. Cover it only between consecutive progressing
        // steps with no pause or chain in the intervening simulation frame.
        if(first<last && (!valid(before) || before.engaged || before.phase ||
           first<before_at || last-before_at>max_gap || before.delta<=0 || prior.delta<=0))
            invalid=true;
        transition(first,prior.delta==0);
    }
    void gap(){ invalid=true; prior={}; }
    void observe(Tick at,SimulationStep step){
        if(running && !invalid){
            // A renderer stall can delay the next update by hundreds of
            // milliseconds. Accept it only within ongoing combat when the
            // clock proves one forward step and neither endpoint is paused.
            // Queue loss is reported separately and always invalidates timing.
            const bool progressing=at>last && step.engaged && prior.delta>0 &&
                                   step.delta>0 && step.seconds>prior.seconds &&
                                   step.phase==prior.phase;
            if((!adjacent(at) && !progressing) || at<start || stopped || !valid(step) ||
               step.seconds!=prior.seconds+prior.delta) invalid=true;
            else {
                if(step.phase && !prior.phase){
                    if(phase_count==phases.size()) invalid=true;
                    else phases[phase_count++]={at,0};
                } else if(!step.phase && prior.phase) {
                    phases[phase_count-1].end=at;
                }
                stopped=!step.engaged;
                if(!stopped) transition(at,step.delta==0);
            }
        }
        before=prior;
        before_at=last;
        prior=step;
        last=at;
    }
    bool preview(TimingV1& out) const {
        if(!running || invalid || stopped || out.start!=start ||
           count+paused>pauses.size() || out.chain_count!=phase_count) return false;
        for(std::size_t i=0;i<phase_count;++i){
            const auto& w=out.chains[i];
            const auto& p=phases[i];
            if(w.begin<p.begin || (p.end && w.end>p.end)) return false;
        }
        for(std::size_t i=0;i<count;++i) out.pauses[i]=pauses[i];
        out.pause_count=static_cast<std::uint32_t>(count);
        if(paused) out.pauses[out.pause_count++]={paused_at,UINT64_MAX};
        return true;
    }
    bool finish(Tick at,float reported,std::uint32_t chains,TimingV1& result){
        bool ok=running && !invalid && stopped && adjacent(at) &&
                reported==prior.seconds && result.start==start &&
                chains==result.chain_count && chains==phase_count && !prior.phase;
        if(ok) for(std::size_t i=0;i<phase_count;++i){
            const auto& window=result.chains[i];
            if(window.begin<phases[i].begin || window.end>phases[i].end) ok=false;
        }
        running=false;
        prior={};
        if(!ok) return false;
        transition(at,false);
        if(invalid) return false;
        for(std::size_t i=0;i<count;++i) result.pauses[i]=pauses[i];
        result.pause_count=static_cast<std::uint32_t>(count);
        return true;
    }
};
}
