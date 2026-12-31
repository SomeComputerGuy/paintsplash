#include "menu_pad.h"
#include "native_rate.h"

#include <algorithm>
#include <cmath>

namespace menu_pad {
int next(const Box* boxes, size_t n, const Box& from, Dir dir) {
    int best = -1;
    float least = 0;
    const bool sideways = dir == kLeft || dir == kRight;
    const float sign = dir == kLeft || dir == kUp ? -1.f : 1.f;
    for (size_t i = 0; i < n; i++) {
        const Box& b = boxes[i];
        const float ahead = sign * (sideways ? b.x() - from.x() : b.y() - from.y());
        const float half = (sideways ? from.x1 - from.x0 + b.x1 - b.x0 : from.y1 - from.y0 + b.y1 - b.y0) / 2;
        if (dir == kNone || ahead <= half * 0.5f) continue;
        const float gap = sideways ? std::max(b.y0 - from.y1, from.y0 - b.y1) : std::max(b.x0 - from.x1, from.x0 - b.x1);
        const float off = std::fabs(sideways ? b.y() - from.y() : b.x() - from.x());
        const float cost = std::max(ahead - half, 0.f) + 3 * std::max(gap, 0.f) + 0.3f * off;
        if (best < 0 || cost < least) best = (int)i, least = cost;
    }
    return best;
}

Dir direction(uint32_t buttons, float x, float y, Dir last) {
    if (buttons & input::kLeft) return kLeft;
    if (buttons & input::kRight) return kRight;
    if (buttons & input::kUp) return kUp;
    if (buttons & input::kDown) return kDown;
    const float need = last == kNone ? 0.5f : 0.35f, ax = std::fabs(x), ay = std::fabs(y);
    if (std::max(ax, ay) < need) return kNone;
    const bool was_sideways = last == kLeft || last == kRight, was_upright = last == kUp || last == kDown;
    const bool sideways = was_sideways ? ax * 1.3f >= ay : was_upright ? ax > ay * 1.3f : ax >= ay;
    return sideways ? x < 0 ? kLeft : kRight : y > 0 ? kUp : kDown;
}

Dir Repeat::step(Dir now) {
    if (now != last) {
        last = now;
        wait = native_rate::pictures(kFirst);
        return now;
    }
    if (now == kNone || --wait > 0) return kNone;
    wait = native_rate::pictures(kNext);
    return now;
}
}
