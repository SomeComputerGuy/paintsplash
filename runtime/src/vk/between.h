#pragma once
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <set>
#include <string>
#include <vector>

namespace gfx::between {

constexpr uint32_t kRow = 192, kFloats = kRow / 4, kMark = 12;

inline float number(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return std::bit_cast<float>(__builtin_bswap32(v));
}

inline void put(uint8_t* p, float f) {
    const uint32_t v = __builtin_bswap32(std::bit_cast<uint32_t>(f));
    std::memcpy(p, &v, 4);
}

inline bool plain(float f) { return f == 0 || std::isnormal(f); }

struct Rows {
    uint32_t known = 0, moved = 0;
};

inline Rows mix_rows(const uint8_t* now, uint32_t size, const uint8_t* other, uint32_t otherSize, float time, uint8_t* out) {
    const uint32_t rows = size / kRow, others = otherSize / kRow;
    uint32_t at = 0;
    Rows found;
    std::memcpy(out, now, size);
    for (uint32_t r = 0; r < rows; r++) {
        const uint8_t *a = now + r * kRow, *b = nullptr;
        for (uint32_t k = 0; k < others && !b; k++) {
            const uint32_t n = (at + k) % others;
            if (!std::memcmp(a + kMark * 4, other + n * kRow + kMark * 4, 16)) b = other + n * kRow, at = n + 1;
        }
        if (!b) continue;
        found.known++;
        if (!std::memcmp(a, b, kRow)) continue;
        bool fine = true;
        for (uint32_t i = 0; i < kFloats && fine; i++) fine = plain(number(a + 4 * i)) && plain(number(b + 4 * i));
        if (!fine) continue;
        found.moved++;
        for (uint32_t i = 0; i < kFloats; i++) {
            const float from = number(a + 4 * i);
            float step = number(b + 4 * i) - from;
            if (i / 4 == 4) step -= std::round(step / 6.2831853f) * 6.2831853f;
            put(out + r * kRow + 4 * i, from + step * time);
        }
    }
    return found;
}

enum Change { SAME, EVEN, UNSURE };

inline bool steady(float a, float b) { return std::abs(a - b) <= 0.5f * std::max(std::abs(a), std::abs(b)) + 1e-4f; }

inline Change mix_block(const uint8_t* before, const uint8_t* now, const uint8_t* next, uint32_t size, float time, uint8_t* out) {
    Change c = SAME;
    std::memcpy(out, now, size);
    for (uint32_t at = 0; at + 4 <= size; at += 4) {
        float v[3];
        std::memcpy(&v[0], before + at, 4);
        std::memcpy(&v[1], now + at, 4);
        std::memcpy(&v[2], next + at, 4);
        const bool still = !std::memcmp(now + at, next + at, 4);
        if (still && !std::memcmp(now + at, before + at, 4)) continue;
        if (!plain(v[0]) || !plain(v[1]) || !plain(v[2])) return UNSURE;
        float was = v[1] - v[0], will = v[2] - v[1];
        if (!steady(was, will)) {
            was -= std::round(was);
            will -= std::round(will);
            if (!steady(was, will)) return UNSURE;
        }
        const float to = v[1] + (time < 0 ? was : will) * time;
        std::memcpy(out + at, &to, 4);
        c = EVEN;
    }
    return c;
}

inline bool mix_plain(const uint8_t* now, const uint8_t* other, uint32_t size, float time, uint8_t* out) {
    std::memcpy(out, now, size);
    bool any = false;
    for (uint32_t at = 0; at + 4 <= size; at += 4) {
        float a, b;
        std::memcpy(&a, now + at, 4);
        std::memcpy(&b, other + at, 4);
        if (!std::memcmp(now + at, other + at, 4) || !plain(a) || !plain(b)) continue;
        a += (b - a) * time;
        std::memcpy(out + at, &a, 4);
        any = true;
    }
    return any;
}

inline bool place_free_of(const std::string& src, const std::vector<std::string>& sources) {
    const size_t main = src.find("void main()");
    if (main == std::string::npos) return false;
    std::set<std::string> touched;
    auto word = [](char c) { return std::isalnum((unsigned char)c) || c == '_'; };
    auto parts = [&](const std::string& s, auto&& each) {
        for (size_t at = 0; at < s.size();) {
            if (!word(s[at]) || std::isdigit((unsigned char)s[at])) {
                at++;
                continue;
            }
            size_t end = at;
            while (end < s.size() && word(s[end])) end++;
            std::string name = s.substr(at, end - at), sub;
            if (end < s.size() && s[end] == '[') {
                const size_t close = s.find(']', end);
                if (close == std::string::npos) return;
                name += s.substr(end, close + 1 - end);
                end = close + 1;
            }
            if (end < s.size() && s[end] == '.') {
                size_t e = end + 1;
                while (e < s.size() && word(s[e])) e++;
                sub = s.substr(end + 1, e - end - 1);
                end = e;
            }
            each(name, sub);
            at = end;
        }
    };
    bool branch = false;
    int depth = 0;
    for (size_t at = src.find('\n', main) + 1; at < src.size();) {
        size_t end = src.find('\n', at);
        if (end == std::string::npos) end = src.size();
        const std::string line = src.substr(at, end - at);
        at = end + 1;
        const size_t to = line.find(" = ");
        depth += (int)std::count(line.begin(), line.end(), '{') - (int)std::count(line.begin(), line.end(), '}');
        auto dirty = [&](const std::string& text) {
            bool any = false;
            parts(text, [&](const std::string& name, const std::string& sub) {
                for (auto& s : sources) any |= name.starts_with(s);
                if (sub.empty()) any |= touched.lower_bound(name + ".") != touched.end() && touched.lower_bound(name + ".")->starts_with(name + ".");
                for (char c : sub) any |= touched.count(name + "." + c) != 0;
                any |= touched.count(name) != 0;
            });
            return any;
        };
        if (line.find("SET_POSITION(") != std::string::npos && (branch || dirty(line))) return false;
        if (to == std::string::npos) {
            if (line.find("if") != std::string::npos || line.find("while") != std::string::npos) branch |= dirty(line);
            continue;
        }
        const bool bad = branch || dirty(line.substr(to + 3));
        parts(line.substr(0, to), [&](const std::string& name, const std::string& sub) {
            if (name == "int" || name == "float" || name == "vec4" || name == "ivec4" || name == "bool") return;
            if (sub.empty()) {
                if (bad) touched.insert(name);
                else if (depth <= 1) touched.erase(name);
            }
            for (char c : sub.empty() ? std::string("xyzw") : sub) {
                if (bad && !sub.empty()) touched.insert(name + "." + c);
                else if (!bad && depth <= 1) touched.erase(name + "." + c);
            }
        });
    }
    return true;
}

}
