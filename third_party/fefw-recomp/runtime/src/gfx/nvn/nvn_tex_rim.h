// SPDX-License-Identifier: GPL-3.0-or-later
// [nvn] smooth_rims: BC7 pictures whose outermost texels are faulty in the game's own files.
//
// Xenoblade 3's Switch 2 Edition has its menu pictures enlarged from the first console's. In some that fill the screen the enlargement left
// a ring: the outermost texel is too thin, the next three too strong (opacity 150, 167, 170, 159, then 157 going inwards). Stretched over
// the screen that is a dark frame just inside its edges ("Who will you assist?", GitHub issue #28). The blocks of the rim are replaced with
// the first ones inside it: a vignette hardly changes over eight texels.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace nxrt::nvn::be {

struct RimPicture {
    uint32_t width = 0, height = 0;
    uint64_t hash = 0;      // FNV-1a 64 of the first kRimHashBytes bytes of its storage, as the game's file has them
};
constexpr size_t kRimHashBytes = 4096;

// "640x360:36d39c572e6026e0,1280x720:...": what does not read as a picture is left out.
inline std::vector<RimPicture> parse_rim_list(const std::string& list) {
    std::vector<RimPicture> v;
    for (size_t at = 0; at < list.size();) {
        size_t end = list.find(',', at);
        if (end == std::string::npos) end = list.size();
        const std::string one = list.substr(at, end - at);
        at = end + 1;
        char* p = nullptr;
        RimPicture r;
        r.width = static_cast<uint32_t>(std::strtoul(one.c_str(), &p, 10));
        if (*p != 'x') continue;
        r.height = static_cast<uint32_t>(std::strtoul(p + 1, &p, 10));
        if (*p != ':') continue;
        const char* digits = p + 1;
        r.hash = std::strtoull(digits, &p, 16);
        if (p != digits && !*p && r.width && r.height) v.push_back(r);
    }
    return v;
}

inline bool rim_listed(const std::vector<RimPicture>& list, uint32_t w, uint32_t h, const uint8_t* storage, uint64_t size) {
    bool hashed = false;
    uint64_t hash = 0;
    for (const RimPicture& r : list) {
        if (r.width != w || r.height != h || size < kRimHashBytes) continue;
        if (!hashed) {
            hash = 0xcbf29ce484222325ull;
            for (size_t i = 0; i < kRimHashBytes; ++i) hash = (hash ^ storage[i]) * 0x100000001b3ull;
            hashed = true;
        }
        if (hash == r.hash) return true;
    }
    return false;
}

// One level: `blocks` holds its w x h texels as rows of 16-byte blocks. The outer blocks of every side take the content of the first ones
// inside them, two deep on the largest level and one on the others, where the ring is half as wide and less.
inline void smooth_rim(uint8_t* blocks, uint32_t w, uint32_t h, uint32_t level) {
    const uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4, n = level ? 1 : 2;
    if (bw < 4 * n || bh < 4 * n) return;
    for (uint32_t y = 0; y < bh; ++y) {
        uint8_t* row = blocks + static_cast<size_t>(y) * bw * 16;
        for (uint32_t i = 0; i < n; ++i) {
            std::memcpy(row + i * 16, row + n * 16, 16);
            std::memcpy(row + (bw - 1 - i) * 16, row + (bw - 1 - n) * 16, 16);
        }
    }
    const size_t pitch = static_cast<size_t>(bw) * 16;
    for (uint32_t i = 0; i < n; ++i) {
        std::memcpy(blocks + i * pitch, blocks + n * pitch, pitch);
        std::memcpy(blocks + (bh - 1 - i) * pitch, blocks + (bh - 1 - n) * pitch, pitch);
    }
}

}  // namespace nxrt::nvn::be
