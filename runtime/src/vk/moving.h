#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "flat_table.h"

namespace gfx::moving {

constexpr uint32_t kBones = 5, kShape = 6, kMatrix = 48;

struct Block {
    uint32_t addr = 0, size = 0, at = 0;
};

struct Kept {
    uint64_t mesh = 0;
    uint32_t addr = 0, next = 0, at = 0, size = 0, round = 0;
};

struct Held {
    std::vector<uint8_t> bytes;
    std::vector<Kept> kept;
    FlatTable<uint32_t> last;
    uint64_t frame = ~0ull;

    static uint64_t key(uint64_t mesh, uint32_t addr) { return mesh >> 8 ^ (uint64_t)(addr >> 13) << 40; }
    Kept* find(uint64_t mesh, uint32_t addr) {
        const uint32_t* n = last.find(key(mesh, addr));
        return n ? find(*n, mesh, addr) : nullptr;
    }
    Kept* find(uint32_t n, uint64_t mesh, uint32_t addr) {
        for (; n; n = kept[n - 1].next)
            if (kept[n - 1].addr == addr && kept[n - 1].mesh == mesh) return &kept[n - 1];
        return nullptr;
    }
    Kept& put(uint64_t mesh, uint32_t addr, bool& fresh) {
        uint32_t& n = last[key(mesh, addr)];
        Kept* k = find(n, mesh, addr);
        fresh = !k;
        if (k) return *k;
        kept.push_back({mesh, addr, n});
        n = (uint32_t)kept.size();
        return kept.back();
    }
    void begin(uint64_t f) {
        bytes.clear();
        kept.clear();
        last.clear();
        frame = f;
    }
    uint32_t keep(const void* p, uint32_t size) {
        const uint32_t to = (uint32_t)bytes.size();
        bytes.insert(bytes.end(), (const uint8_t*)p, (const uint8_t*)p + size);
        return to;
    }
};

inline uint32_t twin(Held& before, Held& now, uint64_t mesh, const Block& b) {
    if (before.find(mesh, b.addr)) return 0;
    auto other = [&](uint32_t addr) {
        const Kept* k = before.find(mesh, addr);
        return k && k->size == b.size && !now.find(mesh, addr);
    };
    const bool low = other(b.addr - b.size), high = other(b.addr + b.size);
    return low == high ? 0 : low ? b.addr - b.size : b.addr + b.size;
}

enum Step { SAME, MOVES, UNKNOWN };

struct Matrix {
    float m[12];
    float dot(const Matrix& o, int c) const { return m[c] * o.m[c] + m[4 + c] * o.m[4 + c] + m[8 + c] * o.m[8 + c]; }
    float length(int c) const { return std::sqrt(dot(*this, c)); }
};

struct Box {
    float low[3], high[3];
};

inline float reach(const uint8_t* now, const uint8_t* other, uint32_t matrices, const Box& box) {
    float far = 0, corners[3][8];
    for (int corner = 0; corner < 8; corner++)
        for (int c = 0; c < 3; c++) corners[c][corner] = corner >> c & 1 ? box.high[c] : box.low[c];
    for (uint32_t k = 0; k < matrices; k++) {
        if (!std::memcmp(now + k * kMatrix, other + k * kMatrix, kMatrix)) continue;
        Matrix a, b;
        std::memcpy(&a, now + k * kMatrix, kMatrix);
        std::memcpy(&b, other + k * kMatrix, kMatrix);
        float d[12], sum[8] = {};
        for (int i = 0; i < 12; i++) d[i] = b.m[i] - a.m[i];
        for (int r = 0; r < 3; r++)
            for (int corner = 0; corner < 8; corner++) {
                const float way = d[4 * r + 3] + d[4 * r] * corners[0][corner] + d[4 * r + 1] * corners[1][corner] + d[4 * r + 2] * corners[2][corner];
                sum[corner] += way * way;
            }
        for (float s : sum) far = std::max(far, s);
    }
    return std::sqrt(far);
}

inline bool edge_on(const Matrix& a, const float eye[3]) {
    const float way[3] = {eye[0] - a.m[3], eye[1] - a.m[7], eye[2] - a.m[11]};
    const float along = way[0] * a.m[2] + way[1] * a.m[6] + way[2] * a.m[10];
    return std::abs(along) < 0.2f * a.length(2) * std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
}

inline bool redrawn(const Matrix& a, const Matrix& b) { return a.length(0) < 0.8f * b.length(0) || b.length(0) < 0.8f * a.length(0); }

inline Step step_of(const uint8_t* now, uint8_t* other, const uint8_t* past, uint32_t matrices, float far, const float* flatFrom) {
    bool about[3] = {}, held = false, anew = false, moves = false;
    float size[3] = {1, 1, 1}, foot[3] = {}, go[3] = {};
    for (uint32_t k = 0; k < matrices; k++) {
        Matrix a, b;
        std::memcpy(&a, now + k * kMatrix, kMatrix);
        std::memcpy(&b, other + k * kMatrix, kMatrix);
        bool same = true, fine = true;
        for (int i = 0; i < 12; i++) {
            fine = fine && std::isfinite(a.m[i]) && std::isfinite(b.m[i]);
            same = same && std::abs(b.m[i] - a.m[i]) <= 1e-5f * (1 + std::abs(a.m[i]));
        }
        const float way[3] = {b.m[3] - a.m[3], b.m[7] - a.m[7], b.m[11] - a.m[11]};
        if (!fine || way[0] * way[0] + way[1] * way[1] + way[2] * way[2] > far * far) {
            if (!k) return UNKNOWN;
            std::memcpy(other + k * kMatrix, now + k * kMatrix, kMatrix);
            continue;
        }
        if (!k) {
            if (flatFrom && (std::min({a.length(0), a.length(1), b.length(0), b.length(1)}) < 1e-4f || a.dot(b, 1) < 0.8f * a.length(1) * b.length(1))) return UNKNOWN;
            const float cosines = a.dot(b, 0) * a.length(2) * b.length(2) + a.dot(b, 2) * a.length(0) * b.length(0);
            about[0] = about[2] = flatFrom && cosines < 0;
            for (int c = 0; c < 3; c++) held = held || a.length(c) < 0.5f * b.length(c) || b.length(c) < 0.5f * a.length(c) || (about[c] ? a.dot(b, c) > 0 : a.dot(b, c) < 0);
            if (held && !flatFrom) return UNKNOWN;
            anew = flatFrom && redrawn(a, b);
            held = held || anew || (flatFrom && !same && edge_on(a, flatFrom));
            for (int c = 0; c < 3 && flatFrom && !held; c++) size[c] = b.length(c) > 1e-4f ? a.length(c) / b.length(c) : 1;
            float up = 0, off = 0;
            for (int i = 0; i < 3; i++) {
                foot[i] = 0.5f * (held ? a.m[4 * i + 1] - b.m[4 * i + 1] : (size[1] - 1) * b.m[4 * i + 1]);
                up += way[i] * foot[i];
            }
            for (int i = 0; i < 3; i++) {
                if (up > 0) foot[i] = -foot[i];
                off = std::max(off, std::abs(way[i] + foot[i]));
            }
            const bool other = std::abs(size[0] - 1) > 1e-3f || std::abs(size[1] - 1) > 1e-3f;
            for (int i = 0; i < 3 && other && off < 0.1f; i++) foot[i] = -way[i];
            if (anew) {
                Matrix c;
                std::memcpy(&c, past, kMatrix);
                const float went[3] = {a.m[3] - c.m[3], a.m[7] - c.m[7], a.m[11] - c.m[11]};
                const bool like = !redrawn(a, c) && went[0] * went[0] + went[1] * went[1] + went[2] * went[2] <= far * far;
                float side = 0;
                for (int i = 0; i < 3; i++) side += ((like ? went[i] : 0) - way[i] - foot[i]) * a.m[4 * i] / (a.length(0) * a.length(0));
                for (int i = 0; i < 3; i++) go[i] = way[i] + foot[i] + side * a.m[4 * i];
            }
        }
        if (same && !anew) continue;
        bool apart = false;
        for (int c = 0; c < 3 && k && !flatFrom; c++) apart = apart || a.length(c) < 0.4f * b.length(c) || b.length(c) < 0.4f * a.length(c) || a.dot(b, c) < 0;
        if (apart) {
            std::memcpy(other + k * kMatrix, now + k * kMatrix, kMatrix);
            continue;
        }
        for (int i = 0; i < 12; i++)
            if (i % 4 < 3) b.m[i] = held ? a.m[i] : b.m[i] * (about[i % 4] ? -size[i % 4] : size[i % 4]);
            else if (flatFrom) b.m[i] = anew ? a.m[i] + go[i / 4] : b.m[i] + foot[i / 4];
        bool still = flatFrom != nullptr;
        for (int i = 0; i < 12; i++) still = still && std::abs(b.m[i] - a.m[i]) < 0.005f;
        moves = moves || !still;
        if (still) b = a;
        std::memcpy(other + k * kMatrix, &b, kMatrix);
    }
    return moves ? MOVES : SAME;
}

inline bool replace_all(std::string& s, const std::string& from, const std::string& to) {
    bool any = false;
    for (size_t at = 0; (at = s.find(from, at)) != std::string::npos; at += to.size()) {
        s.replace(at, from.size(), to);
        any = true;
    }
    return any;
}

constexpr uint32_t kOther = 16;

inline bool two_places(const std::string& src, int bonesAt, int shapeAt, int varsAt, bool both, bool cast, std::string& out) {
    const size_t main = src.find("void main()");
    if (main == std::string::npos) return false;
    std::string head = src.substr(0, main), body = src.substr(main + 11);
    replace_all(head, "invariant gl_Position;\n", "");
    for (size_t at = 0; (at = head.find(" out vec4 passParameterSem", at)) != std::string::npos;) {
        const size_t line = head.rfind('\n', at) + 1;
        head.erase(line, at + 5 - line);
        at = line + 1;
    }
    for (size_t at; (at = head.find("uniform sampler2D textureUnitVS")) != std::string::npos;) {
        const size_t line = head.rfind('\n', at) + 1, name = head.find("textureUnitVS", at);
        const std::string unit = head.substr(name, head.find(';', name) - name);
        replace_all(body, "texture(" + unit + ",", "noPicture(");
        replace_all(body, "textureSize(" + unit + ",", "noSize(");
        replace_all(body, "textureQueryLevels(" + unit + ")", "1");
        head.erase(line, head.find('\n', at) + 1 - line);
    }
    head += "vec4 noPicture(vec2 at) { return vec4(0.0); }\nivec2 noSize(int mip) { return ivec2(1); }\n";
    std::string more, names, back;
    auto twice = [&](const std::string& block, const std::string& array, const std::string& from, const std::string& to) {
        size_t at = head.find(block);
        if (at == std::string::npos) return false;
        at = head.rfind('\n', at) + 1;
        size_t open = head.find('{', at), end = open == std::string::npos ? open : head.find("};", open);
        if (end == std::string::npos) return false;
        std::string text = head.substr(at, end + 2 - at);
        if (!replace_all(text, block, block + "Other") || !replace_all(text, from, to)) return false;
        replace_all(text, array + "[", array + "Other[");
        more += text + "\n";
        names += "#define " + array + " " + array + "Other\n";
        back += "#undef " + array + "\n";
        return true;
    };
    if (both) {
        for (auto [slot, at] : {std::pair{(int)kBones, bonesAt}, std::pair{(int)kShape, shapeAt}}) {
            if (at < 0) continue;
            const std::string n = std::to_string(slot);
            if (!twice("uniformBlockVS" + n, "uf_blockVS" + n, ", " + std::to_string(at) + ")", ", " + std::to_string(at + kOther) + ")")) return false;
        }
        if (varsAt >= 0 && head.find("uf_remappedVS") != std::string::npos) {
            const size_t at = head.find("uf_remappedVS["), end = head.find(']', at);
            more += "layout(set = 0, binding = " + std::to_string(varsAt + kOther) + ") uniform ufBlockOther\n{\nivec4 uf_remappedVSOther" + head.substr(at + 13, end - at - 12) + ";\n};\n";
            names += "#define uf_remappedVS uf_remappedVSOther\n";
            back += "#undef uf_remappedVS\n";
        }
    }
    out = head + more + (both ? "" : "invariant gl_Position;\n");
    if (!both) {
        out += "void main()" + body;
        return true;
    }
    out += "void now_()" + body + "\n" + names + "void other_()" + body + "\n" + back + R"glsl(
layout(push_constant) uniform Moved { vec4 r0; vec4 r1; vec4 lens; vec4 rect; vec4 view; vec4 how; } moved;
layout(location = 0) out vec4 was;
layout(location = 1) out vec4 stay;
void main() {
 now_();
 was = gl_Position;
 other_();
 stay = mix(was, gl_Position, moved.how.x);
 gl_Position = stay;
)glsl" + (cast ? "}\n" : R"glsl(
 vec3 v = vec3(stay.xy * moved.lens.xy, -stay.w) - vec3(moved.r0.w, moved.r1.w, moved.lens.z);
 vec3 g = moved.r0.xyz * v.x + moved.r1.xyz * v.y + cross(moved.r0.xyz, moved.r1.xyz) * v.z;
 gl_Position = vec4(g.xy / moved.lens.xy, -g.z - moved.how.z, -g.z);
}
)glsl");
    return true;
}

}
