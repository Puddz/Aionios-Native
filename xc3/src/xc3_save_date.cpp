// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_save_date: saves that carry a date which cannot be ([xc3] save_dates).
//
// "Continue" on the title screen loads the save with the newest date inside. Up to v0.1.109 the game was told a wrong time: ahead by as
// long as the PC had been on, less an hour (services/time.cpp). Its saves are dated days ahead that way, and a save made after them with
// the right date looked older: "Continue" would have gone back to an old save until the calendar had caught up.
//
// Here a save's date is looked at when the game reads the file. A date later than the time the file was written cannot be right, and the
// game is given the file's time instead. The files themselves are not changed; the right date is in them once the game saves again. A
// save from a console was made before its file was written here, so its date stays.
#include <cstring>
#include <ctime>
#include <string>

#include "nxrt/config.h"
#include "nxrt/log.h"
#include "nxrt/services_api.h"

#include "xc3_save_date.h"

namespace {
bool g_utc = false;      // [time] zone: the game is told UTC instead of the PC's own time

bool local(int64_t posix, std::tm* out) {
    const std::time_t t = static_cast<std::time_t>(posix);
#if defined(_WIN32)
    return (g_utc ? gmtime_s(out, &t) : localtime_s(out, &t)) == 0;
#else
    return (g_utc ? gmtime_r(&t, out) : localtime_r(&t, out)) != nullptr;
#endif
}

void on_save_io(const char* path, int64_t offset, uint8_t* data, uint64_t size, bool write, int64_t written) {
    if (write || offset != 0 || written <= 0) return;
    if (std::strncmp(path, "/bf3game", 8) != 0 && std::strncmp(path, "/bf3dlc", 7) != 0) return;
    std::tm at{}, limit{};
    xc3::save_date::Date was;
    if (!local(written, &at) || !local(written + 60, &limit) || !xc3::save_date::correct(data, size, at, limit, &was)) return;
    NXLOG_I("xc3", "save date: %s says %04u-%02u-%02u %02u:%02u, but the file was written %04d-%02d-%02d %02d:%02d: the game is given that", path + 1, was.year,
            was.month, was.day, was.hour, was.minute, at.tm_year + 1900, at.tm_mon + 1, at.tm_mday, at.tm_hour, at.tm_min);
}
}  // namespace

void xc3_save_date_install() {
    if (!nxrt::config_get_bool("xc3", "save_dates", true)) return;
    std::string zone = nxrt::config_get_str("time", "zone", "host");
    for (char& c : zone) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    g_utc = zone == "utc";
    nxrt::services::fsapi::set_save_io_hook(on_save_io);
}
