#include "under_page.h"

#include <cstring>

#include "game_state.h"
#include "release.h"
#include "runtime.h"

namespace under_page {
const char* const kPatch = R"ASM([ColorSplashUSv0]
moduleMatches = 0x7467d6cf
0x023751E4 = bla import.under_page.Drawn
[ColorSplashEUv0]
moduleMatches = 0xca6b9a52
0x023752C0 = bla import.under_page.Drawn
)ASM";

namespace {
constexpr uint32_t kCameras = 0x54, kNext = 0x170, kName = 0x17C, kSettings = 0x178, kSwitch = 0x1D;
constexpr int kMost = 64;
constexpr uint32_t kTurning = 0x24;
const release::Data kScenes{0x100B5EC8}, kFieldMenu{0x100B5F6C};
const release::Code kEnded{0x026320CC};
struct Page {
    release::Data type;
    uint32_t layout;
};
// not the help page: a few points of it let the scene through
const Page kPages[] = {{{0x100458F0}, 0x2C8}, {{0x10044E4C}, 0x20}, {{0x10046178}, 0x18}};

bool ok(uint32_t p) { return p >= mem::kMem2Start && p <= mem::kMem2End - 0x400 && !(p & 3); }

// a page slides in ("In") and out on layer 0 of its layout; while the tabs turn nothing is left out
bool page_rests(Cpu* c) {
    constexpr uint32_t kOpen = game_state::kOffTv | game_state::kMenuOpen;
    if ((game_state::read() & kOpen) != kOpen) return false;
    const uint32_t menu = ld32(kFieldMenu), pages = ok(menu) ? ld32(menu + 0x1C) : 0, front = ok(pages) ? ld32(pages + 8) : 0;
    if (!ok(front) || ld8(pages + kTurning)) return false;
    for (const Page& p : kPages)
        if (ld32(front + 8) == p.type) return guest_call_preserving(c, kEnded, {front - 0xC + p.layout, 0});
    return false;
}

uint32_t menu_camera(uint32_t camera) {
    for (int n = 0; ok(camera) && n < kMost; camera = ld32(camera + kNext), n++)
        if (ok(ld32(camera + kName)) && !strcmp((const char*)ppc_ptr(ld32(camera + kName)), "camera_menu_drc_2d")) return ld8(ld32(camera + kSettings) + kSwitch) ? camera : 0;
    return 0;
}

bool hidden(Cpu* c, uint32_t camera) {
    static uint32_t page = 0;
    const uint32_t scenes = ld32(kScenes), list = ok(scenes) ? ld32(scenes + kCameras) : 0;
    if (ok(list) && camera == ld32(list)) page = page_rests(c) ? menu_camera(camera) : 0;
    if (camera == page) page = 0;
    return page;
}
}

HLE(under_page, Drawn) {
    const bool on = ld8(c->r[12] + kSwitch);
    c->r[9] = !hidden(c, c->r[30]) && on;
}
}
