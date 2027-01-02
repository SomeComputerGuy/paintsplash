#include "menu_pad.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

#include "fast_scene.h"
#include "game_menu.h"
#include "game_state.h"
#include "map_hold.h"
#include "native_rate.h"
#include "release.h"
#include "runtime.h"

namespace menu_pad {
namespace {
constexpr float kWidth = 1280, kHeight = 720, kHeader = 100, kBinDown = 220, kSellRow = 528, kSellRows = 265;
constexpr int kTouchFrames = 5, kMissingFrames = 20;
constexpr int kFitting = 7;
constexpr std::chrono::milliseconds kTogether{110}, kPageHeld{600}, kPageAgain{470};
constexpr uint32_t kClose = 4, kWindowOk = 7, kPageBack = 4, kPageNext = 5, kShopBuy = 0, kShopBack = 2, kShopNext = 3, kShopChosen = 0xFA, kCardName = 23, kDonate = 0x19A;
constexpr uint32_t kHolePanel = 0x8924, kHoleCards = 2, kHolePaint = 6, kHoleCardName = 2, kBinAt = 0x2A0;
constexpr uint32_t kSelling = 13, kSellReady = 14, kSellName = 6, kSellCard = 32, kPanelTouch = 5;
constexpr uint32_t kBattleCards = 0x668, kBattleStep = 0x6D0, kBattleInfo = 0x6D4, kBattleAsks = 0x1F34, kBattleLocks = 0x1F41, kBattleWindow = 0x1C, kWindowStep = 0x2C2C, kWindowAsks = 2, kChooses = 1, kPlays = 2, kBattleSpins = 0x38200, kSpinRuns = 0x10200;
constexpr float kDonePainting = 500, kSpinBelow = 130;
constexpr uint32_t kDirs = input::kUp | input::kDown | input::kLeft | input::kRight;
constexpr uint32_t kShoulders = input::kL | input::kR | input::kZL | input::kZR;
enum Page { kStatus, kCards, kItems, kHelp };

const release::Data kMenu{0x100B5F6C}, kWindows{0x100B5F74}, kSystem{0x100B5F60}, kCutouts{0x100B5F20}, kBattleUi{0x100B5F44};
const release::Data kItemRow{0x10130FC8}, kStatusRow{0x10130FD8};
const release::Data kGallery{0x1008BE8C}, kTasks{0x100B5EC4}, kCardShopName{0x10091490};
const release::Code kCardButtons{0x0242C0BC}, kStatusRows{0x02420098}, kItemRows{0x0241A0F8}, kGalleryPages{0x025FEC48}, kShopPages{0x0262C1F4};
const release::Code kGoTo{0x024273E4}, kPlaySound{0x025A1B34};
const release::Data kSoundOwner{0x10046718}, kCursorSound{0x1004671C};

struct Target {
    uint32_t layout, id;
    Box box;
    bool enabled;
    uint32_t group;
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
uint32_t g_page = 0, g_buttons = 0, g_kept_dirs = 0;
int g_tabs_due = 0, g_missing = 0;
bool g_touch_used = false, g_on_card = true, g_on_bin = false, g_shared_a = false, g_kept_a = false, g_kept_way = false, g_by_finger = false;

bool ok(uint32_t p) { return p >= mem::kMem2Start && p <= mem::kMem2End - 0x400 && !(p & 3); }

float f32(uint32_t p) {
    const uint32_t bits = ld32(p);
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

uint32_t entry_of(uint32_t layout, uint32_t body) {
    const uint32_t head = ld32(layout + 0xD0);
    uint32_t p = ok(head) ? ld32(head + 4) : 0;
    for (int n = 0; n < 32 && ok(p) && p != head; n++) {
        const uint32_t key = ld32(p + 0xC);
        if (key == body) return p;
        p = ld32(key < body ? p + 8 : p);
    }
    return 0;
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

struct Frame {
    uint32_t panel = 0;
    int card = -1;
    bool still = false;
};
Frame g_frame;
constexpr uint32_t kAt = 0x5C, kMode = 0x68, kMiddle = 0xB8, kScroll = 0xBC, kFingerOn = 0x134, kDragged = 0x138, kPlace = 0xF4, kRow = 0x120, kModels = 0x190, kFramed = 0x268;
constexpr unsigned kPulse = 15;
struct Moved {
    uint32_t panel = 0, at = 0, mode = 0;
    uint8_t framed = 0;
};
Moved g_moved;

template <class F> void each_body(F f) {
    const uint32_t windows = ld32(kWindows);
    if (!ok(windows)) return;
    for (uint32_t w = ld32(windows + 0x38), n = 0; ok(w) && n < 16; w = ld32(w + 0x14C), n++)
        for (uint32_t b = ld32(w + 0x154), k = 0; ok(b) && k < 512; b = ld32(b + 0xE4), k++)
            if (const uint32_t layout = ld32(b + 4); ok(layout)) f(b, layout);
}

bool is_shown(uint32_t body) {
    const uint32_t node = ld32(body + 0x8C);
    return (ld32(body + 0x70) & 0x33) && !(ok(node) && (ld8(node + 0x84) & 0x7C) && !(ld32(node + 0x88) >> 26 & 1));
}

std::vector<Target> targets() {
    std::vector<Target> all;
    each_body([&](uint32_t b, uint32_t layout) {
        if (!is_shown(b) || (ld32(b + 0x84) && !(g_shared_a && layout == g_at.layout))) return;
        const uint32_t entry = entry_of(layout, b);
        Target t{layout, entry ? ld32(entry + 0x10) : ~0u, {}, false, ld32(b + 0x1C)};
        if (t.id > 31 || !box_of(b, t.box)) return;
        t.enabled = !(ld32(layout + 0xE0) >> t.id & 1) && !ld8(layout + 0xE9);
        all.push_back(t);
    });
    return all;
}

struct Caller {
    uint32_t layout = 0, object = 0;
};

Caller calls(uint32_t function) {
    Caller found;
    each_body([&](uint32_t b, uint32_t layout) {
        if (found.layout) return;
        const uint32_t entry = entry_of(layout, b);
        if (entry && ld32(entry + 0x20) == function) found = {layout, ld32(entry + 0x18)};
    });
    return found;
}

uint32_t gallery() {
    const uint32_t object = calls(kGalleryPages).object;
    return ok(object) ? object : 0;
}

void touch(const Box& from, const Box& to, bool hold = false) {
    g_finger = {native_rate::pictures(&from == &to ? kTouchFrames : 4 * kTouchFrames), 0, hold, from.x(), from.y(), to.x(), to.y()};
}

bool move_finger(input::PadState& pad) {
    Finger& f = g_finger;
    if (!f.frames) return false;
    if (f.hold && (g_buttons & input::kA)) f.at = std::min(f.at, f.frames - 2);
    const float k = std::clamp((f.at / (float)native_rate::pictures(1) - 4) / 10, 0.f, 1.f);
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

uint32_t live_settings() {
    const uint32_t system = ld32(kSystem), settings = ok(system) ? ld32(system + 0x10) : 0;
    return ok(settings) ? ld32(settings) : 0;
}

void cards(Cpu* c, uint32_t panel) {
    const uint32_t live = live_settings();
    const uint32_t state = ld32(panel + 0x68), type = ok(live) ? ld32(live + 8) : 0;
    if (!ok(live) || (state != 3 && state != 4 && state != kPanelTouch)) return;
    st32(live + 8, 1);
    st32(panel + 0x68, 1);
    guest_call(c, kCardButtons, {panel});
    if (ld32(panel + 0x68) == 1) st32(panel + 0x68, state);
    st32(live + 8, type);
}

void move_card(Cpu* c, uint32_t panel, input::PadState& pad, Dir dir) {
    pad.buttons &= ~(kDirs | input::kA);
    if (dir == kLeft) pad.buttons |= input::kLeft;
    if (dir == kRight) pad.buttons |= input::kRight;
    pad.lx = pad.ly = 0;
    cards(c, panel);
}

uint32_t card_at(uint32_t panel, uint32_t at) {
    const uint32_t first = ld32(panel + 4), end = ld32(panel + 8);
    const uint32_t n = ok(first) && ok(end) && end >= first ? (end - first) / 4 : 0, card = at < n ? ld32(first + 4 * at) : 0;
    return ok(card) ? card : 0;
}

Box box_of_card(uint32_t card) {
    const float x = f32(card + 0x10) + kWidth / 2, y = kHeight / 2 - f32(card + 0x28);
    return {x - 78, y - 108, x + 78, y + 108};
}

bool card_box(uint32_t panel, Box& out) {
    const uint32_t card = card_at(panel, ld32(panel + 0x5C));
    if (card) out = box_of_card(card);
    return card;
}

bool seen(const Box& b, float top = kHeader) { return b.x() > 0 && b.x() < kWidth && b.y() > top && b.y() < kHeight; }

void show(Shown now) {
    const Box &a = now.box, &b = g_shown.box;
    const float moved = std::max({std::fabs(a.x0 - b.x0), std::fabs(a.y0 - b.y0), std::fabs(a.x1 - b.x1), std::fabs(a.y1 - b.y1)});
    if (now.on == g_shown.on && (!now.on || moved < (g_on_bin ? 0.5f : 3.0f))) return;
    g_shown = now;
    if (auto f = g_listener.load()) f({now.on, {a.x0 / kWidth, a.y0 / kHeight, a.x1 / kWidth, a.y1 / kHeight}});
}

const Target* chosen(const std::vector<Target>& all, float top = kHeader) {
    if (const Target* t = find(all, g_at.layout, g_at.id)) {
        g_missing = 0;
        return t;
    }
    if (g_at.layout && ++g_missing < native_rate::pictures(kMissingFrames)) return nullptr;
    g_missing = 0;
    const Target* best = nullptr;
    auto size = [](const Target& t) { return (t.box.x1 - t.box.x0) * (t.box.y1 - t.box.y0); };
    for (const Target& t : all) {
        if (!seen(t.box, top)) continue;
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

void close_menu(input::PadState& pad) {
    g_kept_dirs = input::kUp;
    pad.buttons = (pad.buttons & ~kDirs) | input::kB;
    show({});
}

void game_menu(Cpu* c, uint32_t menu, input::PadState& pad, uint32_t pressed, bool easy) {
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
    const bool drop_one = tab == kCards && ld8(menu + 0x26);
    const bool active = drop_one ? !(ld32(page + 0x2C8 + 0xE0) & 3) : !(ld32(tabs + 0xE0) >> kClose & 1);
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
    const bool pick = pressed & input::kA, closes = easy && active && !drop_one && dir == kUp && (pressed & input::kUp);

    if (tab == kStatus) {
        if (closes && (!ld32(page + 0x114) || row_of(page + 0x120, f32(kStatusRow)) <= 0)) return close_menu(pad);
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
    bool window_open = false;
    const auto mark = [&](const Box& box) {
        const bool on = !g_touch_used && !g_on_card;
        if (on && tab == kCards) g_frame = {panel, -1, g_on_bin};
        show({on, box});
    };
    if (tab == kCards) {
        if (!active) return show({});
        keep(all, [&](const Target& t) { return t.layout == page + 0x2C8; });
        const bool details = window_open = ld8(page + 0x42C), bin = has_card && !details && !ld8(page + 0x298);
        if (!has_card) g_on_card = g_on_bin = false;
        if (g_on_bin && !bin) g_on_bin = false, g_on_card = true;
        const float down = (kHeight / 2 - f32(page + kBinAt)) / kBinDown;
        const Box basket{1158, 146 * down, 1262, 258 * down};
        if (closes && !details && (g_on_bin || (g_on_card && !bin) || (!has_card && all.empty()))) return close_menu(pad);
        if (g_on_bin) {
            if (pick) touch(card, basket);
            if (dir == kDown || dir == kLeft) g_on_bin = false, g_on_card = true;
            pad.buttons &= ~(kDirs | input::kA);
            pad.lx = pad.ly = 0;
            static unsigned loops = 0;
            const float out = 3 + 3 * std::sin(++loops % native_rate::pictures(kPulse) * 6.2831853f / native_rate::pictures(kPulse));
            return mark({basket.x0 - out, basket.y0 - out, basket.x1 + out, basket.y1 + out});
        }
        if (g_on_card) {
            const Target* below = step(all, card, kDown);
            if (dir == kUp && bin) g_on_bin = true, g_on_card = false;
            if (dir == kDown && below) g_at = *below, g_on_card = false;
            if (pick)
                if (const Target* name = find(all, page + 0x2C8, 1)) touch(name->box, name->box);
            move_card(c, panel, pad, dir);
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
        const bool open = window_open = std::any_of(all.begin(), all.end(), [&](const Target& t) { return t.layout == window && t.enabled; });
        keep(all, [&](const Target& t) { return open ? t.layout == window : t.layout == page + 0x18 && t.enabled; });
        if (const Target* done = open && (pressed & input::kB) ? find(all, window, kWindowOk) : nullptr) touch(done->box, done->box);
    }

    const Target* at = chosen(all);
    if (closes && !window_open && all.empty()) return close_menu(pad);
    if (!at) return show({});
    if (dir != kNone) {
        const Target* to = step(all, at->box, dir);
        if (closes && !window_open && !to && !has_card) return close_menu(pad);
        if (tab == kCards && dir == kUp && !to && has_card) {
            g_on_card = true;
            show({});
        } else if (to) {
            at = to;
        }
        if (tab == kItems && at->layout != page + 0x20) {
            const float row = f32(kItemRow);
            const int count = (int)ld32(page + 0x14C), r = (int)((at->layout - 0x10 - ld32(page + 0x148)) / 0x110) / 2, first = row_of(page + 0x15C, row);
            const int last = (int)guest_call(c, kItemRows, {page}), shown = (count + 1) / 2 - last;
            scroll(page + 0x15C, row, first, std::clamp(first, r - shown + 1, r), last);
        }
    }
    g_at = *at;
    if (pick && at->enabled && seen(at->box)) touch(at->box, at->box, true);
    pad.buttons &= ~(kDirs | input::kA);
    pad.lx = pad.ly = 0;
    mark(at->box);
}

void cutout(Cpu* c, input::PadState& pad, uint32_t pressed) {
    const uint32_t scene = ld32(kCutouts), window = ok(scene) ? ld32(scene + kHolePanel) : 0;
    const Dir dir = g_repeat.step(direction(pad.buttons, pad.lx, pad.ly, g_repeat.last));
    show({});
    if (!ok(window)) return;
    const float x = f32(window + 0x290) + kWidth / 2, y = kHeight / 2 - f32(window + 0x294);
    const Box hole{x, y, x, y};
    if (ld32(window) == kHolePaint) {
        if (pressed & input::kA) touch(hole, hole, true);
        pad.buttons &= ~input::kA;
        return;
    }
    Box card;
    const uint32_t panel = window + 0x18;
    if (ld32(window) != kHoleCards || ld8(window + 0x430) || !card_box(panel, card)) return;
    const std::vector<Target> all = targets();
    const Target* name = pressed & input::kX ? find(all, window + 0x2D0, kHoleCardName) : nullptr;
    if (name) touch(name->box, name->box);
    else if (pressed & input::kA) touch(card, hole);
    move_card(c, panel, pad, dir);
}

uint32_t card_shop() {
    const uint32_t tasks = ld32(kTasks), list = tasks ? ld32(tasks + 0x32C) : 0;
    uint32_t task = list ? ld32(list) : 0;
    for (int n = 0; n < 512 && ok(task); n++, task = ld32(task + 0x1C))
        if (ld32(task) == kCardShopName) return task;
    return 0;
}

void sell(Cpu* c, uint32_t shop, input::PadState& pad, uint32_t pressed) {
    const uint32_t state = ld32(shop + 0x38), layout = ld32(shop + 0x54), panel = ld32(shop + 0x58);
    if ((state != kSelling && state != kSellReady) || !ok(layout) || !ok(panel)) {
        g_page = 0;
        g_shared_a = false;
        return show({});
    }
    const bool opens = g_page != shop;
    if (opens || g_by_finger) {
        g_page = shop;
        g_at = {};
        g_on_card = true;
        g_repeat = {};
        g_by_finger = false;
    }
    if (opens) {
        pad.buttons &= ~(kDirs | input::kA);
        return show({});
    }
    const Dir held = direction(pad.buttons, pad.lx, pad.ly, g_repeat.last);
    const bool ready = state == kSellReady, pick = ready && (pressed & input::kA);
    const Dir dir = ready ? g_repeat.step(held) : kNone;
    std::vector<Target> all = targets();
    const Target* name = find(all, layout, kSellName);
    if (ld8(shop + 0x3C)) {
        if (name && name->enabled && (pick || (ready && (pressed & input::kX)))) touch(name->box, name->box);
        g_on_card = true;
        g_shared_a = false;
        move_card(c, panel, pad, dir);
        return show({});
    }

    Box hand;
    bool framed = false;
    std::vector<Target> picked, rest, under;
    for (uint32_t i = 0, card; (card = card_at(panel, i)); i++) {
        const bool chosen = ld32(card + 0x120);
        (chosen ? picked : rest).push_back({card, kSellCard, box_of_card(card), true, 0});
        if (!chosen && i == ld32(panel + 0x5C)) hand = rest.back().box, framed = true;
    }
    const auto nearest = [](const std::vector<Target>& cards, float x) {
        const auto it = std::min_element(cards.begin(), cards.end(), [&](const Target& a, const Target& b) { return std::fabs(a.box.x() - x) < std::fabs(b.box.x() - x); });
        return it == cards.end() ? nullptr : &*it;
    };
    const bool has_hand = !rest.empty();
    const auto mark = [&](const Target& t) {
        if (g_touch_used) return show({});
        g_frame = {panel, -1};
        for (uint32_t i = 0, card; t.id == kSellCard && (card = card_at(panel, i)); i++)
            if (card == t.layout) g_frame.card = (int)i;
        show({t.id != kSellCard, t.box});
    };
    if (has_hand && !framed) hand = nearest(rest, kWidth / 2)->box;
    const float row = has_hand ? hand.y() : kSellRow;
    std::vector<Target> over = picked;
    for (const Target& t : all)
        if (t.layout == layout && seen(t.box, 0)) (t.box.y() < row ? over : under).push_back(t);
    if (name && name->enabled && has_hand && ready && (pressed & input::kX)) touch(name->box, name->box);

    const Target* at = find(over, g_at.layout, g_at.id);
    const bool below = !at && (at = find(under, g_at.layout, g_at.id));
    if (!at && (!has_hand || (!g_on_card && g_at.id == kSellCard))) at = nearest(picked, g_at.id == kSellCard ? g_at.box.x() : kWidth / 2);
    g_on_card = has_hand && (g_on_card || !at);
    g_shared_a = !g_on_card;
    if (g_on_card) {
        const Target* to = dir == kUp ? picked.empty() ? step(over, hand, dir) : nearest(picked, hand.x()) : dir == kDown ? step(under, hand, dir) : nullptr;
        if (to) g_at = *to, g_on_card = false;
        else if (!framed && (pick || dir != kNone)) touch(hand, hand);
        else if (pick) touch(hand, {hand.x0, hand.y0 - kSellRows, hand.x1, hand.y1 - kSellRows});
        move_card(c, panel, pad, framed ? dir : kNone);
        return to ? mark(*to) : show({});
    }
    pad.buttons &= ~(kDirs | input::kA);
    pad.lx = pad.ly = 0;
    if (!at) return show({});
    if (dir != kNone) {
        if (const Target* to = step(below ? under : over, at->box, dir)) at = to;
        else if (dir == (below ? kUp : kDown) && has_hand) g_on_card = true;
        else if (dir == (below ? kUp : kDown) && (to = step(below ? over : under, at->box, dir))) at = to;
    }
    g_at = *at;
    if (g_on_card && !framed) touch(hand, hand);
    if (pick && !g_on_card && at->enabled) touch(at->box, at->id == kSellCard ? Box{at->box.x0, at->box.y0 + kSellRows, at->box.x1, at->box.y1 + kSellRows} : at->box);
    if (g_on_card) return show({});
    mark(*at);
}

std::vector<Target> battle_buttons(uint32_t ui) {
    std::vector<Target> all;
    each_body([&](uint32_t b, uint32_t layout) {
        Target t{ui, b, {}, true, 0};
        if (layout == ui && is_shown(b) && !ld32(b + 0x84) && box_of(b, t.box) && seen(t.box, 0)) all.push_back(t);
    });
    return all;
}

struct Shoulders {
    uint32_t kept = 0, one = 0;
    std::chrono::steady_clock::time_point since, next;
    bool waits = false;
};
Shoulders g_shoulders;

bool takes_pages(uint32_t ui) {
    const uint32_t panel = ui + kBattleCards, window = ld32(ui + kBattleWindow);
    return ld32(ui + kBattleStep) == kChooses && !ld8(ui + kBattleInfo) && !ld8(ui + kBattleLocks) && !ld8(ui + kBattleLocks + 1) && ok(window) &&
           ld32(window + kWindowStep) == kWindowAsks && ld32(panel + kFingerOn) == ~0u && ld32(panel + kDragged) == ~0u && !fast_scene::offered();
}

void turn_page(Cpu* c, uint32_t panel, bool on) {
    std::vector<uint32_t> row;
    for (uint32_t i = 0, card; (card = card_at(panel, i)); i++)
        if (ld32(card + kPlace) == ~0u && !ld32(card + kRow)) row.push_back(i);
    if (row.empty()) return;
    g_on_card = true;
    const uint32_t from = ld32(panel + (g_touch_used && row.size() > kFitting ? kMiddle : kAt));
    const int last = (int)row.size() - 1, at = std::min((int)(std::lower_bound(row.begin(), row.end(), from) - row.begin()), last);
    const uint32_t to = row[std::clamp(at + (on ? kFitting : -kFitting), 0, last)];
    if (to == from && to == ld32(panel + kAt)) return;
    guest_call(c, kGoTo, {panel, to, 1});
    stf32(panel + kScroll, 0);
    c->f[1].ps0 = c->f[1].ps1 = c->f[2].ps0 = c->f[2].ps1 = 0;
    c->f[3].ps0 = c->f[3].ps1 = 1;
    guest_call(c, kPlaySound, {kSoundOwner, kCursorSound, 0, 0x21});
}

// With two displays and the touch controls of its settings the game reads no button here: the button on the picture is touched instead.
void touch_spin_button(uint32_t ui) {
    const uint32_t live = live_settings();
    if (!ok(live) || ld32(live + 8) == 1) return;
    for (const Target& t : battle_buttons(ui))
        if (std::fabs(t.box.x() - kWidth / 2) < 40 && t.box.y() < kSpinBelow) return touch(t.box, t.box);
}

// While cards are chosen, L and R page through them, and only both together reach the game, which starts the Battle Spin.
void shoulders(Cpu* c, input::PadState& pad, uint32_t pressed, uint32_t state) {
    constexpr uint32_t kBoth = input::kL | input::kR;
    Shoulders& s = g_shoulders;
    const uint32_t ui = ld32(kBattleUi), down = pad.buttons & kBoth, fresh = pressed & kBoth;
    s.kept &= down;
    if (!(state & game_state::kChoosing) || !ok(ui) || (ld32(ui + kBattleAsks) & kSpinRuns)) {
        s.one = 0;
        pad.buttons &= ~s.kept;
        return;
    }
    const auto page = [&] {
        if (takes_pages(ui)) turn_page(c, ui + kBattleCards, s.one == input::kR);
    };
    if (s.one && !(down & s.one)) {
        if (s.waits) page();
        s.one = 0;
    }
    const auto now = std::chrono::steady_clock::now();
    s.kept |= fresh;
    if (fresh == kBoth || (fresh && s.one && now - s.since <= kTogether)) {
        s.one = s.kept = 0;
        if (!(state & game_state::kOffTv)) touch_spin_button(ui);
    } else if (fresh) {
        s.since = now;
        s.next = s.one ? now : now + kTogether;
        s.one = fresh;
        s.waits = true;
    }
    if (s.one && now >= s.next) {
        page();
        s.next = now + (s.waits ? kPageHeld : kPageAgain);
        s.waits = false;
    }
    pad.buttons &= ~s.kept;
}

void battle(input::PadState& pad, uint32_t pressed, uint32_t state) {
    const uint32_t ui = ld32(kBattleUi), step_now = ok(ui) ? ld32(ui + kBattleStep) : 0;
    const Dir held = direction(pad.buttons, pad.lx, pad.ly, g_repeat.last), dir = g_repeat.step(held);
    const bool pick = pressed & input::kA, chooses = step_now == kChooses;
    if (held == kNone) g_kept_way = false;
    const auto keep_way = [&] {
        pad.buttons &= ~kDirs;
        pad.lx = pad.ly = 0;
        g_kept_way = held != kNone;
    };
    if (g_kept_way) keep_way();
    if (state & game_state::kLooking) {
        if (pick) pad.buttons |= input::kB;
        return show({});
    }
    std::vector<Target> all;
    const bool open = ok(ui) && ld8(ui + kBattleInfo);
    if ((state & game_state::kChoosing) && (chooses || step_now == kPlays) && !open && !(ld32(ui + kBattleAsks) & kBattleSpins)) all = battle_buttons(ui);
    if (!chooses && std::any_of(all.begin(), all.end(), [](const Target& t) { return t.box.y() > kDonePainting; })) all.clear();
    if (open && pick) pad.buttons |= input::kX;

    Box card{kWidth / 2, kHeight / 2, kWidth / 2, kHeight / 2};
    if (chooses && !all.empty() && !card_box(ui + kBattleCards, card)) all.clear();
    if (g_touch_used) g_on_card = true;
    const Target* at = g_on_card ? nullptr : find(all, ui, g_at.id);
    const bool waits = !g_on_card && !at && ++g_missing < native_rate::pictures(kMissingFrames);
    if (!waits) g_missing = 0;
    if (waits) {
        keep_way();
        pad.buttons &= ~input::kA;
        if (chooses) g_frame = {ui + kBattleCards, -1};
        return show({});
    }
    if (all.empty()) {
        g_on_card = true;
        return show({});
    }
    if (!at) {
        g_on_card = true;
        if (chooses ? dir == kDown : dir == kLeft || dir == kRight) at = step(all, card, dir);
        if (!at) return show({});
        g_on_card = false;
    } else if (dir != kNone) {
        const bool below = at->box.y() > card.y();
        if (chooses ? dir == (below ? kUp : kDown) : dir == kUp || dir == kDown) {
            g_on_card = true;
            if (chooses) keep_way();
            return show({});
        }
        const Target* to = step(all, at->box, dir);
        if (!to && below && dir == kLeft) to = step(all, at->box, kUp);
        if (to) at = to;
    }
    g_at = *at;
    keep_way();
    pad.buttons &= ~input::kA;
    if (pick) {
        touch(at->box, at->box, true);
        g_kept_a = true;
    }
    if (chooses) g_frame = {ui + kBattleCards, -1};
    show({true, at->box});
}

void lists(Cpu* c, input::PadState& pad, uint32_t pressed) {
    if (const uint32_t shop = card_shop()) return sell(c, shop, pad, pressed);
    std::vector<Target> all = targets();
    const bool open = std::any_of(all.begin(), all.end(), [](const Target& t) { return t.group == kGallery; });
    const uint32_t object = open ? gallery() : 0, shop = open ? 0 : calls(kShopPages).layout, page = open ? object : shop;
    if (g_page != page) {
        g_page = page;
        g_at = {};
        g_repeat = {};
        g_by_finger = false;
    }
    g_shared_a = shop && !(game_state::now() & game_state::kOffTv);
    if (!page) return show({});
    const Dir held = direction(pad.buttons, pad.lx, pad.ly, g_repeat.last), dir = g_repeat.step(held);
    const bool pick = pressed & input::kA;

    if (object && ld32(object + 0x38) == kDonate) {
        const uint32_t panel = ld32(object + 0x70);
        Box card;
        if (!ok(panel) || !card_box(panel, card)) return show({});
        const Target* name = find(all, ld32(object + 0x58), kCardName);
        if (name && ((pressed & input::kX) || (pick && ld8(panel + 0x6C)))) touch(name->box, name->box);
        else if (pick) touch(card, {560, 180, 720, 380});
        move_card(c, panel, pad, dir);
        return show({});
    }
    const bool back = pressed & (input::kL | input::kZL);
    if (pressed & kShoulders)
        if (const Target* t = shop ? find(all, shop, back ? kShopBack : kShopNext) : find(all, ld32(object + 0x54), back ? kPageBack : kPageNext); t && t->enabled && seen(t->box, 0)) touch(t->box, t->box);
    keep(all, [](const Target& t) { return t.enabled && seen(t.box, 0); });
    const bool buys = g_shared_a && !(ld32(shop + 0xE0) >> kShopBuy & 1);
    auto chosen_thing = [&](const Target& t) { return t.layout != shop && ld8(t.layout + kShopChosen); };
    bool press = pick;
    if (g_shared_a && g_by_finger) {
        if (const auto t = std::find_if(all.begin(), all.end(), chosen_thing); t != all.end()) g_at = *t;
        if (dir == kNone && (!pick || buys)) return show({});
        g_by_finger = press = false;
        g_kept_a = pick;
    }
    const Target* at = chosen(all, 0);
    if (!at) return show({});
    if (const Target* to = dir != kNone ? step(all, at->box, dir) : nullptr) at = to;
    g_at = *at;
    if (press && !(buys && chosen_thing(*at))) {
        touch(at->box, at->box);
        g_kept_a = g_shared_a;
    }
    pad.buttons &= ~(kDirs | (g_shared_a && !g_kept_a ? 0 : input::kA));
    pad.lx = pad.ly = 0;
    show({!g_touch_used, at->box});
}
}

static bool menu_may_open(uint32_t state) {
    return (state & (game_state::kReady | game_state::kMenu | game_state::kBattle | game_state::kCutout | game_state::kWorldMap)) == game_state::kReady;
}

// L opens the level map and closes it; the other buttons are the page's while it is open. The game's own + closes it and then opens what it always opens
static bool level_map(input::PadState& pad, uint32_t pressed, uint32_t state) {
    constexpr int kPatience = 90, kTries = 15, kPress = 2;  // in 30ths of a second
    static uint32_t kept = 0;
    static uint64_t plus_until = 0;
    static bool tries = false;
    const uint64_t now = game_state::frames();
    if (map_hold::is_open()) {
        if (pressed & (input::kL | input::kPlus)) map_hold::close();
        if (pressed & input::kPlus) plus_until = now + native_rate::pictures(kPatience);
        map_hold::press(pressed & ~input::kL);
        kept = pad.buttons;
        pad = {};
        tries = false;
        return true;
    }
    if ((pressed & input::kL) && menu_may_open(state) && map_hold::open()) kept |= input::kL;
    kept &= pad.buttons;
    pad.buttons &= ~kept;
    if (plus_until <= now) return false;
    if (!menu_may_open(state)) {
        if (tries) plus_until = 0;
        return false;
    }
    if (!std::exchange(tries, true)) plus_until = now + native_rate::pictures(kTries);
    if (now / native_rate::pictures(kPress) & 1) pad.buttons |= input::kPlus;
    return false;
}

static void walk_world_map(input::PadState& pad) {
    if (std::hypot(pad.lx, pad.ly) > 0.1f) return;
    const auto way = [&](uint32_t plus, uint32_t minus) { return (pad.buttons & plus ? 1.0f : 0.0f) - (pad.buttons & minus ? 1.0f : 0.0f); };
    pad.lx = way(input::kRight, input::kLeft);
    pad.ly = pad.lx ? 0 : way(input::kUp, input::kDown);
}

void read(Cpu* c, input::PadState& pad) {
    const bool easy = pad.buttons & input::kEasy;
    pad.buttons &= ~input::kEasy;
    const uint32_t pressed = pad.buttons & ~g_buttons;
    const Frame frame = std::exchange(g_frame, {});
    g_buttons = pad.buttons;
    if (!(pad.buttons & input::kA)) g_kept_a = false;
    if (g_kept_a) pad.buttons &= ~input::kA;
    const uint32_t menu = ld32(kMenu), state = game_state::now();
    const bool in_menu = ok(menu) && ld32(menu) == 2, one = state & game_state::kOffTv, fights = state & game_state::kBattle;
    g_kept_dirs &= pad.buttons;
    if (easy && (pressed & input::kDown) && menu_may_open(state)) {
        ::game_menu::toggle();
        g_kept_dirs = input::kDown;
    }
    pad.buttons &= ~g_kept_dirs;
    if (level_map(pad, pressed, state)) return show({});
    if ((state & game_state::kWorldMap) && !in_menu) walk_world_map(pad);
    shoulders(c, pad, pressed, state);
    if (pad.touch || (one && std::hypot(pad.rx, pad.ry) > 0.3f)) g_touch_used = true;
    else if (pad.buttons || std::hypot(pad.lx, pad.ly) > 0.5f) g_touch_used = false;
    if ((state & game_state::kTitle) || (fights && !one) || (!fights && !in_menu && (state & game_state::kReady))) {
        g_page = 0;
        g_tabs_due = 0;
        g_shared_a = false;
        if (!(state & game_state::kChoosing) || pad.touch || !move_finger(pad)) g_finger = {};
        return show({});
    }
    if (pad.touch) {
        g_by_finger = true;
        g_finger = {};
        return show({});
    }
    if (in_menu && !fights && (pressed & kShoulders)) g_tabs_due = std::clamp(g_tabs_due + (pressed & (input::kL | input::kZL) ? -1 : 1), -3, 3);
    if (move_finger(pad)) {
        g_frame = frame;
        if (g_shared_a && (pressed & input::kA)) g_kept_a = true;
        pad.buttons &= ~(kDirs | kShoulders | input::kA);
        pad.lx = pad.ly = 0;
        return;
    }
    if (fights) {
        g_page = 0;
        g_tabs_due = 0;
        g_shared_a = false;
        return battle(pad, pressed, state);
    }
    if (in_menu) return game_menu(c, menu, pad, pressed, easy);
    g_tabs_due = 0;
    if (state & game_state::kCutout) return cutout(c, pad, pressed);
    lists(c, pad, pressed);
}

static void hold_pulse(uint32_t panel) {
    const uint32_t models = ld32(panel + kModels), model = ok(models) ? ld32(models) : 0, list = ok(model) ? ld32(model + 0x78) : 0, pulse = ok(list) ? ld32(list) : 0;
    if (ok(pulse)) st8(pulse + 0xC0, 1);
}

void move_frame(uint32_t panel) {
    if (panel != g_frame.panel) return;
    if (g_frame.still) return hold_pulse(panel);
    g_moved = {panel, ld32(panel + kAt), ld32(panel + kMode), ld8(panel + kFramed)};
    if (g_frame.card < 0) return st8(panel + kFramed, 0);
    st32(panel + kAt, g_frame.card);
    st32(panel + kMode, 0);
}

void put_frame_back(uint32_t panel) {
    const Moved moved = std::exchange(g_moved, {});
    if (panel != moved.panel) return;
    st32(panel + kAt, moved.at);
    st32(panel + kMode, moved.mode);
    st8(panel + kFramed, moved.framed);
}

bool buttons_used() { return !g_touch_used; }

void set_listener(void (*changed)(const Shown& shown)) { g_listener = changed; }
}
