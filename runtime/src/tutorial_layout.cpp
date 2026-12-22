#include "tutorial_layout.h"

#include <algorithm>

namespace tutorial_layout {
namespace {
using card_layout::Corner;
using card_layout::Piece;
using card_layout::Point;
using card_layout::Scale;

constexpr float kHalfWidth = 660, kPicture = 255, kLargestTeeth = 1.5f;
constexpr uint8_t kPlainPaper = 100;

struct Hole {
    char tutorial;
    std::string_view shape;
    float height, middle;
    uint8_t left, right, top, bottom;
    Point place;
};

constexpr Hole kHoles[] = {
    {'0', "TutSel1", 740, 10, 98, 156, 40, 151, {0, 120}},   {'1', "TutSetOK", 740, 0, 75, 179, 48, 152, {0, 120}},
    {'2', "TutPaint", 740, 10, 98, 156, 72, 186, {0, 0}},    {'3', "TutPaintOK", 740, 10, 69, 187, 176, 253, {0, -245}},
    {'4', "TutPaintOK", 740, 10, 98, 156, 121, 234, {0, -136}}, {'5', "TutSlot", 740, 0, 79, 176, 0, 62, {0, 286}}};

struct Line {
    uint8_t picture;
    float at;
};
using Lines = std::vector<Line>;

float across(uint8_t u) { return kHalfWidth * (2 * u / kPicture - 1); }

struct Rows {
    float height, middle = 0;

    float at(uint8_t v) const { return middle + height * (0.5f - v / kPicture); }
    Line about(uint8_t v, float place, float size) const { return {v, place + (at(v) - place) * size - middle}; }
};

Lines hole_columns(uint8_t left, uint8_t right, Point place, Scale part) {
    return {{left, place.x + (across(left) - place.x) * part.x}, {right, place.x + (across(right) - place.x) * part.x}};
}

std::vector<Piece> grid(Lines columns, Lines rows, float height, uint8_t top = 0) {
    columns.insert(columns.begin(), {0, -kHalfWidth});
    columns.push_back({(uint8_t)kPicture, kHalfWidth});
    rows.insert(rows.begin(), {top, height / 2});
    rows.push_back({(uint8_t)kPicture, -height / 2});
    std::vector<Piece> made;
    for (size_t r = 1; r < rows.size(); r++)
        for (size_t c = 1; c < columns.size() && rows[r - 1].at > rows[r].at; c++) {
            auto corner = [](Line x, Line y) { return Corner{{x.at, y.at}, x.picture, y.picture}; };
            const Line left = columns[c - 1], right = columns[c], upper = rows[r - 1], lower = rows[r];
            made.push_back({{corner(left, lower), corner(right, lower), corner(right, upper), corner(left, upper)}});
        }
    return made;
}

std::vector<Piece> teeth(uint8_t top, uint8_t bottom, Scale part, const Hole* cap) {
    const Rows y{512};
    const float size = std::min(part.y / part.x, kLargestTeeth), centre = (y.at(top) + y.at(bottom)) / 2;
    Lines columns, rows{y.about(top, centre, size), y.about(bottom, centre, size)};
    if (cap) {
        columns = hole_columns(cap->left, cap->right, cap->place, part);
        rows.push_back(y.about(225, -y.height / 2, part.y));
    }
    return grid(columns, rows, y.height);
}

std::vector<Piece> card_row(Scale part) {
    const Rows y{720};
    const float place = -171;
    Lines columns;
    for (uint8_t u : {1, 24, 231, 253}) columns.push_back({u, card_layout::keep_to_edges(part, {across(u), 0}).x});
    return grid(columns, {y.about(120, place, part.y), y.about(254, place, part.y)}, y.height);
}
}

std::vector<Piece> pieces(char tutorial, std::string_view shape, Scale part) {
    if (shape.starts_with("TutIn")) return teeth(140, 198, part, nullptr);
    if (shape.starts_with("TutSel0")) return card_row(part);
    for (const Hole& h : kHoles) {
        if (h.tutorial != tutorial) continue;
        if (shape.starts_with("TutOut")) return teeth(25, 82, part, tutorial == '1' ? &h : nullptr);
        if (!shape.starts_with(h.shape)) continue;
        const Rows y{h.height, h.middle};
        const Line top = y.about(h.top, h.place.y, part.y);
        Lines rows{top, y.about(h.bottom, h.place.y, part.y)};
        if (h.top) return grid(hole_columns(h.left, h.right, h.place, part), rows, h.height);
        rows.insert(rows.begin(), {kPlainPaper, top.at});
        return grid(hole_columns(h.left, h.right, h.place, part), rows, h.height, kPlainPaper + 50);
    }
    return {};
}

}
