#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "../android/level_map.h"
#include "../level.h"
#include "level_layout.h"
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

    int ground(const State& now) const;
    void stand(int which);
    bool known() const;
    bool near(float x, float z) const;
};

struct Plan;

class Storeys {
public:
    enum Fate : uint8_t { Own, High, Over, Other };
    static constexpr float kSlack = 1;
    explicit Storeys(const Room& room);
    const std::vector<float>& cuts() const { return cuts_; }
    void top(double (&size)[level_map::DeepSand + 1]) const;
    int storey(float x, float y, float z, int was, float slack) const;
    float height(float x, float y, float z) const;
    bool hides(const Plan& plan, float x, float y, float z) const;
    std::vector<uint8_t> fate(int storey) const;

private:
    int next(int cell, int entry) const;
    int under(float x, float y, float z) const;
    void divide();

    std::vector<level_map::AreaKind> kinds_;
    float x0_ = 0, z0_ = 0;
    int w_ = 0, d_ = 0;
    std::vector<int> first_, face_;
    std::vector<float> high_, base_, cuts_;
};

struct Plan {
    const Room* of = nullptr;
    ImagePtr image;
    std::array<ImagePtr, 4> edges;
    std::vector<uint8_t> fate;
    int storey = 0;
    float scale = 1, x = 0, z = 0;

    float px(float world_x) const { return (world_x - x) * scale; }
    float py(float world_z) const { return (world_z - z) * scale; }
};

Rect extent(const Room& room);
level_map::AreaKind usual(const double (&size)[level_map::DeepSand + 1]);
Plan room_plan(const Room& room, const Storeys& storeys, int storey, int area, level_map::AreaKind usual, float w, float h, float unit);
std::array<ImagePtr, 4> edges(const Raster& back, float x, float y, float w, float h, float wide);

void lay(Raster& to, const Room& room, const level_layout::Piece& piece, const level_layout::Place& place, int area, level_map::AreaKind usual, float unit, bool present);
inline bool above(level_layout::Line l) { return l == level_layout::Dots || l == level_layout::Fall; }
void polygon(Raster& to, const level_layout::Points& points, uint32_t fill, int area, float unit);
void line(Raster& to, const level_layout::Points& way, level_layout::Line kind, float wide, int area, float unit);

}  // namespace ui::level_plan
