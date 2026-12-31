// SPDX-License-Identifier: MPL-2.0
// The shapes, strokes and colours are from Recolored (https://github.com/Flunnk/Recolored, commit b70eb76,
// runtime/src/gfx/vulkan/pmcs_prompts.cpp), Mozilla Public License 2.0; changed for Paint Splash.
#include "button_art.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace button_art {
namespace {
struct Colour {
    uint8_t r, g, b, a;
};

constexpr Colour kShapes[] = {{103, 167, 245, 255}, {240, 100, 100, 255}, {238, 130, 198, 255}, {82, 200, 155, 255}};
constexpr Colour kXbox[] = {{47, 168, 79, 255}, {217, 65, 65, 255}, {46, 123, 230, 255}, {227, 179, 33, 255}};
constexpr Colour kNintendo[] = {{232, 76, 72, 255}, {235, 190, 56, 255}, {72, 148, 232, 255}, {76, 186, 94, 255}};
constexpr Colour kDark{34, 38, 46, 255}, kOutline{22, 25, 31, 255}, kRim{228, 234, 242, 255}, kWhite{255, 255, 255, 255}, kShadow{0, 0, 0, 72}, kInk{30, 28, 20, 255},
    kCream{252, 248, 232, 255}, kTitle{52, 57, 54, 255}, kNone{0, 0, 0, 0};

float dist_seg(float px, float py, float ax, float ay, float bx, float by) {
    const float dx = bx - ax, dy = by - ay;
    const float len2 = dx * dx + dy * dy;
    const float t = len2 > 1e-6f ? std::clamp(((px - ax) * dx + (py - ay) * dy) / len2, 0.0f, 1.0f) : 0.0f;
    return std::hypot(px - (ax + t * dx), py - (ay + t * dy));
}

float dist_rbox(float x, float y, float hw, float hh, float r) {
    const float qx = std::fabs(x) - (hw - r);
    const float qy = std::fabs(y) - (hh - r);
    return std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - r;
}

float dist_ps_shape(int shape, float x, float y, float s) {
    switch (shape & 3) {
    case 0: // Cross
        return std::min(dist_seg(x, y, -s, -s, s, s), dist_seg(x, y, -s, s, s, -s));
    case 1: // Circle
        return std::fabs(std::hypot(x, y) - s * 1.02f);
    case 2: // Square
        return std::fabs(std::max(std::fabs(x), std::fabs(y)) - s * 0.90f);
    default: { // Triangle (point UP in Y-down coordinates!)
        const float top = -s * 1.05f, base = s * 0.78f, half = s * 1.08f;
        return std::min({
            dist_seg(x, y, 0.0f, top, -half, base),
            dist_seg(x, y, -half, base, half, base),
            dist_seg(x, y, half, base, 0.0f, top),
        });
    }
    }
}

float dist_char(char ch, float x, float y) {
    auto s = [&](float x0, float y0, float x1, float y1) { return dist_seg(x, y, x0, y0, x1, y1); };
    float d = 1e6f;
    auto seg = [&](float x0, float y0, float x1, float y1) { d = std::min(d, s(x0, y0, x1, y1)); };
    auto arc_ring = [&](float cx, float cy, float rx, float ry) {
        const float nx = (x - cx) / rx, ny = (y - cy) / ry;
        const float len = std::hypot(nx, ny);
        return std::fabs(len - 1.0f) * std::min(rx, ry);
    };
    switch (ch) {
    case 'A':
        seg(-0.78f, 0.92f, 0.0f, -0.92f);
        seg(0.0f, -0.92f, 0.78f, 0.92f);
        seg(-0.46f, 0.25f, 0.46f, 0.25f);
        return d;
    case 'B':
        seg(-0.62f, -0.92f, -0.62f, 0.92f);
        seg(-0.62f, -0.92f, 0.25f, -0.92f);
        seg(0.25f, -0.92f, 0.58f, -0.65f);
        seg(0.58f, -0.65f, 0.58f, -0.22f);
        seg(0.58f, -0.22f, 0.25f, -0.02f);
        seg(-0.62f, -0.02f, 0.30f, -0.02f);
        seg(0.30f, -0.02f, 0.66f, 0.22f);
        seg(0.66f, 0.22f, 0.66f, 0.68f);
        seg(0.66f, 0.68f, 0.28f, 0.92f);
        seg(-0.62f, 0.92f, 0.28f, 0.92f);
        return d;
    case 'C':
        seg(0.62f, -0.62f, 0.28f, -0.92f);
        seg(0.28f, -0.92f, -0.28f, -0.92f);
        seg(-0.28f, -0.92f, -0.65f, -0.45f);
        seg(-0.65f, -0.45f, -0.65f, 0.45f);
        seg(-0.65f, 0.45f, -0.28f, 0.92f);
        seg(-0.28f, 0.92f, 0.28f, 0.92f);
        seg(0.28f, 0.92f, 0.62f, 0.62f);
        return d;
    case 'D':
        seg(-0.62f, -0.92f, -0.62f, 0.92f);
        seg(-0.62f, -0.92f, 0.12f, -0.92f);
        seg(0.12f, -0.92f, 0.62f, -0.42f);
        seg(0.62f, -0.42f, 0.62f, 0.42f);
        seg(0.62f, 0.42f, 0.12f, 0.92f);
        seg(-0.62f, 0.92f, 0.12f, 0.92f);
        return d;
    case 'E':
        seg(-0.58f, -0.92f, -0.58f, 0.92f);
        seg(-0.58f, -0.92f, 0.58f, -0.92f);
        seg(-0.58f, -0.02f, 0.42f, -0.02f);
        seg(-0.58f, 0.92f, 0.58f, 0.92f);
        return d;
    case 'F':
        seg(-0.58f, -0.92f, -0.58f, 0.92f);
        seg(-0.58f, -0.92f, 0.58f, -0.92f);
        seg(-0.58f, -0.02f, 0.42f, -0.02f);
        return d;
    case 'G':
        seg(0.62f, -0.62f, 0.25f, -0.92f);
        seg(0.25f, -0.92f, -0.28f, -0.92f);
        seg(-0.28f, -0.92f, -0.65f, -0.45f);
        seg(-0.65f, -0.45f, -0.65f, 0.45f);
        seg(-0.65f, 0.45f, -0.28f, 0.92f);
        seg(-0.28f, 0.92f, 0.35f, 0.92f);
        seg(0.35f, 0.92f, 0.65f, 0.55f);
        seg(0.65f, 0.55f, 0.65f, 0.08f);
        seg(0.10f, 0.08f, 0.65f, 0.08f);
        return d;
    case 'H':
        seg(-0.58f, -0.92f, -0.58f, 0.92f);
        seg(0.58f, -0.92f, 0.58f, 0.92f);
        seg(-0.58f, -0.02f, 0.58f, -0.02f);
        return d;
    case 'I':
        seg(0.0f, -0.92f, 0.0f, 0.92f);
        seg(-0.42f, -0.92f, 0.42f, -0.92f);
        seg(-0.42f, 0.92f, 0.42f, 0.92f);
        return d;
    case 'J':
        seg(0.38f, -0.92f, 0.38f, 0.52f);
        seg(0.38f, 0.52f, 0.08f, 0.92f);
        seg(0.08f, 0.92f, -0.32f, 0.92f);
        seg(-0.32f, 0.92f, -0.55f, 0.58f);
        return d;
    case 'K':
        seg(-0.58f, -0.92f, -0.58f, 0.92f);
        seg(0.58f, -0.92f, -0.58f, 0.12f);
        seg(-0.18f, -0.22f, 0.62f, 0.92f);
        return d;
    case 'L':
        seg(-0.52f, -0.92f, -0.52f, 0.92f);
        seg(-0.52f, 0.92f, 0.58f, 0.92f);
        return d;
    case 'M':
        seg(-0.72f, 0.92f, -0.72f, -0.92f);
        seg(-0.72f, -0.92f, 0.0f, 0.15f);
        seg(0.0f, 0.15f, 0.72f, -0.92f);
        seg(0.72f, -0.92f, 0.72f, 0.92f);
        return d;
    case 'N':
        seg(-0.58f, 0.92f, -0.58f, -0.92f);
        seg(-0.58f, -0.92f, 0.58f, 0.92f);
        seg(0.58f, 0.92f, 0.58f, -0.92f);
        return d;
    case 'O':
    case '0':
        return arc_ring(0.0f, 0.0f, 0.62f, 0.90f);
    case 'P':
        seg(-0.58f, -0.92f, -0.58f, 0.92f);
        seg(-0.58f, -0.92f, 0.25f, -0.92f);
        seg(0.25f, -0.92f, 0.62f, -0.60f);
        seg(0.62f, -0.60f, 0.62f, -0.25f);
        seg(0.62f, -0.25f, 0.25f, 0.05f);
        seg(-0.58f, 0.05f, 0.25f, 0.05f);
        return d;
    case 'Q':
        d = arc_ring(0.0f, -0.05f, 0.62f, 0.85f);
        seg(0.18f, 0.35f, 0.68f, 0.95f);
        return d;
    case 'R':
        seg(-0.58f, -0.92f, -0.58f, 0.92f);
        seg(-0.58f, -0.92f, 0.22f, -0.92f);
        seg(0.22f, -0.92f, 0.58f, -0.62f);
        seg(0.58f, -0.62f, 0.58f, -0.28f);
        seg(0.58f, -0.28f, 0.22f, 0.02f);
        seg(-0.58f, 0.02f, 0.22f, 0.02f);
        seg(0.12f, 0.02f, 0.62f, 0.92f);
        return d;
    case 'S':
        seg(0.55f, -0.65f, 0.25f, -0.92f);
        seg(0.25f, -0.92f, -0.28f, -0.92f);
        seg(-0.28f, -0.92f, -0.58f, -0.62f);
        seg(-0.58f, -0.62f, -0.58f, -0.28f);
        seg(-0.58f, -0.28f, 0.58f, 0.28f);
        seg(0.58f, 0.28f, 0.58f, 0.62f);
        seg(0.58f, 0.62f, 0.25f, 0.92f);
        seg(0.25f, 0.92f, -0.28f, 0.92f);
        seg(-0.28f, 0.92f, -0.58f, 0.62f);
        return d;
    case 'T':
        seg(-0.68f, -0.92f, 0.68f, -0.92f);
        seg(0.0f, -0.92f, 0.0f, 0.92f);
        return d;
    case 'U':
        seg(-0.58f, -0.92f, -0.58f, 0.45f);
        seg(-0.58f, 0.45f, -0.25f, 0.92f);
        seg(-0.25f, 0.92f, 0.25f, 0.92f);
        seg(0.25f, 0.92f, 0.58f, 0.45f);
        seg(0.58f, 0.45f, 0.58f, -0.92f);
        return d;
    case 'V':
        seg(-0.68f, -0.92f, 0.0f, 0.92f);
        seg(0.0f, 0.92f, 0.68f, -0.92f);
        return d;
    case 'W':
        seg(-0.78f, -0.92f, -0.45f, 0.92f);
        seg(-0.45f, 0.92f, 0.0f, -0.15f);
        seg(0.0f, -0.15f, 0.45f, 0.92f);
        seg(0.45f, 0.92f, 0.78f, -0.92f);
        return d;
    case 'X':
        seg(-0.65f, -0.92f, 0.65f, 0.92f);
        seg(0.65f, -0.92f, -0.65f, 0.92f);
        return d;
    case 'Y':
        seg(-0.68f, -0.92f, 0.0f, 0.08f);
        seg(0.68f, -0.92f, 0.0f, 0.08f);
        seg(0.0f, 0.08f, 0.0f, 0.92f);
        return d;
    case 'Z':
        seg(-0.62f, -0.92f, 0.62f, -0.92f);
        seg(0.62f, -0.92f, -0.62f, 0.92f);
        seg(-0.62f, 0.92f, 0.62f, 0.92f);
        return d;
    case '1':
        seg(-0.28f, -0.58f, 0.12f, -0.92f);
        seg(0.12f, -0.92f, 0.12f, 0.92f);
        seg(-0.36f, 0.92f, 0.50f, 0.92f);
        return d;
    case '2':
        seg(-0.56f, -0.55f, -0.22f, -0.92f);
        seg(-0.22f, -0.92f, 0.25f, -0.92f);
        seg(0.25f, -0.92f, 0.58f, -0.55f);
        seg(0.58f, -0.55f, 0.52f, -0.15f);
        seg(0.52f, -0.15f, -0.58f, 0.92f);
        seg(-0.58f, 0.92f, 0.60f, 0.92f);
        return d;
    case '3':
        seg(-0.52f, -0.68f, -0.18f, -0.92f);
        seg(-0.18f, -0.92f, 0.28f, -0.92f);
        seg(0.28f, -0.92f, 0.56f, -0.60f);
        seg(0.56f, -0.60f, 0.56f, -0.25f);
        seg(0.56f, -0.25f, 0.0f, -0.02f);
        seg(0.0f, -0.02f, 0.58f, 0.25f);
        seg(0.58f, 0.25f, 0.58f, 0.62f);
        seg(0.58f, 0.62f, 0.25f, 0.92f);
        seg(0.25f, 0.92f, -0.22f, 0.92f);
        seg(-0.22f, 0.92f, -0.56f, 0.65f);
        return d;
    case '4':
        seg(0.32f, 0.92f, 0.32f, -0.92f);
        seg(0.32f, -0.92f, -0.62f, 0.32f);
        seg(-0.62f, 0.32f, 0.64f, 0.32f);
        return d;
    case '5':
        seg(0.54f, -0.92f, -0.52f, -0.92f);
        seg(-0.52f, -0.92f, -0.55f, -0.05f);
        seg(-0.55f, -0.05f, 0.28f, -0.05f);
        seg(0.28f, -0.05f, 0.58f, 0.25f);
        seg(0.58f, 0.25f, 0.58f, 0.62f);
        seg(0.58f, 0.62f, 0.25f, 0.92f);
        seg(0.25f, 0.92f, -0.25f, 0.92f);
        seg(-0.25f, 0.92f, -0.58f, 0.62f);
        return d;
    case '6':
        seg(0.45f, -0.92f, -0.22f, -0.92f);
        seg(-0.22f, -0.92f, -0.58f, -0.35f);
        seg(-0.58f, -0.35f, -0.58f, 0.52f);
        seg(-0.58f, 0.52f, -0.22f, 0.92f);
        seg(-0.22f, 0.92f, 0.28f, 0.92f);
        seg(0.28f, 0.92f, 0.58f, 0.55f);
        seg(0.58f, 0.55f, 0.58f, 0.18f);
        seg(0.58f, 0.18f, 0.25f, -0.08f);
        seg(0.25f, -0.08f, -0.55f, -0.08f);
        return d;
    case '7':
        seg(-0.62f, -0.92f, 0.62f, -0.92f);
        seg(0.62f, -0.92f, -0.18f, 0.92f);
        return d;
    case '8':
        return std::min(arc_ring(0.0f, -0.45f, 0.48f, 0.45f),
                        arc_ring(0.0f, 0.44f, 0.54f, 0.48f));
    case '9':
        seg(-0.45f, 0.92f, 0.22f, 0.92f);
        seg(0.22f, 0.92f, 0.58f, 0.35f);
        seg(0.58f, 0.35f, 0.58f, -0.52f);
        seg(0.58f, -0.52f, 0.22f, -0.92f);
        seg(0.22f, -0.92f, -0.28f, -0.92f);
        seg(-0.28f, -0.92f, -0.58f, -0.55f);
        seg(-0.58f, -0.55f, -0.58f, -0.18f);
        seg(-0.58f, -0.18f, -0.25f, 0.08f);
        seg(-0.25f, 0.08f, 0.55f, 0.08f);
        return d;
    case '+':
        seg(-0.55f, 0.0f, 0.55f, 0.0f);
        seg(0.0f, -0.55f, 0.0f, 0.55f);
        return d;
    case '-':
        seg(-0.55f, 0.0f, 0.55f, 0.0f);
        return d;
    default:
        return d;
    }
}

float dist_text(const char* text, float x, float y, float charH) {
    const size_t n = std::strlen(text);
    if (!n) return 1e6f;
    const float halfH = charH * 0.5f;
    const float step = halfH * 1.62f;
    const float x0 = -0.5f * float(n - 1) * step;
    float best = 1e6f;
    for (size_t i = 0; i < n; ++i) {
        const float cx = x0 + float(i) * step;
        const float nx = (x - cx) / halfH;
        const float ny = y / halfH;
        best = std::min(best, dist_char(text[i], nx, ny) * halfH);
    }
    return best;
}

float dist_menu_bars(float x, float y, float hw, float spacing) {
    return std::min({
        dist_seg(x, y, -hw, -spacing, hw, -spacing),
        dist_seg(x, y, -hw, 0.0f, hw, 0.0f),
        dist_seg(x, y, -hw, spacing, hw, spacing),
    });
}

float dist_view_icon(float x, float y, float s) {
    // Xbox View icon: two overlapping rectangles
    const float back = dist_rbox(x + s * 0.24f, y + s * 0.20f, s * 0.58f, s * 0.44f, s * 0.08f);
    const float front = dist_rbox(x - s * 0.22f, y - s * 0.20f, s * 0.58f, s * 0.44f, s * 0.08f);
    if (front < 0.0f) return std::fabs(front);
    return std::min(std::fabs(front), std::fabs(back));
}

struct Look {
    const Mark& mark;
    Style style;
    bool round() const { return mark.kind != Mark::Text; }
};

float letter_height(const std::string& text, float hw, float hh) {
    return 2 * std::min(0.62f * hh, 0.8f * hw / (0.81f * (text.size() - 1) + 0.65f));
}

float sign(const Mark& mark, float x, float y, float r) {
    switch (mark.kind) {
    case Mark::Face: {
        const char letter[] = {"ABXY"[mark.which], 0};
        return dist_text(letter, x, y, r * 0.95f) - r * 0.12f;
    }
    case Mark::Shape: return dist_ps_shape(mark.which, x, y, r * 0.44f) - r * 0.125f;
    case Mark::Bars: return dist_menu_bars(x, y, r * 0.42f, r * 0.30f) - r * 0.10f;
    default: return dist_view_icon(x, y, r * 0.48f) - r * 0.10f;
    }
}

float body(const Look& l, float x, float y, float r) { return l.round() ? std::hypot(x, y) - r : dist_rbox(x, y, r * 0.98f, r * 0.78f, r * 0.24f); }

Colour shade(const Look& l, float x, float y, float r) {
    const Mark& m = l.mark;
    if (m.kind == Mark::Text) {
        const float high = letter_height(m.text, r * 0.98f - r * 0.12f, r * 0.78f - r * 0.12f);
        if (dist_text(m.text.c_str(), x, y, high) <= std::min(high * 0.12f, r * 0.10f)) return kWhite;
        return body(l, x, y, r) >= -r * 0.12f ? kRim : kDark;
    }
    const bool letter = m.kind == Mark::Face, xbox = letter && l.style == Style::Xbox;
    if (sign(m, x, y, r) <= 0) return m.kind == Mark::Shape ? kShapes[m.which] : xbox && m.which == 3 ? kInk : kWhite;
    if (std::hypot(x, y) < r * 0.84f) return xbox ? kXbox[m.which] : kDark;
    return xbox ? kOutline : letter && l.style == Style::Nintendo ? kNintendo[m.which] : kRim;
}

std::string upper(const std::string& name) {
    std::string s;
    for (const char c : name)
        if (c != ' ') s += c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
    return s;
}

bool plain(const std::string& s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '+' || c == '-'; });
}
}

std::string key_label(const std::string& name) {
    static constexpr const char* kShort[][2] = {{"SPACE", "SPC"}, {"RETURN", "ENT"}, {"LEFTSHIFT", "SHF"}, {"RIGHTSHIFT", "SHF"}, {"LEFTCTRL", "CTL"}, {"RIGHTCTRL", "CTL"},
                                                {"RIGHTALT", "ALT"}, {"BACKSPACE", "BSP"}, {"PAGEUP", "PGU"}, {"PAGEDOWN", "PGD"}};
    std::string s = upper(name);
    for (const auto& k : kShort)
        if (s == k[0]) return k[1];
    if (s.starts_with("KEYPAD")) s = "KP" + s.substr(6);
    if (!plain(s)) return "";
    return s.substr(0, 3);
}

Mark mark_of(const std::string& name, Style style) {
    static constexpr const char *kLetters = "ABXY", *kSigns[] = {"\u2715", "\u25CB", "\u25A1", "\u25B3"};
    if (style != Style::Keyboard) {
        if (name.size() == 1 && strchr(kLetters, name[0])) return {Mark::Face, (int)(strchr(kLetters, name[0]) - kLetters), ""};
        for (int i = 0; i < 4; i++)
            if (name == kSigns[i]) return {Mark::Shape, i, ""};
        if (name == "\u2212") return {Mark::Text, 0, "-"};
        if (name == "Options" || (name == "Start" && style != Style::Letters)) return {Mark::Bars, 0, ""};
        if (name == "Select" && style != Style::Letters) return {Mark::View, 0, ""};
    }
    const std::string text = upper(name).substr(0, 3);
    return plain(text) ? Mark{Mark::Text, 0, text} : Mark{};
}

void draw(uint8_t* rgba, int w, int h, Ground ground, float x, float y, float r, const Mark& mark, Style style) {
    const Look look{mark, style};
    const bool cap = !look.round();
    const float size = !cap ? r : ground == Ground::Bar ? r * 0.8f : ground == Ground::Sticker ? r * 1.17f : r, border = r * 0.145f, halo = r * 0.19f, reach = r * 1.4f + 1;
    const auto over = [](Colour& to, const Colour& c) {
        const float a = c.a / 255.f;
        to = {(uint8_t)(c.r * a + to.r * (1 - a) + 0.5f), (uint8_t)(c.g * a + to.g * (1 - a) + 0.5f), (uint8_t)(c.b * a + to.b * (1 - a) + 0.5f), (uint8_t)std::max(c.a, to.a)};
    };
    const auto at = [&](float px, float py) {
        Colour c = kNone;
        const float edge = body(look, px, py, size), away = std::hypot(px, py);
        if (ground == Ground::Sticker) {
            if (body(look, px - r * 0.04f, py - r * 0.13f, size) <= halo) c = kShadow;
            if (edge <= halo) over(c, kWhite);
        } else if (ground == Ground::Title) {
            if (edge <= border) c = kTitle;
        } else if (cap && away <= r * (ground == Ground::Cream ? 1.09f : ground == Ground::White ? 1.2f : ground == Ground::Key ? 1 : 0.94f)) {
            c = ground == Ground::Cream ? kCream : kWhite;
        } else if (ground == Ground::White && away <= r * 1.2f) {
            c = kWhite;
        }
        if (edge <= 0) over(c, shade(look, px, py, size));
        return c;
    };
    constexpr int kSteps = 4;
    for (int row = std::max(0, (int)(y - reach)); row <= std::min(h - 1, (int)(y + reach)); row++)
        for (int col = std::max(0, (int)(x - reach)); col <= std::min(w - 1, (int)(x + reach)); col++) {
            float sum[4] = {};
            for (int i = 0; i < kSteps * kSteps; i++) {
                const Colour c = at(col + (i % kSteps + 0.5f) / kSteps - x, row + (i / kSteps + 0.5f) / kSteps - y);
                const float a = c.a / 255.f;
                sum[0] += c.r * a, sum[1] += c.g * a, sum[2] += c.b * a, sum[3] += a;
            }
            if (sum[3] <= 0) continue;
            uint8_t* p = rgba + ((size_t)row * w + col) * 4;
            const float cover = sum[3] / (kSteps * kSteps), under = p[3] / 255.f, strength = ground == Ground::Key ? under : 1;
            const float mine = cover * strength, rest = under * (1 - cover), all = mine + rest;
            if (all <= 0) continue;
            for (int c = 0; c < 3; c++) p[c] = (uint8_t)std::min(255.f, (sum[c] / sum[3] * mine + p[c] * rest) / all + 0.5f);
            p[3] = (uint8_t)std::min(255.f, 255 * all + 0.5f);
        }
}

void draw_glyph(uint8_t* cell, int w, int h, float x0, float y0, float x1, float y1, const Mark& mark) {
    const float x = (x0 + x1) / 2, y = (y0 + y1) / 2, hw = (x1 - x0) / 2, hh = std::min((y1 - y0) / 2, hw * 0.82f), r = std::min(hw, (y1 - y0) / 2);
    const bool cap = mark.kind == Mark::Text;
    const float line = hw * 0.105f, high = cap ? letter_height(mark.text, hw - 2 * line, hh - 2 * line) : 0;
    const auto inked = [&](float px, float py) {
        if (cap) return std::fabs(dist_rbox(px, py, hw - line, hh - line, hw * 0.28f)) <= line || dist_text(mark.text.c_str(), px, py, high) <= std::max(0.85f, high * 0.11f);
        return std::fabs(std::hypot(px, py) - (r - line)) <= line || sign(mark, px, py, r * 0.95f) <= 0;
    };
    constexpr int kSteps = 4;
    for (int row = 0; row < h; row++)
        for (int col = 0; col < w; col++) {
            int n = 0;
            for (int i = 0; i < kSteps * kSteps; i++) n += inked(col + (i % kSteps + 0.5f) / kSteps - x, row + (i / kSteps + 0.5f) / kSteps - y);
            cell[row * w + col] = (uint8_t)(255 * n / (kSteps * kSteps));
        }
}
}
