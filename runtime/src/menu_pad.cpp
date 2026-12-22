#include "menu_pad.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <vector>

#include "game_state.h"
#include "release.h"
#include "runtime.h"

namespace menu_pad {
namespace {
constexpr float kWidth = 1280, kHeight = 720, kHeader = 100;
constexpr int kTouchFrames = 5, kMissingFrames = 20;
constexpr uint32_t kClose = 4, kWindowOk = 7;
enum Page { kStatus, kCards, kItems, kHelp };

const release::Data kMenu{0x100B5F6C}, kWindows{0x100B5F74}, kSystem{0x100B5F60};
const release::Data kItemRow{0x10130FC8}, kStatusRow{0x10130FD8};
const release::Code kCardButtons{0x0242C0BC}, kStatusRows{0x02420098};

struct Target {
    uint32_t layout, id;
    Box box;
    bool enabled;
    bool is(uint32_t l, uint32_t i) const { return layout == l && id == i; }
};

struct Finger {
    int frames = 0, at = 0;
    bool hold = false;
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

std::atomic<void (*)(const Shown&)> g_listener{nullptr};
Shown g_shown;
Repeat g_repeat;
Finger g_finger;
Target g_at{};
uint32_t g_page = 0, g_buttons = 0;
int g_tabs_due = 0, g_missing = 0;
bool g_touch_used = false, g_on_card = true, g_on_bin = false;

bool ok(uint32_t p) { return p >= mem::kMem2Start && p <= mem::kMem2End - 0x400 && !(p & 3); }

float f32(uint32_t p) {
    const uint32_t bits = ld32(p);
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

uint32_t id_of(uint32_t layout, uint32_t body) {
    const uint32_t head = ld32(layout + 0xD0);
    uint32_t p = ok(head) ? ld32(head + 4) : 0;
    for (int n = 0; n < 32 && ok(p) && p != head; n++) {
        const uint32_t key = ld32(p + 0xC);
        if (key == body) return ld32(p + 0x10);
        p = ld32(key < body ? p + 8 : p);
    }
    return ~0u;
}

bool box_of(uint32_t body, Box& out) {
    float a[6];
    const uint32_t kind = ld32(body + 0xB4), at = kind == 1 ? ld32(body + 0xD0) : body + 0xB8;
    if (kind == 2) {
        for (int i = 0; i < 6; i++) a[i] = f32(at + 4 * i);
        const uint32_t m = ld32(body + 0xD4);
        if (ok(m)) {
            for (int i = 0; i < 6; i += 3) {
                const float x = a[i], y = a[i + 1], z = a[i + 2];
                a[i] = f32(m) * x + f32(m + 4) * y + f32(m + 8) * z + f32(m + 12);
                a[i + 1] = f32(m + 16) * x + f32(m + 20) * y + f32(m + 24) * z + f32(m + 28);
            }
        }
    } else if (kind == 1 && ok(at)) {
        for (int i = 0; i < 5; i++) a[i] = f32(at + 4 * i);
    } else {
        return false;
    }
    out = {std::min(a[0], a[3]) + kWidth / 2, kHeight / 2 - std::max(a[1], a[4]), std::max(a[0], a[3]) + kWidth / 2, kHeight / 2 - std::min(a[1], a[4])};
    return out.x1 - out.x0 > 8 && out.y1 - out.y0 > 8;
}

std::vector<Target> targets() {
    std::vector<Target> all;
    const uint32_t windows = ld32(kWindows);
    if (!ok(windows)) return all;
    for (uint32_t w = ld32(windows + 0x38), n = 0; ok(w) && n < 16; w = ld32(w + 0x14C), n++) {
        for (uint32_t b = ld32(w + 0x154), k = 0; ok(b) && k < 512; b = ld32(b + 0xE4), k++) {
            const uint32_t layout = ld32(b + 4), node = ld32(b + 0x8C);
            if (!ok(layout) || !(ld32(b + 0x70) & 0x33) || ld32(b + 0x84)) continue;
            if (ok(node) && (ld8(node + 0x84) & 0x7C) && !(ld32(node + 0x88) >> 26 & 1)) continue;
            Target t{layout, id_of(layout, b), {}, false};
            if (t.id > 31 || !box_of(b, t.box)) continue;
            t.enabled = !(ld32(layout + 0xE0) >> t.id & 1) && !ld8(layout + 0xE9);
            all.push_back(t);
        }
    }
    return all;
}

void touch(const Box& from, const Box& to, bool hold = false) {
    g_finger = {&from == &to ? kTouchFrames : 4 * kTouchFrames, 0, hold, from.x(), from.y(), to.x(), to.y()};
}

bool move_finger(input::PadState& pad) {
    Finger& f = g_finger;
    if (!f.frames) return false;
    if (f.hold && (pad.buttons & input::kA)) f.at = std::min(f.at, f.frames - 2);
    const float k = std::clamp((f.at - 4) / 10.f, 0.f, 1.f);
    pad.touch = true;
    pad.tx = (f.x0 + (f.x1 - f.x0) * k) / kWidth;
    pad.ty = (f.y0 + (f.y1 - f.y0) * k) / kHeight;
    if (++f.at >= f.frames) f.frames = 0;
    return true;
}

void scroll(uint32_t at, float row, int from, int to, int last) {
    to = std::clamp(to, 0, std::max(last, 0));
    if (to == from) return;
    stf32(at + 0x00, 0);
    stf32(at + 0x04, 8);
    stf32(at + 0x08, (to + (to > from ? -0.45f : 0.45f)) * row);
    stf32(at + 0x0C, to * row);
    st32(at + 0x14, 4);
}

int row_of(uint32_t at, float row) { return row > 0 ? (int)std::lround(f32(at + 0x0C) / row) : 0; }

const Target* find(const std::vector<Target>& all, uint32_t layout, uint32_t id) {
    for (const Target& t : all) if (t.is(layout, id)) return &t;
    return nullptr;
}

void cards(Cpu* c, uint32_t panel, Dir dir) {
    const uint32_t system = ld32(kSystem), settings = ok(system) ? ld32(system + 0x10) : 0, live = ok(settings) ? ld32(settings) : 0;
    if (!ok(live) || ld32(panel + 0x68) != 3) return;
    const uint32_t type = ld32(live + 8);
    if (dir == kNone) st32(panel + 0x2A0, 0);
    st32(live + 8, 1);
    st32(panel + 0x68, 1);
    guest_call(c, kCardButtons, {panel});
    if (ld32(panel + 0x68) == 1) st32(panel + 0x68, 3);
    st32(live + 8, type);
}

bool card_box(uint32_t panel, Box& out) {
    const uint32_t first = ld32(panel + 4), n = ok(first) ? (ld32(panel + 8) - first) / 4 : 0, at = ld32(panel + 0x5C);
    const uint32_t card = at < n ? ld32(first + 4 * at) : 0;
    if (!ok(card)) return false;
    const float x = f32(card + 0x10) + kWidth / 2, y = kHeight / 2 - f32(card + 0x28);
    out = {x - 78, y - 108, x + 78, y + 108};
    return true;
}

bool seen(const Box& b) { return b.x() > 0 && b.x() < kWidth && b.y() > kHeader && b.y() < kHeight; }

void show(const Shown& now) {
    const Box &a = now.box, &b = g_shown.box;
    const float moved = std::max({std::fabs(a.x0 - b.x0), std::fabs(a.y0 - b.y0), std::fabs(a.x1 - b.x1), std::fabs(a.y1 - b.y1)});
    if (now.on == g_shown.on && (!now.on || moved < 3)) return;
    g_shown = now;
    if (auto f = g_listener.load()) f({now.on, {a.x0 / kWidth, a.y0 / kHeight, a.x1 / kWidth, a.y1 / kHeight}});
}

const Target* chosen(const std::vector<Target>& all) {
    if (const Target* t = find(all, g_at.layout, g_at.id)) {
        g_missing = 0;
        return t;
    }
    if (g_at.layout && ++g_missing < kMissingFrames) return nullptr;
    g_missing = 0;
    const Target* best = nullptr;
    auto size = [](const Target& t) { return (t.box.x1 - t.box.x0) * (t.box.y1 - t.box.y0); };
    for (const Target& t : all) {
        if (!seen(t.box)) continue;
        const float d = best ? size(t) - size(*best) : 1;
        if (!best || d > 1 || (d > -1 && (t.box.y0 < best->box.y0 - 1 || (t.box.y0 < best->box.y0 + 1 && t.box.x0 < best->box.x0)))) best = &t;
    }
    return best;
}

const Target* step(const std::vector<Target>& all, const Box& from, Dir dir) {
    std::vector<Box> boxes;
    for (const Target& t : all) boxes.push_back(t.box);
    const int i = next(boxes.data(), boxes.size(), from, dir);
    return i < 0 ? nullptr : &all[i];
}

template <class F> void keep(std::vector<Target>& all, F f) {
    all.erase(std::remove_if(all.begin(), all.end(), [&](const Target& t) { return !f(t); }), all.end());
}

constexpr uint32_t kDirs = input::kUp | input::kDown | input::kLeft | input::kRight;
constexpr uint32_t kShoulders = input::kL | input::kR | input::kZL | input::kZR;

void game_menu(Cpu* c, uint32_t menu, input::PadState& pad, uint32_t pressed) {
    const uint32_t tabs = ld32(menu + 0x18), pages = ld32(menu + 0x1C);
    if (!ok(tabs) || !ok(pages) || ld8(pages + 0x24)) return show({});
    const uint32_t tab = ld32(tabs + 0xF8), front = ld32(pages + 8), page = front - 0xC;
    if (!ok(front) || tab > kHelp) return show({});
    std::vector<Target> all = targets();

    if (g_page != page) {
        g_page = page;
        g_at = {};
        g_on_card = tab == kCards;
        g_on_bin = false;
        g_repeat = {};
    }
    const bool active = !(ld32(tabs + 0xE0) >> kClose & 1);
    if (g_tabs_due && active) {
        const int way = g_tabs_due < 0 ? -1 : 1;
        const Target* to = nullptr;
        for (int i = (int)tab + way; i >= kStatus && i <= kHelp; i += way)
            if (to = find(all, tabs, i); to && to->enabled) break;
        g_tabs_due = to && to->enabled ? g_tabs_due - way : 0;
        if (to && to->enabled) touch(to->box, to->box);
    }
    pad.buttons &= ~kShoulders;
    const Dir held = direction(pad.buttons, pad.lx, pad.ly, g_repeat.last), dir = g_repeat.step(held);
    const bool pick = pressed & input::kA;

    if (tab == kStatus) {
        if (active && ld32(page + 0x114) && (dir == kUp || dir == kDown)) {
            const float row = f32(kStatusRow);
            const int first = row_of(page + 0x120, row);
            scroll(page + 0x120, row, first, first + (dir == kUp ? -1 : 1), (int)guest_call(c, kStatusRows, {page}));
        }
        return show({});
    }

    const uint32_t panel = page + 0x18;
    Box card;
    const bool has_card = tab == kCards && active && card_box(panel, card);
    if (tab == kCards) {
        if (!active) return show({});
        keep(all, [&](const Target& t) { return t.layout == page + 0x2C8; });
        const bool details = ld8(page + 0x42C), bin = has_card && !details && !ld8(page + 0x298);
        if (!has_card) g_on_card = g_on_bin = false;
        if (g_on_bin && !bin) g_on_bin = false, g_on_card = true;
        const Box basket{1158, 146, 1262, 258};
        if (g_on_bin) {
            if (pick) touch(card, basket);
            if (dir == kDown || dir == kLeft) g_on_bin = false, g_on_card = true;
            pad.buttons &= ~(kDirs | input::kA);
            pad.lx = pad.ly = 0;
            return show({!g_touch_used && g_on_bin, basket});
        }
        if (g_on_card) {
            const Target* below = step(all, card, kDown);
            if (dir == kUp && bin) g_on_bin = true, g_on_card = false;
            if (dir == kDown && below) g_at = *below, g_on_card = false;
            if (pick)
                if (const Target* name = find(all, page + 0x2C8, 1)) touch(name->box, name->box);
            const bool sideways = held == kLeft || held == kRight;
            pad.buttons &= ~(kDirs | input::kA);
            if (sideways) pad.buttons |= held == kLeft ? input::kLeft : input::kRight;
            pad.lx = pad.ly = 0;
            cards(c, panel, sideways ? held : kNone);
            return show({});
        }
    } else if (tab == kItems) {
        if (ld32(page + 0x18)) {
            if (pressed & input::kB) pad.buttons |= input::kA;
            return show({});
        }
        const uint32_t list = ld32(page + 0x148), count = std::min(ld32(page + 0x14C), 128u);
        keep(all, [&](const Target& t) {
            return t.layout == page + 0x20 || (t.layout >= list && t.layout < list + 0x110 * count && !ld8(t.layout - 0x10 + 0x10C));
        });
    } else {
        const uint32_t window = page + 0x110;
        const bool open = std::any_of(all.begin(), all.end(), [&](const Target& t) { return t.layout == window && t.enabled; });
        keep(all, [&](const Target& t) { return open ? t.layout == window : t.layout == page + 0x18 && t.enabled; });
        if (const Target* done = open && (pressed & input::kB) ? find(all, window, kWindowOk) : nullptr) touch(done->box, done->box);
    }

    const Target* at = chosen(all);
    if (!at) return show({});
    if (dir != kNone) {
        const Target* to = step(all, at->box, dir);
        if (tab == kCards && dir == kUp && !to && has_card) {
            g_on_card = true;
            show({});
        } else if (to) {
            at = to;
        }
        if (tab == kItems && at->layout != page + 0x20) {
            const float row = f32(kItemRow);
            const int count = (int)ld32(page + 0x14C), r = (int)((at->layout - 0x10 - ld32(page + 0x148)) / 0x110) / 2, first = row_of(page + 0x15C, row);
            scroll(page + 0x15C, row, first, std::clamp(first, r - 4, r), (count + 1) / 2 - 5);
        }
    }
    g_at = *at;
    if (pick && at->enabled && seen(at->box)) touch(at->box, at->box, true);
    pad.buttons &= ~(kDirs | input::kA);
    pad.lx = pad.ly = 0;
    show({!g_touch_used && !g_on_card, at->box});
}
}

void read(Cpu* c, input::PadState& pad) {
    const uint32_t pressed = pad.buttons & ~g_buttons;
    g_buttons = pad.buttons;
    const uint32_t menu = ld32(kMenu);
    if (!(game_state::now() & game_state::kOffTv) || !ok(menu) || ld32(menu) != 2) {
        g_page = 0;
        g_tabs_due = 0;
        g_finger = {};
        return show({});
    }
    if (pad.touch) {
        g_touch_used = true;
        g_finger = {};
        return show({});
    }
    if (std::hypot(pad.rx, pad.ry) > 0.3f) g_touch_used = true;
    else if (pad.buttons || std::hypot(pad.lx, pad.ly) > 0.5f) g_touch_used = false;
    if (pressed & kShoulders) g_tabs_due = std::clamp(g_tabs_due + (pressed & (input::kL | input::kZL) ? -1 : 1), -3, 3);
    if (move_finger(pad)) {
        pad.buttons &= ~(kDirs | kShoulders | input::kA);
        pad.lx = pad.ly = 0;
        return;
    }
    game_menu(c, menu, pad, pressed);
}

void set_listener(void (*changed)(const Shown& shown)) { g_listener = changed; }
}
