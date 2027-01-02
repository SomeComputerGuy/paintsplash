#include "level_room.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <set>

namespace level_map {
namespace {
constexpr float kJump = 4.0f, kStep = 1.2f, kHead = 3.4f, kBody = .75f, kLeap = 7;
constexpr float kFloor = .55f, kDrop = 40, kNone = -1e9f;
constexpr float kClutter = 60, kSpeck = 8, kMargin = 60, kSmallest = 25, kIsland = 450, kApart = 45, kNarrow = 2.4f, kDeep = 8, kSmallThing = 5, kBig = 25, kTop = 400, kLong = 10, kAround = 25;
constexpr float kFurniture = 60, kGap = 4, kBump = 4.2f, kEdge = 1.5f;

constexpr uint32_t kWater = 5, kPoison = 7, kLava = 11, kDeepSand = 14, kWaterDeep = 15, kPoisonDeep = 16;

bool wet(const Node& n) { return n.material == kWater || n.material == kPoison || n.material == kLava || n.material == kDeepSand || n.material == kWaterDeep || n.material == kPoisonDeep; }

struct Kept {
    bool wall = false, floor = false, seen = false, deadly = false;
};

bool has(std::string_view s, std::string_view part) { return s.find(part) != std::string_view::npos; }

Kept use(const Node& n) {
    constexpr uint32_t kNotForMario = 0x111010d, kSinking = 0xC0000000, kInvisible = 0x2 | 0x40, kGuard = 0x8000, kSlide = 0x2000, kSteep = 0x800000;
    Kept k;
    if (n.flags & (kNotForMario | kGuard) && !(n.flags & kSinking)) return k;
    if ((n.name.starts_with("Evt") && !wet(n)) || n.name.starts_with("Event") || n.name.starts_with("Item") || n.name.starts_with("BB") ||
        n.name.starts_with("Btl_") || n.name.starts_with("Collision_Bridge"))
        return k;
    bool deadly = n.flags & kInvisible && (n.name.starts_with("Lava") || n.name.starts_with("Magma") || n.name.starts_with("Toge"));
    if (deadly) {
        k.deadly = k.floor = k.wall = true;
        return k;
    }
    k.wall = true;
    k.floor = !(n.flags & (kSlide | kSteep));
    k.seen = !(n.flags & kInvisible) && !has(n.name, "Tomei");
    return k;
}

struct Hit {
    int cell;
    float y;
    int face;
    bool operator<(const Hit& o) const { return cell != o.cell ? cell < o.cell : y < o.y; }
};
struct Level {
    float y, low;
    bool open = true, reached = false, shown = false, deadly = false;
    int patch = -1, side[4] = {-1, -1, -1, -1};
    float amount = 0, slope = 0;
    uint32_t node = 0;
};
struct Span {
    int cell;
    float low, high;
    bool operator<(const Span& o) const { return cell != o.cell ? cell < o.cell : low < o.low; }
};

struct Grid {
    float x0, z0, size;
    int w, h;
    std::vector<int> first, wallFirst;
    std::vector<Level> levels;
    std::vector<Span> walls;

    int column(float x) const { return (int)std::floor((x - x0) / size); }
    int line(float z) const { return (int)std::floor((z - z0) / size); }
    float x(int i) const { return x0 + (i + .5f) * size; }
    float z(int j) const { return z0 + (j + .5f) * size; }
    bool inside(int i, int j) const { return i >= 0 && j >= 0 && i < w && j < h; }
    bool blocked(int cell, float feet) const {
        for (int s = wallFirst[cell]; s < wallFirst[cell + 1]; s++)
            if (walls[s].high > feet + kStep && walls[s].low < feet + kHead) return true;
        return false;
    }
    int near(int cell, float y, float below, float above) const {
        int best = -1;
        for (int l = first[cell]; l < first[cell + 1]; l++)
            if (levels[l].y >= y - below && levels[l].y <= y + above && (best < 0 || std::fabs(levels[l].y - y) < std::fabs(levels[best].y - y))) best = l;
        return best;
    }
};

template <class F>
void cells(const Grid& g, const Point* p, F f) {
    float area = (p[1].x - p[0].x) * (p[2].z - p[0].z) - (p[1].z - p[0].z) * (p[2].x - p[0].x);
    if (std::fabs(area) < 1e-6f) return;
    auto [left, right] = std::minmax({p[0].x, p[1].x, p[2].x});
    auto [top, bottom] = std::minmax({p[0].z, p[1].z, p[2].z});
    int i0 = std::max(0, g.column(left)), i1 = std::min(g.w - 1, g.column(right)), j1 = std::min(g.h - 1, g.line(bottom));
    for (int j = std::max(0, g.line(top)); j <= j1; j++)
        for (int i = i0; i <= i1; i++) {
            float x = g.x(i), z = g.z(j);
            float b = ((x - p[0].x) * (p[2].z - p[0].z) - (z - p[0].z) * (p[2].x - p[0].x)) / area;
            float c = ((p[1].x - p[0].x) * (z - p[0].z) - (p[1].z - p[0].z) * (x - p[0].x)) / area;
            if (b >= -1e-4f && c >= -1e-4f && b + c <= 1.0001f) f(i, j, p[0].y + b * (p[1].y - p[0].y) + c * (p[2].y - p[0].y));
        }
}

template <class T>
void by_cell(std::vector<T>& list, int count) {
    std::vector<int> at(count + 1, 0);
    for (const T& t : list) at[t.cell + 1]++;
    for (int c = 0; c < count; c++) at[c + 1] += at[c];
    std::vector<T> out(list.size());
    std::vector<int> to(at.begin(), at.end() - 1);
    for (const T& t : list) out[to[t.cell]++] = t;
    for (int c = 0; c < count; c++)
        if (at[c + 1] - at[c] > 1) std::sort(out.begin() + at[c], out.begin() + at[c + 1]);
    list.swap(out);
}

struct Flat {
    float x, z;
};
struct Outline {
    std::vector<int> items;
    std::vector<Flat> points;
    bool closed;
};

template <class In, class Next, class Cut, class Where>
std::vector<Outline> outlines(int count, In in, Next next, Cut cut, Where where) {
    static const int kTurn[4] = {2, 3, 1, 0}, kBack[4] = {1, 0, 3, 2}, kStep4[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    auto inside = [&](int l) { return l >= 0 && in(l); };
    std::vector<Outline> out;
    std::vector<int> then(4 * (size_t)count, -1), ring;
    std::vector<uint8_t> led(4 * (size_t)count, 0);
    std::vector<int> all;
    for (int l = 0; l < count; l++) {
        if (!in(l)) continue;
        for (int k = 0; k < 4; k++) {
            if (inside(next(l, k))) continue;
            int t = kTurn[k], ahead = next(l, t), to = -1;
            all.push_back(4 * l + k);
            if (!inside(ahead)) {
                to = 4 * l + t;
            } else if (int corner = next(ahead, k); !inside(corner)) {
                to = 4 * ahead + k;
            } else if (!inside(next(corner, kBack[t]))) {
                to = 4 * corner + kBack[t];
            }
            if (to >= 0 && !led[to]) then[4 * l + k] = to, led[to] = 1;
        }
    }
    for (int turn = 0; turn < 2; turn++)
        for (int s : all) {
            if ((!turn && led[s]) || then[s] == -2) continue;
            ring.clear();
            bool whole = turn;
            for (int e = s, to; e >= 0 && then[e] != -2; e = to) ring.push_back(e), to = then[e], then[e] = -2;
            size_t n = ring.size(), start = n;
            std::vector<uint8_t> drawn(n);
            for (size_t i = 0; i < n; i++) drawn[i] = cut(ring[i] / 4, next(ring[i] / 4, ring[i] % 4));
            for (size_t i = 0, gap = 0; i < n; i++) {
                if (drawn[i] && gap && gap < i && gap <= 6) std::fill(drawn.begin() + (i - gap), drawn.begin() + i, 1);
                gap = drawn[i] ? 0 : gap + 1;
            }
            start = std::find(drawn.begin(), drawn.end(), 0) - drawn.begin();
            Outline line{{}, {}, start == n && whole};
            auto flush = [&] {
                if (line.points.size() > 1) out.push_back(line);
                line.items.clear(), line.points.clear();
            };
            for (size_t i = 0; i < n; i++) {
                size_t q = (start == n || !whole ? i : start + i) % n;
                int item = ring[q] / 4, way = ring[q] % 4;
                if (!drawn[q]) {
                    flush();
                    continue;
                }
                Flat p = where(item);
                line.items.push_back(item), line.points.push_back({p.x + kStep4[way][0] * .5f, p.z + kStep4[way][1] * .5f});
            }
            flush();
        }
    return out;
}

float beside(Flat a, Flat b, Flat p) {
    float dx = b.x - a.x, dz = b.z - a.z, d = std::hypot(dx, dz);
    return d < 1e-6f ? std::hypot(p.x - a.x, p.z - a.z) : ((p.x - a.x) * dz - (p.z - a.z) * dx) / d;
}

std::vector<int> simple(const std::vector<Flat>& p, bool closed, float slack) {
    int n = (int)p.size();
    std::vector<uint8_t> keep(n + 1, 0);
    std::vector<std::pair<int, int>> todo;
    auto at = [&](int i) { return p[i % n]; };
    keep[0] = 1;
    if (closed) {
        int far = 0;
        float best = -1;
        for (int i = 0; i < n; i++)
            if (float d = std::hypot(p[i].x - p[0].x, p[i].z - p[0].z); d > best) best = d, far = i;
        keep[far] = keep[n] = 1, todo = {{0, far}, {far, n}};
    } else {
        keep[n - 1] = 1, todo = {{0, n - 1}};
    }
    while (!todo.empty()) {
        auto [a, b] = todo.back();
        todo.pop_back();
        int far = -1;
        float best = slack;
        for (int i = a + 1; i < b; i++)
            if (float d = std::fabs(beside(at(a), at(b), at(i))); d > best) best = d, far = i;
        if (far >= 0) keep[far] = 1, todo.push_back({a, far}), todo.push_back({far, b});
    }
    std::vector<int> out;
    for (int i = 0; i < n; i++)
        if (keep[i]) out.push_back(i);
    return out;
}

std::vector<Flat> fitted(const std::vector<Flat>& p, const std::vector<int>& at, bool closed) {
    int n = (int)at.size(), all = (int)p.size(), parts = closed ? n : n - 1;
    struct Line {
        Flat on, way;
        bool good;
    };
    std::vector<Line> lines;
    for (int s = 0; s < parts; s++) {
        int first = at[s], last = s + 1 < n ? at[s + 1] : at[0] + all, m = last - first + 1;
        Flat a = p[first], b = p[last % all];
        float dx = b.x - a.x, dz = b.z - a.z, length = std::max(1e-6f, std::hypot(dx, dz)), x = 0, z = 0;
        for (int i = first; i <= last; i++) x += p[i % all].x / m, z += p[i % all].z / m;
        Line line{{x, z}, {dx / length, dz / length}, m > 4};
        if (length > 3 && std::fabs(dz) < std::max(1.6f, .03f * length) && std::fabs(dx) > 3 * std::fabs(dz)) line.way = {dx < 0 ? -1.f : 1.f, 0}, line.good = true;
        else if (length > 3 && std::fabs(dx) < std::max(1.6f, .03f * length) && std::fabs(dz) > 3 * std::fabs(dx)) line.way = {0, dz < 0 ? -1.f : 1.f}, line.good = true;
        lines.push_back(line);
    }
    std::vector<Flat> out;
    auto foot = [&](const Line& l, Flat q) {
        float t = (q.x - l.on.x) * l.way.x + (q.z - l.on.z) * l.way.z;
        return Flat{l.on.x + t * l.way.x, l.on.z + t * l.way.z};
    };
    for (int i = 0; i < n; i++) {
        Flat q = p[at[i]];
        const Line* before = i ? &lines[i - 1] : closed ? &lines[parts - 1] : nullptr;
        const Line* after = i < parts ? &lines[i] : nullptr;
        if (before && !before->good) before = nullptr;
        if (after && !after->good) after = nullptr;
        if (before && after) {
            float d = before->way.x * after->way.z - before->way.z * after->way.x;
            if (std::fabs(d) > .2f) {
                float t = ((after->on.x - before->on.x) * after->way.z - (after->on.z - before->on.z) * after->way.x) / d;
                Flat c{before->on.x + t * before->way.x, before->on.z + t * before->way.z};
                if (std::hypot(c.x - q.x, c.z - q.z) < 1.6f) q = c;
            } else {
                Flat a = foot(*before, q), b = foot(*after, q);
                q = {(a.x + b.x) / 2, (a.z + b.z) / 2};
            }
        } else if (before || after) {
            q = foot(before ? *before : *after, q);
        }
        out.push_back(q);
    }
    return out;
}

bool within(const std::vector<Flat>& p, float x, float z) {
    bool in = false;
    for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++)
        if ((p[i].z > z) != (p[j].z > z) && x < (p[j].x - p[i].x) * (z - p[i].z) / (p[j].z - p[i].z) + p[i].x) in = !in;
    return in;
}

float size_of(const std::vector<Flat>& p) {
    float sum = 0;
    for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++) sum += p[j].x * p[i].z - p[i].x * p[j].z;
    return std::fabs(sum) / 2;
}

void wall_spans(const Grid& g, const Point* p, std::vector<Span>& out) {
    auto [left, right] = std::minmax({p[0].x, p[1].x, p[2].x});
    auto [top, bottom] = std::minmax({p[0].z, p[1].z, p[2].z});
    bool alongX = right - left >= bottom - top;
    float from = alongX ? left : top, to = alongX ? right : bottom;
    from = std::max(from, alongX ? g.x0 : g.z0), to = std::min(to, alongX ? g.x0 + g.w * g.size : g.z0 + g.h * g.size);
    if (from > to) return;
    int steps = std::max(1, (int)std::ceil((to - from) / (g.size * .5f)));
    for (int s = 0; s <= steps; s++) {
        float at = from + (to - from) * s / steps, y0 = 1e9f, y1 = -1e9f, o0 = 1e9f, o1 = -1e9f;
        for (int k = 0; k < 3; k++) {
            Point a = p[k], b = p[(k + 1) % 3];
            float u = alongX ? a.x : a.z, v = alongX ? b.x : b.z, q = alongX ? a.z : a.x, r = alongX ? b.z : b.x;
            if ((u < at && v < at) || (u > at && v > at)) continue;
            auto add = [&](float t) {
                float y = a.y + (b.y - a.y) * t, o = q + (r - q) * t;
                y0 = std::min(y0, y), y1 = std::max(y1, y), o0 = std::min(o0, o), o1 = std::max(o1, o);
            };
            if (std::fabs(v - u) < 1e-5f) add(0), add(1);
            else add(std::clamp((at - u) / (v - u), 0.f, 1.f));
        }
        if (y0 > y1) continue;
        int along = alongX ? g.column(at) : g.line(at), a = alongX ? g.line(o0) : g.column(o0), b = alongX ? g.line(o1) : g.column(o1);
        for (int o = std::max(0, a); o <= std::min(b, (alongX ? g.h : g.w) - 1); o++) {
            int i = alongX ? along : o, j = alongX ? o : along;
            if (!g.inside(i, j)) continue;
            int cell = j * g.w + i;
            if (!out.empty() && out.back().cell == cell && y0 <= out.back().high + .1f && y1 >= out.back().low - .1f)
                out.back().low = std::min(out.back().low, y0), out.back().high = std::max(out.back().high, y1);
            else out.push_back({cell, y0, y1});
        }
    }
}
}

namespace {
std::vector<std::array<Flat, 3>> ears(std::vector<Flat> p) {
    std::vector<std::array<Flat, 3>> out;
    auto turn = [](Flat a, Flat b, Flat c) { return (b.x - a.x) * (c.z - a.z) - (b.z - a.z) * (c.x - a.x); };
    float sum = 0;
    for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++) sum += p[j].x * p[i].z - p[i].x * p[j].z;
    if (sum < 0) std::reverse(p.begin(), p.end());
    while (p.size() > 2) {
        size_t n = p.size(), cut = n;
        for (size_t i = 0; i < n && cut == n; i++) {
            Flat a = p[(i + n - 1) % n], b = p[i], c = p[(i + 1) % n];
            if (turn(a, b, c) <= 0) continue;
            bool free = true;
            for (size_t k = 0; k < n && free; k++)
                if (k != i && k != (i + 1) % n && k != (i + n - 1) % n) free = turn(a, b, p[k]) < 0 || turn(b, c, p[k]) < 0 || turn(c, a, p[k]) < 0;
            if (free) cut = i;
        }
        size_t i = cut == n ? 0 : cut;
        if (cut != n) out.push_back({p[(i + n - 1) % n], p[i], p[(i + 1) % n]});
        p.erase(p.begin() + i);
    }
    return out;
}

std::vector<std::vector<Flat>> solids(const Mesh& mesh, const std::vector<Kept>& kept, const Grid& g, const std::vector<int>& cells, std::vector<uint8_t>& mine, float level, bool wall) {
    int i0 = g.w, i1 = 0, j0 = g.h, j1 = 0;
    for (int c : cells) mine[c] = 1, i0 = std::min(i0, c % g.w), i1 = std::max(i1, c % g.w), j0 = std::min(j0, c / g.w), j1 = std::max(j1, c / g.w);
    Grid f;
    float wide = std::max(i1 - i0, j1 - j0) * g.size + 4;
    f.size = std::max(.2f, wide / 220), f.x0 = g.x0 + i0 * g.size - 1.5f, f.z0 = g.z0 + j0 * g.size - 1.5f;
    f.w = (int)(((i1 - i0 + 1) * g.size + 3) / f.size) + 1, f.h = (int)(((j1 - j0 + 1) * g.size + 3) / f.size) + 1;
    int count = f.w * f.h;
    std::vector<uint8_t> in(count, 0), near(count, 0);
    for (int c = 0; c < count; c++) {
        int i = g.column(f.x(c % f.w)), j = g.line(f.z(c / f.w));
        for (int k = 0; k < 9 && !near[c]; k++) near[c] = g.inside(i + k % 3 - 1, j + k / 3 - 1) && mine[(j + k / 3 - 1) * g.w + i + k % 3 - 1];
    }
    std::vector<Span> spans;
    for (const Face& face : mesh.faces) {
        if (!kept[face.node].wall) continue;
        auto [x0, x1] = std::minmax({face.p[0].x, face.p[1].x, face.p[2].x});
        auto [y0, y1] = std::minmax({face.p[0].y, face.p[1].y, face.p[2].y});
        auto [z0, z1] = std::minmax({face.p[0].z, face.p[1].z, face.p[2].z});
        if (!(x1 > f.x0 && z1 > f.z0 && x0 < f.x0 + f.w * f.size && z0 < f.z0 + f.h * f.size && y1 > level + .8f && y0 < level + kHead)) continue;
        if (std::fabs(face.normal.y) > .1f) level_map::cells(f, face.p, [&](int i, int j, float y) { in[j * f.w + i] |= y > level + .8f && y < level + 2 * kHead; });
        spans.clear();
        wall_spans(f, face.p, spans);
        for (const Span& s : spans) in[s.cell] |= s.high > level + .8f && s.low < level + kHead;
    }
    float raised = 0;
    for (int c = 0; c < count; c++) in[c] &= near[c];
    int reach = std::max(1, (int)std::lround(.4f / f.size));
    for (int step = 0; step < 2; step++) {
        std::vector<uint8_t> old = in;
        for (int j = 0; j < f.h; j++)
            for (int i = 0; i < f.w; i++)
                for (int b = -reach; b <= reach && old[j * f.w + i] == step; b++)
                    for (int a = -reach; a <= reach; a++)
                        if (a * a + b * b <= reach * reach && f.inside(i + a, j + b) && old[(j + b) * f.w + i + a] != step) {
                            in[j * f.w + i] = !step, b = reach;
                            break;
                        }
    }
    std::vector<int> queue;
    std::vector<uint8_t> outside(count, 0);
    auto visit = [&](int c) {
        if (!in[c] && !outside[c]) outside[c] = 1, queue.push_back(c);
    };
    for (int i = 0; i < f.w; i++) visit(i), visit((f.h - 1) * f.w + i);
    for (int j = 0; j < f.h; j++) visit(j * f.w), visit(j * f.w + f.w - 1);
    for (int c = 0; c < count; c++)
        if (!near[c]) visit(c);
    auto next = [&](int c, int k) {
        static const int kWay[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
        int i = c % f.w + kWay[k][0], j = c / f.w + kWay[k][1];
        return f.inside(i, j) ? j * f.w + i : -1;
    };
    for (size_t q = 0; q < queue.size(); q++)
        for (int k = 0; k < 4; k++)
            if (int n = next(queue[q], k); n >= 0) visit(n);
    for (int c = 0; c < count; c++) raised += !outside[c];
    bool flat = raised * f.size * f.size < .4f * cells.size() * g.size * g.size;
    if (flat)
        for (int c = 0; c < count; c++) {
            int i = g.column(f.x(c % f.w)), j = g.line(f.z(c / f.w));
            outside[c] = !(g.inside(i, j) && mine[j * g.w + i]);
        }
    for (int c : cells) mine[c] = 0;
    int thin = wall && wide > 3 * kLong ? (int)std::lround(kNarrow / 2 / f.size) : 0;
    for (int step = 0; step < 2 && thin; step++) {
        std::vector<int> ring;
        std::vector<int> far(count, -1);
        for (int c = 0; c < count; c++)
            if (outside[c] == !step) far[c] = 0, ring.push_back(c);
        for (size_t q = 0; q < ring.size(); q++) {
            int i = ring[q] % f.w, j = ring[q] / f.w;
            if (far[ring[q]] == thin) break;
            for (int k = 0; k < 9; k++)
                if (int n = (j + k / 3 - 1) * f.w + i + k % 3 - 1; f.inside(i + k % 3 - 1, j + k / 3 - 1) && far[n] < 0) far[n] = far[ring[q]] + 1, outside[n] = !step, ring.push_back(n);
        }
    }
    std::vector<std::vector<Flat>> out;
    for (const Outline& line : outlines(count, [&](int c) { return !outside[c]; }, next, [](int, int) { return true; }, [&](int c) { return Flat{(float)(c % f.w), (float)(c / f.w)}; })) {
        float sum = 0;
        for (size_t i = 0, n = line.points.size(); i < n; i++) sum += line.points[i].x * line.points[(i + 1) % n].z - line.points[(i + 1) % n].x * line.points[i].z;
        float around = 0;
        std::vector<int> at = simple(line.points, true, .3f / f.size + .5f);
        for (size_t i = 0, n = at.size(); i < n; i++) around += std::hypot(line.points[at[i]].x - line.points[at[(i + 1) % n]].x, line.points[at[i]].z - line.points[at[(i + 1) % n]].z);
        if (!line.closed || sum / 2 * f.size * f.size < kSmallThing || sum * f.size < 1.2f * around) continue;
        std::vector<Flat> shape = fitted(line.points, simple(line.points, true, std::max(1.05f, (flat ? .8f : .3f) / f.size)), true);
        for (Flat& p : shape) p = {f.x0 + (p.x + .5f) * f.size, f.z0 + (p.z + .5f) * f.size};
        out.push_back(shape);
    }
    return out;
}

struct Frame {
    Point lo, hi;
};

bool walk(const Mesh& mesh, const std::vector<Kept>& kept, const std::vector<Point>& marks, const Frame& whole, Frame& box, bool last, std::vector<Area>& out) {
    Grid g;
    const Point lo = box.lo, hi = box.hi;
    g.size = std::max(.5f, std::max(hi.x - lo.x, hi.z - lo.z) / 450);
    g.x0 = lo.x - 2 * g.size, g.z0 = lo.z - 2 * g.size;
    g.w = (int)((hi.x - lo.x) / g.size) + 5, g.h = (int)((hi.z - lo.z) / g.size) + 5;
    int count = g.w * g.h;

    std::vector<Hit> hits;
    std::vector<Span> spans;
    for (size_t i = 0; i < mesh.faces.size(); i++) {
        const Face& f = mesh.faces[i];
        const Kept& k = kept[f.node];
        if (!k.wall) continue;
        bool finite = true;
        for (const Point& p : f.p) finite = finite && std::fabs(p.x) < 1e5f && std::fabs(p.y) < 1e5f && std::fabs(p.z) < 1e5f;
        if (!finite) continue;
        if (f.normal.y > kFloor && k.floor) {
            cells(g, f.p, [&](int x, int z, float y) { hits.push_back({z * g.w + x, y, (int)i}); });
        } else if (std::fabs(f.normal.y) <= kFloor || f.normal.y > 0) {
            wall_spans(g, f.p, spans);
        } else {
            cells(g, f.p, [&](int x, int z, float y) { spans.push_back({z * g.w + x, y - .05f, y}); });
        }
    }
    by_cell(hits, count), by_cell(spans, count);
    for (const Span& s : spans)
        if (!g.walls.empty() && g.walls.back().cell == s.cell && s.low <= g.walls.back().high) g.walls.back().high = std::max(g.walls.back().high, s.high);
        else g.walls.push_back(s);
    g.first.assign(count + 1, 0), g.wallFirst.assign(count + 1, 0);
    {
        size_t h = 0, s = 0;
        for (int c = 0; c < count; c++) {
            g.first[c] = (int)g.levels.size(), g.wallFirst[c] = (int)s;
            while (s < g.walls.size() && g.walls[s].cell == c) s++;
            for (; h < hits.size() && hits[h].cell == c; h++) {
                uint32_t node = mesh.faces[hits[h].face].node;
                bool deadly = kept[node].deadly;
                float up = mesh.faces[hits[h].face].normal.y, slope = std::sqrt(std::max(0.f, 1 - up * up)) / up;
                if ((int)g.levels.size() > g.first[c] && hits[h].y - g.levels.back().low < .6f) g.levels.back().y = hits[h].y, g.levels.back().deadly |= deadly, g.levels.back().node = kept[node].seen ? node : g.levels.back().node;
                else g.levels.push_back({hits[h].y, hits[h].y}), g.levels.back().deadly = deadly, g.levels.back().node = node;
                g.levels.back().slope = slope;
            }
        }
        g.first[count] = (int)g.levels.size(), g.wallFirst[count] = (int)g.walls.size();
    }

    static const int kSide[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    int body = std::max(1, (int)std::lround(kBody / g.size));
    std::vector<int> cellOf(g.levels.size());
    for (int c = 0; c < count; c++) {
        int i = c % g.w, j = c / g.w;
        bool drowned = false;
        for (int l = g.first[c + 1] - 1; l >= g.first[c]; l--) {
            Level& v = g.levels[l];
            cellOf[l] = c;
            if (drowned |= v.deadly) {
                v.open = false;
                continue;
            }
            if (l + 1 < g.first[c + 1] && g.levels[l + 1].low < v.y + kHead && g.levels[l + 1].low > v.y + kStep) v.open = false;
            for (int k = 0; k < 4; k++)
                if (g.inside(i + kSide[k][0], j + kSide[k][1])) v.side[k] = g.near(c + kSide[k][1] * g.w + kSide[k][0], v.y, kStep, kStep);
            for (int b = -body; b <= body && v.open; b++)
                for (int a = -body; a <= body && v.open; a++)
                    if (a * a + b * b <= body * body && g.inside(i + a, j + b) && g.blocked(c + b * g.w + a, v.y)) v.open = false;
        }
    }

    std::vector<int> todo;
    auto reach = [&](int l) {
        if (!g.levels[l].reached) g.levels[l].reached = true, todo.push_back(l);
    };
    const float cellArea = g.size * g.size;
    std::vector<int> seeds;
    auto seed = [&](const Point& p, float range) {
        if (!(std::fabs(p.x) < 1e4f && std::fabs(p.y) < 1e4f && std::fabs(p.z) < 1e4f)) return;
        int best = -1, r = (int)(range / g.size), ci = g.column(p.x), cj = g.line(p.z);
        float cost = 1e9f;
        for (int j = std::max(0, cj - r); j <= std::min(g.h - 1, cj + r); j++)
            for (int i = std::max(0, ci - r); i <= std::min(g.w - 1, ci + r); i++)
                for (int c = j * g.w + i, l = g.first[c]; l < g.first[c + 1]; l++) {
                    float up = g.levels[l].y - p.y, d = std::hypot(g.x(i) - p.x, g.z(j) - p.z) + (up > 1.5f ? 3 * up : std::fabs(up) * .7f);
                    if (g.levels[l].open && d < cost && (range > 12 || (up < 6 && up > -14))) cost = d, best = l;
                }
        if (best >= 0) reach(best), seeds.push_back(best);
    };
    for (const Point& p : marks) seed(p, 12);
    if (seeds.empty())
        for (const Point& p : marks) seed(p, 1e3f);

    struct Air {
        int cell;
        float top, left;
    };
    std::vector<float> airTop(count, kNone), airLeft(count, 0);
    std::vector<Air> air;
    size_t next = 0;
    while (!todo.empty() || next < air.size()) {
        if (!todo.empty()) {
            int l = todo.back(), c = cellOf[l], i = c % g.w, j = c / g.w;
            todo.pop_back();
            float y = g.levels[l].y;
            bool edge = false;
            for (int k = 0; k < 4; k++) {
                if (!g.inside(i + kSide[k][0], j + kSide[k][1])) continue;
                int to = g.levels[l].side[k];
                if (to >= 0 && g.levels[to].open) reach(to);
                else edge = true;
            }
            if (edge && (airTop[c] < y + kJump - .3f || airLeft[c] < kLeap)) airTop[c] = y + kJump, airLeft[c] = kLeap, air.push_back({c, y + kJump, kLeap});
            continue;
        }
        Air a = air[next++];
        if (next > 100000) air.erase(air.begin(), air.begin() + next), next = 0;
        int i = a.cell % g.w, j = a.cell / g.w;
        float left = a.left - g.size;
        if (left < 0) continue;
        for (auto [u, v] : kSide) {
            if (!g.inside(i + u, j + v)) continue;
            int n = a.cell + v * g.w + u;
            if (airTop[n] >= a.top - .3f && airLeft[n] >= left - .01f) continue;
            float feet = a.top;
            if (g.blocked(n, feet) && (feet -= kJump / 2, g.blocked(n, feet)) && (feet -= kJump / 2, g.blocked(n, feet))) continue;
            int to = -1;
            for (int l = g.first[n]; l < g.first[n + 1]; l++)
                if (g.levels[l].y <= feet + .3f && g.levels[l].y > a.top - kJump - kDrop) to = l;
            if (to >= 0 && g.levels[to].open) reach(to);
            airTop[n] = a.top, airLeft[n] = left;
            air.push_back({n, a.top, left});
        }
    }

    auto stem = [&](uint32_t node) {
        const std::string& name = mesh.nodes[node].name;
        return name.substr(0, std::find_if(name.begin(), name.end(), [](char c) { return !std::isalpha((unsigned char)c); }) - name.begin());
    };
    std::vector<int> nameArea(mesh.nodes.size(), 0);
    int reachedArea = 0;
    for (const Level& v : g.levels)
        if (v.reached) nameArea[v.node]++, reachedArea++;
    std::set<std::string> floorNames;
    for (size_t n = 0; n < nameArea.size(); n++)
        if (nameArea[n] * 50 > reachedArea && kept[n].seen) floorNames.insert(stem((uint32_t)n));
    std::vector<uint8_t> floored(count, 0), used(count, 0);
    for (size_t l = 0; l < g.levels.size(); l++) floored[cellOf[l]] |= g.levels[l].reached;
    std::vector<int> island;
    std::vector<uint8_t> looked(g.levels.size(), 0);
    std::vector<int> peopled;
    for (const Point& p : mesh.placed) {
        int i = g.column(p.x), j = g.line(p.z);
        if (!g.inside(i, j)) continue;
        int best = -1;
        for (int l = g.first[j * g.w + i]; l < g.first[j * g.w + i + 1]; l++)
            if (g.levels[l].y < p.y + 1.5f && g.levels[l].y > p.y - 16) best = l;
        if (best >= 0) peopled.push_back(best);
    }
    for (int s : peopled) {
        if (looked[s] || g.levels[s].reached || !g.levels[s].open) continue;
        island.assign(1, s), looked[s] = 1;
        int touching = 0, named = 0;
        for (size_t q = 0; q < island.size(); q++) {
            const Level& v = g.levels[island[q]];
            touching += floored[cellOf[island[q]]], named += kept[v.node].seen && floorNames.count(stem(v.node));
            for (int to : v.side)
                if (to >= 0 && g.levels[to].open && !g.levels[to].reached && !looked[to]) looked[to] = 1, island.push_back(to);
        }
        if (island.size() * cellArea < kSmallest || touching) continue;
        std::fill(used.begin(), used.end(), 0);
        std::vector<std::pair<int, float>> line;
        for (int l : island)
            if (!used[cellOf[l]]) used[cellOf[l]] = 1, line.push_back({cellOf[l], g.levels[l].y});
        size_t end = line.size(), q = 0;
        bool joined = named * 4 > 3 * (int)island.size() && island.size() * cellArea < kIsland;
        for (int far = 0; far < (int)(kApart / g.size) && !joined && q < line.size(); far++, end = line.size())
            for (; q < end && !joined; q++) {
                auto [c, y] = line[q];
                joined = floored[c];
                for (auto [a, b] : kSide) {
                    int n = c + b * g.w + a;
                    if (g.inside(c % g.w + a, c / g.w + b) && !used[n] && !g.blocked(n, y)) used[n] = 1, line.push_back({n, y});
                }
            }
        if (joined)
            for (int l : island) g.levels[l].reached = true;
    }

    if (!last) {
        int i0 = g.w, i1 = 0, j0 = g.h, j1 = 0;
        for (size_t l = 0; l < g.levels.size(); l++)
            if (int c = cellOf[l]; g.levels[l].reached) i0 = std::min(i0, c % g.w), i1 = std::max(i1, c % g.w), j0 = std::min(j0, c / g.w), j1 = std::max(j1, c / g.w);
        int rim = 2 + (int)std::ceil(4 / g.size);
        bool more = false;
        auto widen = [&](bool near, float& edge, float limit, float by) {
            if (near && std::fabs(limit - edge) > .5f) more = true, edge = by < 0 ? std::max(limit, edge + by) : std::min(limit, edge + by);
        };
        widen(i0 < rim, box.lo.x, whole.lo.x, -kMargin), widen(i1 >= g.w - rim, box.hi.x, whole.hi.x, kMargin);
        widen(j0 < rim, box.lo.z, whole.lo.z, -kMargin), widen(j1 >= g.h - rim, box.hi.z, whole.hi.z, kMargin);
        if (more) return false;
    }

    std::vector<int> edge, more;
    for (size_t l = 0; l < g.levels.size(); l++)
        if (g.levels[l].reached) g.levels[l].shown = true, edge.push_back((int)l);
    for (int r = 0; r <= body; r++) {
        more.clear();
        for (int l : edge)
            for (int to : g.levels[l].side)
                if (to >= 0 && !g.levels[to].shown && !g.levels[to].deadly && !g.blocked(cellOf[to], g.levels[to].y)) g.levels[to].shown = true, more.push_back(to);
        size_t straight = more.size();
        for (size_t m = 0; m < straight; m++)
            for (int k = 0; k < 4; k++) {
                int next = g.levels[more[m]].side[k];
                if (next < 0 || g.levels[next].shown || g.levels[next].deadly || g.blocked(cellOf[next], g.levels[next].y)) continue;
                bool across = false;
                for (int turn = 0; turn < 4; turn++) across = across || (turn / 2 != k / 2 && g.levels[next].side[turn] >= 0 && g.levels[g.levels[next].side[turn]].shown);
                if (across) g.levels[next].shown = true, more.push_back(next);
            }
        edge.swap(more);
    }
    more.clear();
    for (size_t l = 0; l < g.levels.size(); l++) {
        if (!g.levels[l].shown) continue;
        for (int k = 0; k < 4; k++) {
            int to = g.levels[l].side[k];
            if (to < 0 || g.levels[to].shown || g.levels[to].deadly || !g.blocked(cellOf[to], g.levels[to].y)) continue;
            int c = cellOf[to], i = c % g.w, j = c / g.w, a = kSide[k][0], b = kSide[k][1];
            float y = g.levels[to].y, top = y;
            for (int s = g.wallFirst[c]; s < g.wallFirst[c + 1]; s++)
                if (g.walls[s].low < y + kHead) top = std::max(top, g.walls[s].high);
            bool parts = false;
            for (int s = 1; s <= body + 2 && top > y + kJump && g.inside(i + s * a, j + s * b) && !parts; s++)
                if (int n = g.near(c + s * (b * g.w + a), y, kStep, kStep); n >= 0) parts = g.levels[n].reached;
            if (!parts) more.push_back(to);
        }
    }
    for (int l : more) g.levels[l].shown = true;
    std::fill(looked.begin(), looked.end(), 0);
    for (size_t s = 0; s < g.levels.size(); s++) {
        if (looked[s] || g.levels[s].shown || g.levels[s].deadly) continue;
        island.assign(1, (int)s), looked[s] = 1;
        int rim = 0, inside = 0;
        for (size_t q = 0; q < island.size(); q++)
            for (int to : g.levels[island[q]].side) {
                if (to < 0 || g.levels[to].shown || g.levels[to].deadly) rim++, inside += to >= 0 && g.levels[to].shown;
                else if (!looked[to]) looked[to] = 1, island.push_back(to);
            }
        if (island.size() * cellArea < kSpeck && inside * 10 >= rim * 9)
            for (int l : island) g.levels[l].shown = true;
    }

    for (int c = 0; c < count; c++)
        for (int l = g.first[c]; l + 1 < g.first[c + 1]; l++)
            if (Level &a = g.levels[l], &b = g.levels[l + 1]; a.shown != b.shown && b.y - a.y < 1.25f && !a.deadly && !b.deadly) a.shown = b.shown = true;

    std::vector<int> patchSize, patchLow, patchRim, member;
    std::vector<uint8_t> patchKept;
    auto patches = [&](auto joined) {
        patchSize.clear();
        for (Level& v : g.levels) v.patch = -1;
        for (size_t s = 0; s < g.levels.size(); s++) {
            if (!g.levels[s].shown || g.levels[s].patch >= 0) continue;
            int id = (int)patchSize.size();
            patchSize.push_back(0);
            g.levels[s].patch = id, todo.assign(1, (int)s);
            while (!todo.empty()) {
                int l = todo.back();
                todo.pop_back(), patchSize[id]++;
                for (int to : g.levels[l].side)
                    if (to >= 0 && g.levels[to].shown && g.levels[to].patch < 0 && joined(l, to)) g.levels[to].patch = id, todo.push_back(to);
            }
        }
        patchLow.assign(patchSize.size(), 0), patchRim = patchLow, patchKept.assign(patchSize.size(), 0);
        for (int l : seeds)
            if (g.levels[l].patch >= 0) patchKept[g.levels[l].patch] = 1;
        for (const Level& v : g.levels)
            if (v.patch >= 0 && mesh.nodes[v.node].name.rfind("Now_", 0) == 0) patchKept[v.patch] = 1;
    };
    auto rims = [&] {
        for (size_t l = 0; l < g.levels.size(); l++) {
            const Level& v = g.levels[l];
            if (!v.shown) continue;
            int c = cellOf[l], i = c % g.w, j = c / g.w, look = body + 2;
            for (int k = 0; k < 4; k++) {
                if (v.side[k] >= 0 && g.levels[v.side[k]].shown && g.levels[v.side[k]].patch == v.patch) continue;
                patchRim[v.patch]++;
                for (int s = 1; s <= look; s++) {
                    int a = i + s * kSide[k][0], b = j + s * kSide[k][1], low = -1;
                    if (!g.inside(a, b)) break;
                    for (int n = g.first[b * g.w + a]; n < g.first[b * g.w + a + 1]; n++)
                        if (g.levels[n].shown && g.levels[n].y < v.y && g.levels[n].y > v.y - 2 * kJump && patchSize[g.levels[n].patch] > patchSize[v.patch]) low = n;
                    if (low >= 0) {
                        patchLow[v.patch]++;
                        break;
                    }
                }
            }
        }
    };
    auto level_with = [&](int a, int b) { return std::fabs(g.levels[a].y - g.levels[b].y) < .35f + 1.2f * g.size * std::min(g.levels[a].slope, g.levels[b].slope); };
    patches(level_with);
    {
        std::vector<uint8_t> small(g.levels.size(), 0);
        for (size_t l = 0; l < g.levels.size(); l++) small[l] = g.levels[l].shown && patchSize[g.levels[l].patch] * cellArea < kClutter;
        std::vector<int> leads;
        patches([&](int a, int b) { return small[a] == small[b]; });
        leads.assign(patchSize.size(), 0);
        for (size_t l = 0; l < g.levels.size(); l++)
            if (small[l])
                for (int to : g.levels[l].side)
                    if (to >= 0 && g.levels[to].shown && !small[to]) {
                        if (g.levels[to].y > g.levels[l].y + .1f) leads[g.levels[l].patch]++;
                    }
        rims();
        for (size_t l = 0; l < g.levels.size(); l++) {
            Level& v = g.levels[l];
            if (small[l] && !patchKept[v.patch] && patchSize[v.patch] * cellArea < kClutter && patchLow[v.patch] > .6f * patchRim[v.patch] && leads[v.patch] * g.size < 1) v.shown = false;
        }
    }
    patches([](int, int) { return true; });
    rims();
    {
        std::vector<int> named(patchSize.size(), 0);
        for (const Level& v : g.levels) {
            if (!v.shown) continue;
            const std::string& name = mesh.nodes[v.node].name;
            named[v.patch] += floorNames.count(stem(v.node)) || has(name, "Ground") || has(name, "Floor") || has(name, "Gras") || has(name, "Turf") || has(name, "Sand") || has(name, "Board") || has(name, "Bridge");
        }
        std::vector<uint8_t> loaded(patchSize.size(), 0);
        for (int l : peopled)
            if (g.levels[l].patch >= 0) loaded[g.levels[l].patch] = 1;
        for (Level& v : g.levels) {
            if (!v.shown || patchKept[v.patch] || patchSize[v.patch] * cellArea >= kTop) continue;
            bool ground = named[v.patch] * 2 > patchSize[v.patch];
            if (ground ? !loaded[v.patch] && patchLow[v.patch] > .8f * patchRim[v.patch] : patchLow[v.patch] > .2f * patchRim[v.patch]) v.shown = false;
        }
    }
    patches([](int, int) { return true; });
    rims();
    for (Level& v : g.levels)
        if (v.shown && !patchKept[v.patch] && patchSize[v.patch] * cellArea < kClutter && patchLow[v.patch] > .6f * patchRim[v.patch]) v.shown = false;
        else if (v.shown && !patchKept[v.patch] && (patchSize[v.patch] * cellArea < kSpeck || 2 * patchSize[v.patch] * g.size < kNarrow * patchRim[v.patch])) v.shown = false;

    std::vector<int> above(count, -1);
    for (int c = 0; c < count; c++) {
        float low = kNone;
        for (int l = g.first[c]; l < g.first[c + 1]; l++)
            if (const Level& v = g.levels[l]; v.shown) low = v.y, above[c] = -1;
            else if (above[c] < 0 && low != kNone && !v.deadly && v.y > low + kJump) above[c] = l;
    }
    for (int s = 0; s < count; s++) {
        if (above[s] < 0) continue;
        std::vector<int> list{above[s]};
        const int mine = -2 - s;
        above[s] = mine;
        int rim = 0, deck = 0, patch = -1;
        for (size_t q = 0; q < list.size(); q++)
            for (auto [a, b] : kSide) {
                const int c = cellOf[list[q]], n = g.inside(c % g.w + a, c / g.w + b) ? c + b * g.w + a : -1, l = n < 0 ? -1 : g.near(n, g.levels[list[q]].y, kStep, kStep);
                if (l >= 0 && above[n] == l) list.push_back(l), above[n] = mine;
                else if (l < 0 || above[n] != mine) {
                    rim++;
                    if (l >= 0 && g.levels[l].shown) deck++, patch = g.levels[l].patch;
                }
            }
        if (!deck || deck < .75f * rim || list.size() * cellArea < kSpeck || list.size() * cellArea > kTop) continue;
        for (int l : list) g.levels[l].shown = true, g.levels[l].patch = patch;
    }

    std::vector<int> from(count, -1), queue;
    std::vector<float> floorAt(count, kNone), away(count, 0);
    floored.assign(count, 0);
    for (int c = 0; c < count; c++)
        for (int l = g.first[c]; l < g.first[c + 1]; l++)
            if (g.levels[l].shown && (!floored[c] || patchSize[g.levels[l].patch] > patchSize[g.levels[from[c]].patch])) floored[c] = 1, from[c] = l, floorAt[c] = g.levels[l].y;
    for (int c = 0; c < count; c++)
        if (floored[c]) queue.push_back(c);
    for (size_t q = 0; q < queue.size(); q++) {
        int c = queue[q], i = c % g.w, j = c / g.w;
        if (away[c] > kAround) continue;
        for (auto [a, b] : kSide) {
            int n = c + b * g.w + a;
            if (!g.inside(i + a, j + b) || floorAt[n] != kNone) continue;
            int l = g.near(n, floorAt[c], kStep, kStep);
            floorAt[n] = l >= 0 && !g.levels[l].deadly ? g.levels[l].y : floorAt[c], away[n] = away[c] + g.size, queue.push_back(n);
        }
    }
    std::vector<uint8_t> solid(count, 0), raised(count, 0), patchOf(count, 0);
    int close = (int)std::lround(2 / g.size), notch = (int)std::lround(4 / g.size);
    for (int c = 0; c < count; c++) {
        if (floored[c] || floorAt[c] == kNone) continue;
        int i = c % g.w, j = c / g.w;
        float top = kNone, upper = floorAt[c];
        for (int l = g.first[c]; l < g.first[c + 1]; l++)
            if (!g.levels[l].deadly && g.levels[l].y > floorAt[c] - kStep) top = std::max(top, g.levels[l].y);
        for (int s = g.wallFirst[c]; s < g.wallFirst[c + 1]; s++)
            if (g.walls[s].high > floorAt[c] + .3f && g.walls[s].low < floorAt[c] + kHead) top = std::max(top, g.walls[s].high);
        if (top == kNone) continue;
        for (auto [a, b] : kSide)
            for (int s = 1; s <= close && g.inside(i + s * a, j + s * b); s++)
                if (int n = c + s * (b * g.w + a); floored[n]) upper = std::max(upper, floorAt[n]);
        solid[c] = top > upper + kJump ? 2 : 1;
        raised[c] = top > floorAt[c] + 1;
    }
    struct Thing {
        std::vector<int> cells;
        std::vector<Flat> shape;
        float level = 0, area = 0;
        bool low = false, wall = false;
    };
    std::vector<Thing> blocks;
    std::vector<uint8_t> marked(count, 0);
    for (int l : seeds) marked[cellOf[l]] = 1;
    auto around = [&](const std::vector<int>& list) {
        std::vector<Flat> corners;
        for (int c : list)
            for (int k = 0; k < 4; k++) corners.push_back({c % g.w + (k & 1) - .5f, c / g.w + (k >> 1) - .5f});
        return convex_hull(std::move(corners));
    };
    auto thing = [&](const std::vector<int>& list, bool low) {
        Thing t{list, around(list), 0, list.size() * cellArea, low};
        std::vector<float> levels;
        for (int c : list) levels.push_back(floorAt[c]);
        std::nth_element(levels.begin(), levels.begin() + levels.size() / 2, levels.end());
        t.level = levels[levels.size() / 2];
        blocks.push_back(std::move(t));
    };
    std::vector<int> group;
    std::vector<uint8_t> done(count, 0);
    auto flood = [&](int s, auto in, auto each) {
        group.assign(1, s), done[s] = 1;
        for (size_t q = 0; q < group.size(); q++) {
            int c = group[q], i = c % g.w, j = c / g.w;
            for (const auto& to : kSide) {
                int a = to[0], b = to[1], n = c + b * g.w + a;
                if (!g.inside(i + a, j + b) || !in(n)) each(g.inside(i + a, j + b) ? n : -1);
                else if (!done[n]) done[n] = 1, group.push_back(n);
            }
        }
    };
    for (int s = 0; s < count; s++) {
        if (done[s] || !solid[s]) continue;
        int i0 = g.w, i1 = 0, j0 = g.h, j1 = 0, high = 0, up = 0, rim = 0, open = 0;
        flood(s, [&](int n) { return solid[n] > 0; }, [&](int n) { rim++, open += n >= 0 && floored[n]; });
        if (open < .85f * rim) continue;
        for (int c : group) i0 = std::min(i0, c % g.w), i1 = std::max(i1, c % g.w), j0 = std::min(j0, c / g.w), j1 = std::max(j1, c / g.w), high += solid[c] == 2, up += raised[c];
        float wide = std::max(i1 - i0, j1 - j0) * g.size, area = group.size() * cellArea;
        bool big = (area >= kBig || wide >= kLong) && high * 2 > (int)group.size();
        for (int c : group) patchOf[c] = 1, solid[c] |= 4;
        if (big || area >= kFurniture || (up * 2 > (int)group.size() && area >= kSpeck / 2)) thing(group, !big);
    }
    std::fill(done.begin(), done.end(), 0);
    for (int s = 0; s < count; s++) {
        if (done[s] || solid[s] != 1) continue;
        int rim = 0, open = 0, up = 0;
        flood(s, [&](int n) { return solid[n] == 1; }, [&](int n) { rim++, open += n >= 0 && floored[n]; });
        for (int c : group) up += raised[c];
        float area = group.size() * cellArea;
        if (open < .35f * rim || area < kFurniture / 2 || area > 8 * kFurniture || up * 5 < 2 * (int)group.size()) continue;
        std::vector<int> list = group;
        for (int c : list) patchOf[c] = 1;
        thing(list, true);
        blocks.back().wall = true;
    }
    std::fill(done.begin(), done.end(), 0);
    auto foot = [&](int c) {
        int l = g.near(c, floorAt[c], kStep, kStep);
        return l >= 0 && !g.levels[l].deadly;
    };
    for (int s = 0; s < count; s++) {
        if (done[s] || !solid[s] || patchOf[s]) continue;
        int rim = 0, open = 0, over = 0, high = 0;
        flood(s, [&](int n) { return solid[n] > 0 && !patchOf[n]; }, [&](int n) {
            rim++;
            if (n < 0) return;
            open += floored[n];
            for (int l = g.first[n]; l < g.first[n + 1] && !floored[n]; l++)
                if (g.levels[l].y > floorAt[n] - 15) {
                    over++;
                    break;
                }
        });
        std::vector<int> list;
        for (int c : group)
            if (foot(c)) list.push_back(c), high += (solid[c] & 3) == 2;
        if (open + over < .85f * rim || open < .25f * rim || group.size() * cellArea > kTop || list.size() * 3 < group.size()) continue;
        bool big = list.size() * cellArea >= kBig && high * 2 > (int)list.size();
        for (int c : list) patchOf[c] = 1;
        if (big) thing(list, false);
    }
    for (bool again = true; again;) {
        again = false;
        for (size_t a = 0; a < blocks.size() && !again; a++)
            for (size_t b = a + 1; b < blocks.size() && !again; b++) {
                if (!blocks[a].low || !blocks[b].low || std::fabs(blocks[a].level - blocks[b].level) > kStep) continue;
                float gap = 1e9f;
                for (int turn = 0; turn < 2; turn++) {
                    const std::vector<Flat>&p = blocks[turn ? b : a].shape, &q = blocks[turn ? a : b].shape;
                    for (Flat f : p)
                        for (size_t i = 0; i < q.size(); i++) {
                            Flat u = q[i], v = q[(i + 1) % q.size()];
                            float dx = v.x - u.x, dz = v.z - u.z, t = std::clamp(((f.x - u.x) * dx + (f.z - u.z) * dz) / std::max(1e-6f, dx * dx + dz * dz), 0.f, 1.f);
                            gap = std::min(gap, std::hypot(f.x - u.x - t * dx, f.z - u.z - t * dz));
                        }
                }
                if (gap * g.size > kGap) continue;
                std::vector<int> list = blocks[a].cells;
                list.insert(list.end(), blocks[b].cells.begin(), blocks[b].cells.end());
                std::vector<Flat> shape = around(list);
                if (size_of(shape) > 3 * list.size()) continue;
                blocks[a].cells.swap(list), blocks[a].shape.swap(shape), blocks[a].area += blocks[b].area;
                blocks.erase(blocks.begin() + b);
                again = true;
            }
    }
    for (Thing& t : blocks) {
        if (t.low && size_of(t.shape) * cellArea < (t.wall ? kFurniture / 2 : kFurniture)) {
            t.cells.clear();
            continue;
        }
        for (int c : t.cells) patchOf[c] = 2;
    }
    std::fill(done.begin(), done.end(), 0);
    for (int s = 0; s < count; s++) {
        if (done[s] || floored[s] || patchOf[s] || floorAt[s] == kNone || away[s] > kNarrow) continue;
        int other = 0;
        flood(s, [&](int n) { return !floored[n] && !patchOf[n]; }, [&](int n) { other += n < 0 || !(floored[n] || patchOf[n]); });
        if (!other && group.size() * cellArea < kSpeck)
            for (int c : group) patchOf[c] = 1;
    }
    for (int c = 0; c < count; c++) {
        if (floored[c] || patchOf[c] || floorAt[c] == kNone || (solid[c] & 3) > 1) continue;
        int i = c % g.w, j = c / g.w, sides = 0;
        bool hole = !solid[c];
        for (int k = 0; k < 4; k++)
            for (int s = 1, a = kSide[k][0], b = kSide[k][1]; s <= (hole ? close : notch) && g.inside(i + s * a, j + s * b); s++)
                if (int n = c + s * (b * g.w + a); floored[n] || (solid[n] & 3) == 2) {
                    sides |= floored[n] << k;
                    break;
                }
        if (hole ? sides == 15 : (sides & 3) == 3 || (sides & 12) == 12) patchOf[c] = 1;
    }
    std::vector<uint8_t> veil(count, 0);
    for (int c = 0; c < count; c++) {
        if (!floored[c] || kept[g.levels[from[c]].node].seen) continue;
        int i = c % g.w, j = c / g.w, sides = 0;
        for (int k = 0; k < 4; k++)
            for (int s = 1, a = kSide[k][0], b = kSide[k][1]; s <= close && g.inside(i + s * a, j + s * b); s++)
                if (int n = c + s * (b * g.w + a); floored[n] && kept[g.levels[from[n]].node].seen) {
                    sides |= 1 << k;
                    break;
                }
        veil[c] = sides == 15;
    }
    for (int c = 0; c < count; c++)
        if (patchOf[c])
            if (int l = g.near(c, floorAt[c], kStep, kStep); l >= 0 && !g.levels[l].deadly) g.levels[l].shown = true, patchOf[c] |= 4;

    auto edges = [&](bool ends) {
        return outlines((int)g.levels.size(), [&](int l) { return g.levels[l].shown; }, [&](int l, int k) { return g.levels[l].side[k]; }, [ends](int, int to) { return ends || to >= 0; },
                        [&](int l) { return Flat{(float)(cellOf[l] % g.w), (float)(cellOf[l] / g.w)}; });
    };
    for (int round = 0; round < 2; round++) {
        std::vector<std::pair<int, bool>> change;
        auto fill = [&](const std::vector<Flat>& shape, float y, bool show) {
            float x0 = 1e9f, z0 = 1e9f, x1 = -1e9f, z1 = -1e9f;
            for (Flat f : shape) x0 = std::min(x0, f.x), x1 = std::max(x1, f.x), z0 = std::min(z0, f.z), z1 = std::max(z1, f.z);
            for (int v = std::max(0, (int)z0); v <= std::min((int)z1 + 1, g.h - 1); v++)
                for (int u = std::max(0, (int)x0); u <= std::min((int)x1 + 1, g.w - 1); u++)
                    if (within(shape, u, v) && (show || !marked[v * g.w + u]))
                        if (int l = g.near(v * g.w + u, y, kStep, kStep); l >= 0 && !g.levels[l].deadly) change.push_back({l, show});
        };
        for (const Outline& line : edges(true)) {
            float turn = 0;
            for (size_t i = 0, n = line.points.size(); i < n && line.closed; i++) turn += line.points[i].x * line.points[(i + 1) % n].z - line.points[(i + 1) % n].x * line.points[i].z;
            if (turn < 0 && -turn / 2 * cellArea < kBig) {
                fill(line.points, g.levels[line.items[0]].y, true);
                continue;
            }
            std::vector<int> at = simple(line.points, line.closed, 1);
            int n = (int)at.size();
            auto p = [&](int i) { return line.points[at[(i % n + n) % n]]; };
            auto far = [&](Flat a, Flat b) { return std::hypot(a.x - b.x, a.z - b.z) * g.size; };
            const float bend = 1 + .3f / g.size;
            for (int i = line.closed ? 0 : 1; i < (line.closed ? n : n - 2); i++)
                for (int m = std::min(7, n - (line.closed ? 2 : 2 + i)); m >= 1; m--) {
                    Flat a = p(i), b = p(i + m), before = p(i - 1), after = p(i + m + 1);
                    float one = far(before, a), two = far(b, after), ux = (a.x - before.x) * g.size / one, uz = (a.z - before.z) * g.size / one, vx = (after.x - b.x) * g.size / two, vz = (after.z - b.z) * g.size / two;
                    float d = ux * vz - uz * vx, in = 0, outside = 0;
                    if (one + two < 4 || far(a, b) > 2 * kBump) continue;
                    std::vector<Flat> shape;
                    for (int k = at[i]; k != at[(i + m) % n]; k = (k + 1) % (int)line.points.size()) shape.push_back(line.points[k]);
                    shape.push_back(b);
                    float y = g.levels[line.items[at[i]]].y;
                    if (d > .9f && one > 1.5f && two > 1.5f) {
                        float t = ((b.x - a.x) * vz - (b.z - a.z) * vx) / d;
                        Flat c{a.x + t * ux, a.z + t * uz};
                        float reach = std::max(far(a, c), far(b, c));
                        for (Flat f : shape) in = std::max(in, std::max(beside(before, c, f), beside(c, after, f)));
                        if (reach > kBump || in > bend || t < -1) continue;
                        shape.push_back(c);
                        fill(shape, y, true);
                    } else if (m > 1 && ux * vx + uz * vz > .9f) {
                        if (std::fabs(beside(before, after, a)) > bend || std::fabs(beside(before, after, b)) > bend) continue;
                        for (Flat f : shape) {
                            float d = -beside(before, after, f) * g.size;
                            in = std::max(in, d), outside = std::max(outside, -d);
                        }
                        if (in < kBump && outside < bend * g.size) fill(shape, y, true);
                        else if (far(a, b) < 2.5f && outside < kBump / 2 && in < bend * g.size) fill(shape, y, false);
                        else continue;
                    } else {
                        continue;
                    }
                    i += m - 1;
                    break;
                }
        }
        for (auto [l, show] : change) g.levels[l].shown = show;
    }
    patches([](int, int) { return true; });
    for (Level& v : g.levels)
        if (v.shown && !patchKept[v.patch] && patchSize[v.patch] * cellArea < 2 * kSpeck) v.shown = false;
    std::vector<float> nearest(g.levels.size(), 1e9f), off(g.levels.size(), 0);
    for (Level& v : g.levels) v.amount = v.shown ? kEdge : -kEdge;
    for (const Outline& line : edges(false)) {
        std::vector<int> at = simple(line.points, line.closed, 1.05f);
        std::vector<Flat> corners = fitted(line.points, at, line.closed);
        int n = (int)at.size(), all = (int)line.points.size();
        for (int s = 0; s < (line.closed ? n : n - 1); s++) {
            int first = at[s], last = s + 1 < n ? at[s + 1] : at[0] + all;
            Flat a = corners[s], b = corners[(s + 1) % n];
            float dx = b.x - a.x, dz = b.z - a.z, length = std::hypot(dx, dz);
            if (length < 1e-4f) continue;
            float t0 = !line.closed && s == 0 ? -1.5f : 0, t1 = !line.closed && s == n - 2 ? length + 1.5f : length;
            for (int q = first; q <= last; q++) {
                int item = line.items[q % all], ci = cellOf[item] % g.w, cj = cellOf[item] / g.w;
                for (int v = std::max(0, cj - 2); v <= std::min(g.h - 1, cj + 2); v++)
                    for (int u = std::max(0, ci - 2); u <= std::min(g.w - 1, ci + 2); u++) {
                        int l = g.near(v * g.w + u, g.levels[item].y, kStep, kStep);
                        if (l < 0) continue;
                        float t = std::clamp(((u - a.x) * dx + (v - a.z) * dz) / length, t0, t1), d = std::hypot(u - a.x - t * dx / length, v - a.z - t * dz / length), side = beside(a, b, {(float)u, (float)v});
                        if (d > nearest[l] + 1e-3f || (d > nearest[l] - 1e-3f && std::fabs(side) <= off[l])) continue;
                        nearest[l] = d, off[l] = std::fabs(side), g.levels[l].amount = std::clamp(side < 0 ? d : -d, -kEdge, kEdge);
                    }
            }
        }
    }
    // the edge of something low that is not drawn is no gap in the ground around and under it
    looked.assign(g.levels.size(), 0);
    for (size_t s = 0; s < g.levels.size(); s++) {
        const auto cut_off = [&](const Level& v) { return v.shown && v.amount < 0; };
        if (looked[s] || !cut_off(g.levels[s])) continue;
        std::vector<int> pocket{(int)s};
        looked[s] = 1;
        bool enclosed = true, deep = false, under = false;
        for (size_t q = 0; q < pocket.size(); q++) {
            deep |= g.levels[pocket[q]].amount < -1;
            for (int l = g.first[cellOf[pocket[q]]]; l < g.first[cellOf[pocket[q]] + 1]; l++) {
                const float up = g.levels[l].y - g.levels[pocket[q]].y;
                under |= !g.levels[l].shown && up > 0 && up < kStep;
            }
            for (int to : g.levels[pocket[q]].side) {
                if (to < 0 || !g.levels[to].shown) enclosed = false;
                else if (!looked[to] && cut_off(g.levels[to])) looked[to] = 1, pocket.push_back(to);
            }
        }
        if (enclosed && deep && under && pocket.size() * cellArea < kSpeck)
            for (int l : pocket) g.levels[l].amount = kEdge;
    }

    std::vector<int> sum((g.w + 1) * (g.h + 1), 0), partial = sum;
    for (int c = 0; c < count; c++) {
        int any = 0, partly = 0, at = (c / g.w + 1) * (g.w + 1) + c % g.w + 1;
        for (int l = g.first[c]; l < g.first[c + 1]; l++) any |= g.levels[l].amount > -kEdge, partly |= g.levels[l].amount < kEdge;
        sum[at] = any + sum[at - 1] + sum[at - g.w - 1] - sum[at - g.w - 2];
        partial[at] = partly + partial[at - 1] + partial[at - g.w - 1] - partial[at - g.w - 2];
    }
    auto none = [&](const std::vector<int>& sum, const Point* p) {
        auto [left, right] = std::minmax({p[0].x, p[1].x, p[2].x});
        auto [top, bottom] = std::minmax({p[0].z, p[1].z, p[2].z});
        int i0 = std::clamp(g.column(left) - 1, 0, g.w), i1 = std::clamp(g.column(right) + 2, 0, g.w);
        int j0 = std::clamp(g.line(top) - 1, 0, g.h), j1 = std::clamp(g.line(bottom) + 2, 0, g.h), row = g.w + 1;
        return sum[j1 * row + i1] - sum[j0 * row + i1] - sum[j1 * row + i0] + sum[j0 * row + i0] == 0;
    };
    float reachUp = 1, steep = 0;
    auto amount = [&](const Point& p) {
        float u = (p.x - g.x0) / g.size - .5f, v = (p.z - g.z0) / g.size - .5f, sum = 0, weight = 0;
        int i = (int)std::floor(u), j = (int)std::floor(v);
        u -= i, v -= j;
        for (int k = 0; k < 4; k++) {
            int a = i + (k & 1), b = j + (k >> 1);
            if (!g.inside(a, b)) continue;
            int l = g.near(b * g.w + a, p.y, reachUp, reachUp);
            float w = (k & 1 ? u : 1 - u) * (k >> 1 ? v : 1 - v) + 1e-4f;
            if (l >= 0 && std::fabs(g.levels[l].y - p.y) < .75f + 1.2f * g.size * std::min(steep, g.levels[l].slope)) sum += w * g.levels[l].amount, weight += w;
        }
        return weight > 0 ? sum / weight : -.5f;
    };
    auto middle = [](const Point& a, const Point& b, float t) { return Point{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t}; };
    auto part = [&](const Point* p, const float* v, AreaKind kind, uint32_t node) {
        Point shape[4];
        int n = 0;
        for (int k = 0; k < 3; k++) {
            int m = (k + 1) % 3;
            if (v[k] >= 0) shape[n++] = p[k];
            if ((v[k] >= 0) != (v[m] >= 0)) shape[n++] = middle(p[k], p[m], v[k] / (v[k] - v[m]));
        }
        for (int k = 1; k + 1 < n; k++) out.push_back({{shape[0], shape[k], shape[k + 1]}, kind, node});
    };
    auto cut = [&](auto& self, const Point* p, uint32_t node, int depth) -> void {
        if (none(sum, p)) return;
        if (none(partial, p)) {
            out.push_back({{p[0], p[1], p[2]}, Floor, node});
            return;
        }
        float longest = 0;
        int at = 0;
        for (int k = 0; k < 3; k++) {
            float side = std::hypot(p[k].x - p[(k + 1) % 3].x, p[k].z - p[(k + 1) % 3].z);
            if (side > longest) longest = side, at = k;
        }
        auto halves = [&] {
            Point a = p[at], b = p[(at + 1) % 3], c = p[(at + 2) % 3], m = middle(a, b, .5f);
            Point one[3] = {a, m, c}, two[3] = {m, b, c};
            self(self, one, node, depth + 1), self(self, two, node, depth + 1);
        };
        if (longest > 40 * g.size) {
            halves();
            return;
        }
        int n = std::max(1, (int)std::ceil(longest / g.size)), in = 0, all = 0;
        float v[3] = {amount(p[0]), amount(p[1]), amount(p[2])};
        std::vector<std::pair<Point, float>> asked;
        for (int a = 0; a <= n; a++)
            for (int b = 0; a + b <= n; b++) {
                float s = (float)a / n, t = (float)b / n, u = 1 - s - t;
                Point q{p[0].x * s + p[1].x * t + p[2].x * u, p[0].y * s + p[1].y * t + p[2].y * u, p[0].z * s + p[1].z * t + p[2].z * u};
                float value = amount(q);
                bool yes = value >= 0;
                all++, in += yes;
                if (n < 30) asked.push_back({q, value});
                else if (in && in < all) a = n, b = n;
            }
        if (!in) return;
        if (in == all) {
            out.push_back({{p[0], p[1], p[2]}, Floor, node});
            return;
        }
        int inside = (v[0] >= 0) + (v[1] >= 0) + (v[2] >= 0);
        if (n < 30 && inside % 3) {
            Point ends[2];
            int e = 0;
            for (int k = 0; k < 3; k++) {
                int m = (k + 1) % 3;
                if ((v[k] >= 0) == (v[m] >= 0)) continue;
                float a = 0, b = 1;
                for (int r = 0; r < 9; r++) (amount(middle(p[k], p[m], (a + b) / 2)) >= 0) == (v[k] >= 0) ? a = (a + b) / 2 : b = (a + b) / 2;
                ends[e++] = middle(p[k], p[m], (a + b) / 2);
            }
            float dx = ends[1].x - ends[0].x, dz = ends[1].z - ends[0].z, length = std::max(1e-6f, std::hypot(dx, dz));
            float d[3];
            for (int k = 0; k < 3; k++) d[k] = ((p[k].x - ends[0].x) * dz - (p[k].z - ends[0].z) * dx) / length;
            float way = 0;
            for (int k = 0; k < 3; k++) way += v[k] >= 0 ? d[k] : -d[k];
            bool fits = true;
            for (int k = 0; k < 3; k++) fits = fits && ((way < 0 ? -d[k] : d[k]) >= 0) == (v[k] >= 0);
            for (auto& [q, value] : asked) {
                float side = ((q.x - ends[0].x) * dz - (q.z - ends[0].z) * dx) / length * (way < 0 ? -1 : 1);
                if ((side >= 0) != (value >= 0) && std::max(std::fabs(side) / g.size, std::fabs(value)) > .35f) fits = false;
            }
            if (fits) {
                for (int k = 0; k < 3; k++) d[k] = way < 0 ? -d[k] : d[k];
                part(p, d, Floor, node);
                return;
            }
        }
        if (longest < 1.5f * g.size || depth > 18) {
            part(p, v, Floor, node);
            return;
        }
        halves();
    };
    for (const Face& f : mesh.faces)
        if (f.normal.y > kFloor && kept[f.node].floor && kept[f.node].seen) {
            bool finite = true;
            for (const Point& p : f.p) finite = finite && std::fabs(p.x) < 1e4f && std::fabs(p.y) < 1e4f && std::fabs(p.z) < 1e4f;
            if (!finite) continue;
            steep = std::sqrt(std::max(0.f, 1 - f.normal.y * f.normal.y)) / f.normal.y, reachUp = .75f + 1.2f * g.size * steep;
            cut(cut, f.p, f.node, 0);
        }

    auto lay = [&](const std::vector<float>& field, AreaKind kind, auto height, uint32_t node) {
        for (int j = 0; j + 1 < g.h; j++)
            for (int i = 0; i + 1 < g.w; i++) {
                int c = j * g.w + i;
                float v[4] = {field[c], field[c + 1], field[c + g.w + 1], field[c + g.w]};
                int in = (v[0] >= 0) + (v[1] >= 0) + (v[2] >= 0) + (v[3] >= 0);
                if (!in) continue;
                float level = height(v[0] >= 0 ? c : v[1] >= 0 ? c + 1 : v[2] >= 0 ? c + g.w + 1 : c + g.w);
                int e = i;
                if (in == 4)
                    while (e + 2 < g.w && field[j * g.w + e + 2] >= 0 && field[(j + 1) * g.w + e + 2] >= 0 && std::fabs(height(j * g.w + e + 2) - level) < .3f) e++;
                Point p[4] = {{g.x(i), level, g.z(j)}, {g.x(e + 1), level, g.z(j)}, {g.x(e + 1), level, g.z(j + 1)}, {g.x(i), level, g.z(j + 1)}};
                Point one[3] = {p[0], p[1], p[2]}, two[3] = {p[0], p[2], p[3]};
                float a[3] = {v[0], v[1], v[2]}, b[3] = {v[0], v[2], v[3]};
                if (in == 4) a[0] = a[1] = a[2] = b[0] = b[1] = b[2] = 1;
                part(one, a, kind, node), part(two, b, kind, node);
                i = e;
            }
    };
    auto dry = std::find_if(out.begin(), out.end(), [&](const Area& a) { return !wet(mesh.nodes[a.node]); });
    uint32_t ground = dry != out.end() ? dry->node : out.empty() ? 0 : out[0].node;
    std::vector<float> field(count);
    for (int c = 0; c < count; c++) field[c] = patchOf[c] == 1 || patchOf[c] == 2 || veil[c] ? .6f : -.4f;
    for (int c = 0; c < count; c++)
        for (int k = 0; k < 9 && veil[c]; k++)
            if (int n = c + (k / 3 - 1) * g.w + k % 3 - 1; n >= 0 && n < count && std::fabs(floorAt[n] - floorAt[c]) < .3f) field[n] = .6f;
    lay(field, Floor, [&](int c) { return floorAt[c]; }, ground);
    std::vector<uint8_t> mine(count, 0);
    for (const Thing& t : blocks) {
        if (t.cells.empty()) continue;
        std::vector<std::vector<Flat>> shapes = solids(mesh, kept, g, t.cells, mine, t.level, t.wall);
        for (const std::vector<Flat>& shape : shapes)
            for (const auto& [a, b, c] : ears(shape)) {
                auto at = [&](Flat f) { return Point{f.x, t.level + kHead, f.z}; };
                out.push_back({{at(a), at(b), at(c)}, Obstacle, ground});
            }
    }
    std::vector<uint8_t> shown(count, 0);
    for (size_t l = 0; l < g.levels.size(); l++) shown[cellOf[l]] |= g.levels[l].amount > 0;
    std::fill(done.begin(), done.end(), 0);
    for (const Point& p : marks) {
        int i = g.column(p.x), j = g.line(p.z), s = j * g.w + i;
        if (!g.inside(i, j) || shown[s] || patchOf[s] || done[s] || g.first[s] == g.first[s + 1] || g.levels[g.first[s]].y > p.y - 2 * kJump || g.levels[g.first[s]].deadly) continue;
        bool closed = true;
        float rim = 1e9f;
        flood(s, [&](int n) { return !shown[n] && !patchOf[n]; }, [&](int n) {
            if (n < 0) closed = false;
            else rim = std::min(rim, floorAt[n]);
        });
        if (!closed || group.size() * cellArea < kBig) continue;
        std::fill(field.begin(), field.end(), -.5f);
        for (int c : group)
            for (int k = 0; k < 9; k++) field[c + (k / 3 - 1) * g.w + k % 3 - 1] = .5f;
        lay(field, Drop, [&](int) { return rim - kDeep; }, ground);
    }
    return true;
}
}

std::vector<Area> walkable(const Mesh& mesh, const std::vector<Point>& marks) {
    std::vector<Area> out;
    std::vector<Kept> kept;
    for (const Node& n : mesh.nodes) kept.push_back(use(n));
    Frame whole{{1e9f, 0, 1e9f}, {-1e9f, 0, -1e9f}}, box = whole;
    auto grow = [](Frame& f, const Point& p, float by) { f.lo = {std::min(f.lo.x, p.x - by), 0, std::min(f.lo.z, p.z - by)}, f.hi = {std::max(f.hi.x, p.x + by), 0, std::max(f.hi.z, p.z + by)}; };
    for (const Face& f : mesh.faces)
        if (kept[f.node].floor && f.normal.y > kFloor)
            for (const Point& p : f.p)
                if (std::fabs(p.x) <= 1e4f && std::fabs(p.z) <= 1e4f) grow(whole, p, 0);
    if (whole.lo.x > whole.hi.x) return out;
    for (const Point& p : marks)
        if (std::fabs(p.x) < 1e4f && std::fabs(p.z) < 1e4f) grow(box, p, kMargin);
    if (box.lo.x > box.hi.x) box = whole;
    box.lo = {std::max(box.lo.x, whole.lo.x), 0, std::max(box.lo.z, whole.lo.z)}, box.hi = {std::min(box.hi.x, whole.hi.x), 0, std::min(box.hi.z, whole.hi.z)};
    if (box.lo.x >= box.hi.x || box.lo.z >= box.hi.z) box = whole;
    for (int round = 0; !walk(mesh, kept, marks, whole, box, round == 3, out); round++) {}
    return out;
}
}
