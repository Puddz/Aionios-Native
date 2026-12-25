// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../xc3/src/xc3_quit_menu.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>

using namespace xc3::quit_menu;

namespace {
uint32_t u32(const std::vector<uint8_t>& b, uint32_t at) { uint32_t v; std::memcpy(&v, &b[at], 4); return v; }

// A made-up table of texts: rows of {key u32, style u16, place of the text u32}. `loaded`: with the length of the list in the header, as the game fills it in.
std::vector<uint8_t> table(const std::vector<std::pair<uint32_t, std::string>>& rows, bool loaded) {
    std::vector<uint8_t> b(kHeader), list, body, texts(1);
    auto put = [](std::vector<uint8_t>& to, auto v) { const auto* p = reinterpret_cast<const uint8_t*>(&v); to.insert(to.end(), p, p + sizeof v); };
    std::map<uint32_t, uint32_t> sorted;
    for (uint32_t r = 0; r < rows.size(); ++r) {
        sorted[rows[r].first] = r;
        put(body, rows[r].first);
        put(body, uint16_t(15 + r));
        put(body, uint32_t(texts.size()));
        texts.insert(texts.end(), rows[r].second.begin(), rows[r].second.end());
        texts.push_back(0);
    }
    for (auto [k, r] : sorted) { put(list, k); put(list, r); }
    const uint32_t n = uint32_t(rows.size()), cols = kHeader, at_list = cols + 9, at_rows = at_list + uint32_t(list.size()), at_texts = at_rows + uint32_t(body.size());
    const uint32_t head[] = {0x54414442, 0x3004, 3, n, 1, loaded ? n : 0, cols, at_list, at_rows, 10, at_texts, uint32_t(texts.size())};
    std::memcpy(b.data(), head, sizeof head);
    b.insert(b.end(), 9, 0xcc);
    for (auto* part : {&list, &body, &texts}) b.insert(b.end(), part->begin(), part->end());
    return b;
}

// The game's own way to a row (0x7100e1c4e0): halve the list, whose length is header +0x14.
int find(const std::vector<uint8_t>& b, uint32_t key) {
    int low = 0, high = int(u32(b, 0x14));
    while (low < high) {
        const int mid = (low + high) / 2;
        const uint32_t k = u32(b, u32(b, 0x1c) + 8 * uint32_t(mid));
        if (k == key) return int(u32(b, u32(b, 0x1c) + 8 * uint32_t(mid) + 4));
        (k > key ? high : low) = k > key ? mid : mid + 1;
    }
    return -1;
}
std::string text(const std::vector<uint8_t>& b, uint32_t key) {
    const int r = find(b, key);
    return r < 0 ? "-" : reinterpret_cast<const char*>(&b[u32(b, 0x28) + u32(b, u32(b, 0x20) + uint32_t(r) * u32(b, 0x24) + kTextAt)]);
}

const std::vector<std::pair<uint32_t, std::string>> kRows = {{0x90000000, "new"}, {0xfb000000, "load"}, {0x04000000, "options"}, {0xf9000000, "continue"}};

void one_row_more() {
    for (uint32_t key : {0x00000001u, 0x51a17001u, 0xfa000000u, 0xffffffffu}) {       // first, middle, before the last, last
        Grown g(table(kRows, true));
        assert(g.good());
        const int row = g.add_row(0x04000000, key);
        assert(row == 4 && g.row_of(key) == 4 && g.u32(row, 0) == key);
        g.set_u32(row, kTextAt, g.add_text("quit"));
        const uint32_t place = g.place(row, 0);
        const std::vector<uint8_t> b = g.take();
        assert(u32(b, 0xc) == 5 && u32(b, 0x14) == 5 && u32(b, 0x28) + u32(b, 0x2c) == b.size());
        // Every row of the game is still found, the one with the highest key too, and says what it said.
        for (const auto& [k, t] : kRows) assert(text(b, k) == t);
        assert(text(b, key) == "quit" && find(b, 0x12345678) == -1);
        assert(b[place + 4] == 15 + 2);       // the style is the copied row's
        for (uint32_t i = 0; i < 9; ++i) assert(b[kHeader + i] == 0xcc);
    }
}

void as_in_the_file() {
    Grown g(table(kRows, false));
    assert(g.good() && g.add_row(0x04000000, 7) == 4);
    assert(u32(g.take(), 0x14) == 0);       // the game has not filled it in: left so
}

void refused() {
    Grown g(table(kRows, true));
    assert(g.add_row(0x11111111, 7) == -1 && g.add_row(0x04000000, 0x90000000) == -1);
    assert(g.take() == table(kRows, true));
    std::vector<uint8_t> b = table(kRows, true);
    b.push_back(0);
    assert(!Grown(b).good());
    b.resize(20);
    assert(!Grown(b).good() && !Grown({}).good() && Grown(b).row_of(7) == -1);
}

void words() {
    assert(std::size(kWords) == 9);
    for (const Words& w : kWords) {
        assert(*w.desktop && *w.quit && *w.ask);
        assert(std::string(w.ask_unsaved).rfind(std::string(w.ask) + "\n", 0) == 0);      // the same question, and a line more
    }
}
}  // namespace

int main() {
    one_row_more();
    as_in_the_file();
    refused();
    words();
    std::puts("quit menu: ok");
}
