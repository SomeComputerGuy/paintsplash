#include "card_layout.h"

#include <algorithm>
#include <cmath>

namespace card_layout {
namespace {
constexpr float kHalfWidth = 640, kHalfHeight = 360;
constexpr float kLargestCard = 1.2f, kCardGrowth = 0.35f;

Scale room(float width, float height) {
    if (!(width > 0) || !(height > 0)) return {};
    float k = width / height / kGameAspect;
    return {std::max(k, 1.0f), std::max(1.0f / k, 1.0f)};
}
}

Scale part(float width, float height) {
    Scale r = room(width, height);
    return {1 / r.x, 1 / r.y};
}

Scale card(View view, float width, float height) {
    Scale r = room(width, height);
    float size = view == View::Menu ? std::min(1 + kCardGrowth * (r.y - 1), kLargestCard) : 1;
    return {size / r.x, size / r.y};
}

Scale backdrop(float width, float height) {
    Scale r = room(width, height);
    return {r.y, r.x};
}

Point place(Scale part, Point p) {
    float x = std::clamp(p.x, -kHalfWidth, kHalfWidth), y = std::clamp(p.y, -kHalfHeight, kHalfHeight);
    return {x + (p.x - x) * part.x, y + (p.y - y) * part.y};
}

Point place_in_top_bar(Scale part, Point p) { return {p.x * part.x, kHalfHeight - (kHalfHeight - p.y) * part.y}; }

float picture_aspect(float opened, float width, float height) {
    if (!(width > 0) || !(height > 0)) return kGameAspect;
    float t = std::clamp(opened, 0.0f, 1.0f);
    t = t * t * (3 - 2 * t);
    return kGameAspect * std::pow(width / height / kGameAspect, t);
}

}
