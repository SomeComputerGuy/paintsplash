#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace gfx {

struct ShaderValue {
    enum Kind : uint8_t { Unknown, Input, Constant } kind = Unknown;
    uint8_t reg = 0, chan = 0;
    float value = 0;
};
using ShaderPosition = std::array<ShaderValue, 4>;

inline ShaderPosition trace_position(const uint32_t* code, size_t words) {
    using V = ShaderValue;
    const ShaderPosition unknown{};
    std::array<ShaderPosition, 128> regs;
    for (uint32_t r = 0; r < 128; r++)
        for (uint32_t c = 0; c < 4; c++) regs[r][c] = {V::Input, (uint8_t)r, (uint8_t)c, 0};
    ShaderPosition position{};
    bool exported = false;

    auto alu = [&](size_t at, size_t count) {
        const size_t end = at + count;
        if (end * 2 > words) return false;
        while (at < end) {
            struct Move { uint32_t reg, chan, source, sourceChan; bool plain; } moves[5];
            uint32_t n = 0, literals = 0;
            for (bool last = false; !last; at++) {
                if (at >= end || n == 5) return false;
                const uint32_t w0 = code[at * 2], w1 = code[at * 2 + 1];
                last = w0 >> 31;
                const bool op3 = ((w1 >> 13) & 0x1F) >= 8;
                if (((w0 >> 29) & 3) || ((w1 >> 28) & 1) || (!op3 && (w1 & 0xC))) return false;
                auto literal = [&](uint32_t sel, uint32_t chan) { if (sel == 253) literals = literals > chan / 2 + 1 ? literals : chan / 2 + 1; };
                literal(w0 & 0x1FF, (w0 >> 10) & 3);
                literal((w0 >> 13) & 0x1FF, (w0 >> 23) & 3);
                if (op3) literal(w1 & 0x1FF, (w1 >> 10) & 3);
                if (!op3 && !(w1 & 0x10)) continue;
                const bool move = !op3 && ((w1 >> 7) & 0x7FF) == 0x19 && !(w1 & 0x61) && !(w1 >> 31) && !(w0 & 0x1200);
                moves[n++] = {(w1 >> 21) & 0x7F, (w1 >> 29) & 3, w0 & 0x1FF, (w0 >> 10) & 3, move};
            }
            if (at + literals > end) return false;
            V results[5];
            for (uint32_t i = 0; i < n; i++) {
                const Move& m = moves[i];
                if (!m.plain) continue;
                if (m.source < 128) results[i] = regs[m.source][m.sourceChan];
                else if (m.source == 248) results[i] = {V::Constant, 0, 0, 0.0f};
                else if (m.source == 249) results[i] = {V::Constant, 0, 0, 1.0f};
                else if (m.source == 253) {
                    results[i].kind = V::Constant;
                    memcpy(&results[i].value, &code[at * 2 + m.sourceChan], 4);
                }
            }
            for (uint32_t i = 0; i < n; i++) regs[moves[i].reg][moves[i].chan] = results[i];
            at += literals;
        }
        return true;
    };

    for (size_t cf = 0; cf * 2 + 1 < words; cf++) {
        const uint32_t w0 = code[cf * 2], w1 = code[cf * 2 + 1], op = (w1 >> 23) & 0x7F;
        if (op >= 0x40) {
            if (((w1 >> 26) & 0xF) != 8 || !alu(w0 & 0x3FFFFF, ((w1 >> 18) & 0x7F) + 1)) return unknown;
            continue;
        }
        if (op == 0x27 || op == 0x28) {
            const uint32_t type = (w0 >> 13) & 3, target = w0 & 0x1FFF;
            if ((w0 & 0x3FC00000) || ((w1 >> 17) & 0xF)) return unknown;
            if (type == 1) {
                if (target != 60 || exported) return unknown;
                exported = true;
                for (uint32_t c = 0; c < 4; c++) {
                    const uint32_t sel = (w1 >> (3 * c)) & 7;
                    if (sel < 4) position[c] = regs[(w0 >> 15) & 0x7F][sel];
                    else if (sel < 6) position[c] = {V::Constant, 0, 0, sel == 5 ? 1.0f : 0.0f};
                }
            } else if (type != 2) {
                return unknown;
            }
        } else if (op != 0x00 && op != 0x13) {
            return unknown;
        }
        if ((w1 >> 8) & 3 && op == 0x13) return unknown;
        if ((w1 >> 21) & 1) return exported ? position : unknown;
    }
    return unknown;
}

inline bool quad_covers_clip_space(const float (&v)[4][4]) {
    for (int i = 0; i < 4; i++) {
        const float *a = v[i], *b = v[(i + 1) & 3], *c = v[(i + 2) & 3];
        if ((a[0] != 1 && a[0] != -1) || (a[1] != 1 && a[1] != -1) || !(a[2] >= 0 && a[2] <= 1) || a[3] != 1) return false;
        if ((a[0] == b[0]) == (a[1] == b[1])) return false;
        if (a[0] == c[0] || a[1] == c[1]) return false;
    }
    return true;
}

}
