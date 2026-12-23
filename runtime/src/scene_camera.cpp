#include "scene_camera.h"

#include <cmath>
#include <cstring>
#include <iterator>

#include "release.h"
#include "runtime.h"

namespace scene_camera {
namespace {
bool ok(uint32_t p) { return p >= mem::kMem2Start && p <= mem::kMem2End - 0x400 && !(p & 3); }

bool draws(uint32_t cam, uint32_t target) {
    const uint32_t state = ld32(cam + 0x178), projection = ld32(cam + 0x160);
    return ld32(cam + 0x180) == target && ok(state) && ld8(state + 0x1D) && ok(projection) && ld8(projection + 0x28);
}

uint32_t find() {
    static const release::Data kScenes{0x100B5EC8};
    const uint32_t scenes = ld32(kScenes), pipeline = ok(scenes) ? ld32(scenes + 0x108) : 0, list = ok(scenes) ? ld32(scenes + 0x54) : 0;
    const uint32_t tv = ok(pipeline) ? ld32(pipeline + 0x34) : 0;
    if (!ok(tv) || !ok(list)) return 0;
    uint32_t found = 0;
    for (uint32_t cam = ld32(list), n = 0; ok(cam) && n < 256; cam = ld32(cam + 0x170), n++) {
        if (!draws(cam, tv)) continue;
        if (found) return 0;
        found = cam;
    }
    return found;
}

uint32_t mario() {
    static const release::Data kPlayers{0x100B5EF0};
    uint32_t who = ld32(kPlayers);
    for (uint32_t step : {0xCu, 0u, 4u}) who = ok(who) ? ld32(who + step) : 0;
    return ok(who) ? who : 0;
}

void read_drops(View& v) {
    static const release::Data kItems{0x100B5F18};
    v.drops = 0;
    const uint32_t items = ld32(kItems);
    if (!ok(items)) return;
    for (uint32_t node = ld32(items + 0x38), n = 0; ok(node) && n < 512 && v.drops < std::size(v.drop); node = ld32(node + 8), n++) {
        const uint32_t item = ld32(node), kind = ok(item) ? ld32(item + 0x6FC) : 0, name = ok(kind) ? ld32(kind) : 0;
        if (!ok(name & ~3u) || std::memcmp(ppc_ptr(name), "IC_INKGLOB", 10)) continue;
        Drop& d = v.drop[v.drops];
        d.id = item;
        d.size = ldf32(kind + 8);
        for (uint32_t k = 0; k < 3; k++) d.at[k] = ldf32(item + 0x288 + 4 * k);
        if (std::hypot(d.at[0] - v.eye[0], d.at[1] - v.eye[1], d.at[2] - v.eye[2]) < 150 && d.size > 0 && d.size < 4) v.drops++;
    }
}
}

bool read(View& v) {
    const uint32_t cam = find(), view = cam ? ld32(cam + 0x164) : 0, projection = cam ? ld32(cam + 0x160) : 0;
    const uint32_t world = ok(view) ? ld32(view + 0x80) : 0, matrix = projection ? ld32(projection + 0x34) : 0;
    if (!ok(world) || !ok(matrix)) return false;
    for (uint32_t row = 0; row < 3; row++) {
        for (uint32_t k = 0; k < 3; k++) v.axes[row * 3 + k] = ldf32(world + 16 * row + 4 * k);
        v.eye[row] = ldf32(world + 16 * row + 12);
    }
    v.distance = std::hypot(ldf32(view + 0xC) - ldf32(view), ldf32(view + 0x10) - ldf32(view + 4), ldf32(view + 0x14) - ldf32(view + 8));
    const uint32_t who = mario();
    v.marioHere = who != 0;
    for (uint32_t k = 0; k < 3; k++) v.mario[k] = who ? ldf32(who + 0x288 + 4 * k) : 0;
    read_drops(v);
    v.marioTurn = who ? ldf32(who + 0x2EC) * 3.14159265f / 180 : 0;
    const float x = ldf32(matrix), y = ldf32(matrix + 0x14);
    v.znear = ldf32(projection);
    v.zfar = ldf32(projection + 4);
    if (ldf32(matrix + 8) != 0 || ldf32(matrix + 0x18) != 0 || !(x > 0) || !(y > 0) || !(v.znear > 0) || !(v.zfar > v.znear)) return false;
    v.tanX = 1 / x;
    v.tanY = 1 / y;
    return std::isfinite(v.tanX) && std::isfinite(v.tanY);
}
}
