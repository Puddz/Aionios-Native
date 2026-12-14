// SPDX-License-Identifier: GPL-3.0-or-later
// Compile as C++20 with xc3/src and third_party/nxrecomp/recomp/include on the include path.
#include "xc3_vector.h"
#undef v_f1v
#include <cstdio>

int main() {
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
