// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace nxrt::nvn {
// The CPU capture can be older than in-flight GPU writes on the same page.
// Subtract sorted [begin,end) ranges, including nested and overlapping writes.
using MirrorRanges = std::vector<std::pair<uint64_t, uint64_t>>;
inline int64_t cpu_upload_spans(uint64_t lo, uint64_t hi, const MirrorRanges& excl, MirrorRanges& spans) {
    int64_t excluded = 0;
    spans.clear();
    uint64_t a = lo;
    for (const auto& e : excl) {
        if (e.second <= a || e.first >= hi) continue;
        if (e.first > a) spans.emplace_back(a, e.first);
        excluded += static_cast<int64_t>(std::min(e.second, hi) - std::max(e.first, a));
        a = std::max(a, e.second);
        if (a >= hi) break;
    }
    if (a < hi) spans.emplace_back(a, hi);
    return excluded;
}
}  // namespace nxrt::nvn
