#include "level_room.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <numeric>
#include <set>

namespace level_map {
namespace {
enum class Material : uint32_t {
    Plain, Grass, Metal, Sand, Stone, Water, Wood, Poison, Turf, Leaf, Flower, Lava, Carpet, Paint, SandDeep, WaterDeep, PoisonDeep, GrassB, BigLeaf,
    MetalFence, Tape, PipeHole, Star, PlainB
};

struct Box {
    Point lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
    void add(Point p) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    float gap(const Box& o) const { return std::max(std::max(lo.x - o.hi.x, o.lo.x - hi.x), std::max(lo.z - o.hi.z, o.lo.z - hi.z)); }
    bool holds(Point p, float more) const {
        return p.x > lo.x - more && p.x < hi.x + more && p.y > lo.y - more && p.y < hi.y + more && p.z > lo.z - more && p.z < hi.z + more;
    }
};

struct Sizes {
    static constexpr int kWays = 12;
    float lo[kWays], hi[kWays];
    Sizes() { std::fill_n(lo, kWays, 1e9f), std::fill_n(hi, kWays, -1e9f); }
    void add(Point p) {
        static const auto kWay = [] {
            std::array<std::pair<float, float>, kWays> way;
            for (int k = 0; k < kWays; k++) way[k] = {std::cos(k * 3.14159265f / kWays), std::sin(k * 3.14159265f / kWays)};
            return way;
        }();
        for (int k = 0; k < kWays; k++) {
            float at = p.x * kWay[k].first + p.z * kWay[k].second;
            lo[k] = std::min(lo[k], at), hi[k] = std::max(hi[k], at);
        }
    }
    float narrow() const {
        float least = 1e9f;
        for (int k = 0; k < kWays; k++) least = std::min(least, hi[k] - lo[k]);
        return least;
    }
    float wide() const {
        float most = 0;
        for (int k = 0; k < kWays; k++) most = std::max(most, hi[k] - lo[k]);
        return most;
    }
};

struct Shape {
    std::vector<Point> p, next;
    template <class Side> void cut(const Side& side) {
        next.clear();
        for (size_t i = 0; i < p.size(); i++) {
            Point a = p[i ? i - 1 : p.size() - 1], b = p[i];
            float da = side(a), db = side(b);
            if ((da >= 0) != (db >= 0)) {
                float k = da / (da - db);
                next.push_back({a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k, a.z + (b.z - a.z) * k});
            }
            if (db >= 0) next.push_back(b);
        }
        p.swap(next);
    }
    void inside(const Point (&t)[3], float turn) {
        for (int k = 0; k < 3 && !p.empty(); k++) {
            Point a = t[k], b = t[(k + 1) % 3];
            cut([&](Point q) { return ((b.x - a.x) * (q.z - a.z) - (b.z - a.z) * (q.x - a.x)) * turn; });
        }
    }
    float size() const {
        float twice = 0;
        for (size_t i = 1; i + 1 < p.size(); i++) twice += (p[i].x - p[0].x) * (p[i + 1].z - p[0].z) - (p[i].z - p[0].z) * (p[i + 1].x - p[0].x);
        return std::fabs(twice) / 2;
    }
    Point middle() const {
        Point m{};
        for (Point q : p) m = {m.x + q.x / p.size(), m.y + q.y / p.size(), m.z + q.z / p.size()};
        return m;
    }
};

bool is(uint32_t material, std::initializer_list<Material> any) {
    return std::any_of(any.begin(), any.end(), [&](Material m) { return (uint32_t)m == material; });
}

bool has(const std::string& name, std::initializer_list<const char*> any) {
    return std::any_of(any.begin(), any.end(), [&](const char* s) { return name.find(s) != std::string::npos; });
}

float size(const Point (&p)[3]) { return std::fabs((p[1].x - p[0].x) * (p[2].z - p[0].z) - (p[1].z - p[0].z) * (p[2].x - p[0].x)) / 2; }

float turn(const Point (&p)[3]) { return (p[1].x - p[0].x) * (p[2].z - p[0].z) - (p[1].z - p[0].z) * (p[2].x - p[0].x); }

float top(const Area& a) { return std::max({a.p[0].y, a.p[1].y, a.p[2].y}); }

float low(const Area& a) { return std::min({a.p[0].y, a.p[1].y, a.p[2].y}); }

float height(const Point (&p)[3], Point q) {
    float all = turn(p);
    if (std::fabs(all) < 1e-6f) return p[0].y;
    float u = ((q.x - p[0].x) * (p[2].z - p[0].z) - (q.z - p[0].z) * (p[2].x - p[0].x)) / all;
    float v = ((p[1].x - p[0].x) * (q.z - p[0].z) - (p[1].z - p[0].z) * (q.x - p[0].x)) / all;
    return p[0].y + u * (p[1].y - p[0].y) + v * (p[2].y - p[0].y);
}

struct Places {
    float x0 = 1e9f, z0 = 1e9f, cell = 1;
    int w = 1, h = 1;
    std::vector<int> first, item;
    static int slot(float v, int n) { return v > 0 ? (int)std::min(v, n - 1.f) : 0; }
    int column(float x) const { return slot((x - x0) / cell, w); }
    int line(float z) const { return slot((z - z0) / cell, h); }
    template <class Each> void around(const Point (&p)[3], const Each& each) const {
        auto [left, right] = std::minmax({p[0].x, p[1].x, p[2].x});
        auto [up, down] = std::minmax({p[0].z, p[1].z, p[2].z});
        for (int j = line(up); j <= line(down); j++)
            for (int i = column(left); i <= column(right); i++) each(j * w + i);
    }
    Places(const std::vector<Area>& areas, const std::vector<int>& wanted) {
        float x1 = -1e9f, z1 = -1e9f;
        for (int i : wanted)
            for (const Point& p : areas[i].p) x0 = std::min(x0, p.x), z0 = std::min(z0, p.z), x1 = std::max(x1, p.x), z1 = std::max(z1, p.z);
        cell = std::max({2.f, (x1 - x0) / 128, (z1 - z0) / 128});
        if (!wanted.empty()) w = 1 + slot((x1 - x0) / cell, 129), h = 1 + slot((z1 - z0) / cell, 129);
        first.assign(w * h + 1, 0);
        for (int i : wanted) around(areas[i].p, [&](int c) { first[c + 1]++; });
        for (int c = 0; c < w * h; c++) first[c + 1] += first[c];
        item.resize(first.back());
        std::vector<int> next(first.begin(), first.end() - 1);
        for (int i : wanted) around(areas[i].p, [&](int c) { item[next[c]++] = i; });
    }
};

bool liquid(const Node& n) {
    return is(n.material, {Material::Water, Material::Poison, Material::Lava, Material::WaterDeep, Material::PoisonDeep, Material::SandDeep}) ||
           has(n.name, {"LavaSurface", "SeaSurface"});
}

bool spikes(const Node& n) { return has(n.name, {"TogeBase", "Togebase"}); }

AreaKind surface_of(const Node& n) {
    if (spikes(n)) return Spikes;
    if (is(n.material, {Material::Lava}) || has(n.name, {"LavaSurface"})) return Lava;
    if (is(n.material, {Material::SandDeep})) return DeepSand;
    return is(n.material, {Material::Poison, Material::PoisonDeep}) ? Poison : Water;
}

bool rail(const Node& n) {
    return is(n.material, {Material::Metal, Material::Wood}) && (n.name.rfind("Rail", 0) == 0 || n.name.rfind("Tie", 0) == 0 || has(n.name, {"CrossTie", "Sleeper", "TrainRail"})) &&
           !has(n.name, {"Bridge", "Gate"});
}

std::vector<int> joined(int n, const std::vector<std::pair<int, int>>& pairs) {
    std::vector<int> to(n);
    std::iota(to.begin(), to.end(), 0);
    auto root = [&](int i) {
        while (to[i] != i) i = to[i] = to[to[i]];
        return i;
    };
    for (auto [a, b] : pairs) to[root(a)] = root(b);
    for (int i = 0; i < n; i++) to[i] = root(i);
    return to;
}

using Corner = std::pair<uint64_t, int>;

Corner corner(uint32_t node, Point p, int face) {
    uint64_t key = node;
    for (float v : {p.x, p.y, p.z}) key = (key ^ (uint32_t)(int)std::floor(std::clamp(v, -1e4f, 1e4f) * 20 + .5f)) * 0x9E3779B97F4A7C15, key ^= key >> 29;
    return {key, face};
}

std::vector<int> pieces(const std::vector<Corner>& corners, int faces) {
    size_t room = 64;
    while (room < corners.size() * 2) room *= 2;
    std::vector<Corner> table(room, {0, -1});
    std::vector<std::pair<int, int>> pairs;
    for (const Corner& c : corners) {
        size_t at = c.first & (room - 1);
        while (table[at].second >= 0 && table[at].first != c.first) at = (at + 1) & (room - 1);
        if (table[at].second >= 0) pairs.push_back({c.second, table[at].second});
        else table[at] = c;
    }
    return joined(faces, pairs);
}

void fan(std::vector<Area>& to, const Shape& shape, AreaKind kind, uint32_t node) {
    for (size_t i = 1; i + 1 < shape.p.size(); i++) to.push_back({{shape.p[0], shape.p[i], shape.p[i + 1]}, kind, node});
}

void steps(const Mesh& mesh, std::vector<Area>& areas) {
    constexpr float kFlat = .03f;
    std::vector<char> wanted(mesh.nodes.size());
    for (const Area& a : areas)
        if (a.kind == Floor || a.kind == Path) wanted[a.node] = 1;
    for (size_t n = 0; n < wanted.size(); n++) wanted[n] = wanted[n] && has(mesh.nodes[n].name, {"Ground", "Floor"});
    std::vector<const Face*> faces;
    std::vector<Corner> corners;
    for (const Face& f : mesh.faces) {
        if (f.node >= wanted.size() || !wanted[f.node] || f.normal.y < .55f) continue;
        auto [least, most] = std::minmax({f.p[0].y, f.p[1].y, f.p[2].y});
        bool flat = most - least < kFlat;
        for (const Point& p : f.p) corners.push_back(corner(f.node * 2 + flat, p, (int)faces.size()));
        faces.push_back(&f);
    }
    std::vector<int> piece = pieces(corners, (int)faces.size());

    struct Piece {
        Box box;
        Sizes sizes;
        uint32_t node = 0;
        bool flat = false;
        float size = 0, rise = 0, wander = 0;
        std::set<int> ways;
    };
    std::vector<Piece> found;
    std::vector<int> at(faces.size(), -1);
    for (size_t i = 0; i < faces.size(); i++) {
        const Face& f = *faces[i];
        if (at[piece[i]] < 0) at[piece[i]] = (int)found.size(), found.emplace_back();
        Piece& p = found[at[piece[i]]];
        auto [least, most] = std::minmax({f.p[0].y, f.p[1].y, f.p[2].y});
        p.node = f.node, p.flat = most - least < kFlat;
        for (const Point& q : f.p) {
            p.box.add(q);
            if (p.flat) p.sizes.add(q);
        }
        float s = size(f.p), side = std::hypot(f.normal.x, f.normal.z), rise = side / f.normal.y;
        p.size += s, p.rise += s * rise, p.wander += s * rise * rise;
        if (!p.flat) p.ways.insert((int)std::lround(std::atan2(f.normal.z, f.normal.x) * 6 / 3.14159265f) % 12);
    }
    std::vector<const Piece*> treads, stairs;
    for (const Piece& p : found) {
        float rise = p.rise / std::max(p.size, 1e-3f), wander = std::sqrt(std::max(0.f, p.wander / std::max(p.size, 1e-3f) - rise * rise));
        if (p.flat) {
            if (p.sizes.narrow() > .3f && p.sizes.narrow() < 5.3f && p.sizes.wide() > 2.5f) treads.push_back(&p);
        } else if (p.box.hi.y - p.box.lo.y > 8 && rise > .25f && wander < .3f * rise && p.ways.size() > 3) {
            stairs.push_back(&p);
        }
    }
    std::stable_sort(treads.begin(), treads.end(), [](const Piece* a, const Piece* b) { return a->box.lo.y < b->box.lo.y; });
    std::vector<std::pair<int, int>> pairs;
    for (size_t i = 0; i < treads.size(); i++)
        for (size_t j = i + 1; j < treads.size(); j++) {
            float up = treads[j]->box.lo.y - treads[i]->box.lo.y;
            if (up > 2.6f) break;
            bool alike = std::fabs(treads[i]->sizes.wide() - treads[j]->sizes.wide()) < 2 && treads[i]->node == treads[j]->node;
            if (up > .25f && (up < 1.6f || alike) && treads[i]->box.gap(treads[j]->box) < .8f) pairs.push_back({(int)i, (int)j});
        }
    std::vector<int> flight = joined((int)treads.size(), pairs);
    std::map<int, std::pair<int, float>> levels;
    for (size_t i = 0; i < treads.size(); i++) {
        auto [f, fresh] = levels.try_emplace(flight[i], 0, -1e9f);
        if (treads[i]->box.lo.y - f->second.second > .25f) f->second = {f->second.first + 1, treads[i]->box.lo.y};
    }
    for (size_t i = 0; i < treads.size(); i++)
        if (levels[flight[i]].first >= 4) stairs.push_back(treads[i]);
    std::map<uint32_t, std::vector<const Piece*>> of;
    for (const Piece* p : stairs) of[p->node].push_back(p);
    for (Area& a : areas) {
        if (a.kind != Floor && a.kind != Path) continue;
        auto near = of.find(a.node);
        if (near == of.end()) continue;
        Point m{(a.p[0].x + a.p[1].x + a.p[2].x) / 3, (a.p[0].y + a.p[1].y + a.p[2].y) / 3, (a.p[0].z + a.p[1].z + a.p[2].z) / 3};
        bool flat = top(a) - low(a) < kFlat;
        for (const Piece* p : near->second)
            if (p->flat == flat && p->box.holds(m, .05f)) {
                a.kind = Stairs;
                break;
            }
    }
}

void add_meadows(const Mesh& mesh, std::vector<Area>& areas) {
    std::vector<Area> meadow;
    std::vector<Corner> corners;
    for (const Face& f : mesh.faces) {
        const Node& n = mesh.nodes[f.node];
        if (!(n.flags & 2) || f.normal.y < .55f || !is(n.material, {Material::Grass, Material::Turf, Material::GrassB}) || has(n.name, {"Tomei"})) continue;
        for (const Point& p : f.p) corners.push_back(corner(f.node, p, (int)meadow.size()));
        meadow.push_back({{f.p[0], f.p[1], f.p[2]}, Grass, f.node});
    }
    if (meadow.empty()) return;
    std::vector<int> piece = pieces(corners, (int)meadow.size()), under;
    std::vector<float> large(meadow.size());
    for (size_t i = 0; i < meadow.size(); i++) large[piece[i]] += size(meadow[i].p);
    for (size_t i = 0; i < areas.size(); i++)
        if (areas[i].kind == Floor && !liquid(mesh.nodes[areas[i].node])) under.push_back((int)i);
    Places places(areas, under);
    std::vector<int> seen(areas.size(), -1);
    Shape shape;
    for (size_t i = 0; i < meadow.size(); i++) {
        if (large[piece[i]] < 60) continue;
        places.around(meadow[i].p, [&](int c) {
            for (int k = places.first[c]; k < places.first[c + 1]; k++) {
                int at = places.item[k];
                if (seen[at] == (int)i) continue;
                seen[at] = (int)i;
                shape.p.assign(meadow[i].p, meadow[i].p + 3);
                shape.inside(areas[at].p, turn(areas[at].p));
                if (shape.size() < .01f) continue;
                Point m = shape.middle();
                float up = m.y - height(areas[at].p, m);
                if (up < -.05f || up > .7f) continue;
                for (Point& p : shape.p) p.y += std::max(0.f, .02f - up);
                fan(areas, shape, Grass, meadow[i].node);
            }
        });
    }
}

void add_slabs(const Mesh& mesh, std::vector<Area>& areas) {
    struct Part {
        float size = 0;
        Box box;
        std::vector<Point> points;
    };
    std::map<uint32_t, Part> frames, slabs;
    for (const Area& a : areas) {
        if (a.kind == Obstacle || liquid(mesh.nodes[a.node]) || has(mesh.nodes[a.node].name, {"Circle", "Rail"})) continue;
        Part& p = (a.kind == Bridge ? frames : slabs)[a.node];
        p.size += size(a.p);
        for (const Point& q : a.p) p.box.add(q), p.points.push_back(q);
    }
    for (auto& [name, frame] : frames) {
        std::vector<Point> hull;
        auto& all = frame.points;
        std::sort(all.begin(), all.end(), [](Point a, Point b) { return a.x != b.x ? a.x < b.x : a.z < b.z; });
        auto cross = [](Point a, Point b, Point c) { return (b.x - a.x) * (c.z - a.z) - (b.z - a.z) * (c.x - a.x); };
        for (int side = 0; side < 2; side++) {
            size_t from = hull.size();
            for (Point p : all) {
                while (hull.size() >= from + 2 && cross(hull[hull.size() - 2], hull.back(), p) <= 0) hull.pop_back();
                hull.push_back(p);
            }
            hull.pop_back();
            std::reverse(all.begin(), all.end());
        }
        float around = Shape{hull, {}}.size();
        if (frame.size > .6f * around) continue;
        for (auto& [node, slab] : slabs) {
            if (slab.size < .4f * around || slab.size > 1.2f * around || slab.box.lo.y < frame.box.lo.y - 1.5f || slab.box.hi.y > frame.box.hi.y + 1.5f) continue;
            float in = 0;
            for (const Area& a : areas) {
                if (a.node != node || a.kind == Obstacle) continue;
                Point m{(a.p[0].x + a.p[1].x + a.p[2].x) / 3, 0, (a.p[0].z + a.p[1].z + a.p[2].z) / 3};
                bool holds = true;
                for (size_t i = 0; i < hull.size(); i++) holds = holds && cross(hull[i], hull[(i + 1) % hull.size()], m) > -.5f;
                if (holds) in += size(a.p);
            }
            if (in < .9f * slab.size) continue;
            for (Area& a : areas)
                if (a.node == node && a.kind != Obstacle) a.kind = Bridge;
        }
    }
}

void order(std::vector<Area>& areas) {
    constexpr float kUnder = .004f, kBand = .5f, kFirst = .4f;
    Shape shape, rest;
    for (size_t i = 0, n = areas.size(); i < n; i++) {
        const Area a = areas[i];
        float high = top(a), level = (std::floor((low(a) - kFirst) / kBand + .02f) + 1) * kBand + kFirst;
        if (a.kind == Obstacle || !(high - level > .02f * kBand) || high - level > 400 * kBand) continue;
        size_t from = areas.size();
        rest.p.assign(a.p, a.p + 3);
        for (; high - level > .02f * kBand; level += kBand) {
            shape.p = rest.p;
            shape.cut([&](Point p) { return level - p.y; });
            rest.cut([&](Point p) { return p.y - level; });
            fan(areas, shape, a.kind, a.node);
        }
        fan(areas, rest, a.kind, a.node);
        if (areas.size() == from) continue;
        areas[i] = areas.back();
        areas.pop_back();
    }
    std::vector<char> fresh(areas.size(), 1);
    for (int round = 0; round < 4; round++) {
        std::vector<int> over;
        std::vector<Area> more;
        for (size_t i = 0; i < areas.size(); i++)
            if (fresh[i] && areas[i].kind != Obstacle && size(areas[i].p) > .02f) over.push_back((int)i);
        if (over.empty()) break;
        std::fill(fresh.begin(), fresh.end(), 0);
        Places places(areas, over);
        std::vector<int> seen(areas.size(), -1);
        std::vector<float> levels;
        for (size_t i = 0, n = areas.size(); i < n; i++) {
            const Area a = areas[i];
            float high = top(a), least = low(a);
            if (a.kind == Obstacle || high - least < .05f || size(a.p) < .02f) continue;
            levels.clear();
            Box around;
            for (const Point& p : a.p) around.add(p);
            places.around(a.p, [&](int c) {
                for (int k = places.first[c]; k < places.first[c + 1]; k++) {
                    int at = places.item[k];
                    if (seen[at] == (int)i) continue;
                    seen[at] = (int)i;
                    const Area& b = areas[at];
                    float level = top(b) - kUnder;
                    if (b.kind == a.kind || !(level < high - kUnder && level > least)) continue;
                    Box other;
                    for (const Point& p : b.p) other.add(p);
                    if (around.gap(other) > -.01f) continue;
                    shape.p.assign(b.p, b.p + 3);
                    shape.inside(a.p, turn(a.p));
                    if (shape.size() < .01f) continue;
                    Point m = shape.middle();
                    if (m.y > height(a.p, m)) levels.push_back(level);
                }
            });
            if (levels.empty()) continue;
            std::sort(levels.begin(), levels.end());
            float run = std::sqrt(std::max(size(a.p), .01f)), apart = std::max(.02f, .3f * (high - least) / run), last = -1e9f;
            Point rest[3] = {a.p[0], a.p[1], a.p[2]};
            std::vector<Point> above(rest, rest + 3);
            for (float level : levels) {
                if (level - last < apart) continue;
                last = level;
                shape.p = above;
                shape.cut([&](Point p) { return level - p.y; });
                fan(more, shape, a.kind, a.node);
                shape.p = above;
                shape.cut([&](Point p) { return p.y - level; });
                above = shape.p;
            }
            shape.p = above;
            fan(more, shape, a.kind, a.node);
            areas[i].kind = Obstacle, areas[i].node = ~0u;
        }
        std::vector<Area> kept;
        std::vector<char> now;
        for (const Area& a : areas)
            if (a.node != ~0u) kept.push_back(a), now.push_back(0);
        for (const Area& a : more) kept.push_back(a), now.push_back(1);
        areas.swap(kept), fresh.swap(now);
    }
    std::stable_sort(areas.begin(), areas.end(), [](const Area& a, const Area& b) { return top(a) < top(b); });
}

void add_liquid(const Mesh& mesh, std::vector<Area>& areas) {
    Box room;
    std::vector<bool> drawn(mesh.nodes.size()), wanted(mesh.nodes.size());
    for (const Area& a : areas) {
        drawn[a.node] = true;
        for (const Point& p : a.p) room.add(p);
    }
    std::vector<float> surface(mesh.nodes.size());
    for (const Face& f : mesh.faces)
        if (f.normal.y > .9f) surface[f.node] += size(f.p);
    for (size_t n = 0; n < wanted.size(); n++) wanted[n] = !drawn[n] && surface[n] > 20 && (liquid(mesh.nodes[n]) || spikes(mesh.nodes[n])) && !has(mesh.nodes[n].name, {"Tomei", "Bero"});
    for (const Face& f : mesh.faces) {
        if (!wanted[f.node] || f.normal.y <= .9f || f.p[0].y < room.lo.y - 15 || f.p[0].y > room.hi.y) continue;
        Shape shape{{f.p, f.p + 3}, {}};
        shape.cut([&](Point p) { return p.x - room.lo.x; });
        shape.cut([&](Point p) { return room.hi.x - p.x; });
        shape.cut([&](Point p) { return p.z - room.lo.z; });
        shape.cut([&](Point p) { return room.hi.z - p.z; });
        for (Point& p : shape.p) p.y = std::max(p.y, room.lo.y);
        fan(areas, shape, surface_of(mesh.nodes[f.node]), f.node);
    }
}
}

void ground(const Mesh& mesh, std::vector<Area>& areas) {
    if (areas.empty()) return;
    for (const Area& a : areas)
        if (a.node >= mesh.nodes.size()) return;
    add_meadows(mesh, areas);
    float all = 0, sand = 0, wood = 0, carpet = 0, green = 0, hard = 0;
    bool rails = false;
    for (Area& a : areas) {
        if (a.kind == Grass) green += size(a.p);
        if (a.kind != Floor) continue;
        const Node& n = mesh.nodes[a.node];
        float s = size(a.p);
        rails = rails || rail(n);
        all += s;
        if (liquid(n)) {
            a.kind = surface_of(n);
        } else if (is(n.material, {Material::Grass, Material::Turf, Material::Leaf, Material::Flower, Material::GrassB, Material::BigLeaf})) {
            a.kind = Grass, green += s;
        } else if (is(n.material, {Material::Sand, Material::SandDeep})) {
            sand += s;
        } else if (is(n.material, {Material::Wood})) {
            wood += s;
        } else if (is(n.material, {Material::Carpet})) {
            carpet += s;
        } else if (is(n.material, {Material::Plain, Material::PlainB, Material::Stone})) {
            hard += s;
        }
    }
    bool park = green > .07f * (green + hard) && green > .05f * all, desert = sand > .5f * all, planks = wood > .6f * all;
    for (Area& a : areas) {
        if (a.kind != Floor) continue;
        const Node& n = mesh.nodes[a.node];
        bool paved = is(n.material, {Material::Plain, Material::PlainB, Material::Stone});
        if (rail(n)) a.kind = Path;
        else if (has(n.name, {"CircleFrame"})) a.kind = Bridge;
        else if (has(n.name, {"Stair", "Step"}) && !has(n.name, {"Pill", "Fence", "Frame"})) a.kind = Stairs;
        else if (has(n.name, {"Bridge", "Brigde"}) && !has(n.name, {"Water"})) a.kind = Bridge;
        else if (!planks && is(n.material, {Material::Wood}) && has(n.name, {"Ground", "Plank", "plank", "Scaffold", "Deck", "Balcony"})) a.kind = Bridge;
        else if (carpet < .5f * all && is(n.material, {Material::Carpet})) a.kind = Path;
        else if (paved && !rails && (park || (desert && has(n.name, {"Tile", "Road"})))) a.kind = Path;
    }
    add_slabs(mesh, areas);
    steps(mesh, areas);
    add_liquid(mesh, areas);
    order(areas);
}
}
