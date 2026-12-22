#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "level_room.h"

namespace level_map {
enum Kind : uint8_t { Spot, Exit, Star, Thing };
struct Mark {
    Kind kind;
    char colour;
    int32_t flag;
    float at[3], angle;
};
struct Rule {
    int32_t what, least, most;
};
struct Person {
    std::string name;
    char kind;
    std::vector<std::vector<Rule>> when;
};
struct Healing {
    std::string person;
    float at[3];
    std::vector<std::vector<Rule>> when;
};
constexpr int32_t kScore = 60000, kRescue = 70000;
struct Ground {
    float lo[3] = {}, hi[3] = {};
    std::vector<float> floor;
    std::vector<AreaKind> kinds;
};
struct Room : Ground {
    std::string id;
    int column = 0, row = 0;
    std::vector<Mark> marks;
    std::vector<Person> people;
    std::vector<Healing> healing;
    std::vector<int32_t> signs;
    std::vector<std::vector<std::vector<Rule>>> changes;
    std::vector<Ground> changed;
};
struct Map {
    std::string name;
    std::vector<Room> rooms;
    std::vector<std::pair<int, int>> links;
    int32_t visited = -1, bigStar = -1, toadsDone = -1;
    std::vector<int32_t> toads, cards;
};
bool load(const std::string& gameDir, const std::string& language, const std::string& course, float aspect, Map& out);
std::vector<uint8_t> pack(const Map& map);
}
