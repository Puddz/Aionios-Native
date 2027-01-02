// SPDX-License-Identifier: GPL-3.0-or-later
// See vk_progress.h. Written from the Vulkan specification (VK_AMD_buffer_marker, VK_AMD_device_coherent_memory).
#include "vk_progress.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "nxrt/diag.h"
#include "nxrt/log.h"

namespace nxrt::gfx {
namespace {

constexpr const char* kTag = "gfx.progress";
constexpr VkDeviceSize kStride = 64;            // a lane's two numbers have a cache line of their own
constexpr uint64_t kDraws = 1u << 15;           // some frames of draws
constexpr const char* kLaneName[ProgressMarkers::kLanes] = {"render", "uploads", "present", "frame generation", "single jobs"};
constexpr uint64_t kCap[ProgressMarkers::kLanes] = {8192, 1024, 1024, 256, 64};

// The device whose report the log asks for (a test may make several, one after the other).
std::mutex g_active_mu;
const ProgressMarkers* g_active = nullptr;

std::string active_report() {
    std::unique_lock<std::mutex> lk(g_active_mu, std::try_to_lock);
    return lk.owns_lock() && g_active ? g_active->report() : std::string();
}

// The card writes the low half of a number that is never more than one ring ahead of what was recorded.
uint64_t whole_number(uint32_t low, uint64_t written) {
    const uint32_t behind = static_cast<uint32_t>(written) - low;
    return behind <= written && behind < 0x80000000u ? written - behind : 0;
}

}  // namespace

std::unique_ptr<ProgressMarkers> ProgressMarkers::create(VkPhysicalDevice physical, VkDevice device, const std::vector<uint32_t>& families, bool coherent) {
    if (!vkCmdWriteBufferMarkerAMD) return nullptr;
    std::unique_ptr<ProgressMarkers> p(new ProgressMarkers());
    p->device_ = device;
    if (!p->make_buffer(physical, families, coherent)) return nullptr;
    for (uint32_t i = 0; i < kLanes; ++i) {
        p->lanes_[i].cap = kCap[i];
        p->lanes_[i].ring = std::make_unique<Entry[]>(static_cast<size_t>(kCap[i]));
    }
    p->draws_ = std::make_unique<Draw[]>(static_cast<size_t>(kDraws));
    {
        std::lock_guard<std::mutex> lk(g_active_mu);
        g_active = p.get();
    }
    static const bool registered = (diag_add_report(active_report), true);
    (void)registered;
    return p;
}

ProgressMarkers::~ProgressMarkers() {
    {
        std::lock_guard<std::mutex> lk(g_active_mu);
        if (g_active == this) g_active = nullptr;
    }
    if (buffer_) vkDestroyBuffer(device_, buffer_, nullptr);
    if (memory_) vkFreeMemory(device_, memory_, nullptr);
}

bool ProgressMarkers::make_buffer(VkPhysicalDevice physical, const std::vector<uint32_t>& families, bool coherent) {
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = kStride * kLanes;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bi.sharingMode = families.size() > 1 ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE;
    if (families.size() > 1) {
        bi.queueFamilyIndexCount = static_cast<uint32_t>(families.size());
        bi.pQueueFamilyIndices = families.data();
    }
    if (vkCreateBuffer(device_, &bi, nullptr, &buffer_) != VK_SUCCESS) return false;
    VkMemoryRequirements need = {};
    vkGetBufferMemoryRequirements(device_, buffer_, &need);
    VkPhysicalDeviceMemoryProperties props = {};
    vkGetPhysicalDeviceMemoryProperties(physical, &props);
    // Memory of the PC that both sides see without a flush; if the card can write it past its own caches, better still: a card that hangs
    // does not write its caches back.
    uint32_t type = UINT32_MAX;
    int best = -1;
    for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
        const VkMemoryPropertyFlags f = props.memoryTypes[i].propertyFlags;
        constexpr VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        if (!(need.memoryTypeBits & (1u << i)) || (f & want) != want || (f & VK_MEMORY_PROPERTY_PROTECTED_BIT)) continue;
        const bool uncached = (f & (VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD | VK_MEMORY_PROPERTY_DEVICE_UNCACHED_BIT_AMD)) != 0;
        if (uncached && !coherent) continue;
        const int score = (uncached ? 4 : 0) + (f & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT ? 0 : 2) + (f & VK_MEMORY_PROPERTY_HOST_CACHED_BIT ? 1 : 0);
        if (score > best) best = score, type = i;
    }
    if (type == UINT32_MAX) return false;
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = need.size;
    ai.memoryTypeIndex = type;
    void* mapped = nullptr;
    if (vkAllocateMemory(device_, &ai, nullptr, &memory_) != VK_SUCCESS || vkBindBufferMemory(device_, buffer_, memory_, 0) != VK_SUCCESS ||
        vkMapMemory(device_, memory_, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS)
        return false;
    std::memset(mapped, 0, static_cast<size_t>(bi.size));
    words_ = static_cast<const volatile uint32_t*>(mapped);
    NXLOG_I(kTag, "the card's progress is marked (VK_AMD_buffer_marker, memory type %u, flags 0x%x)", type, props.memoryTypes[type].propertyFlags);
    return true;
}

void ProgressMarkers::begin(VkCommandBuffer cb, Lane lane, const char* label, uint64_t submission) {
    if (!cb || frozen()) return;
    LaneState& l = lanes_[lane];
    if (l.open && l.over) {
        Entry& o = l.ring[l.written.load(std::memory_order_relaxed) % l.cap];
        if (label && l.cb == cb && o.submission == submission && !std::strcmp(o.label, label)) {
            l.over = false;
            ++o.times;
            return;
        }
    }
    if (l.open) end(cb, lane);
    const uint64_t n = l.written.load(std::memory_order_relaxed) + 1;
    Entry& e = l.ring[n % l.cap];
    e.n.store(0, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    e.frame = diag_frame_count();
    e.submission = submission;
    e.draw_from = e.draw_to = lane == kRender ? draw_total_.load(std::memory_order_relaxed) : 0;
    e.times = 1;
    size_t i = 0;
    for (; label && label[i] && i + 1 < sizeof e.label; ++i) e.label[i] = label[i];
    e.label[i] = 0;
    e.n.store(n, std::memory_order_release);
    l.written.store(n, std::memory_order_release);
    l.open = true;
    l.cb = cb;
    vkCmdWriteBufferMarkerAMD(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, buffer_, kStride * lane, static_cast<uint32_t>(n));
}

void ProgressMarkers::end(VkCommandBuffer cb, Lane lane, bool may_go_on) {
    LaneState& l = lanes_[lane];
    if (!cb || !l.open || frozen()) return;
    l.open = l.over = may_go_on;
    const uint64_t n = l.written.load(std::memory_order_relaxed);
    if (lane == kRender) l.ring[n % l.cap].draw_to = draw_total_.load(std::memory_order_relaxed);
    if (may_go_on) return;
    vkCmdWriteBufferMarkerAMD(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, buffer_, kStride * lane + 4, static_cast<uint32_t>(n));
}

void ProgressMarkers::note_draw(const char* vs, const char* fs) {
    const uint64_t n = draw_total_.load(std::memory_order_relaxed);
    draws_[n % kDraws] = {vs, fs};
    draw_total_.store(n + 1, std::memory_order_release);
}

void ProgressMarkers::freeze() {
    if (frozen()) return;
    for (uint32_t i = 0; i < kLanes; ++i) read(static_cast<Lane>(i), &lanes_[i].lost_started, &lanes_[i].lost_finished);
    frozen_.store(true, std::memory_order_release);
}

void ProgressMarkers::read(Lane lane, uint64_t* started, uint64_t* finished) const {
    const uint32_t at = static_cast<uint32_t>(kStride / 4) * lane;
    const uint32_t f = words_[at + 1];      // this one first: what is finished has started
    std::atomic_thread_fence(std::memory_order_seq_cst);
    const uint32_t s = words_[at];
    const uint64_t w = lanes_[lane].written.load(std::memory_order_acquire);
    *started = s ? whole_number(s, w) : 0;
    *finished = f ? whole_number(f, w) : 0;
}

void ProgressMarkers::numbers(Lane lane, uint64_t* started, uint64_t* finished) const {
    if (frozen()) *started = lanes_[lane].lost_started, *finished = lanes_[lane].lost_finished;
    else read(lane, started, finished);
}

bool ProgressMarkers::entry(Lane lane, uint64_t n, Copy* out) const {
    const LaneState& l = lanes_[lane];
    const Entry& e = l.ring[n % l.cap];
    if (!n || e.n.load(std::memory_order_acquire) != n) return false;
    out->n = n;
    out->frame = e.frame;
    out->submission = e.submission;
    out->draw_from = e.draw_from;
    out->draw_to = e.draw_to;
    out->times = e.times;
    std::memcpy(out->label, e.label, sizeof out->label);
    out->label[sizeof out->label - 1] = 0;
    std::atomic_thread_fence(std::memory_order_acquire);
    return e.n.load(std::memory_order_relaxed) == n;      // not written over meanwhile
}

std::string ProgressMarkers::line(Lane lane, uint64_t n, bool draws, size_t max_pairs) const {
    char b[256];
    Copy c;
    if (!n) return "none yet";
    if (!entry(lane, n, &c)) {
        std::snprintf(b, sizeof b, "#%llu (no longer known)", static_cast<unsigned long long>(n));
        return b;
    }
    std::string out;
    std::snprintf(b, sizeof b, "#%llu [%s] frame %llu", static_cast<unsigned long long>(n), c.label, static_cast<unsigned long long>(c.frame));
    out = b;
    if (c.submission) {
        std::snprintf(b, sizeof b, " submission %llu", static_cast<unsigned long long>(c.submission));
        out += b;
    }
    if (c.times > 1) {
        std::snprintf(b, sizeof b, ", %u of them in a row", c.times);
        out += b;
    }
    if (!draws || lane != kRender) return out;
    const uint64_t total = draw_total_.load(std::memory_order_acquire);
    // a pass still being recorded has no last draw yet
    const uint64_t to = lanes_[lane].written.load(std::memory_order_acquire) == n && c.draw_to == c.draw_from ? total : c.draw_to;
    if (to <= c.draw_from) return out;
    std::snprintf(b, sizeof b, ", %llu draws", static_cast<unsigned long long>(to - c.draw_from));
    out += b;
    if (total - c.draw_from > kDraws) return out + " (their shaders are no longer known)";
    struct Pair { Draw d; uint64_t count; };
    std::vector<Pair> pairs;                              // in the order of their first draw
    for (uint64_t i = c.draw_from; i < to; ++i) {
        const Draw d = draws_[i % kDraws];
        auto it = std::find_if(pairs.begin(), pairs.end(), [&](const Pair& p) { return p.d.vs == d.vs && p.d.fs == d.fs; });
        if (it == pairs.end()) pairs.push_back({d, 1});
        else ++it->count;
    }
    for (size_t i = 0; i < pairs.size() && i < max_pairs; ++i) {
        std::snprintf(b, sizeof b, "%s %.20s+%.20s x%llu", i ? "," : ": vs+fs", pairs[i].d.vs ? pairs[i].d.vs : "-", pairs[i].d.fs ? pairs[i].d.fs : "-",
                      static_cast<unsigned long long>(pairs[i].count));
        out += b;
    }
    if (pairs.size() > max_pairs) {
        std::snprintf(b, sizeof b, " and %zu more pairs", pairs.size() - max_pairs);
        out += b;
    }
    return out;
}

std::string ProgressMarkers::summary() const {
    std::string out;
    char b[96];
    for (uint32_t i = 0; i < kLanes; ++i) {
        const Lane lane = static_cast<Lane>(i);
        const uint64_t w = written(lane);
        if (!w) continue;
        uint64_t s = 0, f = 0;
        numbers(lane, &s, &f);
        if (!out.empty()) out += "; ";
        out += kLaneName[i];
        if (f == w) {
            std::snprintf(b, sizeof b, ": all %llu finished", static_cast<unsigned long long>(w));
            out += b;
            continue;
        }
        out += ": started " + line(lane, s, false, 0) + ", finished " + line(lane, f, false, 0);
        std::snprintf(b, sizeof b, ", %llu recorded after", static_cast<unsigned long long>(w - std::max(s, f)));
        out += b;
    }
    return out.empty() ? "nothing marked yet" : out;
}

std::string ProgressMarkers::report() const {
    std::string out = "\n--- how far the card got ([gfx] progress_markers; started: its commands were read, finished: it and all before it is done; the barriers after a pass count as part of it) ---\n";
    bool any = false;
    char b[160];
    for (uint32_t i = 0; i < kLanes; ++i) {
        const Lane lane = static_cast<Lane>(i);
        const uint64_t w = written(lane);
        if (!w) continue;
        any = true;
        uint64_t s = 0, f = 0;
        numbers(lane, &s, &f);
        std::snprintf(b, sizeof b, "%s: started #%llu, finished #%llu, recorded up to #%llu", kLaneName[i], static_cast<unsigned long long>(s),
                      static_cast<unsigned long long>(f), static_cast<unsigned long long>(w));
        out += b;
        if (f == w) {
            out += " (all done)\n";
            if (lane == kRender) out += "  last finished  " + line(lane, f, true, 6) + "\n";
            continue;
        }
        out += "\n";
        for (uint64_t n = f > 3 ? f - 3 : 1; n <= f; ++n) out += "  finished       " + line(lane, n, true, 4) + "\n";
        if (s <= f) {
            out += "  (nothing open: the card stopped in the barriers and uploads between two pieces of work, or had not read on yet)\n";
        } else {
            // the oldest is the likely culprit: what came after it was only read, or ran beside it
            const uint64_t open = s - f;
            for (uint64_t n = f + 1; n <= s; ++n) {
                if (open > 24 && n == f + 17) {
                    std::snprintf(b, sizeof b, "  ... %llu more of them ...\n", static_cast<unsigned long long>(open - 24));
                    out += b;
                    n = s - 7;
                }
                out += (n == f + 1 ? "  NOT FINISHED   " : "  not finished   ") + line(lane, n, true, n == f + 1 ? 40 : 8) + "\n";
            }
        }
        const uint64_t next = std::max(s, f);
        for (uint64_t n = next + 1; n <= w && n <= next + 3; ++n) out += "  not reached    " + line(lane, n, true, 4) + "\n";
    }
    return any ? out : out + "(nothing marked yet)\n";
}

}  // namespace nxrt::gfx
