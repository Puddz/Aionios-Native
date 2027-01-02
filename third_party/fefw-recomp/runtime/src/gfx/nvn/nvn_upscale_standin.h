// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The stand-in for the picture upscaler in Nintendo's SDK (NDSR) that Xenoblade 3 uses. Each of its 20 compute shaders is a small neural
// network written out without a loop, and NVIDIA's compiler takes 18 to 45 s for one. The game stood still for that long the first time a
// scene used one (GitHub issue #98). What the network makes is one correction of the brightness for each pixel, added to the source
// enlarged with a linear filter. The stand-in (shaders: scripts/gen_upscale_standin_shaders.py) is that enlargement alone, at the same
// place and into the same image, so the picture is whole and only softer.
//
// Nothing here calls Vulkan: which shaders they are, and the numbers the stand-in is given for one dispatch.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <string_view>

namespace nxrt::nvn {

struct UpscalerShader {
    std::string_view hash;
    float shift;       // the source is read this many target pixels to the left of and above the target pixel's number
    bool linear;       // the result is stored as linear light (the source is sRGB)
};

// Ten enlargements, each as it is and with the conversion to linear light.
inline constexpr UpscalerShader kUpscalers[] = {
    {"02e3f1f27ca84bdf", 0.1f, false},        {"c8b4162afc86bd95", 0.1f, true},
    {"2e9a0182dadec2c5", 0.125f, false},      {"ba61214bfc59ac37", 0.125f, true},
    {"513c3ea80a1ed26d", 0.1875f, false},     {"c3d42ff7ca8d30f9", 0.1875f, true},
    {"9d2efe26d94e3ac0", 0.25f, false},       {"78bc947095812690", 0.25f, true},         // 1.5 times
    {"3cc20daa2f951f59", 1.0f / 3.0f, false}, {"18829f40c63f42ff", 1.0f / 3.0f, true},
    {"cf5d263c77556fca", 5.0f / 14.0f, false}, {"6d5a88f1d4e9f076", 5.0f / 14.0f, true},
    {"d29a3dc0b189e8a8", 5.0f / 12.0f, false}, {"8e7b7053a7acc5b9", 5.0f / 12.0f, true},
    {"0794aaf86ae7fd58", 0.5f, false},        {"6139946183e76e3d", 0.5f, true},          // 2 times
    {"a1b29b13433d401a", 0.6f, false},        {"cf3c1fe23ee9d5c5", 0.6f, true},
    {"75b42f9aa5c036fd", 1.0f, false},        {"0d9d5ea2ef6c2489", 1.0f, true},          // 3 times
};

// Index into kUpscalers, or -1. Asked once per compute shader, when it is loaded.
inline int upscaler_index(std::string_view hash) {
    for (int i = 0; i < static_cast<int>(std::size(kUpscalers)); ++i)
        if (kUpscalers[i].hash == hash) return i;
    return -1;
}

// The 16 words the game pushes for one dispatch, from c[0] + 0x10 on.
struct UpscalerPush {
    int32_t src[4];     // source: x, y of the rectangle, its last column and row
    int32_t dst[4];     // target: the same
    float inverse[4];   // z, w: a target pixel's number -> 0 to 1 across the source part (the game gives 1 / (size - 2))
    float uv[4];        // x, y: the part of the source texture that is read, z, w: where it begins
};
static_assert(sizeof(UpscalerPush) == 64);
inline constexpr uint32_t kUpscalerPushWords = 16;

// What the stand-in reads, std140. It lies in the dispatch's own copy of c[0], past everything the game's shader reads there.
struct UpscaleStandin {
    int32_t area[4];    // target rectangle in the image's own pixels: x, y, width, height
    float step[4];      // pixel number in the image -> in the game's count: * xy + zw (the shift is in it)
    float size[4];      // x, y: as pushed in inverse z, w; z: 1 = store linear light
    float uv[4];        // as pushed
};
inline constexpr uint32_t kUpscaleStandinAt = 0x3C0;       // c[0] has at least 0x400 bytes
static_assert(kUpscaleStandinAt + sizeof(UpscaleStandin) == 0x400);
inline constexpr uint32_t kUpscaleStandinGroup = 8;        // local size x, y

// The target image can be larger than the game's (the picture is drawn at the player's resolution): scale_x, scale_y, and image_w, image_h are
// its real size. False when the rectangle is empty or the pushed numbers make no sense: nothing may be drawn with them.
inline bool upscale_standin_numbers(const UpscalerShader& s, const UpscalerPush& p, float scale_x, float scale_y, uint32_t image_w,
                                    uint32_t image_h, UpscaleStandin* out) {
    if (!(scale_x > 0.0f) || !(scale_y > 0.0f)) return false;
    for (int i = 0; i < 4; ++i)
        if (p.dst[i] < 0 || p.dst[i] > 16383) return false;
    for (const float v : {p.inverse[2], p.inverse[3], p.uv[0], p.uv[1], p.uv[2], p.uv[3]})
        if (!std::isfinite(v)) return false;
    *out = {};
    const float scale[2] = {scale_x, scale_y};
    const int32_t image[2] = {static_cast<int32_t>(image_w), static_cast<int32_t>(image_h)};
    for (int i = 0; i < 2; ++i) {
        const int32_t from = static_cast<int32_t>(std::lround(static_cast<float>(p.dst[i]) * scale[i]));
        const int32_t to = static_cast<int32_t>(std::lround(static_cast<float>(p.dst[i] + p.dst[i + 2] + 1) * scale[i]));
        out->area[i] = from;
        out->area[i + 2] = std::min(to, image[i]) - from;
        if (out->area[i + 2] <= 0) return false;
        // The middle of pixel n of a larger image is (n + 1/2) / scale - 1/2 in the game's count; at scale 1 that is n.
        out->step[i] = 1.0f / scale[i];
        out->step[i + 2] = (0.5f / scale[i] - 0.5f) - s.shift;
        out->size[i] = p.inverse[i + 2];
    }
    out->size[2] = s.linear ? 1.0f : 0.0f;
    std::copy(std::begin(p.uv), std::end(p.uv), out->uv);
    return true;
}

}  // namespace nxrt::nvn
