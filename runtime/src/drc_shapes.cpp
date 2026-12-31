#include "drc_shapes.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "mem_writes.h"
#include "runtime.h"
#include "tutorial_layout.h"

namespace drc_shapes {
namespace {
using card_layout::Point;
using card_layout::Scale;

constexpr uint32_t kVertex = 16, kNormal = 4;
constexpr uint32_t kVertices = 0x40;
constexpr uint32_t kHalfs = 0x80F, kFloats = 0x811;

uint32_t g_memory = 0;

bool ok(uint32_t p) { return p >= 0x10000000u && p < 0xF0000000u; }

uint32_t follow(uint32_t at) { return ld32(at) ? at + ld32(at) : 0; }

uint16_t to_half(float v) {
    if (std::fabs(v) < 1.0f / 1024) return 0;
    int e;
    const float m = std::frexp(std::fabs(v), &e);
    return (uint16_t)((v < 0 ? 0x8000 : 0) + ((e + 14) << 10) + (int)std::lround((2 * m - 1) * 1024));
}

float from_half(uint16_t h) {
    if (!(h & 0x7FFF)) return 0;
    const float v = std::ldexp(1 + (h & 1023) / 1024.0f, ((h >> 10) & 31) - 15);
    return h & 0x8000 ? -v : v;
}

struct Shape {
    uint32_t at;

    uint32_t vertices() const { return follow(at + 0x20); }
    uint32_t buffer(int i) const { return follow(vertices() + 0x18) + 0x18 * i; }
    uint32_t mesh() const { return follow(at + 0x24); }
    uint32_t bone(uint32_t model) const { return follow(follow(model + 0xC) + 0x14) + 0x40 * ld16(at + 0x10); }
    // of a shape in one piece: its box and that of its piece, each a middle and its half size; a touch is compared with them
    void set_box(float left, float right) const {
        const uint32_t box = follow(at + 0x30);
        for (uint32_t i = 0; ok(box) && i < 2; i++) stf32(box + 24 * i, (left + right) / 2), stf32(box + 24 * i + 12, (right - left) / 2);
    }
};

struct Vertices {
    uint32_t data, stride, count, format, buffer;

    explicit Vertices(Shape s)
        : data(ld32(s.buffer(0))), stride(ld16(s.buffer(0) + 0xC)), count(ld32(s.vertices() + 8)), format(ld32(follow(s.vertices() + 0x10) + 8)), buffer(s.buffer(0)) {}

    bool usable() const {
        return ok(data) && stride >= 12 && ld32(buffer + 4) >= stride * count && (format == kHalfs || format == kFloats);
    }
    uint32_t at(uint32_t i) const { return data + i * stride; }
    Point get(uint32_t i) const {
        const uint32_t p = at(i);
        if (format == kHalfs) return {from_half(ld16(p)), from_half(ld16(p + 2))};
        return {(float)ldf32(p), (float)ldf32(p + 4)};
    }
    Point picture(uint32_t i) const {
        const uint32_t p = at(i) + (format == kHalfs ? 8 : 12);
        return {ld8(p) / 255.0f, ld8(p + 1) / 255.0f};
    }
    void set(uint32_t i, Point v) const {
        const Point old = get(i);
        if (std::fabs(old.x - v.x) < 0.3f && std::fabs(old.y - v.y) < 0.3f) return;
        const uint32_t p = at(i);
        if (format == kHalfs) st16(p, to_half(v.x)), st16(p + 2, to_half(v.y));
        else stf32(p, v.x), stf32(p + 4, v.y);
        memw::mark(p, 8);
    }
};

struct Block {
    uint32_t at, vertices;

    constexpr uint32_t positions() const { return at + kVertices; }
    constexpr uint32_t normals() const { return positions() + vertices * kVertex; }
    constexpr uint32_t indices() const { return normals() + vertices * kNormal; }
    constexpr uint32_t size() const { return kVertices + vertices * (kVertex + kNormal) + vertices / 4 * 6 * 2; }
};
constexpr Block kFrame{0, card_layout::kMostPieces * 4}, kHole{0, tutorial_layout::kMostPieces * 4},
    kPage{0, card_layout::kMostPagePieces * 4};
constexpr uint32_t kFrameMemory = (kFrame.size() + 0x3F) & ~0x3Fu, kHoleMemory = (kHole.size() + 0x3F) & ~0x3Fu, kMostHoles = 12;
constexpr uint32_t kPages = kFrameMemory + kMostHoles * kHoleMemory, kPageMemory = (kPage.size() + 0x3F) & ~0x3Fu, kMostPages = 4;
constexpr uint32_t kLists = kPages + kMostPages * kPageMemory, kMostLists = 29;
constexpr uint32_t kUnmoved = 0x08000000, kUnscaled = 0x03000000, kPosed = 1, kLocalX = 28, kLocalY = 44, kMostBones = 48;
constexpr float kShadowHalf = 320, kShadeWidth = 1.3f;

template <class Make>
void redraw(Shape shape, Block block, uint32_t picture, Scale part, Make make, bool lying = false) {
    const uint32_t positions = shape.buffer(0), normals = shape.buffer(1), mesh = shape.mesh();
    const uint32_t range = follow(mesh + 0x10), indices = follow(mesh + 0x14);
    const bool ours = ld32(positions) == block.positions();
    if (!g_memory || (!ours && part.x == 1 && part.y == 1)) return;
    if (!ours && (ld16(positions + 0xC) != kVertex || ld16(normals + 0xC) != kNormal || ld32(mesh + 4) != 4 || !ok(ld32(normals)))) return;
    if (ours && ldf32(block.at) == part.x && ldf32(block.at + 4) == part.y && ld32(block.at + 8) == picture) return;
    const std::vector<card_layout::Piece> pieces = make(part);
    if (pieces.empty() || pieces.size() * 4 > block.vertices) return;
    const uint32_t normal = ld32(ld32(normals));
    uint32_t vertex = block.positions(), index = block.indices(), count = 0;
    for (const auto& piece : pieces) {
        for (int i : {0, 1, 2, 0, 2, 3}) st16(index, (uint16_t)(count + i)), index += 2;
        for (const auto& corner : piece) {
            st16(vertex, to_half(corner.at.x));
            st16(vertex + 2, lying ? 0 : to_half(corner.at.y));
            st16(vertex + 4, lying ? to_half(-corner.at.y) : 0);
            st16(vertex + 6, to_half(1));
            st8(vertex + 8, corner.u);
            st8(vertex + 9, corner.v);
            st32(block.normals() + kNormal * count, normal);
            vertex += kVertex, count++;
        }
    }
    stf32(block.at, part.x);
    stf32(block.at + 4, part.y);
    st32(block.at + 8, picture);
    memw::mark(block.at, block.size());
    const uint32_t used = index - block.indices();
    st32(positions, block.positions());
    st32(positions + 4, count * kVertex);
    st32(normals, block.normals());
    st32(normals + 4, count * kNormal);
    st32(indices, block.indices());
    st32(indices + 4, used);
    st32(mesh + 8, used / 2);
    st32(range + 4, used / 2);
}

void tutorial(Shape shape, const char* name, uint32_t index, char number, Scale part) {
    if (index >= kMostHoles) return;
    redraw(shape, {g_memory + kFrameMemory + index * kHoleMemory, kHole.vertices}, (uint32_t)number, part,
           [&](Scale s) { return tutorial_layout::pieces(number, name, s); });
}

void touch_border(Shape shape, Scale part) {
    const Vertices v(shape);
    if (!v.usable()) return;
    for (uint32_t i = 0; i < v.count; i++) v.set(i, card_layout::touch_border(part, v.get(i)));
}

void corner(Shape shape, const char* name, uint32_t model, Scale part) {
    const Vertices v(shape);
    if (!v.usable()) return;
    const uint32_t bone = shape.bone(model);
    const Scale size{(float)ldf32(bone + 0x14), (float)ldf32(bone + 0x18)};
    const Point place{(float)ldf32(bone + 0x30), (float)ldf32(bone + 0x34)};
    if (!(size.x > 0) || !(size.y > 0)) return;
    const bool shadow = name[2] == 'S';
    const float width = !shadow ? 204 : name[1] == 'U' ? 87 : 64, height = shadow ? 64 : 128;
    for (uint32_t i = 0; i < v.count; i++) {
        const Point uv = v.picture(i);
        const Point to = card_layout::keep_to_edges(part, {place.x + size.x * width * (2 * uv.x - 1), place.y + size.y * height * (1 - 2 * uv.y)});
        v.set(i, {(to.x - place.x) / size.x, (to.y - place.y) / size.y});
    }
}

void backdrop_shape(Shape shape, Scale backdrop) {
    const Vertices v(shape);
    if (!v.usable()) return;
    for (uint32_t i = 0; i < v.count; i++) {
        const Point p = v.get(i);
        v.set(i, {std::copysign(card_layout::kHalfWidth * backdrop.x, p.x), std::copysign(card_layout::kHalfHeight * backdrop.y, p.y)});
    }
}

void edge_shadow(Shape shape, float extra) {
    const Vertices v(shape);
    if (!v.usable()) return;
    for (uint32_t i = 0; i < v.count; i++) {
        const Point p = v.get(i);
        v.set(i, {p.x, std::copysign(kShadowHalf + extra / 2, p.y)});
    }
}

template <class Each>
void each_shape(uint32_t file, Each each) {
    const uint32_t shapes = follow(file + 0x14);
    for (uint32_t i = 1; i <= ld32(shapes + 4); i++) {
        const uint32_t entry = shapes + 8 + 16 * i;
        each(i, (const char*)ppc_ptr(follow(entry + 8)), Shape{follow(entry + 12)});
    }
}

void move_bones(uint32_t model, uint32_t file, card_layout::Gaps gaps, float extra) {
    const uint32_t holder = ld32(model + 0x7C), skeleton = ok(holder) ? ld32(holder + 24) : 0;
    const uint32_t bones = follow(follow(file + 0xC) + 0x14), count = ok(skeleton) ? std::min<uint32_t>(ld16(skeleton + 44), kMostBones) : 0;
    const uint32_t local = count ? ld32(skeleton + 12) : 0;
    float height[kMostBones], moved[kMostBones];
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t bone = bones + 0x40 * i, at = local + 64 * i, parent = ld16(bone + 6);
        const char* name = (const char*)ppc_ptr(follow(bone));
        const float y = ldf32(bone + 0x34), above = parent < i ? height[parent] : 0, above_moved = parent < i ? moved[parent] : 0;
        height[i] = above + y;
        moved[i] = !strcmp(name, "List") || !strcmp(name, "SdwL") || !strcmp(name, "SdwR") ? extra / 2
                 : y != 0 ? card_layout::drop(gaps, extra, height[i]) : above_moved;
        const float to = y - (moved[i] - above_moved);
        if (std::fabs(ldf32(at + kLocalY) - to) < 0.01f) continue;
        stf32(at + kLocalY, to);
        st32(at, ld32(at) & ~kUnmoved);
        st16(skeleton + 4, ld16(skeleton + 4) | 4);
    }
}
}

uint32_t file_of(uint32_t model) {
    const uint32_t file = ok(model) ? ld32(model + 0x30) : 0;
    return ok(file) && !memcmp(ppc_ptr(file), "FMDL", 4) ? file : 0;
}

uint32_t reserve(uint32_t from) {
    g_memory = (from + 0x7FFF) & ~0x7FFFu;
    return g_memory + kLists + kMostLists * kPageMemory;
}

void fit(uint32_t model, Scale part, Scale backdrop) {
    const uint32_t file = file_of(model);
    if (!file) return;
    each_shape(file, [&](uint32_t i, const char* name, Shape shape) {
        if (!strcmp(name, "DotLine__MtDotLine")) redraw(shape, {g_memory, kFrame.vertices}, 0, part, card_layout::dashed_frame);
        else if (!strcmp(name, "Touch__MtTouch")) touch_border(shape, part);
        else if (strstr(name, "__MtWarning") && strcmp(name, "Sand__MtWarning")) corner(shape, name, file, part);
        else if (!strncmp(name, "Tut", 3)) tutorial(shape, name, i - 1, ((const char*)ppc_ptr(follow(file + 4)))[8], part);
        else if (!strcmp(name, "Bg__MtBg") || !strcmp(name, "Sand__MtWarning")) backdrop_shape(shape, backdrop);
    });
}

const char* name(uint32_t model) {
    const uint32_t file = file_of(model);
    return file ? (const char*)ppc_ptr(follow(file + 4)) : "";
}

void fit_shade(uint32_t model, Scale window) {
    if (const uint32_t file = file_of(model))
        each_shape(file, [&](uint32_t, const char* name, Shape shape) {
            if (!strcmp(name, "Sdw__MtSdw")) backdrop_shape(shape, {(window.x > 1 ? kShadeWidth : 1) / window.x, 1 / window.y});
        });
}

void draw(uint32_t model, int slot, std::span<const Drawing> drawings, Scale part) {
    const uint32_t file = drawings.empty() ? 0 : file_of(model);
    if (!file) return;
    each_shape(file, [&](uint32_t, const char* name, Shape shape) {
        for (size_t i = 0; i < drawings.size(); i++)
            if (const size_t n = strlen(drawings[i].shape); drawings[i].shape[n - 1] == '_' ? !strncmp(name, drawings[i].shape, n) : !strcmp(name, drawings[i].shape))
                redraw(shape, {g_memory + kLists + (slot + (uint32_t)i) * kPageMemory, kPage.vertices}, 0, part, drawings[i].make, drawings[i].lying);
    });
}

void pose(uint32_t model, std::span<const Pose> poses, float amount) {
    const uint32_t file = poses.empty() ? 0 : file_of(model), holder = file ? ld32(model + 0x7C) : 0, skeleton = ok(holder) ? ld32(holder + 24) : 0;
    if (!ok(skeleton)) return;
    const uint32_t bones = follow(follow(file + 0xC) + 0x14), count = ld16(skeleton + 44), local = ld32(skeleton + 12);
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t bone = bones + 0x40 * i, at = local + 64 * i;
        const char* name = (const char*)ppc_ptr(follow(bone));
        const auto p = std::find_if(poses.begin(), poses.end(), [&](const Pose& q) { return !strcmp(name, q.bone); });
        if (p == poses.end() || (amount == 0 && !(ld32(at) & kPosed))) continue;
        const float grown = std::min(amount, 1.0f);
        const struct { uint32_t at; float to; uint32_t flag; } values[] = {
            {kLocalX, (float)ldf32(bone + 0x30) + p->move.x * amount, kUnmoved}, {kLocalY, (float)ldf32(bone + 0x34) + p->move.y * amount, kUnmoved},
            {4, (float)ldf32(bone + 0x14) * (1 + (p->grow.x - 1) * grown), kUnscaled}, {8, (float)ldf32(bone + 0x18) * (1 + (p->grow.y - 1) * grown), kUnscaled}};
        for (const auto& v : values) {
            stf32(at + v.at, v.to);
            st32(at, ld32(at) & ~v.flag);
        }
        st32(at, amount == 0 ? ld32(at) & ~kPosed : ld32(at) | kPosed);
        st16(skeleton + 4, ld16(skeleton + 4) | 4);
    }
}

// of a material: where the value stands, after telling the game that it is not the one of the file any more
uint32_t changed_value(uint32_t model, const char* material, const char* value) {
    if (!ok(model)) return 0;
    const uint32_t materials = ld32(model + 0x50), count = ld16(model + 0x46);
    for (uint32_t i = 0; ok(materials) && i < count; i++) {
        const uint32_t at = materials + 0x3C * i, file = ld32(at), values = follow(file + 0x34), changed = ld32(at + 0xC);
        if (strcmp((const char*)ppc_ptr(follow(file + 4)), material)) continue;
        for (uint32_t k = 0; k < ld16(file + 0x12); k++) {
            const uint32_t entry = values + 20 * k;
            if (strcmp((const char*)ppc_ptr(follow(entry + 16)), value)) continue;
            for (uint32_t n : {k, (uint32_t)ld16(entry + 12)})
                if ((int32_t)ld32(values + 20 * n + 4) >= 0) st32(changed + n / 32 * 4, ld32(changed + n / 32 * 4) | 1u << n % 32);
            st16(at + 4, ld16(at + 4) | 4);
            return ld32(at + 0x28) + ld16(entry + 2);
        }
    }
    return 0;
}

void lower(uint32_t model, const char* bone, float closed, float extra) {
    static struct { uint32_t at; float game, ours; } last{};
    const uint32_t file = file_of(model), holder = file ? ld32(model + 0x7C) : 0, skeleton = ok(holder) ? ld32(holder + 24) : 0;
    if (!ok(skeleton)) return;
    const uint32_t bones = follow(follow(file + 0xC) + 0x14), count = ld16(skeleton + 44), local = ld32(skeleton + 12);
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t from = bones + 0x40 * i, at = local + 64 * i;
        if (strcmp((const char*)ppc_ptr(follow(from)), bone)) continue;
        const float open = ldf32(from + 0x34), now = ldf32(at + kLocalY);
        const float game = at == last.at && now == last.ours ? last.game : now;
        last = {at, game, game - extra * std::clamp((open - game) / (open - closed), 0.0f, 1.0f)};
        if (now == last.ours) return;
        stf32(at + kLocalY, last.ours);
        st32(at, ld32(at) & ~kUnmoved);
        st16(skeleton + 4, ld16(skeleton + 4) | 4);
        return;
    }
}

void spread(uint32_t model, std::span<const Quad> quads, float side) {
    const uint32_t file = file_of(model);
    if (!file) return;
    each_shape(file, [&](uint32_t, const char* name, Shape shape) {
        for (const Quad& q : quads) {
            if (strncmp(name, q.shape, strlen(q.shape))) continue;
            const Vertices v(shape);
            if (!v.usable() || v.count != 4) continue;
            const float middle = (v.get(0).x + v.get(1).x) / 2;
            for (uint32_t i = 0; i < v.count; i++) {
                const Point p = v.get(i);
                v.set(i, {p.x < middle ? q.left + side * q.left_share : q.right + side * q.right_share, p.y});
            }
            shape.set_box(q.left + side * q.left_share, q.right + side * q.right_share);
        }
    });
}

void widen_page(uint32_t model, int page, int pattern, float side) {
    const uint32_t file = file_of(model);
    if (!file) return;
    each_shape(file, [&](uint32_t, const char* name, Shape shape) {
        if (side > 0 && (!strcmp(name, "Bg__MtBg") || !strcmp(name, "Manual__MtBg")))
            redraw(shape, {g_memory + kPages + page * kPageMemory, kPage.vertices}, 0, {card_layout::kHalfWidth / (card_layout::kHalfWidth + side), 1}, [&](Scale) { return card_layout::wide_picture(side, pattern); });
    });
    constexpr float kShadow = 600;
    constexpr Quad kShadows[] = {{"SdwT__", -kShadow, kShadow, -1, 1}, {"SdwB__", -kShadow, kShadow, -1, 1}};
    spread(model, kShadows, side);
}

void fit_page(uint32_t model, int page, card_layout::Gaps gaps, Scale part, bool sheet) {
    const uint32_t file = file_of(model);
    if (!file) return;
    const float extra = card_layout::extra_height(part);
    move_bones(model, file, gaps, extra);
    each_shape(file, [&](uint32_t, const char* name, Shape shape) {
        if (!strcmp(name, "SdwL__MtSdw0") || !strcmp(name, "SdwR__MtSdw0")) edge_shadow(shape, extra);
        else if (!strcmp(name, "Dlg__MtDlg") || (sheet && (!strcmp(name, "Bg__MtBg") || !strcmp(name, "Manual__MtBg"))))
            redraw(shape, {g_memory + kPages + page * kPageMemory, kPage.vertices}, 0, part, [&](Scale) { return card_layout::tall_picture(gaps, extra); });
    });
}

}
