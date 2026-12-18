// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "subscriber.hpp"
#include "canvas.hpp"
#include "input.hpp"
#include "settings.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace combat {
// Load only an explicitly enabled package using an absolute path. The owner
// must stop the pump before unloading, and must never start it in DllMain.
class Subscription {
    HMODULE library{};
    SubscriberV1 api{};
    MemberNamesFnV1 names_fn{};
    DrawV1 render{};
    DrawV2 render2{};
    DrawV3 render3{};
    InputFnV1 control{};
    ArtReportFnV1 report{};
    ReactionFnV1 reaction_fn{};
    ChainDisplayFnV1 chain_display_fn{};
    RescueFnV1 rescue_fn{};
    InterlinkFnV1 link_fn{};
    TargetTimesFnV1 target_fn{},live_target_fn{};
    EffectFnV1 effect_fn{};
    ShieldFnV1 shield_fn{};
    EnemiesFnV1 enemies_fn{};
    PartyFnV2 party_fn{};
    PartyFnV3 party_v3{};
    BattleModeFnV1 mode_fn{};
    BattleModeFnV2 mode_v2{};
    LiveTimingFnV1 preview_fn{};
    TimedEndFnV1 timed_end_fn{},chain_end_fn{};
    std::uint32_t allowed_flags=base_flags;
    void send(const MessageV1& event) noexcept {
        if (api.receive && api.receive(api.state,&event)!=1) ++errors;
    }
public:
    std::uint64_t errors{};
    // Host diagnostics. Called on the worker for every gap, before delivery.
    void (*note_gap)(Why,std::uint64_t) noexcept=nullptr;
    Subscription()=default;
    Subscription(const Subscription&)=delete;
    ~Subscription(){ close(); }
    bool open(const wchar_t* path,const wchar_t* data,const char* symbol) {
        if (library || !path || !data || !symbol) return false;
        library=LoadLibraryExW(path,nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library) return false;
        auto init=reinterpret_cast<OpenV1>(GetProcAddress(library,symbol));
        if (init && init(data,&api)==1 && api.version==1 && api.size==sizeof(api) &&
            api.state && api.receive && api.destroy) {
            auto supported=reinterpret_cast<ApplicationFlagsV1>(GetProcAddress(library,"ModApplicationFlagsV1"));
            const auto flags=supported?supported():0u;
            if((flags&critical_flags)==critical_flags) allowed_flags|=critical_flags;
            if((flags&positional_flags)==positional_flags) allowed_flags|=positional_flags;
            if((flags&fusion_flags)==fusion_flags) allowed_flags|=fusion_flags;
            if((flags&auto_flags)==auto_flags) allowed_flags|=auto_flags;
            if((flags&block_flags)==block_flags) allowed_flags|=block_flags;
            allowed_flags|=flags&(indirect_damage|revival);
            if((flags&(periodic_flags|indirect_damage))==(periodic_flags|indirect_damage))
                allowed_flags|=periodic_flags;
            rescue_fn=reinterpret_cast<RescueFnV1>(GetProcAddress(library,"ModRescueV1"));
            chain_display_fn=reinterpret_cast<ChainDisplayFnV1>(GetProcAddress(library,"ModChainDisplayV1"));
            chain_end_fn=reinterpret_cast<TimedEndFnV1>(GetProcAddress(library,"ModChainEndV1"));
            preview_fn=reinterpret_cast<LiveTimingFnV1>(GetProcAddress(library,"ModLiveTimingV1"));
            timed_end_fn=reinterpret_cast<TimedEndFnV1>(GetProcAddress(library,"ModTimedEndV1"));
            party_v3=reinterpret_cast<PartyFnV3>(GetProcAddress(library,"ModPartyV3"));
            party_fn=reinterpret_cast<PartyFnV2>(GetProcAddress(library,"ModPartyV2"));
            mode_v2=reinterpret_cast<BattleModeFnV2>(GetProcAddress(library,"ModBattleModeV2"));
            mode_fn=reinterpret_cast<BattleModeFnV1>(GetProcAddress(library,"ModBattleModeV1"));
            live_target_fn=reinterpret_cast<TargetTimesFnV1>(GetProcAddress(library,"ModLiveTargetsV1"));
            target_fn=reinterpret_cast<TargetTimesFnV1>(GetProcAddress(library,"ModTargetTimesV1"));
            effect_fn=reinterpret_cast<EffectFnV1>(GetProcAddress(library,"ModEffectV1"));
            shield_fn=reinterpret_cast<ShieldFnV1>(GetProcAddress(library,"ModShieldV1"));
            enemies_fn=reinterpret_cast<EnemiesFnV1>(GetProcAddress(library,"ModEnemiesV1"));
            link_fn=reinterpret_cast<InterlinkFnV1>(GetProcAddress(library,"ModInterlinkV1"));
            reaction_fn=reinterpret_cast<ReactionFnV1>(GetProcAddress(library,"ModReactionV1"));
            report=reinterpret_cast<ArtReportFnV1>(GetProcAddress(library,"ModArtReportV1"));
            control=reinterpret_cast<InputFnV1>(GetProcAddress(library,"ModInputV1"));
            names_fn=reinterpret_cast<MemberNamesFnV1>(GetProcAddress(library,"ModMemberNamesV1"));
            render3=reinterpret_cast<DrawV3>(GetProcAddress(library,"ModDrawV3"));
            render2=reinterpret_cast<DrawV2>(GetProcAddress(library,"ModDrawV2"));
            render=reinterpret_cast<DrawV1>(GetProcAddress(library,"ModDrawV1"));
            return true;
        }
        api={};
        close();
        return false;
    }
    bool configure(const SettingsV1& settings) const {
        if (!library) return false;
        auto fn=reinterpret_cast<ConfigureV1>(GetProcAddress(library,"ModSettingsV1"));
        return !fn || fn(api.state,&settings)==1;
    }
    bool input(Command command,float x=0,float y=0) const {
        InputV1 e;
        e.command=command; e.x=x; e.y=y;
        return control && control(api.state,&e)==1;
    }
    bool wants_names() const { return names_fn!=nullptr; }
    bool names(const MemberNamesV1& value) const {
        return names_fn && names_fn(api.state,&value)==1;
    }
    bool supports_portraits() const { return render3 || render2; }
    bool draw(const CanvasV3& c) const {
        return render3 ? render3(api.state,&c)==1 : draw(c.base);
    }
    bool draw(const CanvasV2& c) const {
        return render2 ? render2(api.state,&c)==1 : draw(c.base);
    }
    bool draw(const CanvasV1& c) const { return render && render(api.state,&c)==1; }
    void tick(std::uint64_t t){ MessageV1 m; m.topic=Topic::tick; m.value=t; send(m); }
    void close() {
        allowed_flags=base_flags;
        names_fn=nullptr;
        report=nullptr;
        reaction_fn=nullptr;
        chain_display_fn=nullptr;
        rescue_fn=nullptr;
        link_fn=nullptr;
        live_target_fn=nullptr;
        target_fn=nullptr;
        effect_fn=nullptr;
        shield_fn=nullptr;
        enemies_fn=nullptr;
        party_fn=nullptr;
        party_v3=nullptr;
        mode_v2=nullptr;
        mode_fn=nullptr;
        preview_fn=nullptr;
        timed_end_fn=chain_end_fn=nullptr;
        control=nullptr;
        render3=nullptr;
        render2=nullptr;
        render=nullptr;
        if (api.destroy) api.destroy(api.state);
        api={};
        if (library) FreeLibrary(library);
        library=nullptr;
    }
    void battle_mode(const BattleModeV2& event){
        if(mode_v2){
            if(mode_v2(api.state,&event)!=1) ++errors;
        } else if(mode_fn){
            BattleModeV1 legacy{};
            legacy.campaign=event.campaign;
            legacy.difficulty=event.difficulty;
            if(mode_fn(api.state,&legacy)!=1) ++errors;
        }
    }
    void live_targets(const TargetTimesV1* event){
        if(live_target_fn && live_target_fn(api.state,event)!=1) ++errors;
    }
    void target_times(const TargetTimesV1& event){
        if(target_fn && target_fn(api.state,&event)!=1) ++errors;
    }
    void effect(const EffectV1& event){
        if(effect_fn && effect_fn(api.state,&event)!=1){ ++errors; gap(Why::subscriber); }
    }
    void shield(const ShieldV1& event){
        if(shield_fn && shield_fn(api.state,&event)!=1){ ++errors; gap(Why::subscriber); }
    }
    void enemies(const EnemiesV1& event){
        if(enemies_fn && enemies_fn(api.state,&event)!=1) ++errors;
    }
    void interlink(std::uint64_t at,std::uint32_t form,bool active){
        InterlinkV1 event;
        event.time_us=at;
        event.form=form;
        event.active=active;
        if(link_fn && link_fn(api.state,&event)!=1) ++errors;
    }
    void reaction(const ApplicationV1& e,std::uint32_t kind){
        ReactionV1 event;
        event.sequence=e.sequence;
        event.time_us=e.time_us;
        event.target=e.target;
        event.member=std::uint32_t(e.source);
        event.art=e.art;
        event.action=e.action;
        event.kind=kind;
        if(reaction_fn && reaction_fn(api.state,&event)!=1) ++errors;
    }
    void art_report(std::uint64_t time,std::uint32_t member,std::uint32_t art){
        ArtReportV1 event;
        event.time_us=time; event.member=member; event.art=art;
        if (report && report(api.state,&event)!=1) ++errors;
    }
    void begin(std::uint64_t time){ MessageV1 m; m.topic=Topic::begin; m.value=time; send(m); }
    void end(std::uint64_t time){ MessageV1 m; m.topic=Topic::end; m.value=time; send(m); }
    void chain_display(bool visible) {
        if(chain_display_fn && chain_display_fn(api.state,visible?1u:0u)!=1) ++errors;
    }
    void live_timing(std::uint64_t at,const TimingV1* preview){
        if(preview_fn && preview_fn(api.state,at,preview)!=1) ++errors;
    }
    void end_chains(std::uint64_t time,const TimingV1& timing){
        if(!chain_end_fn) { end(time); return; }
        if(chain_end_fn(api.state,time,&timing)!=1) ++errors;
    }
    void end(std::uint64_t time,const TimingV1& timing){
        if(!timed_end_fn) { end(time); return; }
        if(timed_end_fn(api.state,time,&timing)!=1) ++errors;
    }
    // The reason rides in the value field, which older plug-ins ignore.
    void gap(Why why=Why::unknown){
        if(note_gap) note_gap(why,0);
        MessageV1 m; m.topic=Topic::gap; m.value=std::uint64_t(why); send(m);
    }
    void loss(std::uint64_t count){
        if(note_gap) note_gap(Why::queue_loss,count);
        MessageV1 m; m.topic=Topic::loss; m.value=count; send(m);
    }
    void member(PartyV1 p,PartyStats stats={}){
        if(party_v3){
            PartyV3 value{3,sizeof(PartyV3),p.slot,p.member_id,stats.level,stats.job,stats.role,stats.equipped};
            if(party_v3(api.state,&value)!=1){ ++errors; gap(Why::subscriber); }
            return;
        }
        if(party_fn){
            PartyV2 value{2,sizeof(PartyV2),p.slot,p.member_id,stats.level,stats.job,stats.role};
            if(party_fn(api.state,&value)!=1){ ++errors; gap(Why::subscriber); }
            return;
        }
        MessageV1 m; m.topic=Topic::party; m.party=p; m.value=stats.pack(); send(m);
    }
    void rescue(const RescueV1& event){
        if(!rescue_fn){gap(Why::revival); contact(event.recovery); return;}
        if(rescue_fn(api.state,&event)!=1){++errors; gap(Why::subscriber);}
    }
    void contact(const ApplicationV1& e){
        MessageV1 m;
        if((e.flags&revival) && !(allowed_flags&revival)) return;
        m.topic=Topic::application;
        m.application=e;
        m.application.flags&=allowed_flags;
        send(m);
    }
    void ending(EndingV1 b,std::uint32_t cancels=UINT32_MAX){
        MessageV1 m;
        m.topic=Topic::ending;
        m.ending=b;
        if(cancels!=UINT32_MAX) m.value=std::uint64_t(cancels)+1;
        send(m);
    }
};
}
