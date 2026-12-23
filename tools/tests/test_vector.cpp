// SPDX-License-Identifier: GPL-3.0-or-later
// Compile as C++20 with xc3/src and third_party/fefw-recomp/recomp/include on the include path.
#include "xc3_vector.h"
#undef v_f1v
#include <cstdio>

static unsigned builds;
static void build_planes(Ctx* c) {
    ++builds;
    for (unsigned i = 0; i < 6; ++i)
        std::memset(reinterpret_cast<void*>(c->x[1] + i * 32), 0, 20);
    c->v[7].w[3] = 123;
    c->v[25].w[0] = 456;
    c->fn = 789;
    c->x[8] = 42;
}

static bool check_planes() {
    Ctx c{};
    uint32_t src[20]{}, dst[48]{};
    c.x[0] = reinterpret_cast<uintptr_t>(src);
    c.x[1] = c.x[31] = reinterpret_cast<uintptr_t>(dst);
    xc3_planes(&c, build_planes);
    c.v[7].w[3] = c.v[25].w[0] = c.fn = c.x[8] = 0;
    c.v[8].w[0] = dst[5] = dst[44] = 99;
    xc3_planes(&c, build_planes);
    if (builds != 1 || dst[44] || dst[5] != 99 || c.v[8].w[0] != 99 ||
        c.v[7].w[3] != 123 || c.v[25].w[0] != 456 || c.fn != 789 || c.x[8] != 42) return false;
    for (unsigned i = 0; i < 15; ++i) {
        src[4 * (i / 3) + i % 3] = 0x80000000u;
        xc3_planes(&c, build_planes);
        if (builds != 2 + i) return false;
    }
    for (unsigned i = 0; i < 6; ++i) {
        dst[8 * i + 3] = 0x7fc00000u + i;
        xc3_planes(&c, build_planes);
        if (builds != 17 + i) return false;
    }
    c.x[0] = c.x[1];
    xc3_planes(&c, build_planes);
    xc3_planes(&c, build_planes);
    return builds == 24;
}

int main() {
    if (!check_planes()) return 1;
    // All signs, exponents, estimate indices and both values of the
    // discarded bit, at both ends of each bucket. Include in-place calls.
    for (unsigned hi = 0; hi < 65536; ++hi) {
        V128 input{};
        input.w[0] = hi << 16;
        input.w[1] = input.w[0] | 65535;
        input.w[2] = input.w[0] | 32768;
        input.w[3] = input.w[0] | 32767;
        for (int lanes : {2, 4}) {
            V128 expected{}, actual = input;
            v_f1v(&expected, &input, F1_RSQRTE, 0, lanes);
            xc3_unary(&actual, &actual, F1_RSQRTE, 0, lanes);
            if (std::memcmp(&actual, &expected, sizeof actual)) {
                std::fprintf(stderr, "RSQRTE mismatch at %04x, %d lanes\n", hi, lanes);
                return 1;
            }
        }
    }
}
