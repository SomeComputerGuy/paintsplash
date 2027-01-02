#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "level_room.h"

namespace level_map {
enum Kind : uint8_t { Spot, Exit, Star, Thing, Save, Bonus, Hiding, Standing, Door, Site, Find, Landing };
struct Rule {
    int32_t what, least, most;
};
using When = std::vector<std::vector<Rule>>;
struct Mark {
    Kind kind;
    char colour;
    int32_t flag;
    float at[3], angle;
    When when;
    std::string exit, to;
};
struct Person {
    std::string name;
    char kind;
    When when;
};
struct Healing {
    std::string person;
    float at[3];
    When when;
};
struct Toad {
    char kind;
    int32_t many;
    When when;
};
constexpr int32_t kScore = 60000, kRescue = 70000, kVersion = 80000;
struct Ground {
    float lo[3] = {}, hi[3] = {};
    std::vector<float> floor;
    std::vector<AreaKind> kinds;
};
struct Solid {
    std::vector<float> floor;
    When when;
};
struct Room : Ground {
    std::string id;
    bool side = false;
    std::vector<Mark> marks;
    std::vector<Person> people;
    std::vector<Healing> healing;
    std::vector<int32_t> signs;
    std::vector<Solid> solids;
    std::vector<When> changes;
    std::vector<Ground> changed;
};
struct Map {
    std::string name;
    std::vector<Room> rooms;
    int32_t bigStar = -1;
    std::vector<Toad> toads;
    std::vector<int32_t> cards;
    std::vector<When> asked;
};
bool load(const std::string& gameDir, const std::string& language, const std::string& course, const std::vector<std::string>& asked, Map& out);
int32_t visited(const std::string& course);  // the flag that the level has been entered in this game, the same in every copy
std::string words(const std::string& gameDir, const std::string& language, const std::string& file, const std::string& label);
}
