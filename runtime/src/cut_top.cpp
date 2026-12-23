#include "cut_top.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <iterator>

#include "game_state.h"
#include "release.h"
#include "runtime.h"
#include "savestate.h"
#include "vk/vk_window.h"

namespace cut_top {
const char* const kPatch = R"ASM([ColorSplashUSv0]
moduleMatches = 0x7467d6cf
0x023113C0 = bla import.cut_top.Message
[ColorSplashEUv0]
moduleMatches = 0xca6b9a52
0x0231149C = bla import.cut_top.Message
)ASM";

namespace {
constexpr uint32_t kFalls = 2, kSlides = 3, kEnds = 13, kSteps = 18, kSliding = 1;
constexpr uint32_t kPhoto = 0x54, kTvPaper = 0x40, kPadPaper = 0x44, kPadFade = 0x7C, kFrame = 0x48, kFrames = 0x50;
constexpr float kStill = 8, kFramesEach = 2;
constexpr float kPhotoEdge[][2] = {
    {0, 0}, {0.140f, 0.080f}, {0.275f, 0.212f}, {0.404f, 0.341f}, {0.526f, 0.462f}, {0.637f, 0.570f}, {0.735f, 0.666f}, {0.813f, 0.745f}, {0.876f, 0.812f},
    {0.921f, 0.869f}, {0.952f, 0.916f}, {0.970f, 0.956f}, {0.980f, 0.983f}, {0.983f, 1}, {0.983f, 1}, {0.985f, 1}, {0.990f, 1}};
const release::Data kCutouts{0x100B5F20};
const release::Code kShow{0x02608E54};
std::array<uint32_t, 3> g_message{};
double g_message_time = 0;
std::atomic<bool> g_want{false};
Now g_next;

bool ok(uint32_t p, uint32_t size = 0x400) { return p >= mem::kMem2Start && p <= mem::kMem2End - size && !(p & 3); }
uint32_t follow(uint32_t p, uint32_t at) { return ok(p) ? ld32(p + at) : 0; }
uint32_t clock_of(uint32_t model) { return follow(follow(follow(model, 0x114), 0x78), 0); }

Seen read() {
    const uint32_t state = game_state::read(), scene = ld32(kCutouts), steps = follow(scene, 4);
    Seen s{(state & game_state::kCutout) != 0, (state & game_state::kOffTv) != 0};
    if (!s.cutout || !ok(steps)) return s;
    s.step = ld32(steps + 0x4C);
    s.phase = s.step < kSteps ? follow(ld32(steps + 4 + 4 * s.step), 0xC) : 0;
    if (const uint32_t clock = clock_of(follow(scene, kPhoto)); ok(clock)) s.photo = (float)ldf32(clock + kFrame);
    if (const uint32_t fade = ld32(scene + kPadFade); ok(fade)) {
        const float left = (float)ldf32(fade + 4), all = (float)ldf32(fade + 8);
        if (left > 0 && left <= all) s.white = left / all;
    }
    return s;
}

void same_time() {
    const uint32_t scene = ld32(kCutouts), from = clock_of(follow(follow(scene, kTvPaper), 0)), to = clock_of(follow(follow(scene, kPadPaper), 0));
    if (!ok(from) || !ok(to) || !ld32(to + kFrames) || ld32(to + kFrames) != ld32(from + kFrames)) return;
    st32(to + kFrame, ld32(from + kFrame));
    st32(to + kFrame + 4, ld32(from + kFrame + 4));
}
}

Now now(const Seen& s, bool wanted, bool extend) {
    Now n;
    if (!s.cutout || s.one || !(wanted || extend)) return n;
    if (s.step == kEnds) n.white = s.white;
    if (s.step >= kEnds) return n;
    if (wanted && s.step >= kFalls) n.parts = kFull;
    if (s.step < kSlides || (s.step == kSlides && s.phase < kSliding)) {
        n.parts |= kBefore;
        return n;
    }
    n.parts |= kSheet | (wanted ? kTop : 0);
    if (s.step > kSlides || s.phase > kSliding) return n;
    const float at = std::isfinite(s.photo) ? std::clamp((s.photo - kStill) / kFramesEach, 0.0f, (float)std::size(kPhotoEdge) - 1) : 0;
    const size_t i = (size_t)at, j = std::min(i + 1, std::size(kPhotoEdge) - 1);
    for (int k = 0; k < 2; k++) n.missing[k] = 1 - (kPhotoEdge[i][k] + (at - i) * (kPhotoEdge[j][k] - kPhotoEdge[i][k]));
    return n;
}

void want(bool on) { g_want.store(on, std::memory_order_relaxed); }

void on_swap(Cpu* c) {
    static unsigned loads = 0;
    if (const unsigned n = ss::load_count(); n != loads) {
        loads = n;
        g_message = {};
    }
    g_next = now(read(), g_want.load(std::memory_order_relaxed), gfx::drc_shape() == 2);
    if (g_next.parts & kSheet) same_time();
    if (!g_message[0] || g_next.missing[0] > 0) return;
    const bool show = (g_next.parts & (kSheet | kTop)) == kSheet;
    if (show || !(g_next.parts & kBefore)) {
        if (show) {
            c->f[1].ps0 = c->f[1].ps1 = g_message_time;
            guest_call(c, kShow, {g_message[0], g_message[1], g_message[2]});
        }
        g_message = {};
    }
}

const Now& next() { return g_next; }

uint32_t veil(uint32_t other) { return other || g_next.white <= 0 ? other : (uint32_t)std::lround(255 * g_next.white) << 24 | 0xFFFFFF; }

HLE(cut_top, Message) {
    if (g_next.parts & kFull) return;
    if (!(g_next.parts & kBefore)) {
        guest_call(c, kShow, {arg(c, 0), arg(c, 1), arg(c, 2)});
        return;
    }
    g_message = {arg(c, 0), arg(c, 1), arg(c, 2)};
    g_message_time = c->f[1].ps0;
}
}
