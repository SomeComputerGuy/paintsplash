#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <set>
#include <string>
#include <vector>

#include "../level.h"
#include "level_layout.h"
#include "level_map.h"
#include "raster.h"

namespace ui::level_plan {

constexpr float kNowhere = -1000, kLeast = -std::numeric_limits<float>::max(), kMost = std::numeric_limits<float>::max();
constexpr uint32_t kPaper = 0xE6D9B4, kCardPaper = 0xF8EED2, kPath = 0x826446;
constexpr int kSteps = 9;
using Tones = std::array<uint32_t, 3>;

inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
uint32_t mix(uint32_t a, uint32_t b, float t);

class State {
public:
    bool poll() {
        uint8_t was[level::kStateSize];
        std::copy(std::begin(raw_), std::end(raw_), was);
        const bool named = level::state(raw_);
        const auto same = [&](size_t from, size_t to) { return std::equal(was + from, was + to, raw_ + from); };
        bool still = same(0, level::kPlacedAt) && same(level::kCountAt, level::kPeopleAt) && same(level::kScoresAt, level::kStateSize);
        for (size_t at = level::kPeopleAt; still && at < level::kScoresAt; at += level::kPerson) still = same(at, at + level::kPerson - 12);
        changes_ += !still;
        return named;
    }
    unsigned changes() const { return changes_; }
    std::string map() const { return text(0, level::kMapName); }
    bool placed() const { return raw_[level::kPlacedAt] != 0; }
    bool elsewhere() const { return raw_[level::kElsewhereAt] != 0; }
    float x() const { return real(level::kPositionAt); }
    float y() const { return real(level::kPositionAt + 4); }
    float z() const { return real(level::kPositionAt + 8); }
    bool flag(int n) const;
    int value(int n) const;
    bool holds(const level_map::When& when) const;
    int people() const { return (int)number(level::kCountAt); }
    std::string person(int i) const { return text(level::kPeopleAt + i * level::kPerson, level::kPerson - 12); }
    float person_at(int i, int axis) const { return real(level::kPeopleAt + (i + 1) * level::kPerson - 12 + 4 * axis); }

private:
    std::string text(size_t at, size_t room) const;
    uint32_t number(size_t at) const;
    float real(size_t at) const;
    uint8_t raw_[level::kStateSize] = {};
    unsigned changes_ = 0;
};

struct Room {
    const level_map::Room* map = nullptr;
    int index = 0, standing = 0;
    float lo[3], hi[3];
    std::vector<float> floor;
    std::vector<level_map::AreaKind> kinds;
    std::vector<level_layout::Points> cuts;

    int ground(const State& now) const;
    void stand(int which);
    bool known() const;
    bool near(float x, float z) const;
};

class Storeys {
public:
    enum Fate : uint8_t { Own, High, Over, Other };
    static constexpr float kSlack = 1;
    explicit Storeys(const Room& room);
    const std::vector<float>& cuts() const { return cuts_; }
    void top(double (&size)[level_map::DeepSand + 1]) const;
    int storey(float x, float y, float z, int was, float slack) const;
    float height(float x, float y, float z) const;
    std::vector<uint8_t> fate(int storey) const;
    // the connected piece of walkable ground at a place, -1: none
    int part(float x, float y, float z) const;
    // 1: piece `to` is a floor over piece `from`, -1: under it, 0: neither. Slopes and terraces are one piece or lie side by side
    int floor(int from, int to) const { return over_.count({from, to}) ? 1 : over_.count({to, from}) ? -1 : 0; }

private:
    int next(int cell, int entry) const;
    int under(float x, float y, float z, float drop = kMost) const;
    // for each face one face of its piece: what is `used` and lies side by side with steps lower than `step`
    template <class Used> std::vector<int> joined(float step, const Used& used) const;
    void connect();
    void divide();

    std::vector<level_map::AreaKind> kinds_;
    float x0_ = 0, z0_ = 0;
    int w_ = 0, d_ = 0;
    std::vector<int> first_, face_, part_;
    std::set<std::pair<int, int>> over_;
    std::vector<float> high_, base_, cuts_;
};

Rect extent(const Room& room, const level_layout::Piece& piece);
level_map::AreaKind usual(const double (&size)[level_map::DeepSand + 1]);
std::array<ImagePtr, 4> edges(uint32_t paper, float w, float h, float wide);

struct Sprite {
    ImagePtr image;
    int x = 0, y = 0;
};
// the ground of a room on a page of w x h, nothing else
Sprite lay(const Room& room, const level_layout::Piece& piece, const level_layout::Place& place, int w, int h, int area, level_map::AreaKind usual, float unit, const Storeys* storeys = nullptr, int storey = 0);

// a light edge around pictures that lie on the page, without what is hidden by themselves and by later ones
class Rim {
public:
    Rim(int x, int y, int w, int h) : x_(x), y_(y), w_(w), h_(h), cover_((size_t)w * h) {}
    void around(const Sprite& s, float wide);
    void under(const Sprite& s);
    ImagePtr take(uint32_t rgb) const;

private:
    int x_, y_, w_, h_;
    std::vector<uint8_t> cover_;
};

constexpr uint32_t kSpikes = 0x8C857C;
constexpr float kHead = 28;  // of the arrow of a Fall, in units
uint32_t colour(uint32_t fill, int area);
inline bool above(level_layout::Line l) { return l == level_layout::Dots || l == level_layout::Fall; }
void polygon(Raster& to, const level_layout::Points& points, uint32_t fill, int area, float unit);
void bar(Raster& to, level_layout::Points points, float unit);
// `apart`: a picture that is so much larger has its dashes and dots at the same places of the map; where dots would lie far apart more come between them
void dashes(Raster& to, const level_layout::Points& points, float unit, float apart = 1);
void line(Raster& to, const level_layout::Points& way, level_layout::Line kind, float wide, int area, float unit, float apart = 1);

}  // namespace ui::level_plan
