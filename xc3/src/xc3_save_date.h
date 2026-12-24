// SPDX-License-Identifier: GPL-3.0-or-later
// The date inside an XC3 save file, and what makes one impossible. Header only, so that it can be tested without a running
// game (tools/tests/test_save_date.cpp).
//
// A save (bf3game*.sav, bf3dlc*.sav) starts with the number 0xb368fa6a; at 0x18 is one 64-bit number, from the top: year 14 bits,
// month 4, day of the year (from 0) 9, day 5, hour 6, minute 6, second 6, milliseconds 14. Local time. A later date is a greater number.
#pragma once
#include <cstdint>
#include <cstring>
#include <ctime>

namespace xc3::save_date {

constexpr uint32_t kMagic = 0xb368fa6a;
constexpr uint64_t kAt = 0x18, kNeed = 0x20;

struct Date {
    uint32_t year = 0, month = 0, year_day = 0, day = 0, hour = 0, minute = 0, second = 0, ms = 0;
};

inline Date unpack(uint64_t v) {
    return {static_cast<uint32_t>(v >> 50), static_cast<uint32_t>(v >> 46 & 15), static_cast<uint32_t>(v >> 37 & 511), static_cast<uint32_t>(v >> 32 & 31),
            static_cast<uint32_t>(v >> 26 & 63), static_cast<uint32_t>(v >> 20 & 63), static_cast<uint32_t>(v >> 14 & 63), static_cast<uint32_t>(v & 0x3fff)};
}
inline uint64_t pack(const Date& d) {
    return uint64_t{d.year} << 50 | uint64_t{d.month} << 46 | uint64_t{d.year_day} << 37 | uint64_t{d.day} << 32 | uint64_t{d.hour} << 26 |
           uint64_t{d.minute} << 20 | uint64_t{d.second} << 14 | d.ms;
}
inline Date of(const std::tm& t) {
    return {static_cast<uint32_t>(t.tm_year + 1900), static_cast<uint32_t>(t.tm_mon + 1), static_cast<uint32_t>(t.tm_yday), static_cast<uint32_t>(t.tm_mday),
            static_cast<uint32_t>(t.tm_hour), static_cast<uint32_t>(t.tm_min), static_cast<uint32_t>(t.tm_sec), 0};
}

// `data`: the first `size` bytes of a save. `written`: when the file was written, local time; `limit`: a minute after that. A save cannot
// be made after its file was written: a date past `limit` is wrong and becomes `written`. True when it was changed; `was` is the old one.
inline bool correct(uint8_t* data, uint64_t size, const std::tm& written, const std::tm& limit, Date* was) {
    uint32_t magic = 0;
    uint64_t v = 0;
    if (size < kNeed) return false;
    std::memcpy(&magic, data, 4);
    std::memcpy(&v, data + kAt, 8);
    if (magic != kMagic || v <= pack(of(limit))) return false;
    *was = unpack(v);
    v = pack(of(written));
    std::memcpy(data + kAt, &v, 8);
    return true;
}

}  // namespace xc3::save_date
