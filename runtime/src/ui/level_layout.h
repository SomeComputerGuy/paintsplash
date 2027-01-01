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
    Rect card, body;
    size_t which = 0;

    template <class T> const T& of(const std::vector<T>& all) const { return all[all.size() > 1 ? which : 0]; }
};
struct Piece {
    const char* room;
    int sheet;
    bool drawn, front;
    float low = -1e9f, high = 1e9f;
    Rect in;
    std::vector<int> spots;

    bool whole() const { return low < -1e8f; }
    bool detail() const { return low > 1e5f; }
    bool holds(float x, float y, float z) const { return y >= low && y <= high && (!in.w || in.contains(x, z)); }
};
struct Join {
    const char *from, *to;
};
// every `when` as in level_map.cpp (rules), empty = always
struct Sign {
    enum Arrow { Both, Out, In };
    const char* text;
    int piece;
    Points at;
    const char *exit, *when;
    Arrow arrow;

    bool number() const { return text[0] <= '9'; }
};
constexpr int kNumber = 1000;
struct Name {
    int piece;
    Points at;
    const char *file, *label;
    int line;  // -1: the whole text, kNumber + n: the room's number in it plus n
    const char* when;
    float wide = 0;  // the most it may take, in units of the room; 0: its paper
};
struct Text {
    int piece;
    Points at;
    const char *text, *when;
};
struct Count {
    int piece;
    Points at;
    std::vector<int> spots;
    const char* when;
};
struct Shape {
    enum Style { Under, Over, Dashed, Bar };
    int piece;
    Style style;
    bool edge;
    uint32_t fill;
    const char* when;
    std::vector<Points> points;
};
struct Way {
    int piece, to;
    Line line;
    float wide;
    const char* when;
    std::vector<Points> points;
};
constexpr char kAnyStar = '*';
struct Icon {
    int piece;
    Points at;
    char kind, colour;
    const char* when;
    Points from = {};  // the place of the game's own sign that it stands for
};
struct Change {
    int flag;
    const char* when;
    float x, z;
};
struct Level {
    const char* course;
    std::vector<const char*> order;
    std::vector<Page> pages;
    std::vector<const char*> papers;
    std::vector<Piece> pieces;
    std::vector<Join> joins;
    std::vector<Sign> signs;
    std::vector<Name> names;
    std::vector<Text> texts;
    std::vector<Count> counts;
    std::vector<Shape> shapes;
    std::vector<Way> ways;
    std::vector<Icon> icons;
    std::vector<Change> changes;
};
const Level* find(const std::string& course);
// the page that fills w x h best; where the designed page leaves much of it empty, its rooms and a card of Mario's room share the space
Page place(const Level& level, float w, float h);
Page moved(Page page, float scale, float x, float y);

}  // namespace ui::level_layout
