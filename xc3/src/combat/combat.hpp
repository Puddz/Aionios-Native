// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <array>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace combat {
// Optional presentation metadata. Index zero represents member 1. Empty
// entries use the mod's fallback. UTF-8 strings include a terminating zero.
struct MemberNamesV1 {
    std::uint32_t version=1,size=sizeof(MemberNamesV1);
    std::array<std::array<char,32>,64> labels{};
};
static_assert(sizeof(MemberNamesV1)==2056);
using MemberNamesFnV1=int (*)(void*,const MemberNamesV1*) noexcept;

// The host translates guest identities into ephemeral actor IDs before delivery.
// One sequence per application. A use can span multiple targets and timestamps.
// Party IDs above the native 16-bit range distinguish an interlinked form
// from its lead pilot. These remain below the encounter-local enemy range.
inline constexpr std::uint32_t form_base=0x10000;
constexpr std::uint32_t form_id(std::uint32_t lead){
    return lead>=1 && lead<=6 ? form_base+lead : 0;
}
// A confirmed Unity finisher belongs to the pair exactly once. The row
// is neither a new roster member nor credit for either individual.
inline constexpr std::uint32_t unity_base=0x20000;
constexpr std::uint32_t unity_id(unsigned a,unsigned b){
    if(a<36 || a>41 || b<36 || b>41 || a==b) return 0;
    return unity_base + (a<b ? a*256+b : b*256+a);
}
constexpr std::pair<unsigned,unsigned> unity_pair(std::uint64_t id){
    const unsigned a=(id>>8)&255, b=id&255;
    if(id && id==unity_id(a,b)) return {a,b};
    return {};
}
enum class Result : std::uint32_t { damage = 1, heal = 2, miss = 3 };
enum Flags : std::uint32_t { party_source = 1, party_target = 2, has_art = 4, has_action = 8,
    has_critical = 16, critical = 32, has_positional = 64, positional = 128,
    has_auto_attack = 256, auto_attack = 512, has_fusion = 1024, fusion = 2048,
    indirect_damage = 4096, has_periodic = 8192, periodic = 16384, revival = 32768,
    has_block = 65536, blocked = 131072 };
inline constexpr std::uint32_t base_flags=party_source|party_target|has_art|has_action;
inline constexpr std::uint32_t critical_flags=has_critical|critical;
inline constexpr std::uint32_t positional_flags=has_positional|positional;
inline constexpr std::uint32_t auto_flags=has_auto_attack|auto_attack;
inline constexpr std::uint32_t fusion_flags=has_fusion|fusion;
inline constexpr std::uint32_t block_flags=has_block|blocked;
inline constexpr std::uint32_t periodic_flags=has_periodic|periodic;
using ApplicationFlagsV1=std::uint32_t (*)() noexcept;
enum class Outcome : std::uint32_t { unknown, victory, defeat, escape };
// Why a capture was marked unreliable. Diagnostic only: it goes to the log and
// rides along in the gap message, and no subscriber may depend on a value.
enum class Why : std::uint32_t {
    unknown, site_read, no_store, store_mismatch, no_change, queue_loss, stale_opponent,
    effect_order, effect_limit, form_unconfirmed, roster, campaign_switch, unity_campaign,
    opening_hp, form_no_change, level_refill, self_damage, level_partial, aura_owner,
    revival, no_source, signal, shutdown, subscriber, count
};
constexpr const char* why_text(Why why){
    switch(why){
    case Why::site_read: return "a hooked site could not read its event";
    case Why::no_store: return "an HP request was followed by another before its HP store";
    case Why::store_mismatch: return "an HP store did not match its request";
    case Why::no_change: return "an HP request returned with no store";
    case Why::queue_loss: return "the event queue was full";
    case Why::stale_opponent: return "an event named an enemy that had already left";
    case Why::effect_order: return "a status ended before it began";
    case Why::effect_limit: return "too many open statuses or opponents";
    case Why::form_unconfirmed: return "an Ouroboros hit was not confirmed by the roster";
    case Why::roster: return "an invalid party roster update";
    case Why::campaign_switch: return "the campaign changed during a battle";
    case Why::unity_campaign: return "a Unity hit outside Future Redeemed";
    case Why::opening_hp: return "an enemy's HP at the end did not add up (hits by others, or a missed hit)";
    case Why::form_no_change: return "a hit changed no HP on a target that is not an active Ouroboros";
    case Why::level_refill: return "a full HP refill by the game did not match its request";
    case Why::self_damage: return "enemy self-damage did not match its request";
    case Why::level_partial: return "a level-up refill without its request";
    case Why::aura_owner: return "a summon hit without a known owner";
    case Why::revival: return "a party member was revived and the helpers could not be verified";
    case Why::no_source: return "an HP change without a source or target";
    case Why::signal: return "an unknown event";
    case Why::shutdown: return "the capture was interrupted";
    case Why::subscriber: return "the plug-in rejected an event";
    default: return "unknown";
    }
}
// Encounter participants in first-join order. An index here is not an
// application target ID. Distinct enemies can share a species and level.
struct EnemyV1 { std::uint32_t species{},level{}; };
// Optional context delivered once before the end of an encounter. Zero
// denotes an unavailable field. IDs are stable within the supported game.
struct BattleModeV1 {
    std::uint32_t version=1,size=sizeof(BattleModeV1),campaign{},difficulty{};
};
using BattleModeFnV1=int (*)(void*,const BattleModeV1*) noexcept;
static_assert(sizeof(BattleModeV1)==16);
// Map is a region-level ID, never a landmark or coordinates.
struct BattleModeV2 {
    std::uint32_t version=2,size=sizeof(BattleModeV2),campaign{},difficulty{},map{};
};
using BattleModeFnV2=int (*)(void*,const BattleModeV2*) noexcept;
static_assert(sizeof(BattleModeV2)==20);

struct TargetTimesV1 {
    struct Entry { std::uint32_t member{},reserved{}; std::uint64_t duration{}; };
    std::uint32_t version=1,size=sizeof(TargetTimesV1),count{},reserved{};
    std::uint64_t start{},end{};
    std::array<Entry,32> entries{};
};
using TargetTimesFnV1=int (*)(void*,const TargetTimesV1*) noexcept;
static_assert(sizeof(TargetTimesV1)==544);
struct EnemiesV1 {
    std::uint32_t version=1,size=sizeof(EnemiesV1),count{};
    std::array<EnemyV1,256> entries{};
};
using EnemiesFnV1=int (*)(void*,const EnemiesV1*) noexcept;
static_assert(sizeof(EnemiesV1)==2060);

// Optional final timing snapshot. Both streams must cover the entire fight.
// ModChainEndV1 accepts the same layout with only chain coverage and zero
// pause_count. Fall back to an ordinary end if unsupported. Half-open
// intervals use the same absolute monotonic microseconds as applications.
struct WindowV1 { std::uint64_t begin{},end{}; };
struct TimingV1 {
    std::uint32_t version=1,size=sizeof(TimingV1),pause_count{},chain_count{};
    std::uint64_t start{};
    std::array<WindowV1,256> pauses{},chains{};
};
// Optional live preview only. A null pointer withdraws it. UINT64_MAX
// ends the final interval of each stream only while that interval is open.
// Never use this callback as evidence for a completed record.
using LiveTimingFnV1=int (*)(void*,std::uint64_t,const TimingV1*) noexcept;
using TimedEndFnV1=int (*)(void*,std::uint64_t,const TimingV1*) noexcept;
static_assert(std::is_trivially_copyable_v<TimingV1> && sizeof(TimingV1)==8216);
struct EndingV1 {
    std::uint32_t version = 1, size = sizeof(EndingV1);
    Outcome outcome{};
    std::uint32_t joined{}, defeated{}, returned{}, consistent{};
};
struct PartyV1 { std::uint32_t version, size, slot, member_id; };
// IDs only. Zero denotes an unknown or empty slot. Never publish
// inventory instance keys, pointers or the backing character record.
struct Equipped {
    std::array<std::uint16_t,7> arts{},skills{};
    std::array<std::uint16_t,3> accessories{},gems{};
    bool operator==(const Equipped&) const = default;
};
static_assert(sizeof(Equipped)==40);
// The legacy v1 payload only carries level and class.
struct PartyStats {
    // role is available separately in the optional v2 roster callback.
    std::uint32_t level{},job{},role{};
    Equipped equipped{};
    bool operator==(const PartyStats&) const = default;
    constexpr std::uint64_t pack() const { return level | (std::uint64_t(job)<<32); }
    static constexpr PartyStats unpack(std::uint64_t value) {
        return {std::uint32_t(value),std::uint32_t(value>>32)};
    }
};
struct ApplicationV1 {
    std::uint32_t version = 1, size = sizeof(ApplicationV1);
    std::uint64_t sequence{}, time_us{}, source{}, target{};
    Result result{};
    std::uint32_t flags{}, amount{}, before{}, after{}, maximum{}, floor{}, art{}, action{};
};
static_assert(std::is_trivially_copyable_v<ApplicationV1> && sizeof(ApplicationV1) == 80);

// One attributed status application, closed by removal, replacement or
// encounter end. Sequence is local to this stream. Category 1 buff, 2 debuff.
struct EffectV1 {
    std::uint32_t version=1,size=sizeof(EffectV1);
    std::uint64_t sequence{},begin{},end{},target{};
    std::uint32_t member{},art{},action{},status{},category{},reserved{};
};
using EffectFnV1=int (*)(void*,const EffectV1*) noexcept;
static_assert(sizeof(EffectV1)==64);

// A verified shield balance change. Amount is the incoming request.
// Only before - after was absorbed. No HP application is implied.
struct ShieldV1 {
    std::uint32_t version=1,size=sizeof(ShieldV1);
    std::uint64_t sequence{},time_us{};
    std::uint32_t member{},amount{},before{},after{};
};
using ShieldFnV1=int (*)(void*,const ShieldV1*) noexcept;
static_assert(sizeof(ShieldV1)==40);

// Optional worker callback replaces the source-free application only when
// every participant was verified. One recovery can have several helpers.
struct RescueV1 {
    std::uint32_t version=1,size=sizeof(RescueV1);
    ApplicationV1 recovery{};
    std::array<std::uint32_t,8> helpers{};
    std::uint32_t count{};
};
using RescueFnV1=int (*)(void*,const RescueV1*) noexcept;
static_assert(std::is_trivially_copyable_v<RescueV1> && sizeof(RescueV1)==128);

// Single consumer. Reserve slots independently so concurrent producers can
// publish without holding a lock. A delayed producer preserves FIFO ordering.
template<std::size_t N, class Event = ApplicationV1> class Channel {
    static_assert(std::is_trivially_copyable_v<Event>);
    static_assert(N > 0 && std::atomic<std::uint64_t>::is_always_lock_free);
    struct Slot { Event event{}; std::uint64_t losses{}; std::atomic<bool> ready{}; };
    std::array<Slot, N> slots{};
    std::atomic<std::uint64_t> write{}, occupied{}, lost{};
    std::uint64_t read{};
public:
    bool submit(const Event& event) noexcept {
        // Claim capacity before taking a ticket. Full queues leave no holes.
        if (occupied.fetch_add(1,std::memory_order_acquire) >= N) {
            occupied.fetch_sub(1,std::memory_order_release);
            lost.fetch_add(1,std::memory_order_release);
            return false;
        }
        const auto losses = lost.load(std::memory_order_acquire);
        const auto pos = write.fetch_add(1,std::memory_order_acq_rel);
        auto& slot = slots[pos % N];
        slot.losses = losses;
        slot.event = event;
        slot.ready.store(true,std::memory_order_release);
        return true;
    }
    bool take(Event& event, std::uint64_t* losses = nullptr) noexcept {
        auto& slot = slots[read % N];
        if (!slot.ready.load(std::memory_order_acquire)) return false;
        event = slot.event;
        if (losses) *losses = slot.losses;
        slot.ready.store(false,std::memory_order_relaxed);
        ++read;
        occupied.fetch_sub(1,std::memory_order_release);
        return true;
    }
    std::uint64_t dropped() const noexcept { return lost.load(std::memory_order_relaxed); }
};
}
