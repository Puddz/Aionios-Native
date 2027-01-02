// SPDX-License-Identifier: GPL-3.0-or-later
// [gfx] progress_markers (src/gfx/vk_progress.h): the card's own account of how far it got, and what a lost device's report makes of it.
// No device is lost here: a piece of work that is begun and never ended looks the same to the report.
#include <cstdio>
#include <memory>
#include <string>

#include "nxrt/config.h"
#include "nxrt/diag.h"
#include "nxrt/gfx.h"
#include "test_framework.h"
#include "vk_progress.h"

using namespace nxrt;
using namespace nxrt::gfx;
using Marks = ProgressMarkers;

NXTEST_GROUP(gfx_progress)

namespace {

struct Setting {
    std::string old = config_get_str("gfx", "progress_markers", "auto");
    explicit Setting(const char* v) { config_set("gfx", "progress_markers", v); }
    ~Setting() { config_set("gfx", "progress_markers", old.c_str()); }
};

std::unique_ptr<Device> make(int validation) {
    DeviceDesc dd;
    dd.validation = validation;
    dd.headless = 1;
    std::string err;
    auto dev = Device::create(dd, &err);
    CHECK_MSG(dev != nullptr, err);
    return dev;
}

size_t at(const std::string& text, const char* what) {
    const size_t p = text.find(what);
    CHECK_MSG(p != std::string::npos, std::string("missing: ") + what + "\nin: " + text);
    return p;
}

}  // namespace

NXTEST(off_makes_no_markers) {
    Setting s("off");
    auto dev = make(0);
    REQUIRE(dev != nullptr);
    CHECK(dev->progress() == nullptr);
    CHECK(dev->submit_once([](VkCommandBuffer) {}));
}

NXTEST(numbers_come_back_from_the_card) {
    Setting s("on");
    auto dev = make(1);
    REQUIRE(dev != nullptr);
    Marks* m = dev->progress();
    if (!m) { nxtest::skip("the driver has no VK_AMD_buffer_marker"); return; }
    Buffer buf;
    REQUIRE(dev->create_buffer(1 << 20, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::GpuOnly, &buf, "progress test") == VK_SUCCESS);
    dev->validation_reset();
    for (int i = 0; i < 3; ++i) {
        CHECK(dev->submit_once([&](VkCommandBuffer cb) {
            m->begin(cb, Marks::kRender, "fill one", 7);
            vkCmdFillBuffer(cb, buf.buffer, 0, VK_WHOLE_SIZE, 1);
            m->end(cb, Marks::kRender);
            m->begin(cb, Marks::kRender, "fill two", 7);
            m->end(cb, Marks::kRender);
        }));
        uint64_t started = 0, finished = 0;
        m->numbers(Marks::kRender, &started, &finished);
        CHECK_EQ(started, static_cast<uint64_t>(2 * (i + 1)));
        CHECK_EQ(finished, static_cast<uint64_t>(2 * (i + 1)));
        m->numbers(Marks::kOnce, &started, &finished);      // submit_once marks itself
        CHECK_EQ(finished, static_cast<uint64_t>(i + 1));
        m->numbers(Marks::kPresent, &started, &finished);
        CHECK_EQ(finished, 0ull);
    }
    at(m->summary(), "render: all 6 finished");
    at(m->report(), "#6 [fill two]");
    if (dev->validation_enabled()) CHECK_EQ(dev->validation_stats().errors, 0ull);
    dev->destroy_buffer(buf);
}

// A command buffer that is recorded and never handed to the card.
struct Unsent {
    Device& dev;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    explicit Unsent(Device& d) : dev(d) {
        VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pi.queueFamilyIndex = dev.queue_family();
        if (vkCreateCommandPool(dev.device(), &pi, nullptr, &pool) != VK_SUCCESS) return;
        VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        if (vkAllocateCommandBuffers(dev.device(), &ai, &cb) != VK_SUCCESS) { cb = VK_NULL_HANDLE; return; }
        VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        vkBeginCommandBuffer(cb, &bi);
    }
    ~Unsent() { vkDestroyCommandPool(dev.device(), pool, nullptr); }
};

// A pass whose end the card never comes to, and work it never reads.
NXTEST(a_lost_device_names_the_open_pass) {
    Setting s("on");
    auto dev = make(0);      // the validation layer refuses the fault query on a healthy device
    REQUIRE(dev != nullptr);
    Marks* m = dev->progress();
    if (!m) { nxtest::skip("the driver has no VK_AMD_buffer_marker"); return; }
    Unsent later(*dev);
    REQUIRE(later.cb != VK_NULL_HANDLE);
    CHECK(dev->submit_once([&](VkCommandBuffer cb) {
        m->begin(cb, Marks::kRender, "pass 640x360 c1:37 d:0", 41);
        m->note_draw("aaaaaaaaaaaaaaaa", "bbbbbbbbbbbbbbbb");
        m->end(cb, Marks::kRender);
        m->begin(cb, Marks::kRender, "pass 1280x720 c6:37 d:130", 41);
        for (int i = 0; i < 3; ++i) m->note_draw("1111111111111111", "2222222222222222");
        m->note_draw("3333333333333333", nullptr);
    }));
    m->end(later.cb, Marks::kRender);
    m->begin(later.cb, Marks::kRender, "cs 12345678 8x8x1", 42);

    dev->note_device_lost(VK_ERROR_DEVICE_LOST, "unit test, the card is fine");
    CHECK(m->frozen());
    uint64_t started = 0, finished = 0;
    m->numbers(Marks::kRender, &started, &finished);
    CHECK_EQ(started, 2ull);
    CHECK_EQ(finished, 1ull);
    at(m->summary(), "render: started #2 [pass 1280x720 c6:37 d:130] frame");
    at(m->summary(), "finished #1 [pass 640x360 c1:37 d:0] frame");
    const std::string r = diag_extra_reports();      // what the log and the device-lost file get
    const size_t done = at(r, "finished       #1 [pass 640x360 c1:37 d:0]"), open = at(r, "NOT FINISHED   #2 [pass 1280x720 c6:37 d:130]"),
                 next = at(r, "not reached    #3 [cs 12345678 8x8x1]");
    CHECK(done < open && open < next);
    at(r, "submission 41, 4 draws: vs+fs 1111111111111111+2222222222222222 x3, 3333333333333333+- x1");

    m->begin(later.cb, Marks::kRender, "after the loss", 43);      // recorded no more
    CHECK_EQ(m->written(Marks::kRender), 3ull);
}

// Passes on the same targets, one after the other, are one piece of work; another label, or another submission, is not.
NXTEST(the_same_again_goes_on) {
    Setting s("on");
    auto dev = make(0);
    REQUIRE(dev != nullptr);
    Marks* m = dev->progress();
    if (!m) { nxtest::skip("the driver has no VK_AMD_buffer_marker"); return; }
    uint64_t started = 0, finished = 0;
    CHECK(dev->submit_once([&](VkCommandBuffer cb) {
        for (int i = 0; i < 3; ++i) {
            m->begin(cb, Marks::kRender, "pass A", 5);
            m->note_draw("aaaa", "bbbb");
            m->end(cb, Marks::kRender, true);
        }
    }));
    CHECK_EQ(m->written(Marks::kRender), 1ull);
    m->numbers(Marks::kRender, &started, &finished);
    CHECK_EQ(started, 1ull);
    CHECK_EQ(finished, 0ull);                                       // its note comes with the next piece
    at(m->report(), "NOT FINISHED   #1 [pass A] frame");
    at(m->report(), "3 of them in a row, 3 draws: vs+fs aaaa+bbbb x3");
    CHECK(dev->submit_once([&](VkCommandBuffer cb) {
        m->begin(cb, Marks::kRender, "pass A", 6);
        m->end(cb, Marks::kRender, true);
        m->begin(cb, Marks::kRender, "pass B", 6);
        m->end(cb, Marks::kRender);
        m->begin(cb, Marks::kRender, "pass B", 6);                  // ended for good before: a new one
        m->end(cb, Marks::kRender);
    }));
    m->numbers(Marks::kRender, &started, &finished);
    CHECK_EQ(started, 4ull);
    CHECK_EQ(finished, 4ull);
}

// More pieces of work than the ring holds, then a card that read on while the first of forty hangs: the oldest and the newest are named.
NXTEST(a_long_stretch_is_cut_short) {
    Setting s("on");
    auto dev = make(0);
    REQUIRE(dev != nullptr);
    Marks* m = dev->progress();
    if (!m) { nxtest::skip("the driver has no VK_AMD_buffer_marker"); return; }
    Unsent later(*dev);
    REQUIRE(later.cb != VK_NULL_HANDLE);
    CHECK(dev->submit_once([&](VkCommandBuffer cb) {
        for (int i = 1; i <= 9000; ++i) {
            m->begin(cb, Marks::kRender, ("work " + std::to_string(i)).c_str());
            m->end(cb, Marks::kRender);
        }
    }));
    at(m->summary(), "render: all 9000 finished");
    at(m->report(), "#9000 [work 9000]");
    CHECK(dev->submit_once([&](VkCommandBuffer cb) {
        for (int i = 1; i <= 40; ++i) {
            m->begin(cb, Marks::kRender, ("open " + std::to_string(i)).c_str());
            m->end(later.cb, Marks::kRender);
        }
    }));
    const std::string r = m->report();
    at(r, "started #9040, finished #9000, recorded up to #9040");
    at(r, "NOT FINISHED   #9001 [open 1]");
    at(r, "#9016 [open 16]");
    at(r, "... 16 more of them ...");
    at(r, "#9033 [open 33]");
    at(r, "#9040 [open 40]");
    CHECK(r.find("[open 17]") == std::string::npos && r.find("[open 32]") == std::string::npos);
}
