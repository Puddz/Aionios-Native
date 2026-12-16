// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace combat {
// The subscriber copies these callbacks before dispatch starts. They remain
// valid until destroy returns. No file access is required on the UI thread.
struct SettingsV1 {
    std::uint32_t version=1, size=sizeof(SettingsV1);
    int (*read)(const char*,int) noexcept{};
    bool (*write)(const char*,int) noexcept{};
};
using ConfigureV1=int (*)(void*,const SettingsV1*) noexcept;
}
