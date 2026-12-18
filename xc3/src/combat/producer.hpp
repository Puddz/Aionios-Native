// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "pump.hpp"

namespace combat {
// One producer per guest thread. Pair an application with its own HP store
// and drop unmatched pairs before the next application can claim them.
template<std::size_t N>
struct Producer {
    Channel<N,Sample>& channel;
    Sample pending{};
    bool awaiting{}, reports_change{};
    void level_origin(std::uint64_t slot,std::uint64_t actors=0,std::uint64_t target=0,
                      std::uint32_t amount=0){
        Sample s{};
        s.signal=Signal::level_origin;
        s.queue_slot=slot;
        if(actors && target && amount){
            s.actors=actors;
            s.value.target=target;
            s.value.amount=amount;
            s.value.time_us=timestamp();
        }
        channel.submit(s);
    }
    void self_origin(std::uint64_t slot,std::uint64_t actors=0,std::uint64_t target=0,
                     std::uint32_t amount=0,std::uint32_t art=0,
                     std::uint32_t before=0,std::uint32_t maximum=0){
        Sample s{};
        s.signal=Signal::self_origin;
        s.queue_slot=slot;
        if(actors && target && amount){
            s.actors=actors;
            s.value.target=target;
            s.value.amount=amount;
            s.value.art=art;
            s.value.before=before;
            s.value.maximum=maximum;
            s.value.time_us=timestamp();
        }
        channel.submit(s);
    }
    void unity_origin(std::uint64_t slot,std::uint64_t actors,std::uint32_t action,
                      std::uint32_t amount,std::uint64_t first,std::uint64_t second){
        Sample s{};
        s.signal=Signal::unity_origin;
        s.queue_slot=slot;
        s.actors=actors;
        s.value.time_us=timestamp();
        s.value.action=action;
        s.value.amount=amount;
        s.value.source=first;
        s.value.target=second;
        channel.submit(s);
    }
    void rescue_origin(std::uint64_t slot,std::uint64_t actors,std::uint32_t amount,
                       std::uint64_t target,const RescueActors& helpers) {
        Sample s{};
        s.signal=Signal::rescue_origin;
        s.queue_slot=slot;
        s.actors=actors;
        s.value.amount=amount;
        s.value.target=target;
        s.value.time_us=timestamp();
        s.rescue=helpers;
        channel.submit(s);
    }
    void origin(std::uint64_t slot,std::uint64_t actors,std::uint32_t amount,
                std::uint32_t heal_art=0,bool field=false) {
        Sample sample{};
        sample.signal=Signal::origin;
        sample.heal_art=heal_art;
        sample.field_heal=field;
        sample.value.time_us=timestamp();
        sample.queue_slot=slot;
        sample.actors=actors;
        sample.value.amount=amount;
        channel.submit(sample);
    }
    void reaction(std::uint64_t owner,std::uint64_t target,std::uint32_t art,
                  std::uint32_t action,std::uint32_t kind) {
        Sample sample{};
        sample.signal=Signal::reaction;
        sample.reaction_kind=kind;
        sample.value.source=owner;
        sample.value.target=target;
        sample.value.art=art;
        sample.value.action=action;
        sample.value.time_us=timestamp();
        channel.submit(sample);
    }
    void chain(ChainPhase phase,std::uint32_t total=0) {
        Sample sample{};
        sample.signal=Signal::chain;
        sample.phase=phase;
        sample.value.time_us=timestamp();
        sample.value.amount=total;
        channel.submit(sample);
    }
    void position(std::uint64_t actors,std::uint32_t action,std::uint32_t art,std::uint32_t traits) {
        if(!actors || !art || !(traits&has_positional)) return;
        Sample sample{};
        sample.signal=Signal::bonus;
        sample.actors=actors;
        sample.value.action=action;
        sample.value.art=art;
        sample.value.flags=traits&positional_flags;
        sample.value.time_us=timestamp();
        channel.submit(sample);
    }

    bool waiting() const { return awaiting; }
    void gap(Why why=Why::site_read) { awaiting = false; barrier={}; pending_class={}; send(Signal::gap,{},why); }
    void simulation(SimulationStep step) {
        Sample s{};
        s.signal=Signal::simulation;
        s.value.time_us=timestamp();
        s.step=step;
        channel.submit(s);
    }
    void finish(uint8_t loss, std::uint32_t cancels=UINT32_MAX,BattleModeV2 mode={},float seconds=-1,
                std::uint32_t chain_total=UINT32_MAX) {
        if (awaiting) gap(Why::no_store);
        Sample s{};
        s.signal = Signal::end;
        s.value.time_us = timestamp();
        s.loss = loss;
        s.cancels = cancels;
        s.step.seconds=seconds;
        s.chain_total=chain_total;
        s.mode=mode;
        channel.submit(s);
    }
    struct BarrierRead {
        std::uint64_t actor{},slot{};
        std::uint32_t amount{},balance{};
    } barrier{};
    void status_mask(std::uint64_t target,std::uint64_t mask){
        Sample sample{};
        sample.signal=Signal::status_mask;
        sample.value.target=target;
        sample.value.time_us=timestamp();
        sample.actors=mask;
        channel.submit(sample);
    }
    void effect(std::uint64_t target,std::uint32_t status,std::uint64_t source=0,
                std::uint32_t category=0,std::uint32_t art=0,std::uint32_t action=0){
        if(!target || !status) return;
        Sample sample{};
        sample.signal=Signal::effect;
        sample.reaction_kind=status;
        auto& e=sample.value;
        e.time_us=timestamp();
        e.source=source;
        e.target=target;
        e.art=art;
        e.action=action;
        e.flags=category;
        channel.submit(sample);
    }
    void barrier_request(std::uint64_t actor,std::uint64_t slot,std::uint32_t amount,std::uint32_t balance){
        barrier={actor,slot,amount,balance};
    }
    void barrier_store(std::uint64_t actor,std::uint64_t slot,std::uint32_t residual,std::uint32_t after){
        const auto b=barrier;
        barrier={};
        if(!actor || !slot || actor!=b.actor || slot!=b.slot || !b.amount || !b.balance ||
           b.amount>INT32_MAX || b.balance>INT32_MAX || after>=b.balance || residual>=b.amount ||
           (after && residual) || b.amount-residual!=b.balance-after) return;
        Sample sample{};
        sample.signal=Signal::barrier;
        auto& e=sample.value;
        e.time_us=timestamp();
        e.target=actor;
        e.amount=b.amount;
        e.before=b.balance;
        e.after=after;
        channel.submit(sample);
    }
    void target(std::uint32_t key,std::uint64_t actor){
        const auto at=timestamp();
        Sample s{};
        s.signal=Signal::target;
        s.enemy_key=key;
        s.value.target=actor;
        s.value.time_us=at;
        channel.submit(s);
    }
    void join_hp(std::uint32_t key,EnemyV1 enemy,std::uint64_t actor,
                 std::uint32_t hp,std::uint32_t maximum) {
        Sample s{};
        s.signal=Signal::join_hp;
        s.enemy_key=key;
        s.enemy=enemy;
        s.value.time_us=timestamp();
        s.value.target=actor;
        s.value.before=hp;
        s.value.maximum=maximum;
        channel.submit(s);
    }
    void enemy(uint32_t type,uint32_t key,EnemyV1 enemy={}) {
        Sample s{};
        s.signal = type==3 ? Signal::join : type==5 ? Signal::retreat : Signal::kill;
        s.value.time_us=timestamp();
        s.enemy_key = key;
        s.enemy = enemy;
        channel.submit(s);
    }
    // A gap carries its reason in the otherwise unused slot field.
    void send(Signal type,BattleModeV2 mode={},Why why=Why::unknown) {
        Sample sample{};
        sample.signal = type;
        sample.slot=std::uint32_t(why);
        sample.mode=mode;
        sample.value.time_us = timestamp();
        channel.submit(sample);
    }
    void art_report(std::uint32_t member,std::uint32_t art) {
        Sample s{};
        s.signal=Signal::art_report;
        s.member_id=member;
        s.value.art=art;
        s.value.time_us=timestamp();
        channel.submit(s);
    }
    void roster_size(uint32_t count) {
        Sample s{};
        s.signal = Signal::roster_size;
        s.slot = count;
        channel.submit(s);
    }
    // The class-rank lookup immediately precedes the HUD member update
    // on the same thread. Consume once, including on a mismatched update.
    struct ClassRead {
        std::uint64_t actor{};
        std::uint32_t slot{},id{},job{};
        Equipped equipped{};
    } pending_class{};
    void equipped_class(std::uint32_t slot,std::uint64_t actor,std::uint32_t id,std::uint32_t job,Equipped equipped={}){
        pending_class={actor,slot,id,job,equipped};
    }
    void member(uint32_t slot,uint64_t actor,uint32_t id,bool normal=false,PartyStats stats={},std::uint32_t campaign=0) {
        Sample s{};
        s.signal = Signal::member;
        s.pilot_returned=normal;
        s.mode.campaign=campaign;
        if(actor && pending_class.actor==actor && pending_class.slot==slot && pending_class.id==id){
            stats.job=pending_class.job;
            stats.equipped=pending_class.equipped;
        }
        pending_class={};
        s.stats=stats;
        if(normal || id>form_base) s.value.time_us=timestamp();
        s.value.source = actor;
        s.slot = slot;
        s.member_id = id;
        channel.submit(s);
    }
    void marker(uint32_t type,BattleModeV2 mode={}) {
        if (type == 1 && awaiting) gap(Why::no_store);
        if (type <= 1) send(type ? Signal::end : Signal::begin,mode);
    }
    void contact(uint64_t owner,uint64_t target,uint32_t art,uint32_t action,int32_t delta,bool miss,std::uint32_t traits=0,std::uint64_t actors=0,std::uint64_t slot=0,bool returns_delta=false,std::uint32_t heal_art=0,std::uint32_t aura=0) {
        if (awaiting) send(Signal::gap,{},Why::no_store);
        pending = {};
        pending.signal = Signal::contact;
        pending.actors=actors;
        pending.queue_slot=slot;
        pending.heal_art=heal_art;
        pending.aura=aura;
        auto& e = pending.value;
        e.time_us = timestamp();
        e.source = owner;
        e.target = target;
        e.flags = has_action | (art ? has_art : 0u);
        if (!miss && delta<0) e.flags|=traits&(critical_flags|positional_flags|auto_flags|fusion_flags|indirect_damage|periodic_flags|block_flags);
        if(!miss && !owner && !action && !art && delta>0 && (traits&revival)) e.flags=revival;
        e.art = art;
        e.action = action;
        e.result = miss ? Result::miss : (delta < 0 ? Result::damage : Result::heal);
        e.amount = delta < 0 ? 0u - uint32_t(delta) : uint32_t(delta);
        reports_change = returns_delta;
        awaiting = !miss;
        if (miss) channel.submit(pending);
    }
    void level_contact(std::uint64_t actor,std::int32_t delta,std::uint64_t actors,std::uint64_t slot){
        contact(actor,actor,0,0,delta,false,0,actors,slot);
        pending.level_refill=true;
    }
    void self_contact(std::uint64_t target,std::int32_t delta,std::uint64_t actors,std::uint64_t slot,
                      std::uint32_t art=0){
        contact(0,target,art,0,delta,false,0,actors,slot);
        pending.value.flags=art?has_art:0u;
        pending.self_damage=true;
    }
    void write(uint64_t target,int32_t delta,uint32_t before,uint32_t after,uint32_t maximum,uint32_t floor,uint32_t level=0) {
        if (!awaiting) return;
        awaiting = false;
        auto& e = pending.value;
        if (e.target != target || (delta < 0) != (e.result == Result::damage) ||
            e.amount != (delta < 0 ? 0u - uint32_t(delta) : uint32_t(delta))) {
            send(Signal::gap,{},Why::store_mismatch);
            return;
        }
        if((e.flags&revival) && (before || floor || !maximum || after>maximum || e.amount!=after)){
            send(Signal::gap,{},Why::store_mismatch);
            return;
        }
        e.before = before;
        e.after = after;
        e.maximum = maximum;
        e.floor = floor;
        if(pending.self_damage){
            // A wounded egg still requests its entire HP cap. Art costs
            // must instead leave the actor alive and match the exact loss.
            const bool matches=e.art ? after && after<before && before-after==e.amount
                                     : !after && e.amount==maximum;
            if(!before || before>maximum || floor || !matches)
                pending.self_damage=false;
        }
        if(level && level<=255 && e.result==Result::heal && e.source && e.source==target &&
           !e.art && !e.action && !floor && maximum && e.amount==maximum && after==maximum &&
           (before==maximum || (pending.level_refill && before && before<maximum)))
            pending.stats.level=level;
        else pending.level_refill=false;
        channel.submit(pending);
    }
    void returned(std::uint64_t target=0,std::int32_t delta=0,bool unchanged=false) {
        if (!awaiting) return;
        awaiting=false;
        const auto& e=pending.value;
        if (reports_change && unchanged && target && target==e.target && e.source &&
            e.result==Result::damage && delta<0 && e.amount==0u-std::uint32_t(delta)) {
            pending.signal=Signal::unchanged;
            channel.submit(pending);
        } else send(Signal::gap,{},Why::no_change);
    }
};
}
