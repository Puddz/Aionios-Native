// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstring>
#include <bit>
#include "adapter.hpp"

namespace combat::xc3 {
// 3.0.0 active registry slots used by the game's table lookup. Never
// retain guest pointers. Only fixed-size name keys and text enter the worker.
struct NameSnapshot {
    std::array<std::uint16_t,44> keys{};
    std::array<std::uint8_t,430> rows{};
    std::array<std::uint8_t,512> strings{};
    unsigned length{};

    template<class Read> bool capture(std::uint64_t main,Read& read) {
        std::uint64_t groups{},actors{},names{};
        if(!read(main,0x1ae7940,groups)) return false;
        auto table=[&](int group,int index,unsigned hash,unsigned count,unsigned stride,
                       unsigned rows_at,unsigned strings_at,std::uint64_t& base) {
            std::uint64_t owner{},tables{},first{},end{};
            std::uint32_t id{},field{};
            std::array<std::uint32_t,12> h{};
            if(!read(groups,group*16,owner) || !owner || !read(groups,group*16+8,tables) ||
               !read(tables,0,first) || !read(tables,8,end) || end<first ||
               end-first<std::uint64_t(index+1)*16 || (end-first)%16 ||
               !read(first,index*16,id) || id!=hash || !read(first,index*16+8,base) ||
               !read(base,0,h) || h[0]!=0x54414442 || h[1]!=0x3004 || h[3]!=count ||
               h[4]!=1 || h[6]!=48 || h[8]!=rows_at || h[9]!=stride || h[10]!=strings_at ||
               h[11]<22 || !read(base,strings_at+1,id) || id!=hash) return false;
            std::array<std::uint8_t,3> column{};
            if(!read(base,count==44?51:54,column)) return false;
            if(count==44)
                return h[2]==99 && column==std::array<std::uint8_t,3>{13,13,0} &&
                        read(base,strings_at+13,field) && field==0x25efa387;
            length=h[11];
            return h[2]==3 && column==std::array<std::uint8_t,3>{7,17,0} && length<=strings.size() &&
                   read(base,strings_at+17,field) && field==0xdbaf43f0;
        };
        if(!table(8,8,0xa36067cf,44,215,697,10157,actors) ||
           !table(15,23,0xba34c46e,43,10,401,831,names) ||
           !read(names,401,rows)) return false;
        for(int i=0;i<44;++i)
            if(!read(actors,697+i*215+4,keys[i])) return false;
        unsigned at=0;
        for(;at+8<=length;at+=8){
            std::uint64_t word{};
            if(!read(names,831+at,word)) return false;
            std::memcpy(strings.data()+at,&word,8);
        }
        for(;at<length;++at) if(!read(names,831+at,strings[at])) return false;
        return true;
    }
    MemberNamesV1 decode() const {
        MemberNamesV1 out;
        if(length>strings.size()) return out;
        for(unsigned i=0;i<keys.size();++i){
            const auto key=keys[i];
            if(!key || key>43) continue;
            std::uint32_t offset{};
            std::memcpy(&offset,rows.data()+(key-1)*10+6,4);
            if(offset<21 || offset>=length || (offset!=21 && strings[offset-1])) continue;
            unsigned n=0;
            auto& name=out.labels[i];
            while(n<name.size() && offset+n<length && strings[offset+n]) ++n;
            if(!n || n>=name.size() || offset+n>=length) continue;
            std::memcpy(name.data(),strings.data()+offset,n);
        }
        return out;
    }
};

// 3.0.0 only. The embedding runtime must verify the build before registration.
inline constexpr std::uint32_t roster_size = 0xd04a48;
inline constexpr std::uint32_t status_updated=0x21f4fc;
inline constexpr std::uint32_t status_store=0x220b00,status_clear=0x21f678,status_insert=0x220e30;
inline constexpr std::uint32_t veil_before=0x224078,veil_empty=0x224088,veil_remaining=0x2240bc;
inline constexpr std::uint32_t target_update = 0x22b8d8;
inline constexpr std::uint32_t rank_lookup = 0x1e0688;
inline constexpr std::uint32_t member = 0x1e0750;
inline constexpr std::uint32_t marker = 0x387ba0;
inline constexpr std::uint32_t join_hp = 0x259188;
// Party status pane immediately after the portrait resolver returns.
// W20 identifies the party member and W0 is the selected atlas cell.
inline constexpr std::uint32_t party_portrait = 0x92c6d4;
template<class Registers,class Layer>
void select_portrait(const Registers& x,Layer& layer) noexcept {
    layer.select(std::uint32_t(x[20]),std::uint32_t(x[0]));
}
inline constexpr std::uint32_t reaction = 0x1d265c;
inline constexpr std::uint32_t bonus = 0x232778;
inline constexpr std::uint32_t enqueue = 0x233fdc;
inline constexpr std::uint32_t attempt = 0x1f755c;
inline constexpr std::uint32_t resolve = 0x1f7918;
inline constexpr std::uint32_t returned = 0x1f791c;
inline constexpr std::uint32_t store = 0x347444;
inline constexpr std::uint32_t simulation = 0x1b6ae8;
inline constexpr std::uint32_t chain_orders = 0x9c96c8;
inline constexpr std::uint32_t chain_results = 0x9c9f04;

// The 3.0.0 rescue loop enumerates each helper before queuing a single
// recovery. Check the entire call chain and the recipient's table entry.
// A different recovery path supplies no attribution.
template<class Reader>
bool rescue_list(std::uint64_t fp,std::uint64_t base,Reader& read,
                 std::uint64_t& target,RescueActors& result){
    std::uint64_t frames[4]{};
    constexpr std::uint32_t callers[]{0x230f20,0x1f2efc,0x1eed00,0x2164c4};
    for(unsigned i=0;i<4;++i){
        std::uint64_t lr{};
        if(!fp || !read(fp,8,lr) || lr!=base+callers[i]) return false;
        frames[i]=fp;
        if(i<3 && (!read(frames[i],0,fp) || fp<=frames[i])) return false;
    }
    // Saved x26 and x25 are the actor table and count. The inner HP
    // calculation preserves the list in x22 and the wrapper saves x21.
    std::uint64_t table{},list{},count{},recipient{},copy{};
    std::uint8_t n{},slot{};
    if(!read(frames[1],32,table) || !table || !read(frames[1],40,count) ||
       !count || count>result.helpers.size() ||
       !read(frames[2],16,list) || !list || !read(list,13,n) || count!=n ||
       !read(frames[3],16,recipient) || !recipient || !read(list,4,slot) ||
       !read(table,32*slot,copy) || copy!=recipient ||
       !read(recipient,56,target) || !target) return false;
    for(unsigned i=0;i<count;++i){
        auto& actor=result.helpers[i];
        std::uint64_t component{};
        if(!read(list,5+i,slot) || !read(table,32*slot,component) || !component ||
           !read(component,56,actor) || !actor || actor==target) return false;
        for(unsigned j=0;j<i;++j) if(actor==result.helpers[j]) return false;
    }
    result.count=std::uint32_t(count);
    return true;
}

// 3.0.0 Aspar Egg hatch. The effect dispatcher's saved component is
// the request target, and its saved Art header identifies the effect.
// A null source and a lethal amount alone cannot establish this origin.
inline constexpr std::uint32_t hatch_flags=0x02806000;
template<class Reader>
bool hatch_request(std::uint64_t fp,std::uint64_t base,Reader& read,std::uint64_t keys,
                   std::uint32_t amount,std::uint64_t& actor){
    std::uint64_t wrapper{},effect{},lr{},header{},component{},source{},target{};
    std::uint32_t art{},action{},damage{},key{},species{};
    std::uint8_t kind{};
    return fp && fp<=UINT64_MAX-0x190 &&
           read(fp,8,lr) && lr==base+0x230f20 &&
           read(fp,0,wrapper) && wrapper==fp+0x100 &&
           read(wrapper,8,lr) && lr==base+0x1f1dd8 &&
           read(wrapper,0,effect) && effect==wrapper+0x90 &&
           read(effect,8,lr) && lr==base+0x1f09d8 &&
           read(wrapper,0x38,header) && header && read(header,0,art) && (art&0x1fff)==2181 &&
           read(wrapper,0x58,component) && component &&
           read(wrapper,0x60,source) && !source &&
           read(wrapper,0x68,target) && target==component &&
           read(wrapper,0x78,action) && !action &&
           read(wrapper,0x7c,damage) && damage==amount &&
           read(wrapper,0x84,kind) && kind==35 &&
           read(component,0xd0,key) && key && keys==(std::uint64_t(key)<<32) &&
           read(component,0xd8,species) && species==4718 &&
           read(component,0x38,actor) && actor;
}

// The Art 165 cost uses effect 0x129 (max HP) at +1ebaac. Its sibling
// at +1eba88 uses current HP and shares the queue flags and request kind.
inline constexpr std::uint32_t art_cost_flags=0x02004000;
template<class Reader>
bool art_cost_request(std::uint64_t fp,std::uint64_t base,Reader& read,std::uint64_t keys,
                      std::uint32_t amount,std::uint64_t& actor,
                      std::uint32_t& before,std::uint32_t& maximum){
    std::uint64_t p{},g{},h{},i{},lr{},header{},component{},source{},target{},saved{};
    std::uint32_t art{},action{},damage{},key{},factor{},raw{};
    std::uint8_t kind{};
    if(!fp || fp>UINT64_MAX-0x320 ||
       !read(fp,8,lr) || lr!=base+0x230f20 ||
       !read(fp,0,p) || p!=fp+0x100 || !read(p,8,lr) || lr!=base+0x1ebb34 ||
       !read(p,0,g) || g!=p+0x120 || !read(g,8,lr) || lr!=base+0x1e99c4 ||
       !read(g,0,h) || h!=g+0x70 || !read(h,8,lr) || lr!=base+0x1e96b0 ||
       !read(h,0,i) || i!=h+0x80 || !read(i,8,lr) || lr!=base+0x1df038 ||
       !read(p,0x10,header) || !header || !read(header,0,art) || (art&0x1fff)!=165 ||
       !read(p,0x58,component) || !component ||
       !read(g,-0x50,source) || source || !read(g,-0x48,target) || target!=component ||
       !read(g,-0x38,action) || action || !read(g,-0x34,damage) || damage!=amount ||
       !read(g,-0x2c,kind) || kind!=21 ||
       !read(component,0xd0,key) || !key || keys!=(std::uint64_t(key)<<32) ||
       !read(component,0x38,actor) || !actor || !read(g,-0x68,saved) || saved!=actor ||
       !read(actor,0x1af0+20,before) || before<2 ||
       !read(actor,0x1af0+152,maximum) || before>maximum ||
       !read(p,-8,factor) || factor!=0x3e4ccccc || !read(p,0x48,raw)) return false;
    // Match the game's single-precision multiply and truncation before
    // the one-HP clamp. Integer division by five rounds differently.
    return raw==std::uint32_t(float(maximum)*std::bit_cast<float>(factor)) &&
           amount==(raw<before ? raw : before-1);
}

// The 3.0.0 level change callback enqueues a request for the entire
// new HP cap. Another hit can land before that request is applied.
template<class Reader>
bool level_request(std::uint64_t fp,std::uint64_t parent,std::uint64_t base,Reader& read,
                   std::uint64_t keys,std::uint32_t amount,std::uint64_t& actor){
    std::uint64_t lr{},outer{},component{},source{},target{};
    std::uint32_t action{},damage{},key{};
    std::uint8_t kind{};
    return fp && fp<=UINT64_MAX-0x1a0 && parent==fp+0x100 &&
           read(fp,8,lr) && lr==base+0x230f20 &&
           read(parent,0,outer) && outer==parent+0x90 &&
           read(outer,8,lr) && lr==base+0x1bb3c4 &&
           read(parent,0x58,component) && component &&
           read(parent,0x60,source) && source==component &&
           read(parent,0x68,target) && target==component &&
           read(parent,0x78,action) && !action &&
           read(parent,0x7c,damage) && damage==amount &&
           read(parent,0x84,kind) && kind==9 &&
           read(component,0xd0,key) && key && keys==((std::uint64_t(key)<<32)|key) &&
           read(component,0x38,actor) && actor;
}

// The group recovery loop calls the queue wrapper once per downed
// recipient. Its saved x19 is the initiating component, x22 the recipient.
// Check the dispatch path and the exact queued target, never an HP ratio.
template<class Reader>
bool group_rescue(std::uint64_t fp,std::uint64_t base,Reader& read,std::uint64_t keys,
                  std::uint64_t& target,RescueActors& result){
    std::uint64_t wrapper{},group{},lr{},source{},recipient{},actor{};
    std::uint32_t key{};
    if(!fp || !read(fp,8,lr) || lr!=base+0x230f20 ||
       !read(fp,0,wrapper) || wrapper<=fp || !read(wrapper,8,lr) || lr!=base+0x1db510 ||
       !read(wrapper,0,group) || group<=wrapper || !read(group,8,lr) || lr!=base+0x234bd4 ||
       !read(wrapper,0x58,source) || !source || !read(wrapper,0x40,recipient) || !recipient ||
       !read(recipient,0xd0,key) || !key || keys!=(std::uint64_t(key)<<32) ||
       !read(source,56,actor) || !actor || !read(recipient,56,target) || !target || target==actor)
        return false;
    result.count=1;
    result.helpers[0]=actor;
    return true;
}

// Read-only 3.0.0 world state. The UI uses +0x366270 for difficulty
// and +0x914c2c to select Normal, Easy or Hard. Never take the game lock.
// Skip settings being written and require agreement at both boundaries.
template<class Reader>
BattleModeV2 battle_mode(std::uint64_t base,Reader& read,bool campaign_only=false){
    BattleModeV2 mode{};
    std::uint64_t root{},p{},q{},r{},world{},list{},key{},options{},check{};
    std::uint32_t flags{},index{},lock{},word{},again{};
    if(!read(base,0x1b286d8,root) || !root || !read(root,0,p) || !p ||
       !read(p,8,q) || !q || !read(q,0,r) || !r || !read(r,0x678,world) ||
       !world || !read(world,0x190,flags)) return mode;
    mode.campaign=1+((flags>>24)&1);
    if(campaign_only){
        if(!read(r,0x678,check) || check!=world || !read(base,0x1b286d8,check) || check!=root)
            return {};
        return mode;
    }
    // Map getter at +37b360 uses +f93220 and a signed word at +0x10.
    // Supported map table has rows 1..110.
    std::uint32_t map{};
    if(read(world,0xb8,map) && map>=1 && map<=110) mode.map=map;
    if(read(world,0x198,list) && list && read(base,0x1acff48,key) && key &&
       read(key,0,index) && index==4 && read(list,32,options) && options &&
       read(options,0xf320,lock) && !lock && read(options,0x3b70,word) &&
       read(options,0xf320,lock) && !lock && read(options,0x3b70,again) &&
       word==again && read(list,32,check) && check==options){
        constexpr std::uint32_t ids[]{2,1,3,0};
        mode.difficulty=ids[(word>>20)&3];
    }
    if(!read(r,0x678,check) || check!=world || !read(base,0x1b286d8,check) || check!=root)
        return {};
    return mode;
}

// Same active-class record as the rank getter. Read only public loadout
// fields, twice, and discard unstable snapshots without affecting combat.
template<class Reader>
Equipped loadout(std::uint64_t base,std::uint64_t owner,std::uint32_t id,
                 std::uint32_t job,Reader& read){
    if(!owner || !id || id>44 || !job || job>44) return {};
    std::uint64_t root{},world{},list{},options{},key{},check{};
    std::uint32_t index{},lock{},who{};
    std::uint8_t selected{};
    if(!read(owner,0,root)||!root||!read(root,0x678,world)||!world||
       !read(world,0x198,list)||!list||!read(base,0x1acff48,key)||!key||
       !read(key,0,index)||index!=4||!read(list,32,options)||!options||
       !read(options,0xf320,lock)||lock) return {};
    const int pc=0xf398+int(id-1)*0x3100;
    const int row=pc+int(job-1)*0xc0;
    auto matches=[&]{
        return read(options,pc,who)&&who==id&&read(options,pc+8,selected)&&selected==job;
    };
    auto sample=[&](Equipped& e){
        // One checked contiguous read per snapshot. GuestRead verifies every
        // page of the range. Only the decoded public fields enter the queue.
        constexpr int first_byte=0x28;
        std::array<std::uint8_t,0xc3-first_byte> bytes{};
        if constexpr(requires { read.block(options,row+first_byte,bytes); }){
            if(!read.block(options,row+first_byte,bytes)) return false;
        }
        auto field=[&](int offset,auto& value){
            if constexpr(requires { read.block(options,row+first_byte,bytes); }){
                if(offset<first_byte || std::size_t(offset-first_byte)+sizeof(value)>bytes.size()) return false;
                std::memcpy(&value,bytes.data()+(offset-first_byte),sizeof(value));
                return true;
            } else return read(options,row+offset,value);
        };
        for(int i=0;i<7;++i){
            auto& art=e.arts[i];
            auto& skill=e.skills[i];
            if(!field(0x28+i*4,art)||!field(0x44+i*6,skill)) return false;
            if(art>957) art=0;
            if(skill>423) skill=0;
        }
        for(int i=0;i<3;++i){
            auto& accessory=e.accessories[i];
            std::uint8_t type{};
            if(!field(0x7a+i*6,accessory)||!field(0x7e+i*6,type)) return false;
            if(type!=5 || accessory>890) accessory=0;
            // The six main characters store zero-based gem families,
            // independent of the highest crafted rank. Heroes use another layout.
            if(id<=6){
                std::uint8_t family{};
                if(!field(0xc0+i,family)) return false;
                if(family<20) e.gems[i]=std::uint16_t(family+1);
            } else if(id>=7 && id<=35){
                // Hero slots contain ranked gem IDs. Check the owner before
                // interpreting this variant, then normalise to the same family.
                std::uint32_t character{};
                std::uint16_t gem{};
                if(!field(0xb0,character) || character!=id ||
                   !field(0xb4+2*i,gem)) return false;
                if(gem>=12001 && gem<=12200) e.gems[i]=std::uint16_t(1+(gem-12001)/10);
            }
        }
        return true;
    };
    Equipped first{},second{};
    if(matches() && sample(first) && sample(second) && first==second && matches() &&
       read(options,0xf320,lock) && !lock && read(list,32,check) && check==options &&
       read(root,0x678,check) && check==world && read(owner,0,check) && check==root) return first;
    return {};
}

// A reader is supplied by the runtime so fixtures can exercise the adapter
// without live guest pointers. Each read must succeed or the event is a gap.
template<class Reader, class Sink>
void observe(std::uint32_t site, const std::uint64_t* x, Reader& read, Sink& sink,
             std::uint64_t main_base = 0x7100000000ULL) {
    if(site==status_updated){
        // Interlink can replace the entire list without the removal routine.
        // Check the presence bitmap after timer updates and removals.
        std::uint64_t bits{};
        if(x[19] && read(x[19],0x1466,bits))
            sink.status_mask(x[19],bits&((1ULL<<54)-1));
        else sink.gap();
        return;
    }
    if(site==status_clear){
        // Removal has cleared the presence bit. The old slot may already
        // contain another status after compaction.
        sink.effect(x[22],std::uint32_t(x[21]));
        return;
    }
    if(site==status_insert){
        std::uint32_t header{};
        if(x[1] && read(x[1],0,header)) sink.effect(x[0],header&1023);
        return;
    }
    if(site==status_store){
        // A fresh slot does not yet have its final source. Here the timer,
        // source and strength have all been committed, including refreshes.
        const auto status=std::uint32_t(x[19]);
        if(!status || status>53 || !x[22]) return;
        std::uint64_t parent{},caller{},component{},actor{},event{},record{};
        std::uint32_t header{},action{};
        std::uint16_t index{},art{};
        if(x[8] && read(x[8],-32,header) && (header&1023)==status && ((header>>10)&15)<2 &&
           std::uint32_t(x[20])<190 && ((header>>18)&255)==std::uint32_t(x[20]) &&
           read(x[29],8,caller) &&
           (caller==main_base+0x1f7f68 || caller==main_base+0x1f8074 ||
            caller==main_base+0x1f8180 || caller==main_base+0x1f8288) &&
           read(x[29],0,parent) && parent && read(parent,-40,component) && component &&
           read(component,0x164,index) && index==std::uint32_t(x[20]) &&
           read(component,56,actor) && actor && read(x[29],0x48,event) && event &&
           read(event,48,action) && action && read(event,40,record) && record &&
           read(record,0,art) && (art&8191)){
            sink.effect(x[22],status,actor,1+((header>>10)&15),art&8191,action);
        } else sink.effect(x[22],status);
        return;
    }
    if(site==veil_before || site==veil_empty || site==veil_remaining){
        // The first barrier pool absorbs up to the request. Require the
        // committed balance and the actual remainder passed on to HP
        // resolution. Neither shield expiration nor a miss uses this path.
        std::uint32_t header{},balance{};
        const bool valid=x[8] && x[20] && read(x[8],0,header) && (header&1023)==4 &&
                         read(x[8],8,balance);
        if(site==veil_before){
            sink.barrier_request(x[20],x[8],std::uint32_t(x[19]),
                                 valid && balance==std::uint32_t(x[9])?balance:0);
        } else sink.barrier_store(x[20],x[8],std::uint32_t(x[19]),valid?balance:UINT32_MAX);
        return;
    }
    if(site==join_hp){
        // +259130 prepares the type 3 marker. The enemy status getter
        // (+22e1c0) just returned its mirror, updated by +22c69c.
        // Keep this optional snapshot separate from the actual join.
        const auto actor=x[19],status=x[0];
        if(!actor || actor>UINT64_MAX-0x1af0 || status!=actor+0x1af0) return;
        std::uint64_t component{},owner{};
        std::uint8_t flags{};
        std::uint32_t key{},hp{},maximum{};
        EnemyV1 enemy{};
        if(read(actor,0x88,component) && component &&
           read(component,0x38,owner) && owner==actor &&
           read(component,0x186,flags) && (flags&0x80) &&
           read(component,0xd0,key) && key==std::uint32_t(x[23]) &&
           read(component,0xd8,enemy.species) && enemy.species==std::uint32_t(x[24]) &&
           enemy.species && enemy.species<=65535 &&
           read(status,8,enemy.level) && enemy.level && enemy.level<=255 &&
           read(status,0x14,hp) && hp && read(status,0x98,maximum) && hp<=maximum)
            sink.join_hp(key,enemy,actor,hp,maximum);
        return;
    }
    if(site==target_update){
        // Target selection is committed at +22b86c. The adjacent field
        // (+1ae6) is a different candidate. Resolve the chosen component
        // by the same bounded index as +2134b0, not by its attack victim.
        const auto enemy=x[19];
        std::uint64_t component{},owner{},holder{},manager{},selected{},actor{};
        std::uint32_t key{};
        std::uint16_t slot{},again{};
        if(!enemy || !read(enemy,0x88,component) || !component ||
           !read(component,56,owner) || owner!=enemy || !read(component,0xd0,key)) return;
        bool known=read(enemy,0x1ae4,slot);
        if(known && slot!=0xffff){
            known=slot<190 && read(main_base,0x1ace1e0,holder) && holder &&
                read(holder,0,manager) && manager &&
                read(manager,0xa0+32*slot,selected) && selected &&
                read(selected,56,actor) && actor && read(enemy,0x1ae4,again) && again==slot;
        }
        sink.target(key,known?actor:UINT64_MAX);
        return;
    }
    if(site==simulation){
        // Battle update before the game applies its delta at +1b7824.
        // A failed optional clock read invalidates timing only.
        SimulationStep step{};
        std::uint64_t table{},manager{};
        std::uint32_t now{},delta{};
        std::uint8_t phase{};
        if(read(x[0],0x53c,step.engaged) && read(x[0],0x4c4,now) &&
           read(x[1],8,delta) && read(main_base,0x1acc910,table) && table &&
           read(table,0,manager) && manager && read(manager,0x127,phase)){
            step.seconds=std::bit_cast<float>(now);
            step.delta=std::bit_cast<float>(delta);
            step.phase=phase;
        }
        sink.simulation(step);
        return;
    }
    if (site == chain_orders || site == chain_results) {
        std::uint32_t kind{},total{};
        if(!read(x[1],8,kind)){ sink.chain(ChainPhase::invalid); return; }
        if(site==chain_orders){
            if(kind==11) sink.chain(ChainPhase::intro);
            if(kind==0) sink.chain(ChainPhase::selection);
            if(kind==3) sink.chain(ChainPhase::resumed);
        } else if(kind==8){
            if(read(x[1],12,total)) sink.chain(ChainPhase::result,total);
            else sink.chain(ChainPhase::invalid);
        } else if(kind==9) sink.chain(ChainPhase::dismissal);
        return;
    }
    if (site == enqueue) {
        // x8 is the destination immediately after the last queue slot store.
        // Check both the effect dispatcher and its status timer caller.
        if(!x[8]) return;
        std::uint64_t parent{},caller{},actors{};
        std::uint32_t flags{},amount{};
        if(!read(x[8],90,flags)){ sink.self_origin(x[8]); return; }
        if(flags==hatch_flags || flags==art_cost_flags){
            std::uint64_t actor{},record{};
            std::uint32_t action{},before{},maximum{};
            if(read(x[8],32,actors) && read(x[8],40,record) && !record &&
               read(x[8],48,action) && !action && read(x[8],52,amount) && amount){
                if(flags==hatch_flags && hatch_request(x[29],main_base,read,actors,amount,actor))
                    return sink.self_origin(x[8],actors,actor,amount);
                if(flags==art_cost_flags &&
                   art_cost_request(x[29],main_base,read,actors,amount,actor,before,maximum))
                    return sink.self_origin(x[8],actors,actor,amount,165,before,maximum);
            }
            sink.self_origin(x[8]);
            return;
        }
        // FR Unity impact has a target key but no individual owner or Art.
        // Match the primary request at +243138, including both manager
        // slots. A nearby launch or the most recent attacker is not proof.
        if(!flags){
            std::uint64_t record{},object{},cell{},manager{},partners[2]{};
            std::uint32_t action{},request{},damage{};
            std::uint8_t kind{};
            if(!x[29] || !x[22] || !read(x[29],8,caller) || caller!=main_base+0x230f20 ||
               !read(x[29],0,parent) || parent!=x[29]+0x100 ||
               !read(parent,8,caller) || caller!=main_base+0x24313c ||
               !read(parent,0x58,object) || !object ||
               !read(parent,0x28,cell) || cell!=x[22] || !read(cell,0,manager) || !manager ||
               !read(parent,0xf4,kind) || kind!=29 ||
               !read(parent,0xe8,request) || !read(parent,0xec,damage) ||
               !read(x[8],32,actors) || !actors || std::uint32_t(actors) ||
               !read(x[8],40,record) || record || !read(x[8],48,action) || !action ||
               action!=request || !read(x[8],52,amount) || !amount || amount!=damage) return;
            for(unsigned i=0;i<2;++i){
                std::uint8_t index{};
                std::uint16_t actual{};
                std::uint64_t component{};
                if(!read(object,0x3d+i,index) || index>=0xbe ||
                   !read(manager,0xa0+32*index,component) || !component ||
                   !read(component,0x164,actual) || actual!=index ||
                   !read(component,56,partners[i]) || !partners[i]) return;
            }
            if(partners[0]!=partners[1])
                sink.unity_origin(x[8],actors,action,amount,partners[0],partners[1]);
            return;
        }
        if(flags==0x8007 || flags==0x8003){
            std::uint64_t recipient{};
            RescueActors helpers{};
            if(read(x[8],32,actors) && actors && read(x[8],52,amount) && amount &&
               (flags==0x8003 ? group_rescue(x[29],main_base,read,actors,recipient,helpers) :
                                rescue_list(x[29],main_base,read,recipient,helpers)))
                sink.rescue_origin(x[8],actors,amount,recipient,helpers);
            else sink.rescue_origin(x[8],0,0,0,{});
            return;
        }
        // Deferred effects and field ticks copy a secondary Art ID from
        // request +32 to queue +64. It carries no action identity.
        if(flags==1){
            std::uint32_t tag{},action{};
            std::uint64_t record{};
            const bool have_caller=x[29] && read(x[29],0,parent) && parent && read(parent,8,caller);
            if(have_caller && caller==main_base+0x1e54ec){
                std::uint64_t actor{};
                if(read(x[8],64,tag) && !tag && read(x[8],40,record) && !record &&
                   read(x[8],48,action) && !action && read(x[8],32,actors) &&
                   read(x[8],52,amount) && amount &&
                   level_request(x[29],parent,main_base,read,actors,amount,actor))
                    sink.level_origin(x[8],actors,actor,amount);
                else sink.level_origin(x[8]);
                return;
            }
            std::uint64_t wrapper{};
            if(have_caller && (caller==main_base+0x2306ac || caller==main_base+0x2512b8) &&
               read(x[8],64,tag) && tag && tag<=0x1fff &&
               read(x[8],40,record) && !record && read(x[8],48,action) && !action &&
               read(x[29],8,wrapper) && wrapper==main_base+0x230f20 &&
               read(x[8],32,actors) && actors && read(x[8],52,amount) && amount)
                sink.origin(x[8],actors,amount,tag,caller==main_base+0x2512b8);
            else sink.origin(x[8],0,0);
            return;
        }
        if(flags!=0x4010000) return;
        if(read(x[29],8,caller) && caller==main_base+0x230f20 &&
           read(x[29],0,parent) && read(parent,8,caller) && caller==main_base+0x21f274 &&
           read(x[8],32,actors) && actors && read(x[8],52,amount) && amount)
            sink.origin(x[8],actors,amount);
        else sink.origin(x[8],0,0);
        return;
    }
    if (site == reaction) {
        // The target has just stored its new reaction. Only the hit handler
        // has this frame layout and a verified source and Art record.
        const auto state=std::uint32_t(x[24]);
        if(state<3 || state>8 || !x[21]) return;
        std::uint64_t caller{},event{},record{},source{},target{};
        std::uint32_t action{},argument{};
        std::uint16_t art{};
        std::uint8_t applied{},kind{};
        if(!read(x[29],8,caller) || caller!=main_base+0x1f7d14) return;
        if(!read(x[29],72,event) || !read(x[29],-8,argument) ||
           !read(x[19],0x1e5,applied) || !read(event,73,kind) ||
           !read(event,48,action) || applied!=state || kind!=state || action!=argument ||
           !read(event,40,record) || !record || !read(record,0,art) ||
           !read(x[21],56,source) || !read(x[19],56,target)) return;
        if(source && target && (art&0x1fff))
            sink.reaction(source,target,art&0x1fff,action,state-2);
        return;
    }
    if (site == bonus) {
        // The effect evaluator has just returned. Match its rank-specific
        // effect to the directional family before other bonuses are merged.
        std::uint16_t effect{},art{};
        std::uint32_t action{},traits{};
        std::uint64_t actors{};
        std::uint8_t applied{};
        if(read(x[31],0x9c,effect) && effect>=27 && effect<=29 &&
           read(x[31],0xa8,applied) && applied<=1 && read(x[26],32,actors) &&
           read(x[26],48,action) && read(x[22],0,art))
            traits=has_positional|(applied ? positional : 0u);
        sink.position(actors,action,art&0x1fff,traits);
        return;
    }
    if (site == roster_size) {
        // Shared lookup. Only read the count from the HUD membership search.
        std::uint64_t caller{};
        if (!read(x[29],8,caller)) { sink.gap(); return; }
        if (caller == main_base + 0x1e0270) sink.roster_size(std::uint32_t(x[0]));
        return;
    }
    if (site == returned) {
        sink.returned(x[24],std::int32_t(x[25]),std::uint32_t(x[0])==0);
        return;
    }
    if (site == marker) {
        std::uint32_t type{};
        if (!read(x[1],8,type)) { sink.gap(); return; }
        if (type == 0) sink.marker(type,battle_mode(main_base,read));
        if (type == 2) {
            // A party Art report can have no HP applications at all.
            std::uint32_t group{},actor{},art{};
            if (!read(x[1],20,group)) { sink.gap(); return; }
            if (group>1) return;
            if (!read(x[1],12,art) || !read(x[1],24,actor)) { sink.gap(); return; }
            if (group==1) actor=form_id(actor);
            if (art && actor) sink.art_report(actor,art);
            return;
        }
        if (type == 1) {
            std::uint8_t loss{};
            if (!read(x[1],112,loss)) { sink.gap(); sink.marker(type); return; }
            // The game snapshots its cancel counter at battle end.
            // This includes no attribution to individual actors or Arts.
            std::uint32_t count{};
            std::uint32_t bits{};
            const float seconds=read(x[1],12,bits)?std::bit_cast<float>(bits):-1.f;
            // +1c4d24 increments the count passed at +258eb0. An absent
            // counter cannot distinguish no chains from missing observations.
            std::uint32_t chains{};
            if(!read(x[1],24,chains)) chains=UINT32_MAX;
            sink.finish(loss,read(x[1],48,count) ? count : UINT32_MAX,
                        battle_mode(main_base,read),seconds,chains);
        }
        if (type == 3 || type == 5 || type == 6) {
            std::uint32_t key{};
            if (!read(x[1],12,key)) { sink.gap(); return; }
            EnemyV1 enemy{};
            // Join payload: transient key, field enemy table ID, rolled level.
            // Missing optional metadata does not invalidate a valid join.
            if(type==3 && (!read(x[1],16,enemy.species) || !read(x[1],20,enemy.level) ||
               !enemy.species || !enemy.level || enemy.species>65535 || enemy.level>255))
                enemy={};
            sink.enemy(type,key,enemy);
        }
        return;
    }
    if(site==rank_lookup){
        // +372e80 receives the character and currently equipped class.
        const auto job=std::uint32_t(x[2]);
        sink.equipped_class(std::uint32_t(x[23]),x[20],std::uint32_t(x[1]),
                            job>=1 && job<=44 ? job : 0u,
                            loadout(main_base,x[0],std::uint32_t(x[1]),job,read));
        return;
    }
    if (site == member) {
        std::uint32_t id{};
        if (!read(x[22],0,id)) { sink.gap(); return; }
        // The HUD writes zero in the ordinary ID field specifically for
        // interlinked actors. Its backing record keeps the lead pilot ID.
        if(!id && x[20]){
            std::uint8_t state{};
            std::uint32_t lead{};
            if(read(x[19],0x189,state) && (state&0x20) && read(x[19],0xd8,lead))
                id=form_id(lead);
        }
        // Pilots remain in the roster during interlink. Observe their return
        // explicitly rather than timing out a form between attacks.
        std::uint8_t mode{},state{};
        bool normal=false;
        if(form_id(id) && x[20]){
            // Missing mode data cannot confirm an earlier form contact.
            // Invalidate that candidate before publishing the known ID.
            if(!read(x[19],0x18a,mode) || ((mode&3)==1 && !read(x[19],0x18d,state)))
                sink.gap();
            else normal=(mode&3)==1 && !(state&0x30);
        }
        // The status object's level is copied to the party HUD before
        // this HP read. Keep it optional and omit form aliases.
        PartyStats stats{};
        std::uint32_t level{},hud_level{};
        if(id && id<form_base && x[20] && read(x[0],8,level) &&
           level && level<=255 && read(x[22],0x3c,hud_level) && hud_level==level)
            stats.level=level;
        std::uint32_t role{};
        if(id && id<form_base && x[20] && read(x[22],0x38,role) && role>=1 && role<=3)
            stats.role=role;
        sink.member(std::uint32_t(x[23]),x[20],id,normal,stats,
                    battle_mode(main_base,read,true).campaign);
        return;
    }
    if (site == store) {
        if (!sink.waiting()) return;
        std::uint32_t before{}, maximum{}, floor{};
        if (!read(x[0],20,before) || !read(x[0],152,maximum) || !read(x[0],24,floor)) {
            sink.gap(); return;
        }
        // Read the level only for a full-cap request that ends at the cap.
        // The worker needs independent origin evidence for a partial fill.
        std::uint32_t level{};
        if(!floor && before && before<=maximum && x[8]==maximum &&
           std::int32_t(x[1])>0 && x[1]==maximum &&
           (!read(x[0],8,level) || level>255)) level=0;
        sink.write(x[20],std::int32_t(x[1]),before,std::uint32_t(x[8]),maximum,floor,level);
        return;
    }
    if (site != attempt && site != resolve) return;
    const bool miss = site == attempt;
    std::uint64_t component{}, target{}, owner{}, record{};
    std::uint32_t action{}, flags{};
    std::uint16_t art{};
    if (miss) {
        if (std::uint32_t(x[22])) return;
        if (!read(x[21],90,flags)) { sink.gap(); return; }
        // Bit 3 branches to the failed attack path. Bit 4 selects the
        // target's evasion effects (272, 397, 398) before HP resolution.
        // A zero amount alone does not establish a miss.
        if ((flags & 0x18) != 0x18) return;
        component = x[0];
        if (!read(x[19],56,target)) { sink.gap(); return; }
    } else {
        target = x[24];
        if (!read(x[29],-40,component)) { sink.gap(); return; }
    }
    if ((component && !read(component,56,owner)) || !read(x[21],48,action) ||
        !read(x[21],40,record) || (record && !read(record,0,art))) {
        sink.gap(); return;
    }
    const auto delta=miss ? 0 : std::int32_t(x[1]);
    // The critical damage multiplier sets bit 10 on both resolution paths.
    // No flag read means unavailable, never an assumed noncritical hit.
    std::uint32_t traits{};
    std::uint64_t slot{};
    // 3.0.0 queues source-free recoveries after a KO, including partial HP.
    // Require the matching zero-to-positive HP store before exposing it.
    if(delta>0 && !component && !record && !action && read(x[21],90,flags) && (flags==0x8007 || flags==0x8003)){
        traits|=revival;
        slot=x[21];
    }
    std::uint32_t heal_art{};
    if(delta>0 && owner && !record && !action && !slot &&
       read(x[21],90,flags) && flags==1){
        std::uint32_t tag{};
        if(read(x[21],64,tag)){
            if(tag && tag<=0x1fff){
                slot=x[21];
                heal_art=tag;
            } else if(!tag && owner==target){
                std::uint64_t keys{};
                std::uint32_t amount{},key{};
                if(read(x[21],32,keys) && read(component,0xd0,key) && key &&
                   keys==((std::uint64_t(key)<<32)|key) &&
                   read(x[21],52,amount) && amount==std::uint32_t(delta)){
                    sink.level_contact(target,delta,keys,x[21]);
                    return;
                }
            }
        }
    }
    // The reversal path sets bit 6 at +0x5e and swaps actor keys
    // (+0x232a08..+0x232a68). The retained attack record describes
    // the other actor. Keep the HP application, never their Art or use.
    std::uint8_t direction{};
    const bool direct=delta<0 && record && (art&0x1fff);
    const bool direction_known=direct && read(x[21],94,direction);
    if(direct && (!direction_known || (direction&0x40))){
        const auto reversed=direction_known && (direction&0x40);
        const bool returns_delta=x[8]==main_base+0x227100;
        sink.contact(owner,target,0,0,delta,false,
                     reversed?(indirect_damage|has_periodic):0u,0,0,returns_delta);
        return;
    }
    if(delta<0 && read(x[21],90,flags)) {
        if(!component && !record && !action && (flags==hatch_flags || flags==art_cost_flags)){
            std::uint64_t keys{};
            std::uint32_t amount{};
            if(target && read(x[21],32,keys) && keys && !std::uint32_t(keys) &&
               read(x[21],52,amount) && amount==0u-std::uint32_t(delta)){
                sink.self_contact(target,delta,keys,x[21],flags==art_cost_flags?165u:0u);
                return;
            }
        }
        if(!component && !record && action && !flags) slot=x[21];
        // The separate effect queue emits these non-Art damage signatures.
        // Several effects share the same bits. They cannot identify a DoT.
        if(!record && !action &&
           (flags==0x4000 || flags==0x10000000 || flags==0x4010000))
            traits|=indirect_damage;
        if((traits&indirect_damage) && flags==0x4010000) slot=x[21];
        else if((traits&indirect_damage) || (record && (art&0x1fff)))
            traits|=has_periodic;
        // The guard path calls the guard-efficiency multiplier at
        // +0x2323d8 and sets bit 8. Bit 9 also requires deflection.
        // Only classify direct Art records, including auto attacks.
        if(record && (art&0x1fff))
            traits|=has_block|((flags&0x100) ? blocked : 0u);
        traits|=has_critical|((flags&0x400) ? critical : 0u);
        // The same action byte feeds bit 22 and the Fusion Arts bonus.
        // Only classify landed Art damage with a usable action identity.
        if(action && (art&0x1fff))
            traits|=has_fusion|((flags&0x400000) ? fusion : 0u);
    }
    // The auto-attack damage and critical-rate checks both require
    // category zero. A missing record never indicates an auto-attack.
    std::uint16_t category{};
    if(delta<0 && record && (art&0x1fff) && read(record,1,category))
        traits|=has_auto_attack|((category&0x780) ? 0u : auto_attack);
    std::uint64_t actors{};
    if((slot || ((miss || delta<0) && art)) && !read(x[21],32,actors)) actors=0;
    // This specific virtual method returns signed HP after minus before
    // in w0. x24 and w25 retain the target and request across the call.
    const bool returns_delta=!miss && x[8]==main_base+0x227100;
    // +1ee240 tests the summon flag before interpreting the character
    // field as a Fusion Art actor index. Ordinary members reuse these IDs.
    std::uint8_t state{};
    std::uint32_t aura{};
    if(component && owner && (miss || delta<0) && read(component,0x189,state) && (state&0x40)){
        std::uint64_t again{};
        if((state&0x20) || !read(component,0xd8,aura) || aura<7 || aura>13 ||
           !read(component,56,again) || again!=owner) aura=UINT32_MAX;
    }
    sink.contact(owner,target,art & 0x1fff,action,delta,miss,traits,actors,slot,returns_delta,heal_art,aura);
}
}
