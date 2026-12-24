#include "level_map.h"

#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <fstream>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <unordered_map>

#include "level_room.h"
#include "ui_icons.h"

namespace level_map {
namespace {
using Bytes = std::vector<uint8_t>;
struct Bad : std::runtime_error {
    using std::runtime_error::runtime_error;
};

uint32_t u32(const Bytes& b, uint64_t at) {
    if (at + 4 > b.size()) throw Bad("end of file");
    return (uint32_t)b[at] << 24 | b[at + 1] << 16 | b[at + 2] << 8 | b[at + 3];
}
uint32_t u16(const Bytes& b, uint64_t at) {
    if (at + 2 > b.size()) throw Bad("end of file");
    return b[at] << 8 | b[at + 1];
}
float f32(const Bytes& b, uint64_t at) {
    uint32_t v = u32(b, at);
    float f;
    memcpy(&f, &v, 4);
    return std::fabs(f) < 1e6f ? f : 0;
}
std::string text(const Bytes& b, uint64_t at) {
    size_t end = at;
    while (end < b.size() && b[end]) end++;
    if (at > b.size() || end == b.size()) throw Bad("text without end");
    return std::string(b.begin() + at, b.begin() + end);
}
constexpr float kNowhere = -1000, kBeside = 20;
constexpr int32_t kKeptFlags = 20000, kPassingScores = 0xE18;

bool starts(const std::string& s, const char* with) { return s.compare(0, strlen(with), with) == 0; }
std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c += 32;
    return s;
}

struct Elf {
    struct At {
        uint32_t section = 0, offset = 0;
        At operator+(uint32_t n) const { return {section, offset + n}; }
    };
    struct Symbol {
        At at;
        uint32_t size;
    };
    Bytes b;
    std::vector<uint32_t> start;
    std::map<std::string, Symbol> symbols;
    std::unordered_map<uint64_t, At> pointers;

    explicit Elf(Bytes file) : b(std::move(file)) {
        uint32_t table = u32(b, 0x20), count = u16(b, 0x30);
        auto field = [&](uint32_t section, int i) { return u32(b, (uint64_t)table + 40 * section + 4 * i); };
        for (uint32_t i = 0; i < count; i++) start.push_back(field(i, 4));
        for (uint32_t i = 0; i < count; i++) {
            if (field(i, 1) != 4) continue;
            uint32_t into = field(i, 7), symtab = start.at(field(i, 6)), n = field(i, 5) / 12;
            for (uint32_t k = 0; k < n; k++) {
                uint64_t r = (uint64_t)start[i] + 12 * k, s = (uint64_t)symtab + 16 * (u32(b, r + 4) >> 8);
                pointers[(uint64_t)into << 32 | u32(b, r)] = {u16(b, s + 14), u32(b, s + 4) + u32(b, r + 8)};
            }
        }
        for (uint32_t i = 0; i < count; i++) {
            if (field(i, 1) != 2) continue;
            uint32_t names = start.at(field(i, 6));
            for (uint32_t k = 0; k < field(i, 5) / 16; k++) {
                uint64_t s = (uint64_t)start[i] + 16 * k;
                if (uint32_t size = u32(b, s + 8)) symbols[text(b, (uint64_t)names + u32(b, s))] = {{u16(b, s + 14), u32(b, s + 4)}, size};
            }
        }
    }
    uint64_t file(At a) const { return (uint64_t)start.at(a.section) + a.offset; }
    uint32_t word(At a) const { return u32(b, file(a)); }
    float number(At a) const { return f32(b, file(a)); }
    bool follow(At a, At& to) const {
        auto p = pointers.find((uint64_t)a.section << 32 | a.offset);
        return p != pointers.end() && (to = p->second, true);
    }
    std::string string(At a) const {
        At to;
        return follow(a, to) ? text(b, file(to)) : std::string();
    }
    Symbol symbol(const std::string& name) const {
        auto s = symbols.find(name);
        if (s == symbols.end()) throw Bad("no " + name);
        return s->second;
    }
};

Bytes unpacked(const std::string& path) {
    Bytes b;
    if (!ui_icons::read_lz(path, b)) throw Bad("cannot read " + path);
    return b;
}

template <class F>
void each_room(const Elf& e, const char* table, const std::string& course, uint32_t list, uint32_t stride, F f) {
    Elf::Symbol s = e.symbol(table);
    Elf::At c, l, r, items;
    for (uint32_t i = 0; i + 4 <= s.size && e.follow(s.at + i, c); i += 4) {
        if (e.string(c) != course || !e.follow(c + list, l)) continue;
        for (uint32_t k = 0; e.follow(l + 4 * k, r); k++) {
            if (!e.follow(r + 4, items)) continue;
            std::string room = e.string(r);
            for (uint32_t n = e.word(r + 8), j = 0; j < n; j++) f(room, items + j * stride);
        }
    }
}

Point point(const Elf& e, Elf::At a) { return {e.number(a), e.number(a + 4), e.number(a + 8)}; }

Mesh collision(const Bytes& b) {
    Mesh out;
    uint64_t balls = u32(b, 0), boxCount = 4 + 32 * balls;
    if (boxCount + 4 > b.size()) throw Bad("collision");
    uint64_t boxes = u32(b, boxCount), boxAt = boxCount + 4, boxEnd = boxAt + 88 * boxes;
    static const char kMark[] = "DEADBEEF";
    auto found = std::search(b.begin(), b.end(), kMark, kMark + 8);
    if (found == b.end() || boxEnd > b.size()) throw Bad("collision");
    uint64_t mark = found - b.begin(), vertices = u32(b, mark + 68), triangles = u32(b, mark + 72);
    uint64_t vertexAt = mark + 136, triangleAt = vertexAt + 12 * vertices;
    if (triangleAt + 24 * triangles > b.size()) throw Bad("collision size");
    uint64_t table = 0, nodes = 0;
    for (uint64_t q = boxEnd; q + 8 < mark && !table; q++) {
        uint64_t n = u32(b, q);
        if (!n || n >= 6000 || q + 4 + 16 * n >= mark || u32(b, q + 4)) continue;
        bool ok = true;
        for (uint64_t i = 1; ok && i < n; i++) {
            uint32_t name = u32(b, q + 4 + 4 * i), before = u32(b, q + 4 * i);
            ok = name > before && name < before + 90 && u32(b, q + 4 + 4 * (n + i)) >= u32(b, q + 4 * (n + i)) &&
                 u32(b, q + 4 + 4 * (2 * n + i)) >= u32(b, q + 4 * (2 * n + i));
        }
        if (ok && u32(b, q + 4 * (2 * n)) <= triangles && u32(b, q + 4 * (3 * n)) <= vertices) table = q, nodes = n;
    }
    if (!table) throw Bad("collision nodes");
    uint64_t names = table + 4 + 16 * nodes;
    auto lined = [&](uint64_t s) {
        for (uint64_t i = 1; i < nodes; i++) {
            uint64_t from = s + u32(b, table + 4 * i), to = s + u32(b, table + 4 + 4 * i);
            if (to > mark || b[to - 1] || memchr(&b[from], 0, to - 1 - from)) return false;
        }
        return true;
    };
    while (names < mark && !lined(names)) names++;
    if (names == mark) throw Bad("collision names");

    std::vector<std::string> placeNames;
    for (uint64_t i = boxEnd; i < table + 4;) {
        uint64_t end = i;
        while (end < table + 4 && (isalnum(b[end]) || b[end] == '_')) end++;
        if (end < table + 4 && !b[end]) {
            if (end > i && !b[i - 1] && !b[i - 2] && !b[i - 3]) i++;
            if (end >= i + 3) placeNames.emplace_back(b.begin() + i, b.begin() + end);
        }
        i = end + 1;
    }
    if (placeNames.size() >= balls + boxes)
        for (uint64_t i = 0; i < balls + boxes; i++) {
            uint64_t at = i < balls ? 8 + 32 * i : boxAt + 4 + 88 * (i - balls);
            const std::string& name = placeNames[placeNames.size() - balls - boxes + i];
            out.boxes[name] = {f32(b, at), f32(b, at + 4), f32(b, at + 8)};
            if (i >= balls) out.halves[name] = {f32(b, at + 24), f32(b, at + 28), f32(b, at + 32)};
        }

    for (uint64_t n = 0; n < nodes; n++) {
        out.nodes.push_back({text(b, names + u32(b, table + 4 + 4 * n)), u32(b, table + 4 + 4 * (3 * nodes + n)), u32(b, table + 4 + 4 * (4 * nodes + n))});
        uint64_t from = u32(b, table + 4 + 4 * (nodes + n)), to = n + 1 < nodes ? u32(b, table + 8 + 4 * (nodes + n)) : triangles;
        for (uint64_t t = from; t < std::min(to, triangles); t++) {
            uint64_t at = triangleAt + 24 * t;
            Face face;
            face.node = (uint32_t)n;
            face.normal = {f32(b, at + 12), f32(b, at + 16), f32(b, at + 20)};
            bool ok = true;
            for (int k = 0; k < 3; k++) {
                uint64_t v = u32(b, at + 4 * k);
                if (!(ok = ok && v < vertices)) break;
                face.p[k] = {f32(b, vertexAt + 12 * v), f32(b, vertexAt + 12 * v + 4), f32(b, vertexAt + 12 * v + 8)};
            }
            if (ok) out.faces.push_back(face);
        }
    }
    return out;
}

constexpr const char* kVersions[] = {"", "_A", "_PM", "_A_PM"};

bool goal(const std::string& name) { return starts(name, "GoalStar") && name.find("MIRROR") == std::string::npos; }

bool event(const std::string& way) {
    if (way == "Elevator") return false;
    for (const char* s : {"Elev", "Time", "Clean", "Ev", "B3Clear", "PerfectQuiz", "V4Paper"})
        if (starts(way, s)) return true;
    return way.find("PenkiStar") != std::string::npos;
}

bool within(const Mesh& mesh, const std::string& way, bool fall, bool hanging) {
    constexpr float kAround = 6, kNear = 25;
    auto half = mesh.halves.find(way);
    if (half == mesh.halves.end() && (!hanging || !mesh.boxes.count(way))) return true;
    const Point c = mesh.boxes.at(way), h = half == mesh.halves.end() ? Point{} : half->second;
    bool ground = false, higher = false, nowhere = true;
    float top = -1e9f;
    for (const Face& f : mesh.faces) {
        if (f.normal.y < .7f || mesh.nodes[f.node].flags & 1) continue;
        nowhere = false;
        auto [x0, x1] = std::minmax({f.p[0].x, f.p[1].x, f.p[2].x});
        auto [z0, z1] = std::minmax({f.p[0].z, f.p[1].z, f.p[2].z});
        auto [y0, y1] = std::minmax({f.p[0].y, f.p[1].y, f.p[2].y});
        const float dx = std::max({x0 - c.x, c.x - x1, 0.f}) - h.x, dz = std::max({z0 - c.z, c.z - z1, 0.f}) - h.z;
        higher |= dx < kNear && dz < kNear && y1 > c.y;
        if (dx > kAround || dz > kAround || y0 > c.y + h.y) continue;
        ground = true;
        top = std::max(top, y1);
    }
    if (nowhere) return true;
    return ground ? !fall && (higher && !hanging || c.y - h.y - top < kAround) : higher;
}

bool doorway(const Mesh& mesh, const std::string& way, Point& at) {
    std::string wanted = starts(way, "Dokan") ? "Dokan_Up" + way.substr(5) : way;
    Point lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
    std::vector<bool> named;
    for (const Node& n : mesh.nodes) named.push_back(n.name == wanted || starts(n.name, (wanted + "_").c_str()));
    if (std::none_of(mesh.faces.begin(), mesh.faces.end(), [&](const Face& f) { return named[f.node]; }))
        for (size_t i = std::find(named.begin(), named.end(), true) - named.begin(), at = i; i < named.size(); i++)
            if (std::any_of(mesh.faces.begin(), mesh.faces.end(), [&](const Face& f) { return f.node == i; })) {
                named[at] = false;
                named[i] = true;
                break;
            }
    for (const Face& f : mesh.faces) {
        if (!named[f.node]) continue;
        for (const Point& p : f.p) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        }
    }
    at = {(lo.x + hi.x) / 2, lo.y, (lo.z + hi.z) / 2};
    return lo.x <= hi.x;
}

struct Box {
    float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
    void add(const Point& p) {
        const float at[3] = {p.x, p.y, p.z};
        for (int k = 0; k < 3; k++) lo[k] = std::min(lo[k], at[k]), hi[k] = std::max(hi[k], at[k]);
    }
    bool meets(const Box& o) const {
        constexpr float kReach[3] = {.4f, 1.5f, .4f};
        for (int k = 0; k < 3; k++)
            if (lo[k] > o.hi[k] + kReach[k] || o.lo[k] > hi[k] + kReach[k]) return false;
        return true;
    }
};

void drop_loose_strips(std::vector<Area>& areas) {
    constexpr float kStrip = .6f, kSpeck = 1.6f, kSpeckLong = 2.5f;
    std::vector<int> part(areas.size());
    std::map<std::array<int, 3>, int> corners;
    auto root = [&](int a) {
        while (part[a] != a) a = part[a] = part[part[a]];
        return a;
    };
    for (int i = 0; i < (int)areas.size(); i++) {
        part[i] = i;
        for (const Point& p : areas[i].p) {
            auto [c, fresh] = corners.try_emplace({(int)std::lround(p.x * 10), (int)std::lround(p.y * 10), (int)std::lround(p.z * 10)}, i);
            if (!fresh) part[root(i)] = root(c->second);
        }
    }
    std::vector<Box> box(areas.size()), whole(areas.size());
    std::vector<uint8_t> firm(areas.size());
    for (int i = 0; i < (int)areas.size(); i++) {
        for (const Point& p : areas[i].p) box[i].add(p), whole[root(i)].add(p);
        firm[root(i)] |= areas[i].kind != Floor;
    }
    std::vector<int> loose, next;
    for (int i = 0; i < (int)areas.size(); i++) {
        if (root(i) != i) continue;
        const Box& b = whole[i];
        const auto [wide, far] = std::minmax({b.hi[0] - b.lo[0], b.hi[2] - b.lo[2]});
        firm[i] |= wide > kStrip && (wide > kSpeck || far > kSpeckLong);
        if (!firm[i]) loose.push_back(i);
    }
    for (bool again = true; again; loose.swap(next)) {
        again = false;
        next.clear();
        for (int l : loose) {
            for (int i = 0; i < (int)areas.size() && !firm[l]; i++)
                if (firm[root(i)] && box[i].meets(whole[l])) firm[l] = again = true;
            if (!firm[l]) next.push_back(l);
        }
    }
    size_t n = 0;
    for (int i = 0; i < (int)areas.size(); i++)
        if (firm[root(i)]) areas[n++] = areas[i];
    areas.resize(n);
}

std::vector<Area> reached(const std::vector<Mark>& shown, const Mesh& mesh, std::vector<Point> marks) {
    for (const Mark& m : shown)
        if (m.at[1] > kNowhere && m.kind != Exit) marks.push_back({m.at[0], m.at[1], m.at[2]});
    return walkable(mesh, marks);
}

void plan(Ground& room, const std::vector<Mark>& shown, const Mesh& mesh, std::vector<Area> areas) {
    ground(mesh, areas);
    drop_loose_strips(areas);
    for (int k = 0; k < 3; k++) room.lo[k] = 1e9f, room.hi[k] = -1e9f;
    auto grow = [&](const float* p, float by) {
        for (int k = 0; k < 3; k++) room.lo[k] = std::min(room.lo[k], p[k] - by), room.hi[k] = std::max(room.hi[k], p[k] + by);
    };
    for (const Area& t : areas) {
        room.kinds.push_back(t.kind);
        for (const Point& p : t.p) {
            float at[3] = {p.x, p.y, p.z};
            room.floor.insert(room.floor.end(), at, at + 3), grow(at, 0);
        }
    }
    for (const Mark& m : shown) {
        if (m.at[1] <= kNowhere) continue;
        bool beside = areas.empty();
        for (const Area& t : areas) {
            auto [x0, x1] = std::minmax({t.p[0].x, t.p[1].x, t.p[2].x});
            auto [z0, z1] = std::minmax({t.p[0].z, t.p[1].z, t.p[2].z});
            beside = beside || std::hypot(std::max({x0 - m.at[0], m.at[0] - x1, 0.f}), std::max({z0 - m.at[2], m.at[2] - z1, 0.f})) < kBeside;
        }
        if (beside) grow(m.at, 2);
    }
}

bool flat(const Ground& g) { return !g.floor.empty() && g.hi[2] - g.lo[2] < 17 && g.hi[1] - g.lo[1] > 1.5f * (g.hi[2] - g.lo[2]); }

bool dots(const Ground& g) {
    bool near = false, far = false;
    for (size_t i = 0; i < g.floor.size(); i += 3) near |= g.floor[i + 2] < 20, far |= g.floor[i + 2] > 80;
    return near && far;
}

void keep_far(Ground& g) {
    Ground far;
    for (int k = 0; k < 3; k++) far.lo[k] = 1e9f, far.hi[k] = -1e9f;
    for (size_t i = 0; i < g.kinds.size(); i++) {
        const float* f = &g.floor[9 * i];
        if (std::min({f[2], f[5], f[8]}) < 50) continue;
        far.kinds.push_back(g.kinds[i]);
        far.floor.insert(far.floor.end(), f, f + 9);
        for (int k = 0; k < 9; k++) far.lo[k % 3] = std::min(far.lo[k % 3], f[k]), far.hi[k % 3] = std::max(far.hi[k % 3], f[k]);
    }
    g = std::move(far);
}

void upright(Ground& g) {
    constexpr float kThick = 2.5f;
    Ground side;
    for (int k = 0; k < 3; k++) side.lo[k] = 1e9f, side.hi[k] = -1e9f;
    for (size_t i = 0; i < g.kinds.size(); i++) {
        if (g.kinds[i] == Obstacle) continue;
        const float* f = &g.floor[9 * i];
        const float *a = f, *b = f;
        for (int k = 3; k < 9; k += 3) {
            if (f[k] < a[0]) a = f + k;
            if (f[k] > b[0]) b = f + k;
        }
        const float quad[] = {a[0], 0, -a[1], b[0], 0, -b[1], b[0], 0, kThick - b[1], a[0], 0, -a[1], b[0], 0, kThick - b[1], a[0], 0, kThick - a[1]};
        side.floor.insert(side.floor.end(), quad, quad + 18);
        side.kinds.insert(side.kinds.end(), 2, g.kinds[i]);
        for (int k = 0; k < 18; k++) side.lo[k % 3] = std::min(side.lo[k % 3], quad[k]), side.hi[k % 3] = std::max(side.hi[k % 3], quad[k]);
    }
    g = std::move(side);
}

struct Link {
    int a, b;
    float x, y;
};

float side(std::pair<int, int> a, std::pair<int, int> b, std::pair<int, int> c) {
    return (float)((b.first - a.first) * (c.second - a.second) - (b.second - a.second) * (c.first - a.first));
}

float tangle(const std::vector<Link>& links, const std::vector<std::pair<int, int>>& at) {
    float cost = 0;
    for (size_t i = 0; i < links.size(); i++) {
        auto a = at[links[i].a], b = at[links[i].b];
        float dx = (float)(b.first - a.first), dy = (float)(b.second - a.second), d2 = dx * dx + dy * dy;
        cost += d2 * .6f + .8f * (1 - (dx * links[i].x + dy * links[i].y) / std::sqrt(d2));
        for (auto c : at) {
            float t = ((c.first - a.first) * dx + (c.second - a.second) * dy) / d2;
            if (t > 0 && t < 1 && c != a && c != b && std::hypot(a.first + t * dx - c.first, a.second + t * dy - c.second) < .45f) cost += 9;
        }
        for (size_t j = 0; j < i; j++) {
            auto p = at[links[j].a], q = at[links[j].b];
            if (a != p && a != q && b != p && b != q && side(a, b, p) * side(a, b, q) < 0 && side(p, q, a) * side(p, q, b) < 0) cost += 3;
        }
    }
    return cost;
}

void arrange(std::vector<Room>& rooms, const std::vector<int>& cell, int n, const std::vector<Link>& links, float aspect) {
    aspect = aspect > .05f ? aspect : .05f;
    float best = std::numeric_limits<float>::max();
    std::vector<std::pair<int, int>> chosen;
    std::mt19937 random(7);
    for (int columns = 1; columns <= n; columns++)
        for (int more = 0; more < 2; more++) {
            int lines = (n + columns - 1) / columns + more, cells = columns * lines;
            if (cells > 2 * n + 2) continue;
            float size = std::min(aspect / columns / 1.5f, 1.f / lines);
            for (int attempt = 0; attempt < 3; attempt++) {
                std::vector<int> slot(cells, -1);
                for (int i = 0; i < n; i++) slot[i] = i;
                for (int i = cells - 1; i > 0; i--) std::swap(slot[i], slot[random() % (i + 1)]);
                std::vector<std::pair<int, int>> at(n);
                auto place = [&](int c) {
                    if (slot[c] >= 0) at[slot[c]] = {c % columns, c / columns};
                };
                for (int c = 0; c < cells; c++) place(c);
                float cost = tangle(links, at);
                constexpr int kSteps = 800;
                for (int step = 0; step < kSteps && cells > 1; step++) {
                    int a = random() % cells, b = random() % cells;
                    if (a == b || (slot[a] < 0 && slot[b] < 0)) continue;
                    std::swap(slot[a], slot[b]);
                    place(a), place(b);
                    float now = tangle(links, at), heat = std::max(.02f, 1.5f * (1 - step / (kSteps * .8f)));
                    if (now <= cost || (random() % 65536) / 65536.f < std::exp((cost - now) / heat)) {
                        cost = now;
                    } else {
                        std::swap(slot[a], slot[b]);
                        place(a), place(b);
                    }
                }
                float score = cost / std::max<size_t>(1, links.size()) + .9f / size / std::sqrt((float)n);
                if (score < best) best = score, chosen = at;
            }
        }
    int x = std::numeric_limits<int>::max(), y = x;
    for (auto p : chosen) x = std::min(x, p.first), y = std::min(y, p.second);
    for (size_t i = 0; i < rooms.size(); i++) rooms[i].column = chosen[cell[i]].first - x, rooms[i].row = chosen[cell[i]].second - y;
}

std::string level_name(const std::string& path, const std::string& label) {
    Bytes b;
    if (!ui_icons::read_lz(path, b)) return "";
    uint64_t labels = 0, texts = 0;
    for (uint64_t at = 0x20; at + 16 <= b.size();) {
        uint32_t tag = u32(b, at);
        if (tag == 0x4C424C31) labels = at + 16;
        if (tag == 0x54585432) texts = at + 16;
        at = (at + 16 + u32(b, at + 4) + 15) & ~15ull;
    }
    if (!labels || !texts) return "";
    for (uint32_t i = 0, n = u32(b, labels); i < n; i++) {
        uint64_t p = labels + u32(b, labels + 8 + 8 * i);
        for (uint32_t k = u32(b, labels + 4 + 8 * i); k > 0 && p < b.size(); k--) {
            uint32_t length = b[p];
            uint32_t index = u32(b, p + 1 + length);
            if (std::string(b.begin() + p + 1, b.begin() + p + 1 + length) != label) {
                p += 5 + length;
                continue;
            }
            std::string out;
            for (uint64_t c = texts + u32(b, texts + 4 + 4 * (uint64_t)index);; c += 2) {
                uint32_t ch = u16(b, c);
                if (!ch) return out;
                if (ch == 0xE) {
                    c += 6 + u16(b, c + 6);
                } else if (ch == 0xF) {
                    c += 4;
                } else if (ch < 0x80) {
                    out += (char)ch;
                } else if (ch < 0x800) {
                    out += {(char)(0xC0 | ch >> 6), (char)(0x80 | (ch & 63))};
                } else {
                    out += {(char)(0xE0 | ch >> 12), (char)(0x80 | (ch >> 6 & 63)), (char)(0x80 | (ch & 63))};
                }
            }
        }
    }
    return "";
}

char person(const std::string& id) {
    if (starts(id, "LUG")) return 'L';
    for (const char* skip : {"CROWD", "AUDI", "LEGION", "HIDE", "TRAINING", "DEAD"})
        if (id.find(skip) != std::string::npos) return 0;
    if (id.find("RCK") == std::string::npos && id.find("KNP") == std::string::npos) return 0;
    size_t colour = id.find_last_of('_');
    return colour + 2 == id.size() && strchr("RBYGVP", id.back()) ? (id.back() == 'P' ? 'V' : id.back()) : 'N';
}

struct Key {
    const char *room, *name, *when;
    char kind = 0;
};
constexpr Key kKeyPeople[] = {
    {"Fld_TN_BlueArea", "Postman_KNP", "gf_ext_rb_bridgekinopio_movetown !gf_tn_enterpostoffice_flg"},
    {"Fld_TN_BlueArea", "KNP08", "!gf_ext_tn_checkbreakbridge !gf_tn_checkbluestar !gf_ext_rb_bridgekinopio_movetown !gf_tn_postofficeknp_flg"},
    {"Fld_TN_YellowArea", "KNP02", "!gf_tn_clerkknp_flg"},
    {"Fld_TN_YellowArea", "TN_S_KNP", "gf_ext_g2_finished_minikinopio !gf_ext_tn_chibiredrescuecomplete"},
    {"Fld_TN_YellowArea", "TN_RCKGrandCaptain", "gf_wm_t1_to_r1 !gf_ext_gb_finished_redrescue", 'r'},
    {"Fld_TN_YellowArea", "TN_KiritoriKNP", "gs_tn_kiritoriknpstate=1", 'x'},
    {"Fld_TN_Shop", "Clerk_KNP", "gf_tn_clerkknp_flg", 'c'},
    {"Fld_TN_StoreRoom", "Director_KNP", "gf_tn_directorknp_flg !gf_tn_galleryopen_flg"},
    {"Fld_TN_StoreRoom", "Instructor_KNP", "gs_tn_openingseq_flg=8-255", 'i'},
    {"Fld_TN_GalleryHall", "Director_KNP", "gf_tn_galleryopen_flg", 'd'},
    {"Fld_TN_PortArea", "Twist_KNP", "gs_tn_twistknp_flg=1"},
    {"Fld_TN_PortArea", "Twist_KNP", "gs_tn_twistknp_flg=2-255", 'w'},
    {"Fld_TN_PostOffice", "PostOffice_KNP", "gf_tn_postofficeknp_flg", 'o'},
    {"Fld_TN_PostOffice", "PostOffice_KNP", "gf_tn_enterpostoffice_flg !gf_tn_repairofficesignboard_flg"},
    {"Fld_RB_TowerGate", "KNP_Bridge", "gf_ext_tn_checkbreakbridge !gf_ext_rb_bridgekinopio_movetown"},
    {"Fld_RB_TowerGate", "KKNP_R", "gs_rb_kknp_rd_status_flg=2"},
    {"Fld_RB_TowerGate", "KKNP_Y", "gs_rb_kknp_yl_status_flg=2"},
    {"Fld_RB_TowerGate", "KKNP_B", "gs_rb_kknp_bl_status_flg=2"},
    {"Fld_R1_RollGround", "KNP_01", "gf_r1_heistamp_flg gf_ext_tn_cafekinopio_talk !gf_ext_tn_r1_cafekinopio_swap"},
    {"Fld_R1_StairsKinopio", "RescueRCKPinkCaptain", "@pink0 | @pink* !gf_r1_stairskinopio_flg"},
    {"Fld_R2_KinopioPants", "KNP_RED_Nude_KP", "gs_r2_rescuekinopio_flg=0"},
    {"Fld_R2_KinopioPants", "KNP_RED_Cloth_KP", "gs_r2_rescuekinopio_flg=1 | gs_r2_rescuekinopio_flg=3"},
    {"Fld_R2_KinopioTunic", "KNP_RED_Cloth_KT", "gf_r2_kinopiomovetunic_flg !gf_r2_goalstarmove_flg"},
    {"Fld_R2_KinopioTunic", "KNP_RED_Special_KT", "gf_r2_goalstarmove_flg gf_ext_kknp_gate !gf_ext_kknp_rd_inrbmap"},
    {"Fld_Y1_MountainGate", "KNP01", "!gf_y1_rightgate_flg | gf_y1_rightgate_flg !gf_y1_maingate_flg gs_y1_repairevent_flg=4 | gf_y1_rightgate_flg gf_y1_maingate_flg gf_y1_yellowgatekeeper_flg !gf_y1_knpleavepost_flg | gf_y1_knpleavepost_flg !gf_y1_kknp_remember_flg | gf_y1_kknp_remember_flg gf_ext_kknp_gate !gf_ext_kknp_yl_inrbmap"},
    {"Fld_Y1_KinopioRoom", "KNP03", "gf_y1_rightgate_flg !gf_y1_maingate_flg gs_y1_repairevent_flg=0-3"},
    {"Fld_O1_DigSite", "KNP_Permit", "gf_y3_digpermit_flg gs_o1_eventstep_flg=0"},
    {"Fld_O1_DigSite", "KNP_Bury", "gs_o1_eventstep_flg=2-8"},
    {"Fld_O1_LateralLift", "KNP_Hidden", "!gf_o1_knphidden_flg"},
    {"Fld_G1_SadKinopio", "PFKNP", "!gf_ext_pfknp_back"},
    {"Fld_Y3_KinopioHouse", "PFKNP_00", "gf_ext_pfknp_back !gf_y3_digpermit_flg | gf_y3_digpermit_flg gf_twist_real_bone gs_y3_ochibi_flg=0"},
    {"Fld_Y3_KinopioRoom", "PFKNP_100", "gf_ext_pfknp_meet_ochibi !gf_y3_togezokey_flg"},
    {"Fld_Y4_DesertCafe", "CafeKinopio", "gs_y4_cafekinopiostate=5"},
    {"Fld_Y4_DesertPrison", "CafeKinopio", "gs_y4_cafekinopiostate=3"},
    {"Fld_Y4_ParasolKinopio", "CafeKinopio", "gs_y4_cafekinopiostate=1"},
    {"Fld_Y4_SilentZone", "CafeKinopio", "gs_y4_cafekinopiopartystate=2"},
    {"Fld_B2_SeaFestival", "KNP_MC", "gs_b2_knp_searchout_game_flg=0-1 | gs_b2_knp_searchout_game_flg=2 gs_b2_knp01_searchout_state_flg=3 gs_b2_knp02_searchout_state_flg=3 gs_b2_knp03_searchout_state_flg=3 gs_b2_knp04_searchout_state_flg=3 gs_b2_knp05_searchout_state_flg=3 | gs_b2_knp_searchout_game_flg=3 gs_b2_knp_shuffle_game_flg=0-4"},
    {"Fld_B2_SeaFestival", "KNP_14", "gs_b2_knp_shuffle_game_flg=5 !#20361"},
    {"Fld_B2_BigWave", "KNP_B", "gs_b2_kknp_stranding_flg=2 gf_ext_kknp_gate !gf_ext_kknp_bl_inrbmap"},
    {"Fld_B3_DiningRoom", "KNP_manager", "gf_b3_ghostcollected_flg !gf_b3_attainghost_flg !gf_b3_teapotnothing_flg !gf_b3_askteapot_flg"},
    {"Fld_B3_Front", "KNP_front", "gf_b3_ghostcollected_flg gf_b3_askteapot_flg !gf_b3_teapotnothing_flg !gf_b3_attainghost_flg"},
    {"Fld_B3_OutSide", "KNP_303", "cf_b3_getbirdcage_flg !cf_b3_getbird_flg !gf_b3_ghostcollected_flg"},
    {"Fld_B3_SecondFloor", "GKNP_201", "!gf_b3_ghostcollected_flg"},
    {"Fld_B3_Room202", "GKNP_202", "!gf_b3_ghostcollected_flg"},
    {"Fld_B3_Room203", "GKNP_203", "!gf_b3_ghostcollected_flg"},
    {"Fld_B3_Room301", "GKNP_301", "!gf_b3_ghostcollected_flg"},
    {"Fld_B3_Library", "GKNP_302", "!gf_b3_ghostcollected_flg"},
    {"Fld_B3_Room303", "GKNP_303", "!gf_b3_ghostcollected_flg"},
    {"Fld_O3_CraneArea", "EKNP_MGR", "!gf_ext_o2_locomotivedeparture gs_o3_eknp_manager_flg=0 | gf_ext_o2_locomotivedeparture gs_o3_eknp_manager_flg=0-1 | gs_o3_repairstate_flg=1 !gf_ext_o3_locomotivedeparture"},
    {"Fld_O3_CraneArea", "EKNP_CRN", "gf_ext_o2_locomotivedeparture gs_o3_craneknp_flg=1 gs_o3_trainboilerback_flg=5"},
    {"Fld_O4_Hall", "Garcon_KNP", "gf_ext_o3_locomotivedeparture !gf_o4_garcon_move_door_flg | gf_o4_clear_hall_flg !gf_o4_first_enter_viproom_flg"},
    {"Fld_O4_Hall", "Peddler_KNP", "gf_o4_meatbattle_checked_flg !gf_o4_clear_viproom_flg"},
    {"Fld_O4_Kitchen", "Peddler_KNP", "gf_o4_can_play_minigame_flg !gf_o4_clear_hall_flg gs_o4_bake_challenge_flg=2-255 gs_o4_cook_progress_flg=0-14 | gf_o4_can_play_minigame_flg !gf_o4_clear_hall_flg gs_o4_bake_challenge_flg=2-255 gs_o4_cook_progress_flg=16-255"},
    {"Fld_O4_Kitchen", "KNP_01", "gf_o4_can_play_minigame_flg !gf_o4_clear_hall_flg gs_o4_cook_progress_flg=0 | gf_o4_can_play_minigame_flg !gf_o4_clear_hall_flg gs_o4_cook_progress_flg=2 | gf_o4_can_play_minigame_flg !gf_o4_clear_hall_flg gs_o4_cook_progress_flg=6"},
    {"Fld_O4_Kitchen", "KNP_02", "gf_o4_can_play_minigame_flg !gf_o4_clear_hall_flg gs_o4_cook_progress_flg=0-1"},
    {"Fld_O4_Kitchen", "KNP_03", "gf_o4_can_play_minigame_flg !gf_o4_clear_hall_flg gs_o4_cook_progress_flg=2-3"},
    {"Fld_O4_Kitchen", "Chef_KNP", "gf_o4_can_play_minigame_flg !gf_o4_clear_hall_flg"},
    {"Fld_V2_VioletPort", "CaptainKinopio", "gs_v2_violetport_flg=3"},
    {"Fld_V2_VioletPort", "CrewKinopio3", "gs_v2_violetport_flg=5 !gf_wm_v2_to_v3"},
    {"Fld_V2_VioletPort", "RescueRCKYellow06", "@yellow6 !gf_v2_violetportrescuekinopio06_flg"},
    {"Fld_V2_VioletPort", "RescueRCKYellow07", "@yellow7 !gf_v2_violetportrescuekinopio07_flg"},
    {"Fld_V2_VioletPort", "RescueRCKYellow08", "@yellow8 !gf_v2_violetportrescuekinopio08_flg"},
    {"Fld_V2_VioletPort", "RescueRCKYellow09", "@yellow9 !gf_v2_violetportrescuekinopio09_flg"},
    {"Fld_V2_VioletPort", "RescueRCKYellow10", "@yellow10 !gf_v2_violetportrescuekinopio10_flg"},
    {"Fld_V2_SmileKinoko", "CaptainKinopio", "gs_v2_tutorialstate_flg=5 !gf_v2_painkyevent_flg"},
    {"Fld_V2_Cabin", "RCKBlue01", nullptr},
    {"Fld_V2_Cabin", "BailingKinopio", "gs_v2_tutorialstate_flg=4 | gs_v2_pirateshipstate_flg=2"},
    {"Fld_V3_KinopioRoom", "KNP_w01", "gs_v3_whirlingwave_flg=0-1", 'V'},
    {"Fld_V3_UzuPort", "KNP_CAP_E", "gs_v3_whirlingwave_flg=4"},
    {"Fld_V3_UzuPort", "KNP_CREW", "gs_v3_whirlingwave_flg=6-7"},
    {"Fld_V4_ToudaiInside", "KNP01", "", 'b'},
    {"Fld_V4_ToudaiInside", "RescueRCKBlue22", "@blue17 gf_v4_ti_breakrsqbox_flg"},
    {"Fld_V4_ToudaiPort", "KNP00", "gs_v4_eventphase=11-13 !gf_wm_v4_to_vb"},
    {"Fld_V4_ToudaiPort", "PKNP00", "gs_v4_eventphase=0-2"},
    {"Fld_V4_ToudaiTop", "TT_KNP00", "gs_v4_eventphase=3 !gf_v4_ttopknptalked_flg"},
    {"Fld_V4_Waterfall", "Mori_KNP", "gs_v4_eventphase=4"},
    {"Fld_VB_OtakaraPort", "PKNP_01", "gs_vb_otakaraport_flg=2"},
    {"Fld_B1_CatchBallHeiho", "KNP_BALL", "!gf_b1_rescue01", 'G'},
    {"Fld_B1_CatchBallHeiho", "KNP_SLIT", "!gf_b1_rescue02", 'G'},
    {"Fld_B1_RollingLemon", "KNP_ROCK_PASTE", "!gf_b1_rescue03", 'G'},
    {"Fld_B1_RollingLemon", "KNP_ROUNDABOUT2", "!gf_b1_rescue04", 'G'},
    {"Fld_B1_SlopingRoad", "KNP_PSYCHO", "!gf_b1_rescue05", 'G'},
    {"Fld_B1_SlopingRoad", "KNP_EXORCIST", "!gf_b1_rescue06", 'G'},
    {"Fld_B1_RollingLemon", "RescueRCKGreenCaptain", "gf_b1_rescue01 gf_b1_rescue02 gf_b1_rescue03 gf_b1_rescue04 gf_b1_rescue05 gf_b1_rescue06 !gf_b1_bridgecomplete_flg", 'G'},
    {"Fld_B1_CaveEntrance", "KNP_LEADER", "gs_b1_dokanevent_flg=1-3", 'G'},
    {"Fld_B2_PrivateBeach", "RCK_01", "@pink3"},
    {"Fld_BB_CafeSpace", "Cafe_KNP", "gf_ext_getb_penkistar !gf_bb_getmagburger_flg"},
    {"Fld_BB_CafeSpace", "RCK_Locker", "@blue4"},
    {"Fld_BB_CafeSpace", "RCK_Floor", "@blue15"},
    {"Fld_BB_CafeSpace", "RCK_Masq", "@blue3"},
    {"Fld_BB_CafeSpace", "Duct_RCK_01", "@blue8"},
    {"Fld_BB_CafeSpace", "Duct_RCK_02", "@blue9"},
    {"Fld_BB_CafeSpace", "Duct_RCK_03", "@blue10"},
    {"Fld_BB_CafeSpace", "Duct_RCK_04", "@blue11"},
    {"Fld_BB_CafeSpace", "Duct_RCK_05", "@blue11"},
    {"Fld_BB_CafeSpace", "Duct_RCK_06", "@blue11"},
    {"Fld_BB_CafeSpace", "Duct_RCK_07", "@blue11"},
    {"Fld_BB_CafeSpace", "Duct_RCK_08", "@blue11"},
    {"Fld_BB_CafeSpace", "Duct_RCK_09", "@blue11"},
    {"Fld_BB_CafeSpace", "Duct_RCK_10", "@blue12"},
    {"Fld_BB_Stockyard", "RCK_Caught", "@blue2"},
    {"Fld_BB_Stockyard", "RCK_Hide", "@blue16"},
    {"Fld_BB_Stockyard", "RCK_Sneak", "@blue14"},
    {"Fld_BB_TrainingRoom", "RCK_01", "@blue5"},
    {"Fld_BB_TrainingRoom", "RCK_02", "@blue6"},
    {"Fld_BB_TrainingRoom", "RCK_03", "@blue7"},
    {"Fld_BB_ShuffleFence", "RCK_01", "@blue13"},
    {"Fld_O4_Hall", "RCK_B01", "@blue18 !gf_ext_o3_locomotivedeparture"},
    {"Fld_R3_MagmaEntrance", "RCK_Y11", "@yellow11"},
    {"Fld_R3_MagmaPond", "RCK_R40", "@red14"},
    {"Fld_V1_Theater", "RCK", "@yellow1"},
    {"Fld_G2_BigTurnip", "RescueRCKYellowCaptain", "@yellow0 | @yellow* gs_g2_bigturnip_flg=0-1"},
    {"Fld_O2_TogeEntrance", "RescueRCKBlueCaptain", "gf_o2_trainstopheard_flg gs_o2_railrepair_flg=0-1", 'B'},
    {"Fld_GB_CircusTent", "RCKRedCaptainBall", "@red0"},
    {"Fld_G3_BasementKiller", "Dot_RCK", "gs_g3_rescueprogress_flg=0", 'R'},
    {"Fld_G3_KinopioGoal", "Dot_RCK", "gs_g3_rescueprogress_flg=1", 'R'},
    {"Fld_G4_WideDepth", "RCK_R_01", "gs_g4_fufu_redrescuekinopio_flg=0-3"},
    {"Fld_G4_NarrowDepth", "RCK_R_02", "gs_g4_trapezeredrescuekinopio_flg=0"},
    {"Fld_TN_RedArea", "PKY_DEMO", "gs_tn_openingseq_flg=3", 'p'},
    {"Fld_GB_CircusTent", "HEI_Usher", "gf_gb_joinallrescue_flg !gf_gb_circustent_isopened", 'g'},
    {"Fld_YB_ReceptionDesk", "ReceptHEI", "!gf_yb_rece1_flg !gf_yb_bossbattlewin_flg !gf_ext_gety_penkistar", 'y'},
    {"Fld_YB_ElevatorHall", "ElvHEI", "gf_yb_rece1_flg !cf_yb_elevator_flg !gf_yb_bossbattlewin_flg !gf_ext_gety_penkistar", 'y'},
    {"Fld_B4_BaseGate", "ShopMUC", "cs_b4_makecardsetforquiz_flg=0-1 | cs_b4_makecardsetforquiz_flg=7 | cs_b4_makecardsetforquiz_flg=10", 's'},
};

struct Hider {
    char colour;
    Point at;
    const char* when;
};
constexpr Hider kHiders[] = {
    {'G', {14.8f, 15.9f, -15.9f}, "gs_b2_knp01_searchout_state_flg=1-2"},
    {'N', {19.5f, 0, -26}, "gs_b2_knp02_searchout_state_flg=1-2"},
    {'N', {18, 0, 63.6f}, "gs_b2_knp03_searchout_state_flg=1-2"},
    {'G', {75.5f, 3, -43.5f}, "gs_b2_knp04_searchout_state_flg=1-2"},
    {'N', {-11, -1.1f, 71.5f}, "gs_b2_knp05_searchout_state_flg=1-2"},
};

struct Heals {
    const char *room, *what, *when;
    Point at;
};
constexpr Heals kHeals[] = {
    {"Fld_TN_RedArea", "", "gf_ext_getr_penkistar gf_ext_gety_penkistar gf_ext_getb_penkistar gf_ext_getv_penkistar gf_ext_geto_penkistar gf_ext_getg_penkistar", {0, -1, -20}},
    {"Fld_TN_BlueArea", "KNP03", "gf_ext_tn_r1_cafekinopio_swap", {}},
    {"Fld_TN_GuestHouse", "PCH", "!gf_ext_getr_penkistar", {}},
    {"Fld_R1_RollGround", "KNP_01", "gf_ext_tn_r1_cafekinopio_swap", {}},
    {"Fld_Y4_DesertCafe", "CafeKinopio", "gs_y4_cafekinopiostate=6", {}},
    {"Fld_BB_CafeSpace", "Cafe_KNP", "", {}},
    {"Fld_B3_Front", "KNP_front", "gf_b3_attainghost_flg !cf_b3_stayhotel_flg", {}},
    {"Fld_B2_PrivateBeach", "", "gs_b2_knp_shuffle_game_flg=5", {48.2f, -2, -15.8f}},
    {"Fld_R4_HotSpa", "", "", {60, -2.5f, -21}},
    {"Fld_R4_StarRoom", "", "", {-17, -2.5f, 3}},
    {"Fld_V1_TrainingSpaceA", "", "gf_v1_purifiywater_flg", {20, -2.5f, 0}},
};
constexpr const char* kLater[][3] = {
    {"Fld_Y4_DesertPrison", "BonusInSand_01", "sandhole_03"},
    {"Fld_V2_Cabin", "Heart", "gs_v2_pirateshipstate_flg=2-255"},
    {"Fld_GB_CircusStage", "BLS_01", "gs_gb_circusstage_battle=2"},
    {"Fld_KP_RecoveryHall", "SaveBlock", "gs_kp_stage_flg=0-11"},
    {"Fld_VB_TorchSwitch", "SaveBlock", "gf_vb_opencandlegate_flg"},
};
struct Place {
    const char *room, *exit, *object;
    Point off;
    float angle;
    const char* when;
};
constexpr Place kPlaces[] = {
    {"Fld_O2_RingRideHard", "Evt0001", "Other03", {}, 90, ""},
    {"Fld_G3_BackRoad", "Evt1101", "Dot_Flag", {0, 0, 100}, 90, ""},
    {"Fld_G3_KinopioGoal", "Evt1301", "Dot_Flag", {0, 0, 100}, 90, ""},
    {"Fld_G3_SkyWalk", "Evt0801", "Dot_Flag", {0, 0, 100}, 90, ""},
    {"Fld_G3_StarGoal", "Evt0701", "Dot_Flag", {0, 0, 100}, 90, ""},
    {"Fld_G3_LabRoom", "Evt0201", "Paperyze_Door", {}, 180, "gs_g3_event_state_flg=6-255 | gs_g3_event_state_flg=4-5 gf_g3_resucuepainky_flg"},
    {"Fld_GB_CircusStage", "Tramppoline_Exit", "Tramppoline", {}, 180, "gs_gb_circusstage_battle=2"},
    {"Fld_GB_CircusTent", "Bero_E01", "", {12.5f, 10.75f, -112.2f}, 270, ""},
    {"Fld_GB_CircusTent", "Slit_Enter", "SlitEnter", {}, 0, "gs_gb_circusstage_battle=2"},
    {"Fld_B4_BaseHall", "Dokan01", "", {-14.9f, 0, -44.2f}, 270, "gf_b4_quizperfect_flg"},
    {"Fld_OB_StartingStation", "ChaseTrain", "Handcar", {}, 90, "gs_ob_forceevent_flg=6-14"},
    {"Fld_OB_Train", "EscapeFromTrain", "", {27.5f, 3, 0}, 270, "gs_ob_forceevent_flg=0-13"},
    {"Fld_OB_Train", "Boss", "", {355, 16.8f, 0}, 90, "gs_ob_forceevent_flg=12-13"},
    {"Fld_OB_Train", "ClearTrain", "", {355, 16.8f, 0}, 90, "gs_ob_forceevent_flg=14-255"},
    {"Fld_OB_PassingTrain", "Handcar_Exit", "", {117, .8f, .5f}, 90, "gs_ob_forceevent_flg=5"},
    {"Fld_OB_StartingStation", "ChaseTrain", "", {-16, 2.6f, -26}, 180, "gs_ob_forceevent_flg=15-255"},
    {"Fld_KP_CastleGate", "Worldmap", "", {-6.2f, 1.8f, 1.4f}, 0, "gs_kp_stage_flg=1-10"},
    {"Fld_KP_PaintPlant", "PaintPlant_Exit", "", {-28, 0, -50}, 180, ""},
    {"Fld_RB_WhiteBackGround", "WhiteBackGround_Exit", "KoopaTape_01", {}, 90, "!gf_rb_pullanchor_flg"},
    {"Fld_V2_VioletPort", "Cabin", "PirateShip", {5.25f, -2.05f, 0}, 270, "gs_v2_violetportwhite_flg=4-255"},
    {"Fld_V3_UzuPort", "Cabin", "Ship", {5.25f, -2.05f, 0}, 270, ""},
    {"Fld_V4_ToudaiPort", "Cabin", "Ship00", {5.25f, -2.05f, 0}, 270, ""},
    {"Fld_VB_OtakaraPort", "Cabin", "Ship", {5.25f, -2.05f, 0}, 270, ""},
    {"Fld_V2_VioletPort", "LeavePort", "", {162.5f, 8, -83}, 90, "gs_v2_violetportwhite_flg=4-255 gs_v2_violetport_flg=5-255"},
    {"Fld_V3_UzuPort", "LeavePort", "", {84.3f, 7.6f, 17.5f}, 90, "gs_v3_whirlingwave_flg=1-3 | gs_v3_whirlingwave_flg=5-255"},
    {"Fld_V4_ToudaiPort", "LeavePort", "", {83.5f, 7.7f, 17.5f}, 90, ""},
    {"Fld_VB_OtakaraPort", "LeavePort", "", {84.3f, 7.6f, 17.5f}, 90, ""},
    {"Fld_V2_Cabin", "VioletPort", "", {3, 16.2f, 0}, 90, ""},
    {"Fld_V3_Cabin", "Cabin", "", {3, 16.2f, 0}, 90, ""},
    {"Fld_V4_Cabin", "Cabin", "", {3, 16.2f, 0}, 90, ""},
    {"Fld_VB_Cabin", "Cabin", "", {3, 16.2f, 0}, 90, ""},
};
struct Car {
    const char *room, *name, *shape;
    Point at;
    std::array<Point, 2> walks;
};
constexpr Car kCars[] = {
    {"Fld_OB_Train", "Handcar", "O_Handcar", {31.5f, .85f, 0}, {{{0, 4, 0}, {-20, 4, 0}}}},
    {"Fld_OB_Train", "SL_Train1", "O_SL_Passenger", {83.5f, .8f, 0}, {{{-23, 17, 0}, {-23, 6.5f, 0}}}},
    {"Fld_OB_Train", "SL_Train2", "O_SL_Room", {129, .8f, 0}, {{{-23, 17, 0}, {-23, 6.5f, 0}}}},
    {"Fld_OB_Train", "SL_Train3", "O_SL_Passenger", {174.5f, .8f, 0}, {{{-23, 17, 0}, {-23, 6.5f, 0}}}},
    {"Fld_OB_Train", "SL_Train4", "O_SL_Freight", {220, .8f, 0}, {{{-23, 17, 0}, {-23, 6.5f, 0}}}},
    {"Fld_OB_Train", "SL_Train5", "O_SL_Wood", {265.5f, .8f, 0}, {{{-23, 6.5f, 0}, {-23, 6.5f, 0}}}},
    {"Fld_OB_Train", "SL_Train6", "O_SL_VIP", {311, .8f, 0}, {{{-23, 17, 0}, {-23, 6.5f, 0}}}},
    {"Fld_OB_Train", "SL_Train7", "O_SL_Passenger", {356.5f, .8f, 0}, {{{-23, 17, 0}, {-23, 6.5f, 0}}}},
    {"Fld_OB_Train_Boss", "SL_Train7", "O_SL_Passenger", {356.5f, .8f, 0}, {{{-23, 17, 0}, {30, 17, 0}}}},
};
constexpr const char* kGates[][3] = {
    {"Fld_B2_SeaFestival", "Gate_01", "!#20361"},
    {"Fld_R2_LakeGate", "GATE_LG", "!gf_r2_gate_open_flg !#10400"},
    {"Fld_RB_TowerGate", "TowerGate", "!gf_ext_rb_kknp_fitting"},
    {"Fld_TN_YellowArea", "KoopaTape", "!gf_tn_repairstairs_flg"},
    {"Fld_V1_GardenEntrance", "FallDownBarrier", "!gf_v1_downfence1_flg"},
    {"Fld_V1_GardenMaze", "FallDownBarrier", "!gf_v1_downfence2_flg"},
    {"Fld_Y1_MountainGate", "MainGate", "!gf_y1_maingate_flg"},
    {"Fld_Y1_MountainGate", "RightGate", "!gf_y1_rightgate_flg"},
    {"Fld_Y2_GiantGate", "Gate_Door", "!#11400"},
    {"Fld_Y2_Pitfall", "Door_00", "!#11408"},
    {"Fld_Y3_KinopioHouse", "Door_White", "!#11600"},
    {"Fld_Y4_DesertCafe", "Cafe_Gate01", "gs_y4_cafekinopiostate=0-5"},
};
struct Fence {
    const char* room;
    float x0, z0, x1, z1;
    const char* when = "";
    float y = 0;
};
constexpr Fence kFences[] = {
    {"Fld_R1_RollGround", 250, -10, 250, 15, "gf_r1_rollstart_flg !gf_r1_tape_flg"},
    {"Fld_YB_WaitingRoom4", -2.5f, 5.8f, 2.5f, 5.8f, "!gf_yb_room4box_flg"},
    {"Fld_Y3_KinopioHouse", 57.5f, -63, 60, -63}, {"Fld_Y3_KinopioHouse", 65, -63, 67, -63}, {"Fld_Y3_KinopioHouse", 67, -63, 67, -90},
    {"Fld_Y3_KinopioHouse", 37.6f, -75, 37.6f, -55.2f}, {"Fld_Y3_KinopioHouse", 37.6f, -55.2f, 57.4f, -55.2f}, {"Fld_Y3_KinopioHouse", 57.4f, -55.2f, 57.4f, -75},
    {"Fld_Y3_KinopioHouse", 37.6f, -75, 41, -75}, {"Fld_Y3_KinopioHouse", 54, -75, 57.4f, -75},
    {"Fld_BB_CafeSpace", -4, -45, 24, -45, "!gf_bb_cafespace_paperyzeok_flg"},
    {"Fld_GB_CircusTent", -4, -54, 4, -54, "!gf_gb_circustent_isopened"}, {"Fld_GB_CircusTent", -45, -70, -29, -70},
    {"Fld_O3_CraneArea", 40, -27.5f, 40, -17.5f}, {"Fld_O3_CraneArea", -89.6f, -27.5f, -89.6f, -17.5f, "!gf_ext_o2_locomotivedeparture"},
    {"Fld_O4_VipRoom", -44.5f, -10.4f, -10.5f, -10.4f, "!gf_o4_clear_viproom_flg"},
    {"Fld_B4_BaseGate", 77, -64.3f, 88, -64.3f, "!#8801"}, {"Fld_Y3_KinopioHouse", 60, -63, 65, -63, "!#11610"},
    {"Fld_V3_KinopioHouse", 80, -48.5f, 84.5f, -48.5f, "!gf_v3_kinopiohouseshortcutlinkpile_flg"},
    {"Fld_V1_Theater", -5, -79.6f, 45, -79.6f, "!gf_v1_theaterbackgroundhammer_flg"},
    {"Fld_V4_Waterfall", 30, -22.5f, 45, -22.5f, "!gf_v4_wf_rock_flg | !gf_v4_wf_fallin_flg"},
};
constexpr Fence kBlocks[] = {
    {"Fld_O3_CraneArea", -25, -29, 15, -16, "gf_ext_o2_locomotivedeparture !gf_ext_o3_locomotivedeparture"},
    {"Fld_O3_TruckArea", -66, -26, -20, -11.6f, "!gf_ext_o3_locomotivedeparture"},
    {"Fld_GB_CircusTent", -10.1f, -125.1f, 11.7f, -105.8f, "", 5},
    {"Fld_B3_Room302", -5.6f, -5.4f, 4.7f, .4f, "cf_b3_movebed302_flg | gf_b3_ghostcollected_flg"},
    {"Fld_B1_RollingLemon", 175, -12.5f, 184, -5, "!gf_b1_rollinglemon_flg"},
    {"Fld_V2_VioletPort", 43, -21.5f, 61, -11.5f, "gs_v2_violetportwhite_flg=0"},
    {"Fld_OB_StartingStation", -51, -48.6f, 176.5f, -35.4f, "gs_ob_forceevent_flg=0-4"},
    {"Fld_OB_StartingStation", -51, -48.6f, 267.5f, -35.4f, "gs_ob_forceevent_flg=15-99"},
    {"Fld_OB_TerminalStation", -104, -6.6f, 53, 6.6f},
    {"Fld_OB_StartingStation", -101, -21, -65.6f, -8, "gs_ob_forceevent_flg=0-4"},
    {"Fld_OB_Train", 94.4f, -5.4f, 94.9f, 1.8f, "", 6.4f}, {"Fld_OB_Train", 102.1f, -5.4f, 102.4f, 1.4f, "", 6.4f},
    {"Fld_OB_Train", 109.6f, -5.4f, 109.9f, 1.4f, "", 6.4f}, {"Fld_OB_Train", 117.1f, -5.4f, 117.6f, 1.8f, "", 6.4f},
    {"Fld_OB_Train", 94.4f, 1.4f, 96.9f, 1.8f, "", 6.4f}, {"Fld_OB_Train", 100.5f, 1.4f, 104.2f, 1.8f, "", 6.4f},
    {"Fld_OB_Train", 108, 1.4f, 111.7f, 1.8f, "", 6.4f}, {"Fld_OB_Train", 115.5f, 1.4f, 117.6f, 1.8f, "", 6.4f},
    {"Fld_OB_Train", 259.1f, 3, 263.3f, 7.2f, "", 7.1f},
};
constexpr const char* kFountain = "RYBVOG";

struct Carried {
    const char *room, *spot;
    Point at;
    const char* when;
};
constexpr Carried kCarried[] = {
    {"Fld_TN_YellowArea", "WhiteKNP", {28, 0, 0}, "gs_tn_openingseq_flg=6-7"},
    {"Fld_O3_CraneArea", "WhiteKNPWhole", {-67.4f, 29.5f, -24.5f}, "gf_ext_o2_locomotivedeparture gs_o3_craneknp_flg=0"},
    {"Fld_B3_Room302", "White51", {-2.95f, 1.25f, -10.5f}, "!gf_b3_ghostcollected_flg"},
    {"Fld_RB_WhiteBackGround", "White01", {0, kNowhere, 0}, ""},
    {"Fld_RB_WhiteBackGround", "White03", {0, kNowhere, 0}, ""},
};

struct Changes {
    const char *room, *when, *nodes;
    float x0 = 0, z0 = 0, x1 = 0, z1 = 0, y = 0;
};
constexpr Changes kChanges[] = {
    {"Fld_V1_", "gf_v1_purifiywater_flg", "~"},
    {"Fld_YB_BattleStage", "", "=Tomei101 =Tomei102 =Tomei103 =Tomei104"},
    {"Fld_B3_Room202", "", "-Bero_S02_Footing"},
    {"Fld_TN_PortArea", "", ".", 24, 12, 36, 24, -10},
    {"Fld_TN_BlueArea", "gf_ext_rb_bridgekinopio_movetown", "", -38, -2.5f, -27, 2.5f, .8f},
    {"Fld_RB_BridgeBreak", "!gf_rb_mtn_bridgebreak_flg", "+Collision_Bridge"},
    {"Fld_R2_KinopioPants", "!gf_ext_r2_funstop !gf_r2_tapebridge_open_flg !#10403", "-Carries_FAN -Carries_TAPE"},
    {"Fld_R2_KinopioPants", "!gf_ext_r2_funstop", "-Carries_FAN -BellowsBridge_"},
    {"Fld_R2_KinopioPants", "!gf_r2_tapebridge_open_flg !#10403", "-Carries_TAPE -WindBridge_"},
    {"Fld_R2_KinopioPants", "", "-BellowsBridge_ -WindBridge_"},
    {"Fld_R3_MagmaEntrance", "gf_r3_dragodonencount_flg", "-Carries_"},
    {"Fld_O2_RingRideMagma", "", "", -17.5f, -302, 17.5f, 20, 0},
    {"Fld_O1_DigSite", "gs_o1_eventstep_flg=0-1", "", 104, -7.5f, 165, -2.5f, 25},
    {"Fld_O1_DigSite", "gs_o1_eventstep_flg=0-1", "", 104, -7.5f, 165, -2.5f, 7.5f},
    {"Fld_O1_DigSite", "gs_o1_eventstep_flg=0-1", "", 125, -7.5f, 165, -2.5f, -21},
    {"Fld_O1_DigSite", "gs_o1_eventstep_flg=2-9", "", 125, -7.5f, 165, -2.5f, 25},
    {"Fld_O1_DigSite", "gs_o1_eventstep_flg=2-9", "", 104, -7.5f, 165, -2.5f, 7.5f},
    {"Fld_O1_DigSite", "gs_o1_eventstep_flg=2-9", "", 125, -7.5f, 165, -2.5f, -21},
    {"Fld_O1_DigSite", "gs_o1_eventstep_flg=10", "", 97.5f, -7.5f, 122, -2.5f, -20.5f},
    {"Fld_O1_DigSite", "gs_o1_eventstep_flg=10", "", 125, -7.5f, 165, -2.5f, -21},
    {"Fld_O1_DigSite", "gs_o1_eventstep_flg=11-255", "", 104, -7.5f, 165, -2.5f, 25},
    {"Fld_O1_DigSite", "gs_o1_eventstep_flg=11-255", "", 97.5f, -7.5f, 122, -2.5f, -20.5f},
    {"Fld_O1_DigSite", "gs_o1_eventstep_flg=11-255", "", 125, -7.5f, 165, -2.5f, -21},
    {"Fld_G1_EnemyStopper", "#12202", "-Hippari_off", 12.5f, -4.5f, 30, .5f, 0},
    {"Fld_G1_EnemyStopper", "#12202", "", 10, -26, 46.5f, -22, 5},
    {"Fld_G1_EnemyStopper", "", "", 10, -26, 46.5f, -22, 5},
    {"Fld_G2_AntsLine", "#12411", "", 37, 7.5f, 53, 12.5f, -1},
    {"Fld_G4_CurtainCall", "#12804 #12805", "", 29, -8, 76, -3, 0},
    {"Fld_G4_CurtainCall", "#12804 #12805", "", 100, -9.5f, 126, -4.5f, 0},
    {"Fld_G4_CurtainCall", "#12804", "", 29, -8, 76, -3, 0},
    {"Fld_G4_CurtainCall", "#12805", "", 100, -9.5f, 126, -4.5f, 0},
    {"Fld_G4_DropCurtain", "#12808", "", 72, -4.5f, 103, .5f, 0},
    {"Fld_Y2_Pitfall", "#11407 | gs_y2_clearnow_flg=7-255", "", 18.7f, -14, 36.3f, -6.4f, 0},
    {"Fld_B2_PrivateBeach", "#8405", "-Tomei104", 112.5f, -10, 125, -5, -2},
    {"Fld_B2_SeaFestival", "#8403", "-Tomei108", 1.8f, 22.5f, 22.5f, 27, 0},
    {"Fld_B1_RollingLemon", "!gf_b1_bridgecomplete_flg", "-Bridge03 -Bridge04 -Bridge05 -Bridge07 -GroundRock11"},
    {"Fld_OB_Train_Boss", "", ".", 356.4f, -5.8f, 371.4f, 5.9f, 16.4f},
    {"Fld_OB_Train_Boss", "", ".", 371.2f, -2, 376.7f, 2, 16.4f},
    {"Fld_OB_Train_Boss", "", ".", 376.5f, -6.5f, 390.5f, 6.5f, 16.4f},
    {"Fld_OB_Train_Boss", "", ".", 390.5f, -4.1f, 416.5f, 4.1f, 16.4f},
    {"Fld_OB_TerminalStation", "", ".", -104, -6.6f, -69, 6.6f, 0},
    {"Fld_OB_Train", "gs_ob_forceevent_flg=0-13", "", 2, -2.5f, 25.5f, 2.5f, 3},
    {"Fld_OB_Train", "gs_ob_forceevent_flg=14-255", "-Carries_Handcar"},
    {"Fld_KP_EntranceHall", "gs_kp_stage_flg=0-3", ".", -5, -85, 5, -75, .1f},
    {"Fld_KP_EntranceHall", "gs_kp_stage_flg=0-3", "-HoleStop .", -8, -34, 8, -15, .1f},
    {"Fld_KP_EntranceHall", "gs_kp_stage_flg=4-5", "-HoleStop .", -8, -34, 8, -15, .1f},
    {"Fld_G3_BasementPipe", "", ".", 50, 5, 70, 10, 2.5f},
    {"Fld_KP_EntranceHall", "gs_kp_stage_flg=6-99", "-Carries_Floor"},
    {"Fld_Y4_DesertCafe", "!gf_y4_desertcafe_isrepairedvastwhite_flg", ".", 55, 1, 174, 73, -2.5f},
    {"Fld_Y4_DesertCafe", "!gf_y4_desertcafe_isrepairedvastwhite_flg", ".", 65, -13, 164, 87, -2.5f},
    {"Fld_Y4_DesertCafe", "!gf_y4_desertcafe_isrepairedvastwhite_flg", ".", 79, -23, 150, 97, -2.5f},
    {"Fld_V2_VioletPort", "gs_v2_violetport_flg=2-99", "-BridgeWall01"},
    {"Fld_VB_DokuroInside", "gf_vb_tenkaibarrel_flg", "", -35, -12.5f, -20, -7.5f, -3},
    {"Fld_KP_ConveyorRoom", "", ".", -52.5f, -30, 15, -25, 2.5f},
    {"Fld_KP_ConveyorRoom", "", ".", -69, -30, -52.5f, -25, 4.4f},
    {"Fld_Y4_SilentZone", "!#11801", "", -28.5f, -15.3f, -16.5f, -15.3f, -1},
    {"Fld_Y4_SilentZone", "!#11801", "^Dokan_HammerInk"},
    {"Fld_Y4_SilentZone", "", "^Dokan_HammerInk"},
    {"Fld_Y2_FallTree", "!#11401", "-Carries_"},
    {"Fld_Y2_WoodSlope", "!#11402", "-Carries_"},
    {"Fld_Y2_LogFactory", "!#11403", "-Carries_"},
    {"Fld_Y4_PipeMaze", "", "^Dokan_HammerInk01 ^Dokan_HammerInk02 ^Dokan_HammerInk03 ^Dokan_HammerInk04 ^Dokan_HammerInk07 ^Dokan_HammerInk08 ^Dokan_HammerInk10 ^Dokan_HammerInk11 ^Dokan_HammerInk12 ^Dokan_HammerInk13 ^Dokan_HammerInk14"},
    {"Fld_Y4_ParasolKinopio", "", "^Dokan_HammerInk01 ^Dokan_HammerInk02 ^Dokan_HammerInk03"},
    {"Fld_Y4_DesertPrison", "", "^Ground03_Floor ^Ground04_Floor ^Ground05_Floor ^Ground06_Floor"},
    {"Fld_R1_Tutorial", "", "^Tomei04 ^Tomei06"},
    {"Fld_R1_KinopioRoom", "", "!Tablecloth !Table_Tomei !TopBoard"},
    {"Fld_O2_TogeEntrance", "gs_o2_fallpillar_flg=3-255 gs_o2_railrepair_flg=0-1", "-Carries_BrokenBridge.Sync_00 ^Ground02_Tomei"},
    {"Fld_O2_TogeEntrance", "", "^Ground02_Tomei"},
    {"Fld_O2_TogeReverse", "gf_o2_togezofloor_flg", "=TogeBase02 -TogeBase"},
    {"Fld_R4_WatchStand", "gs_r4_b_bbl_flg=0-2", "-Carries_Lifter"},
    {"Fld_R4_WatchStand", "gs_r4_b_bbl_flg=3-255", "-Tomei03"},
    {"Fld_R2_KinopioTunic", "!gf_r2_kinopiotunicwhitewater_flg", "+Evt_Ground14 +Evt_Ground15 +Evt_Ground16 +Evt_Ground17 +Evt_Bridge"},
    {"Fld_V3_UzuPort", "gf_v3_uzuportpierlinkblock01_flg gf_v3_uzuportpierlinkblock02_flg gf_v3_uzuportpierlinkblock03_flg gf_v3_uzuportpierlinkblock04_flg", "-BridgeWall", -62.5f, -20, -49, -15, 4.5f},
    {"Fld_V4_Waterfall", "gf_v4_wfr_rided_flg", "-MoveWall_"},
    {"Fld_R2_KinopioTunic", "gf_r2_kinopiotunicwhitewater_flg", "~Evt_Ground14 +Evt_Ground18 +Evt_Ground19 +Evt_BrigdeWater01"},
};

constexpr uint32_t kWood = 6;

struct Turn {
    float m[3][3];
    Turn(float x, float y, float z) {
        const float cx = std::cos(x), sx = std::sin(x), cy = std::cos(y), sy = std::sin(y), cz = std::cos(z), sz = std::sin(z);
        const float all[3][3] = {{cy * cz, sx * sy * cz - cx * sz, cx * sy * cz + sx * sz}, {cy * sz, sx * sy * sz + cx * cz, cx * sy * sz - sx * cz}, {-sy, sx * cy, cx * cy}};
        memcpy(m, all, sizeof m);
    }
    Point operator()(Point p, Point to) const {
        return {m[0][0] * p.x + m[0][1] * p.y + m[0][2] * p.z + to.x, m[1][0] * p.x + m[1][1] * p.y + m[1][2] * p.z + to.y, m[2][0] * p.x + m[2][1] * p.y + m[2][2] * p.z + to.z};
    }
};

void add_object(Mesh& mesh, const Bytes& b, const std::string& name, uint32_t material, bool belt, Point at, Point turn) {
    static const char kMark[] = "DEADBEEF";
    auto found = std::search(b.begin(), b.end(), kMark, kMark + 8);
    if (found == b.end()) return;
    constexpr float kDegree = 3.14159265f / 180;
    const Turn whole(turn.x * kDegree, turn.y * kDegree, turn.z * kDegree);
    uint64_t mark = found - b.begin(), p = mark + 136 + 12 * (uint64_t)u32(b, mark + 68) + 24 * (uint64_t)u32(b, mark + 72);
    uint32_t count = u32(b, p + 8);
    p += 36;
    Point lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
    for (uint32_t i = 0; i < count; i++) {
        const uint64_t vertices = u32(b, p + 84), triangles = u32(b, p + 88), first = p + 152, faces = first + 12 * vertices, end = faces + 24 * triangles;
        if (end > b.size()) return;
        const Point off{f32(b, p + 104), f32(b, p + 108), f32(b, p + 112)};
        const Turn part(f32(b, p + 116), f32(b, p + 120), f32(b, p + 124));
        const uint32_t node = (uint32_t)mesh.nodes.size();
        std::string piece((const char*)&b[p + 16], 64);
        piece.resize(strlen(piece.c_str()));
        if (size_t hidden = piece.find("Tomei"); hidden != std::string::npos) piece.resize(hidden);
        mesh.nodes.push_back({name + "." + piece, (u32(b, p + 8) & ~0x2042u) | (piece.find("Battle") != std::string::npos), material});
        for (uint64_t t = faces; t < end; t += 24) {
            Face face;
            face.node = node;
            face.normal = whole(part({f32(b, t + 12), f32(b, t + 16), f32(b, t + 20)}, {}), {});
            bool ok = true;
            for (int k = 0; k < 3; k++) {
                const uint64_t v = u32(b, t + 4 * k);
                if (!(ok = ok && v < vertices)) break;
                const Point q = part({f32(b, first + 12 * v), f32(b, first + 12 * v + 4), f32(b, first + 12 * v + 8)}, off);
                lo = {std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z)}, hi = {std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z)};
                face.p[k] = whole(q, at);
            }
            if (ok && !belt) mesh.faces.push_back(face);
        }
        p = end;
    }
    if (!belt || lo.x > hi.x) return;
    mesh.nodes.back().flags = 0;
    const Point a = whole({lo.x, hi.y, lo.z}, at), c = whole({hi.x, hi.y, hi.z}, at), up = whole({0, 1, 0}, {});
    const uint32_t node = (uint32_t)mesh.nodes.size() - 1;
    mesh.faces.push_back({{a, c, whole({hi.x, hi.y, lo.z}, at)}, up, node});
    mesh.faces.push_back({{a, whole({lo.x, hi.y, hi.z}, at), c}, up, node});
}

void ends(const Mesh& mesh, uint32_t from, std::vector<Point>& out) {
    Point sum{}, far{};
    float n = 0, best = 0;
    auto each = [&](auto f) {
        for (const Face& t : mesh.faces)
            if (t.node >= from && t.normal.y > .7f)
                for (const Point& p : t.p) f(p);
    };
    each([&](const Point& p) { sum = {sum.x + p.x, sum.y + p.y, sum.z + p.z}, n++; });
    if (!n) return;
    const Point mid{sum.x / n, sum.y / n, sum.z / n};
    each([&](const Point& p) {
        if (float d = std::hypot(p.x - mid.x, p.z - mid.z); d > best) best = d, far = p;
    });
    if (best < 1) return;
    const float k = (best + 4) / best;
    for (float side : {k, -k}) out.push_back({mid.x + (far.x - mid.x) * side, mid.y + 1, mid.z + (far.z - mid.z) * side});
}

struct Carrier {
    const char* id;
    uint32_t material;
    bool belt;
    float rise;
};
constexpr Carrier kCarriers[] = {
    {"B_Bridge", kWood}, {"B_CrystalRock", 0}, {"B_Pitfall_BaseHall", 0}, {"KP_Conveyor_Long", 0, true}, {"KP_Fall_Board", kWood}, {"KP_Floor", 0}, {"KP_Hallway", 0},
    {"O_Broken_Bridge", kWood}, {"O_Lift", kWood}, {"O_Move_Foothold", kWood}, {"R_BellowsBridge", kWood}, {"R_Conveyor", 0, true}, {"R_LavaRock_UpDown", 0, false, 5.5f}, {"R_LavaRock_Thick_UpDown", 0, false, 4}, {"R_LavaRock_", 0},
    {"R_RockBreak", 0}, {"R_WindBridge", kWood}, {"V_Barrel", kWood}, {"V_BasculeBridge", kWood}, {"V_Lift", kWood}, {"V_LotusLeafL", 0}, {"V_PirateShip", kWood}, {"V_SlideFloor", 0}, {"V_WoodDebris", kWood},
    {"Y_BreakSlope", kWood}, {"Y_Dokan_RollA", 0}, {"Y_SandSurface_ParasolKinopio", 14}, {"Y_Elevator", kWood}, {"Y_Log_Tenkai", kWood},
};
bool carries(const Carrier& k, const std::string& id) { return starts(id, k.id) && !starts(id, "V_Barrel_"); }

void change(Mesh& mesh, const Changes& to) {
    constexpr uint32_t kWater = 5, kPoison = 7, kDeepPoison = 16, kSlide = 0x2000;
    std::istringstream in(to.nodes);
    for (std::string w; in >> w;)
        for (Node& n : mesh.nodes) {
            if (w[0] == '^') continue;
            if (w[0] == '-') {
                if (starts(n.name, w.c_str() + 1)) n.flags |= 1;
                continue;
            }
            if (w == "~" ? n.material != kPoison && n.material != kDeepPoison : !starts(n.name, w.c_str() + 1)) continue;
            if (w[0] == '=') n.name = "Now", n.flags = 0;
            if (w[0] == '!') n.flags |= kSlide;
            if (w[0] == '~') n.material = kWater;
            if (w.size() > 1 && w[0] == '+') n.name = "Now_" + n.name;
        }
    const uint32_t node = (uint32_t)mesh.nodes.size();
    mesh.nodes.push_back((" " + std::string(to.nodes) + " ").find(" . ") != std::string::npos ? Node{"Ground", 0, 0} : Node{"Now_Bridge", 0, kWood});
    in = std::istringstream(to.nodes);
    for (std::string w; in >> w;)
        if (w[0] == '^')
            for (Face& f : mesh.faces)
                if (f.normal.y > .7f && mesh.nodes[f.node].name == w.substr(1)) f.node = node;
    if (to.x0 == to.x1) return;
    if (to.z0 == to.z1) {
        constexpr float kTall = 40, kDeep = 12;
        const Point a{to.x0, to.y, to.z0}, b{to.x1, to.y, to.z0}, c{to.x1, to.y + kTall, to.z0}, d{to.x0, to.y + kTall, to.z0};
        mesh.faces.push_back({{a, b, c}, {0, 0, 1}, node});
        mesh.faces.push_back({{a, c, d}, {0, 0, 1}, node});
        std::erase_if(mesh.placed, [&](const Point& p) { return p.x > to.x0 && p.x < to.x1 && p.z < to.z0 && p.z > to.z0 - kDeep; });
        return;
    }
    Point a{to.x0, to.y, to.z0}, b{to.x1, to.y, to.z0}, c{to.x1, to.y, to.z1}, d{to.x0, to.y, to.z1};
    mesh.faces.push_back({{a, c, b}, {0, 1, 0}, node});
    mesh.faces.push_back({{a, d, c}, {0, 1, 0}, node});
}

void shut(Mesh& mesh, std::vector<Point>& seeds, std::vector<Mark>& marks, Point door, float turn) {
    constexpr float kHalf = 6, kBehind = 1.5f, kBefore = 3, kRoom = 12, kTall = 40;
    const float x = std::sin(turn * 3.14159265f / 180), z = std::cos(turn * 3.14159265f / 180);
    const Point m{door.x - kBehind * x, door.y - 1, door.z - kBehind * z};
    const Point a{m.x - kHalf * z, m.y, m.z + kHalf * x}, b{m.x + kHalf * z, m.y, m.z - kHalf * x}, up{0, kTall, 0};
    for (Point& s : seeds)
        if (s.x == door.x && s.y == door.y && s.z == door.z) s = {door.x + kBefore * x, door.y, door.z + kBefore * z};
    for (Mark& m : marks)
        if (std::fabs((m.at[0] - door.x) * x + (m.at[2] - door.z) * z) < .5f) m.at[0] += kBefore * x, m.at[2] += kBefore * z;
    std::erase_if(mesh.placed, [&](const Point& p) {
        const float past = (door.x - p.x) * x + (door.z - p.z) * z, off = (p.x - door.x) * z - (p.z - door.z) * x;
        return past > 0 && past < kRoom && std::fabs(off) < kRoom / 2;
    });
    const uint32_t node = (uint32_t)mesh.nodes.size();
    mesh.nodes.push_back({"Door", 0, 0});
    mesh.faces.push_back({{a, b, {b.x, b.y + up.y, b.z}}, {x, 0, z}, node});
    mesh.faces.push_back({{a, {b.x, b.y + up.y, b.z}, {a.x, a.y + up.y, a.z}}, {x, 0, z}, node});
}

struct Island {
    const char* room;
    Point at;
};
constexpr Island kIslands[] = {{"Fld_OB_TerminalStation", {0, 6, 12}}, {"Fld_OB_TerminalStation", {60, 1, 13}}, {"Fld_G4_CurtainCall", {82, 0, -5}}, {"Fld_G4_DropCurtain", {63, 0, -4}}, {"Fld_G3_DotStart", {10, 0, 100}}, {"Fld_G3_BackRoad", {45, 0, 100}},
    {"Fld_G3_SkyWalk", {160, 0, 100}}, {"Fld_G3_SkyWalk", {210, 0, 100}}, {"Fld_KP_PaintPlant", {0, 0, 13}}, {"Fld_KP_PaintPlant", {50, 18, -8}}};

constexpr const char* kLoose[] = {
    "Artwork", "ArtWork", "BLOCK_", "BOM", "Baby", "Barrel_Small", "Bedspread", "Blind", "Board", "Book", "Bowl", "Bridge", "Bush", "Candle", "Crane", "CrystalRock", "Curtain", "Decoration", "Display", "Dokan", "Door", "Dossun",
    "Elevator", "Elevetor", "Fall", "Flag", "Flower", "Foothold", "Grass", "HTA", "HTB", "Handcar", "Lava", "Leaves", "Lift", "Lotus", "Magnum", "PaintStar", "Picture", "PirateShip", "Pizza", "Poster", "RockBreak", "RollGate", "SandHill",
    "Sapling", "Seed", "Sign", "SlidDoor", "SlideWall", "Sound", "Tenkai", "Water", "Wave", "Weed", "Wheel", "Window", "_Dot", "_SL",
};
constexpr const char* kFixtures[] = {
    "Barrel", "BigFirePot", "BigStatue", "Box", "Bucket", "Chair", "Container", "Desk", "Mast", "MiniChair", "Pillar", "Piller", "Planter", "PuzzleCol", "Sandbag", "SandBag", "Shelf", "Sofa", "Statue",
    "StationPillar", "Stove", "Table", "Throne", "TrainingMachine", "pole",
};
constexpr const char* kHills[][2] = {{"Fld_G2_AntsLine", "Ground02"}, {"Fld_V1_BigFlower", "PuzzleCol01"}, {"Fld_V1_BigFlower", "PuzzleCol02"}};
constexpr const char* kStands[][3] = {
    {"Fld_G1_GiantCoin", "Coin_Giant", "gs_g1_giantcoin_flg=0-4"},
    {"Fld_G2_BigTurnip", "Dokan_Big", "gs_g2_bigturnip_flg=0-2"},
    {"Fld_B3_Room302", "Bed_01", "!cf_b3_movebed302_flg !gf_b3_ghostcollected_flg"},
    {"Fld_V2_VioletPort", "BarrierBlock0", "gs_v2_violetportwhite_flg=0"},
    {"Fld_V2_VioletPort", "BarrierBlock1", "gs_v2_violetportwhite_flg=0"},
    {"Fld_OB_PassingTrain", "Dossun", "gs_ob_forceevent_flg=0-3"},
};
constexpr const char* kGone[] = {"BLOCK", "Box", "Break", "Cage", "Fence", "Gate", "HideRoom", "Wall"};

std::vector<Point> hull(std::vector<Point> p) {
    std::sort(p.begin(), p.end(), [](Point a, Point b) { return a.x != b.x ? a.x < b.x : a.z < b.z; });
    std::vector<Point> out;
    for (int side = 0; side < 2; side++) {
        const size_t first = out.size();
        for (const Point& q : p) {
            while (out.size() > first + 1) {
                const Point a = out[out.size() - 2], b = out.back();
                if ((b.x - a.x) * (q.z - a.z) - (b.z - a.z) * (q.x - a.x) > 1e-4f) break;
                out.pop_back();
            }
            out.push_back(q);
        }
        out.pop_back();
        std::reverse(p.begin(), p.end());
    }
    return out;
}

float beside(Point p, Point a, Point b) {
    const float x = b.x - a.x, z = b.z - a.z, all = x * x + z * z, t = all > 0 ? std::clamp(((p.x - a.x) * x + (p.z - a.z) * z) / all, 0.f, 1.f) : 0;
    return std::hypot(a.x + t * x - p.x, a.z + t * z - p.z);
}

float ground_at(const Ground& room, Point p, float low, float high) {
    float best = kNowhere;
    for (size_t i = 0; i < room.kinds.size(); i++) {
        const float* f = &room.floor[9 * i];
        if (room.kinds[i] == Obstacle || room.kinds[i] == Drop) continue;
        float s[3], all = 0;
        for (int k = 0; k < 3; k++) {
            const float *a = f + 3 * k, *b = f + 3 * ((k + 1) % 3);
            all += s[k] = (b[0] - a[0]) * (p.z - a[2]) - (b[2] - a[2]) * (p.x - a[0]);
        }
        if (std::fabs(all) < 1e-6f || std::min({s[0] / all, s[1] / all, s[2] / all}) < 0) continue;
        const float y = (s[0] * f[7] + s[1] * f[1] + s[2] * f[4]) / all;
        if (y >= low && y <= high) best = std::max(best, y);
    }
    return best;
}

bool has(const std::string& name, const char* word) { return name.find(word) != std::string::npos; }

bool is_fence(const std::string& name) { return has(name, "Fence") || has(name, "Fance"); }

bool is_fixture(const std::string& name) {
    if (has(name, "Tomei") || starts(name, "Evt_")) return false;
    return is_fence(name) || std::any_of(std::begin(kFixtures), std::end(kFixtures), [&](const char* k) { return starts(name, k); });
}

Ground around(const Ground& room, const std::vector<Point>& points) {
    constexpr float kReach = 4;
    const auto [west, east] = std::minmax_element(points.begin(), points.end(), [](Point a, Point b) { return a.x < b.x; });
    const auto [north, south] = std::minmax_element(points.begin(), points.end(), [](Point a, Point b) { return a.z < b.z; });
    Ground near;
    for (size_t i = 0; i < room.kinds.size(); i++) {
        const float* f = &room.floor[9 * i];
        if (std::max({f[0], f[3], f[6]}) < west->x - kReach || std::min({f[0], f[3], f[6]}) > east->x + kReach || std::max({f[2], f[5], f[8]}) < north->z - kReach || std::min({f[2], f[5], f[8]}) > south->z + kReach) continue;
        near.floor.insert(near.floor.end(), f, f + 9);
        near.kinds.push_back(room.kinds[i]);
    }
    return near;
}

std::vector<float> footprint(const Ground& room, const Mesh& object, const std::vector<Mark>* marks) {
    constexpr uint32_t kNotForMario = 0x111010d | 0x8000;
    constexpr float kStep = 1.2f, kBody = 3.4f, kLeast = 3, kMost = 14, kHedge = 14.5f;
    std::vector<float> out;
    float foot = 1e9f;
    for (const Face& f : object.faces)
        for (const Point& p : f.p) foot = marks ? foot : std::min(foot, p.y);
    for (uint32_t node = 0; node < object.nodes.size(); node++) {
        if (object.nodes[node].flags & kNotForMario) continue;
        const bool fence = marks && is_fence(object.nodes[node].name);
        float low = 1e9f, high = -1e9f;
        std::vector<Point> walls;
        for (const Face& f : object.faces)
            if (f.node == node && f.normal.y < .7f)
                for (const Point& p : f.p) walls.push_back(p), low = std::min(low, p.y), high = std::max(high, p.y);
        if (walls.empty()) continue;
        low = std::min(low, foot) - (fence ? kBody : 1);
        Point middle{};
        for (const Point& p : walls) middle.x += p.x / walls.size(), middle.z += p.z / walls.size();
        const Ground near = around(room, walls);
        float level = ground_at(near, middle, low, marks ? high - kStep : high);
        for (size_t i = 0; i < walls.size() && level <= kNowhere; i++) level = ground_at(near, walls[i], low, high - kStep);
        if (level <= kNowhere) continue;
        size_t over = 0;
        for (const Point& p : walls) over += ground_at(near, {.9f * p.x + .1f * middle.x, 0, .9f * p.z + .1f * middle.z}, low, high - kStep) > kNowhere;
        if (marks && 2 * over < walls.size()) continue;
        std::vector<Point> at;
        std::vector<std::pair<Point, Point>> sides;
        for (size_t i = 0; i < walls.size(); i += 3) {
            const size_t first = at.size();
            for (int k = 0; k < 3; k++) {
                const Point a = walls[i + k], b = walls[i + (k + 1) % 3];
                float from = 0, to = 1;
                for (float edge : {level + .3f, level + kBody}) {
                    const bool under = edge < level + 1;
                    const float da = under ? a.y - edge : edge - a.y, db = under ? b.y - edge : edge - b.y;
                    if (da < 0 && db < 0) from = 2;
                    else if (da < 0) from = std::max(from, da / (da - db));
                    else if (db < 0) to = std::min(to, da / (da - db));
                }
                if (from > to) continue;
                for (float t : {from, to}) at.push_back({a.x + t * (b.x - a.x), level, a.z + t * (b.z - a.z)});
            }
            if (first == at.size()) continue;
            for (size_t k = first; k < at.size(); k++)
                for (size_t n = k + 1; n < at.size() && at.size() == first + 6; n++) sides.push_back({at[k], at[n]});
            auto [from, to] = std::minmax_element(at.begin() + first, at.end(), [](Point a, Point b) { return a.x + .37f * a.z < b.x + .37f * b.z; });
            sides.push_back({*from, *to});
        }
        if (at.size() < 3) continue;
        at = hull(at);
        float wide = 0;
        for (const Point& a : at)
            for (const Point& b : at) wide = std::max(wide, std::hypot(a.x - b.x, a.z - b.z));
        if (!fence && (at.size() < 3 || wide < kLeast)) continue;
        auto holds = [&](const Mark& m) {
            if (m.kind != Exit) return false;
            const Point p{m.at[0], 0, m.at[2]};
            bool in = true;
            for (size_t i = 0; i < at.size(); i++) {
                const Point a = at[i], b = at[(i + 1) % at.size()];
                if (beside(p, a, b) < 1) return true;
                in = in && (b.x - a.x) * (p.z - a.z) - (b.z - a.z) * (p.x - a.x) > 0;
            }
            return in;
        };
        if (marks && !fence && (wide > (starts(object.nodes[node].name, "PuzzleCol") ? kHedge : kMost) || std::any_of(marks->begin(), marks->end(), holds))) continue;
        float rim = 0, open = 0;
        for (size_t i = 0; i < at.size(); i++) {
            const Point a = at[i], b = at[(i + 1) % at.size()];
            const float length = std::hypot(b.x - a.x, b.z - a.z);
            rim += length;
            for (float t = .05f; t < 1; t += .1f) {
                const Point p{a.x + t * (b.x - a.x), level, a.z + t * (b.z - a.z)};
                open += std::none_of(sides.begin(), sides.end(), [&](const auto& s) { return beside(p, s.first, s.second) < 1; }) ? length / 10 : 0;
            }
        }
        if (fence || open > .4f * rim) {
            for (const auto& [a, b] : sides) {
                const float length = std::hypot(b.x - a.x, b.z - a.z), x = .4f * (b.z - a.z) / length, z = .4f * (a.x - b.x) / length;
                if (length < .1f) continue;
                const Point m{(a.x + b.x) / 2, 0, (a.z + b.z) / 2};
                if (marks && ground_at(near, {m.x - 4 * x, 0, m.z - 4 * z}, low, high) <= kNowhere && ground_at(near, {m.x + 4 * x, 0, m.z + 4 * z}, low, high) <= kNowhere) continue;
                const Point q[] = {{a.x - x, 0, a.z - z}, {a.x + x, 0, a.z + z}, {b.x + x, 0, b.z + z}, {b.x - x, 0, b.z - z}};
                for (int k : {0, 1, 2, 0, 2, 3}) out.insert(out.end(), {q[k].x, level + kBody, q[k].z});
            }
            continue;
        }
        for (size_t i = 1; i + 1 < at.size(); i++)
            for (const Point& p : {at[0], at[i], at[i + 1]}) out.insert(out.end(), {p.x, level + kBody, p.z});
    }
    return out;
}

template <class Wanted>
Mesh parts(const Mesh& all, Wanted wanted, float fine = 10) {
    Mesh out;
    std::map<std::tuple<uint32_t, int, int, int>, int> seen;
    std::vector<int> to;
    auto root = [&](int i) {
        while (to[i] != i) i = to[i] = to[to[i]];
        return i;
    };
    std::vector<uint8_t> takes;
    for (const Node& n : all.nodes) takes.push_back(wanted(n.name));
    for (const Face& f : all.faces) {
        if (!takes[f.node]) continue;
        const int me = (int)to.size();
        to.push_back(me);
        for (const Point& p : f.p) {
            auto [at, fresh] = seen.try_emplace({f.node, (int)std::lround(p.x * fine), (int)std::lround(p.y * fine), (int)std::lround(p.z * fine)}, me);
            if (!fresh) to[root(me)] = root(at->second);
        }
        out.faces.push_back(f);
    }
    std::map<int, uint32_t> nodes;
    for (size_t i = 0; i < out.faces.size(); i++) {
        auto [at, fresh] = nodes.try_emplace(root((int)i), (uint32_t)out.nodes.size());
        if (fresh) out.nodes.push_back(all.nodes[out.faces[i].node]);
        out.faces[i].node = at->second;
    }
    return out;
}

struct Team {
    const char *name, *spelled;
    int size;
};
constexpr Team kTeams[] = {{"pink", "RCKPink", 4}, {"green", "RCKGreen", 7}, {"yellow", "RCKYellow", 12}, {"blue", "RCKBlue", 19}, {"red", "RCKRed", 21}};
constexpr const char* kTeamKind = "VGYBR";

struct Found {
    const char* course;
    int team, first, last;
};
constexpr Found kFound[] = {
    {"R1", 0, 0, 0}, {"Y1", 0, 1, 1}, {"Y2", 0, 2, 2}, {"B2", 0, 3, 3}, {"B1", 1, 0, 6},
    {"G2", 2, 0, 0}, {"V1", 2, 1, 1}, {"YB", 2, 2, 4}, {"Y4", 2, 5, 5}, {"V2", 2, 6, 10}, {"R3", 2, 11, 11},
    {"O2", 3, 0, 0}, {"V2", 3, 1, 1}, {"BB", 3, 2, 16}, {"V4", 3, 17, 17}, {"O4", 3, 18, 18},
    {"GB", 4, 0, 0}, {"OB", 4, 1, 13}, {"R3", 4, 14, 14}, {"R4", 4, 15, 16}, {"G3", 4, 17, 17}, {"G4", 4, 18, 19}, {"TN", 4, 20, 20},
};
constexpr int heads(int team, int member) { return team == 3 && member == 11 ? 6 : team == 4 && member == 3 ? 30 : 1; }

int rescued(const std::string& name) {
    for (int t = 0; t < 5; t++) {
        size_t at = name.find(kTeams[t].spelled);
        if (at != 0 && (at != 6 || !starts(name, "Rescue"))) continue;
        std::string rest = name.substr(at + strlen(kTeams[t].spelled));
        if (rest == "Captain") return kRescue + 64 * t;
        if (rest.size() == 6 && !rest.compare(2, 2, "To")) rest.resize(2);
        if (rest.size() != 2 || !isdigit((uint8_t)rest[0]) || !isdigit((uint8_t)rest[1])) return -1;
        int n = std::stoi(rest);
        if (t == 3 && n > 10) n = n < 17 ? 11 : n - 5;
        if (t == 4 && n > 2) n = n < 33 ? 3 : n - 29;
        return n > 0 && n < kTeams[t].size ? kRescue + 64 * t + n : -1;
    }
    return -1;
}

template <class Flag, class Score>
When rules(const std::string& when, Flag flag, Score score) {
    When out(1);
    std::istringstream in(when);
    for (std::string w; in >> w;) {
        if (w == "|") {
            out.emplace_back();
            continue;
        }
        Rule r{-1, 1, 1};
        if (w[0] == '@') {
            for (int t = 0; t < 5; t++)
                if (starts(w.substr(1), kTeams[t].name)) {
                    const std::string n = w.substr(1 + strlen(kTeams[t].name));
                    r = n == "*" ? Rule{kRescue + 64 * t, 1, 1} : Rule{kRescue + 64 * t + std::stoi(n), 0, 0};
                    for (int k = 1; n == "*" && k < kTeams[t].size; k++) out.back().push_back({kRescue + 64 * t + k, 1, 1});
                }
        } else if (size_t is = w.find('='); is != std::string::npos) {
            size_t to = w.find('-', is);
            r = {score(w.substr(0, is)), std::stoi(w.substr(is + 1)), std::stoi(w.substr((to == std::string::npos ? is : to) + 1))};
        } else {
            bool off = w[0] == '!';
            r = {w[off] == '#' ? std::stoi(w.substr(off + 1)) : flag(w.substr(off)), !off, !off};
        }
        if (r.what < 0) return {};
        out.back().push_back(r);
    }
    return out;
}

struct Opens {
    const char *room, *exit, *when;
};
constexpr Opens kOpens[] = {
    {"Fld_B2_BigWave", "Bero_SE01", "gf_b2_sailing_event_flg"},
    {"Fld_B2_SeaFestival", "Bero_E01", "gate_01"},
    {"Fld_B3_Front", "Bero_N01", "white51"},
    {"Fld_B3_SecondFloor", "Door_01", "cf_b3_cut201_flg | gf_b3_ghostcollected_flg"},
    {"Fld_B3_SecondFloor", "Door_02", "cf_b3_blockbreak202_flg | gf_b3_ghostcollected_flg"},
    {"Fld_B3_ThirdFloor", "Door_01", "!cf_b3_301cleanknpinroom_flg"},
    {"Fld_B3_Room302", "Bero_S02", "cf_b3_movebed302_flg | gf_b3_ghostcollected_flg"},
    {"Fld_B4_BaseGate", "Bero_N01", "#8801"},
    {"Fld_B4_BaseHall", "EntryPipe", "gf_b4_firstentrypipe_flg"},
    {"Fld_BB_TrainingRoom", "Dokan01", "#9004"},
    {"Fld_GB_CircusTent", "Bero_N01", "gf_gb_circustent_isopened"},
    {"Fld_KP_EntranceHall", "Bero_S02", "gs_kp_stage_flg=4 | gs_kp_stage_flg=0-6 cf_kp_runpitfall_flg"},
    {"Fld_KP_EntranceHall", "Bero_S04", "gs_kp_stage_flg=6"},
    {"Fld_O2_TogeEntrance", "Bero_N01", "gf_o2_togezogate_flg"},
    {"Fld_O3_CraneArea", "Bero_W01", "gf_ext_o2_locomotivedeparture"},
    {"Fld_O4_VipRoom", "Bero_W01", "gf_o4_clear_viproom_flg"},
    {"Fld_OB_StartingStation", "Bero_E01", "gs_ob_forceevent_flg=0-14"},
    {"Fld_RB_WhiteBackGround", "Bero_N01", "gf_rb_hugewhite_repair_flg"},
    {"Fld_RB_WhiteBackGround", "Bero_N02", "gf_rb_hugewhite_repair_flg"},
    {"Fld_V3_KinopioHouse", "Dokan01", "white01"},
    {"Fld_V3_KinopioRoom", "Bero_NE01", "?"},
    {"Fld_V3_KinopioRoom", "Door_KnobLA1", "gs_v3_whirlingwave_flg=2-255"},
    {"Fld_Y2_GiantGate", "Bero_N01", "gs_y2_giantgate_flg=6-255"},
    {"Fld_YB_ElevatorHall", "Door_05", "gf_yb_room4box_flg"},
    {"Fld_YB_ReceptionDesk", "Bero_E01", "gf_yb_battleroyalentry_flg | gf_yb_bossbattlewin_flg | gf_yb_rece1_flg"},
    {"Fld_YB_WaitingRoom4", "Bero_N04", "?"},
    {"Fld_YB_WaitingRoom4", "Bero_S04", "gf_yb_room4box_flg"},
    {"Fld_B1_CaveEntrance", "Dokan01", "gs_b1_dokanevent_flg=4-99"},
    {"Fld_B3_Front", "Bero_E02", "?"},
    {"Fld_G2_AntsLine", "Dokan01", "gf_g2_minidokan_flg"},
    {"Fld_G2_BigTurnip", "Dokan01", "gf_g2_bigturnippulldokan_flg"},
    {"Fld_KP_EntranceHall", "Bero_N01", "gs_kp_stage_flg=7-11 gf_kp_opendoor_flg"},
    {"Fld_KP_EntranceHall", "Dokan01", "?"},
    {"Fld_KP_PaintWave", "Bero_W01", "?"},
    {"Fld_KP_ProductionLine", "Bero_E01", "?"},
    {"Fld_V4_ToudaiPort", "DoorA00", "gs_v4_eventphase=3-255"},
    {"Fld_V4_Waterfall", "Bero_E01", "gs_v4_eventphase=5-255"},
    {"Fld_VB_OtakaraPort", "Bero_W01", "gf_vb_dokuroholer_flg"},
    {"Fld_VB_OtakaraPort", "Bero_E01", "gf_vb_dokuroholel_flg"},
    {"Fld_VB_OtakaraPort", "Dokan01", "gf_vb_flipdokan_flg"},
    {"Fld_VB_OtakaraRoom", "Bero_S01", "gf_vb_treasureboxa_flg"},
    {"Fld_KP_EntranceHall", "Bero_S01", "gs_kp_stage_flg=0-6 | gs_kp_stage_flg=12-99"},
    {"Fld_O1_DigSite", "Bero_W02", "gs_o1_eventstep_flg=10-99"},
    {"Fld_O4_Hall", "Bero_N01", "gf_o4_garcon_move_door_flg"},
    {"Fld_O4_Hall", "Bero_W01", "gf_o4_first_enter_viproom_flg"},
    {"Fld_O4_TheRestaurant", "Bero_NE01", "gf_o4_clear_viproom_flg"},
    {"Fld_R1_Tutorial", "Door_KnobR", "gf_ext_r1_knpcrowd"},
    {"Fld_R3_MagmaPond", "Dokan01A", "white01"},
    {"Fld_TN_BlueArea", "Door_N02", "gf_tn_enterpostoffice_flg"},
    {"Fld_TN_YellowArea", "Door_N01", "gf_tn_firstguesthouse_flg"},
    {"Fld_Y1_DepthPipe", "Dokan05A", "depthpipe"},
    {"Fld_Y1_ExtendPipe", "Dokan03A", "extendpipe"},
    {"Fld_Y4_DesertCafe", "Bero_PainkyLost", "gf_y4_desertcafe_isrepairedvastwhite_flg"},
    {"Fld_Y4_DesertPrison", "Dokan_02A", "gf_y4_isclearedcloggedpipe_flg"},
    {"Fld_Y4_DesertCafe", "Dokan_02A", "gf_y4_isclearedcloggedpipe_flg"},
    {"Fld_Y4_PainkyLost", "Dokan_01A", "white06"},
    {"Fld_Y4_SilentZone", "Dokan_02A", "white01 white08"},
};

struct Sign {
    const char *room, *exit;
    char kind;
    const char* when;
    Point at = {0, kNowhere, 0};
};
constexpr char item(int n) { return n + 1; }
constexpr Sign kSigns[] = {
    {"Fld_TN_BlueArea", "Door_N01", 'c', "gf_tn_clerkknp_flg"},
    {"Fld_TN_BlueArea", "Door_N02", 't', "gf_tn_enterpostoffice_flg"},
    {"Fld_TN_BlueArea", "", 'x', "gf_ext_r2_paperyze_ok gf_tn_repairofficesignboard_flg gf_tn_checkbluestar !gf_tn_paperyzesuccessblue", {-54.1f, 0, -3}},
    {"Fld_TN_YellowArea", "Door_N01", 'q', "gf_tn_firstguesthouse_flg !gf_ext_getr_penkistar"},
    {"Fld_TN_YellowArea", "Door_N01", 'h', "gf_tn_firstguesthouse_flg gf_ext_getr_penkistar"},
    {"Fld_TN_YellowArea", "Door_N02", 'i', "gs_tn_openingseq_flg=8-255"},
    {"Fld_TN_YellowArea", "Door_N02", 'd', "gf_tn_galleryopen_flg"},
    {"Fld_TN_StoreRoom", "Elevator", 'd', "gf_tn_galleryopen_flg"},
    {"Fld_TN_GalleryHall", "Door_N01", 'k', ""},
    {"Fld_TN_GalleryHall", "Door_N02", 'e', ""},
    {"Fld_TN_GalleryHall", "Door_N03", 'f', ""},
    {"Fld_TN_GalleryHall", "Door_W01", 'a', ""},
    {"Fld_TN_GalleryHall", "Door_E01", 'u', ""},
    {"Fld_TN_PortArea", "", 'w', "gs_tn_twistknp_flg=2-255"},
    {"Fld_TN_Shop", "", 'c', "gf_tn_clerkknp_flg"},
    {"Fld_TN_PostOffice", "", 't', "gf_tn_enterpostoffice_flg"},
    {"Fld_TN_StoreRoom", "", 'i', "gs_tn_openingseq_flg=8-255"},
    {"Fld_TN_GalleryHall", "", 'd', "gf_tn_galleryopen_flg"},
    {"Fld_TN_GuestHouse", "", 'q', "gf_tn_firstguesthouse_flg !gf_ext_getr_penkistar"},
    {"Fld_TN_GuestHouse", "", 'h', "gf_tn_firstguesthouse_flg gf_ext_getr_penkistar"},
    {"Fld_TN_YellowArea", "Sprout_Pot", item(57), "gs_ext_substory_progress=2 | gs_ext_substory_progress=4 | gs_ext_substory_progress=6 | gs_ext_substory_progress=8 | gs_ext_substory_progress=14 | gs_ext_substory_progress=16"},
    {"Fld_RB_TowerGate", "", item(57), "gs_ext_substory_progress=18", {0, 12.5f, -27}},
    {"Fld_O1_DigSite", "", item(57), "gs_ext_substory_progress=12", {194.6f, 92.1f, -46.5f}},
    {"Fld_B1_CaveEntrance", "", 'x', "gf_ext_r2_paperyze_ok gs_b1_dokanevent_flg=1 !gf_paperyze_b1_caveentrance_caveentrance", {48, -10, 0}},
    {"Fld_B1_RollingLemon", "", 'x', "gf_ext_r2_paperyze_ok !gf_paperyze_b1_rollinglemon_ck_rollinglemon", {108, 12.6f, -6}},
    {"Fld_B1_SlopingRoad", "", 'x', "gf_ext_r2_paperyze_ok !gf_b1_paperyzewaterfall_flg", {44.4f, 0.3f, 7.9f}},
    {"Fld_B2_BigWave", "", 'x', "gf_ext_r2_paperyze_ok gs_b2_kknp_stranding_flg=1", {55.6f, 0, -98.4f}},
    {"Fld_B2_PrivateBeach", "", 'x', "gf_ext_r2_paperyze_ok", {103, -2, -3}},
    {"Fld_B2_SeaFestival", "", 'x', "gf_ext_r2_paperyze_ok !gf_ext_luigi_b", {79, 0, -52.7f}},
    {"Fld_B3_DiningRoom", "", 'x', "gf_ext_r2_paperyze_ok gf_b3_ghostcollected_flg !gf_b3_attainghost_flg", {-9.5f, 0, -18.6f}},
    {"Fld_B3_SecondFloor", "", 'x', "gf_ext_r2_paperyze_ok !gf_b3_ghostcollected_flg !cf_b3_cut201_flg", {-55, 0, 24}},
    {"Fld_BB_CafeSpace", "", 'x', "gf_ext_r2_paperyze_ok !gf_bb_cafespace_paperyzeok_flg", {10.1f, 5, -11.4f}},
    {"Fld_BB_ShuffleFence", "", 'x', "gf_ext_r2_paperyze_ok !gf_paperyze_bb_shufflefence_shufflefence", {0.2f, -50, -88.8f}},
    {"Fld_G2_AntsLine", "", 'x', "gf_ext_r2_paperyze_ok !gf_g2_minidokan_flg", {96, -2, 18.4f}},
    {"Fld_G3_LabOutside", "", 'x', "gf_ext_r2_paperyze_ok gs_g3_event_state_flg=1-3", {17.5f, 40.5f, -53.4f}},
    {"Fld_G3_LabOutside", "", 'x', "gf_ext_r2_paperyze_ok !gf_ext_luigi_g", {72.5f, 0, -16}},
    {"Fld_G3_LabRoom", "Evt0201", 'x', "gf_ext_r2_paperyze_ok gs_g3_event_state_flg=6-255 | gf_ext_r2_paperyze_ok gs_g3_event_state_flg=4-5 gf_g3_resucuepainky_flg | gf_ext_r2_paperyze_ok gs_g3_event_state_flg=0-3"},
    {"Fld_GB_BackStage", "", 'x', "gf_ext_r2_paperyze_ok !gf_paperyze_gb_backstage_backstage", {28.8f, 0, -8.7f}},
    {"Fld_O1_DigSite", "", 'x', "gf_ext_r2_paperyze_ok !gf_ext_luigi_o", {190, 24, 37.5f}},
    {"Fld_O3_TruckArea", "", 'x', "gf_ext_r2_paperyze_ok gf_ext_o3_locomotivedeparture !gf_paperyze_o3_truckarea_casual", {-95, 10, -9}},
    {"Fld_O4_Kitchen", "", 'x', "gf_ext_r2_paperyze_ok !gf_o4_freezer_use_dryer_flg", {19.5f, 0, -27.5f}},
    {"Fld_OB_PassingTrain", "", 'x', "gf_ext_r2_paperyze_ok gs_ob_forceevent_flg=0-3", {94, 0, 0}},
    {"Fld_OB_Train", "", 'x', "gf_ext_r2_paperyze_ok", {197, 5.3f, 6.3f}},
    {"Fld_R2_BrokenWaterWheel", "", 'x', "gf_ext_r2_paperyze_ok", {69.8f, 0, 28.5f}},
    {"Fld_R2_KinopioBoots", "", 'x', "gf_ext_r2_paperyze_ok !gf_paperyze_r2_kinopioboots_r2_casual", {89, 5, 3.5f}},
    {"Fld_R2_KinopioPants", "", 'x', "gf_ext_r2_paperyze_ok", {192, 2.5f, 0}},
    {"Fld_R2_LakeGate", "", 'x', "gf_r2_gatecloseeventfirst_flg !gf_r2_gate_open_flg", {22, 0, 0}},
    {"Fld_R3_Magma2D", "", 'x', "gf_ext_r2_paperyze_ok !gf_paperyze_r3_magma2d_r3_casual", {160, -27.5f, -0.4f}},
    {"Fld_R3_MagmaEntrance", "", 'x', "gf_ext_r2_paperyze_ok gf_ext_geto_penkistar !gf_r3_dragodonbequiet_flg", {68.5f, -3, 0}},
    {"Fld_R3_MagmaPond", "", 'x', "gf_ext_r2_paperyze_ok !gf_r3_useopener_flg", {103.5f, 1, -11}},
    {"Fld_R4_HotSpa", "", 'x', "gf_ext_r2_paperyze_ok !gf_ext_luigi_r", {53.6f, 0, -11.6f}},
    {"Fld_R4_MagmaFall", "", 'x', "gf_ext_r2_paperyze_ok", {54.5f, 1, 5.5f}},
    {"Fld_RB_BridgeBreak", "", 'x', "gf_ext_r2_paperyze_ok", {14.6f, 32.7f, 38}},
    {"Fld_RB_LongStairs", "", 'x', "gf_ext_r2_paperyze_ok !gf_paperyze_rb_longstairs_bigpillar", {12.5f, 43, 0}},
    {"Fld_V1_Theater", "", 'x', "gf_ext_r2_paperyze_ok !gf_v1_theaterbackgroundhammer_flg !gf_ext_luigi_v", {6.5f, 2.5f, 1.8f}},
    {"Fld_V1_Theater", "", 'x', "gf_ext_r2_paperyze_ok gf_v1_theaterbackgroundhammer_flg !gf_ext_luigi_v", {24.5f, 0, 1.2f}},
    {"Fld_V2_HeavyFog", "", 'x', "gf_ext_r2_paperyze_ok !gf_v2_heavyfoghasusedcompass_flg", {34.4f, 7.5f, 0}},
    {"Fld_V2_VioletPort", "", 'x', "gf_ext_r2_paperyze_ok gs_v2_violetportwhite_flg=4-255 gs_v2_violetport_flg=0-4", {165, 7.5f, -78.5f}},
    {"Fld_V4_ToudaiTop", "", 'x', "gf_ext_r2_paperyze_ok gs_v4_eventphase=0-7", {-2.5f, 0, 25}},
    {"Fld_VB_OtakaraPort", "", 'x', "gf_ext_r2_paperyze_ok !gf_paperyze_vb_otakaraport_vb_casual", {25.4f, 12.9f, -40.8f}},
    {"Fld_VB_SmokeCrater", "", 'x', "gf_ext_r2_paperyze_ok gf_vb_smoke_flg !gf_paperyze_vb_smokecrater_vb_casual02", {-13.5f, 0, -24.8f}},
    {"Fld_Y2_Pitfall", "", 'x', "gf_ext_r2_paperyze_ok !gf_paperyze_y2_pitfall_y2_goal", {45.5f, 2.5f, -22}},
    {"Fld_Y2_WoodSlope", "", 'x', "gf_ext_r2_paperyze_ok !gf_paperyze_y2_woodslope_y2_coin_woodlow", {-95, 12.6f, -36.2f}},
    {"Fld_Y3_KinopioHouse", "", 'x', "gf_ext_r2_paperyze_ok gs_y3_ochibi_flg=0", {94, 0.1f, -80}},
    {"Fld_Y3_KinopioHouse", "", 'x', "gf_ext_r2_paperyze_ok !gf_paperyze_y3_kinopiohouse_y3_goal", {42.5f, 0, -85}},
    {"Fld_Y4_PainkyLost", "", 'x', "gf_ext_r2_paperyze_ok !gf_y4_cutrock_flg", {37.2f, 0, -9.9f}},
    {"Fld_Y4_SilentZone", "", 'x', "gf_ext_r2_paperyze_ok", {-67.8f, 0, 3}},
    {"Fld_YB_BattleStage", "", 'x', "gf_ext_r2_paperyze_ok !gf_ext_luigi_y", {32.5f, 0, 13.8f}},
    {"Fld_YB_WaitingRoom3", "", 'x', "gf_ext_r2_paperyze_ok !gf_paperyze_yb_waitingroom3_yb_casual", {80, 0, 1}},
    {"Fld_Y1_KinopioRoom", "BLT01", 'j', "gs_y1_repairevent_flg=0-1"},
    {"Fld_Y1_KinopioRoom", "Y1_KR_Chair01", 'v', "gs_y1_repairevent_flg=0-1"},
    {"Fld_Y1_ExtendPipe", "BLT02", 'j', "gf_extendpipe_tenkaiblock_show_flg !extendpipe"},
    {"Fld_Y1_ExtendPipe", "ExtendPipe", 'v', "!extendpipe"},
    {"Fld_Y1_DepthPipe", "BLT03", 'j', "!depthpipe"},
    {"Fld_Y1_DepthPipe", "DepthPipe", 'v', "!depthpipe"},
    {"Fld_Y2_FallTree", "BLT_00", 'j', "!y2ft_log_tenkaia_00"},
    {"Fld_Y2_FallTree", "Y2FT_Log_TenkaiA_00", 'v', "!y2ft_log_tenkaia_00"},
    {"Fld_Y2_WoodSlope", "BLT_00", 'j', "gf_y2_woodslopefoundtenkaiblock_flg !y2ws_log_tenkaia_00"},
    {"Fld_Y2_WoodSlope", "Y2WS_Log_TenkaiA_00", 'v', "!y2ws_log_tenkaia_00"},
    {"Fld_Y2_LogFactory", "BLT_00", 'j', "gs_y2_logfactory=7-255 !log_tenkai_00"},
    {"Fld_Y2_LogFactory", "Log_Tenkai_00", 'v', "!log_tenkai_00"},
    {"Fld_Y2_Pitfall", "BLT_01", 'j', "!signboard_00"},
    {"Fld_Y2_Pitfall", "Signboard_00", 'v', "!signboard_00"},
    {"Fld_YB_Concourse", "Fld_YB_Tenkai", 'j', "!gf_yb_concoursetenkai_flg"},
    {"Fld_YB_Concourse", "Pillar_Tenkai", 'v', "!gf_yb_concoursetenkai_flg"},
    {"Fld_O3_CraneArea", "Fld_O3_Tenkai", 'j', "!gf_ext_o3_locomotivedeparture gs_o3_tender_flg=0-1 !box_tenkai"},
    {"Fld_O3_CraneArea", "Box_Tenkai", 'v', "!box_tenkai"},
    {"Fld_O3_TruckArea", "Fld_O3_Tenkai", 'j', "!gf_ext_o3_locomotivedeparture gs_o3_tender_flg=0-1"},
    {"Fld_OB_StartingStation", "BLT01", 'j', "!container_tenkai"},
    {"Fld_OB_StartingStation", "Container_Tenkai", 'v', "!container_tenkai"},
    {"Fld_OB_Train", "BLT01", 'j', "!sl_train5drum"},
    {"Fld_OB_Train", "SL_Train5Drum", 'v', "!sl_train5drum"},
    {"Fld_V4_WaterfallR", "BLT_00", 'j', "!tenkai_barrel"},
    {"Fld_V4_WaterfallR", "Tenkai_Barrel", 'v', "!tenkai_barrel"},
    {"Fld_VB_DokuroInside", "Fld_VB_Tenkai", 'j', "!gf_vb_tenkaibarrel_flg"},
    {"Fld_VB_DokuroInside", "Tenkai_Barrel", 'v', "!gf_vb_tenkaibarrel_flg"},
    {"Fld_B4_BaseGate", "", 'c', "", {123.5f, 0, -16.3f}},
};
constexpr Sign kFinds[] = {
    {"Fld_B2_SeaFestival", "", item(52), "!gf_ext_luigi_b", {79, 0, -52.7f}},
    {"Fld_O1_DigSite", "", item(52), "!gf_ext_luigi_o", {190, 24, 37.5f}},
    {"Fld_YB_BattleStage", "", item(52), "!gf_ext_luigi_y", {32.5f, 0, 13.8f}},
    {"Fld_R4_HotSpa", "", item(52), "!gf_ext_luigi_r", {53.6f, 0, -11.6f}},
    {"Fld_G3_LabOutside", "", item(52), "!gf_ext_luigi_g", {72.5f, 0, -16}},
    {"Fld_V1_Theater", "", item(52), "!gf_v1_theaterbackgroundhammer_flg !gf_ext_luigi_v", {6.5f, 2.5f, 1.8f}},
    {"Fld_V1_Theater", "", item(52), "gf_v1_theaterbackgroundhammer_flg !gf_ext_luigi_v", {24.5f, 0, 1.2f}},
    {"Fld_TN_RedArea", "LETTER_PEACH_02", item(51), "gs_ext_peachletter_02=1"},
    {"Fld_R3_MagmaEntrance", "PeachLetter", item(51), "gs_ext_peachletter_03=1"},
    {"Fld_Y4_DesertCafe", "PeachLetter", item(51), "gs_ext_peachletter_04=1"},
    {"Fld_V4_ToudaiPort", "letter", item(51), "gs_ext_peachletter_05=1"},
    {"Fld_O4_TheRestaurant", "Letter", item(51), "gs_ext_peachletter_06=1"},
    {"Fld_TN_YellowArea", "LETTER_PEACH_07", item(51), "gs_ext_peachletter_07=1"},
    {"Fld_TN_RedArea", "LETTER_PEACH_08", item(51), "gs_ext_peachletter_08=1"},
    {"Fld_TN_BlueArea", "KNP09", item(57), "!gf_ext_substory_meetknpp"},
    {"Fld_R1_StairsKinopio", "KNP01", item(53), "!gf_ext_substory_meetknpr"},
    {"Fld_G2_BigTurnip", "KNP01", item(55), "!gf_ext_substory_meetknpg"},
    {"Fld_B3_OutSide", "KNP01", item(54), "!gf_ext_substory_meetknpb"},
    {"Fld_Y4_DesertCafe", "KNP01", item(56), "!gf_ext_substory_meetknpy"},
    {"Fld_Y3_KinopioRoom", "ItemTogezoKey", item(6), "!gf_y3_togezokey_flg"},
    {"Fld_Y4_DesertPrison", "CAFE_KEY_01", item(16), "gs_y4_keystatesub=0-1"},
    {"Fld_Y4_DesertPrison", "CARD_KEY", item(17), "!gf_y4_desertprison_cardkeybattle_flg"},
    {"Fld_B3_Room302", "Book_302", item(11), "!cf_b3_getbook_flg !gf_b3_ghostcollected_flg"},
    {"Fld_B3_LinenRoom", "Item_Sheets", item(8), "!cf_b3_301gknpshow_flg !gf_b3_ghostcollected_flg | cf_b3_301gknpshow_flg !cf_b3_sheetspull_flg !gf_b3_ghostcollected_flg"},
    {"Fld_B3_Room303", "Torikago", item(9), "!cf_b3_getbirdcage_flg !gf_b3_ghostcollected_flg"},
    {"Fld_B3_OutSide", "Are", item(12), "!cf_b3_getare_flg !gf_b3_ghostcollected_flg"},
    {"Fld_G2_HolyTree", "StarPiecePukupuku", item(19), "gs_g2_starpiecepukupuku_flg=0-2"},
    {"Fld_G2_HolyTree", "StarPieceFiveKuribo", item(20), "gs_g2_starpiecefivekuribo_flg=0-3"},
    {"Fld_G2_HolyTree", "StarPieceHolyTree", item(21), "gs_g2_starpieceholytreekuribo_flg=0-2"},
    {"Fld_G2_ThousandEnemy", "StarPieceThousandEnemy", item(22), "gs_g2_starpiecethousandenemy_flg=0-2"},
    {"Fld_G2_AntsNest", "StarPieceMet", item(23), "gs_g2_starpiecemet_flg=0-2"},
    {"Fld_V2_Cabin", "", item(24), "gf_ext_getb_penkistar !gf_v2_violetportseamemo1_flg", {-14.5f, 2.6f, -9.6f}},
    {"Fld_V2_Cabin", "SeaMemo2", item(25), "gf_ext_getb_penkistar !gf_v2_violetportseamemo2_flg"},
    {"Fld_V2_Cabin", "SeaMemo3", item(26), "gf_ext_getb_penkistar !gf_v2_violetportseamemo3_flg"},
    {"Fld_V2_Cabin", "SeaMemo4", item(27), "gf_ext_getb_penkistar !gf_v2_violetportseamemo4_flg"},
    {"Fld_V2_Cabin", "Desk", item(28), "gf_ext_getb_penkistar !gf_v2_violetportseamemo5_flg"},
    {"Fld_V3_TreasureRoom", "TBOX", 'c', "!tbox"},
    {"Fld_RB_TowerTop", "R_PenkiStar", 'P', "!gf_ext_getr_penkistar"},
    {"Fld_YB_BattleStage", "Y_PenkiStar", 'P', "!gf_ext_gety_penkistar"},
    {"Fld_BB_Dockyard", "B_PenkiStar", 'P', "!gf_ext_getb_penkistar"},
    {"Fld_OB_TerminalStation", "O_PenkiStar", 'P', "!gf_ext_geto_penkistar"},
    {"Fld_VB_BossRoom", "V_PenkiStar", 'P', "!gf_ext_getv_penkistar"},
    {"Fld_GB_CircusTent", "G_PenkiStar", 'P', "!gf_ext_getg_penkistar"},
    {"Fld_R2_KinopioBoots", "", 'c', "!gf_r2_rescue_hei_end_flg", {87.2f, 5, 2.2f}},
    {"Fld_BB_CafeSpace", "Locker_01", 'c', "!locker_01"},
    {"Fld_BB_TrainingRoom", "Locker_01", 'c', "!locker_01"},
    {"Fld_BB_TrainingRoom", "Locker_02", 'c', "!locker_02"},
    {"Fld_BB_TrainingRoom", "Locker_03", 'c', "!locker_03"},
    {"Fld_O3_StorageRoom", "Locker01", 'c', "!locker01"},
    {"Fld_O3_StorageRoom", "Locker02", 'c', "!locker02"},
    {"Fld_KP_PaintPlant", "KP_BoxB01", 'c', "!kp_boxb01"},
    {"Fld_KP_PaintPlant", "KP_BoxB02", 'c', "!kp_boxb02"},
    {"Fld_KP_PaintPlant", "KP_BoxB03", 'c', "!kp_boxb03"},
    {"Fld_KP_PaintPlant", "KP_BoxB04", 'c', "!kp_boxb04"},
    {"Fld_KP_PaintPlant", "KP_BoxB05", 'c', "!kp_boxb05"},
    {"Fld_KP_PaintPlant", "KP_BoxB06", 'c', "!kp_boxb06"},
    {"Fld_KP_PaintPlant", "KP_BoxB07", 'c', "!kp_boxb07"},
    {"Fld_KP_PaintPlant", "KP_BoxB08", 'c', "!kp_boxb08"},
};
constexpr std::pair<const char*, char> kPicked[] = {
    {"PNL_", 'c'}, {"IC_SUPER_STAR", 'n'}, {"KEY_R2_KINOPIO_TUNIC", item(0)}, {"KEY_R2_KINOPIO_PANTS", item(1)}, {"KEY_R2_KINOPIO_SHOES", item(2)}, {"KEY_R2_KINOPIO_BOOK", item(3)},
    {"KEY_PERMIT", item(4)}, {"KEY_CHB_CHAIN", item(15)}, {"KEY_OB_TRUNK_KEY", item(18)}, {"KEY_VB_MUC_LETTER", item(29)},
};

constexpr const char *kEvent = "\u30A4", *kFall = "\u843D", *kHanging = "\u571F\u7BA1\uFF1A\u4E0A", *kUpright = "\u571F\u7BA1\uFF1A\u4E0B";
constexpr std::pair<const char*, const char*> kBeenThere[] = {
    {"Fld_TN_GalleryHall", "gf_gallery_art_open1"},
    {"Fld_R1_KinopioRoom", "gf_r1_knpdrawer_flg"},
    {"Fld_O1_GoalMap", "gf_o1_goalmap_visitfirst_flg"},
    {"Fld_O4_Hall", "gf_o4_init_hall_flg"},
    {"Fld_B4_QuizStage", "gf_b4_lookquizstage_flg"},
    {"Fld_G2_MiniPipeOut", "gf_g2_visit_minipipeout"},
    {"Fld_G3_LabOutside", "gf_ext_visit_g3"},
    {"Fld_G3_BasementPipe", "gf_g3_2dworldredpipe_flg"},
    {"Fld_YB_ReceptionDesk", "gf_ext_visit_yb"},
    {"Fld_YB_WaitingRoom1", "gf_yb_room1_flg"},
    {"Fld_YB_WaitingRoom2", "gf_yb_room2_flg"},
    {"Fld_YB_WaitingRoom3", "gf_yb_room3_flg"},
};

std::vector<std::string> card_names(const std::string& id) {
    static const std::pair<const char*, const char*> kOther[] = {{"thei", "toge_hei"}, {"tmuc", "toge_muc"}};
    std::string name = lower(id);
    for (auto [from, to] : kOther)
        if (starts(name, from)) name = to + name.substr(strlen(from));
    std::vector<std::string> out;
    for (;;) {
        out.push_back("gf_gallery_" + name);
        size_t cut = name.find_last_of('_');
        if (cut == std::string::npos || cut == 0) return out;
        name.resize(cut);
    }
}
}

bool load(const std::string& gameDir, const std::string& language, const std::string& course, float aspect, Map& out) try {
    out = {};
    if (course.size() != 2) return false;
    const std::string content = gameDir + "/content", data = content + "/data/", level = "Fld_" + course;
    std::map<std::string, int32_t> flags, scores;
    {
        Elf e(unpacked(data + "data_switch_data.elf.lz"));
        for (auto [table, to] : {std::pair{"gfSwitchTable__4data", &flags}, {"cfSwitchTable__4data", &flags}, {"gsSwitchTable__4data", &scores}, {"csSwitchTable__4data", &scores}}) {
            Elf::Symbol s = e.symbol(table);
            const int32_t first = table[0] != 'c' ? 0 : to == &scores ? kPassingScores : kKeptFlags;
            for (uint32_t i = 0; i + 8 <= s.size; i += 8) to->emplace(lower(e.string(s.at + i)), first + (int32_t)e.word(s.at + i + 4));
        }
    }
    auto score = [&](const std::string& name) {
        auto f = scores.find(name);
        return f == scores.end() ? -1 : kScore + f->second;
    };
    auto flag = [&](const std::string& name) {
        auto f = flags.find(name);
        return f == flags.end() ? -1 : f->second;
    };

    struct Way {
        std::string name, to;
        float angle;
        std::string kind;
    };
    std::map<std::string, std::vector<Way>> ways;
    {
        Elf e(unpacked(data + "fld/data_fld_maplink.elf.lz"));
        Elf::Symbol s = e.symbol("datas__Q3_4data3fld7maplink");
        Elf::At list;
        for (uint32_t i = 0; i + 12 <= s.size; i += 12) {
            std::string room = e.string(s.at + i);
            struct stat st;
            if (!starts(room, (level + "_").c_str()) || stat((content + "/arc/" + room + "_map.lzarc").c_str(), &st)) continue;
            auto& w = ways[room];
            if (!e.follow(s.at + i + 4, list)) continue;
            for (uint32_t k = 0, n = e.word(s.at + i + 8); k < n; k++) w.push_back({e.string(list + 60 * k), e.string(list + 60 * k + 4), e.number(list + 60 * k + 16), e.string(list + 60 * k + 8)});
        }
    }
    auto base = [&](std::string room) {
        room = room.substr(0, room.find(':'));
        for (const char* end : {"_A_PM", "_PM", "_A"}) {
            size_t n = strlen(end);
            if (room.size() > n && !room.compare(room.size() - n, n, end) && ways.count(room.substr(0, room.size() - n))) return room.substr(0, room.size() - n);
        }
        return room;
    };

    auto whole = [&](const std::string& set) {
        for (const char* end : {"_C", "_1F", "_2F", "_B1F", "_Async"}) {
            const size_t n = strlen(end);
            if (set.size() > n && !set.compare(set.size() - n, n, end) && ways.count(set.substr(0, set.size() - n))) return set.substr(0, set.size() - n);
        }
        return set;
    };

    std::set<std::string> counted, colourless;
    {
        std::ifstream f(data + "fld/WhiteCheckPoints.txt");
        std::string room, name;
        for (int points; f >> name >> points;)
            if (starts(name, "Fld_")) room = name;
            else if (points > 0) counted.insert(room + ' ' + name);
    }
    std::map<std::string, std::vector<int32_t>> signs;
    auto sign = [&](const std::string& room, int32_t flag) {
        if (flag >= 0 && flag < kKeptFlags) signs[room].push_back(flag);
    };
    for (auto [room, name] : kBeenThere) sign(room, flag(name));
    std::map<std::string, std::map<std::string, int32_t>> spots, extra, things, objects, own;
    {
        Elf e(unpacked(data + "fld/data_dispos.elf.lz"));
        const char* table = "all_commonDataTbl__Q2_4data10DisposData";
        each_room(e, table, level, 4, 0x18, [&](const std::string& set, Elf::At a) { const std::string r = whole(set); sign(r, own[r][lower(e.string(a))] = objects[r][e.string(a)] = (int32_t)e.word(a + 4)); });
        each_room(e, table, level, 0xC, 8, [&](const std::string& set, Elf::At a) { const std::string r = whole(set); sign(r, things[r][e.string(a)] = (int32_t)e.word(a + 4)); });
        each_room(e, table, level, 0x14, 0x34, [&](const std::string& set, Elf::At a) {
            const std::string r = whole(set);
            const std::string name = e.string(a);
            sign(r, (int32_t)e.word(a + 0x30));
            colourless.insert(r);
            own[r][lower(name)] = (int32_t)e.word(a + 0x30);
            if (int32_t share = (int32_t)e.word(a + 0x1c); share > 0 || (share < 0 && (counted.empty() || counted.count(r + ' ' + name)))) spots[r][name] = (int32_t)e.word(a + 0x30);
            else if (share < 0) extra[r][name] = (int32_t)e.word(a + 0x30);
        });
    }
    struct Placed {
        std::string name, id;
        Point at;
        int32_t flag = -1;
        Point turn{};
    };
    std::map<std::string, std::vector<Placed>> people, solids, items;
    {
        Elf e(unpacked(data + "fld/data_dispos_" + (strchr("RYBGOV", course[0]) ? course[0] : 'X') + ".elf.lz"));
        const char* table = "all_disposDataTbl__Q2_4data10DisposData";
        each_room(e, table, level, 4, 312, [&](const std::string& set, Elf::At a) { const std::string r = whole(set); people[r].push_back({e.string(a), e.string(a + 4), point(e, a + 12)}); });
        each_room(e, table, level, 0xC, 108, [&](const std::string& set, Elf::At a) { const std::string r = whole(set); solids[r].push_back({e.string(a), e.string(a + 4), point(e, a + 8), -1, point(e, a + 0x14)}); });
        each_room(e, table, level, 0x14, 64, [&](const std::string& set, Elf::At a) { const std::string r = whole(set); items[r].push_back({e.string(a), e.string(a + 4), point(e, a + 8), (int32_t)e.word(a + 0x38)}); });
    }

    std::set<int32_t> cards;
    auto card = [&](const std::string& id) {
        for (const std::string& name : card_names(id))
            if (int32_t f = flag(name); f >= 0) {
                cards.insert(f);
                return;
            }
    };
    std::map<std::string, int> index;
    std::set<std::string> placed;
    for (const auto& [id, exits] : ways) {
        for (const Placed& p : people[id])
            if (!person(p.id)) card(p.id);
        for (const Placed& p : items[id])
            if (starts(p.id, "PNL_")) card(p.id.substr(4));
        if (base(id) != id) continue;
        Bytes b;
        const std::string arc = content + "/arc/" + id + "_map.lzarc", file = "Graphics/Map/Fld/" + id;
        if (!ui_icons::lzarc_file(arc, "*.csb", b)) continue;
        Mesh c = collision(b);
        for (const auto* list : {&people[id], &solids[id], &items[id]})
            for (const Placed& p : *list)
                if (p.name.find("Flower") == std::string::npos && p.name.find("Weed") == std::string::npos && p.name.find("Tree") == std::string::npos) c.placed.push_back(p.at);
        constexpr uint32_t kSand = 3, kSandDeep = 14, kNotForMario = 0x111010d;
        for (Node& n : c.nodes)
            if (n.material == kSandDeep && id == "Fld_Y4_DesertPrison") n.material = kSand, n.flags &= ~kNotForMario;
        for (const Placed& p : solids[id])
            if (starts(p.id, "V_SeaSurface_") && p.at.y < 0)
                std::erase_if(c.faces, [&](const Face& f) { return f.normal.y > .5f && std::max({f.p[0].y, f.p[1].y, f.p[2].y}) < p.at.y; });
        std::vector<Point> carried;
        for (const Placed& p : solids[id])
            for (const Carrier& k : kCarriers) {
                const bool afloat = starts(p.id, "V_PirateShip") && !p.at.x && !p.at.z;
                if (!carries(k, p.id) || afloat || p.at.y < -500) continue;
                const size_t before = c.nodes.size();
                Bytes shape;
                bool found = false;
                for (const std::string& objects : {content + "/arc/" + id + "_mobj.lzarc", content + "/arc/" + id.substr(0, id.find('_', 4)) + ".lzarc"})
                    found = found || ui_icons::lzarc_file(objects, "*/MOBJ_" + p.id + ".csb", shape) || ui_icons::lzarc_file(objects, "*/MOBJ_" + p.id.substr(0, p.id.rfind('_')) + ".csb", shape);
                if (found) add_object(c, shape, "Carries_" + p.name, k.material, k.belt, {p.at.x, p.at.y + k.rise, p.at.z}, p.turn);
                carried.push_back({p.at.x, p.at.y + k.rise + 1, p.at.z});
                if (p.id.find("Bridge") != std::string::npos) ends(c, (uint32_t)before, carried);
                break;
            }
        for (const Car& k : kCars) {
            Bytes shape;
            if (id != k.room || !(ui_icons::lzarc_file(content + "/arc/" + id + "_mobj.lzarc", std::string("*/MOBJ_") + k.shape + ".csb", shape) || ui_icons::lzarc_file(content + "/arc/" + level + ".lzarc", std::string("*/MOBJ_") + k.shape + ".csb", shape))) continue;
            const size_t before = c.nodes.size();
            add_object(c, shape, std::string("Carries_") + k.name, kWood, false, k.at, {});
            for (size_t n = before; n < c.nodes.size(); n++)
                for (const char* fitting : {"Chair", "Inside", "Parts_Red", "Seat", "Sofa", "Table", "Wall_"})
                    if (has(c.nodes[n].name, fitting)) c.nodes[n].flags |= 1;
            for (const Point& p : k.walks) carried.push_back({k.at.x + p.x, k.at.y + p.y, k.at.z + p.z});
        }
        Room room;
        room.id = id;
        for (const char* end : kVersions)
            if (auto f = signs.find(id + end); f != signs.end()) room.signs.insert(room.signs.end(), f->second.begin(), f->second.end());
        auto mark = [&](Kind kind, Point p, int32_t flag, float angle = 0, char colour = 0, When when = When(1)) {
            if (p.y > -500 || kind == Spot || kind == Site) room.marks.push_back({kind, colour, flag, {p.x, p.y, p.z}, angle, std::move(when)});
        };
        std::vector<std::pair<Point, int32_t>> uncounted;
        if (!(spots[id].empty() && extra[id].empty()) && ui_icons::lzarc_file(arc, file + ".wht", b)) {
            Elf e(std::move(b));
            Elf::Symbol s = e.symbol("dataList__Q3_4data3fld5white");
            for (uint32_t i = 0; i + 48 <= s.size; i += 48) {
                if (auto f = extra[id].find(e.string(s.at + i)); f != extra[id].end())
                    if (Point p = point(e, s.at + i + 4); p.x || p.y || p.z) uncounted.push_back({p, f->second});
                if (auto f = spots[id].find(e.string(s.at + i)); f != spots[id].end())
                    if (Point p = point(e, s.at + i + 4); p.y > -500) {
                        auto by = std::find_if(std::begin(kCarried), std::end(kCarried), [&](const Carried& k) { return id == k.room && f->first == k.spot; });
                        if (by != std::end(kCarried)) mark(Spot, by->at, f->second, 0, 0, rules(by->when, flag, score));
                        else mark(Spot, p.x || p.y || p.z ? p : Point{0, kNowhere, 0}, f->second);
                    }
            }
        }
        auto star = [&](const std::string& name, Point p, float angle) {
            size_t c = name.find_first_not_of('_', 8);
            int32_t taken = -1;
            for (const char* end : kVersions)
                if (auto f = objects[id + end].find(name); taken < 0 && f != objects[id + end].end()) taken = f->second;
            mark(Star, p, taken, angle, c != std::string::npos && strchr("RBYGOV", name[c]) ? name[c] : course[0], rules(id == "Fld_G3_LabRoom" ? "gf_g3_goalstar_state_flg" : "", flag, score));
        };
        std::map<std::string, Point> at;
        std::map<std::string, const Place*> places;
        std::vector<const Place*> others;
        for (const Placed& p : solids[id]) at.emplace(p.name, p.at);
        for (const auto& [name, p] : c.boxes) at[name] = p;
        for (const char* end : {"_A", "_PM", "_A_PM"})
            for (const Placed& p : solids[id + end])
                if (goal(p.name)) at.emplace(p.name, p.at);
        for (const Way& w : exits)
            if (Point p; !at.count(w.name) && doorway(c, w.name, p)) at[w.name] = p;
        for (const Place& k : kPlaces) {
            if (id != k.room) continue;
            Placed on{};
            for (const Placed& p : solids[id])
                if (p.name == k.object) on = p;
            if (*k.object && on.name.empty()) continue;
            if (places.count(k.exit)) {
                others.push_back(&k);
                continue;
            }
            at[k.exit] = Turn(0, on.turn.y * 3.14159265f / 180, 0)(k.off, on.at);
            places[k.exit] = &k;
        }
        auto outward = [&](const Way& w) {
            if (auto k = places.find(w.name); k != places.end()) return k->second->angle;
            for (const Placed& p : solids[id])
                if (p.name == w.name && std::cos((p.turn.y + 180 - w.angle) * 3.14159265f / 180) < .7f) return p.turn.y + 180;
            return w.angle;
        };
        auto falls = [&](const Way& w) {
            size_t n = w.to.find(':');
            auto other = ways.find(w.to.substr(0, n));
            return starts(w.kind, kFall) || (other != ways.end() && std::any_of(other->second.begin(), other->second.end(), [&](const Way& o) { return starts(o.kind, kFall) && o.name == w.to.substr(n + 1); }));
        };
        auto here = [&](const std::string& name) {
            auto f = own[id].find(name);
            return f == own[id].end() ? flag(name) : f->second;
        };
        auto opens = [&](const std::string& exit) {
            if (auto k = places.find(exit); k != places.end()) return rules(k->second->when, flag, score);
            for (const Opens& o : kOpens)
                if (id == o.room && exit == o.exit) return rules(o.when, here, score);
            return When(1);
        };
        auto among = [&](When when, const std::string& exit) {
            int32_t last = 3;
            for (int v = 3; v > 0; v--)
                if (auto o = ways.find(id + kVersions[v]); o != ways.end() && std::none_of(o->second.begin(), o->second.end(), [&](const Way& w) { return w.name == exit; })) last = v - 1;
            if (last < 3)
                for (auto& all : when) all.push_back({kVersion, 0, last});
            return when;
        };
        auto passage = [&](const Way& w, Point a) {
            const std::string other = w.to.substr(w.to.find(':') + 1);
            auto b = at.find(other);
            if (b == at.end() || other == w.name || b->second.y < -500) return;
            auto same = [&](const float* p, Point q) { return p[0] == q.x && p[1] == q.y && p[2] == q.z; };
            Point z = b->second;
            if (std::any_of(room.pipes.begin(), room.pipes.end(), [&](const Pipe& p) { return same(p.from, z) && same(p.to, a); })) return;
            room.pipes.push_back({{a.x, a.y, a.z}, {z.x, z.y, z.z}, opens(std::min(w.name, other))});
        };
        std::vector<Point> doors;
        struct Left {
            std::string to;
            Point at;
            float angle;
        };
        std::vector<Left> left;
        std::set<std::string> stars;
        for (const Way& w : exits) {
            auto p = at.find(w.name);
            if (p == at.end() || p->second.y < -500 || (event(w.name) && !places.count(w.name))) continue;
            if (goal(w.name)) {
                if (stars.insert(w.name).second) star(w.name, p->second, w.angle);
            } else {
                if (!places.count(w.name)) doors.push_back(p->second);
                std::string to = base(w.to);
                if (to == id) passage(w, p->second);
                const Point a = p->second;
                if (to == id || to == "none" || (!places.count(w.name) && !within(c, w.name, falls(w), w.kind == kHanging)) || std::any_of(left.begin(), left.end(), [&](const Left& l) { return l.to == to && std::hypot(l.at.x - a.x, l.at.y - a.y, l.at.z - a.z) < 8 && std::cos((l.angle - outward(w)) * 3.14159265f / 180) > .5f; })) continue;
                if (std::any_of(exits.begin(), exits.end(), [&](const Way& o) {
                        auto q = at.find(o.name);
                        return base(o.to) == to && q != at.end() && std::hypot(q->second.x - a.x, q->second.y - a.y) < 1 && q->second.z - a.z > 50;
                    })) continue;
                const When when = among(opens(w.name), w.name);
                if (when.empty()) continue;
                left.push_back({to, a, outward(w)});
                mark(Exit, a, -1, starts(id, "Fld_G3_") && w.kind == kUpright ? 0 : outward(w), 0, when);
            }
        }
        for (const Place* k : others) mark(Exit, k->off, -1, k->angle, 0, rules(k->when, flag, score));
        for (const char* end : kVersions)
            for (const Placed& p : solids[id + end])
                if (goal(p.name) && stars.insert(p.name).second) star(p.name, p.at, 0);
        std::set<int32_t> found;
        for (const char* end : kVersions)
            for (const Placed& p : items[id + end]) {
                const bool european = p.id.size() > 3 && !p.id.compare(p.id.size() - 3, 3, "_EU");
                if (!starts(p.id, "REAL_") || p.id.find("DEMO") != std::string::npos || !things[id + end].count(p.name)) continue;
                if (starts(p.id, "REAL_WASHER") && european != starts(language, "EU_")) continue;
                if (const int32_t f = things[id + end][p.name]; f < 0 || found.insert(f).second) mark(Thing, p.at, f);
            }
        for (const Way& w : exits)
            if (at.count(w.name)) placed.insert(id + ':' + w.name);
        constexpr const char* kGroups[] = {"", "_A", "_B", "_PM", "_A_PM"};
        bool together = false;
        for (const char* end : kGroups)
            for (const Placed& p : people[id + end])
                if (int n = rescued(p.name); n >= 0 && (n - kRescue) % 64 == 0) together = true;
        for (const char* end : kGroups)
            for (const Placed& p : people[id + end]) {
                if (std::any_of(room.people.begin(), room.people.end(), [&](const Person& o) { return o.name == p.name; })) continue;
                if (id == "Fld_OB_StartingStation" && rescued(p.name) >= 0) continue;
                Person who{p.name, person(p.id), {}};
                if (int n = rescued(p.name); n >= 0 && (!together || (n - kRescue) % 64 == 0)) who.when = {{Rule{n, 0, 0}}};
                std::vector<Person> as;
                for (const Key& k : kKeyPeople)
                    if (id == k.room && p.name == k.name) as.push_back({who.name, k.kind ? k.kind : who.kind, k.when ? rules(k.when, flag, score) : When{}});
                if (as.empty()) as.push_back(std::move(who));
                for (Person& o : as) {
                    if (o.when.empty()) continue;
                    if (int team = o.when[0].empty() ? -1 : o.when[0][0].what - kRescue; team >= 0 && team < 64 * (int)std::size(kTeams)) o.kind = kTeamKind[team / 64];
                    if (!o.kind) o.kind = 'N';
                    room.people.push_back(std::move(o));
                }
            }
        auto heals = [&](const std::string& person, Point p, const std::string& when) { room.healing.push_back({person, {p.x, p.y, p.z}, rules(when, flag, score)}); };
        for (const Heals& h : kHeals)
            if (id == h.room) heals(h.what, *h.what ? Point{0, kNowhere, 0} : h.at, h.when);
        if (id.size() > 7 && id[4] == 'J' && id.compare(6, 8, "_OutSide") == 0) heals("KNP_Clerk", {0, kNowhere, 0}, "");
        for (const char* end : kVersions)
            for (const Placed& p : items[id + end]) {
                if (!starts(p.id, "IC_HEART")) continue;
                When when(1);
                if (starts(p.name, "HEART_") && id == "Fld_TN_RedArea") {
                    const char* c = strchr(kFountain, p.name[6] == 'P' ? 'V' : p.name[6]);
                    when.clear();
                    for (const char* later = c; c && *later && *++later;) {
                        std::string all;
                        for (const char* k = kFountain; k <= c; k++) all += std::string(" gf_ext_get") + (char)tolower(*k) + "_penkistar";
                        for (auto& w : rules(all + " !gf_ext_get" + (char)tolower(*later) + "_penkistar", flag, score)) when.push_back(w);
                    }
                }
                for (auto [room, item, shown] : kLater)
                    if (id == room && p.name == item) when = rules(shown, here, score);
                for (auto& w : when)
                    if (p.flag >= 0) w.push_back({p.flag, 0, 0});
                room.healing.push_back({"", {0, kNowhere, 0}, when});
            }
        if (room.marks.empty() && !colourless.count(id) && std::none_of(exits.begin(), exits.end(), [&](const Way& w) { return w.name.find("_PenkiStar") != std::string::npos || (!event(w.name) && ways.count(base(w.to))); })) continue;
        doors.insert(doors.end(), carried.begin(), carried.end());
        for (const auto& [where, p] : kIslands)
            if (id == where) doors.push_back(p);
        std::vector<Mark> shown = room.marks;
        std::erase_if(shown, [&](const Mark& m) {
            return m.kind == Exit && std::any_of(places.begin(), places.end(), [&](const auto& k) { const Point p = at[k.first]; return m.at[0] == p.x && m.at[1] == p.y && m.at[2] == p.z; });
        });
        for (const auto& [exit, k] : places)
            if (auto box = c.boxes.find(exit); box != c.boxes.end()) doors.push_back(box->second);
        for (const Placed& p : solids[id])
            if (p.id.find("Door") != std::string::npos && std::any_of(exits.begin(), exits.end(), [&](const Way& w) { return w.name == p.name; })) shut(c, doors, shown, p.at, p.turn.y);
        const std::vector<Area> plain = reached(shown, c, doors);
        plan(room, shown, c, plain);
        auto outside = [&](const float* e) { return e[0] < room.lo[0] || e[0] > room.hi[0] || e[2] < room.lo[2] || e[2] > room.hi[2]; };
        for (Pipe& p : room.pipes)
            if (outside(p.from) != outside(p.to)) std::copy_n(outside(p.from) ? p.to : p.from, 3, outside(p.from) ? p.from : p.to);
        std::erase_if(room.pipes, [&](const Pipe& p) { return outside(p.from); });
        for (Mark& m : room.marks)
            if (m.kind == Star && outside(m.at)) m.at[1] = kNowhere;
        for (const Fence& f : kFences)
            if (id == f.room) room.bars.push_back({{f.x0, 0, f.z0}, {f.x1, 0, f.z1}, rules(f.when, flag, score)});
        for (const auto& [where, name, when] : kGates)
            for (const Placed& p : solids[id]) {
                if (id != where || p.name != name) continue;
                Mesh gate;
                Bytes shape;
                if (ui_icons::lzarc_file(content + "/arc/" + id + "_mobj.lzarc", "*/MOBJ_" + p.id + ".csb", shape)) add_object(gate, shape, "", 0, true, p.at, p.turn);
                Point a{p.at.x, p.at.y, p.at.z - 5}, b{p.at.x, p.at.y, p.at.z + 5};
                if (!gate.faces.empty()) {
                    const Point *q = gate.faces[0].p, *o = gate.faces[1].p;
                    auto half = [](Point m, Point n) { return Point{(m.x + n.x) / 2, (m.y + n.y) / 2, (m.z + n.z) / 2}; };
                    const bool wide = std::hypot(q[2].x - q[0].x, q[2].z - q[0].z) > std::hypot(o[1].x - o[0].x, o[1].z - o[0].z);
                    a = half(q[0], wide ? o[1] : q[2]), b = half(q[1], wide ? q[2] : o[1]);
                }
                room.bars.push_back({{a.x, a.y, a.z}, {b.x, b.y, b.z}, rules(when, flag, score)});
            }
        std::vector<const Placed*> hidden;
        for (const Placed& p : solids[id])
            if (auto f = objects[id].find(p.name); (p.id.find("_HTA_") == 1 || p.id.find("_HTB_") == 1) && f != objects[id].end() && f->second >= 0 && hidden.size() < 4) hidden.push_back(&p);
        auto uncover = [&](const Ground& before, const When& when) {
            for (uint32_t set = 1u << hidden.size(); --set;) {
                Ground now = before;
                room.changes.push_back(when);
                for (size_t i = 0; i < hidden.size(); i++) {
                    if (!(set >> i & 1)) continue;
                    const Placed& p = *hidden[i];
                    Bytes shape;
                    Mesh m;
                    if (ui_icons::lzarc_file(content + "/arc/" + id + "_mobj.lzarc", "*/MOBJ_" + p.id + ".csb", shape)) add_object(m, shape, "", 0, false, p.at, p.turn);
                    for (const Face& f : m.faces) {
                        if (m.nodes[f.node].name.find("Base_Top") == std::string::npos) continue;
                        now.kinds.push_back(Floor);
                        for (const Point& q : f.p) {
                            const float at[3] = {q.x, q.y, q.z};
                            for (int k = 0; k < 3; k++) now.floor.push_back(at[k]), now.lo[k] = std::min(now.lo[k], at[k]), now.hi[k] = std::max(now.hi[k], at[k]);
                        }
                    }
                    for (auto& all : room.changes.back()) all.push_back(rules("#" + std::to_string(objects[id][p.name]), flag, score)[0][0]);
                }
                room.changed.push_back(std::move(now));
            }
        };
        for (const Changes* k = kChanges; k < std::end(kChanges); k++) {
            if (!starts(id, k->room)) continue;
            Mesh m = c;
            change(m, *k);
            bool same = !strcmp(k->nodes, "~") && k->x0 == k->x1;
            for (; k + 1 < std::end(kChanges) && !strcmp(k->room, k[1].room) && !strcmp(k->when, k[1].when); k++) change(m, k[1]), same = false;
            Ground now;
            plan(now, shown, m, same ? plain : reached(shown, m, doors));
            const When when = rules(k->when, flag, score);
            uncover(now, when);
            room.changes.push_back(when);
            room.changed.push_back(std::move(now));
            if (!*k->when) break;
        }
        uncover(room, When(1));
        std::vector<Ground*> grounds{&room};
        for (Ground& g : room.changed) grounds.push_back(&g);
        auto block = [&](const std::vector<float>& floor) {
            for (Ground* g : grounds) g->floor.insert(g->floor.end(), floor.begin(), floor.end()), g->kinds.insert(g->kinds.end(), floor.size() / 9, Obstacle);
        };
        constexpr float kTall = 3.4f;
        block(footprint(room, parts(c, is_fixture), &room.marks));
        block(footprint(room, parts(c, [](const std::string& n) { return starts(n, "PuzzleCol"); }, 0), &room.marks));
        for (const auto& [where, hill] : kHills)
            if (id == where) block(footprint(room, parts(c, [&](const std::string& n) { return n == hill; }, starts(hill, "PuzzleCol") ? 0 : 10), nullptr));
        for (const Fence& t : kBlocks)
            if (const float y = t.y + kTall; id == t.room) room.solids.push_back({{t.x0, y, t.z0, t.x0, y, t.z1, t.x1, y, t.z1, t.x0, y, t.z0, t.x1, y, t.z1, t.x1, y, t.z0}, rules(t.when, flag, score)});
        for (const Placed& p : solids[id]) {
            if (p.at.x == 0 && p.at.y == 0 && p.at.z == 0) continue;
            auto any = [&](const auto& names) { return std::any_of(std::begin(names), std::end(names), [&](const char* n) { return p.id.find(n) != std::string::npos; }); };
            const bool brick = p.id.find("BLOCK_RENGA_BIG") != std::string::npos, stands = std::any_of(std::begin(kStands), std::end(kStands), [&](const auto& s) { return id == s[0] && starts(p.name, s[1]); });
            if (p.at.y < -500 || (any(kLoose) && !brick && !stands) || std::any_of(std::begin(kCarriers), std::end(kCarriers), [&](const Carrier& k) { return carries(k, p.id); }) || std::any_of(std::begin(kGates), std::end(kGates), [&](const auto& g) { return id == g[0] && p.name == g[1]; })) continue;
            const std::string objectsFile = content + "/arc/" + id + "_mobj.lzarc";
            Bytes shape;
            if (!brick && !ui_icons::lzarc_file(objectsFile, "*/MOBJ_" + p.id + ".csb", shape) && !ui_icons::lzarc_file(objectsFile, "*/MOBJ_" + p.id.substr(0, p.id.rfind('_')) + ".csb", shape)) continue;
            Mesh object;
            if (brick) {
                constexpr float kHalf = 2.5f;
                object.nodes.push_back({"", 0, 0});
                for (auto [x, z] : {std::pair{kHalf, 0.f}, {-kHalf, 0.f}, {0.f, kHalf}, {0.f, -kHalf}})
                    object.faces.push_back({{{p.at.x + x - z, p.at.y, p.at.z + z - x}, {p.at.x + x + z, p.at.y, p.at.z + z + x}, {p.at.x + x + z, p.at.y + 2 * kHalf, p.at.z + z + x}}, {x, 0, z}, 0});
            } else {
                add_object(object, shape, "", 0, false, p.at, p.turn);
                if (p.id == "O_Fence") {
                    const uint32_t nodes = (uint32_t)object.nodes.size();
                    for (uint32_t n = 0; n < nodes; n++) object.nodes.push_back(object.nodes[n]);
                    for (Face& f : object.faces) f.node += std::abs(f.normal.x) > std::abs(f.normal.z) ? nodes : 0;
                }
            }
            Solid solid{footprint(room, object, nullptr), {}};
            if (solid.floor.empty()) continue;
            if (auto f = objects[id].find(p.name); f != objects[id].end() && any(kGone)) solid.when = {{Rule{f->second, 0, 0}}};
            for (const auto& [where, name, when] : kStands)
                if (id == where && starts(p.name, name)) solid.when = rules(when, flag, score);
            if (!solid.when.empty() && room.solids.size() < 24) {
                room.solids.push_back(std::move(solid));
                continue;
            }
            block(solid.floor);
        }
        for (const Placed& p : solids[id])
            if (p.id.find("BLOCK_SAVE") != std::string::npos) {
                When when(1);
                for (auto [room, item, shown] : kLater)
                    if (id == room && p.name == item) when = rules(shown, flag, score);
                mark(Save, p.at, -1, 0, 0, when);
            } else if (starts(p.id, "Cmn_Door_Bonus")) mark(Bonus, p.at, objects[id].count(p.name) ? objects[id][p.name] : -1);
        if (id == "Fld_B2_SeaFestival")
            for (const Hider& k : kHiders) mark(Hiding, k.at, -1, 0, k.colour, rules(k.when, flag, score));
        auto place = [&](const std::string& name) {
            for (const char* end : kVersions)
                for (const auto* all : {&solids[id + end], &items[id + end], &people[id + end]})
                    for (const Placed& p : *all)
                        if (p.name == name) return p.at;
            return Point{0, kNowhere, 0};
        };
        for (const Sign& k : kSigns) {
            if (id != k.room) continue;
            const auto p = at.find(k.exit);
            const bool door = p != at.end() && std::any_of(exits.begin(), exits.end(), [&](const Way& w) { return w.name == k.exit; });
            mark(door ? Door : Site, !*k.exit ? k.at : door ? p->second : place(k.exit), -1, 0, k.kind, rules(k.when, here, score));
        }
        for (auto [p, taken] : uncounted) mark(Spot, p, taken, 0, 'S');
        for (const auto& [name, taken] : extra[id])
            if (starts(name, "WhiteKNP") && std::none_of(std::begin(kFinds), std::end(kFinds), [&](const Sign& k) { return id == k.room && k.kind >= item(53) && k.kind <= item(57) && "White" + std::string(k.exit) == name; }))
                for (const char* end : kVersions)
                    for (const Placed& p : people[id + end])
                        if ("White" + p.name == name && (p.at.x || p.at.z)) mark(Find, p.at, taken, 0, 'S');
        for (const Sign& k : kFinds)
            if (id == k.room) mark(Find, *k.exit ? place(k.exit) : k.at, -1, 0, k.kind, rules(k.when, here, score));
        for (const char* end : kVersions) {
            for (const Placed& p : items[id + end])
                for (auto [what, kind] : kPicked)
                    if (starts(p.id, what) && p.flag >= 0 && id != "Fld_V2_GetCoins") mark(Find, p.at, p.flag, 0, kind);
            for (const Placed& p : solids[id + end])
                if (p.id.find("BLOCK_KAKURE") != std::string::npos) mark(Find, p.at, objects[id + end].count(p.name) ? objects[id + end][p.name] : -1, 0, 'z');
        }
        if (id == "Fld_TN_PortArea") mark(Standing, {-18, -10, 7}, -1, 0, 'm', rules("gs_tn_twistknp_flg=2-255", flag, score));
        if (id == "Fld_TN_RedArea") mark(Standing, {-17.7f, 1.8f, -11.4f}, -1, 0, 'l', rules("gf_tn_cart", flag, score));
        if (room.marks.empty() && room.floor.empty() && !colourless.count(id)) continue;
        const bool dotted = starts(id, "Fld_G3_") && dots(room);
        if (dotted) {
            keep_far(room);
            for (Ground& g : room.changed) keep_far(g);
            std::erase_if(room.pipes, [](const Pipe& p) { return p.from[2] < 50; });
        }
        if (dotted || flat(room)) {
            room.side = true;
            room.solids.clear();
            upright(room);
            for (Ground& g : room.changed) upright(g);
            auto turn = [](float* p) { p[2] = -p[1], p[1] = 0; };
            for (Mark& m : room.marks)
                if (m.at[1] > kNowhere) turn(m.at);
            for (Healing& h : room.healing)
                if (h.at[1] > kNowhere) turn(h.at);
            for (auto* all : {&room.pipes, &room.bars})
                for (Pipe& p : *all) turn(p.from), turn(p.to);
            for (size_t i = 0; i < room.marks.size(); i++)
                for (size_t k = room.marks.size() - 1; k > i; k--)
                    if (const Mark &a = room.marks[i], &b = room.marks[k]; dotted && a.kind == Exit && b.kind == Exit && std::equal(a.at, a.at + 3, b.at)) room.marks.erase(room.marks.begin() + k);
            for (const Mark& m : room.marks)
                for (int k = 0; k < 3 && m.kind == Exit && m.at[1] > kNowhere; k += 2) room.lo[k] = std::min(room.lo[k], m.at[k] - 2), room.hi[k] = std::max(room.hi[k], m.at[k] + 2);
        }
        index[id] = (int)out.rooms.size();
        out.rooms.push_back(std::move(room));
    }
    if (out.rooms.empty()) return false;

    std::vector<int> cell(out.rooms.size());
    int cells = 0;
    for (const auto& [id, i] : index) {
        auto front = id.back() == 'R' ? index.find(id.substr(0, id.size() - 1)) : index.end();
        if (front != index.end()) out.rooms[i].front = front->second;
        cell[i] = front == index.end() ? cells++ : cell[front->second];
    }
    std::vector<Link> links;
    std::set<std::pair<int, int>> joined, near;
    for (const auto& [id, exits] : ways) {
        auto a = index.find(id);
        if (a == index.end()) continue;
        for (const Way& w : exits) {
            auto b = index.find(base(w.to));
            if (b == index.end() || b == a || (event(w.name) && !starts(w.name, "Evt")) || !(starts(w.kind, kEvent) || placed.count(id + ':' + w.name) || placed.count(w.to))) continue;
            joined.insert(std::minmax(a->second, b->second));
            const int from = cell[a->second], to = cell[b->second];
            if (from == to || !near.insert(std::minmax(from, to)).second) continue;
            float turn = w.angle * 3.14159265f / 180;
            links.push_back({from, to, std::sin(turn), std::cos(turn)});
        }
    }
    arrange(out.rooms, cell, cells, links, aspect);
    out.links.assign(joined.begin(), joined.end());

    const std::string small = lower(course);
    out.name = level_name(content + "/messages/" + language + "/WorldMap.msbt.lz", "Wld_Fld_" + course);
    out.visited = flag("gf_ext_visit_" + small);
    if (course[1] == 'B') out.bigStar = flag(std::string("gf_ext_get") + small[0] + "_penkistar");
    for (const Found& f : kFound)
        for (int n = f.first; course == f.course && n <= f.last; n++) {
            Toad toad{kTeamKind[f.team], heads(f.team, n), {{{kRescue + 64 * f.team + n, 1, 3}}}};
            if (course == "B1" && n > 0) toad.when.push_back({{flag("gf_b1_rescue0" + std::to_string(n)), 1, 1}});
            out.toads.push_back(std::move(toad));
        }
    out.cards.assign(cards.begin(), cards.end());
    return true;
} catch (const std::exception&) {
    out = {};
    return false;
}

std::vector<uint8_t> pack(const Map& map) {
    std::vector<uint8_t> out;
    auto number = [&](uint32_t v) { out.insert(out.end(), {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v}); };
    auto real = [&](float f) {
        uint32_t v;
        memcpy(&v, &f, 4);
        number(v);
    };
    auto string = [&](const std::string& s) {
        number((uint32_t)s.size());
        out.insert(out.end(), s.begin(), s.end());
    };
    auto list = [&](const std::vector<int32_t>& v) {
        number((uint32_t)v.size());
        for (int32_t i : v) number((uint32_t)i);
    };
    auto rules = [&](const When& when) {
        number((uint32_t)when.size());
        for (const auto& all : when) {
            number((uint32_t)all.size());
            for (const Rule& w : all) number((uint32_t)w.what), number((uint32_t)w.least), number((uint32_t)w.most);
        }
    };
    constexpr uint32_t kSame = 0xFFFFFFFF;
    auto ground = [&](const Ground& g, const Ground* before) {
        for (float f : g.lo) real(f);
        for (float f : g.hi) real(f);
        if (before && before->floor == g.floor) {
            number(kSame);
        } else {
            number((uint32_t)g.floor.size());
            for (float f : g.floor) real(f);
        }
        for (AreaKind k : g.kinds) number(k);
    };
    string(map.name);
    number((uint32_t)map.visited), number((uint32_t)map.bigStar);
    number((uint32_t)map.toads.size());
    for (const Toad& t : map.toads) number((uint32_t)(uint8_t)t.kind), number((uint32_t)t.many), rules(t.when);
    list(map.cards);
    number((uint32_t)map.links.size());
    for (auto [a, b] : map.links) number((uint32_t)a), number((uint32_t)b);
    number((uint32_t)map.rooms.size());
    for (const Room& r : map.rooms) {
        string(r.id);
        number((uint32_t)r.column), number((uint32_t)r.row), number((uint32_t)r.front);
        number((uint32_t)r.marks.size());
        for (const Mark& m : r.marks) {
            number(m.kind), number((uint32_t)(uint8_t)m.colour), number((uint32_t)m.flag);
            for (float f : m.at) real(f);
            real(m.angle);
            rules(m.when);
        }
        number((uint32_t)r.people.size());
        for (const Person& p : r.people) string(p.name), number((uint32_t)(uint8_t)p.kind), rules(p.when);
        number((uint32_t)r.healing.size());
        for (const Healing& h : r.healing) {
            string(h.person);
            for (float f : h.at) real(f);
            rules(h.when);
        }
        for (const auto* all : {&r.pipes, &r.bars}) {
            number((uint32_t)all->size());
            for (const Pipe& p : *all) {
                for (float f : p.from) real(f);
                for (float f : p.to) real(f);
                rules(p.when);
            }
        }
        number(r.side);
        list(r.signs);
        number((uint32_t)r.solids.size());
        for (const Solid& s : r.solids) {
            rules(s.when);
            number((uint32_t)s.floor.size());
            for (float f : s.floor) real(f);
        }
        ground(r, nullptr);
        number((uint32_t)r.changes.size());
        for (const auto& when : r.changes) rules(when);
        for (const Ground& g : r.changed) ground(g, &r);
    }
    return out;
}
}
