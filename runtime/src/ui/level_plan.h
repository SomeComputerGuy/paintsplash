#pragma once
#include <array>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "../android/level_map.h"
#include "../level.h"
#include "raster.h"

namespace ui::level_plan {

constexpr float kNowhere = -1000, kLeast = -std::numeric_limits<float>::max(), kMost = std::numeric_limits<float>::max();
constexpr uint32_t kPaper = 0xE6D9B4, kPath = 0x826446;
constexpr int kSteps = 9;
using Tones = std::array<uint32_t, 3>;
const Tones& area_tones(int area);

inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
uint32_t mix(uint32_t a, uint32_t b, float t);

class State {
public:
    bool poll() { return level::state(raw_); }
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
    bool behind() const { return map->front >= 0; }
};

struct Plan;

class Storeys {
public:
    enum Fate : uint8_t { Own, High, Over, Other };
    static constexpr float kSlack = 1;
    explicit Storeys(const Room& room);
    const std::vector<float>& cuts() const { return cuts_; }
    int floors() const { return floors_; }
    void top(double (&size)[level_map::DeepSand + 1]) const;
    int storey(float x, float y, float z, int was, float slack) const;
    bool hides(const Plan& plan, float x, float y, float z) const;
    std::vector<uint8_t> fate(int storey) const;

private:
    int next(int cell, int entry) const;
    int under(float x, float y, float z) const;
    void divide();

    std::vector<level_map::AreaKind> kinds_;
    float x0_ = 0, z0_ = 0;
    int w_ = 0, d_ = 0, floors_ = 0;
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
    std::map<const Room*, std::array<float, 4>> corners;
    std::optional<std::array<float, 2>> beyond;

    float px(float world_x) const { return (world_x - x) * scale; }
    float py(float world_z) const { return (world_z - z) * scale; }
};

Rect extent(const Room& room);
level_map::AreaKind usual(const double (&size)[level_map::DeepSand + 1]);
Plan room_plan(const Room& room, const Storeys& storeys, int storey, int area, level_map::AreaKind usual, float w, float h, float unit);
std::array<ImagePtr, 4> edges(const Raster& back, float x, float y, float w, float h, float wide);

struct Overview {
    const std::vector<Room>& rooms;
    const std::vector<std::pair<int, int>>& links;
    int area;
    level_map::AreaKind usual;
    float w, h, unit;
    Rect cell(const Room& room) const;
};
Plan overview(const Overview& of, const Room* current, const std::set<int>& known, bool all, const ImagePtr& question);

}  // namespace ui::level_plan
