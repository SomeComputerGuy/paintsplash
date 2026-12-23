#include "drc_screen.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

#include "drc_turn.h"
#include "release.h"
#include "runtime.h"

namespace drc_screen {
namespace {
float g_next = -1.0f;
std::atomic<bool> g_battle{false}, g_cards{false}, g_other{false};

bool ok(uint32_t p) { return p >= 0x10000000u && p < 0xF0000000u; }

bool cutout_ends() {
    static const release::Data kCutouts{0x100B5F20};
    const uint32_t scene = ld32(kCutouts), steps = ok(scene) ? ld32(scene + 4) : 0, step = ok(steps) ? ld32(steps + 0x4C) : 0;
    return step >= 13 && step < 18;
}

Cover read() {
    static const release::Data kFieldMenu{0x100B5F6C}, kScenes{0x100B5EC8};
    Cover c{};
    uint32_t fm = ld32(kFieldMenu), cb = ok(fm) ? ld32(fm + 0x20) : 0, mgr = ld32(kScenes);
    if (!ok(cb) || !ok(mgr)) return c;
    c.field = ld8(fm + 0x10) != 0;
    c.coverIn = ld8(cb + 0x1F4) == 0;
    c.menu = ld32(fm);
    c.menuClosed = c.menu == 0;
    c.button = (float)ldf32(cb + 0x208);
    uint32_t list = ld32(mgr + 0x54);
    for (uint32_t cam = ok(list) ? ld32(list) : 0, k = 0; ok(cam) && k < 256; cam = ld32(cam + 0x170), k++) {
        uint32_t name = ld32(cam + 0x17C), st = ld32(cam + 0x178);
        if (!ok(name) || !ok(st)) continue;
        char n[48];
        strncpy(n, (const char*)ppc_ptr(name), sizeof n - 1);
        n[sizeof n - 1] = 0;
        if (!strstr(n, "drc") || !strncmp(n, "fade_camera_drc", 15)) continue;
        if (!strncmp(n, "paperyze_camera_drc", 19) && cutout_ends()) continue;
        bool on = ld8(st + 0x1D) != 0;
        if (!strcmp(n, "camera_menu_drc_2d")) c.menuCamera = on;
        else if (!strcmp(n, "btl_camera_drc_2d")) c.cards = on, c.battleCamera |= on;
        else if (!strcmp(n, "btl_camera_drc_slot_2d")) c.battleCamera |= on;
        else c.otherCamera |= on;
    }
    return c;
}

}

float kind(const Cover& c) {
    if (!c.field || !c.coverIn || !c.menuClosed || !c.menuCamera || c.battleCamera || c.otherCamera || !std::isfinite(c.button)) return -1.0f;
    return std::clamp(c.button, 0.0f, 1.0f);
}

bool battle(const Cover& c) { return c.battleCamera && !c.otherCamera; }

void on_swap() {
    Cover c = read();
    const drc_turn::View view{kind(c), c.menu, c.field && c.menuCamera && !c.battleCamera && !c.otherCamera};
    g_next = drc_turn::turn().step(view, drc_turn::cover());
    g_battle.store(battle(c), std::memory_order_relaxed);
    g_cards.store(c.cards, std::memory_order_relaxed);
    g_other.store(c.otherCamera, std::memory_order_relaxed);
}

bool other_now() { return g_other.load(std::memory_order_relaxed); }

bool battle_now() { return g_battle.load(std::memory_order_relaxed); }

bool cards_now() { return g_cards.load(std::memory_order_relaxed); }

float next() { return g_next; }

}
