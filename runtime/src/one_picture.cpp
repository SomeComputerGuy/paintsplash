#include "one_picture.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>

#include "game_state.h"
#include "release.h"
#include "runtime.h"
#include "savestate.h"

namespace one_picture {
namespace {
constexpr size_t kFileSize = 12, kByte = 4, kButtonsByte = 5, kControls = 8;
constexpr uint32_t kTvOnGamePad = 0x60;
constexpr uint8_t kGiven = 1, kChosen = 2;
const char* const kFile = "/vol/save/user/cf.bin";

constexpr std::chrono::seconds kSettle{2};

std::atomic<bool> g_want{false};
std::atomic<std::chrono::steady_clock::time_point> g_changed{};

const release::Data kSystem{0x100B5F60}, kScenes{0x100B5EC8};

bool ok(uint32_t p, uint32_t size = 0x400) { return p >= mem::kMem2Start && p <= mem::kMem2End - size && !(p & 3); }

bool is_settings(const std::string& path, size_t size) {
    return size == kFileSize && path == kFile;
}

uint8_t players_choice() {
    uint8_t b[kFileSize] = {};
    if (FILE* f = fopen((config::save_dir + "/user/cf.bin").c_str(), "rb")) {
        if (fread(b, 1, sizeof b, f) != sizeof b) b[kByte] = 0;
        fclose(f);
    }
    return b[kByte] ? 1 : 0;
}

uint32_t drawing(uint32_t scenes, const char* name) {
    for (uint32_t p = ld32(scenes + 0xB8), n = 0; (p = n ? ld32(p + 4) : ok(p) ? ld32(p) : 0), ok(p) && n < 8; n++)
        if (!strcmp((const char*)ppc_ptr(p + 0x10), name)) return p;
    return 0;
}

void give_buttons(uint32_t settings, uint32_t live, bool on) {
    const uint8_t mark = ld8(live + kButtonsByte);
    const uint32_t type = ld32(live + kControls);
    auto set = [&](uint32_t now, uint32_t saved, uint8_t how) {
        const uint32_t copy = settings + 4;
        st32(live + kControls, now);
        st8(live + kButtonsByte, how);
        st32(copy + kControls, saved);
        st8(copy + kButtonsByte, how);
    };
    const uint32_t saved = ld32(settings + 4 + kControls);
    if (!on) {
        if (mark) mark == kGiven ? set(0, 0, 0) : set(type, saved, 0);
    } else if (!mark && !type) {
        set(1, saved ? saved : 1, kGiven);
    } else if (mark == kGiven && type != 1) {
        set(type, 0, kChosen);
    }
}

bool can_switch(uint32_t s, bool on) {
    using namespace game_state;
    return (s & kTitle) || (on && (s & kChoosing)) || ((s & kReady) && !(s & (kMenu | kBattle | kCutout)));
}
}

void want(bool on) {
    if (g_want.exchange(on) == on) return;
    g_changed = std::chrono::steady_clock::now();
}

void on_swap() {
    static unsigned loads = 0;
    static bool started = false, loaded = false;
    static int seen = -1;
    if (unsigned n = ss::load_count(); n != loads) {
        loads = n;
        started = loaded = true;
    }
    const bool on = g_want.load(std::memory_order_relaxed);
    const uint32_t system = ld32(kSystem), settings = ok(system) ? ld32(system + 0x10) : 0, live = ok(settings) ? ld32(settings) : 0, scenes = ld32(kScenes);
    if (!ok(live) || !ok(scenes)) return;
    const uint8_t now = ld8(live + kByte);
    give_buttons(settings, live, now == kOurs || (now && on));
    if (now != seen) {
        seen = now;
        g_changed = std::chrono::steady_clock::now();
    }
    const uint32_t state = game_state::now();
    started = started || (state & (game_state::kTitle | game_state::kPlaying));
    if (on && !now && !started) {
        st8(live + kByte, kOurs);
        st8(settings + 4 + kByte, kOurs);
        seen = kOurs;
        return;
    }
    const bool half = on && now == kOurs && (state & game_state::kTitle) && ld32(scenes + 0x108) == drawing(scenes, "simple");
    if (!half && (on ? now : now != kOurs)) {
        loaded = false;
        return;
    }
    if ((state & game_state::kBattle) && !can_switch(state, on)) loaded = false;
    if (!loaded && (!can_switch(state, on) || std::chrono::steady_clock::now() - g_changed.load() < kSettle)) return;
    const uint8_t next = on ? kOurs : players_choice();
    const uint32_t to = drawing(scenes, next ? "drc" : "simple");
    if (!to) return;
    st8(live + kByte, next);
    st8(settings + 4 + kByte, next);
    if (!next && (state & game_state::kTitle)) st8(to + kTvOnGamePad, 1);
    st32(scenes + 0x108, to);
    seen = next;
    loaded = false;
    LOG("[one picture] %s", on ? "on" : next ? "off, the game's own setting stays on" : "off");
}

void after_read(const std::string& path, uint8_t* data, size_t size) {
    if (!is_settings(path, size)) return;
    if (g_want && !data[kByte]) data[kByte] = kOurs;
}

std::vector<uint8_t> for_file(const std::string& path, const uint8_t* data, size_t size) {
    if (!is_settings(path, size) || (data[kByte] != kOurs && !data[kButtonsByte])) return {};
    std::vector<uint8_t> b(data, data + size);
    if (b[kByte] == kOurs) b[kByte] = players_choice();
    if (b[kButtonsByte] == kGiven) std::fill_n(b.begin() + kControls, 4, 0);
    b[kButtonsByte] = 0;
    return b;
}
}
