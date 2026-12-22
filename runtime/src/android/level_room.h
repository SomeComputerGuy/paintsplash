#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace level_map {
struct Point {
    float x, y, z;
};
struct Node {
    std::string name;
    uint32_t flags, material;
};
struct Face {
    Point p[3], normal;
    uint32_t node;
};
struct Mesh {
    std::vector<Node> nodes;
    std::vector<Face> faces;
    std::map<std::string, Point> boxes, halves;
    std::vector<Point> placed;
};
enum AreaKind : uint8_t { Floor, Obstacle, Path, Water, Grass, Stairs, Bridge, Lava, Poison, Spikes, Drop, DeepSand };
struct Area {
    Point p[3];
    AreaKind kind;
    uint32_t node;
};
std::vector<Area> walkable(const Mesh& mesh, const std::vector<Point>& marks);
void ground(const Mesh& mesh, std::vector<Area>& areas);
}
