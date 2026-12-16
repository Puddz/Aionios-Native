// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "combat.hpp"

namespace combat {
// Windows x64 ABI. The worker delivers borrowed values synchronously. No
// allocations, C++ containers, guest handles or exceptions cross this boundary.
enum class Topic : std::uint32_t { party=1, begin, application, ending, end, gap, loss, tick };
struct MessageV1 {
    std::uint32_t version=1, size=sizeof(MessageV1);
    Topic topic{};
    std::uint32_t reserved{};
    // Ending carries the cancel count plus one. Party carries PartyStats
    // (level in low 32 bits, class ID in high 32 bits). Both default to
    // zero for older hosts and are ignored by legacy subscribers.
    std::uint64_t value{};
    PartyV1 party{};
    ApplicationV1 application{};
    EndingV1 ending{};
};
// Replaces the party message when supported. A zero role is unknown.
// Roles 1, 2 and 3 are defender, attacker and healer respectively.
struct PartyV2 {
    std::uint32_t version=2,size=sizeof(PartyV2),slot{},member_id{},level{},job{},role{};
};
static_assert(sizeof(PartyV2)==28);
using PartyFnV2=int (*)(void*,const PartyV2*) noexcept;
// Replaces v2 where available. IDs follow loadout slot order.
struct PartyV3 {
    std::uint32_t version=3,size=sizeof(PartyV3),slot{},member_id{},level{},job{},role{};
    Equipped equipped{};
};
static_assert(sizeof(PartyV3)==68);
using PartyFnV3=int (*)(void*,const PartyV3*) noexcept;
// Optional separate entry point preserves the original message layout and
// prevents an older subscriber from mistaking a report for an HP change.
struct ArtReportV1 {
    std::uint32_t version=1,size=sizeof(ArtReportV1);
    std::uint64_t time_us{};
    std::uint32_t member{},art{};
};
using ArtReportFnV1=int (*)(void*,const ArtReportV1*) noexcept;
// A committed target reaction is separate from a damage application.
// Source is a roster member ID. Target is scoped to this encounter.
struct ReactionV1 {
    std::uint32_t version=1,size=sizeof(ReactionV1);
    std::uint64_t sequence{},time_us{},target{};
    std::uint32_t member{},art{},action{},kind{};
};
using ReactionFnV1=int (*)(void*,const ReactionV1*) noexcept;
static_assert(sizeof(ReactionV1)==48);
// HUD-confirmed active form or return to the lead pilot, on the worker.
struct InterlinkV1 {
    std::uint32_t version=1,size=sizeof(InterlinkV1);
    std::uint64_t time_us{};
    std::uint32_t form{},active{};
};
using InterlinkFnV1=int (*)(void*,const InterlinkV1*) noexcept;
static_assert(sizeof(InterlinkV1)==24);
// Presentation only. This is not timing or damage attribution.
using ChainDisplayFnV1=int (*)(void*,std::uint32_t) noexcept;
struct SubscriberV1 {
    std::uint32_t version=1, size=sizeof(SubscriberV1);
    void* state{};
    int (*receive)(void*,const MessageV1*) noexcept{};
    void (*destroy)(void*) noexcept{};
};
using OpenV1 = int (*)(const wchar_t*,SubscriberV1*) noexcept;
static_assert(sizeof(EndingV1)==28);
static_assert(sizeof(MessageV1)==152 && sizeof(SubscriberV1)==32);
}
