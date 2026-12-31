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
    kCream{252, 248, 232, 255}, kTitle{52, 57, 54, 255};

float square_seg(float px, float py, float ax, float ay, float bx, float by) {
    const float dx = bx - ax, dy = by - ay;
    const float len2 = dx * dx + dy * dy;
    const float t = len2 > 1e-6f ? std::clamp(((px - ax) * dx + (py - ay) * dy) / len2, 0.0f, 1.0f) : 0.0f;
    const float x = px - (ax + t * dx), y = py - (ay + t * dy);
    return x * x + y * y;
}

float length(float x, float y) { return std::sqrt(x * x + y * y); }

float dist_seg(float px, float py, float ax, float ay, float bx, float by) { return std::sqrt(square_seg(px, py, ax, ay, bx, by)); }

// A stroke as seen from one point: how far its middle is, half its width, and how fast the distance grows per pixel
struct Stroke {
    float away, half = 0, slope = 1;
};

float dist_rbox(float x, float y, float hw, float hh, float r) {
    const float qx = std::fabs(x) - (hw - r);
    const float qy = std::fabs(y) - (hh - r);
    return length(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - r;
}

float dist_ps_shape(int shape, float x, float y, float s) {
    switch (shape & 3) {
    case 0: // Cross
        return std::min(dist_seg(x, y, -s, -s, s, s), dist_seg(x, y, -s, s, s, -s));
    case 1: // Circle
        return std::fabs(length(x, y) - s * 1.02f);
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

Stroke nearer(const Stroke& a, const Stroke& b) { return b.away < a.away ? b : a; }

Stroke dist_char(char ch, float x, float y) {
    float d2 = 1e12f;
    auto seg = [&](float x0, float y0, float x1, float y1) { d2 = std::min(d2, square_seg(x, y, x0, y0, x1, y1)); };
    auto arc_ring = [&](float cx, float cy, float rx, float ry) {
        const float nx = (x - cx) / rx, ny = (y - cy) / ry;
        const float len = length(nx, ny), narrow = std::min(rx, ry);
        return Stroke{std::fabs(len - 1.0f) * narrow, 0, len > 1e-3f ? narrow * length(nx / rx, ny / ry) / len : 1};
    };
    switch (ch) {
    case 'A':
        seg(-0.78f, 0.92f, 0.0f, -0.92f);
        seg(0.0f, -0.92f, 0.78f, 0.92f);
        seg(-0.46f, 0.25f, 0.46f, 0.25f);
        break;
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
        break;
    case 'C':
        seg(0.62f, -0.62f, 0.28f, -0.92f);
        seg(0.28f, -0.92f, -0.28f, -0.92f);
        seg(-0.28f, -0.92f, -0.65f, -0.45f);
        seg(-0.65f, -0.45f, -0.65f, 0.45f);
        seg(-0.65f, 0.45f, -0.28f, 0.92f);
        seg(-0.28f, 0.92f, 0.28f, 0.92f);
        seg(0.28f, 0.92f, 0.62f, 0.62f);
        break;
    case 'D':
        seg(-0.62f, -0.92f, -0.62f, 0.92f);
        seg(-0.62f, -0.92f, 0.12f, -0.92f);
        seg(0.12f, -0.92f, 0.62f, -0.42f);
        seg(0.62f, -0.42f, 0.62f, 0.42f);
        seg(0.62f, 0.42f, 0.12f, 0.92f);
        seg(-0.62f, 0.92f, 0.12f, 0.92f);
        break;
    case 'E':
        seg(-0.58f, -0.92f, -0.58f, 0.92f);
        seg(-0.58f, -0.92f, 0.58f, -0.92f);
        seg(-0.58f, -0.02f, 0.42f, -0.02f);
        seg(-0.58f, 0.92f, 0.58f, 0.92f);
        break;
    case 'F':
        seg(-0.58f, -0.92f, -0.58f, 0.92f);
        seg(-0.58f, -0.92f, 0.58f, -0.92f);
        seg(-0.58f, -0.02f, 0.42f, -0.02f);
        break;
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
        break;
    case 'H':
        seg(-0.58f, -0.92f, -0.58f, 0.92f);
        seg(0.58f, -0.92f, 0.58f, 0.92f);
        seg(-0.58f, -0.02f, 0.58f, -0.02f);
        break;
    case 'I':
        seg(0.0f, -0.92f, 0.0f, 0.92f);
        seg(-0.42f, -0.92f, 0.42f, -0.92f);
        seg(-0.42f, 0.92f, 0.42f, 0.92f);
        break;
    case 'J':
        seg(0.38f, -0.92f, 0.38f, 0.52f);
        seg(0.38f, 0.52f, 0.08f, 0.92f);
        seg(0.08f, 0.92f, -0.32f, 0.92f);
        seg(-0.32f, 0.92f, -0.55f, 0.58f);
        break;
    case 'K':
        seg(-0.58f, -0.92f, -0.58f, 0.92f);
        seg(0.58f, -0.92f, -0.58f, 0.12f);
        seg(-0.18f, -0.22f, 0.62f, 0.92f);
        break;
    case 'L':
        seg(-0.52f, -0.92f, -0.52f, 0.92f);
        seg(-0.52f, 0.92f, 0.58f, 0.92f);
        break;
    case 'M':
        seg(-0.72f, 0.92f, -0.72f, -0.92f);
        seg(-0.72f, -0.92f, 0.0f, 0.15f);
        seg(0.0f, 0.15f, 0.72f, -0.92f);
        seg(0.72f, -0.92f, 0.72f, 0.92f);
        break;
    case 'N':
        seg(-0.58f, 0.92f, -0.58f, -0.92f);
        seg(-0.58f, -0.92f, 0.58f, 0.92f);
        seg(0.58f, 0.92f, 0.58f, -0.92f);
        break;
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
        break;
    case 'Q':
        seg(0.18f, 0.35f, 0.68f, 0.95f);
        return nearer(arc_ring(0.0f, -0.05f, 0.62f, 0.85f), {std::sqrt(d2)});
    case 'R':
        seg(-0.58f, -0.92f, -0.58f, 0.92f);
        seg(-0.58f, -0.92f, 0.22f, -0.92f);
        seg(0.22f, -0.92f, 0.58f, -0.62f);
        seg(0.58f, -0.62f, 0.58f, -0.28f);
        seg(0.58f, -0.28f, 0.22f, 0.02f);
        seg(-0.58f, 0.02f, 0.22f, 0.02f);
        seg(0.12f, 0.02f, 0.62f, 0.92f);
        break;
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
        break;
    case 'T':
        seg(-0.68f, -0.92f, 0.68f, -0.92f);
        seg(0.0f, -0.92f, 0.0f, 0.92f);
        break;
    case 'U':
        seg(-0.58f, -0.92f, -0.58f, 0.45f);
        seg(-0.58f, 0.45f, -0.25f, 0.92f);
        seg(-0.25f, 0.92f, 0.25f, 0.92f);
        seg(0.25f, 0.92f, 0.58f, 0.45f);
        seg(0.58f, 0.45f, 0.58f, -0.92f);
        break;
    case 'V':
        seg(-0.68f, -0.92f, 0.0f, 0.92f);
        seg(0.0f, 0.92f, 0.68f, -0.92f);
        break;
    case 'W':
        seg(-0.78f, -0.92f, -0.45f, 0.92f);
        seg(-0.45f, 0.92f, 0.0f, -0.15f);
        seg(0.0f, -0.15f, 0.45f, 0.92f);
        seg(0.45f, 0.92f, 0.78f, -0.92f);
        break;
    case 'X':
        seg(-0.65f, -0.92f, 0.65f, 0.92f);
        seg(0.65f, -0.92f, -0.65f, 0.92f);
        break;
    case 'Y':
        seg(-0.68f, -0.92f, 0.0f, 0.08f);
        seg(0.68f, -0.92f, 0.0f, 0.08f);
        seg(0.0f, 0.08f, 0.0f, 0.92f);
        break;
    case 'Z':
        seg(-0.62f, -0.92f, 0.62f, -0.92f);
        seg(0.62f, -0.92f, -0.62f, 0.92f);
        seg(-0.62f, 0.92f, 0.62f, 0.92f);
        break;
    case '1':
        seg(-0.28f, -0.58f, 0.12f, -0.92f);
        seg(0.12f, -0.92f, 0.12f, 0.92f);
        seg(-0.36f, 0.92f, 0.50f, 0.92f);
        break;
    case '2':
        seg(-0.56f, -0.55f, -0.22f, -0.92f);
        seg(-0.22f, -0.92f, 0.25f, -0.92f);
        seg(0.25f, -0.92f, 0.58f, -0.55f);
        seg(0.58f, -0.55f, 0.52f, -0.15f);
        seg(0.52f, -0.15f, -0.58f, 0.92f);
        seg(-0.58f, 0.92f, 0.60f, 0.92f);
        break;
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
        break;
    case '4':
        seg(0.32f, 0.92f, 0.32f, -0.92f);
        seg(0.32f, -0.92f, -0.62f, 0.32f);
        seg(-0.62f, 0.32f, 0.64f, 0.32f);
        break;
    case '5':
        seg(0.54f, -0.92f, -0.52f, -0.92f);
        seg(-0.52f, -0.92f, -0.55f, -0.05f);
        seg(-0.55f, -0.05f, 0.28f, -0.05f);
        seg(0.28f, -0.05f, 0.58f, 0.25f);
        seg(0.58f, 0.25f, 0.58f, 0.62f);
        seg(0.58f, 0.62f, 0.25f, 0.92f);
        seg(0.25f, 0.92f, -0.25f, 0.92f);
        seg(-0.25f, 0.92f, -0.58f, 0.62f);
        break;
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
        break;
    case '7':
        seg(-0.62f, -0.92f, 0.62f, -0.92f);
        seg(0.62f, -0.92f, -0.18f, 0.92f);
        break;
    case '8':
        return nearer(arc_ring(0.0f, -0.45f, 0.48f, 0.45f),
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
        break;
    case '+':
        seg(-0.55f, 0.0f, 0.55f, 0.0f);
        seg(0.0f, -0.55f, 0.0f, 0.55f);
        break;
    case '-':
        seg(-0.55f, 0.0f, 0.55f, 0.0f);
        break;
    case '^':
        seg(0.0f, -0.92f, 0.0f, 0.92f);
        seg(-0.62f, -0.28f, 0.0f, -0.92f);
        seg(0.62f, -0.28f, 0.0f, -0.92f);
        break;
    case 'v': return dist_char('^', x, -y);
    case '<': return dist_char('^', y, x);
    case '>': return dist_char('^', y, -x);
    default:
        break;
    }
    return {std::sqrt(d2)};
}

Stroke dist_text(const char* text, float x, float y, float charH) {
    const size_t n = std::strlen(text);
    const float halfH = charH * 0.5f;
    const float step = halfH * 1.62f;
    const float x0 = -0.5f * (float(n) - 1) * step;
    Stroke best{1e6f};
    for (size_t i = 0; i < n; ++i) {
        const float cx = x0 + float(i) * step;
        const float nx = (x - cx) / halfH;
        const float ny = y / halfH;
        Stroke one = dist_char(text[i], nx, ny);
        one.away *= halfH;
        best = nearer(best, one);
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

float dist_view_icon(float x, float y, float s, bool playstation) {
    if (playstation) {
        // Rounded pill / Share-Create style rectangle
        return std::fabs(dist_rbox(x, y, s * 0.62f, s * 0.92f, s * 0.32f));
    }
    // Xbox View icon: two overlapping rectangles
    const float back = dist_rbox(x + s * 0.24f, y + s * 0.20f, s * 0.58f, s * 0.44f, s * 0.08f);
    const float front = dist_rbox(x - s * 0.22f, y - s * 0.20f, s * 0.58f, s * 0.44f, s * 0.08f);
    if (front < 0.0f) return std::fabs(front);
    return std::min(std::fabs(front), std::fabs(back));
}

float letter_height(const std::string& text, float hw, float hh) {
    return 2 * std::min(0.62f * hh, 0.8f * hw / (0.81f * (std::max<size_t>(text.size(), 1) - 1) + 0.65f));
}

Stroke sign(const Mark& mark, float x, float y, float r) {
    switch (mark.kind) {
    case Mark::Face: {
        const char letter[] = {"ABXY"[mark.which], 0};
        Stroke s = dist_text(letter, x, y, r * 0.95f);
        s.half = r * 0.12f;
        return s;
    }
    case Mark::Shape: return {dist_ps_shape(mark.which, x, y, r * 0.44f), r * 0.125f};
    case Mark::Bars: return {dist_menu_bars(x, y, r * 0.42f, r * 0.30f), r * 0.10f};
    default: return {dist_view_icon(x, y, r * 0.48f, mark.kind == Mark::Share), r * 0.10f};
    }
}

float part(float inside) { return std::clamp(inside + 0.5f, 0.0f, 1.0f); }  // of a pixel, from its middle's distance to the edge
float ink(const Stroke& s) { return part((s.half - s.away) / s.slope) - part((-s.half - s.away) / s.slope); }

struct Paint {
    float r = 0, g = 0, b = 0, a = 0;  // colour times cover
    void over(const Colour& c, float cover) {
        const float with = cover * c.a / 255, rest = 1 - with;
        r = c.r * with + r * rest, g = c.g * with + g * rest, b = c.b * with + b * rest, a = with + a * rest;
    }
};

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
    static constexpr const char* kShort[][2] = {{"\u2191", "UP"}, {"\u2193", "DWN"}, {"\u2190", "LFT"}, {"\u2192", "RGT"}, {"SPACE", "SPC"}, {"RETURN", "ENT"}, {"LEFTSHIFT", "SHF"}, {"RIGHTSHIFT", "SHF"}, {"LEFTCTRL", "CTL"}, {"RIGHTCTRL", "CTL"},
                                                {"RIGHTALT", "ALT"}, {"BACKSPACE", "BSP"}, {"PAGEUP", "PGU"}, {"PAGEDOWN", "PGD"}};
    std::string s = upper(name);
    for (const auto& k : kShort)
        if (s == k[0]) return k[1];
    if (s.starts_with("KEYPAD")) s = "KP" + s.substr(6);
    if (!plain(s)) return "";
    return s.substr(0, 3);
}

std::string key_labels(const std::string& names) {
    std::string all;
    for (size_t at = 0, end; at != names.npos; at = end == names.npos ? end : end + 1) {
        end = names.find(',', at);
        all += (at ? "," : "") + key_label(names.substr(at, end == names.npos ? end : end - at));
    }
    return all;
}

Mark mark_of(const std::string& name, Style style) {
    static constexpr const char *kLetters = "ABXY", *kSigns[] = {"\u2715", "\u25CB", "\u25A1", "\u25B3"}, *kArrows[] = {"\u2191", "\u2193", "\u2190", "\u2192"};
    if (style == Style::Keyboard) return {Mark::Text, 0, plain(name) ? name.substr(0, 3) : ""};
    if (name.size() == 1 && strchr(kLetters, name[0])) return {Mark::Face, (int)(strchr(kLetters, name[0]) - kLetters), ""};
    for (int i = 0; i < 4; i++) {
        if (name == kSigns[i]) return {Mark::Shape, i, ""};
        if (name == kArrows[i]) return {Mark::Text, 0, std::string(1, "^v<>"[i])};
    }
    if (name == "\u2212") return {Mark::Text, 0, "-"};
    if ((name == "Create" || name == "Share") && style == Style::PlayStation) return {Mark::Share, 0, ""};
    if (name == "Options" || (name == "Menu" && style == Style::Xbox)) return {Mark::Bars, 0, ""};
    if (name == "View" && style == Style::Xbox) return {Mark::View, 0, ""};
    const std::string text = upper(name).substr(0, 3);
    return {Mark::Text, 0, plain(text) ? text : ""};
}

Picture draw(Ground ground, float x, float y, float r, const Mark& mark, Style style) {
    const bool cap = mark.kind == Mark::Text, letter = mark.kind == Mark::Face, xbox = letter && style == Style::Xbox;
    const float size = !cap ? r : ground == Ground::Bar ? r * 0.8f : ground == Ground::Sticker ? r * 1.17f : r, border = r * 0.145f, halo = r * 0.19f, reach = r * 1.4f + 1;
    const float frame = size * 0.12f, high = letter_height(mark.text, size * 0.98f - frame, size * 0.78f - frame), line = std::min(high * 0.12f, size * 0.10f);
    const float disc = ground == Ground::White ? r * 1.2f : !cap ? 0 : ground == Ground::Cream ? r * 1.09f : ground == Ground::Key ? r : ground == Ground::Bar ? r * 0.94f : 0;
    const Colour rim = cap ? kRim : xbox ? kOutline : letter && style == Style::Nintendo ? kNintendo[mark.which] : kRim, face = xbox ? kXbox[mark.which] : kDark;
    const Colour top = mark.kind == Mark::Shape ? kShapes[mark.which] : xbox && mark.which == 3 ? kInk : kWhite;
    const auto edge = [&](float px, float py) { return cap ? dist_rbox(px, py, size * 0.98f, size * 0.78f, size * 0.24f) : length(px, py) - size; };
    Picture p;
    p.x = (int)std::floor(x - reach), p.y = (int)std::floor(y - reach);
    p.width = (int)std::floor(x + reach) + 1 - p.x, p.height = (int)std::floor(y + reach) + 1 - p.y;
    p.rgba.resize((size_t)4 * p.width * p.height);
    for (int row = 0; row < p.height; row++)
        for (int col = 0; col < p.width; col++) {
            const float px = p.x + col + 0.5f - x, py = p.y + row + 0.5f - y, out = edge(px, py);
            Paint c;
            if (ground == Ground::Sticker) {
                c.over(kShadow, part(halo - edge(px - r * 0.04f, py - r * 0.13f)));
                c.over(kWhite, part(halo - out));
            } else if (ground == Ground::Title) {
                c.over(kTitle, part(border - out));
            } else if (disc) {
                c.over(ground == Ground::Cream ? kCream : kWhite, part(disc - length(px, py)));
            }
            if (const float body = part(-out)) {
                Paint in;
                in.over(rim, 1);
                in.over(face, part(cap ? -frame - out : size * 0.84f - length(px, py)));
                if (!cap) {
                    in.over(top, ink(sign(mark, px, py, size)));
                } else if (!mark.text.empty()) {
                    Stroke s = dist_text(mark.text.c_str(), px, py, high);
                    s.half = line;
                    in.over(kWhite, ink(s));
                }
                c.over({(uint8_t)(in.r + 0.5f), (uint8_t)(in.g + 0.5f), (uint8_t)(in.b + 0.5f), 255}, body);
            }
            if (c.a <= 0) continue;
            uint8_t* to = &p.rgba[((size_t)row * p.width + col) * 4];
            to[0] = (uint8_t)std::min(255.f, c.r / c.a + 0.5f), to[1] = (uint8_t)std::min(255.f, c.g / c.a + 0.5f), to[2] = (uint8_t)std::min(255.f, c.b / c.a + 0.5f);
            to[3] = (uint8_t)std::min(255.f, 255 * c.a + 0.5f);
        }
    return p;
}

void put(uint8_t* rgba, int w, int h, const Picture& p, int x, int y, Ground ground) {
    for (int row = std::max(0, -(y + p.y)); row < p.height && y + p.y + row < h; row++)
        for (int col = std::max(0, -(x + p.x)); col < p.width && x + p.x + col < w; col++) {
            const uint8_t* from = &p.rgba[((size_t)row * p.width + col) * 4];
            if (!from[3]) continue;
            uint8_t* to = rgba + ((size_t)(y + p.y + row) * w + x + p.x + col) * 4;
            const float cover = from[3] / 255.f, under = to[3] / 255.f, mine = cover * (ground == Ground::Key ? under : 1), rest = under * (1 - cover), all = mine + rest;
            if (all <= 0) continue;
            for (int c = 0; c < 3; c++) to[c] = (uint8_t)std::min(255.f, (from[c] * mine + to[c] * rest) / all + 0.5f);
            to[3] = (uint8_t)std::min(255.f, 255 * all + 0.5f);
        }
}

void draw_glyph(uint8_t* cell, int w, int h, float x0, float y0, float x1, float y1, const Mark& mark) {
    const float x = (x0 + x1) / 2, y = (y0 + y1) / 2, hw = (x1 - x0) / 2, hh = std::min((y1 - y0) / 2, hw * 0.82f), r = std::min(hw, (y1 - y0) / 2);
    const bool cap = mark.kind == Mark::Text;
    const float line = hw * 0.105f, high = cap ? letter_height(mark.text, hw - 2 * line, hh - 2 * line) : 0, thick = std::max(0.85f, high * 0.11f);
    for (int row = 0; row < h; row++)
        for (int col = 0; col < w; col++) {
            const float px = col + 0.5f - x, py = row + 0.5f - y;
            Stroke frame{std::fabs(cap ? dist_rbox(px, py, hw - line, hh - line, hw * 0.28f) : length(px, py) - (r - line)), line}, in = cap ? dist_text(mark.text.c_str(), px, py, high) : sign(mark, px, py, r * 0.95f);
            if (cap) in.half = thick;
            cell[row * w + col] = (uint8_t)(255 * std::max(ink(frame), ink(in)) + 0.5f);
        }
}
}
