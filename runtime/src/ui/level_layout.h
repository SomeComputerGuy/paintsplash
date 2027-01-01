#pragma once
#include <array>
#include <string>
#include <vector>

#include "canvas.h"

namespace ui::level_layout {

// x and z in units of the room of a piece; `at` with one entry for all pages or one for each
using Points = std::vector<std::array<float, 2>>;
enum Line { Path, Stairs, Tube, Dots, Fall };
enum Fill : uint32_t { kGround = 1, kPathway, kWater, kPaper };

struct Number {
    const char* room;
    Points at;
};
struct Place {
    float scale, x, z;
};
struct Sheet {
    Rect paper;
    float dot;
};
struct Page {
    float w, h;
    std::vector<Place> places;
    std::vector<Sheet> sheets;
    Rect card;
    size_t which = 0;

    template <class T> const T& of(const std::vector<T>& all) const { return all[all.size() > 1 ? which : 0]; }
};
struct Piece {
    const char* room;
    int sheet;
    float low = -1e9f, high = 1e9f;
    bool drawn = true;
    std::vector<int> spots;
    Rect in;
    bool front = false;

    bool whole() const { return low < -1e8f; }
    bool detail() const { return low > 1e5f; }
    bool holds(float x, float y, float z) const { return y >= low && y <= high && (!in.w || in.contains(x, z)); }
};
struct Join {
    enum Style { Seam, Passage, Apart };
    const char *from, *to, *sign;
    Style style;
    std::vector<Points> via = {{}};
    Line line = Path;
    float wide = 8.5f;
};
struct Letter {
    const char* sign;
    int piece;
    std::array<float, 3> at;
};
struct Name {
    int piece;
    Points at;
    const char *file, *label;
    int line, rows;
    bool level;
};
struct Text {
    int piece;
    Points at;
    const char* text;
};
struct Count {
    int piece;
    Points at;
    std::vector<int> spots;
};
struct Shape {
    enum Style { Under, Over, Dotted, Patch };
    int piece;
    Style style;
    bool close;
    uint32_t fill;
    const char* when;
    Points points;
};
struct Way {
    int piece;
    Line line;
    float wide;
    const char* when;
    Points points;
};
constexpr char kStarAtSea = '*', kSaveBlock = 'P', kCutButton = 'Y';
struct Icon {
    int piece;
    float x, z;
    char kind;
    const char* when;
    bool level = true;  // false: on the card only
};
struct Level {
    const char* course;
    bool barred;
    std::vector<Number> order;
    std::vector<Page> pages;
    std::vector<Piece> pieces;
    std::vector<Join> joins;
    std::vector<Letter> letters;
    std::vector<Name> names;
    std::vector<Text> texts;
    std::vector<Count> counts;
    std::vector<Shape> shapes;
    std::vector<Way> ways;
    std::vector<Icon> icons;
};
const Level* find(const std::string& course);
Page place(const Level& level, float w, float h);

}  // namespace ui::level_layout
