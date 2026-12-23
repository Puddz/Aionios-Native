// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <utility>
#include <vector>

namespace nxrt::nvn {
// Xenoblade 3 binds its 100 MiB skinning buffers "from this offset to the end": 25,600 pages a binding, hundreds of bindings a frame,
// all of the same pages. These keep what the last bindings found out about long page ranges, so that nothing is read twice. The answers
// are those of reading every page each time (tools/tests/test_range_memo.cpp compares them).
constexpr uint64_t kLongPageRange = 256;   // a shorter range is a few words: read each time

// Page ranges in which every page was valid, and is marked, at one count of the losses (mem::ww::valid_losses).
class KnownPages {
public:
    // valid(first, count): every page is valid. mark(first, last): marks them. The caller reads `losses` before it calls.
    template <class Valid, class Mark>
    bool all(uint64_t losses, uint64_t first, uint64_t last, Valid&& valid, Mark&& mark) {
        Range* join = nullptr;
        for (Range& k : known_) {
            if (k.losses != losses || k.lo > k.hi) continue;
            if (first >= k.lo && last <= k.hi) return true;
            if (!join && first <= k.hi + 1 && last + 1 >= k.lo) join = &k;
        }
        if (join) {
            if (first < join->lo && !valid(first, join->lo - first)) return false;
            if (last > join->hi && !valid(join->hi + 1, last - join->hi)) return false;
            if (first < join->lo) { mark(first, join->lo - 1); join->lo = first; }
            if (last > join->hi) { mark(join->hi + 1, last); join->hi = last; }
            return true;
        }
        if (!valid(first, last - first + 1)) return false;
        mark(first, last);
        known_[next_++ & 3] = {losses, first, last};
        return true;
    }
    void forget() { for (Range& k : known_) k = Range{}; }   // a mark was cleared

private:
    struct Range { uint64_t losses = 0, lo = 1, hi = 0; };
    Range known_[4];
    uint32_t next_ = 0;
};

// "Was a page of [first, end) written lately?" for ranges that share their end. They are read downwards from it: the highest page
// written lately answers for every one of them.
class LateWrites {
public:
    // version: goes up with every change of the pages' stamps; now: the time the stamps are compared with. recent(page): written lately.
    // quiet(page): no page of the 64 from `page` (a multiple of 64) was.
    template <class Quiet, class Recent>
    bool any(uint64_t version, uint32_t now, uint64_t first, uint64_t end, Quiet&& quiet, Recent&& recent) {
        Scan* s = nullptr;
        for (Scan& k : scans_)
            if (k.end == end && k.version == version && k.now == now) { s = &k; break; }
        if (!s) {
            s = &scans_[next_++ & 3];
            *s = {version, end, end, kNone, now};
        }
        if (s->hit != kNone) return first <= s->hit;
        while (s->from > first) {
            if ((s->from & 63) == 0 && quiet(s->from - 64)) { s->from -= 64; continue; }
            --s->from;
            if (recent(s->from)) { s->hit = s->from; return true; }
        }
        return false;
    }

private:
    static constexpr uint64_t kNone = UINT64_MAX;
    struct Scan { uint64_t version = 0, end = 0, from = 0, hit = kNone; uint32_t now = 0; };   // [from, end) was read
    Scan scans_[4];
    uint32_t next_ = 0;
};

// The ranges a submission has bound. A table by hash: a search through a list of them grew with its square.
class SeenRanges {
public:
    // True the first time submission `serial` names the range. Serials only go up.
    bool first(uint64_t serial, uint64_t id, uint64_t lo, uint64_t hi) {
        const uint64_t tag = serial + 1;   // 0 marks a free slot
        if (tag_ != tag) { tag_ = tag; count_ = 0; }
        Slot& s = place(table_, tag, id, lo, hi);
        if (s.tag == tag) return false;
        s = {tag, id, lo, hi};
        if (++count_ * 2 > table_.size()) {
            std::vector<Slot> bigger(table_.size() * 2);
            for (const Slot& o : table_)
                if (o.tag == tag) place(bigger, tag, o.id, o.lo, o.hi) = o;
            table_.swap(bigger);
        }
        return true;
    }

private:
    struct Slot { uint64_t tag = 0, id = 0, lo = 0, hi = 0; };
    static Slot& place(std::vector<Slot>& t, uint64_t tag, uint64_t id, uint64_t lo, uint64_t hi) {
        uint64_t h = id * 0x9e3779b97f4a7c15ull ^ (lo * 0xbf58476d1ce4e5b9ull) ^ (hi * 0x94d049bb133111ebull);
        h ^= h >> 30; h *= 0xbf58476d1ce4e5b9ull; h ^= h >> 27;
        for (size_t i = static_cast<size_t>(h) & (t.size() - 1);; i = (i + 1) & (t.size() - 1))
            if (t[i].tag != tag || (t[i].id == id && t[i].lo == lo && t[i].hi == hi)) return t[i];
    }
    std::vector<Slot> table_ = std::vector<Slot>(1024);   // a power of two, at most half full
    uint64_t tag_ = 0;
    size_t count_ = 0;
};
}  // namespace nxrt::nvn
