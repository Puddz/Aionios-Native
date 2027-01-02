// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nvn_cmd.h"

namespace nxrt::nvn::be::gpu {
constexpr int kMaxDepth = 8;

// A reset inside CallCommands may be reported by a later sibling, the caller,
// or a later top-level list. All pointers refer to live replay stack frames.
struct CounterCaller {
    const RecordReader& reader;
    uint32_t next_child;
    const CounterCaller* parent;
};

struct CounterScan {
    uint32_t type;
    bool feedback, geometry;
    uint32_t draws = 0;
    bool indirect = false, stream = false, gs_draw = false, plain_draw = false, closed = false;

    // A draw under transform feedback proves a query is needed for either
    // counter. Look just after the last start if this reset is still the
    // last boundary for its type and there is no intervening call or copy.
    // A miss proves nothing: the general scan can cross lists and callers.
    static bool stream_draw(const CmdList& list, const RecordReader& reset, bool generated) {
        const auto& hint = list.stream_hint;
        const size_t after = generated ? hint.generated : hint.written;
        if (!after || after >= hint.start || reset.end_offset() != after) return false;
        for (RecordReader r(list, hint.start); r.next();) {
            switch (r.op()) {
                case Op::DrawArrays: case Op::DrawElements: case Op::DrawIndirect: case Op::DrawXfb:
                    return true;
                case Op::EndXfb: case Op::PauseXfb: case Op::CallCommands:
                    return false;
                default: break;
            }
        }
        return false;
    }

    bool needs_query() const {
        return type == NVN_COUNTER_TYPE_PRIMITIVES_GENERATED ? indirect || gs_draw || stream : stream;
    }

    void children(const RecordReader& r, int depth, uint32_t start) {
        if (depth >= kMaxDepth) return;
        const auto& p = r.payload<P_CallCommands>();
        const auto* handles = reinterpret_cast<const uint64_t*>(r.blob<P_CallCommands>());
        for (uint32_t i = start; i < p.count && !closed; ++i) {
            Ref<CmdList> child = handle_lookup(handles[i]);
            if (child) list(RecordReader(*child), depth + 1);
        }
    }

    void list(RecordReader look, int depth) {
        while (!closed && look.next()) {
            switch (look.op()) {
                case Op::ReportCounter: case Op::ResetCounter:
                    closed = look.payload<P_Counter>().type == type;
                    break;
                case Op::BeginXfb: case Op::ResumeXfb: feedback = true; break;
                case Op::EndXfb: case Op::PauseXfb: feedback = false; break;
                case Op::BindProgram: {
                    const auto& bind = look.payload<P_BindProgram>();
                    if (bind.stages & NVN_SHADER_STAGE_GEOMETRY_BIT)
                        geometry = bind.program && bind.program->stage[NVN_SHADER_STAGE_GEOMETRY];
                    break;
                }
                case Op::DrawIndirect: case Op::DrawXfb:
                    indirect = true;
                    [[fallthrough]];
                case Op::DrawArrays: case Op::DrawElements:
                    ++draws;
                    stream |= feedback;
                    (geometry ? gs_draw : plain_draw) = true;
                    break;
                case Op::CallCommands: children(look, depth, 0); break;
                default: break;
            }
        }
    }

    void remaining(RecordReader r, int depth, const CounterCaller* caller,
                   const std::vector<Ref<CmdList>>& lists, size_t next) {
        list(r, depth);
        for (; caller && !closed; caller = caller->parent) {
            children(caller->reader, --depth, caller->next_child);
            list(caller->reader, depth);
        }
        for (; next < lists.size() && !closed; ++next)
            if (lists[next]) list(RecordReader(*lists[next]), 0);
    }
};
}  // namespace nxrt::nvn::be::gpu
