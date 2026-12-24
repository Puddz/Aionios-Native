// SPDX-License-Identifier: GPL-3.0-or-later
// amiibo from a file: a dump of a figure's tag takes the place of the figure on the reader.
//
// The player puts dumps of their own figures into the folder "amiibo" of the data folder ([amiibo] dir) and chooses one of them
// ([amiibo] file). While one is chosen it counts as a reader, and a Pro Controller is left alone. The choice and the file are read while the
// game looks for a figure, so another one can be chosen meanwhile. Nothing is ever written to a file.
//
// The chosen figure lies on the reader until the game has read it once. XC3 looks for the next one as soon as its message about the last is
// closed: a figure that stayed there would be read again without end, and the player would never get to leave the page. It is laid on again
// when the game gives up looking (the page was left), or when another file was chosen in between.
//
// A dump holds the 135 pages of the figure's NTAG215 as they are on it. What the services answer from it, the UID and the figure's id, is
// not encrypted; the rest is not looked at.
#include "amiibo.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <system_error>

#include "nxrt/config.h"
#include "nxrt/log.h"

namespace nxrt::services::amiibo {
namespace {

namespace fs = std::filesystem;
constexpr const wchar_t* kFileReader = L"file";

// The sizes dumps come in: the whole tag, without its last two pages (the password), or with the tag's 32-byte signature behind it.
constexpr bool dump_size(uintmax_t bytes) { return bytes == 540 || bytes == 532 || bytes == 572; }

std::mutex g_read_mutex;
std::string g_read;                             // the chosen file the game has read already
std::atomic<int64_t> g_choosing_until{0};       // steady_clock ms

int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

fs::path folder() { return fs::u8path(config_get_str("amiibo", "dir", "amiibo")); }

// Waits a moment, or until the scan is stopped.
void pause(std::stop_token stop) {
    std::mutex mutex;
    std::condition_variable_any gate;
    std::unique_lock lock(mutex);
    gate.wait_for(lock, stop, std::chrono::milliseconds(200), [] { return false; });
}

}  // namespace

std::string chosen_file() { return config_get_str("amiibo", "file", ""); }

std::vector<std::string> files() {
    std::vector<std::string> out;
    std::error_code ec;
    for (fs::directory_iterator it(folder(), ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e;
        if (!it->is_regular_file(e) || !dump_size(it->file_size(e)) || e) continue;
        try {
            const auto name = it->path().filename().u8string();
            out.emplace_back(name.begin(), name.end());
        } catch (const std::system_error&) {}       // a name that is no text (half a character): it cannot be written into the settings
    }
    std::sort(out.begin(), out.end());
    return out;
}

const char* read_file(const std::string& name, Tag& tag) {
    const fs::path given = fs::u8path(name);
    if (given.empty() || given.filename() != given) return "is not the name of a file in the amiibo folder";
    const fs::path path = folder() / given;
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return "is not in the amiibo folder";
    const uintmax_t size = fs::file_size(path, ec);
    if (ec || !dump_size(size)) return "is not a dump of an amiibo (one has 540, 532 or 572 bytes)";
    Tag read{};
    const auto want = static_cast<std::streamsize>(std::min<uintmax_t>(size, read.size()));
    std::ifstream in(path, std::ios::binary);
    if (!in.read(reinterpret_cast<char*>(read.data()), want)) return "cannot be read";
    // The same two bytes a scan by a controller checks: the first of the encrypted part, and the last of the figure's id.
    if (read[0x10] != 0xa5 || read[0x5b] != 2) return "is not a dump as read from the figure (is it decrypted?)";
    tag = read;
    return nullptr;
}

void choosing() { g_choosing_until = now_ms() + 500; }

std::wstring find_reader() {
    if (chosen_file().empty()) {
        // With files there but none chosen, and no controller: one can still be chosen while the game waits for a figure.
        const std::wstring controller = find_controller();
        if (!controller.empty() || files().empty()) return controller;
    }
    return kFileReader;
}

std::optional<Tag> scan_reader(const std::wstring& path, std::stop_token stop) {
    if (path != kFileReader) return scan(path, stop);
    std::string refused;
    for (; !stop.stop_requested(); pause(stop)) {
        const std::string name = chosen_file();
        std::lock_guard lock(g_read_mutex);
        if (name != g_read) g_read.clear();
        // The menu's list goes through the files one by one: none is read before the player has left it.
        if (name.empty() || name == g_read || now_ms() < g_choosing_until) continue;
        Tag tag;
        const char* why = read_file(name, tag);
        if (!why) {
            NXLOG_I("nfp", "amiibo from the file %s", name.c_str());
            g_read = name;
            return tag;
        }
        if (refused != name) NXLOG_W("nfp", "amiibo file: %s %s", name.c_str(), why);
        refused = name;
    }
    std::lock_guard lock(g_read_mutex);
    g_read.clear();
    return {};
}

}  // namespace nxrt::services::amiibo
