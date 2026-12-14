// SPDX-License-Identifier: GPL-3.0-or-later
#include "nvn_submission_cache.h"
#include "test_framework.h"

NXTEST_GROUP(gfx_nvn_submission_cache)

using namespace nxrt::nvn::be::gpu;

NXTEST(geometry_merges_only_adjacent_ranges_and_flushes_in_order) {
    GeometryBatch batch;
    auto a = reinterpret_cast<VkBuffer>(1);
    auto b = reinterpret_cast<VkBuffer>(2);
    auto c = reinterpret_cast<VkBuffer>(3);
    std::vector<VkBufferCopy> copies;
    unsigned calls = 0;
    auto emit = [&](VkBuffer, VkBuffer, unsigned n, const VkBufferCopy* regions) {
        ++calls;
        copies.insert(copies.end(), regions, regions + n);
    };
    batch.append(emit, a, b, {0, 0, 4});
    batch.append(emit, a, b, {4, 4, 4});
    batch.append(emit, a, b, {16, 8, 4});
    batch.append(emit, a, b, {20, 20, 4});
    CHECK_EQ(calls, 0u);
    batch.append(emit, a, b, {24, 20, 4});
    CHECK_EQ(calls, 1u);
    CHECK_EQ(copies.size(), 3u);
    CHECK_EQ(copies.at(0).size, 8u);
    CHECK_EQ(copies.at(1).srcOffset, 16u);
    batch.append(emit, a, b, {28, 0, 4});
    batch.append(emit, c, b, {32, 4, 4});
    batch.append(emit, c, a, {36, 8, 4});
    CHECK_EQ(calls, 4u);
    batch.flush(emit);
    batch.flush(emit);
    CHECK_EQ(calls, 5u);
    CHECK_EQ(copies.size(), 7u);
}

NXTEST(full_batch_preserves_the_next_region) {
    GeometryBatch batch;
    auto a = reinterpret_cast<VkBuffer>(1);
    auto b = reinterpret_cast<VkBuffer>(2);
    unsigned total = 0;
    auto emit = [&](VkBuffer, VkBuffer, unsigned n, const VkBufferCopy*) { total += n; };
    for (unsigned i = 0; i < 33; ++i) batch.append(emit, a, b, {i * 4, i * 8, 4});
    CHECK_EQ(total, 32u);
    batch.flush(emit);
    CHECK_EQ(total, 33u);
}

NXTEST(sets_are_unique_until_rewind_and_stay_with_their_layout) {
    ReusableSets slot;
    auto a = reinterpret_cast<VkDescriptorSetLayout>(1);
    auto b = reinterpret_cast<VkDescriptorSetLayout>(2);
    uintptr_t id = 0;
    auto allocate = [&] { return reinterpret_cast<VkDescriptorSet>(++id); };
    CHECK(!slot.rewind(1, 0, 0));
    CHECK(!slot.take(a, [] { return VkDescriptorSet{}; }));
    auto first = slot.take(a, allocate);
    auto second = slot.take(a, allocate);
    auto other = slot.take(b, allocate);
    CHECK(first != second && first != other && second != other);
    CHECK(slot.rewind(1, 0, 3));
    CHECK(slot.take(b, allocate) == other);
    CHECK(slot.take(a, allocate) == first);
    CHECK(slot.take(a, allocate) == second);
    CHECK_EQ(id, 3u);
    CHECK(!slot.rewind(2, 0, 3));
    CHECK(slot.take(a, allocate) != first);
    CHECK(!slot.rewind(2, 1, 1));
    CHECK(!slot.rewind(2, 0, 257));
    slot.reusable_count = 8193;
    CHECK(!slot.rewind(2, 0, 8193));
    CHECK_EQ(slot.reusable_count, 0u);
}
