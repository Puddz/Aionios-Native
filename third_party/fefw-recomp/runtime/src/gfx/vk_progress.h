// SPDX-License-Identifier: GPL-3.0-or-later
// How far the graphics card got, for the report about a lost device ([gfx] progress_markers).
//
// NVIDIA's driver answers that with VK_NV_device_diagnostic_checkpoints; AMD's has no such call. With VK_AMD_buffer_marker the card itself
// writes a running number into a small buffer: "started" as soon as it reads the commands of a piece of work (top of pipe), "finished" once
// that piece and everything before it is done (bottom of pipe). The buffer is ordinary memory of the PC, so both numbers can still be read
// when the driver has given the device up. What each number stood for (a pass, a compute dispatch, a copy, the upscaler) is kept here.
//
// Each lane has one thread that records for it and a pair of numbers of its own: command buffers of different kinds are recorded at the same
// time but reach the card in another order, and frame generation runs on a queue of its own.
#pragma once
#include <volk.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace nxrt::gfx {

class ProgressMarkers {
public:
    enum Lane : uint32_t { kRender, kUploads, kPresent, kFrameGen, kOnce, kLanes };

    // The device was made with VK_AMD_buffer_marker. families: the queue families that will write markers. coherent: the device was made with
    // the feature deviceCoherentMemory (VK_AMD_device_coherent_memory), so that memory no cache of the card holds back may be used.
    static std::unique_ptr<ProgressMarkers> create(VkPhysicalDevice physical, VkDevice device, const std::vector<uint32_t>& families, bool coherent);
    ~ProgressMarkers();   // the device must be idle, or lost
    ProgressMarkers(const ProgressMarkers&) = delete;
    ProgressMarkers& operator=(const ProgressMarkers&) = delete;

    // A piece of work starts here / is over here. label is copied (up to 71 letters). Outside or inside a render pass.
    void begin(VkCommandBuffer cb, Lane lane, const char* label, uint64_t submission = 0);
    // may_go_on: a piece with the same label may follow in this command buffer and then counts as the same one. The card's note "finished" waits
    // for the next begin, so what is recorded in between (barriers, layout changes) counts as part of the piece (the game's picture is some 450 passes, every other one on the targets of the one before, and a note is not free).
    void end(VkCommandBuffer cb, Lane lane, bool may_go_on = false);
    // A draw of the render lane's open piece of work. The texts (shader hashes, null: none) must stay valid for good.
    void note_draw(const char* vs, const char* fs);

    // The device is lost: keep the numbers as they are now and record nothing more.
    void freeze();
    bool frozen() const { return frozen_.load(std::memory_order_acquire); }

    // One line: the newest piece started and the newest finished of each lane in use.
    std::string summary() const;
    // The same with what lies between the two, the draws of those passes, and what would have come next.
    std::string report() const;

    uint64_t written(Lane lane) const { return lanes_[lane].written.load(std::memory_order_acquire); }
    void numbers(Lane lane, uint64_t* started, uint64_t* finished) const;   // 0: none yet

private:
    struct Entry {
        std::atomic<uint64_t> n{0};   // written last: the entry is complete
        uint64_t frame = 0, submission = 0;
        uint64_t draw_from = 0, draw_to = 0;
        uint32_t times = 1;           // pieces in a row that count as this one
        char label[72] = {};
    };
    struct LaneState {
        std::unique_ptr<Entry[]> ring;
        uint64_t cap = 0;
        std::atomic<uint64_t> written{0};
        VkCommandBuffer cb = VK_NULL_HANDLE;      // of the newest piece
        bool open = false, over = false;         // the recording thread's own; over: ended, the card's note still to be recorded
        uint64_t lost_started = 0, lost_finished = 0;
    };
    struct Draw { const char* vs; const char* fs; };
    struct Copy { uint64_t n = 0, frame = 0, submission = 0, draw_from = 0, draw_to = 0; uint32_t times = 1; char label[72] = {}; };

    ProgressMarkers() = default;
    bool make_buffer(VkPhysicalDevice physical, const std::vector<uint32_t>& families, bool coherent);
    void read(Lane lane, uint64_t* started, uint64_t* finished) const;
    bool entry(Lane lane, uint64_t n, Copy* out) const;
    std::string line(Lane lane, uint64_t n, bool draws, size_t max_pairs) const;

    VkDevice device_ = VK_NULL_HANDLE;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    VkDeviceMemory memory_ = VK_NULL_HANDLE;
    const volatile uint32_t* words_ = nullptr;   // per lane kStride bytes: started, finished
    LaneState lanes_[kLanes];
    std::unique_ptr<Draw[]> draws_;
    std::atomic<uint64_t> draw_total_{0};
    std::atomic<bool> frozen_{false};
};

}  // namespace nxrt::gfx
