#include "card_layout.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace card_layout {
namespace {
constexpr float kTableHalfHeight = 240 * 1.04f, kTableBelow = 8;
constexpr float kLargestCard = 1.54f, kCardStep = 159.72f, kHalfCard = 82.36f, kRowEdge = 500, kBeside = 16;

Scale room(float width, float height) {
    if (!(width > 0) || !(height > 0)) return {};
    float k = width / height / kGameAspect;
    return {std::max(k, 1.0f), std::max(1.0f / k, 1.0f)};
}

float keep_to_edge(float part, float half, float p) { return p == 0 ? 0 : std::copysign(half - (half - std::fabs(p)) * part, p); }

constexpr float kFrameWidth = 1128, kFrameHeight = 608, kPicture = 255;
constexpr float kFrameLeft = kHalfWidth - kFrameWidth / 2, kFrameTop = kHalfHeight - kFrameHeight / 2;
constexpr int kMostDashes = 47;
constexpr uint8_t kUpperGaps[] = {12, 27, 42, 58, 74, 89, 105, 121, 137, 153, 168, 183, 198, 212, 227, 241};
constexpr uint8_t kLowerGaps[] = {14, 29, 44, 60, 77, 93, 109, 126, 143, 159, 176, 192, 208, 223, 239};
constexpr uint8_t kLeftGaps[] = {25, 50, 76, 102, 128, 155, 182, 209, 235};
constexpr uint8_t kRightGaps[] = {20, 42, 65, 88, 111, 136, 160, 185, 210, 234};
constexpr uint8_t kUpperDepth = 14, kLowerDepth = 13, kLeftDepth = 7, kRightDepth = 7;
static_assert(4 + 2 * kMostDashes + (int)std::max(std::size(kUpperGaps) + std::size(kLowerGaps), std::size(kLeftGaps) + std::size(kRightGaps)) - 2 <= kMostPieces);

struct Span {
    float at;
    uint8_t from, to;
};

std::vector<Span> dashes(std::span<const uint8_t> gaps, float unit, float extra) {
    const int have = (int)gaps.size() - 1;
    const float length = (gaps.back() - gaps.front()) * unit;
    const int count = std::min((int)std::lround(have * (length + extra) / length), kMostDashes);
    float used = 0;
    for (int i = 0; i < count; i++) used += (gaps[i % have + 1] - gaps[i % have]) * unit;
    const float spread = (length + extra - used) / count;
    std::vector<Span> spans;
    float at = gaps.front() * unit + spread / 2;
    for (int i = 0; i < count; i++) {
        spans.push_back({at, gaps[i % have], gaps[i % have + 1]});
        at += (gaps[i % have + 1] - gaps[i % have]) * unit + spread;
    }
    return spans;
}
}

Scale part(float width, float height) {
    Scale r = room(width, height);
    return {1 / r.x, 1 / r.y};
}

Scale window(Scale part, float largest) {
    const float size = std::min(1 / part.y, largest);
    return {size * part.x, size * part.y};
}

Scale card(View view, float width, float height) {
    Scale r = room(width, height);
    float size = view == View::Menu ? std::min(r.y, kLargestCard) : 1;
    return {size / r.x, size / r.y};
}

Row row(float size, float part) {
    const float step = kCardStep * size * part, edge = std::min(kHalfWidth - (kHalfWidth - kRowEdge) * part, kHalfWidth - kBeside - kHalfCard * size);
    if (part == 1) return {step, edge, 1 + (int)(2 * edge / step)};
    const int beside = (int)(edge / step);  // of a wide row one card stays in the middle
    return {step, std::min(edge, beside * step + (kRowEdge - 3 * kCardStep) * part), 1 + 2 * beside};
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

Point below_top_bar(Scale part, Point p) { return {place(part, p).x, place_in_top_bar(part, p).y}; }

// a pane near a side keeps its distance to it, the tabs between the corners share the room, the rest stays in the middle
float across(float part, float x, bool tab) {
    constexpr float kSide = 440, kMiddleTab = 19, kThirdOfTabs = 525;
    const float more = kHalfWidth * (1 - part);
    return x * part + (std::fabs(x) > kSide ? std::copysign(more, x) : tab ? more * (x - kMiddleTab) / kThirdOfTabs : 0);
}

Point keep_to_edges(Scale part, Point p) { return {keep_to_edge(part.x, kHalfWidth, p.x), keep_to_edge(part.y, kHalfHeight, p.y)}; }

Scale table(Scale card, Point& centre) {
    const float half = kTableHalfHeight * card.y, upper = centre.y + half;
    const float grow = std::max(1 / card.x, (upper + kHalfHeight + kTableBelow) / (2 * half));
    if (grow <= 1) return card;
    centre.y = upper - half * grow;
    return {card.x * grow, card.y * grow};
}

Point touch_border(Scale part, Point p) {
    auto line = [](float part, float half, float width, float p) {
        if (std::fabs(p) < 1 || std::fabs(p) > half - 1) return p;
        return std::copysign(half - width * part, p);
    };
    return {line(part.x, kHalfWidth, 112, p.x), line(part.y, kHalfHeight, 96, p.y)};
}

std::vector<Piece> dashed_frame(Scale part) {
    const float unitX = kFrameWidth / kPicture, unitY = kFrameHeight / kPicture;
    const float extraX = 2 * kHalfWidth / part.x - 2 * kHalfWidth, extraY = 2 * kHalfHeight / part.y - 2 * kHalfHeight;
    std::vector<Piece> pieces;
    auto add = [&](float x, float y, uint8_t u0, uint8_t u1, uint8_t v0, uint8_t v1) {
        const float left = -kHalfWidth + (kFrameLeft + x) * part.x, top = kHalfHeight - (kFrameTop + y) * part.y;
        const float right = left + (u1 - u0) * unitX * part.x, low = top - (v1 - v0) * unitY * part.y;
        pieces.push_back({{{{left, low}, u0, v1}, {{right, low}, u1, v1}, {{right, top}, u1, v0}, {{left, top}, u0, v0}}});
    };
    const uint8_t end = (uint8_t)kPicture, right = end - kRightDepth, low = end - kLowerDepth;
    auto far_x = [&](uint8_t u) { return u * unitX + extraX; };
    auto far_y = [&](uint8_t v) { return v * unitY + extraY; };
    const uint8_t upperEnd = std::end(kUpperGaps)[-1], lowerEnd = std::end(kLowerGaps)[-1], leftEnd = std::end(kLeftGaps)[-1],
                  rightEnd = std::end(kRightGaps)[-1];
    add(0, 0, 0, kUpperGaps[0], 0, kLeftGaps[0]);
    add(far_x(upperEnd), 0, upperEnd, end, 0, kRightGaps[0]);
    add(0, far_y(leftEnd), 0, kLowerGaps[0], leftEnd, end);
    add(far_x(lowerEnd), far_y(rightEnd), lowerEnd, end, rightEnd, end);
    for (const Span& s : dashes(kUpperGaps, unitX, extraX)) add(s.at, 0, s.from, s.to, 0, kUpperDepth);
    for (const Span& s : dashes(kLowerGaps, unitX, extraX)) add(s.at, far_y(low), s.from, s.to, low, end);
    for (const Span& s : dashes(kLeftGaps, unitY, extraY)) add(0, s.at, 0, kLeftDepth, s.from, s.to);
    for (const Span& s : dashes(kRightGaps, unitY, extraY)) add(far_x(right), s.at, right, end, s.from, s.to);
    return pieces;
}

float extra_height(Scale part) { return 2 * kHalfHeight * (1 / part.y - 1); }
float extra_side(Scale part) { return kHalfWidth * (1 / part.x - 1); }

// a sheet with round corners gets longer between them
std::vector<Piece> three_slices(float half, float half_height, float side, uint8_t cap, uint8_t top) {
    const uint8_t end = (uint8_t)kPicture;
    const float corner = 2 * half * cap / kPicture, left = -half - side, right = half + side;
    std::vector<Piece> pieces;
    auto add = [&](float x0, float x1, uint8_t u0, uint8_t u1) {
        pieces.push_back({{{{x0, -half_height}, u0, end}, {{x1, -half_height}, u1, end}, {{x1, half_height}, u1, top}, {{x0, half_height}, u0, top}}});
    };
    add(left, left + corner, 0, cap);
    add(left + corner, right - corner, cap, end - cap);
    add(right - corner, right, end - cap, end);
    return pieces;
}

// the pattern of a page goes on at both sides: strips from further in, a whole number of its repeats away
std::vector<Piece> wide_picture(float side, int pattern, float size) {
    constexpr float kUnit = 2 * kHalfWidth / kPicture;
    const int end = (int)kPicture, more = (int)std::ceil(side / kUnit);
    std::vector<Piece> pieces;
    auto add = [&](float x, int from, int to) {
        const float left = x * size, right = (x + (to - from) * kUnit) * size;
        pieces.push_back({{{{left, -kHalfHeight}, (uint8_t)from, 255}, {{right, -kHalfHeight}, (uint8_t)to, 255}, {{right, kHalfHeight}, (uint8_t)to, 0}, {{left, kHalfHeight}, (uint8_t)from, 0}}});
    };
    add(-kHalfWidth, 0, end);
    for (int done = 0; done < more; done += pattern) {
        const int part = std::min(pattern, more - done);
        add(-kHalfWidth - (done + part) * kUnit, pattern - part, pattern);
        add(kHalfWidth + done * kUnit, end - pattern, end - pattern + part);
    }
    return pieces;
}

float drop(Gaps gaps, float extra, float y) {
    float share = 0;
    for (const Gap& g : gaps)
        if (y < g.y) share += g.share;
    return share * extra;
}

std::vector<Piece> tall_picture(Gaps gaps, float extra, Sheet sheet) {
    const float unit = sheet.unit(), half = sheet.half_width;
    std::vector<Piece> pieces;
    float at = sheet.half_height;
    auto add = [&](int from, int to, float height) {
        pieces.push_back({{{{-half, at - height}, 0, (uint8_t)to}, {{half, at - height}, 255, (uint8_t)to},
                           {{half, at}, 255, (uint8_t)from}, {{-half, at}, 0, (uint8_t)from}}});
        at -= height;
    };
    auto row = [&](float y) { return (int)std::lround((sheet.half_height - y) / unit); };
    int from = 0;
    for (const Gap& g : gaps) {
        const int to = row(g.y), plain = row(g.plain);
        add(from, to, (to - from) * unit);
        from = to;
        const float height = extra * g.share, period = sheet.pattern * unit / sheet.periods;
        if (height < 1) continue;
        const int rows = (int)std::lround(std::max(1.0f, std::round(height / period)) * sheet.pattern / sheet.periods);
        for (int done = 0, v = plain + ((to - plain) % sheet.pattern + sheet.pattern) % sheet.pattern; done < rows; v = plain) {
            const int part = std::min(plain + sheet.pattern - v, rows - done);
            add(v, v + part, height * part / rows);
            done += part;
        }
    }
    add(from, (int)kPicture, at + sheet.half_height + extra);
    return pieces;
}

float picture_aspect(float opened, float width, float height) {
    if (!(width > 0) || !(height > 0)) return kGameAspect;
    float t = std::clamp(opened, 0.0f, 1.0f);
    t = t * t * (3 - 2 * t);
    return kGameAspect * std::pow(width / height / kGameAspect, t);
}

float shown_aspect(float made, bool whole, float width, float height) {
    return made > 0 && whole && width > 0 && height > 0 ? width / height : made;
}

bool made_for(float made, bool whole, float width, float height) {
    return !(made > 0) || !whole || !(width > 0) || !(height > 0) || std::fabs(made * height / width - 1) < 0.002f;
}

}
