#include "level.h"

#include <atomic>
#include <cstring>
#include <initializer_list>
#include <mutex>

#include "release.h"
#include "runtime.h"

namespace level {
namespace {
constexpr uint32_t kPosition = 0x288, kPersonName = 0x56C;
std::atomic<uint32_t> g_course{0};
std::atomic<bool> g_wanted{false};
std::mutex g_mutex;
uint8_t g_state[kStateSize];

bool ok(uint32_t p) { return p >= 0x10000000u && p < 0xF0000000u; }

const char* map_name() {
    static const release::Data kProgress{0x100B5F54};
    uint32_t progress = ld32(kProgress);
    return ok(progress) ? (const char*)ppc_ptr(progress + 0x10) : nullptr;
}

uint32_t follow(uint32_t base, std::initializer_list<uint32_t> steps) {
    uint32_t p = ld32(base);
    for (uint32_t s : steps) {
        if (!ok(p)) return 0;
        p = ld32(p + s);
    }
    return ok(p) ? p : 0;
}

void put32(uint8_t* out, uint32_t v) {
    for (int i = 0; i < 4; i++) out[i] = (uint8_t)(v >> (24 - 8 * i));
}

bool elsewhere() {
    static const release::Data kScenes{0x100B5ED0};
    uint32_t name = follow(kScenes, {0x44, 0});
    return name && strcmp((const char*)ppc_ptr(name), "D_GamePlay");
}

bool shown(uint32_t person) {
    for (uint32_t at : {0x944u, 0x948u})
        if (uint32_t part = ld32(person + at); ok(part) && ld8(part + 0x1C8)) return follow(part + 0xF0, {}) && ld8(ld32(part + 0xF0) + 0xE4);
    uint32_t body = ld32(person + 0x940), model = ok(body) && ld8(body) ? ld32(body + 0xF4) : ld32(person + 0x76C);
    return ok(model) && ld8(model + 0xE4);
}

void read_state(const char* map) {
    static const release::Data kPlayers{0x100B5EF0}, kPeopleList{0x100B5F00}, kFlags{0x100B5F58};
    memset(g_state, 0, sizeof(g_state));
    if (elsewhere()) {
        g_state[kElsewhereAt] = 1;
        return;
    }
    if (!map) return;
    memcpy(g_state, map, kMapName - 1);
    if (uint32_t player = follow(kPlayers, {0xC, 0, 4})) {
        g_state[kPlacedAt] = 1;
        memcpy(g_state + kPositionAt, ppc_ptr(player + kPosition), 12);
    }
    if (uint32_t flags = follow(kFlags, {})) {
        memcpy(g_state + kFlagsAt, ppc_ptr(flags + 0x500), kFlagBytes);
        memcpy(g_state + kScoresAt, ppc_ptr(flags), kScoreBytes);
    }
    uint32_t manager = follow(kPeopleList, {}), list = manager ? ld32(manager + 0xC) : 0, count = 0;
    for (uint32_t i = 0; ok(list) && i < ld32(manager + 0x10) && i < kPeople; i++) {
        uint32_t entry = ld32(list + 4 * i), person = ok(entry) ? ld32(entry) : 0, name = ok(person) ? ld32(person + kPersonName) : 0;
        if (!ok(name) || ldf32(person + kPosition + 4) < -500 || !shown(person)) continue;
        uint8_t* out = g_state + kPeopleAt + kPerson * count++;
        const char* from = (const char*)ppc_ptr(name);
        memcpy(out, from, strnlen(from, kPerson - 13));
        memcpy(out + kPerson - 12, ppc_ptr(person + kPosition), 12);
    }
    put32(g_state + kCountAt, count);
}
}

uint32_t course_of(const char* map) {
    if (!map || strncmp(map, "Fld_", 4) || !map[4] || !map[5] || map[6] != '_' || !memchr(map, 0, kMapName)) return 0;
    return (uint32_t)(uint8_t)map[4] << 8 | (uint8_t)map[5];
}

void on_swap() {
    const char* map = map_name();
    g_course.store(course_of(map), std::memory_order_relaxed);
    if (!g_wanted.exchange(false, std::memory_order_relaxed) && !elsewhere()) return;
    std::lock_guard<std::mutex> hold(g_mutex);
    read_state(map);
}

uint32_t course() { return g_course.load(std::memory_order_relaxed); }

bool state(uint8_t (&out)[kStateSize]) {
    g_wanted.store(true, std::memory_order_relaxed);
    std::lock_guard<std::mutex> hold(g_mutex);
    memcpy(out, g_state, kStateSize);
    return out[0] || out[kElsewhereAt];
}
}
