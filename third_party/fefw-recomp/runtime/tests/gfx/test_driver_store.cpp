// SPDX-License-Identifier: GPL-3.0-or-later
// [gfx] driver_store (use_own_driver_store in src/gfx/vk_device.cpp): the folder in which NVIDIA's driver keeps the shaders it compiled for this
// process. The driver reads the setting when it is loaded, and a window for Vulkan loads it before there is a device; a game set it with the
// device, and its driver went on using the folder of all programs. The first case opens a window (hidden) and looks where the driver writes. It
// needs a process without the driver, so it is skipped when groups before it have loaded that.
#include <windows.h>
#include <winioctl.h>

#include <chrono>
#include <cstdio>
#include <cwchar>
#include <filesystem>
#include <string>
#include <system_error>
#include <thread>

#include "nvn_app.h"
#include "nxrt/config.h"
#include "nxrt/platform.h"
NXTEST_GROUP(gfx_driver_store)

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

constexpr const wchar_t* kVariable = L"__GL_SHADER_DISK_CACHE_PATH";

std::wstring variable() {
    wchar_t b[1024] = {};
    size_t n = 0;
    return _wgetenv_s(&n, b, kVariable) == 0 ? std::wstring(b) : std::wstring();
}

// An empty folder for one case, named in the setting. Afterwards the setting is empty again and the variable is not set.
struct Store {
    fs::path dir;
    explicit Store(const char* name) : dir(fs::temp_directory_path() / "nxrt_test_driver_store" / name) {
        std::error_code ec;
        fs::remove_all(dir, ec);
        nxrt::config_set("gfx", "driver_store", dir.string().c_str());
        _wputenv_s(kVariable, L"");
    }
    ~Store() {
        nxrt::config_set("gfx", "driver_store", "");
        _wputenv_s(kVariable, L"");
    }
    uint64_t bytes() const { return nxrt::gfx::driver_store_files(dir); }
    // A file of n bytes that takes no room on the disk.
    fs::path file(const char* name, uint64_t n) const {
        std::error_code ec;
        const fs::path p = dir / name;
        fs::create_directories(p.parent_path(), ec);
        const HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        DWORD got = 0;
        LARGE_INTEGER end;
        end.QuadPart = static_cast<LONGLONG>(n);
        CHECK(DeviceIoControl(h, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &got, nullptr) && SetFilePointerEx(h, end, nullptr, FILE_BEGIN) && SetEndOfFile(h));
        CloseHandle(h);
        return p;
    }
};

}  // namespace

NXTEST(a_window_sets_it_before_the_driver_is_loaded) {
    if (GetModuleHandleW(L"nvoglv64.dll")) { nxtest::skip("the graphics driver is loaded already: run this group alone"); return; }
    Store store("window");
    REQUIRE(nxrt::platform::init());
    nxrt::platform::WindowDesc d;
    d.width = 320;
    d.height = 180;
    d.hidden = true;
    REQUIRE(nxrt::platform::create_window(d));
    CHECK(variable() == store.dir.wstring());
    std::printf("    the window loaded NVIDIA's driver: %s\n", GetModuleHandleW(L"nvoglv64.dll") ? "yes" : "no");
    {
        nvnapp::App app;
        nvnapp::App::Opts o;
        o.width = o.height = 16;
        REQUIRE(app.init(o));
        if (app.dev->properties().vendorID == 0x10DE) {
            const auto t0 = std::chrono::steady_clock::now();
            while (!store.bytes() && std::chrono::steady_clock::now() - t0 < 5s) std::this_thread::sleep_for(50ms);
            std::printf("    %llu bytes in its folder\n", static_cast<unsigned long long>(store.bytes()));
            CHECK(store.bytes() > 0);
        }
        app.shutdown();
    }
    nxrt::platform::destroy_window();
    nxrt::platform::shutdown();
}

// Nothing but the driver's files (the layout the first case found in use) is counted or deleted: a player may name any folder.
NXTEST(more_than_2_gib_starts_empty) {
    Store store("large");
    const std::string d1 = "GLCache/c30d67effd5a80bf51a0817799acf3c8/6c8bfdf7ca004d23/", d2 = "GLCache/c30d67effd5a80bf51a0817799acf3c8/0123456789abcdef/";
    const fs::path a = store.file((d1 + "31beac02682ee314.bin").c_str(), (2ull << 30) - 64), b = store.file((d1 + "31beac02682ee314.toc").c_str(), 1);
    const fs::path film = store.file("films/holiday.bin", 3ull << 30), other = store.file((d1 + "notes.bin").c_str(), 5), top = store.file("31beac02682ee314.bin", 5);
    CHECK_EQ(store.bytes(), (2ull << 30) - 63);
    nxrt::gfx::use_own_driver_store();
    CHECK(fs::exists(a) && fs::exists(b));                    // up to 2 GiB everything stays
    CHECK(variable() == store.dir.wstring());

    const fs::path c = store.file((d2 + "31beac02682ee314.bin").c_str(), 128);
    nxrt::gfx::use_own_driver_store();
    CHECK(fs::exists(a) && fs::exists(c));                    // set already: a second call does nothing
    _wputenv_s(kVariable, L"");
    nxrt::gfx::use_own_driver_store();
    CHECK(!fs::exists(a) && !fs::exists(b) && !fs::exists(c));
    CHECK(fs::exists(film) && fs::exists(other) && fs::exists(top));
    CHECK(variable() == store.dir.wstring());
    std::error_code ec;
    fs::remove_all(store.dir, ec);
}

NXTEST(left_alone_when_not_wanted_or_set_outside) {
    Store store("unused");
    _wputenv_s(kVariable, L"C:\\somewhere\\else");
    nxrt::gfx::use_own_driver_store();
    CHECK(variable() == L"C:\\somewhere\\else");
    CHECK(!fs::exists(store.dir));
    _wputenv_s(kVariable, L"");
    nxrt::config_set("gfx", "driver_store", "");
    nxrt::gfx::use_own_driver_store();
    CHECK(variable().empty());
}
