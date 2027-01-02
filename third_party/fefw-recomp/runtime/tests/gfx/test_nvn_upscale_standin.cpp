// SPDX-License-Identifier: GPL-3.0-or-later
// The stand-in for the SDK's very large upscaler shaders (nvn_upscale_standin.h): which shaders, and the numbers of one dispatch.
#include <limits>
#include <set>

#include "nvn_upscale_standin.h"
#include "test_framework.h"

using namespace nxrt::nvn;

NXTEST_GROUP(gfx_nvn_upscale_standin)

namespace {
// The whole 2560x1440 target, as the game pushes it.
UpscalerPush whole() {
    UpscalerPush p{};
    p.src[2] = 1279, p.src[3] = 719;
    p.dst[2] = 2559, p.dst[3] = 1439;
    p.inverse[0] = 1.0f / 1280, p.inverse[1] = 1.0f / 720, p.inverse[2] = 1.0f / 2560, p.inverse[3] = 1.0f / 1440;
    p.uv[0] = p.uv[1] = 1.0f;
    return p;
}
}  // namespace

NXTEST(ten_enlargements_each_with_and_without_linear_light) {
    std::set<std::string_view> seen;
    for (const UpscalerShader& s : kUpscalers) CHECK(s.hash.size() == 16 && seen.insert(s.hash).second);
    CHECK_EQ(seen.size(), size_t(20));
    for (size_t i = 0; i < std::size(kUpscalers); i += 2) {
        CHECK(!kUpscalers[i].linear && kUpscalers[i + 1].linear);
        CHECK_EQ(kUpscalers[i].shift, kUpscalers[i + 1].shift);
    }
    CHECK_EQ(upscaler_index("6139946183e76e3d"), 15);
    CHECK_EQ(upscaler_index("0000000000000000"), -1);
}

NXTEST(at_the_games_size_each_pixel_is_the_games_pixel) {
    UpscaleStandin n;
    REQUIRE(upscale_standin_numbers(kUpscalers[15], whole(), 1.0f, 1.0f, 2560, 1440, &n));
    CHECK(n.area[0] == 0 && n.area[1] == 0 && n.area[2] == 2560 && n.area[3] == 1440);
    CHECK(n.step[0] == 1.0f && n.step[1] == 1.0f && n.step[2] == -0.5f && n.step[3] == -0.5f);
    CHECK(n.size[0] == 1.0f / 2560 && n.size[1] == 1.0f / 1440 && n.size[2] == 1.0f);
    REQUIRE(upscale_standin_numbers(kUpscalers[14], whole(), 1.0f, 1.0f, 2560, 1440, &n));
    CHECK_EQ(n.size[2], 0.0f);
}

NXTEST(a_larger_image_is_covered_whole_and_at_the_same_place) {
    UpscaleStandin n;
    REQUIRE(upscale_standin_numbers(kUpscalers[14], whole(), 1.5f, 1.5f, 3840, 2160, &n));
    CHECK(n.area[2] == 3840 && n.area[3] == 2160);
    // three pixels of the image lie on two of the game's: the middles of 0, 1, 2 are at 1/3, 1, 5/3 of the game's pixels from the edge
    for (const int i : {0, 1, 2}) CHECK(std::fabs(float(i) * n.step[0] + n.step[2] - ((float(i) + 0.5f) / 1.5f - 0.5f - 0.5f)) < 1e-5f);
}

NXTEST(a_part_of_the_target_stays_a_part) {
    UpscalerPush p = whole();
    p.dst[0] = 101, p.dst[1] = 50, p.dst[2] = 1000, p.dst[3] = 699;
    UpscaleStandin n;
    REQUIRE(upscale_standin_numbers(kUpscalers[14], p, 1.0f, 1.0f, 2560, 1440, &n));
    CHECK(n.area[0] == 101 && n.area[1] == 50 && n.area[2] == 1001 && n.area[3] == 700);
    REQUIRE(upscale_standin_numbers(kUpscalers[14], p, 2.0f, 2.0f, 5120, 2880, &n));
    CHECK(n.area[0] == 202 && n.area[1] == 100 && n.area[2] == 2002 && n.area[3] == 1400);
    p.dst[2] = 4000;                                          // never past the image
    REQUIRE(upscale_standin_numbers(kUpscalers[14], p, 1.0f, 1.0f, 2560, 1440, &n));
    CHECK_EQ(n.area[2], 2560 - 101);
}

NXTEST(numbers_that_make_no_sense_are_refused) {
    UpscaleStandin n;
    UpscalerPush p = whole();
    p.dst[2] = -1;
    CHECK(!upscale_standin_numbers(kUpscalers[0], p, 1.0f, 1.0f, 2560, 1440, &n));
    p = whole();
    p.dst[0] = 2560;
    CHECK(!upscale_standin_numbers(kUpscalers[0], p, 1.0f, 1.0f, 2560, 1440, &n));
    p = whole();
    p.inverse[2] = std::numeric_limits<float>::infinity();
    CHECK(!upscale_standin_numbers(kUpscalers[0], p, 1.0f, 1.0f, 2560, 1440, &n));
}
