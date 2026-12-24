// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../xc3/src/xc3_save_date.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <initializer_list>

using namespace xc3::save_date;

namespace {
std::tm at(int year, int month, int day, int hour, int minute, int second) {
    std::tm t{};
    t.tm_year = year - 1900; t.tm_mon = month - 1; t.tm_mday = day; t.tm_hour = hour; t.tm_min = minute; t.tm_sec = second; t.tm_isdst = -1;
    assert(std::mktime(&t) != -1);      // works out the day of the year
    return t;
}
struct File {
    uint8_t b[0x40] = {};
    File(uint64_t date, uint32_t magic = kMagic) { std::memcpy(b, &magic, 4); std::memcpy(b + kAt, &date, 8); }
    uint64_t date() const { uint64_t v; std::memcpy(&v, b + kAt, 8); return v; }
};
}  // namespace

int main() {
    // 18 February 2023, 23:04:52.812: the 49th day of the year.
    const Date d{2023, 2, 48, 18, 23, 4, 52, 812};
    assert(pack(d) == 0x1f9c86125c4d032cull);
    const Date u = unpack(pack(d));
    assert(u.year == 2023 && u.month == 2 && u.year_day == 48 && u.day == 18 && u.hour == 23 && u.minute == 4 && u.second == 52 && u.ms == 812);

    // A later date is a greater number, over every border.
    const std::tm order[] = {at(2024, 12, 31, 23, 59, 59), at(2025, 1, 1, 0, 0, 0), at(2025, 1, 31, 23, 59, 59), at(2025, 2, 1, 0, 0, 0), at(2025, 2, 1, 1, 0, 0), at(2025, 2, 1, 1, 1, 0), at(2025, 2, 1, 1, 1, 1)};
    for (size_t i = 1; i < sizeof order / sizeof *order; ++i) assert(pack(of(order[i - 1])) < pack(of(order[i])));

    const std::tm written = at(2026, 12, 22, 22, 28, 48), limit = at(2026, 12, 22, 22, 29, 48);
    Date was;
    File ahead(pack(of(at(2026, 12, 25, 23, 6, 38))));                       // three days ahead of its file
    assert(correct(ahead.b, sizeof ahead.b, written, limit, &was) && ahead.date() == pack(of(written)));
    assert(was.day == 25 && was.hour == 23 && was.minute == 6);
    assert(!correct(ahead.b, sizeof ahead.b, written, limit, &was));           // right now
    File same(pack(of(at(2026, 12, 22, 22, 28, 48)))), near_by(pack(of(at(2026, 12, 22, 22, 29, 30)))), old(pack(d));
    for (File* f : {&same, &near_by, &old}) {                                  // made when it was written, within a minute, years before (from a console)
        const uint64_t before = f->date();
        assert(!correct(f->b, sizeof f->b, written, limit, &was) && f->date() == before);
    }
    File other(~0ull, 0xe6ab6074);                                             // another kind of file
    assert(!correct(other.b, sizeof other.b, written, limit, &was) && other.date() == ~0ull);
    File cut(~0ull);
    assert(!correct(cut.b, 0x1f, written, limit, &was) && cut.date() == ~0ull);
    std::puts("save dates: ok");
    return 0;
}
