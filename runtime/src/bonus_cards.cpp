#include "bonus_cards.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "level.h"
#include "release.h"
#include "runtime.h"

namespace bonus_cards {
namespace {
constexpr uint32_t kRequestName = 8, kRequestX = 0xC, kRequestY = 0x10, kRequestSpeed = 0x1C;
constexpr uint32_t kItemX = 0x288, kItemData = 0x9A4, kList = 0xC, kCount = 0x10, kMost = 512;
constexpr float kFromAbove = 10, kApart = 2.2f, kFarthest = 11;
// Five cards fill the room, places as in Lumen (MPL-2.0); more than five also stand in the gaps.
constexpr float kPlaces[] = {0, -4.5f, 4.5f, -9, 9}, kGaps[] = {-2.25f, 2.25f, -6.75f, 6.75f};

const release::Data kItems{0x100B5F18};

std::atomic<bool> g_on{false};

bool ok(uint32_t p) { return p >= mem::kMem2Start && p <= mem::kMem2End - 0x1000 && !(p & 3); }

bool is_card(uint32_t name) { return name && !strncmp((const char*)ppc_ptr(name), "PNL_", 4); }

bool card(uint32_t item) {
    const uint32_t data = ld32(item + kItemData);
    return ok(data) && is_card(ld32(data));
}

bool bonus_room() {
    const char* map = level::map_name();
    return map && !strncmp(map, "Fld_DR_", 7);
}

bool taken(uint32_t self, float x) {
    const uint32_t items = ld32(kItems), list = ok(items) ? ld32(items + kList) : 0;
    if (!ok(list)) return false;
    for (uint32_t i = 0, n = std::min(ld32(items + kCount), kMost); i < n; i++) {
        const uint32_t node = ld32(list + 4 * i), item = ok(node) ? ld32(node) : 0;
        if (ok(item) && item != self && card(item) && std::abs((float)ldf32(item + kItemX) - x) < kApart) return true;
    }
    return false;
}

template <size_t N>
bool nearest_free(uint32_t self, const float (&places)[N], float& x) {
    const float* best = nullptr;
    for (const float& p : places)
        if ((!best || std::abs(p - x) < std::abs(*best - x)) && !taken(self, p)) best = &p;
    if (best) x = *best;
    return best;
}
}

std::string patch() {
    char text[256];
    snprintf(text, sizeof text, R"ASM([BonusCards]
moduleMatches = 0x7467d6cf, 0xca6b9a52
0x%08X = bla import.paintsplash.ItemAppears
)ASM", release::code(0x022C3D6C));
    return text;
}

void enable(bool on) { g_on = on; }

HLE(paintsplash, ItemAppears) {
    const uint32_t request = c->r[31], item = c->r[30];
    float x = (float)ldf32(request + kRequestX);
    if (g_on.load(std::memory_order_relaxed) && std::abs(x) < kFarthest && ldf32(request + kRequestY) > kFromAbove && ldf32(request + kRequestSpeed) == 0 && is_card(ld32(request + kRequestName)) && bonus_room())
        if (!nearest_free(item, kPlaces, x)) nearest_free(item, kGaps, x);
    c->f[1].ps0 = c->f[1].ps1 = x;
}
}
