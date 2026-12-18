// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nxrt/hooks.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "nxrt/overlay.h"
#include "nxrt/play.h"
#include "nxrt/runtime.h"
#include "producer.hpp"
#include "portrait_layer.hpp"
#include "router.hpp"
#include "xc3_sites.hpp"
#include <filesystem>
#include <optional>
#include <string_view>

namespace combat::xc3 {
inline constexpr std::string_view supported_build="d93b70bcb9347c11c815f29b6f18bda0c4acbef1";
inline constexpr std::array sites{member,roster_size,marker,bonus,reaction,enqueue,attempt,resolve,returned,store,chain_orders,chain_results,simulation,rank_lookup,target_update,veil_before,veil_empty,veil_remaining,status_store,status_clear,status_insert,status_updated,join_hp,party_portrait};

struct GuestRead {
    template<std::size_t N>
    bool block(std::uint64_t base,int offset,std::array<std::uint8_t,N>& out) const noexcept {
        return (*this)(base,offset,out);
    }
    template<class T> bool operator()(std::uint64_t base,int offset,T& out) const noexcept {
        if (!base || (offset<0 && base<std::uint64_t(-std::int64_t(offset))) ||
            (offset>0 && base>UINT64_MAX-std::uint64_t(offset))) return false;
        const auto address=base+offset;
        using namespace nxrt::mem;
        const auto contains=[&](std::uint64_t begin,std::uint64_t size){
            return address>=begin && address-begin<=size-sizeof(T);
        };
        if (!contains(kMainBase,kRemoteBase-kMainBase) && !contains(kHeapBase,kHeapMax)
            && !contains(kStackBase,kStackSize) && !contains(kKernelBase,kKernelSize)
            && !contains(alias_base(),kAliasSize)) return false;
        if (!is_mapped(address,sizeof(T))) return false;
        std::memcpy(&out,reinterpret_cast<const void*>(address),sizeof(T));
        return true;
    }
};

// Control operations are serialized by the platform owner. A generation token
// prevents a callback retained by a prior hook table from entering a new session.
class Runtime {
    Channel<4096,Sample> queue;
    struct Consumer : Subscription {
        NameSnapshot snapshot;
        enum State { waiting, copying, ready, done };
        std::atomic<State> state{waiting};
        void capture(GuestRead& read){
            if(state.load(std::memory_order_relaxed)!=waiting || !wants_names()) return;
            State expected=waiting;
            if(!state.compare_exchange_strong(expected,copying)) return;
            state.store(snapshot.capture(nxrt::mem::kMainBase,read)?ready:done);
        }
        // Worker thread only. Say in the log why a battle will not count, since the
        // plug-in shows no reason: the first few of each kind, then at powers of two.
        static inline std::array<std::uint32_t,std::size_t(Why::count)> seen{};
        static inline std::uint32_t inside{},outside{};
        static inline bool fighting{};
        static void note(Why why,std::uint64_t lost) noexcept {
            try {
                const auto kind=std::size_t(why)<seen.size()?std::size_t(why):0;
                const auto n=++seen[kind];
                ++(fighting?inside:outside);
                if(n>8 && (n&(n-1))) return;
                if(why==Why::queue_loss)
                    NXLOG_W("combat","Iris: capture gap %s: %s (%llu events lost so far)",
                            fighting?"in a battle":"outside a battle",why_text(why),static_cast<unsigned long long>(lost));
                else
                    NXLOG_I("combat","Iris: capture gap %s: %s (reason %u, %u so far)",
                            fighting?"in a battle":"outside a battle",why_text(why),unsigned(why),n);
            } catch (...) {}
        }
        void begin(std::uint64_t at){ fighting=true; Subscription::begin(at); }
        void ending(EndingV1 b,std::uint32_t cancels=UINT32_MAX){
            static constexpr const char* names[]{"outcome not known","victory","defeat","escape"};
            const auto outcome=std::size_t(b.outcome)<4?std::size_t(b.outcome):0;
            if(inside || outside)
                NXLOG_I("combat","Iris: battle ended (%s, %u enemies joined, %u defeated, %u left): incomplete, %u capture gaps in it and %u before it",
                        names[outcome],b.joined,b.defeated,b.returned,inside,outside);
            else
                NXLOG_I("combat","Iris: battle ended (%s, %u enemies joined, %u defeated, %u left): no capture gap from the host",
                        names[outcome],b.joined,b.defeated,b.returned);
            fighting=false; inside=outside=0;
            Subscription::ending(b,cancels);
        }
        void tick(std::uint64_t at){
            if(state.load()==ready){
                names(snapshot.decode());
                state.store(done);
            }
            Subscription::tick(at);
        }
    } plugin;
    PortraitLayer faces;
    Router router{plugin};
    Pump<Consumer> pump{queue,plugin};
    std::array<std::uint32_t,sites.size()> ids{};
    static inline std::atomic<Runtime*> current{};
    static inline std::atomic<unsigned> readers{};
    static inline std::atomic<std::uintptr_t> next_id{1};
    const std::uintptr_t generation=next_id.fetch_add(1);
    struct Access {
        Runtime* ptr;
        Access(){ readers.fetch_add(1); ptr=current.load(); }
        ~Access(){ readers.fetch_sub(1); }
    };
    std::atomic<bool> exiting{};
    static void prepare_exit() noexcept {
        Access guard;
        if (auto self=guard.ptr) {
            self->exiting.store(true);
            self->pump.finish_until(std::chrono::steady_clock::now()+std::chrono::seconds(1));
        }
    }
    static void sample(Ctx* ctx,std::uint64_t address,void* token) {
        Access guard;
        auto self=guard.ptr;
        if (!self || self->exiting.load(std::memory_order_relaxed) || self->generation!=reinterpret_cast<std::uintptr_t>(token)) return;
        if(address-nxrt::mem::kMainBase==party_portrait){
            select_portrait(ctx->x,self->faces);
            return;
        }
        static thread_local std::optional<Producer<4096>> producer;
        static thread_local std::uintptr_t seen{};
        if (seen!=self->generation) {
            producer.emplace(self->queue);
            seen=self->generation;
        }
        GuestRead read;
        if(address-nxrt::mem::kMainBase==member) self->plugin.capture(read);
        observe(std::uint32_t(address-nxrt::mem::kMainBase),ctx->x,read,*producer);
    }
    static void render(const nxrt::gfx::HudCanvas& hud) {
        Access guard;
        if (!guard.ptr) return;
        if (nxrt::play::overlay_blocks_game()) {
            if (guard.ptr->router.captured.load()) guard.ptr->router.issue(Command::close);
            return;
        }
        guard.ptr->faces.draw(hud,guard.ptr->plugin,timestamp(),nxrt::play::create_hud_texture_bc7);
    }
public:
    Controls& controls() { return router.controls; }
    bool start(std::string_view build,const std::filesystem::path& package,
               const std::filesystem::path& directory,bool hud=true, const SettingsV1* settings=nullptr,
               const std::filesystem::path& portrait_root={}) {
        if (build!=supported_build || current.load() || !package.is_absolute() ||
            !directory.is_absolute() || !plugin.open(package.c_str(),directory.c_str(),"IrisOpenV1")) return false;
        plugin.note_gap=Consumer::note;
        if ((settings && !plugin.configure(*settings)) || !pump.start()) { plugin.close(); return false; }
        current.store(this);
        for (std::size_t i=0;i<sites.size();++i) {
            ids[i]=nxrt::hook_add_inline(nxrt::mem::kMainBase+sites[i],sample,reinterpret_cast<void*>(generation));
            if (!ids[i]) { stop(); return false; }
        }
        nxrt::set_process_exit_hook(prepare_exit);
        attached=hud;
        if (attached) {
            if(plugin.supports_portraits()) faces.start(portrait_root);
            nxrt::play::set_hud_input(event);
            nxrt::play::set_hud_callback(render);
        }
        return true;
    }
    void stop() {
        Runtime* expected=this;
        if (!current.compare_exchange_strong(expected,nullptr)) return;
        nxrt::set_process_exit_hook(nullptr);
        if (attached) {
            nxrt::play::set_hud_input(nullptr);
            nxrt::play::set_hud_callback({});
        }
        for (auto id:ids) if (id) nxrt::hook_remove(id);
        while (readers.load()) std::this_thread::yield();
        faces.stop();
        pump.stop();
        plugin.close();
    }
    ~Runtime(){ stop(); }
    static nxrt::play::HudReply event(const nxrt::input::Event& e,bool other_menu) {
        using Reply=nxrt::play::HudReply;
        Access guard;
        if(!guard.ptr) return Reply::pass;
        auto& router=guard.ptr->router;
        const bool prior=router.captured.load();
        const bool consumed=router.handle(e,other_menu);
        if(!prior && router.captured.load()) return Reply::acquired_focus;
        return consumed ? Reply::consumed : Reply::pass;
    }
    static std::uint32_t game_buttons(std::uint32_t id,std::uint32_t buttons){
        if(!buttons || !current.load()) return buttons;
        Access guard;
        return guard.ptr?guard.ptr->router.mapped_buttons(id,buttons):buttons;
    }
    static bool blocks_game() {
        if (!current.load()) return false;
        Access guard;
        return guard.ptr && guard.ptr->router.captured.load();
    }
private:
    bool attached{};
};
}
