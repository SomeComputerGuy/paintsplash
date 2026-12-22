#include "level.h"

#include <atomic>
#include <cstring>
#include <initializer_list>
#include <mutex>

#include "release.h"
#include "runtime.h"

namespace level {
namespace {
constexpr uint32_t kPosition = 0x288, kPersonName = 0x56C, kBody = 0x76C, kItemData = 0x9A4;
constexpr uint32_t kListed = 512;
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
    auto drawn = [](uint32_t model) { return ok(model) && ld8(model + 0xE4); };
    for (uint32_t at : {0x944u, 0x948u})
        if (uint32_t part = ld32(person + at); ok(part) && ld8(part + 0x1C8)) return drawn(ld32(part + 0xF0));
    uint32_t body = ld32(person + 0x940);
    return drawn(ok(body) && ld8(body) ? ld32(body + 0xF4) : ld32(person + kBody));
}

void read_state(const char* map) {
    static const release::Data kPlayers{0x100B5EF0}, kPeopleList{0x100B5F00}, kItems{0x100B5F18}, kFlags{0x100B5F58};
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
    uint32_t count = 0;
    auto put = [&](uint32_t who, const char* name) {
        uint8_t* out = g_state + kPeopleAt + kPerson * count++;
        memcpy(out, name, strnlen(name, kPerson - 13));
        memcpy(out + kPerson - 12, ppc_ptr(who + kPosition), 12);
    };
    for (uint32_t from : {(uint32_t)kItems, (uint32_t)kPeopleList}) {
        uint32_t manager = follow(from, {}), list = manager ? ld32(manager + 0xC) : 0;
        for (uint32_t i = 0; ok(list) && i < ld32(manager + 0x10) && i < kListed && count < kPeople; i++) {
            uint32_t who = follow(list + 4 * i, {0});
            if (!who || ldf32(who + kPosition + 4) < -500) continue;
            if (from == kItems) {
                uint32_t id = follow(who + kItemData, {0}), body = ld32(who + kBody);
                const char* name = id ? (const char*)ppc_ptr(id) : "";
                if (!strncmp(name, "IC_HEART", 8) && strcmp(name, "IC_HEART_CONTAINER") && ok(body) && ld8(body + 0xE4)) put(who, name);
            } else if (uint32_t name = ld32(who + kPersonName); ok(name) && shown(who)) {
                put(who, (const char*)ppc_ptr(name));
            }
        }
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
