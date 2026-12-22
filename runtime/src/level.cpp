#include "level.h"

#include <atomic>
#include <cstring>

#include "release.h"
#include "runtime.h"

namespace level {
namespace {
constexpr size_t kMapName = 48;
std::atomic<uint32_t> g_course{0};

bool ok(uint32_t p) { return p >= 0x10000000u && p < 0xF0000000u; }

const char* map_name() {
    static const release::Data kProgress{0x100B5F54};
    uint32_t progress = ld32(kProgress);
    return ok(progress) ? (const char*)ppc_ptr(progress + 0x10) : nullptr;
}
}

uint32_t course_of(const char* map) {
    if (!map || strncmp(map, "Fld_", 4) || !map[4] || !map[5] || map[6] != '_' || !memchr(map, 0, kMapName)) return 0;
    return (uint32_t)(uint8_t)map[4] << 8 | (uint8_t)map[5];
}

void on_swap() { g_course.store(course_of(map_name()), std::memory_order_relaxed); }

uint32_t course() { return g_course.load(std::memory_order_relaxed); }
}
