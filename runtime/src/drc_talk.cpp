#include "drc_talk.h"

#include <cstring>

#include "drc_shapes.h"
#include "game_state.h"
#include "release.h"
#include "runtime.h"

namespace drc_talk {
namespace {
using card_layout::Point;
using card_layout::Scale;

constexpr uint32_t kMostNodes = 1024;
constexpr char kSpeechScene[] = "btl_scene_drc_slot_2d";
const release::Code kMove{0x023778F4};

Scale g_part;
Point g_speaker;
struct {
    Scale part;
    Point speaker;
} g_camera;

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
    g_camera = {g_part, g_speaker};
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

bool in_speech(uint32_t model) {
    const uint32_t scene = ld32(model + 8);
    return ok(scene) && !strcmp(text(scene + 0x14), kSpeechScene);
}
}

void undo_camera(uint32_t model, Scale& size, Point& at) {
    if (!in_speech(model)) return;
    const auto& [part, speaker] = g_camera;
    size = {size.x / part.x, size.y / part.y};
    at = {(at.x - speaker.x * (1 - part.x)) / part.x, (at.y - speaker.y * (1 - part.y)) / part.y};
}

// The game tests a touch without the camera, by a shape of the button that is never drawn.
void fit_touch(uint32_t model) {
    if (strcmp(drc_shapes::name(model), "BtnTvMonitor")) return;
    const uint32_t place = ld32(model + 0x70), turn = ld32(model + 0x74);
    if (!ok(place) || !ok(turn)) return;
    constexpr Point kShape{2, -6};
    const Scale size{(float)ldf32(turn + 0x20), (float)ldf32(turn + 0x34)};
    if (!(size.x > 0 && size.y > 0)) return;
    const auto& [part, speaker] = g_camera;
    const Point move{(speaker.x - (float)ldf32(place + 0x20)) / size.x - kShape.x, (speaker.y - (float)ldf32(place + 0x24)) / size.y - kShape.y};
    const drc_shapes::Pose touch[] = {{"a_", {move.x * (1 - part.x), move.y * (1 - part.y)}, part}};
    drc_shapes::pose(model, touch, in_speech(model) ? 1 : 0);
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

// With one picture the page of the cards covers what an enemy says while the player chooses. The bubble goes on that page then, above the
// picture of the enemies and with its tail to it. It is moved as long as it is in another scene than that of its window.
constexpr uint32_t kBubbleScene = 0xC, kBubbleTail = 0x1A24, kTailSide = 0x4C, kTailDown = 1;
constexpr float kBubbleRight = 592, kBubbleY = 316, kBubbleNear = 150;  // nearer than the page and its buttons, behind the hand of cards
constexpr Point kBubbleOf{491, 250};
struct {
    uint32_t tail = 0, side = 0;
} g_turned;
float g_bubble_width = 392;

bool moved(uint32_t window) {
    const uint32_t model = ld32(window + 8);
    return ok(model) && ld32(model + 8) != ld32(window + kBubbleScene);
}

uint32_t card_scene() {
    static const release::Data kScenes{0x100B5EC8};
    uint32_t found = 0;
    each(ld32(ld32(kScenes) + 0x40), 4, [&](uint32_t scene) {
        if (!strcmp(text(scene + 0x14), "btl_scene_drc_2d")) found = scene;
    });
    return found;
}

void place_bubble(Cpu* c) {
    const uint32_t window = c->r[3], model = c->r[12], home = ld32(window + kBubbleScene), tail = ld32(window + kBubbleTail), matrix = c->r[1] + 8;
    if (!ok(home) || strncmp(drc_shapes::name(model), "WdwBln", 6) || strcmp(text(home + 0x14), "btl_scene_tv_2d")) return;
    const uint32_t state = game_state::now();
    const uint32_t cards = (state & game_state::kOffTv) && (state & game_state::kChoosing) ? card_scene() : 0, to = cards ? cards : home;
    if (ld32(model + 8) != to) {
        guest_call(c, kMove, {model, to});
        if (ok(tail) && cards) g_turned = {tail, ld32(tail + kTailSide)};
        if (ok(tail) && !cards && g_turned.tail == tail) st32(tail + kTailSide, g_turned.side);
    }
    if (!cards) return;
    if (ok(tail)) st32(tail + kTailSide, kTailDown);
    stf32(matrix, ldf32(matrix) * g_part.x);
    stf32(matrix + 0x14, ldf32(matrix + 0x14) * g_part.y);
    stf32(matrix + 0xC, card_layout::across(g_part.x, kBubbleRight, false) - g_bubble_width / 2 * g_part.x);
    stf32(matrix + 0x1C, kBubbleY * g_part.y);
    stf32(matrix + 0x2C, kBubbleNear);
}

// The button under the picture of the enemies goes to the scene of the speech and back after its shape for this picture is set.
HLE(drc_talk, PartScene) {
    const uint32_t model = c->r[3], place = ld32(model + 0x70), turn = ld32(model + 0x74);
    const bool before = in_speech(model);
    guest_call(c, kMove, {model, c->r[4]});
    if (in_speech(model) == before || !ok(place) || !ok(turn)) return;
    Scale size;
    Point at{(float)ldf32(place + 0x20), (float)ldf32(place + 0x24)};
    if (before) {
        const auto& [part, speaker] = g_camera;
        size = part;
        at = {at.x * part.x + speaker.x * (1 - part.x), at.y * part.y + speaker.y * (1 - part.y)};
    } else undo_camera(model, size, at);
    set(place + 0x20, at.x);
    set(place + 0x24, at.y);
    for (uint32_t i = 0; i < 3; i++) {
        set(turn + 0x20 + 4 * i, ldf32(turn + 0x20 + 4 * i) * size.x);
        set(turn + 0x30 + 4 * i, ldf32(turn + 0x30 + 4 * i) * size.y);
    }
    for (uint32_t node : {place, turn}) st8(ld32(node + 0x10), 1);
}

// the game leaves a tail alone whose bubble is in another scene than the one who speaks
HLE(drc_talk, TailScene) { c->r[4] = moved(ld32(c->r[31])) ? c->r[0] : ld32(c->r[3] + 0x180); }

HLE(drc_talk, TailTarget) {
    const uint32_t window = c->r[5] = ld32(c->r[31]), frame = c->r[29];
    if (!moved(window)) return;
    g_bubble_width = (ldf32(frame + 8) - ldf32(frame)) / g_part.x;
    stf32(c->r[1] + 8, card_layout::across(g_part.x, kBubbleOf.x, false));
    stf32(c->r[1] + 12, kBubbleOf.y * g_part.y);
}

HLE(drc_talk, Speaker) {
    const uint32_t model = c->r[31], scene = ld32(model + 8), place = ld32(model + 0x80);
    if (!ok(scene) || !ok(place) || strncmp(text(scene + 0x14), "btl_scene_drc", 13)) return;
    g_speaker = {(float)ldf32(place + 0x20), (float)ldf32(place + 0x24)};
    c->f[25].ps0 = (float)(c->f[25].ps0 * g_part.x);
    c->f[26].ps0 = (float)(c->f[26].ps0 * g_part.y);
}

}
