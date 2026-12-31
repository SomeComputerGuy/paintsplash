#include "drc_turn.h"

#include <algorithm>
#include <atomic>
#include <cstring>

#include "native_rate.h"
#include "release.h"
#include "runtime.h"

namespace drc_turn {
const char* const kPatch = R"ASM([ColorSplashUSv0]
moduleMatches = 0x7467d6cf
0x02416338 = bla import.drc_turn.Slide
0x024163F4 = bla import.drc_turn.Slide
0x02416A44 = bla import.drc_turn.Pressing
0x02416B9C = bla import.drc_turn.Closing
0x02418DD8 = bla import.drc_turn.Page
[ColorSplashEUv0]
moduleMatches = 0xca6b9a52
0x02416414 = bla import.drc_turn.Slide
0x024164D0 = bla import.drc_turn.Slide
0x02416B20 = bla import.drc_turn.Pressing
0x02416C78 = bla import.drc_turn.Closing
0x02418EB4 = bla import.drc_turn.Page
)ASM";

namespace {
constexpr int kDrawn = 2, kLate = 4, kSettle = 12, kPatience = 15;
constexpr uint32_t kOpening = 1, kLeaving = 3, kClosing = 4;
std::atomic<int> g_cover{kNone};
Turn g_turn;
}

float Turn::step(const View& v, int cover) {
    cover_ = cover;
    held_ = false;
    covered_ = shown_ < 0 ? 0 : std::min(covered_ + 1, kLate);
    whole_ = cover == kWhole && covered_ == kLate ? std::min(whole_ + 1, 2) : 0;
    if (v.menu != kLeaving) closing_ = 0;
    if (cover == kNone) {
        late_ = settle_ = 0;
        return shown_ = v.raw;
    }
    if (v.field && (v.menu == kLeaving || v.menu == kClosing)) {
        settle_ = native_rate::pictures(kSettle);
        late_ = 0;
        return shown_ = 1;
    }
    if (v.raw >= 0) {
        late_ = 0;
        settle_ = v.raw > 0.5f ? 0 : std::max(0, settle_ - 1);
        return shown_ = settle_ ? 1 : v.raw;
    }
    if (shown_ >= 0 && cover == kWhole) {
        held_ = v.menu == kOpening || late_++ < kDrawn;
        if (held_) return kHold;
    }
    settle_ = 0;
    return shown_ = v.raw;
}

bool Turn::wait_to_close() {
    return cover_ != kNone && whole_ < 2 && closing_++ < native_rate::pictures(kPatience);
}

float Turn::spread(float opened, bool wanted, float by) {
    if (whole_) {
        shrinking_ = 0;
        return wanted ? 1.0f : 0.0f;
    }
    if (wanted) {
        shrinking_ = 0;
        return std::min(1.0f, opened + by);
    }
    if (opened > 0 && cover_ != kNone && shown_ >= 0 && shrinking_++ < native_rate::pictures(kPatience)) return opened;
    return std::max(0.0f, opened - by);
}

Turn& turn() { return g_turn; }
void cover(int state) { g_cover.store(state, std::memory_order_relaxed); }
int cover() { return g_cover.load(std::memory_order_relaxed); }

HLE(drc_turn, Slide) { c->r[7] = g_turn.at_once() ? 1 : c->r[5]; }

HLE(drc_turn, Pressing) { ret(c, !g_turn.at_once() && ld32(arg(c, 0) + 0x1F0) != 0); }

HLE(drc_turn, Closing) {
    static const release::Code kSliding{0x02416498};
    ret(c, g_turn.wait_to_close() ? 1 : guest_call(c, kSliding, {arg(c, 0)}));
}

HLE(drc_turn, Page) {
    const uint32_t pages = c->r[30] = c->r[3], ends = pages + 4, front = ld32(ends + 4);
    const char* wanted = (const char*)ppc_ptr(c->r[4]);
    uint32_t page = ld32(front + 4);
    while (page != ends && strcmp((const char*)ppc_ptr(ld32(page - 0xC)), wanted)) page = ld32(page + 4);
    if (page == ends) return;
    const uint32_t before = ld32(page), after = ld32(page + 4);
    st32(before + 4, after);
    st32(after, before);
    const uint32_t under = ld32(front + 4);
    st32(page, front);
    st32(page + 4, under);
    st32(under, page);
    st32(front + 4, page);
}
}
