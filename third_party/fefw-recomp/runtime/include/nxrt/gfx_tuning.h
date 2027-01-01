// SPDX-License-Identifier: GPL-3.0-or-later
// Display tuning that the NVN back end reads on the render thread (S10): texture filtering overrides. Play mode writes them
// from the settings page; the sampler cache includes them in its key, so a change takes effect on the next draw without a restart.
#pragma once
#include <atomic>
#include <cstdint>

namespace nxrt::gfx {

// Process-wide snapshot of the physical GPU chosen by Device::create(), kept header-light (no Vulkan headers)
// so media/FFmpeg (nxrt) can read it without depending on nxrt_gfx (issues #63/#87).
struct RenderGpuInfo {
    int vulkan_index = -1;       // index in vkEnumeratePhysicalDevices (-1 before Device::create)
    uint32_t vendor_id = 0;      // PCI vendor ID (0x10DE NVIDIA, 0x1002 AMD, 0x8086 Intel)
    uint32_t driver_version = 0;
    char name[256] = {};
};
void note_render_gpu_info(int index, uint32_t vendor_id, const char* name, uint32_t driver_version);
RenderGpuInfo render_gpu_info();
// Request a late video warm-up on a previously successful driver. Never call during graphics bring-up (#42, #91).
void prewarm_hwdec_async();

struct Tuning {
    std::atomic<int> anisotropy{0};        // 0 = what the game's samplers ask for; 2, 4, 8, 16 = at least this much on every filtering sampler
    std::atomic<float> lod_bias{0.0f};     // added to the LOD bias of every sampler (negative = sharper)
    // > 1: the game module presents an anamorphic picture (a wider view squeezed into the 16:9 window texture and stretched at present).
    // The UI drawn into the window texture is then narrowed by this factor about the centre, so the stretch leaves it undistorted.
    std::atomic<float> ui_squeeze{1.0f};
    // Written at present for the game's subtitle layout and for repeated presents of the same picture.
    std::atomic<bool> film_shown{false};
    // != 1: the game module raised the 3D view's aspect by this factor (display aspect / 16:9). A UI layer drawn through a perspective
    // projection of its own follows that aspect and comes out narrowed (wide displays) or widened (tall ones) about the centre; its draws
    // are widened back by this factor, and are not narrowed again by ui_squeeze, so they line up with the rest of the UI in both modes.
    std::atomic<float> ui_view_aspect{1.0f};
    // The widths of the square shadow maps the game draws at its current settings (0: none), a count of the changes to them, and the pictures
    // set up since the last one. Larger maps the game made for other settings and keeps are then released (nvn_gpu_texture.cpp,
    // [nvn] shrink_old_shadow_maps). A game module that leaves this alone has nothing released.
    struct ShadowMaps {
        std::atomic<int> width[8]{};
        std::atomic<uint32_t> changes{0}, frames{0};
    } shadow_maps;
    // With ui_squeeze > 1 (the UI centred at 16:9): the pieces of that perspective layer that are turned about the vertical axis move out by
    // the width of the empty side, right or left by their turn, so they keep the distance to the screen's edge they have at 16:9.
    std::atomic<bool> ui_tilted_to_edge{false};
    // The battle palette is on the screen. Off, a piece that is turned the same way belongs to something else (Xenoblade 3: the panels of the
    // Characters page), and none of these apply to it. The game module sets it; true where none does.
    std::atomic<bool> ui_tilted_shown{true};
    // The size of those turned pieces, about the bottom outer corner of their side (1 = the game's), and how far each side stands from where
    // the game puts it, in widths of the 16:9 HUD: above 0 towards the middle, below 0 towards the screen's edge and never past it.
    std::atomic<float> ui_tilted_scale{1.0f};
    std::atomic<float> ui_tilted_left{0.0f};
    std::atomic<float> ui_tilted_right{0.0f};
    // The player's own place for each side of those pieces, on top of the three above (nxrt/hud_parts.h; [0] left, [1] right): a size about
    // the same corner, and how far to the right and down, in widths and heights of the HUD.
    std::atomic<float> ui_side_scale[2]{1.0f, 1.0f};
    std::atomic<float> ui_side_x[2]{0.0f, 0.0f};
    std::atomic<float> ui_side_y[2]{0.0f, 0.0f};
    std::atomic<float> ui_side_opacity[2]{1.0f, 1.0f};   // and how opaque: 0 to 1, times the game's own
    // A centred HUD on a display taller than 16:9 (ui_squeeze below 1): the player has moved parts of it, so what stands above or below its
    // own area is drawn there. Off, it is cut at the HUD's edges.
    std::atomic<bool> ui_past_top{false};
    bool ui_tilted_placed() const {   // any of them is not the game's own
        constexpr auto r = std::memory_order_relaxed;
        return ui_tilted_scale.load(r) != 1.0f || ui_tilted_left.load(r) != 0.0f || ui_tilted_right.load(r) != 0.0f ||
               ui_side_scale[0].load(r) != 1.0f || ui_side_scale[1].load(r) != 1.0f || ui_side_x[0].load(r) != 0.0f ||
               ui_side_x[1].load(r) != 0.0f || ui_side_y[0].load(r) != 0.0f || ui_side_y[1].load(r) != 0.0f ||
               ui_side_opacity[0].load(r) != 1.0f || ui_side_opacity[1].load(r) != 1.0f;
    }
    std::atomic<float> upscale_lod_bias{0.0f};   // automatic negative mip bias from temporal upscaler (material samplers only, issue #79)
    // The 3D view's camera as the game module knows it, for the upscaler (FSR): near and far plane in metres, vertical field of view in
    // radians. 0 = not known, the upscaler then gets stand-ins.
    std::atomic<float> camera_near{0.0f}, camera_far{0.0f}, camera_fov_y{0.0f};
    std::atomic<float> render_scale{0.0f};  // the NVN back end's resolution scale from the game's play settings ([display] render_scale); 0 = not set
    // A game that draws its 3D scene smaller when the card was busy for long (it reads that from its own timestamps): never let it see a
    // long time, so the scene keeps its full size.
    std::atomic<bool> full_scene{false};
    std::atomic<bool> game_handles_render_quality{false};   // true when the game module implements [upscale] render_quality in-engine; NVN stays 1.0x
    // A game's live scale on some floats of one fragment shader's uniform block (Pokopia: the fog strength on its height-fog pass). When the
    // scale is not 1, that block is bound from a copy in the upload ring with the chosen floats multiplied; the game's memory is left alone.
    std::atomic<uint64_t> ufs_hash{0};     // the fragment shader's hash (its 16 hex digits as a number); 0 = off
    std::atomic<int> ufs_block{-1};        // the uniform block (NVN index, the N of fp_cN)
    std::atomic<uint32_t> ufs_mask{0};     // bit i: the float at byte offset 4 * i of the block
    std::atomic<float> ufs_scale{1.0f};
};

Tuning& tuning();                          // process-wide

}  // namespace nxrt::gfx
