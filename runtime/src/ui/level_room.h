#pragma once
#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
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

inline bool starts_prefix(std::string_view s, std::string_view pre, char sep = '_') {
    return s.size() > pre.size() && s.starts_with(pre) && s[pre.size()] == sep;
}

template <class P>
std::vector<P> convex_hull(std::vector<P> p, float eps = 0.f) {
    if (p.size() <= 1) return p;
    std::sort(p.begin(), p.end(), [](const P& a, const P& b) { return a.x != b.x ? a.x < b.x : a.z < b.z; });
    std::vector<P> out;
    for (int side = 0; side < 2; side++) {
        const size_t first = out.size();
        for (const P& q : p) {
            while (out.size() >= first + 2) {
                const P &a = out[out.size() - 2], &b = out.back();
                if ((b.x - a.x) * (q.z - a.z) - (b.z - a.z) * (q.x - a.x) > eps) break;
                out.pop_back();
            }
            out.push_back(q);
        }
        out.pop_back();
        std::reverse(p.begin(), p.end());
    }
    return out;
}

std::vector<Area> walkable(const Mesh& mesh, const std::vector<Point>& marks);
void ground(const Mesh& mesh, std::vector<Area>& areas);
}
