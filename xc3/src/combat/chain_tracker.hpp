// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "adapter.hpp"

namespace combat {
// Worker only. An intro can contain trailing ordinary hits. Start attribution
// at order selection and validate against the independent results total.
// This stream alone cannot establish pause coverage for active DPS.
class ChainTracker {
    TimingV1 snapshot{};
    ChainPhase phase=ChainPhase::resumed;
    std::uint64_t transition{},latest_hit{},selection{},damage{};
    std::uint64_t first_contact=UINT64_MAX;
    bool running{},invalid{};
public:
    void begin(std::uint64_t at) {
        if(running){ invalid=true; return; }
        running=true;
        invalid=false;
        // Session can start on the first application before the global marker.
        snapshot.start=transition=first_contact<at?first_contact:at;
        first_contact=UINT64_MAX;
        snapshot.pause_count=snapshot.chain_count=0;
        phase=ChainPhase::resumed;
        latest_hit=selection=damage=0;
    }
    std::uint64_t start() const { return snapshot.start; }
    void gap() { invalid=true; }
    void observe(ChainPhase next,std::uint64_t at,std::uint32_t total=0) {
        if(!running || invalid) return;
        if(at<transition || latest_hit>=at){ gap(); return; }
        switch(next){
        case ChainPhase::intro:
            if(phase!=ChainPhase::resumed) invalid=true;
            break;
        case ChainPhase::selection:
            if(phase!=ChainPhase::intro) invalid=true;
            selection=at;
            damage=0;
            break;
        case ChainPhase::result:
            if(phase!=ChainPhase::selection || at<=selection || damage!=total) invalid=true;
            break;
        case ChainPhase::dismissal:
            if(phase!=ChainPhase::result) invalid=true;
            break;
        case ChainPhase::resumed:
            if(phase!=ChainPhase::dismissal || snapshot.chain_count>=snapshot.chains.size()){
                gap();
                return;
            }
            snapshot.chains[snapshot.chain_count++]={selection,at};
            break;
        default: invalid=true; return;
        }
        phase=next;
        transition=at;
    }
    void contact(const ApplicationV1& e) {
        if(!running){
            if(e.result!=Result::heal && e.time_us<first_contact) first_contact=e.time_us;
            return;
        }
        if(invalid) return;
        // Arrival order among hits is irrelevant. Crossing a transition is ambiguous.
        if(e.time_us<transition){ gap(); return; }
        if(e.time_us>latest_hit) latest_hit=e.time_us;
        if(e.result!=Result::damage || !(e.flags&party_source) || (e.flags&party_target)) return;
        if(phase==ChainPhase::selection){
            if(e.after>e.before){ gap(); return; }
            damage+=e.before-e.after;
            if(damage>UINT32_MAX) gap();
        } else if(phase==ChainPhase::result || phase==ChainPhase::dismissal) gap();
    }
    bool preview(std::uint64_t at,TimingV1& out) const {
        if(!running || invalid || at<transition || at<latest_hit) return false;
        out.start=snapshot.start;
        out.chain_count=snapshot.chain_count;
        for(unsigned i=0;i<out.chain_count;++i) out.chains[i]=snapshot.chains[i];
        if(phase==ChainPhase::selection || phase==ChainPhase::result ||
           phase==ChainPhase::dismissal){
            if(out.chain_count==out.chains.size()) return false;
            out.chains[out.chain_count++]={selection,UINT64_MAX};
        }
        return true;
    }
    const TimingV1* finish(std::uint64_t at,Outcome outcome=Outcome::unknown,
                           SimulationTracker* clock=nullptr,const Sample* summary=nullptr,bool* full=nullptr) {
        // Victory can emit the same notification as an intro after the
        // final application. No order was selected and no hit crossed it.
        // Preserve only previously completed, independently matched windows.
        const bool terminal=outcome==Outcome::victory && phase==ChainPhase::intro &&
                            latest_hit<transition;
        bool valid=running && !invalid && (phase==ChainPhase::resumed || terminal) &&
                   at>=transition && at>=latest_hit;
        running=false;
        first_contact=UINT64_MAX;
        // A mismatched final count also invalidates partial chain coverage.
        if(summary && summary->chain_total!=UINT32_MAX &&
           summary->chain_total!=snapshot.chain_count) valid=false;
        // No observed chain could also mean the optional sites were absent.
        const bool covered=clock && summary &&
            clock->finish(at,summary->step.seconds,summary->chain_total,snapshot);
        if(full) *full=valid && covered;
        return valid && (covered || snapshot.chain_count) ? &snapshot : nullptr;
    }
};
}
