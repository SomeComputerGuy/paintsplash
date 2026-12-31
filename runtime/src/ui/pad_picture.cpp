#include "pad_picture.h"

#include <algorithm>
#include <cmath>

#include "font.h"

namespace ui {
namespace {

constexpr Color kInk = 0xFF2B2E24, kLit = 0xFFFFD84A, kTag = 0xFF1C82B6, kBody = 0xFFDCD6BE, kShoulder = 0xFFC9C2A6, kGrey = 0xFF55626B, kFace = 0xFF4A565E, kStick = 0xFF3D474E;
constexpr float kWidth = 1000, kHeight = 615;

struct Pen {
    Canvas& c;
    float k, x, y;

    Rect at(float l, float t, float r, float b) const { return {x + l * k, y + t * k, (r - l) * k, (b - t) * k}; }
    void shape(Rect r, float radius, float line, Color edge, Color fill) const {
        c.round(r, radius * k, edge);
        c.round(r.inset(line * k, line * k), (radius - line) * k, fill);
    }
    void text(const std::string& s, float cx, float cy, float size, Color color, float room) const {
        const std::u32string t = wide(s);
        const Font& f = font(kText, t);
        size *= k;
        if (const float w = f.width(t, size); w > room * k) size *= room * k / w;
        f.draw(c, t, x + cx * k - f.width(t, size) / 2, y + cy * k - f.height(size) / 2, size, color, color, kBold);
    }
    void tag(const PadPicture::Button& b, float cx, float cy) const {
        if (b.tag.empty()) return;
        const std::u32string t = wide(b.tag);
        const float w = std::clamp(font(kText, t).width(t, 30) + 18, 40.0f, 150.0f) / 2;
        shape(at(cx - w, cy - 19, cx + w, cy + 19), 10, 2, kTag, b.lit ? kLit : kWhite);
        text(b.tag, cx, cy, 30, kTag, 2 * w - 8);
    }
};

void symbol(const Pen& p, int which, float cx, float cy) {
    const float r = 15 * p.k, w = 2.5f * p.k, x = p.x + cx * p.k, y = p.y + cy * p.k, d = w * 0.707f;
    const auto line = [&](float x0, float y0, float x1, float y1, Color c) {
        const float nx = y1 - y0, ny = x0 - x1, n = w / std::max(1.0f, std::hypot(nx, ny));
        p.c.polygon({{x0 + nx * n, y0 + ny * n}, {x1 + nx * n, y1 + ny * n}, {x1 - nx * n, y1 - ny * n}, {x0 - nx * n, y0 - ny * n}}, c);
    };
    if (which == PadPicture::South) {
        line(x - r + d, y - r + d, x + r - d, y + r - d, 0xFF8DB8F0);
        line(x - r + d, y + r - d, x + r - d, y - r + d, 0xFF8DB8F0);
    } else if (which == PadPicture::East) {
        p.c.round({x - r - w, y - r - w, 2 * (r + w), 2 * (r + w)}, r + w, 0xFFFF7A7A);
        p.c.round({x - r + w, y - r + w, 2 * (r - w), 2 * (r - w)}, r - w, kFace);
    } else if (which == PadPicture::West) {
        p.c.fill({x - r, y - r, 2 * r, 2 * r}, 0xFFF0A0D0);
        p.c.fill({x - r + 2 * w, y - r + 2 * w, 2 * r - 4 * w, 2 * r - 4 * w}, kFace);
    } else {
        const float t = y - r * 1.1f, b = y + r * 0.8f, s = r * 1.1f;
        line(x, t, x + s, b, 0xFF5CD6B0);
        line(x + s, b, x - s, b, 0xFF5CD6B0);
        line(x - s, b, x, t, 0xFF5CD6B0);
    }
}

}  // namespace

void PadPicture::draw(Canvas& c, Rect to) const {
    const float k = std::min(to.w / kWidth, to.h / kHeight);
    const Pen p{c, k, to.cx() - kWidth * k / 2, to.cy() - kHeight * k / 2};
    const auto body = [&](float in, Color color) {
        c.round(p.at(120, 130, 880, 420).inset(in * k, in * k), (140 - in) * k, color);
        for (float x : {250.0f, 750.0f}) c.round(p.at(x - 140, 270, x + 140, 550).inset(in * k, in * k), (140 - in) * k, color);
    };
    body(0, kInk);
    body(4, kBody);
    const auto fill = [&](int i, Color usual) { return buttons[i].lit ? kLit : usual; };
    const auto shoulder = [&](int i, float x, float y, float tag) {
        p.shape(p.at(x, y, x + 180, y + 46), 18, 3, kInk, fill(i, kShoulder));
        p.text(buttons[i].mark, x + 90, y + 23, 28, kInk, 160);
        p.tag(buttons[i], tag, y + 23);
    };
    shoulder(L2, 150, 24, 66);
    shoulder(L1, 150, 78, 66);
    shoulder(R2, 670, 24, 934);
    shoulder(R1, 670, 78, 934);
    const auto cross = [&](int i, float x, float y, float dx, float dy) {
        p.shape(p.at(x - 30, y - 30, x + 30, y + 30), 8, 3, kInk, fill(i, kGrey));
        p.tag(buttons[i], x + dx, y + dy);
    };
    cross(Up, 250, 235, 0, -68);
    cross(Down, 250, 325, 0, 68);
    cross(Left, 205, 280, -75, 0);
    cross(Right, 295, 280, 75, 0);
    const auto face = [&](int i, float x, float y, float dx, float dy) {
        p.shape(p.at(x - 33, y - 33, x + 33, y + 33), 33, 3, kInk, fill(i, kFace));
        if (shapes) symbol(p, i, x, y);
        else p.text(buttons[i].mark, x, y, 34, buttons[i].lit ? kInk : kWhite, 50);
        p.tag(buttons[i], x + dx, y + dy);
    };
    face(North, 750, 210, 0, -57);
    face(South, 750, 350, 0, 57);
    face(West, 680, 280, -85, 0);
    face(East, 820, 280, 85, 0);
    const auto small = [&](int i, float x) {
        p.shape(p.at(x - 40, 184, x + 40, 216), 16, 3, kInk, fill(i, kGrey));
        p.text(buttons[i].mark, x, 238, 22, kInk, 110);
        p.tag(buttons[i], x, 156);
    };
    small(Select, 440);
    small(Start, 560);
    const auto stick = [&](int i, float x) {
        p.shape(p.at(x - 50, 320, x + 50, 420), 50, 3, kInk, fill(i, kStick));
        p.text(buttons[i].mark, x, 370, 26, buttons[i].lit ? kInk : kWhite, 80);
        p.tag(buttons[i], x, 455);
    };
    stick(L3, 400);
    stick(R3, 600);
    p.text(note, 500, 588, 34, kInk, 960);
}

void StickPicture::draw(Canvas& c, Rect to) const {
    constexpr float kWide = 700, kTall = 230, kWay = 72, kDot = 13;
    const float k = std::min(to.w / kWide, to.h / kTall);
    const Pen p{c, k, to.cx() - kWide * k / 2, to.cy() - kTall * k / 2};
    for (int i = 0; i < 2; i++) {
        const Stick& s = sticks[i];
        const float x = 175 + 350 * (float)i, y = 114;
        const auto disc = [&](float r, Color edge, Color fill) { p.shape(p.at(x - r, y - r, x + r, y + r), r, 2, edge, fill); };
        p.text(s.name, x, 12, 20, kInk, 330);
        disc(kWay + kDot, kInk, kBody);
        disc(kWay * s.full, kTag, kWhite);
        if (s.dead > 0) disc(std::max(4.0f, kWay * s.dead), kGrey, kShoulder);
        const float length = std::hypot(s.x, s.y), far = length > 1 ? 1 / length : 1, dx = x + s.x * far * kWay, dy = y - s.y * far * kWay;
        p.shape(p.at(dx - kDot, dy - kDot, dx + kDot, dy + kDot), kDot, 3, kInk, length > s.dead ? kLit : kGrey);
        p.text(s.note, x, 218, 17, kInk, 330);
    }
}

}  // namespace ui
