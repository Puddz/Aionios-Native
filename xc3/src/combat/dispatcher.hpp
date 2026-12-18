// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "opponents.hpp"
#include "target_tracker.hpp"
#include "chain_tracker.hpp"
#include <unordered_map>
#include <map>
#include <set>

namespace combat {
// Worker only. A subscriber sees stable party IDs and encounter-local opponent
// IDs. Guest addresses never leave the host.
struct Dispatcher {
    // A sink may take the reason or only the fact.
    template<class Sink> static void flag(Sink& sink,Why why){
        if constexpr(requires { sink.gap(why); }) sink.gap(why);
        else sink.gap();
    }
    // Keep one owner per actor and status, even if several party
    // members cast the same Art. World handles stay in the worker.
    using EffectKey=std::pair<std::uint64_t,std::uint32_t>;
    std::map<EffectKey,EffectV1> effects;
    std::uint64_t effect_sequence{};
    template<class Sink> void close_effect(EffectKey key,std::uint64_t at,Sink& sink){
        auto i=effects.find(key);
        if(i==effects.end()) return;
        auto span=i->second;
        effects.erase(i);
        if(at<span.begin){ flag(sink,Why::effect_order); return; }
        span.end=at;
        if constexpr(requires { sink.effect(span); }) sink.effect(span);
    }
    // Calculation and application can be on different guest threads.
    // Pair only exact, unambiguous keys on the single consumer.
    struct Bonus {
        std::uint64_t actors{},at{};
        std::uint32_t action{},art{},traits{};
        bool matches(const Sample& sample) const {
            return actors && actors==sample.actors && action==sample.value.action && art==sample.value.art;
        }
    };
    std::array<Bonus,16> bonuses{};
    unsigned next_bonus{};
    void position(const Sample& sample) {
        auto& e=sample.value;
        auto flags=e.flags&positional_flags;
        for(auto& entry:bonuses) if(entry.matches(sample)){
            entry.traits=0;
            flags=0;
        }
        bonuses[next_bonus++%bonuses.size()]={sample.actors,e.time_us,e.action,e.art,flags};
    }
    std::uint32_t consume_position(const Sample& sample) {
        if(sample.actors) for(auto& entry:bonuses) if(entry.matches(sample)){
            auto value=entry.traits;
            auto age=sample.value.time_us-entry.at;
            entry={};
            // Expire stale keys and reject reversed timestamps.
            return age<=1000000 ? value : 0;
        }
        return 0;
    }
    // Guest threads can enqueue and resolve a single effect on different
    // workers. Join the two observations only on the ordered consumer.
    struct Unity {
        std::uint64_t slot{},actors{},at{},first{},second{};
        std::uint32_t action{},amount{},pair{};
    };
    std::array<Unity,16> unity{};
    unsigned next_unity{};
    bool confirmed_unity{};
    void remember_unity(const Sample& s){
        auto& e=s.value;
        for(auto& u:unity) if(u.slot==s.queue_slot) u={};
        auto pair=unity_id(roster.lookup(e.source),roster.lookup(e.target));
        if(!have_opening || opening.campaign!=2 || roster_campaign!=2 || !pair ||
           !s.queue_slot || !s.actors || !e.action || !e.amount || !e.time_us) return;
        unity[next_unity++%unity.size()]={s.queue_slot,s.actors,e.time_us,e.source,e.target,e.action,e.amount,pair};
    }
    std::uint32_t consume_unity(const Sample& s){
        const auto& e=s.value;
        if(!s.queue_slot || !have_opening || opening.campaign!=2 || roster_campaign!=2) return 0;
        for(auto& entry:unity) if(entry.slot==s.queue_slot){
            auto u=entry;
            entry={};
            if(s.actors==u.actors && e.action==u.action && e.amount==u.amount &&
               e.time_us>=u.at && e.time_us-u.at<=1000000 && !e.source && !e.art &&
               e.result==Result::damage && e.target && opponents.contains(e.target) &&
               unity_id(roster.lookup(u.first),roster.lookup(u.second))==u.pair)
                return u.pair;
        }
        return 0;
    }
    // A scripted self-removal or Art cost can be the first contact on a
    // joined enemy. Match one verified request to one HP store. Only a
    // lethal self-removal also requires an independent death marker.
    struct SelfOrigin {
        std::uint64_t slot{},actors{},at{},actor{};
        std::uint32_t amount{},art{},before{},maximum{};
        std::uint32_t member{},level{};
    };
    std::array<SelfOrigin,16> self_origins{};
    unsigned next_self{};
    SelfOrigin take_self(std::uint64_t slot){
        if(slot) for(auto& proof:self_origins)
            if(proof.slot==slot) return std::exchange(proof,SelfOrigin{});
        return {};
    }
    void remember_self(const Sample& s){
        take_self(s.queue_slot);
        const auto& e=s.value;
        if(!have_opening || !opening.campaign || opening.campaign!=roster_campaign ||
           (!e.art && opening.campaign!=2) || !s.queue_slot || !s.actors ||
           std::uint32_t(s.actors) || !e.time_us || !e.target || !e.amount) return;
        self_origins[next_self++%self_origins.size()]={s.queue_slot,s.actors,e.time_us,e.target,
            e.amount,e.art,e.before,e.maximum};
    }
    // Keep the level at request time. A HUD refresh can arrive between
    // the enqueue and HP store, or a hit can land in that interval.
    void remember_level(const Sample& s){
        take_self(s.queue_slot);
        const auto& e=s.value;
        if(!have_opening || !battle.has_defeat() || !s.queue_slot || !s.actors ||
           std::uint32_t(s.actors)!=std::uint32_t(s.actors>>32) ||
           !e.time_us || !e.target || !e.amount) return;
        for(const auto& m:roster.members){
            if(m.actor!=e.target || !m.id || m.id>=form_base || !m.stats.level) continue;
            self_origins[next_self++%self_origins.size()]={s.queue_slot,s.actors,e.time_us,
                e.target,e.amount,0,0,0,m.id,m.stats.level};
            return;
        }
    }
    // The same request refills a member whose level did not change: seen at
    // kills soon after a class change, with the HP cap a little higher in the
    // next battle, so most likely a class rank. The request and its store
    // identify the refill; a higher level is not required.
    bool confirm_level(const Sample& s,const SelfOrigin& p) const {
        const auto& e=s.value;
        return have_opening && battle.has_defeat() && p.member && s.level_refill &&
            s.stats.level>=p.level && s.stats.level<=255 && e.time_us-p.at<=100000 &&
            p.actors==s.actors && p.actor==e.target && e.target==e.source &&
            p.member==roster.lookup(e.target) && e.result==Result::heal &&
            e.flags==has_action && !e.action && !e.art && !s.heal_art && !s.aura &&
            e.before && e.before<=e.after && !e.floor && e.after==e.maximum &&
            e.amount==p.amount && e.amount==e.maximum;
    }
    struct Origin {
        std::uint64_t slot{},actors{},at{};
        std::uint32_t amount{},heal_art{};
        bool field{};
    };
    // Require independent evidence for the same member and Art in this
    // encounter. A time match alone never supplies an Art or action ID.
    struct Witness {
        std::uint64_t actor{},at{};
        std::uint32_t member{},art{};
    };
    struct Healing {
        std::array<Witness,128> fields{},hits{};
        unsigned next_field{},next_hit{};
        void report(Witness w){ fields[next_field++%fields.size()]=w; }
        void hit(Witness w){ hits[next_hit++%hits.size()]=w; }
        bool confirms(const Origin& proof,const ApplicationV1& e,std::uint32_t member) const {
            if(!member || !proof.heal_art || !e.source) return false;
            for(const auto& w:(proof.field?fields:hits)){
                if(w.actor==e.source && w.member==member && w.art==proof.heal_art &&
                   w.at && w.at<=proof.at && proof.at-w.at<=(proof.field?40000000u:5000u)) return true;
            }
            return false;
        }
    } healing;
    std::array<Origin,256> origins{};
    Origin& origin(std::uint64_t slot){ return origins[(slot>>4)&255]; }
    void remember_origin(const Sample& s){
        origin(s.queue_slot)={s.queue_slot,s.actors,s.value.time_us,s.value.amount,s.heal_art,s.field_heal};
    }
    void heal_origin(Sample& s){
        auto& e=s.value;
        if(!s.heal_art || !s.queue_slot || e.result!=Result::heal) return;
        auto& entry=origin(s.queue_slot);
        if(entry.slot!=s.queue_slot) return;
        const auto proof=entry;
        entry={};
        if(e.action || e.art || !roster.lookup(e.target) || !s.actors ||
           proof.actors!=s.actors || proof.amount!=e.amount || proof.heal_art!=s.heal_art ||
           e.time_us-proof.at>100000 || !healing.confirms(proof,e,roster.lookup(e.source))) return;
        e.art=proof.heal_art;
        e.flags=(e.flags & ~has_action) | has_art;
    }
    std::uint32_t consume_origin(const Sample& s){
        if(!s.queue_slot) return 0;
        auto& entry=origin(s.queue_slot);
        if(entry.slot!=s.queue_slot) return 0;
        auto proof=entry;
        entry={};
        const auto& e=s.value;
        if(!proof.heal_art && e.result==Result::damage && (e.flags&indirect_damage) &&
           s.actors && proof.actors==s.actors && proof.amount==e.amount &&
           e.time_us-proof.at<=1000000) return periodic_flags;
        return 0;
    }
    struct RescueOrigin {
        RescueActors actors{};
        std::array<std::uint32_t,8> members{};
        std::uint64_t slot{},keys{},at{},target{};
        std::uint32_t amount{},recipient{};
    };
    std::array<RescueOrigin,32> rescues{};
    RescueOrigin& rescue_slot(std::uint64_t slot){return rescues[(slot>>4)%rescues.size()];}
    void remember_rescue(const Sample& s){
        // An unreadable replacement invalidates the previous slot as well.
        auto& entry=rescue_slot(s.queue_slot);
        entry={};
        const auto& e=s.value;
        auto recipient=roster.lookup(e.target);
        if(!s.queue_slot || !s.actors || !e.amount || !recipient || recipient>=form_base ||
           !s.rescue.count || s.rescue.count>s.rescue.helpers.size()) return;
        for(unsigned i=0;i<s.rescue.count;++i){
            auto member=roster.lookup(s.rescue.helpers[i]);
            if(!member || member==recipient ||
               (member>=form_base && (!form_id(member-form_base) || s.rescue.count!=1))) return;
            for(unsigned j=0;j<i;++j) if(entry.members[j]==member) return;
            entry.members[i]=member;
        }
        entry.actors=s.rescue;
        entry.target=e.target;
        entry.recipient=recipient;
        entry.keys=s.actors;
        entry.at=e.time_us;
        entry.amount=e.amount;
        entry.slot=s.queue_slot;
    }
    bool recover_helpers(const Sample& s,RescueV1& packet){
        if(!s.queue_slot) return false;
        auto& entry=rescue_slot(s.queue_slot);
        if(entry.slot!=s.queue_slot) return false;
        const auto proof=entry;
        entry={};
        const auto& e=s.value;
        if(e.time_us-proof.at>1000000 || s.actors!=proof.keys || e.target!=proof.target ||
           e.amount!=proof.amount || proof.recipient!=roster.lookup(e.target)) return false;
        for(unsigned i=0;i<proof.actors.count;++i)
            if(roster.lookup(proof.actors.helpers[i])!=proof.members[i]) return false;
        packet.helpers=proof.members;
        packet.count=proof.actors.count;
        return true;
    }
    std::array<std::uint32_t,3> active_forms{};
    std::array<bool,6> ordinary{};
    void filter_form(Sample& s){
        if(!s.value.source) return;
        if(form_id(s.member_id)){
            ordinary[s.member_id-1]=s.pilot_returned;
            return;
        }
        const auto lead=s.member_id-form_base;
        if(!form_id(lead)) return;
        const auto pair=(lead-1)&~1u;
        // The Chain Orders roster lists both available forms for every
        // pair even when both pilots are explicitly in ordinary mode.
        if(ordinary[pair] && ordinary[pair+1]){
            s.member_id=0;
            s.value.source=0;
        }
    }
    template<class Sink>
    void observe_form(const Sample& s,Sink& sink){
        if constexpr(requires { sink.interlink(s.value.time_us,s.member_id,true); }){
            const auto id=s.member_id;
            const auto lead=s.pilot_returned?id:id-form_base;
            if(!form_id(lead) || !s.value.source || !s.value.time_us) return;
            auto& current=active_forms[(lead-1)/2];
            auto next=s.pilot_returned?0u:id;
            if(current==next || (s.pilot_returned && current!=form_id(lead))) return;
            if(current) sink.interlink(s.value.time_us,current,false);
            if(next) sink.interlink(s.value.time_us,next,true);
            current=next;
        }
    }
    TargetTracker targets;
    std::uint64_t last_target_preview{};
    ChainTracker chains;
    SimulationTracker clock;
    BattleModeV2 opening{};
    bool have_opening{}, after_battle{};
    // A repeated start cannot repair an unknown or conflicting value.
    void match_mode(const BattleModeV2& mode){
        if(opening.campaign!=mode.campaign) opening.campaign=0;
        if(opening.difficulty!=mode.difficulty) opening.difficulty=0;
        if(!opening.campaign || opening.map!=mode.map) opening.map=0;
    }
    Roster roster;
    std::uint32_t roster_campaign{};
    std::uint32_t aura_owner(std::uint32_t index) const {
        // +24d880 and +217c20 select an ordinary active member. Only
        // index 13 has a fallback, and only when member 42 is absent.
        if(index<7 || index>13 || roster_campaign!=2) return 0;
        std::uint32_t fallback{};
        for(const auto& member:roster.members){
            if(!member.actor) continue;
            if(member.id==index+29) return member.id;
            if(index==13 && member.id==43) fallback=43;
        }
        return fallback;
    }
    Opponents battle;
    // Join preparation and the notification can straddle combat start.
    // Keep private handles separate from the IDs delivered to the plug-in.
    struct EntryHP {
        std::uint64_t actor,at;
        std::uint32_t before,maximum;
        EnemyV1 identity;
        bool joined{};
        std::uint64_t join_at{},exit_at{},retired_id{},previous_exit{};
        bool retired{};
        std::uint64_t self_at{};
    };
    struct FirstHP {
        std::uint64_t at,sequence;
        std::uint32_t before,maximum;
        std::pair<std::uint64_t,std::uint64_t> last_change{};
        bool lethal{};
    };
    std::unordered_map<std::uint32_t,EntryHP> entries;
    std::unordered_map<std::uint64_t,FirstHP> first_hp;
    // An unbound application followed by an exact refill can conceal a
    // gap even if the first credited hit starts at the expected HP.
    std::unordered_map<std::uint64_t,std::uint64_t> omitted_hp;
    // An enemy actor can be recycled during a long encounter. Keep the
    // completed lifetime attached to its key, never to the new occupant.
    unsigned retired_count{};
    struct Replacement { std::uint64_t at; std::uint32_t key; };
    std::unordered_map<std::uint64_t,Replacement> replacements;
    template<class Sink>
    void replace_departed(std::uint32_t key,Sink& sink){
        auto it=entries.find(key);
        if(it==entries.end()) return;
        auto& current=it->second;
        if(!current.joined || current.retired || !current.actor || !current.at ||
           !current.join_at || !battle.matches(key,current.identity)) return;
        auto found=opponents.find(current.actor);
        bool defeated=false;
        EntryHP* old=nullptr;
        for(auto& [prior,entry]:entries){
            if(prior==key || entry.retired || entry.actor!=current.actor ||
               !entry.joined || !battle.matches(prior,entry.identity)) continue;
            if(old || !entry.exit_at) return;
            defeated=battle.killed(prior);
            old=&entry;
        }
        const auto start=(std::min)(current.at,current.join_at);
        if(!old || old->exit_at>=start || old->exit_at<old->join_at || old->exit_at<old->at) return;
        // A retreat can happen before the enemy makes any contact. A
        // kill still requires a credited lethal hit on the previous ID.
        auto hit=found==opponents.end()?first_hp.end():first_hp.find(found->second);
        if(defeated!=(hit!=first_hp.end() && hit->second.lethal)) return;
        if(hit!=first_hp.end() && hit->second.last_change.first>old->exit_at) return;
        auto omitted=omitted_hp.find(current.actor);
        if(omitted!=omitted_hp.end()){
            if(omitted->second>=old->at || (hit!=first_hp.end() && omitted->second>=hit->second.at)) flag(sink,Why::opening_hp);
            omitted_hp.erase(omitted);
        }
        for(auto i=effects.lower_bound({current.actor,0});i!=effects.end() && i->first.first==current.actor;){
            auto effect=(i++)->first;
            close_effect(effect,old->exit_at,sink);
        }
        current.previous_exit=old->exit_at;
        old->retired=true;
        if(found!=opponents.end()){
            old->retired_id=found->second;
            ++retired_count;
            opponents.erase(found);
        }
        replacements[current.actor]={start,key};
    }
    std::uint64_t opponent_id(std::uint64_t actor){
        return opponents.try_emplace(actor,0x100000000ULL+retired_count+opponents.size()).first->second;
    }
    bool stale_opponent(const Sample& s) const {
        if(replacements.empty()) return false;
        auto stale=[&](std::uint64_t actor,std::uint32_t key){
            const auto i=replacements.find(actor);
            return i!=replacements.end() && (s.value.time_us<i->second.at ||
                   (key && key!=i->second.key));
        };
        const auto actors=s.signal==Signal::contact?s.actors:0;
        return stale(s.value.target,std::uint32_t(actors>>32)) ||
               stale(s.value.source,std::uint32_t(actors));
    }
    void entry_hp(const Sample& sample){
        const auto& e=sample.value;
        if(!e.target || !e.time_us || !e.before || e.before>e.maximum) return;
        if(entries.size()>=256 && !entries.contains(sample.enemy_key)) return;
        auto& old=entries[sample.enemy_key];
        if(old.at && (old.actor!=e.target || old.identity.species!=sample.enemy.species ||
                      old.identity.level!=sample.enemy.level)) old.actor=0;
        else if(!old.at || e.time_us<old.at)
            old={e.target,e.time_us,e.before,e.maximum,sample.enemy,old.joined,old.join_at,old.exit_at,old.retired_id,old.previous_exit,old.retired,old.self_at};
    }
    bool confirm_self(const Sample& s,const SelfOrigin& proof){
        const auto& e=s.value;
        if(!have_opening || !opening.campaign || opening.campaign!=roster_campaign ||
           !proof.slot || s.actors!=proof.actors || e.target!=proof.actor ||
           e.time_us<proof.at || e.time_us-proof.at>1000000 || e.source ||
           e.result!=Result::damage || e.art!=proof.art || e.action || s.aura || roster.lookup(e.target) ||
           e.amount!=proof.amount || !e.before || e.before>e.maximum || e.floor) return false;
        if(e.art){
            if(e.flags!=has_art || e.before!=proof.before || e.maximum!=proof.maximum ||
               e.before<=e.amount || e.after!=e.before-e.amount) return false;
        } else if(opening.campaign!=2 || e.flags || e.amount!=e.maximum || e.after) return false;
        const auto key=std::uint32_t(s.actors>>32);
        auto it=entries.find(key);
        if(it==entries.end()) return false;
        auto& entry=it->second;
        if(!entry.joined || !entry.at || !entry.join_at || entry.at>proof.at ||
           entry.join_at>proof.at || entry.exit_at || entry.retired || entry.self_at ||
           entry.actor!=e.target || entry.maximum!=e.maximum || !battle.matches(key,entry.identity)) return false;
        if(!e.after) entry.self_at=e.time_us;
        return true;
    }
    void observed_hp(const ApplicationV1& e,bool self=false){
        if((e.flags&party_target) || e.result==Result::miss || !e.maximum || !e.time_us) return;
        if(first_hp.size()>=256 && !first_hp.contains(e.target)) return;
        auto& first=first_hp[e.target];
        const auto stamp=std::pair{e.time_us,e.sequence};
        if(!first.at || stamp<std::pair{first.at,first.sequence}){
            first.at=e.time_us; first.sequence=e.sequence;
            first.before=e.before; first.maximum=e.maximum;
        }
        const bool lethal=e.result==Result::damage && (self || (e.flags&party_source)) && e.before && !e.after;
        if((lethal || e.after) && stamp>first.last_change){
            first.last_change=stamp;
            first.lethal=lethal;
        }
    }
    bool opening_gap() const {
        // A first observed contact can establish a baseline even when
        // the optional join snapshot is absent or arrived too late.
        for(const auto& [actor,at]:omitted_hp){
            auto id=opponents.find(actor);
            if(id==opponents.end()) continue;
            auto hit=first_hp.find(id->second);
            if(hit!=first_hp.end() && at>=hit->second.at) return true;
        }
        std::set<std::uint64_t> actors;
        for(const auto& [key,entry]:entries){
            if(entry.self_at && (!battle.matches(key,entry.identity) || !battle.killed(key) ||
               entry.exit_at<entry.self_at || entry.exit_at-entry.self_at>1000000)) return true;
            if(!entry.at || !entry.joined) continue;
            // Contradictory snapshots for a confirmed key cannot be
            // resolved by whichever identity happened to arrive first.
            if(!entry.actor) return true;
            if(entry.previous_exit && entry.previous_exit>=(std::min)(entry.at,entry.join_at)) return true;
            if(!battle.matches(key,entry.identity)) continue;
            auto id=entry.retired_id;
            if(entry.retired && !id){
                if(battle.killed(key)) return true;
                continue;
            }
            if(!entry.retired){
                if(!actors.insert(entry.actor).second) return true;
                auto omitted=omitted_hp.find(entry.actor);
                if(omitted!=omitted_hp.end() && omitted->second>=entry.at) return true;
                auto found=opponents.find(entry.actor);
                if(found==opponents.end()){
                    if(battle.killed(key)) return true;
                    continue;
                }
                id=found->second;
            }
            auto hit=first_hp.find(id);
            if(battle.killed(key)!=(hit!=first_hp.end() && hit->second.lethal)) return true;
            if(hit==first_hp.end()) continue;
            const auto& first=hit->second;
            // A late join or a changed HP cap cannot prove a missing hit.
            if(first.at>=entry.at && first.maximum==entry.maximum &&
               first.before!=entry.before) return true;
        }
        return false;
    }
    std::unordered_map<std::uint64_t,std::uint64_t> opponents;
    std::uint64_t sequence{}, shield_sequence{}, dropped{};
    // A form's first indirect application can precede its first roster
    // notification. Reserve its sequence for same-tick ordering. Allow
    // one known, HP-contiguous follow-up before roster confirmation.
    // The follow-up is delivered immediately even if proof never arrives.
    ApplicationV1 pending_form{};
    unsigned remaining_members{}, pending_pilots{};
    bool followed{};
    bool follows_form(const ApplicationV1& e) const {
        if(followed || e.result!=Result::damage || !roster.lookup(e.source) ||
           roster.lookup(e.target) || e.time_us<pending_form.time_us ||
           e.time_us-pending_form.time_us>50000 || e.before!=pending_form.after ||
           e.maximum!=pending_form.maximum) return false;
        auto target=opponents.find(e.target);
        return target!=opponents.end() && target->second==pending_form.target;
    }
    template<class Sink>
    void abandon_form(Sink& sink) {
        if(!pending_form.source) return;
        pending_form={};
        flag(sink,Why::form_unconfirmed);
    }
    template<class Sink>
    void confirm_form(Sample& s,Sink& sink) {
        if(pending_form.source && s.value.source && form_id(s.member_id)){
            auto bit=1u<<(s.member_id-1);
            if(s.pilot_returned) pending_pilots&=~bit;
            else pending_pilots|=bit;
        }
        if(!pending_form.source || pending_form.source!=s.value.source){
            observe_form(s,sink);
            return;
        }
        const auto lead=s.member_id-form_base;
        // A slot replacement or roster shrink can remove a pilot between
        // the mode reads and the first observation of the form.
        unsigned present=0;
        for(const auto& member:roster.members)
            if(form_id(member.id)) present|=1u<<(member.id-1);
        if(!form_id(lead) || (((pending_pilots&present)>>((lead-1)&~1u))&3)!=3 ||
           s.value.time_us<pending_form.time_us ||
           s.value.time_us-pending_form.time_us>50000 || active_forms[(lead-1)/2]){
            abandon_form(sink);
            observe_form(s,sink);
            return;
        }
        auto hit=pending_form;
        pending_form={};
        s.value.time_us=hit.time_us;
        observe_form(s,sink);
        hit.source=s.member_id;
        hit.flags|=party_source;
        after_battle=false;
        observed_hp(hit);
        chains.contact(hit);
        sink.contact(hit);
    }

    template<class Sink>
    void process(Sample sample, Sink& sink) {
        auto& e = sample.value;
        if(sample.signal==Signal::join_hp){
            entry_hp(sample);
            replace_departed(sample.enemy_key,sink);
            return;
        }
        if((sample.signal==Signal::contact || sample.signal==Signal::effect ||
            sample.signal==Signal::reaction || sample.signal==Signal::status_mask) &&
           stale_opponent(sample)){ flag(sink,Why::stale_opponent); return; }
        if(sample.signal==Signal::status_mask){
            for(auto i=effects.lower_bound({e.target,0});i!=effects.end() && i->first.first==e.target;){
                const auto key=(i++)->first;
                if(key.second>=64 || !(sample.actors&(1ULL<<key.second)))
                    close_effect(key,e.time_us,sink);
            }
            return;
        }
        if(sample.signal==Signal::effect){
            if(!have_opening) return;
            const EffectKey key{e.target,sample.reaction_kind};
            close_effect(key,e.time_us,sink);
            const auto member=roster.lookup(e.source);
            if(!member || !e.art || !e.action || !e.target) return;
            const auto target=roster.lookup(e.target);
            if(effects.size()>=4096 || (!target && opponents.size()+retired_count>=65536)){
                flag(sink,Why::effect_limit); return;
            }
            const auto id=target?std::uint64_t(target):
                opponent_id(e.target);
            effects.emplace(key,EffectV1{1,sizeof(EffectV1),++effect_sequence,e.time_us,0,id,
                                        member,e.art,e.action,sample.reaction_kind,e.flags,0});
            return;
        }
        if(sample.signal==Signal::barrier){
            if constexpr(requires { sink.shield(ShieldV1{}); }){
                auto member=roster.lookup(e.target);
                if(member && have_opening) sink.shield(ShieldV1{1,sizeof(ShieldV1),++shield_sequence,e.time_us,
                                                               member,e.amount,e.before,e.after});
            }
            return;
        }
        if(sample.signal==Signal::target){
            auto member=roster.lookup(e.target);
            targets.observe(sample.enemy_key,e.target && !member?UINT32_MAX:member,e.time_us);
            return;
        }
        if(pending_form.source && sample.signal!=Signal::simulation){
            if(sample.signal==Signal::member){
                if(!remaining_members) abandon_form(sink);
                else --remaining_members;
            } else if(sample.signal==Signal::contact && follows_form(e)){
                followed=true;
            } else if(sample.signal!=Signal::roster_size && sample.signal!=Signal::bonus &&
                      sample.signal!=Signal::origin) abandon_form(sink);
        }
        switch (sample.signal) {
        case Signal::roster_size:
            if (sample.slot > roster.members.size()) { pending_form={}; flag(sink,Why::roster); return; }
            for (auto i = sample.slot; i < roster.members.size(); ++i) {
                if (!roster.members[i].actor) continue;
                roster.members[i] = {};
                sink.member(PartyV1{1,sizeof(PartyV1),i,0});
            }
            return;
        case Signal::member:
            {
                // A title-screen campaign switch can leave unused slots in
                // the HUD search range. Retire them before the first update
                // from the new world, even if slot zero did not change.
                const auto campaign=sample.mode.campaign;
                if(campaign && roster_campaign && campaign!=roster_campaign){
                    if(have_opening) flag(sink,Why::campaign_switch);
                    for(std::uint32_t i=0;i<roster.members.size();++i)
                        if(roster.members[i].actor) sink.member(PartyV1{1,sizeof(PartyV1),i,0});
                    roster={};
                }
                if(campaign) roster_campaign=campaign;
                filter_form(sample);
                if(sample.slot<roster.members.size()){
                    const auto& member=roster.members[sample.slot];
                    if(member.actor==e.source && member.id==sample.member_id && member.stats==sample.stats){
                        confirm_form(sample,sink);
                        return;
                    }
                }
                const auto old = roster.members;
                const bool valid=roster.update(sample.slot,e.source,sample.member_id,sample.stats);
                if(!valid) { pending_form={}; flag(sink,Why::roster); }
                for (std::uint32_t i=0; i<old.size(); ++i) {
                    const auto& entry=roster.members[i];
                    PartyV1 member{1,sizeof(PartyV1),i,entry.id};
                    if constexpr(requires { sink.member(member,entry.stats); }){
                        if(old[i].id!=entry.id || old[i].stats!=entry.stats)
                            sink.member(member,entry.stats);
                    } else if(old[i].id!=entry.id) sink.member(member);
                }
                if(valid) confirm_form(sample,sink);
            }
            return;
        case Signal::art_report:
            if constexpr (requires { sink.art_report(e.time_us,sample.member_id,e.art); }) {
                for (const auto& m:roster.members) {
                    if (m.id && m.id==sample.member_id) {
                        healing.report({m.actor,e.time_us,m.id,e.art});
                        sink.art_report(e.time_us,m.id,e.art);
                        break;
                    }
                }
            }
            return;
        case Signal::rescue_origin: take_self(sample.queue_slot); remember_rescue(sample); return;
        case Signal::level_origin:
            if(origin(sample.queue_slot).slot==sample.queue_slot) origin(sample.queue_slot)={};
            remember_level(sample);
            return;
        case Signal::self_origin: remember_self(sample); return;
        case Signal::unity_origin: take_self(sample.queue_slot); remember_unity(sample); return;
        case Signal::origin: take_self(sample.queue_slot); remember_origin(sample); return;
        case Signal::bonus: position(sample); return;
        case Signal::chain:
            chains.observe(sample.phase,e.time_us,e.amount);
            // Order selection confirms that the Chain Attack HUD is visible.
            // Intro alone is ambiguous on victory.
            if constexpr(requires { sink.chain_display(false); }){
                if(sample.phase==ChainPhase::selection) sink.chain_display(true);
                if(sample.phase==ChainPhase::resumed || sample.phase==ChainPhase::invalid)
                    sink.chain_display(false);
            }
            return;
        case Signal::begin:
            healing={};
            after_battle=false;
            if(have_opening) match_mode(sample.mode);
            else opening=sample.mode;
            have_opening=true;
            chains.begin(e.time_us);
            last_target_preview=0;
            targets.begin(chains.start());
            clock.begin(e.time_us,chains.start());
            sink.begin(e.time_us);
            return;
        case Signal::gap: self_origins={}; unity={}; effects.clear(); targets.gap(); opening={}; rescues={}; ordinary={}; clock.gap(); chains.gap(); origins={}; healing={}; bonuses={}; flag(sink,sample.slot && sample.slot<std::uint32_t(Why::count)?Why(sample.slot):Why::site_read); return;
        case Signal::join:
            after_battle=false;
            if(entries.size()<256 || entries.contains(sample.enemy_key)){
                auto& entry=entries[sample.enemy_key];
                entry.joined=true;
                if(!entry.join_at || e.time_us<entry.join_at) entry.join_at=e.time_us;
            }
            [[fallthrough]];
        case Signal::kill:
        case Signal::retreat:
            battle.observe(sample.signal,sample.enemy_key,sample.enemy);
            if(sample.signal==Signal::join){
                targets.join(sample.enemy_key,e.time_us);
                replace_departed(sample.enemy_key,sink);
            } else {
                targets.close(sample.enemy_key,e.time_us);
                auto it=entries.find(sample.enemy_key);
                if(it!=entries.end() && !it->second.exit_at){
                    auto& entry=it->second;
                    entry.exit_at=e.time_us;
                    // Reject a different keyed attacker even before its replacement
                    // snapshot arrives. The same enemy may still have pending hits.
                    if(entry.actor && entry.joined && battle.matches(sample.enemy_key,entry.identity))
                        replacements.try_emplace(entry.actor,Replacement{0,sample.enemy_key});
                }
            }
            return;
        case Signal::end: {
            match_mode(sample.mode);
            if(confirmed_unity && opening.campaign!=2){
                flag(sink,Why::unity_campaign);
                opening={};
            }
            confirmed_unity=false;
            if constexpr(requires { sink.battle_mode(opening); })
                if(have_opening && (opening.campaign || opening.difficulty))
                    sink.battle_mode(opening);
            while(!effects.empty()) close_effect(effects.begin()->first,e.time_us,sink);
            have_opening=false;
            opening={};
            if constexpr(requires { sink.enemies(EnemiesV1{}); })
                if(auto rosterData=battle.identities()) sink.enemies(*rosterData);
            if(opening_gap()) flag(sink,Why::opening_hp);
            entries.clear();
            first_hp.clear();
            omitted_hp.clear();
            const auto ending=battle.finish(sample.loss);
            after_battle=ending.consistent && ending.outcome!=Outcome::unknown;
            sink.ending(ending,sample.cancels);
            bool full{};
            const auto* timing=chains.finish(e.time_us,ending.outcome,&clock,&sample,&full);
            if constexpr(requires { sink.target_times(TargetTimesV1{}); }){
                TargetTimesV1 times;
                if(full && timing && ending.consistent && targets.finish(e.time_us,times,*timing)) sink.target_times(times);
            }
            targets={};
            bool sent=false;
            if constexpr(requires { sink.end(e.time_us,TimingV1{}); }){
                if(full){ sink.end(e.time_us,*timing); sent=true; }
            }
            if constexpr(requires { sink.end_chains(e.time_us,TimingV1{}); }){
                if(!sent && timing && timing->chain_count){
                    sink.end_chains(e.time_us,*timing);
                    sent=true;
                }
            }
            if(!sent) sink.end(e.time_us);
            rescues={};
            opponents.clear(); replacements.clear(); retired_count=0;
            active_forms={};
            ordinary={};
            self_origins={}; unity={}; origins={}; healing={};
            bonuses={};
            return;
        }
        case Signal::unchanged: {
            // The player HP routine confirmed no change. Only accept this
            // no-store path for a verified active form. Do not fabricate
            // a hit, miss, block, or prevented amount from the request.
            consume_position(sample);
            consume_origin(sample);
            const auto id=roster.lookup(e.target);
            const auto lead=id-form_base;
            if(!form_id(lead) || active_forms[(lead-1)/2]!=id || roster.lookup(e.source))
                flag(sink,Why::form_no_change);
            return;
        }
        case Signal::simulation:
            clock.observe(e.time_us,sample.step);
            if constexpr(requires { sink.live_timing(e.time_us,nullptr); }){
                if(have_opening){
                    TimingV1 live{};
                    const bool ok=chains.preview(e.time_us,live) && clock.preview(live);
                    sink.live_timing(e.time_us,ok?&live:nullptr);
                    if constexpr(requires { sink.live_targets(nullptr); }){
                        if(!ok){
                            if(last_target_preview) sink.live_targets(nullptr);
                            last_target_preview=0;
                        } else if(!last_target_preview || e.time_us-last_target_preview>=200000){
                            // Close open intervals only in the temporary snapshot.
                            auto clip=[&](auto& windows,unsigned& count){
                                if(count && windows[count-1].end==UINT64_MAX){
                                    if(windows[count-1].begin==e.time_us) --count;
                                    else windows[count-1].end=e.time_us;
                                }
                            };
                            clip(live.pauses,live.pause_count);
                            clip(live.chains,live.chain_count);
                            TargetTimesV1 times;
                            sink.live_targets(targets.finish(e.time_us,times,live)?&times:nullptr);
                            last_target_preview=e.time_us;
                        }
                    }
                }
            }
            return;
        case Signal::reaction: break;
        case Signal::contact: {
            const auto proof=take_self(sample.queue_slot);
            if(proof.member){
                if(!confirm_level(sample,proof)){ flag(sink,Why::level_refill); return; }
                if(e.before!=e.after){
                    // Preserve the HP transition with no player attribution.
                    e.sequence=++sequence;
                    e.flags=party_target;
                    e.source=0;
                    e.target=proof.member;
                    sink.contact(e);
                }
                return;
            }
            if(sample.self_damage){
                if(!confirm_self(sample,proof)){ flag(sink,Why::self_damage); return; }
                e.source=e.target=opponent_id(e.target);
                e.sequence=++sequence;
                observed_hp(e,true);
                sink.contact(e);
                return;
            }
            // A kill can trigger a level refill while other enemies remain.
            // Keep ordinary full-HP self heals, even with no action ID.
            if(sample.stats.level && e.result==Result::heal && battle.has_defeat()){
                for(const auto& m:roster.members)
                    if(m.actor==e.target && m.stats.level && sample.stats.level>m.stats.level){
                        // A partial store needs its matching level request.
                        if(e.before!=e.after) flag(sink,Why::level_partial);
                        return;
                    }
            }
            heal_origin(sample);
            const auto traits=consume_position(sample)|consume_origin(sample);
            if(e.result==Result::damage) e.flags|=traits;
            break;
        }
        default: flag(sink,Why::signal); return;
        }
        auto src = roster.lookup(e.source);
        const auto dst = roster.lookup(e.target);
        if(sample.signal==Signal::contact && !src && !dst && !e.source && !sample.aura){
            src=consume_unity(sample);
            if(src && !confirmed_unity){
                confirmed_unity=true;
                // Retain verified campaign context even on interrupted captures.
                if constexpr(requires { sink.battle_mode(opening); }){
                    BattleModeV2 mode{};
                    mode.campaign=2;
                    sink.battle_mode(mode);
                }
            }
        }
        if(sample.signal==Signal::contact && sample.aura){
            const auto pilot=aura_owner(sample.aura);
            if(!pilot || (src && src!=pilot)){
                if(have_opening || dst) flag(sink,Why::aura_owner);
                return;
            }
            src=pilot;
        }
        // Preserve enemy HP continuity without admitting bystanders. A
        // recovery between opponents can only reuse this encounter's IDs.
        const bool opponent_heal=!src && !dst && sample.signal==Signal::contact &&
            e.result==Result::heal && have_opening && !(e.flags&(party_source|party_target)) &&
            opponents.contains(e.source) && opponents.contains(e.target);
        if (!src && !dst && !opponent_heal) {
            if(sample.signal==Signal::contact && e.result==Result::damage &&
               (e.flags&indirect_damage) && !e.art && !e.action && e.time_us &&
               e.source && !opponents.contains(e.source) && opponents.contains(e.target)){
                pending_form=e;
                pending_form.sequence=++sequence;
                followed=false;
                pending_form.target=opponents.at(e.target);
                remaining_members=unsigned(roster.members.size());
                pending_pilots=0;
            } else if(sample.signal==Signal::contact && e.target && e.time_us &&
                      e.before!=e.after && e.maximum && e.before<=e.maximum && e.after<=e.maximum &&
                      (omitted_hp.size()<256 || omitted_hp.contains(e.target))){
                auto& at=omitted_hp[e.target];
                if(at<e.time_us) at=e.time_us;
            }
            return;
        }
        if (sample.signal==Signal::reaction && !src) return;
        if (sample.signal==Signal::contact && e.flags==revival && !e.source && dst) {
            // Automatic field revivals follow the end of a battle: a victory,
            // and also an escape or a defeat that left members down. They have
            // no helper and must not leave a gap pending for the next fight.
            if(after_battle) return;
            RescueV1 packet;
            const bool verified=recover_helpers(sample,packet);
            e.target=dst;
            e.flags|=party_target;
            e.sequence=++sequence;
            if constexpr(requires { sink.rescue(packet); }){
                if(verified){
                    packet.recovery=e;
                    sink.rescue(packet);
                    return;
                }
            }
            flag(sink,Why::revival);
            sink.contact(e);
            return;
        }
        if ((!e.source && !src) || !e.target) { flag(sink,Why::no_source); return; }
        auto resolve = [&](std::uint64_t actor,std::uint32_t member) -> std::uint64_t {
            if (member) return member;
            return opponent_id(actor);
        };
        if(sample.signal==Signal::contact && src && !dst && e.result==Result::damage &&
           e.action && e.art && e.before>e.after)
            healing.hit({e.source,e.time_us,src,e.art});
        e.source = resolve(e.source,src);
        e.target = resolve(e.target,dst);
        if (src) e.flags |= party_source;
        if (dst) e.flags |= party_target;
        e.sequence = ++sequence;
        if(sample.signal==Signal::reaction){
            if constexpr(requires { sink.reaction(e,sample.reaction_kind); })
                sink.reaction(e,sample.reaction_kind);
            return;
        }
        if(e.result!=Result::heal) after_battle=false;
        observed_hp(e);
        chains.contact(e);
        sink.contact(e);
    }
    template<std::size_t N, class Sink>
    void drain(Channel<N,Sample>& channel, Sink& sink) {
        Sample sample;
        std::uint64_t lost{};
        while (channel.take(sample,&lost)) {
            if (lost != dropped) { self_origins={}; unity={}; effects.clear(); targets.gap(); opening={}; rescues={}; pending_form={}; ordinary={}; clock.gap(); chains.gap(); origins={}; healing={}; bonuses={}; sink.loss(lost); dropped = lost; }
            process(sample,sink);
        }
    }
    template<std::size_t N, class Sink>
    void shutdown(Channel<N,Sample>& channel, Sink& sink, std::uint64_t when) {
        drain(channel,sink);
        if (channel.dropped() != dropped) {
            dropped = channel.dropped();
            sink.loss(dropped);
        }
        // An interrupted capture has no verified outcome.
        flag(sink,Why::shutdown);
        sink.end(when);
    }
};
}
