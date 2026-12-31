#include "drc_fade.h"

#include <algorithm>
#include <cmath>

#include "drc_start.h"
#include "game_state.h"
#include "native_rate.h"
#include "release.h"
#include "runtime.h"

namespace drc_fade {
namespace {
constexpr float kPictureFade = 1 / 8.0f;
const release::Data kFades{0x100B5F64}, kColourFade{0x100287F4};
uint32_t g_next = 0;

bool ok(uint32_t p) { return p >= mem::kMem2Start && p <= mem::kMem2End - 0x400 && !(p & 3); }

Seen read(char scene, bool only_picture) {
    Seen s;
    s.film = scene == 'F' && !only_picture;
    const uint32_t mgr = ld32(kFades), fade = ok(mgr) ? ld32(mgr + 4) : 0, part = ok(fade) ? ld32(fade + 0x44) : 0;
    if (!ok(part)) return s;
    s.any = true;
    s.colour = ld32(part + 0x34) == kColourFade;
    if (s.colour) {
        s.kind = ld32(part + 0x38);
        s.frame = ld32(part + 0x44);
        s.frames = ld32(part + 0x48);
        s.rgb = ld32(part + 0x4C) >> 8;
    } else {
        s.kind = ld32(part + 0x40);
    }
    return s;
}
}

uint32_t Fade::step(const Seen& s) {
    if (s.film) {
        dark_ = 1;
        rgb_ = 0;
    } else if (!s.any) {
        dark_ = 0;
    } else if (s.colour) {
        const float done = std::min(1.0f, (float)s.frame / (float)std::max(1u, s.frames));
        dark_ = s.kind == kIn ? 1 - done : s.kind == kOut ? done : 1;
        rgb_ = s.rgb;
    } else {
        dark_ = std::clamp(dark_ + (s.kind == kIn ? -1 : 1) * kPictureFade / native_rate::pictures(1), 0.0f, 1.0f);
        rgb_ = 0;
    }
    return (uint32_t)std::lround(255 * dark_) << 24 | rgb_;
}

void on_swap(char scene) {
    static Fade fade;
    static drc_start::Start start;
    const bool only_picture = game_state::now() & game_state::kOffTv;
    g_next = start.step(scene, fade.step(read(scene, only_picture)), only_picture);
}

uint32_t next() { return g_next >> 24 ? g_next : 0; }
}
