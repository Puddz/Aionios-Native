// SPDX-License-Identifier: GPL-3.0-or-later
// [gfx] cmd_thread (the runtime's default is off, Xenoblade 3 turns it on): the render thread's vkCmd* calls are written into a ring and issued to the driver by a second
// thread, in the same order. The NVN replay spends about 40 % of its time inside the driver (binding pipelines and descriptor sets,
// beginning passes, draws); on a processor whose cache does not hold both the replay's and the driver's data, the two also push each
// other out of it. With the calls on another core the replay only pays for writing the record.
//
// How it stays correct:
//  - Only the thread that called cmd_thread_attach() (the render thread) records; every other thread calls the driver as before.
//  - Every vkCmd* the runtime uses goes through a shim. The frequent ones copy their arguments, with everything they point to, into
//    the ring. The others wait until the ring is empty and then call the driver directly (cmd_thread_sync), and so does everything
//    that needs the command buffer or its pool to be complete or untouched: vkBegin/EndCommandBuffer, vkQueueSubmit, pool resets,
//    allocation and freeing of command buffers, destruction of objects a recorded command may name.
//  - Code that hands the command buffer to someone else (DLSS, FSR, frame generation's tags) calls cmd_thread_sync() first.
//  - A wait for the ring is a short busy wait and then a sleep, never an endless spin: the worker may need this very processor.
// The driver sees one thread per command buffer at a time, as Vulkan requires: the worker while records are pending, the render thread
// once they are not.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <new>
#include <thread>
#include <tuple>

#include <immintrin.h>

#include "nxrt/config.h"
#include "nxrt/diag.h"
#include "nxrt/gfx.h"
#include "nxrt/log.h"

namespace nxrt::gfx {

namespace {

constexpr uint64_t kCap = 1ull << 24;   // 16 MiB: a field frame writes about 1 MiB
constexpr uint64_t kMask = kCap - 1;

struct Rec {
    void (*run)(const uint8_t*);   // null: padding up to the end of the ring
    uint64_t size;                 // header and payload, a multiple of 16
};
static_assert(sizeof(Rec) == 16);

uint8_t* g_ring = nullptr;
alignas(64) std::atomic<uint64_t> g_tail{0};        // written up to here (producer)
alignas(64) std::atomic<uint64_t> g_head{0};        // issued up to here (worker)
alignas(64) std::atomic<uint32_t> g_sleeping{0};    // the worker waits for a publish
alignas(64) std::atomic<uint32_t> g_drain_wait{0};  // the render thread waits for an empty ring
std::atomic<bool> g_installed{false};
std::atomic<bool> g_started{false};
std::atomic<uint64_t> g_n_recs{0}, g_n_syncs{0}, g_n_sync_waits{0};

// producer side (one thread). Which thread it is, is asked once per thread, at its first call through a shim: the render thread may
// have attached before the device (and with it the shims) existed.
std::atomic<std::thread::id> g_producer_tid{};
thread_local int t_state = 0;   // 0 not asked yet, 1 this thread records, 2 it does not
bool resolve_producer();
#define t_producer ((t_state ? t_state == 1 : resolve_producer()))
alignas(64) uint64_t p_tail = 0;
uint64_t p_head_seen = 0;
uint64_t p_pending = 0;
uint32_t p_unpublished = 0;

inline void publish() {
    g_tail.store(p_tail, std::memory_order_seq_cst);
    p_unpublished = 0;
    if (g_sleeping.load(std::memory_order_seq_cst)) {
        g_sleeping.store(0, std::memory_order_seq_cst);
        g_sleeping.notify_one();
    }
}

// Waits until the worker has issued everything published so far (the caller has published all it wrote). A short busy wait first, then
// the thread sleeps: Windows may have put the worker on this very processor, where it cannot run while this thread spins, and the frame
// then took 20 to 40 ms (one turn of Windows' scheduler).
constexpr uint64_t kSpinCycles = 200000;   // about 50 us
void wait_empty() {
    const uint64_t t0 = __rdtsc();
    while (g_head.load(std::memory_order_acquire) != p_tail) {
        _mm_pause();
        if (__rdtsc() - t0 < kSpinCycles) continue;
        g_drain_wait.store(1, std::memory_order_seq_cst);
        if (g_head.load(std::memory_order_seq_cst) != p_tail) g_drain_wait.wait(1, std::memory_order_seq_cst);
        g_drain_wait.store(0, std::memory_order_relaxed);
    }
    p_head_seen = p_tail;
}

inline void wait_room(uint64_t need) {
    if (p_tail + need - p_head_seen <= kCap) return;
    p_head_seen = g_head.load(std::memory_order_acquire);
    if (p_tail + need - p_head_seen <= kCap) return;
    publish();
    wait_empty();
}

// Room for a record of `bytes` payload; the payload is 16-byte aligned and contiguous.
inline uint8_t* rec_begin(void (*run)(const uint8_t*), size_t bytes) {
    const uint64_t need = sizeof(Rec) + ((bytes + 15) & ~size_t{15});
    const uint64_t off = p_tail & kMask;
    if (off + need > kCap) {
        const uint64_t pad = kCap - off;
        wait_room(pad);
        Rec* r = reinterpret_cast<Rec*>(g_ring + off);
        r->run = nullptr;
        r->size = pad;
        p_tail += pad;
    }
    wait_room(need);
    Rec* r = reinterpret_cast<Rec*>(g_ring + (p_tail & kMask));
    r->run = run;
    r->size = need;
    p_pending = need;
    return reinterpret_cast<uint8_t*>(r + 1);
}
// Publish a batch, even when it contains draws. Publishing each draw bounces
// the tail between cores and adds a full fence to a hot path. The boundaries
// that require completion still publish *and* drain via sync_now().
inline void rec_end() {
    p_tail += p_pending;
    if (++p_unpublished >= 24) publish();
}

void sync_now() {
    if (p_tail == g_head.load(std::memory_order_acquire)) { if (p_unpublished) publish(); return; }
    publish();
    g_n_sync_waits.fetch_add(1, std::memory_order_relaxed);
    wait_empty();
}

void worker() {
    log_set_thread_name("vk-cmd");
    diag_register_thread("vk-cmd", nullptr);   // for the placer (kernel/host_place.cpp) and the stall sampler
    uint64_t h = 0;
    uint64_t recs = 0;
    auto last = std::chrono::steady_clock::now();
    uint64_t last_recs = 0, last_syncs = 0, last_waits = 0;
    for (;;) {
        uint64_t t = g_tail.load(std::memory_order_acquire);
        if (h == t) {
            for (int spin = 0; spin < 4000 && h == t; ++spin) { _mm_pause(); t = g_tail.load(std::memory_order_acquire); }
            if (h == t) {
                g_sleeping.store(1, std::memory_order_seq_cst);
                t = g_tail.load(std::memory_order_seq_cst);
                if (h == t) g_sleeping.wait(1, std::memory_order_seq_cst);
                g_sleeping.store(0, std::memory_order_seq_cst);
                const auto now = std::chrono::steady_clock::now();
                if (now - last > std::chrono::seconds(20)) {
                    const uint64_t s = g_n_syncs.load(std::memory_order_relaxed), w = g_n_sync_waits.load(std::memory_order_relaxed);
                    NXLOG_I("gfx", "cmd_thread: %llu commands, %llu direct calls (%llu waited for the ring) in the last %.0f s",
                            static_cast<unsigned long long>(recs - last_recs), static_cast<unsigned long long>(s - last_syncs),
                            static_cast<unsigned long long>(w - last_waits), std::chrono::duration<double>(now - last).count());
                    last = now; last_recs = recs; last_syncs = s; last_waits = w;
                }
                continue;
            }
        }
        while (h != t) {
            const Rec* r = reinterpret_cast<const Rec*>(g_ring + (h & kMask));
            if (r->run) { r->run(reinterpret_cast<const uint8_t*>(r + 1)); ++recs; }
            h += r->size;
            g_head.store(h, std::memory_order_release);
        }
        std::atomic_thread_fence(std::memory_order_seq_cst);     // the store of g_head before the look at g_drain_wait
        if (g_drain_wait.load(std::memory_order_relaxed)) {
            g_drain_wait.store(0, std::memory_order_seq_cst);
            g_drain_wait.notify_one();
        }
    }
}

bool resolve_producer() {
    if (g_producer_tid.load(std::memory_order_acquire) != std::this_thread::get_id()) { t_state = 2; return false; }
    if (!g_started.exchange(true)) std::thread(worker).detach();
    t_state = 1;
    return true;
}

// ---- shims -------------------------------------------------------------------------------------------------------------------------
// Plain: no argument points anywhere, the arguments are the record.
template <class Tag, class F> struct Plain;
template <class Tag, class... A> struct Plain<Tag, void (VKAPI_PTR*)(A...)> {
    static inline void (VKAPI_PTR* real)(A...) = nullptr;
    static void run(const uint8_t* p) { std::apply(real, *reinterpret_cast<const std::tuple<A...>*>(p)); }
    static VKAPI_ATTR void VKAPI_CALL shim(A... a) {
        if (!t_producer) { real(a...); return; }
        new (rec_begin(run, sizeof(std::tuple<A...>))) std::tuple<A...>(a...);
        rec_end();
    }
};
// Direct: wait for the ring, then the driver.
template <class Tag, class F> struct Direct;
template <class Tag, class R, class... A> struct Direct<Tag, R (VKAPI_PTR*)(A...)> {
    static inline R (VKAPI_PTR* real)(A...) = nullptr;
    static VKAPI_ATTR R VKAPI_CALL shim(A... a) {
        if (t_producer) { g_n_syncs.fetch_add(1, std::memory_order_relaxed); sync_now(); }
        return real(a...);
    }
};
#define CS_PLAIN(name) do { struct T_##name; using S = Plain<T_##name, PFN_##name>; \
        if (name && name != S::shim) { S::real = name; name = S::shim; } } while (0)
#define CS_DIRECT(name) do { struct T_##name; using S = Direct<T_##name, PFN_##name>; \
        if (name && name != S::shim) { S::real = name; name = S::shim; } } while (0)

// A cursor over a record's payload: a struct, then the arrays it points to.
struct Put {
    uint8_t* p;
    template <class T> T* arr(const T* src, size_t n) {
        if (!src || !n) return nullptr;
        T* d = reinterpret_cast<T*>(p);
        std::memcpy(d, src, n * sizeof(T));
        p += (n * sizeof(T) + 7) & ~size_t{7};
        return d;
    }
};
inline size_t a8(size_t n) { return (n + 7) & ~size_t{7}; }

#define CS_REAL(name) PFN_##name real_##name = nullptr
CS_REAL(vkCmdBeginConditionalRenderingEXT);
CS_REAL(vkCmdBindDescriptorSets); CS_REAL(vkCmdBindVertexBuffers2); CS_REAL(vkCmdBindVertexBuffers); CS_REAL(vkCmdPushDescriptorSetKHR);
CS_REAL(vkCmdPushConstants); CS_REAL(vkCmdSetViewport); CS_REAL(vkCmdSetScissor); CS_REAL(vkCmdSetViewportWithCount);
CS_REAL(vkCmdSetScissorWithCount); CS_REAL(vkCmdSetBlendConstants); CS_REAL(vkCmdBeginRendering); CS_REAL(vkCmdPipelineBarrier2);
CS_REAL(vkCmdUpdateBuffer); CS_REAL(vkCmdCopyBuffer); CS_REAL(vkCmdCopyBufferToImage); CS_REAL(vkCmdCopyImageToBuffer);
CS_REAL(vkCmdCopyImage); CS_REAL(vkCmdBlitImage); CS_REAL(vkCmdClearAttachments); CS_REAL(vkCmdClearColorImage);
CS_REAL(vkCmdClearDepthStencilImage); CS_REAL(vkCmdPushDescriptorSetWithTemplateKHR);

inline void direct() { g_n_syncs.fetch_add(1, std::memory_order_relaxed); sync_now(); }

struct R_Conditional { VkCommandBuffer cb; VkConditionalRenderingBeginInfoEXT info; };
VKAPI_ATTR void VKAPI_CALL s_BeginConditional(VkCommandBuffer cb, const VkConditionalRenderingBeginInfoEXT* info) {
    if (!t_producer || info->pNext) {
        if (t_producer) direct();
        real_vkCmdBeginConditionalRenderingEXT(cb, info);
        return;
    }
    auto* r = reinterpret_cast<R_Conditional*>(rec_begin([](const uint8_t* p) {
        auto* x = reinterpret_cast<const R_Conditional*>(p);
        real_vkCmdBeginConditionalRenderingEXT(x->cb, &x->info);
    }, sizeof(R_Conditional)));
    *r = {cb, *info};
    rec_end();
}

struct R_BindSets { VkCommandBuffer cb; VkPipelineBindPoint bp; VkPipelineLayout layout; uint32_t first, n, nd; const VkDescriptorSet* sets; const uint32_t* dyn; };
VKAPI_ATTR void VKAPI_CALL s_BindDescriptorSets(VkCommandBuffer cb, VkPipelineBindPoint bp, VkPipelineLayout layout, uint32_t first, uint32_t n,
                                                const VkDescriptorSet* sets, uint32_t nd, const uint32_t* dyn) {
    if (!t_producer) { real_vkCmdBindDescriptorSets(cb, bp, layout, first, n, sets, nd, dyn); return; }
    uint8_t* b = rec_begin([](const uint8_t* p) { auto* r = reinterpret_cast<const R_BindSets*>(p);
                               real_vkCmdBindDescriptorSets(r->cb, r->bp, r->layout, r->first, r->n, r->sets, r->nd, r->dyn); },
                           sizeof(R_BindSets) + a8(n * sizeof(VkDescriptorSet)) + a8(nd * 4));
    auto* r = reinterpret_cast<R_BindSets*>(b);
    Put q{b + sizeof(R_BindSets)};
    *r = {cb, bp, layout, first, n, nd, q.arr(sets, n), nullptr};
    r->dyn = q.arr(dyn, nd);
    rec_end();
}

struct R_Vb2 { VkCommandBuffer cb; uint32_t first, n; const VkBuffer* b; const VkDeviceSize* o; const VkDeviceSize* s; const VkDeviceSize* st; };
VKAPI_ATTR void VKAPI_CALL s_BindVertexBuffers2(VkCommandBuffer cb, uint32_t first, uint32_t n, const VkBuffer* bufs, const VkDeviceSize* offs,
                                                const VkDeviceSize* sizes, const VkDeviceSize* strides) {
    if (!t_producer) { real_vkCmdBindVertexBuffers2(cb, first, n, bufs, offs, sizes, strides); return; }
    uint8_t* b = rec_begin([](const uint8_t* p) { auto* r = reinterpret_cast<const R_Vb2*>(p);
                               real_vkCmdBindVertexBuffers2(r->cb, r->first, r->n, r->b, r->o, r->s, r->st); },
                           sizeof(R_Vb2) + 4 * a8(n * 8));
    auto* r = reinterpret_cast<R_Vb2*>(b);
    Put q{b + sizeof(R_Vb2)};
    r->cb = cb; r->first = first; r->n = n;
    r->b = q.arr(bufs, n); r->o = q.arr(offs, n); r->s = q.arr(sizes, n); r->st = q.arr(strides, n);
    rec_end();
}
VKAPI_ATTR void VKAPI_CALL s_BindVertexBuffers(VkCommandBuffer cb, uint32_t first, uint32_t n, const VkBuffer* bufs, const VkDeviceSize* offs) {
    if (!t_producer) { real_vkCmdBindVertexBuffers(cb, first, n, bufs, offs); return; }
    uint8_t* b = rec_begin([](const uint8_t* p) { auto* r = reinterpret_cast<const R_Vb2*>(p);
                               real_vkCmdBindVertexBuffers(r->cb, r->first, r->n, r->b, r->o); },
                           sizeof(R_Vb2) + 2 * a8(n * 8));
    auto* r = reinterpret_cast<R_Vb2*>(b);
    Put q{b + sizeof(R_Vb2)};
    r->cb = cb; r->first = first; r->n = n;
    r->b = q.arr(bufs, n); r->o = q.arr(offs, n); r->s = nullptr; r->st = nullptr;
    rec_end();
}

inline int write_kind(VkDescriptorType t) {   // 0 image, 1 buffer, 2 texel buffer, -1 not copied here
    switch (t) {
        case VK_DESCRIPTOR_TYPE_SAMPLER: case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER: case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
        case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE: case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT: return 0;
        case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER: case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER: case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
        case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC: return 1;
        case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER: case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER: return 2;
        default: return -1;
    }
}
struct R_Push { VkCommandBuffer cb; VkPipelineBindPoint bp; VkPipelineLayout layout; uint32_t set, n; const VkWriteDescriptorSet* w; };
VKAPI_ATTR void VKAPI_CALL s_PushDescriptorSetKHR(VkCommandBuffer cb, VkPipelineBindPoint bp, VkPipelineLayout layout, uint32_t set, uint32_t n,
                                                  const VkWriteDescriptorSet* w) {
    if (!t_producer) { real_vkCmdPushDescriptorSetKHR(cb, bp, layout, set, n, w); return; }
    size_t bytes = sizeof(R_Push) + n * sizeof(VkWriteDescriptorSet);
    bool ok = true;
    for (uint32_t i = 0; i < n && ok; ++i) {
        const int k = write_kind(w[i].descriptorType);
        if (k < 0 || w[i].pNext) ok = false;
        else bytes += a8(w[i].descriptorCount * (k == 0 ? sizeof(VkDescriptorImageInfo) : k == 1 ? sizeof(VkDescriptorBufferInfo) : sizeof(VkBufferView)));
    }
    if (!ok) { direct(); real_vkCmdPushDescriptorSetKHR(cb, bp, layout, set, n, w); return; }
    uint8_t* b = rec_begin([](const uint8_t* p) { auto* r = reinterpret_cast<const R_Push*>(p);
                               real_vkCmdPushDescriptorSetKHR(r->cb, r->bp, r->layout, r->set, r->n, r->w); }, bytes);
    auto* r = reinterpret_cast<R_Push*>(b);
    Put q{b + sizeof(R_Push)};
    VkWriteDescriptorSet* ww = q.arr(w, n);
    *r = {cb, bp, layout, set, n, ww};
    for (uint32_t i = 0; i < n; ++i) {
        const int k = write_kind(ww[i].descriptorType);
        if (k == 0) ww[i].pImageInfo = q.arr(w[i].pImageInfo, w[i].descriptorCount);
        else if (k == 1) ww[i].pBufferInfo = q.arr(w[i].pBufferInfo, w[i].descriptorCount);
        else ww[i].pTexelBufferView = q.arr(w[i].pTexelBufferView, w[i].descriptorCount);
    }
    rec_end();
}
VKAPI_ATTR void VKAPI_CALL s_PushDescriptorSetWithTemplateKHR(VkCommandBuffer cb, VkDescriptorUpdateTemplate t, VkPipelineLayout layout, uint32_t set,
                                                              const void* data) {
    if (t_producer) direct();   // the size of `data` is the template's to know (the replay does not use this call under cmd_thread)
    real_vkCmdPushDescriptorSetWithTemplateKHR(cb, t, layout, set, data);
}

struct R_PushConst { VkCommandBuffer cb; VkPipelineLayout layout; VkShaderStageFlags stages; uint32_t off, size; const void* data; };
VKAPI_ATTR void VKAPI_CALL s_PushConstants(VkCommandBuffer cb, VkPipelineLayout layout, VkShaderStageFlags stages, uint32_t off, uint32_t size,
                                           const void* data) {
    if (!t_producer) { real_vkCmdPushConstants(cb, layout, stages, off, size, data); return; }
    uint8_t* b = rec_begin([](const uint8_t* p) { auto* r = reinterpret_cast<const R_PushConst*>(p);
                               real_vkCmdPushConstants(r->cb, r->layout, r->stages, r->off, r->size, r->data); }, sizeof(R_PushConst) + a8(size));
    auto* r = reinterpret_cast<R_PushConst*>(b);
    Put q{b + sizeof(R_PushConst)};
    *r = {cb, layout, stages, off, size, q.arr(static_cast<const uint8_t*>(data), size)};
    rec_end();
}

struct R_Rects { VkCommandBuffer cb; uint32_t first, n; const void* a; };
VKAPI_ATTR void VKAPI_CALL s_SetViewport(VkCommandBuffer cb, uint32_t first, uint32_t n, const VkViewport* v) {
    if (!t_producer) { real_vkCmdSetViewport(cb, first, n, v); return; }
    uint8_t* b = rec_begin([](const uint8_t* p) { auto* r = reinterpret_cast<const R_Rects*>(p);
                               real_vkCmdSetViewport(r->cb, r->first, r->n, static_cast<const VkViewport*>(r->a)); }, sizeof(R_Rects) + a8(n * sizeof *v));
    auto* r = reinterpret_cast<R_Rects*>(b);
    Put q{b + sizeof(R_Rects)};
    *r = {cb, first, n, q.arr(v, n)};
    rec_end();
}
VKAPI_ATTR void VKAPI_CALL s_SetScissor(VkCommandBuffer cb, uint32_t first, uint32_t n, const VkRect2D* v) {
    if (!t_producer) { real_vkCmdSetScissor(cb, first, n, v); return; }
    uint8_t* b = rec_begin([](const uint8_t* p) { auto* r = reinterpret_cast<const R_Rects*>(p);
                               real_vkCmdSetScissor(r->cb, r->first, r->n, static_cast<const VkRect2D*>(r->a)); }, sizeof(R_Rects) + a8(n * sizeof *v));
    auto* r = reinterpret_cast<R_Rects*>(b);
    Put q{b + sizeof(R_Rects)};
    *r = {cb, first, n, q.arr(v, n)};
    rec_end();
}
VKAPI_ATTR void VKAPI_CALL s_SetViewportWithCount(VkCommandBuffer cb, uint32_t n, const VkViewport* v) {
    if (!t_producer) { real_vkCmdSetViewportWithCount(cb, n, v); return; }
    uint8_t* b = rec_begin([](const uint8_t* p) { auto* r = reinterpret_cast<const R_Rects*>(p);
                               real_vkCmdSetViewportWithCount(r->cb, r->n, static_cast<const VkViewport*>(r->a)); }, sizeof(R_Rects) + a8(n * sizeof *v));
    auto* r = reinterpret_cast<R_Rects*>(b);
    Put q{b + sizeof(R_Rects)};
    *r = {cb, 0, n, q.arr(v, n)};
    rec_end();
}
VKAPI_ATTR void VKAPI_CALL s_SetScissorWithCount(VkCommandBuffer cb, uint32_t n, const VkRect2D* v) {
    if (!t_producer) { real_vkCmdSetScissorWithCount(cb, n, v); return; }
    uint8_t* b = rec_begin([](const uint8_t* p) { auto* r = reinterpret_cast<const R_Rects*>(p);
                               real_vkCmdSetScissorWithCount(r->cb, r->n, static_cast<const VkRect2D*>(r->a)); }, sizeof(R_Rects) + a8(n * sizeof *v));
    auto* r = reinterpret_cast<R_Rects*>(b);
    Put q{b + sizeof(R_Rects)};
    *r = {cb, 0, n, q.arr(v, n)};
    rec_end();
}
struct R_Blend { VkCommandBuffer cb; float c[4]; };
VKAPI_ATTR void VKAPI_CALL s_SetBlendConstants(VkCommandBuffer cb, const float c[4]) {
    if (!t_producer) { real_vkCmdSetBlendConstants(cb, c); return; }
    auto* r = reinterpret_cast<R_Blend*>(rec_begin([](const uint8_t* p) { auto* x = reinterpret_cast<const R_Blend*>(p);
                                                       real_vkCmdSetBlendConstants(x->cb, x->c); }, sizeof(R_Blend)));
    r->cb = cb;
    std::memcpy(r->c, c, sizeof r->c);
    rec_end();
}

struct R_BeginRendering { VkCommandBuffer cb; VkRenderingInfo ri; VkRenderingAttachmentInfo depth, stencil; };
VKAPI_ATTR void VKAPI_CALL s_BeginRendering(VkCommandBuffer cb, const VkRenderingInfo* ri) {
    if (!t_producer) { real_vkCmdBeginRendering(cb, ri); return; }
    bool ok = !ri->pNext && (!ri->pDepthAttachment || !ri->pDepthAttachment->pNext) && (!ri->pStencilAttachment || !ri->pStencilAttachment->pNext);
    for (uint32_t i = 0; i < ri->colorAttachmentCount && ok; ++i) ok = !ri->pColorAttachments[i].pNext;
    if (!ok) { direct(); real_vkCmdBeginRendering(cb, ri); return; }
    uint8_t* b = rec_begin([](const uint8_t* p) { auto* r = reinterpret_cast<const R_BeginRendering*>(p); real_vkCmdBeginRendering(r->cb, &r->ri); },
                           sizeof(R_BeginRendering) + a8(ri->colorAttachmentCount * sizeof(VkRenderingAttachmentInfo)));
    auto* r = reinterpret_cast<R_BeginRendering*>(b);
    Put q{b + sizeof(R_BeginRendering)};
    r->cb = cb;
    r->ri = *ri;
    r->ri.pColorAttachments = q.arr(ri->pColorAttachments, ri->colorAttachmentCount);
    if (ri->pDepthAttachment) { r->depth = *ri->pDepthAttachment; r->ri.pDepthAttachment = &r->depth; }
    if (ri->pStencilAttachment) { r->stencil = *ri->pStencilAttachment; r->ri.pStencilAttachment = &r->stencil; }
    rec_end();
}

struct R_Barrier2 { VkCommandBuffer cb; VkDependencyInfo di; };
VKAPI_ATTR void VKAPI_CALL s_PipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo* di) {
    if (!t_producer) { real_vkCmdPipelineBarrier2(cb, di); return; }
    bool ok = !di->pNext;
    for (uint32_t i = 0; i < di->memoryBarrierCount && ok; ++i) ok = !di->pMemoryBarriers[i].pNext;
    for (uint32_t i = 0; i < di->bufferMemoryBarrierCount && ok; ++i) ok = !di->pBufferMemoryBarriers[i].pNext;
    for (uint32_t i = 0; i < di->imageMemoryBarrierCount && ok; ++i) ok = !di->pImageMemoryBarriers[i].pNext;
    if (!ok) { direct(); real_vkCmdPipelineBarrier2(cb, di); return; }
    uint8_t* b = rec_begin([](const uint8_t* p) { auto* r = reinterpret_cast<const R_Barrier2*>(p); real_vkCmdPipelineBarrier2(r->cb, &r->di); },
                           sizeof(R_Barrier2) + a8(di->memoryBarrierCount * sizeof(VkMemoryBarrier2)) +
                               a8(di->bufferMemoryBarrierCount * sizeof(VkBufferMemoryBarrier2)) + a8(di->imageMemoryBarrierCount * sizeof(VkImageMemoryBarrier2)));
    auto* r = reinterpret_cast<R_Barrier2*>(b);
    Put q{b + sizeof(R_Barrier2)};
    r->cb = cb;
    r->di = *di;
    r->di.pMemoryBarriers = q.arr(di->pMemoryBarriers, di->memoryBarrierCount);
    r->di.pBufferMemoryBarriers = q.arr(di->pBufferMemoryBarriers, di->bufferMemoryBarrierCount);
    r->di.pImageMemoryBarriers = q.arr(di->pImageMemoryBarriers, di->imageMemoryBarrierCount);
    rec_end();
}

struct R_Update { VkCommandBuffer cb; VkBuffer buf; VkDeviceSize off, size; const void* data; };
VKAPI_ATTR void VKAPI_CALL s_UpdateBuffer(VkCommandBuffer cb, VkBuffer buf, VkDeviceSize off, VkDeviceSize size, const void* data) {
    if (!t_producer) { real_vkCmdUpdateBuffer(cb, buf, off, size, data); return; }
    uint8_t* b = rec_begin([](const uint8_t* p) { auto* r = reinterpret_cast<const R_Update*>(p);
                               real_vkCmdUpdateBuffer(r->cb, r->buf, r->off, r->size, r->data); }, sizeof(R_Update) + a8(static_cast<size_t>(size)));
    auto* r = reinterpret_cast<R_Update*>(b);
    Put q{b + sizeof(R_Update)};
    *r = {cb, buf, off, size, q.arr(static_cast<const uint8_t*>(data), static_cast<size_t>(size))};
    rec_end();
}

struct R_Copy { VkCommandBuffer cb; uint64_t src, dst; VkImageLayout sl, dl; uint32_t n; VkFilter filter; const void* regions; };
VKAPI_ATTR void VKAPI_CALL s_CopyBuffer(VkCommandBuffer cb, VkBuffer src, VkBuffer dst, uint32_t n, const VkBufferCopy* rg) {
    if (!t_producer) { real_vkCmdCopyBuffer(cb, src, dst, n, rg); return; }
    uint8_t* b = rec_begin([](const uint8_t* p) { auto* r = reinterpret_cast<const R_Copy*>(p);
                               real_vkCmdCopyBuffer(r->cb, reinterpret_cast<VkBuffer>(r->src), reinterpret_cast<VkBuffer>(r->dst), r->n,
                                                    static_cast<const VkBufferCopy*>(r->regions)); }, sizeof(R_Copy) + a8(n * sizeof *rg));
    auto* r = reinterpret_cast<R_Copy*>(b);
    Put q{b + sizeof(R_Copy)};
    *r = {cb, reinterpret_cast<uint64_t>(src), reinterpret_cast<uint64_t>(dst), {}, {}, n, {}, q.arr(rg, n)};
    rec_end();
}
VKAPI_ATTR void VKAPI_CALL s_CopyBufferToImage(VkCommandBuffer cb, VkBuffer src, VkImage dst, VkImageLayout dl, uint32_t n, const VkBufferImageCopy* rg) {
    if (!t_producer) { real_vkCmdCopyBufferToImage(cb, src, dst, dl, n, rg); return; }
    uint8_t* b = rec_begin([](const uint8_t* p) { auto* r = reinterpret_cast<const R_Copy*>(p);
                               real_vkCmdCopyBufferToImage(r->cb, reinterpret_cast<VkBuffer>(r->src), reinterpret_cast<VkImage>(r->dst), r->dl, r->n,
                                                           static_cast<const VkBufferImageCopy*>(r->regions)); }, sizeof(R_Copy) + a8(n * sizeof *rg));
    auto* r = reinterpret_cast<R_Copy*>(b);
    Put q{b + sizeof(R_Copy)};
    *r = {cb, reinterpret_cast<uint64_t>(src), reinterpret_cast<uint64_t>(dst), {}, dl, n, {}, q.arr(rg, n)};
    rec_end();
}
VKAPI_ATTR void VKAPI_CALL s_CopyImageToBuffer(VkCommandBuffer cb, VkImage src, VkImageLayout sl, VkBuffer dst, uint32_t n, const VkBufferImageCopy* rg) {
    if (!t_producer) { real_vkCmdCopyImageToBuffer(cb, src, sl, dst, n, rg); return; }
    uint8_t* b = rec_begin([](const uint8_t* p) { auto* r = reinterpret_cast<const R_Copy*>(p);
                               real_vkCmdCopyImageToBuffer(r->cb, reinterpret_cast<VkImage>(r->src), r->sl, reinterpret_cast<VkBuffer>(r->dst), r->n,
                                                           static_cast<const VkBufferImageCopy*>(r->regions)); }, sizeof(R_Copy) + a8(n * sizeof *rg));
    auto* r = reinterpret_cast<R_Copy*>(b);
    Put q{b + sizeof(R_Copy)};
    *r = {cb, reinterpret_cast<uint64_t>(src), reinterpret_cast<uint64_t>(dst), sl, {}, n, {}, q.arr(rg, n)};
    rec_end();
}
VKAPI_ATTR void VKAPI_CALL s_CopyImage(VkCommandBuffer cb, VkImage src, VkImageLayout sl, VkImage dst, VkImageLayout dl, uint32_t n, const VkImageCopy* rg) {
    if (!t_producer) { real_vkCmdCopyImage(cb, src, sl, dst, dl, n, rg); return; }
    uint8_t* b = rec_begin([](const uint8_t* p) { auto* r = reinterpret_cast<const R_Copy*>(p);
                               real_vkCmdCopyImage(r->cb, reinterpret_cast<VkImage>(r->src), r->sl, reinterpret_cast<VkImage>(r->dst), r->dl, r->n,
                                                   static_cast<const VkImageCopy*>(r->regions)); }, sizeof(R_Copy) + a8(n * sizeof *rg));
    auto* r = reinterpret_cast<R_Copy*>(b);
    Put q{b + sizeof(R_Copy)};
    *r = {cb, reinterpret_cast<uint64_t>(src), reinterpret_cast<uint64_t>(dst), sl, dl, n, {}, q.arr(rg, n)};
    rec_end();
}
VKAPI_ATTR void VKAPI_CALL s_BlitImage(VkCommandBuffer cb, VkImage src, VkImageLayout sl, VkImage dst, VkImageLayout dl, uint32_t n, const VkImageBlit* rg,
                                       VkFilter filter) {
    if (!t_producer) { real_vkCmdBlitImage(cb, src, sl, dst, dl, n, rg, filter); return; }
    uint8_t* b = rec_begin([](const uint8_t* p) { auto* r = reinterpret_cast<const R_Copy*>(p);
                               real_vkCmdBlitImage(r->cb, reinterpret_cast<VkImage>(r->src), r->sl, reinterpret_cast<VkImage>(r->dst), r->dl, r->n,
                                                   static_cast<const VkImageBlit*>(r->regions), r->filter); }, sizeof(R_Copy) + a8(n * sizeof *rg));
    auto* r = reinterpret_cast<R_Copy*>(b);
    Put q{b + sizeof(R_Copy)};
    *r = {cb, reinterpret_cast<uint64_t>(src), reinterpret_cast<uint64_t>(dst), sl, dl, n, filter, q.arr(rg, n)};
    rec_end();
}

struct R_ClearAtt { VkCommandBuffer cb; uint32_t na, nr; const VkClearAttachment* a; const VkClearRect* r; };
VKAPI_ATTR void VKAPI_CALL s_ClearAttachments(VkCommandBuffer cb, uint32_t na, const VkClearAttachment* a, uint32_t nr, const VkClearRect* rc) {
    if (!t_producer) { real_vkCmdClearAttachments(cb, na, a, nr, rc); return; }
    uint8_t* b = rec_begin([](const uint8_t* p) { auto* r = reinterpret_cast<const R_ClearAtt*>(p);
                               real_vkCmdClearAttachments(r->cb, r->na, r->a, r->nr, r->r); },
                           sizeof(R_ClearAtt) + a8(na * sizeof *a) + a8(nr * sizeof *rc));
    auto* r = reinterpret_cast<R_ClearAtt*>(b);
    Put q{b + sizeof(R_ClearAtt)};
    *r = {cb, na, nr, q.arr(a, na), nullptr};
    r->r = q.arr(rc, nr);
    rec_end();
}
struct R_ClearImg { VkCommandBuffer cb; VkImage img; VkImageLayout layout; uint32_t n; VkClearColorValue color; VkClearDepthStencilValue ds;
                    const VkImageSubresourceRange* ranges; };
VKAPI_ATTR void VKAPI_CALL s_ClearColorImage(VkCommandBuffer cb, VkImage img, VkImageLayout layout, const VkClearColorValue* c, uint32_t n,
                                             const VkImageSubresourceRange* rg) {
    if (!t_producer) { real_vkCmdClearColorImage(cb, img, layout, c, n, rg); return; }
    uint8_t* b = rec_begin([](const uint8_t* p) { auto* r = reinterpret_cast<const R_ClearImg*>(p);
                               real_vkCmdClearColorImage(r->cb, r->img, r->layout, &r->color, r->n, r->ranges); }, sizeof(R_ClearImg) + a8(n * sizeof *rg));
    auto* r = reinterpret_cast<R_ClearImg*>(b);
    Put q{b + sizeof(R_ClearImg)};
    r->cb = cb; r->img = img; r->layout = layout; r->n = n; r->color = *c; r->ds = {};
    r->ranges = q.arr(rg, n);
    rec_end();
}
VKAPI_ATTR void VKAPI_CALL s_ClearDepthStencilImage(VkCommandBuffer cb, VkImage img, VkImageLayout layout, const VkClearDepthStencilValue* c, uint32_t n,
                                                    const VkImageSubresourceRange* rg) {
    if (!t_producer) { real_vkCmdClearDepthStencilImage(cb, img, layout, c, n, rg); return; }
    uint8_t* b = rec_begin([](const uint8_t* p) { auto* r = reinterpret_cast<const R_ClearImg*>(p);
                               real_vkCmdClearDepthStencilImage(r->cb, r->img, r->layout, &r->ds, r->n, r->ranges); }, sizeof(R_ClearImg) + a8(n * sizeof *rg));
    auto* r = reinterpret_cast<R_ClearImg*>(b);
    Put q{b + sizeof(R_ClearImg)};
    r->cb = cb; r->img = img; r->layout = layout; r->n = n; r->color = {}; r->ds = *c;
    r->ranges = q.arr(rg, n);
    rec_end();
}

#define CS_CUSTOM(name, fn) do { if (name && name != fn) { real_##name = name; name = fn; } } while (0)

}  // namespace

bool cmd_thread_on() { return g_installed.load(std::memory_order_relaxed); }

void cmd_thread_install() {
    static const bool want = nxrt::config_get_bool("gfx", "cmd_thread", false);
    if (!want) return;
    if (!g_ring) {
        g_ring = static_cast<uint8_t*>(::operator new(kCap, std::align_val_t{64}));
        NXLOG_I("gfx", "cmd_thread: on (the render thread's vkCmd calls are issued by a second thread)");
    }
    // the frequent calls, arguments copied
    CS_CUSTOM(vkCmdBindDescriptorSets, s_BindDescriptorSets);
    CS_CUSTOM(vkCmdBindVertexBuffers2, s_BindVertexBuffers2);
    CS_CUSTOM(vkCmdBindVertexBuffers, s_BindVertexBuffers);
    CS_CUSTOM(vkCmdPushDescriptorSetKHR, s_PushDescriptorSetKHR);
    CS_CUSTOM(vkCmdPushDescriptorSetWithTemplateKHR, s_PushDescriptorSetWithTemplateKHR);
    CS_CUSTOM(vkCmdPushConstants, s_PushConstants);
    CS_CUSTOM(vkCmdSetViewport, s_SetViewport);
    CS_CUSTOM(vkCmdSetScissor, s_SetScissor);
    CS_CUSTOM(vkCmdSetViewportWithCount, s_SetViewportWithCount);
    CS_CUSTOM(vkCmdSetScissorWithCount, s_SetScissorWithCount);
    CS_CUSTOM(vkCmdSetBlendConstants, s_SetBlendConstants);
    CS_CUSTOM(vkCmdBeginRendering, s_BeginRendering);
    CS_CUSTOM(vkCmdBeginConditionalRenderingEXT, s_BeginConditional);
    CS_CUSTOM(vkCmdPipelineBarrier2, s_PipelineBarrier2);
    CS_CUSTOM(vkCmdUpdateBuffer, s_UpdateBuffer);
    CS_CUSTOM(vkCmdCopyBuffer, s_CopyBuffer);
    CS_CUSTOM(vkCmdCopyBufferToImage, s_CopyBufferToImage);
    CS_CUSTOM(vkCmdCopyImageToBuffer, s_CopyImageToBuffer);
    CS_CUSTOM(vkCmdCopyImage, s_CopyImage);
    CS_CUSTOM(vkCmdBlitImage, s_BlitImage);
    CS_CUSTOM(vkCmdClearAttachments, s_ClearAttachments);
    CS_CUSTOM(vkCmdClearColorImage, s_ClearColorImage);
    CS_CUSTOM(vkCmdClearDepthStencilImage, s_ClearDepthStencilImage);
    // no pointers: the arguments are the record
    CS_PLAIN(vkCmdBindPipeline);
    CS_PLAIN(vkCmdBindIndexBuffer);
    CS_PLAIN(vkCmdDraw);
    CS_PLAIN(vkCmdDrawIndexed);
    CS_PLAIN(vkCmdDrawIndirect);
    CS_PLAIN(vkCmdDrawIndexedIndirect);
    CS_PLAIN(vkCmdDrawIndirectCount);
    CS_PLAIN(vkCmdDrawIndexedIndirectCount);
    CS_PLAIN(vkCmdDrawIndirectByteCountEXT);
    CS_PLAIN(vkCmdDispatch);
    CS_PLAIN(vkCmdDispatchIndirect);
    CS_PLAIN(vkCmdEndRendering);
    CS_PLAIN(vkCmdEndConditionalRenderingEXT);
    CS_PLAIN(vkCmdBeginQuery);
    CS_PLAIN(vkCmdEndQuery);
    CS_PLAIN(vkCmdBeginQueryIndexedEXT);
    CS_PLAIN(vkCmdEndQueryIndexedEXT);
    CS_PLAIN(vkCmdResetQueryPool);
    CS_PLAIN(vkCmdCopyQueryPoolResults);
    CS_PLAIN(vkCmdFillBuffer);
    CS_PLAIN(vkCmdWriteTimestamp);
    CS_PLAIN(vkCmdWriteTimestamp2);
    CS_PLAIN(vkCmdEndDebugUtilsLabelEXT);
    CS_PLAIN(vkCmdSetCheckpointNV);      // the marker is a value the driver hands back, not memory it reads
    CS_PLAIN(vkCmdWriteBufferMarkerAMD);
    CS_PLAIN(vkCmdSetCullMode);
    CS_PLAIN(vkCmdSetDepthBias);
    CS_PLAIN(vkCmdSetDepthBiasEnable);
    CS_PLAIN(vkCmdSetDepthBounds);
    CS_PLAIN(vkCmdSetDepthBoundsTestEnable);
    CS_PLAIN(vkCmdSetDepthCompareOp);
    CS_PLAIN(vkCmdSetDepthTestEnable);
    CS_PLAIN(vkCmdSetDepthWriteEnable);
    CS_PLAIN(vkCmdSetFrontFace);
    CS_PLAIN(vkCmdSetLineWidth);
    CS_PLAIN(vkCmdSetPrimitiveRestartEnable);
    CS_PLAIN(vkCmdSetPrimitiveTopology);
    CS_PLAIN(vkCmdSetRasterizerDiscardEnable);
    CS_PLAIN(vkCmdSetStencilCompareMask);
    CS_PLAIN(vkCmdSetStencilOp);
    CS_PLAIN(vkCmdSetStencilReference);
    CS_PLAIN(vkCmdSetStencilTestEnable);
    CS_PLAIN(vkCmdSetStencilWriteMask);
    // the rest: the ring first, then the driver
    CS_DIRECT(vkCmdBeginDebugUtilsLabelEXT);
    CS_DIRECT(vkCmdBeginTransformFeedbackEXT);
    CS_DIRECT(vkCmdEndTransformFeedbackEXT);
    CS_DIRECT(vkCmdBindTransformFeedbackBuffersEXT);
    CS_DIRECT(vkCmdCopyBufferToImage2);
    CS_DIRECT(vkCmdCopyImageToBuffer2);
    CS_DIRECT(vkCmdPipelineBarrier);
    CS_DIRECT(vkCmdResolveImage);
    CS_DIRECT(vkCmdSetDepthBias2EXT);
    CS_DIRECT(vkBeginCommandBuffer);
    CS_DIRECT(vkEndCommandBuffer);
    CS_DIRECT(vkQueueSubmit);
    CS_DIRECT(vkQueueSubmit2);
    CS_DIRECT(vkQueuePresentKHR);
    CS_DIRECT(vkQueueWaitIdle);
    CS_DIRECT(vkDeviceWaitIdle);
    CS_DIRECT(vkResetCommandPool);
    CS_DIRECT(vkAllocateCommandBuffers);
    CS_DIRECT(vkFreeCommandBuffers);
    CS_DIRECT(vkDestroyCommandPool);
    CS_DIRECT(vkResetDescriptorPool);
    CS_DIRECT(vkDestroyDescriptorPool);
    CS_DIRECT(vkDestroyPipeline);
    CS_DIRECT(vkDestroyPipelineLayout);
    CS_DIRECT(vkDestroyImageView);
    CS_DIRECT(vkDestroyBufferView);
    CS_DIRECT(vkDestroySampler);
    CS_DIRECT(vkDestroyQueryPool);
    CS_DIRECT(vkDestroyBuffer);
    CS_DIRECT(vkDestroyImage);
    CS_DIRECT(vkGetQueryPoolResults);
    g_installed.store(true, std::memory_order_release);
}

void cmd_thread_attach() {
    std::thread::id none{};
    if (!g_producer_tid.compare_exchange_strong(none, std::this_thread::get_id()))
        NXLOG_W("gfx", "cmd_thread: a second thread asked to record, ignored");
}

void cmd_thread_sync() {
    if (t_producer) { g_n_syncs.fetch_add(1, std::memory_order_relaxed); sync_now(); }
}

}  // namespace nxrt::gfx
