#include "stick_pointer.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "../input.h"

namespace desktop {
namespace {

using Point = StickPointer::Point;
using Line = StickPointer::Line;

constexpr uint64_t kHide = 10000, kSettle = 250;
constexpr float kDead = 0.15f, kFast = 0.75f, kSlow = 0.4f, kAspect = 16 / 9.0f, kPadFrom = 0.12f, kPadTo = 0.36f, kPadTime = 400;
constexpr float kReach = 70, kTurnFrom = 42, kTurnTo = 49, kWidth = 1280, kHeight = 720, kAgrees = 0.5f, kCorner = 30, kOnLine = 3, kBackward = 64;

float far(const Point& a, const Point& b) { return std::hypot((a[0] - b[0]) * kWidth, (a[1] - b[1]) * kHeight); }

float length(const Line& w, size_t i) { return i + 3 < w.size() ? std::hypot((w[i + 2] - w[i]) * kWidth, (w[i + 3] - w[i + 1]) * kHeight) : 0; }

size_t piece(const Line& way, float at) {
    size_t i = 0;
    for (float end = length(way, 0); i + 4 < way.size() && at >= end - 0.01f; end += length(way, i)) i += 2;
    return i;
}

float before(const Line& way, size_t piece) {
    float sum = 0;
    for (size_t i = 0; i < piece; i += 2) sum += length(way, i);
    return sum;
}

float along(const Line& way, size_t i, float x, float y) {
    const float l = length(way, i);
    return l > 0 ? ((way[i + 2] - way[i]) * kWidth * x + (way[i + 3] - way[i + 1]) * kHeight * y) / l : 0;
}

float until_corner(const Line& way, float at) {
    const size_t i = piece(way, at);
    return std::max(0.0f, before(way, i) + length(way, i) - at);
}

float fit(const Line& way, float at, float x, float y) {
    const size_t i = piece(way, at);
    const float fits = along(way, i, x, y), rest = until_corner(way, at);
    return rest > 0 ? rest < kCorner ? std::max(fits, along(way, i + 2, x, y)) : fits : 0;
}

Point point(const Line& way, float at) {
    const size_t i = piece(way, at);
    const float l = length(way, i);
    if (l <= 0) return {way[i], way[i + 1]};
    const float k = std::min(1.0f, (at - before(way, i)) / l);
    return {way[i] + (way[i + 2] - way[i]) * k, way[i + 1] + (way[i + 3] - way[i + 1]) * k};
}

}  // namespace

bool StickPointer::moves(float x, float y) { return std::hypot(x, y) > kDead; }

void StickPointer::set_line(bool on, std::optional<Point> start) {
    line = on;
    over_ = !on;
    starts_ = on && start;
    start_ = start;
    if (starts_) at = *start;
}

void StickPointer::home(std::optional<Point> start, Line ahead, Line back) {
    home_ = start;
    ways_[0] = std::move(ahead);
    ways_[1] = std::move(back);
    starts_ |= line && shows_start && start;
}

void StickPointer::step(uint64_t now, float x, float y, bool finger, bool walking) {
    float dt = (float)std::min<uint64_t>(now - last_, 50) / 1000;
    last_ = now;
    const bool moving = moves(x, y);
    if (over_ || (walking && !down && !moving && !line)) visible = false;
    over_ = false;
    if (starts_ || (line && finger)) visible = true;
    if (moving && !visible) {
        visible = true;
        dt = 0;
    }
    if (moving) used_ = now;
    else pad_x_ = pad_y_ = 0;
    if (visible && !down && !line && now - used_ > kHide) visible = false;
    if (!finger) swallow_ = false;
    pressed_ = visible && finger && (pressed_ || !finger_was_);
    if (pressed_) swallow_ = true;
    finger_was_ = finger;
    const bool held = line && home_;
    down = pressed_ && (down || !held || (moving && begins(x, -y)));
    if (held && !down) {
        at = *home_;
        way_.clear();
        return;
    }
    if (held) cut(moving ? speed(now, x, y) * dt * kWidth : 0, x, -y);
    else if (visible && moving && !line) move(speed(now, x, y) * dt, x, y);
}

bool StickPointer::begins(float x, float y) {
    const float len = std::hypot(x, y);
    float least = kAgrees;
    way_.clear();
    for (int i = 0; i < 2; i++) {
        if (ways_[i].empty()) continue;
        const float from = i ? length(ways_[i], 0) : 0, fits = fit(ways_[i], from, x / len, y / len);
        if (fits <= least) continue;
        least = fits;
        way_ = ways_[i];
        gone_ = i ? from + kBackward : 0;
        settled_ = i ? last_ + kSettle : 0;
    }
    return !way_.empty();
}

void StickPointer::cut(float left, float x, float y) {
    const float len = std::max(kDead, std::hypot(x, y));
    x /= len;
    y /= len;
    if (!way_.empty()) follow();
    if (way_.empty()) {
        way_ = ways_[0];
        gone_ = 0;
    }
    if (way_.empty()) return;
    float to = gone_;
    while (left > 0 && fit(way_, to, x, y) > kAgrees) {
        const float step = std::min(left, until_corner(way_, to));
        to += step;
        left -= step;
    }
    while (start_ && far(point(way_, to), *start_) > kTurnFrom && far(point(way_, to), *start_) < kTurnTo && until_corner(way_, to) > 0) to += 1;
    if (far(point(way_, to), *home_) <= kReach) gone_ = to;
    at = point(way_, gone_);
}

void StickPointer::follow() {
    float begin = 0;
    for (size_t i = 0; i + 3 < way_.size(); begin += length(way_, i), i += 2) {
        const float on = begin + std::clamp(along(way_, i, ((*home_)[0] - way_[i]) * kWidth, ((*home_)[1] - way_[i + 1]) * kHeight), 0.0f, length(way_, i));
        if (std::fabs(on - gone_) > 2 * kReach || far(point(way_, on), *home_) > kOnLine) continue;
        if (on > gone_ + kCorner) gone_ = on;
        return;
    }
    if (last_ >= settled_) way_.clear();
}

float StickPointer::speed(uint64_t now, float x, float y) {
    if (pad) {
        if (x != pad_x_ || y != pad_y_) pad_since_ = now;
        pad_x_ = x;
        pad_y_ = y;
        return kPadFrom + (kPadTo - kPadFrom) * std::min(1.0f, (float)(now - pad_since_) / kPadTime);
    }
    const float k = (std::min(1.0f, std::hypot(x, y)) - kDead) / (1 - kDead);
    return k * k * (down ? kSlow : kFast);
}

void StickPointer::move(float step, float x, float y) {
    const float len = std::hypot(x, y);
    at = {std::clamp(at[0] + x / len * step, 0.0f, 1.0f), std::clamp(at[1] - y / len * step * kAspect, 0.0f, 1.0f)};
}

uint32_t StickPointer::buttons(uint32_t bits) {
    if (!(bits & input::kA)) swallow_ = finger_was_ = false;
    return visible || swallow_ ? bits & ~input::kA : bits;
}

}  // namespace desktop
