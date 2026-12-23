#include "level_entry.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "release.h"
#include "runtime.h"

namespace level_entry {
namespace {
constexpr int kChannels = 5;
constexpr float kHole = 750, kHalfW = 640, kHalfH = 360, kFold = 740, kSlide = 1500, kUncover = 100, kNameW = 624;
const release::Data kFades{0x100B5F64}, kPicture{0x10028784};
const release::Code kFrame{0x02630874}, kFrames{0x026321D4};
State g_next, g_drawing;

bool ok(uint32_t p) { return p >= mem::kMem2Start && p <= mem::kMem2End - 0x400 && !(p & 3); }

struct Key {
    float at, a, b, c, d;
};
constexpr Key kClose[] = {{0, 1.0016f, -0.65f, 0, 0}, {72, 0.3516f, -0.1996f, -0.302f, 0.1484f}, {90, 0, 0, 0, 0}};
constexpr Key kOpen[] = {{0, 0, 0, 0.0058f, 0.0866f}, {16, 0.09f, 0.7333f, 0.3522f, -0.179f}, {60, 1.0024f, 0, 0, 0}};

template <size_t N> float curve(const Key (&k)[N], float frame) {
    size_t i = 0;
    while (i + 1 < N && frame >= k[i + 1].at) i++;
    if (i + 1 == N) return k[i].a;
    const float t = std::max(0.0f, frame - k[i].at) / (k[i + 1].at - k[i].at);
    return std::max(0.0f, k[i].a + t * (k[i].b + t * (k[i].c + t * k[i].d)));
}

uint32_t code(const char* s) { return s[0] && s[1] && !s[2] ? (uint32_t)(uint8_t)s[0] << 8 | (uint8_t)s[1] : 0; }
}

void add(State& s, const Part& p) {
    const bool closing = !strcmp(p.name, "spot_out"), opening = !strcmp(p.name, "spot_in");
    if (closing || (opening && p.frame < 60)) {
        const float corner = std::hypot(kHalfW + std::fabs(p.x), kHalfH + std::fabs(p.y));
        s.circle = std::min({s.circle, 1.0f, kHole * (closing ? curve(kClose, p.frame) : curve(kOpen, p.frame)) / std::min(corner, kHole)});
    } else if (!strncmp(p.name, "wld_out_", 8)) {
        s.level = code(p.name + 8);
        s.travel = p.frame;
    } else if (!strncmp(p.name, "wld_in_", 7)) {
        const float at = p.frames == kUncover ? p.frame : 0, f = std::clamp((at - 48) / 26, 0.0f, 1.0f);
        if (at >= kUncover) return;
        s.level = code(p.name + 7);
        s.travel = p.frame;
        s.fold = kFold * f * f * (2 - f);
        s.tear = kSlide * std::clamp((at - 76) / 24, 0.0f, 1.0f);
    }
}

bool fits(float w, float h) { return h > 0 && w / h * 2 * kHalfH >= kNameW; }

float Travel::step(bool shown, float frame) {
    if (!shown) {
        last_ = step_ = sum_ = 0;
        return 0;
    }
    if (frame != last_) step_ = frame > last_ ? frame - last_ : frame;
    last_ = frame;
    return sum_ += step_;
}

void on_swap(Cpu* c) {
    static Travel travel;
    State s;
    const uint32_t mgr = ld32(kFades);
    for (int i = 0; ok(mgr) && i < kChannels; i++) {
        const uint32_t fade = ld32(mgr + 4 + 4 * i), part = ok(fade) ? ld32(fade + 0x40) : 0, row = ok(part) ? ld32(fade + 0x48) : 0, name = ok(row) ? ld32(row) : 0;
        if (name < mem::kMem2Start || name > mem::kMem2End - 0x400 || ld32(part + 0x34) != kPicture) continue;
        Part p{(const char*)ppc_ptr(name), 0, 0, (float)ldf32(part + 0x58), (float)ldf32(part + 0x5C)};
        if (ld8(part + 0x170)) {
            guest_call(c, kFrame, {part + 0x78, 0});
            p.frame = (float)c->f[1].ps0;
            guest_call(c, kFrames, {part + 0x78, 0});
            p.frames = (float)c->f[1].ps0;
        }
        add(s, p);
    }
    s.travel = travel.step(s.level != 0, s.travel);
    const float gone = g_next.tear;
    g_next = g_drawing;
    g_next.paper = std::max(0.0f, 1 - gone / (2 * kHalfW));
    g_drawing = s;
}

const State& next() { return g_next; }
}
