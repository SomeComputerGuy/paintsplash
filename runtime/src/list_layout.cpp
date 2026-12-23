#include "list_layout.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace list_layout {
namespace {
using card_layout::Gap;
using card_layout::Piece;
using card_layout::Scale;
using card_layout::Sheet;

constexpr float kBoard = 640, kRowStep = 100, kFirstRow = 200, kButtonHalf = 51, kButtonWidth = 544;
constexpr int kRows = 5, kButtonEnd = 32;
constexpr float kPicture = 255;
constexpr int kFrameUpper = 80, kFrameDot = 122, kFrameLower = 132, kFrameEnd = 174;

std::vector<Piece> longer(const Sheet& sheet, int cut, Scale part) {
    const Gap gap{sheet.at(cut), 1, sheet.at(cut - sheet.pattern)};
    return card_layout::tall_picture({&gap, 1}, extra(part), sheet);
}
}

float extra(Scale part) { return part.y < 1 ? card_layout::extra_height(part) : 0; }

float size(Scale part) { return std::clamp(1 / part.y, 1.0f, kLargest); }

float place(float list, Scale part, float y) {
    const float row = (kFirstRow + card_layout::place_in_top_bar(part, {0, list}).y - y) / kRowStep;
    const float margin = kBoard / 2 - kFirstRow + kButtonHalf * (size(part) - 1), step = (kBoard + extra(part) - 2 * margin) / (kRows - 1);
    return list + kBoard / 2 - margin - step * row;
}

std::vector<Piece> button(Scale part) {
    const float half = kButtonHalf * size(part), end = kButtonWidth * kButtonEnd / kPicture * size(part), side = kButtonWidth / 2;
    const uint8_t last = (uint8_t)kPicture, left = kButtonEnd, right = last - kButtonEnd;
    std::vector<Piece> pieces;
    auto add = [&](float x0, float x1, uint8_t u0, uint8_t u1) {
        pieces.push_back({{{{x0, -half}, u0, last}, {{x1, -half}, u1, last}, {{x1, half}, u1, 0}, {{x0, half}, u0, 0}}});
    };
    add(-side, end - side, 0, left);
    add(end - side, side - end, left, right);
    add(side - end, side, right, last);
    return pieces;
}

std::vector<Piece> shop_paper(Scale part) { return longer({}, 200, part); }

std::vector<Piece> selling_paper(Scale part) {
    std::vector<Piece> pieces = shop_paper(part);
    for (Piece& p : pieces)
        for (card_layout::Corner& c : p) c.at = card_layout::place_in_top_bar({1, part.y}, c.at);
    return pieces;
}

std::vector<Piece> shop_board(Scale part) { return longer({.half_height = kBoard / 2, .pattern = 40, .periods = 3}, 145, part); }

std::vector<Piece> gallery_paper(Scale part) { return longer({.pattern = 62}, 200, part); }

std::vector<Piece> gallery_board(Scale part) {
    const float unit = kBoard / kPicture, more = extra(part), sides = (kFrameEnd - kFrameUpper) * unit, pair = (kFrameLower - kFrameUpper) * unit;
    const int pairs = (int)std::lround(more / pair);
    const float size = (sides + more) / (sides + pairs * pair);
    std::vector<Piece> pieces;
    float at = kBoard / 2;
    auto add = [&](int from, int to, float size) {
        const float half = card_layout::kHalfWidth, low = at - (to - from) * unit * size;
        pieces.push_back({{{{-half, low}, 0, (uint8_t)to}, {{half, low}, 255, (uint8_t)to}, {{half, at}, 255, (uint8_t)from}, {{-half, at}, 0, (uint8_t)from}}});
        at = low;
    };
    add(0, kFrameUpper, 1);
    for (int i = 0; i < pairs + 2; i++) {
        if (i) add(kFrameDot, kFrameLower, size);
        if (i <= pairs / 2) add(kFrameUpper, kFrameDot, size);
        else add(kFrameLower, kFrameEnd, size);
    }
    add(kFrameEnd, (int)kPicture, 1);
    return pieces;
}

std::vector<Piece> songs_board(Scale part) {
    return longer({.half_width = 631, .half_height = 300, .pattern = 60, .periods = 60}, 160, part);
}

std::vector<Piece> cover(Scale part) { return longer({.half_width = 685, .periods = 1}, 115, part); }

std::vector<Piece> cover_edge(Scale part) { return longer({.half_width = 125, .pattern = 90}, 125, part); }

}
