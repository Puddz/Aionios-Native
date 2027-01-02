// SPDX-License-Identifier: GPL-3.0-or-later
// [nvn] release_stale_targets: which render targets may lose their image. Pure, so the tests can call it.
//
// A game with a dynamic scene size makes one set of render targets for each size and places all sets over the same memory: on the console
// drawing into one set destroys the others. Here each target has an image of its own, which would stay for good. A target is stale when
// another one that starts at the same address was drawn into after its last use of any kind, and nothing has used it for a while. On the
// console it is then damaged, at least at its start: a smaller one leaves the rest whole, so a game could still want that rest. Xenoblade 3
// reads only one pair so, the depth of the frame before, when it comes back to a size; that one starts cleared, as at its first use.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <unordered_map>
#include <utility>
#include <vector>

namespace nxrt::nvn {

constexpr double kStaleSeconds = 10.0;            // doubled each time the image had to be made again soon after: 10, 20, 40
constexpr uint32_t kStaleSubmits = 120;          // and as many submissions: a pause or a long load is no reason
constexpr uint32_t kPatience = 2;                // doublings at most
constexpr double kSoonSeconds = 60.0;
constexpr uint64_t kStaleMinBytes = 512u << 10;

// How patient to be with a target next time: a scene that goes back and forth between two sizes should not make a set again each time.
inline uint32_t patience_after(uint32_t patience, double seconds_without_image) {
    return seconds_without_image < kSoonSeconds ? std::min(patience + 1, kPatience) : 0;
}

// Uses are noted as the number of the submission (one store for each); this says which number was current some seconds ago.
class SubmitClock {
public:
    void note(double seconds, uint32_t submit) {          // at most about once a second
        seen_.emplace_back(seconds, submit);
        while (seen_.size() > 1 && seconds - seen_[1].first >= wait(kPatience)) seen_.pop_front();
    }
    // The last submission that counts as long ago for a target of this patience; 0 while there is none.
    uint32_t long_ago(uint32_t patience) const {
        for (auto it = seen_.rbegin(); it != seen_.rend(); ++it)
            if (seen_.back().first - it->first >= wait(patience))
                return std::min(it->second, seen_.back().second > kStaleSubmits ? seen_.back().second - kStaleSubmits : 0u);
        return 0;
    }

private:
    static double wait(uint32_t patience) { return kStaleSeconds * (1u << patience); }
    std::deque<std::pair<double, uint32_t>> seen_;
};

struct StaleTarget {
    uint64_t start = 0;                          // of the storage in the game's memory; 0: none known
    uint64_t bytes = 0;                          // what the image takes
    uint32_t width = 0, height = 0, texel = 0;   // as the game made it, not the image's scaled size; texel: bytes
    uint32_t used = 0, drawn = 0;                // submission of the last use of any kind, and of the last time it was drawn into (0: never)
    uint32_t patience = 0;
    bool may = false;                            // an image that can be made again as it was (one level, one layer, drawn by the card, ...)
};

// Two formats over one picture (a depth buffer read as a colour, an sRGB twin): drawing into one may be meant for the other.
inline bool same_picture(const StaleTarget& a, const StaleTarget& b) {
    return a.width == b.width && a.height == b.height && a.texel == b.texel;
}

// The indices of the targets to release; `long_ago(patience)`: the last submission that counts as long ago (SubmitClock).
// Only targets with the same start count as lying over each other. One that begins in the middle of another leaves part of it whole.
template <class LongAgo>
std::vector<size_t> pick_stale_targets(const std::vector<StaleTarget>& all, const LongAgo& long_ago) {
    std::vector<size_t> out;
    uint32_t until[kPatience + 1];
    for (uint32_t i = 0; i <= kPatience; ++i) until[i] = long_ago(i);
    if (!until[0]) return out;
    std::unordered_map<uint64_t, std::vector<size_t>> at;
    for (size_t i = 0; i < all.size(); ++i)
        if (all[i].start) at[all[i].start].push_back(i);
    for (const auto& [start, v] : at) {
        if (v.size() < 2) continue;
        for (size_t i : v) {
            const StaleTarget& t = all[i];
            if (!t.may || t.used > until[std::min(t.patience, kPatience)] || t.bytes < kStaleMinBytes) continue;
            if (std::any_of(v.begin(), v.end(), [&](size_t k) { return k != i && all[k].drawn > t.used && !same_picture(t, all[k]); })) out.push_back(i);
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace nxrt::nvn
