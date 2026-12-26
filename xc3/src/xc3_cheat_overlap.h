// SPDX-License-Identifier: GPL-3.0-or-later
// Which of the port's own cheats (the F1 menu's Cheats tab) a cheat of a mod does already. While one is on, the port's own does nothing:
// the two would multiply each other's result, or the mod's change would hide ours.
//
// A cheat that rewrites the game's code, and a mod's code patch, are known by where in `main` they change it. A cheat that runs beside
// the game changes the game's data, and is known by its title.
#pragma once
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

namespace xc3::cheat_overlap {

// The title in small letters, as words: "Items Pick-up Distance 27x" -> items pick up distance 27x.
inline std::vector<std::string> words(const std::string& title) {
    std::vector<std::string> out(1);
    for (const char ch : title) {
        const bool low = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9'), cap = ch >= 'A' && ch <= 'Z';
        if (low || cap) out.back() += static_cast<char>(cap ? ch - 'A' + 'a' : ch);
        else if (!out.back().empty()) out.emplace_back();
    }
    if (out.back().empty()) out.pop_back();
    return out;
}

inline bool any(const std::vector<std::string>& w, std::initializer_list<const char*> of) {
    for (const auto& a : w)
        for (const char* b : of)
            if (a == b) return true;
    return false;
}

// "3x", "x3", "2.5x" (which arrives as 2 and 5x) or a word that says as much.
inline bool a_rate(const std::vector<std::string>& w) {
    for (const auto& a : w) {
        if (a.size() < 2 || (a.front() != 'x' && a.back() != 'x')) continue;
        bool digits = true;
        for (size_t i = a.front() == 'x' ? 1 : 0; i < a.size() - (a.front() == 'x' ? 0 : 1); ++i) digits = digits && a[i] >= '0' && a[i] <= '9';
        if (digits) return true;
    }
    return any(w, {"multiplier", "multiply", "multiplied", "rate", "double", "triple", "more", "amount", "quantity", "boost", "times"});
}
inline bool always_full(const std::vector<std::string>& w) {
    return any(w, {"max", "full", "infinite", "inf", "unlimited", "always", "instant", "ready", "cooldown", "cooldowns", "recharge", "recast", "gauge", "gauges"});
}
inline bool names_gauge(const std::vector<std::string>& w) {
    return any(w, {"gauge", "gauges", "fill", "fills", "filling", "cooldown", "cooldowns", "recharge", "recharges", "recast", "charge", "charging"});
}
// "Arts gauge filling rate 3x" makes a gauge fill faster, "Max Arts gauge" keeps it full. A word that says full wins.
inline bool fills_faster(const std::vector<std::string>& w) {
    return !any(w, {"max", "full", "infinite", "inf", "unlimited", "always", "instant", "ready", "no"}) && (a_rate(w) || any(w, {"fill", "fills", "filling", "speed", "fast", "faster"}));
}
inline bool of_a_fall(const std::vector<std::string>& w) { return any(w, {"fall", "falls", "falling"}); }
inline bool a_reach(const std::vector<std::string>& w) { return any(w, {"distance", "range", "radius", "reach", "magnet"}); }

// EXP and class EXP by themselves: "Class EXP" is not a cheat for EXP.
inline bool names_exp(const std::vector<std::string>& w, bool of_class) {
    for (size_t i = 0; i < w.size(); ++i)
        if ((w[i] == "exp" || w[i] == "xp" || w[i] == "experience") && (i && (w[i - 1] == "class" || w[i - 1] == "job")) == of_class) return true;
    return false;
}

struct Range { uint32_t from, to; };   // offsets into main, `to` not included

struct Own {
    const char* key;                                      // in [xc3]
    std::vector<Range> code;
    bool (*title)(const std::vector<std::string>& w);
};

inline const std::vector<Own>& list() {
    using W = std::vector<std::string>;
    constexpr Range kItem{0x32f850, 0x330010};            // an item is given to the player, gold among them
    constexpr Range kGaugeSet{0x1b1760, 0x1b17ec};        // an Art's gauge is set
    static const std::vector<Own> all = {
        {"reward_exp", {}, [](const W& w) { return names_exp(w, false); }},
        {"reward_class_exp", {}, [](const W& w) { return names_exp(w, true); }},
        {"reward_gold", {kItem, {0x356f10, 0x356fc4}}, [](const W& w) { return any(w, {"gold", "money"}); }},
        {"meal_duration", {}, [](const W& w) {
             return any(w, {"meal", "meals", "food", "cooking"}) && any(w, {"duration", "time", "timer", "long", "longer", "forever", "infinite", "effect", "effects"}); }},
        {"damage_taken", {{0x1f9940, 0x1f9dd4}, {0x233e30, 0x234014}}, [](const W& w) {
             return (any(w, {"damage"}) && !of_a_fall(w) && any(w, {"player", "players", "party", "taken", "received", "no", "zero"}) && !any(w, {"enemy", "enemies"})) ||
                    (any(w, {"hp", "health"}) && any(w, {"infinite", "inf", "unlimited", "max", "full"})) ||
                    any(w, {"invincible", "invincibility", "invulnerable", "godmode"}) || (any(w, {"god"}) && any(w, {"mode"})); }},
        {"no_fall_damage", {{0xbe5910, 0xbe5954}, {0xc5a480, 0xc5a6a8}, {0xc5ab00, 0xc5ae34}}, [](const W& w) {
             return of_a_fall(w) && any(w, {"damage", "no", "zero", "death", "safe"}); }},
        {"arts_ready", {kGaugeSet, {0x1b1a50, 0x1b1b18}}, [](const W& w) {
             return any(w, {"art", "arts"}) && !any(w, {"talent", "chain", "level", "levels", "unlock"}) && always_full(w) && !fills_faster(w); }},
        {"talent_arts_ready", {kGaugeSet, {0x262bcc, 0x262c30}}, [](const W& w) { return any(w, {"talent"}) && !any(w, {"level", "levels", "unlock"}) && always_full(w) && !fills_faster(w); }},
        {"chain_gauge_full", {{0x1b9d20, 0x1b9e7c}}, [](const W& w) { return any(w, {"chain"}) && always_full(w) && !fills_faster(w); }},
        // "Class Arts and Talent Arts gauge filling rate" is both. Without a word for the gauge it could be a rate on the damage.
        {"arts_fill", {{0x1b1870, 0x1b1a44}}, [](const W& w) {
             const bool talent = any(w, {"talent"}), two = any(w, {"and"}) && any(w, {"class", "master", "both", "all"});
             return any(w, {"art", "arts"}) && (!talent || two) && !any(w, {"chain", "level", "levels", "unlock", "damage"}) && names_gauge(w) && fills_faster(w); }},
        {"talent_arts_fill", {{0x1b1870, 0x1b1a44}}, [](const W& w) {
             return any(w, {"talent"}) && !any(w, {"level", "levels", "unlock", "damage"}) && names_gauge(w) && fills_faster(w); }},
        {"chain_gauge_fill", {{0x1b9d20, 0x1b9e7c}}, [](const W& w) { return any(w, {"chain"}) && !any(w, {"damage"}) && names_gauge(w) && fills_faster(w); }},
        {"item_amount", {kItem, {0x3570b0, 0x357120}}, [](const W& w) {
             return any(w, {"item", "items", "material", "materials", "drop", "drops", "collectable", "collectables", "collectible", "collectibles", "ether"}) &&
                    a_rate(w) && !a_reach(w); }},
        {"pickup_reach", {{0xbfda6c, 0xbfdb18}}, [](const W& w) {
             return any(w, {"item", "items", "pick", "pickup", "loot", "collect", "collectables", "collectibles"}) && a_reach(w); }},
        {"affinity_points", {{0x364e10, 0x364f58}}, [](const W& w) {
             return any(w, {"affinity"}) && (a_rate(w) || any(w, {"point", "points", "max", "infinite"})); }},
    };
    return all;
}

inline const Own* find(const std::string& key) {
    for (const auto& o : list())
        if (key == o.key) return &o;
    return nullptr;
}

inline bool same_code(const std::string& key, uint64_t at, uint64_t size) {
    const Own* o = find(key);
    if (o)
        for (const Range& r : o->code)
            if (at < r.to && at + size > r.from) return true;
    return false;
}

inline bool same_title(const std::string& key, const std::string& title) {
    const Own* o = find(key);
    return o && o->title(words(title));
}
}  // namespace xc3::cheat_overlap
