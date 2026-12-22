#include "drc_talk.h"

#include <cstring>

#include "drc_shapes.h"
#include "release.h"
#include "runtime.h"

namespace drc_talk {
namespace {
using card_layout::Point;
using card_layout::Scale;

constexpr uint32_t kMostNodes = 1024;

Scale g_part;
Point g_speaker;

bool ok(uint32_t p) { return p >= 0x10000000u && p < 0xF0000000u; }
const char* text(uint32_t p) { return ok(p) ? (const char*)ppc_ptr(p) : ""; }

template <class F>
void each(uint32_t list, uint32_t next, F f) {
    uint32_t node = ok(list) ? ld32(list) : 0;
    for (uint32_t k = 0; ok(node) && k < kMostNodes; k++, node = ld32(node + next)) f(node);
}

void set(uint32_t at, float v) {
    if ((float)ldf32(at) != v) stf32(at, v);
}

void fit_speech(uint32_t camera) {
    const float left = ldf32(camera + 0xE0), low = ldf32(camera + 0xE4), right = ldf32(camera + 0xEC), top = ldf32(camera + 0xF0);
    if (!(right > left) || !(top > low)) return;
    const Scale unit{2 / (right - left), 2 / (top - low)};
    for (uint32_t matrix : {camera + 0x60, camera + 0xA0}) {
        set(matrix, unit.x * g_part.x);
        set(matrix + 0xC, unit.x * g_speaker.x * (1 - g_part.x));
        set(matrix + 0x14, unit.y * g_part.y);
        set(matrix + 0x1C, unit.y * g_speaker.y * (1 - g_part.y));
    }
}

void fit_tutorial(uint32_t model) {
    const uint32_t file = ld32(model + 0x30);
    if (!ok(file) || memcmp(ppc_ptr(file), "FMDL", 4) || strncmp(text(file + 4 + ld32(file + 4)), "Tutorial", 8)) return;
    drc_shapes::fit(model, g_part, {});
}
}

void on_swap(Scale part) {
    static const release::Data kScenes{0x100B5EC8};
    g_part = part;
    const uint32_t scenes = ld32(kScenes);
    if (!ok(scenes)) return;
    each(ld32(scenes + 0x54), 0x170, [](uint32_t camera) {
        if (!strcmp(text(ld32(camera + 0x17C)), "btl_camera_drc_slot_2d")) fit_speech(camera);
    });
    each(ld32(scenes + 0x40), 4, [](uint32_t scene) {
        if (!strcmp(text(scene + 0x14), "btl_scene_drc_2d")) each(ld32(scene + 0x34), 4, fit_tutorial);
    });
}

HLE(drc_talk, Speaker) {
    const uint32_t model = c->r[31], scene = ld32(model + 8), place = ld32(model + 0x80);
    if (!ok(scene) || !ok(place) || strncmp(text(scene + 0x14), "btl_scene_drc", 13)) return;
    g_speaker = {(float)ldf32(place + 0x20), (float)ldf32(place + 0x24)};
    c->f[25].ps0 = (float)(c->f[25].ps0 * g_part.x);
    c->f[26].ps0 = (float)(c->f[26].ps0 * g_part.y);
}

}
