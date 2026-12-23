#include "level_plan.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace ui::level_plan {
namespace {

using level_map::AreaKind;

constexpr float kReach = 6, kNarrow = 17, kBand = 110, kNearest = 3, kLargestScale = 14.3f, kScrolls = 1.6f, kFlat = .05f, kSteep = 3, kSoft = 3, kInAir = 12;
constexpr int kSlots = 10, kLargest = 4096, kPixels = 3000000, kSmallSteps = 5;
constexpr float kPi = 3.14159265f;
constexpr Tones kAreas[] = {{0xCE5C60, 0xFACEC8, 0x8C282E}, {0x4A7AD6, 0xBED4FA, 0x1E3C8C}, {0xE2823E, 0xFCD6B0, 0x964614},
                            {0xCEAC42, 0xFAECAA, 0x826414}, {0x68A448, 0xCEF0B4, 0x32641E}, {0x8E70D4, 0xDED0FA, 0x503296}};

bool liquid(AreaKind k) {
    return k == level_map::Water || k == level_map::Lava || k == level_map::Poison || k == level_map::Spikes || k == level_map::Drop || k == level_map::DeepSand;
}
bool ground(AreaKind k) { return k != level_map::Obstacle && !liquid(k); }
float top_of(const float* f) { return std::max({f[1], f[4], f[7]}); }
double area_of(const float* f) { return std::fabs((f[3] - f[0]) * (f[8] - f[2]) - (f[5] - f[2]) * (f[6] - f[0])); }

float slope_of(const float* f) {
    const float ux = f[3] - f[0], uy = f[4] - f[1], uz = f[5] - f[2], vx = f[6] - f[0], vy = f[7] - f[1], vz = f[8] - f[2];
    const float up = std::fabs(uz * vx - ux * vz);
    return up == 0 ? kMost : std::hypot(uy * vz - uz * vy, ux * vy - uy * vx) / up;
}

struct Extent {
    float left = kMost, top = kMost, right = kLeast, bottom = kLeast;
    void reach(float x, float z, float more) {
        left = std::min(left, x - more);
        top = std::min(top, z - more);
        right = std::max(right, x + more);
        bottom = std::max(bottom, z + more);
    }
};

uint32_t tone(AreaKind kind, uint32_t floor, const Tones& tones, AreaKind usual) {
    switch (kind) {
    case level_map::Path: return mix(floor, mix(tones[1], 0xFFFAEB, .6f), usual == level_map::Floor ? .36f : .5f);
    case level_map::Water: return 0x7CC4E4;
    case level_map::Lava: return 0xF07020;
    case level_map::Poison: return 0xA848A0;
    case level_map::Spikes: return 0x8C857C;
    case level_map::DeepSand: return 0xB98A56;
    case level_map::Drop: return mix(mix(tones[0], tones[2], .5f), kPaper, .68f);
    case level_map::Grass: return mix(floor, tones[2], usual == level_map::Path ? .2f : .1f);
    case level_map::Stairs: return mix(floor, 0xFFFFFF, .3f);
    case level_map::Bridge: return mix(floor, 0xD8AE78, .7f);
    default: return floor;
    }
}

std::vector<float> heights(const Room& r, float lo, float high, int steps) {
    std::vector<double> size((size_t)steps * kSlots);
    std::vector<float> from(steps);
    const int slots = (int)size.size();
    for (size_t i = 0; i < r.kinds.size(); i++)
        if (ground(r.kinds[i])) size[std::clamp((int)((top_of(&r.floor[9 * i]) - lo) / high * slots), 0, slots - 1)] += area_of(&r.floor[9 * i]);
    from[0] = kLeast;
    for (int s = 1; s < steps; s++) {
        int best = s * kSlots;
        for (int d = 1; d <= kSlots / 2 - 1; d++) {
            if (size[s * kSlots - d] < size[best]) best = s * kSlots - d;
            if (size[s * kSlots + d] < size[best]) best = s * kSlots + d;
        }
        const float at = lo + high * (best + .5f) / slots, cut = std::floor(2 * at - .84f + .5f) / 2 + .42f;
        double between = 0;
        for (size_t i = 0; i < r.kinds.size(); i++) {
            const float* f = &r.floor[9 * i];
            if (ground(r.kinds[i]) && slope_of(f) < kFlat && top_of(f) >= std::min(at, cut) && top_of(f) < std::max(at, cut)) between += area_of(f);
        }
        from[s] = between < 2 ? cut : at;
    }
    return from;
}

class Drawing {
public:
    Drawing(Raster& to, const Room& room, const Plan& plan, const Tones& tones, int steps, float unit, AreaKind usual)
        : to_(to), room_(room), plan_(plan), tones_(tones), steps_(steps), unit_(unit), usual_(usual) {}

    void floor(const std::vector<uint8_t>* fate, uint32_t which);
    void add(Shape& shape, size_t face, float scale = 1) const {
        const float* f = &room_.floor[9 * face];
        Hull h;
        for (int k = 0; k < 3; k++) h.x[k] = plan_.px(f[3 * k]) * scale, h.y[k] = plan_.py(f[3 * k + 2]) * scale;
        shape.push_back(h);
    }

private:
    void fill(const Shape& shape, uint32_t colour, float edge, bool raised = false, float down = 0) {
        const Mask m = to_.mask(shape, edge / 2, down);
        if (raised) to_.shadow(m, 2, 4, 4, 0x80281408);
        to_.fill(m, pale_ ? mix(colour, kPaper, 160 / 255.0f) : colour);
    }
    AreaKind kind(size_t face) const { return room_.kinds[face] == usual_ ? level_map::Floor : room_.kinds[face]; }
    static bool calm(AreaKind k, bool crisp) { return (k == level_map::Floor && !crisp) || k == level_map::Path || k == level_map::Grass; }
    void layers(int step, bool under, uint32_t floor, float soft);
    ImagePtr smooth(int step, uint32_t floor, float soft, bool crisp) const;
    Shape slopes(float gap) const;

    Raster& to_;
    const Room& room_;
    const Plan& plan_;
    const Tones& tones_;
    const int steps_;
    const float unit_;
    const AreaKind usual_;
    bool pale_ = false;
    std::vector<int> step_;
};

void Drawing::layers(int s, bool under, uint32_t floor, float soft) {
    bool toned = false;
    double detail = 0;
    for (size_t i = 0; i < step_.size() && soft > 0; i++) {
        if (step_[i] != s) continue;
        const AreaKind k = room_.kinds[i];
        toned |= k != usual_ && (k == level_map::Path || k == level_map::Grass);
        if (k == level_map::Path) detail += area_of(&room_.floor[9 * i]);
        if (k == level_map::Floor) detail -= area_of(&room_.floor[9 * i]);
    }
    const bool crisp = usual_ == level_map::Floor && detail > 0;
    const ImagePtr even = toned ? smooth(s, floor, soft, crisp) : nullptr;
    Shape run, quiet;
    int last = -1;
    for (size_t i = 0; i <= step_.size(); i++) {
        if (i < step_.size() && (step_[i] != s || room_.kinds[i] == level_map::Obstacle || (under ? !liquid(room_.kinds[i]) : room_.kinds[i] == level_map::Drop))) continue;
        const int k = i == step_.size() ? -1 : kind(i);
        if (k != last && !run.empty()) {
            fill(run, tone((AreaKind)last, floor, tones_, usual_), quiet.empty() ? 1 : 0);
            if (!quiet.empty() && !(k >= 0 && calm((AreaKind)k, crisp))) {
                to_.clip(to_.mask(quiet));
                to_.image(*even, 0, 0, even->w * soft, even->h * soft);
                to_.unclip();
                quiet.clear();
            }
            run.clear();
        }
        last = k;
        if (k < 0) break;
        add(run, i);
        if (even && calm((AreaKind)k, crisp)) add(quiet, i);
    }
}

ImagePtr Drawing::smooth(int s, uint32_t floor, float soft, bool crisp) const {
    const int w = (int)(to_.w() / soft) + 1, h = (int)(to_.h() / soft) + 1;
    Raster small(w, h);
    Shape run;
    int last = -1;
    for (size_t i = 0; i <= step_.size(); i++) {
        const int k = i == step_.size() ? -1 : kind(i);
        if (k >= 0 && (step_[i] != s || !calm((AreaKind)k, crisp))) continue;
        if (k != last && !run.empty()) {
            const uint32_t colour = tone((AreaKind)last, floor, tones_, usual_);
            small.fill(small.mask(run, .5f / soft), pale_ ? mix(colour, kPaper, 160 / 255.0f) : colour);
            run.clear();
        }
        last = k;
        if (k < 0) break;
        add(run, i, 1 / soft);
    }
    Raster out = small;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < w * h; i++) {
            int n = 0, sum[3] = {};
            for (int y = std::max(0, i / w - 1); y <= std::min(h - 1, i / w + 1); y++)
                for (int x = std::max(0, i % w - 1); x <= std::min(w - 1, i % w + 1); x++) {
                    const uint8_t* p = small.at(x, y);
                    if (p[3] < 128) continue;
                    n++;
                    for (int c = 0; c < 3; c++) sum[c] += std::min(255, p[c] * 255 / p[3]);
                }
            uint8_t* o = out.at(i % w, i / w);
            for (int c = 0; c < 3; c++) o[c] = (uint8_t)(n ? sum[c] / n : 0);
            o[3] = n ? 255 : 0;
        }
        std::swap(small, out);
    }
    return small.take();
}

Shape Drawing::slopes(float gap) const {
    Shape out;
    for (size_t i = 0; i < step_.size(); i++) {
        const float* f = &room_.floor[9 * i];
        const float slope = step_[i] >= 0 && room_.kinds[i] == level_map::Stairs ? slope_of(f) : 0;
        if (slope < kFlat || slope > kSteep) continue;
        const float rise = std::pow(2.0f, std::floor(2 * std::log2(gap / plan_.scale * slope) + .5f) / 2);
        const float low = std::min({f[1], f[4], f[7]}), high = top_of(f);
        for (int n = (int)std::ceil(low / rise); n * rise < high; n++) {
            float x[2], z[2];
            int ends = 0;
            for (int k = 0; k < 9 && ends < 2; k += 3) {
                const float *a = f + k, *b = f + (k + 3) % 9, y = n * rise;
                if ((a[1] < y) == (b[1] < y)) continue;
                const float t = (y - a[1]) / (b[1] - a[1]);
                x[ends] = plan_.px(lerp(a[0], b[0], t));
                z[ends++] = plan_.py(lerp(a[2], b[2], t));
            }
            if (ends == 2) out.push_back({{x[0], x[1], x[1]}, {z[0], z[1], z[1]}});
        }
    }
    return out;
}

void Drawing::floor(const std::vector<uint8_t>* fate, uint32_t which) {
    pale_ = which == 1u << Storeys::Other;
    const bool plain = fate && std::popcount(which) == 1, whole = steps_ == kSteps;
    std::vector<Shape> grounds(steps_), blocks(steps_), bridges(steps_), stairs(steps_), ramps(steps_);
    std::vector<std::map<int, Shape>> treads(steps_);
    const size_t n = room_.kinds.size();
    float lo = kMost, hi = kLeast;
    for (size_t i = 0; i < n; i++) {
        if (!ground(room_.kinds[i])) continue;
        lo = std::min(lo, top_of(&room_.floor[9 * i]));
        hi = std::max(hi, top_of(&room_.floor[9 * i]));
    }
    const std::vector<float> from = heights(room_, lo, std::max(3.0f, hi - lo), steps_);
    step_.assign(n, -1);
    for (size_t i = 0; i < n; i++) {
        if (fate && !(which >> (*fate)[i] & 1)) continue;
        const float* f = &room_.floor[9 * i];
        int s = steps_ - 1;
        while (s > 0 && top_of(f) < from[s]) s--;
        step_[i] = s;
        const AreaKind k = room_.kinds[i];
        if (k == level_map::Obstacle) add(blocks[s], i);
        if (!ground(k)) continue;
        add(grounds[s], i);
        if (k == level_map::Bridge) add(bridges[s], i);
        if (k != level_map::Stairs) {
            for (int up = s; slope_of(f) >= kFlat && up < std::min(steps_, s + 2); up++) add(ramps[up], i);
            continue;
        }
        add(stairs[s], i);
        if (whole && slope_of(f) < kFlat) add(treads[s][(int)std::lround(top_of(f) * 10)], i);
    }
    const Shape lines = whole ? slopes(8 * unit_) : Shape{};
    const uint32_t block = mix(tones_[2], kPaper, .3f), side = mix(tones_[2], 0, .35f), rim = mix(block, kPaper, .55f);
    for (int s = 0; s < steps_; s++) {
        const uint32_t floor = mix(tones_[0], tones_[1], s / (float)(steps_ - 1)), edge = mix(floor, tones_[2], .55f);
        layers(s, true, floor, 0);
        if (!grounds[s].empty()) {
            if (!ramps[s].empty()) to_.clip(to_.mask(ramps[s]), true);
            fill(grounds[s], tones_[2], 3, !plain);
            if (!ramps[s].empty()) to_.unclip();
            fill(grounds[s], floor, 1);
            to_.clip(to_.mask(grounds[s]));
            if (!bridges[s].empty()) fill(bridges[s], tones_[2], 3);
            layers(s, false, floor, whole ? kSoft * unit_ : 0);
            to_.unclip();
        }
        if (!stairs[s].empty() && whole) {
            for (const auto& [height, tread] : treads[s]) {
                fill(tread, edge, 3 * unit_);
                fill(tread, tone(level_map::Stairs, floor, tones_, usual_), 1);
            }
            to_.clip(to_.mask(stairs[s]));
            if (!lines.empty()) fill(lines, edge, 1.6f * unit_);
            to_.unclip();
        }
        if (blocks[s].empty()) continue;
        fill(blocks[s], side, 3, !plain && whole);
        if (whole)
            for (float down = 6 * unit_; down > 0; down--) fill(blocks[s], side, 3, false, down);
        fill(blocks[s], whole ? rim : block, 1);
        if (!whole) continue;
        to_.clip(to_.mask(blocks[s]));
        fill(blocks[s], block, 1, false, 2.5f * unit_);
        to_.unclip();
    }
}

Plan plan_of(const Room& r, Rect e, const Tones& tones, float w, float h, float pad, float top, float least, float most, int steps, float unit, AreaKind usual,
             const Storeys* storeys, int storey) {
    Plan p;
    p.of = &r;
    const float dx = std::max(1.0f, e.w), dz = std::max(1.0f, e.h);
    const float fit = std::min({(w - 2 * pad) / dx, (h - pad - top) / dz, most});
    const float limit = std::min({(kLargest - 2 * pad) / dx, (kLargest - pad - top) / dz, std::sqrt(kPixels / dx / dz)});
    if (least > 0 && std::min(dx, dz) < kNarrow) least = std::max(least, std::min(most, kBand * unit / std::min(dx, dz)));
    p.scale = least > fit * kScrolls ? std::max(fit, std::min(least, limit)) : fit;
    const float bw = std::max(w, dx * p.scale + 2 * pad), bh = std::max(h, dz * p.scale + pad + top);
    p.x = e.x - (bw / p.scale - dx) / 2;
    p.z = e.y - (top + (bh - pad - top - dz * p.scale) / 2) / p.scale;
    p.storey = storey;
    Raster to((int)bw, (int)bh);
    Drawing d(to, r, p, tones, steps, unit, usual);
    if (!storeys || storey == (int)storeys->cuts().size()) {
        d.floor(nullptr, 0);
        p.image = to.take();
        return p;
    }
    p.fate = storeys->fate(storey);
    d.floor(&p.fate, 1u << Storeys::Other);
    d.floor(&p.fate, 1u << Storeys::Own | 1u << Storeys::High | 1u << Storeys::Over);
    Shape over, below;
    for (size_t i = 0; i < p.fate.size(); i++) {
        if (p.fate[i] == Storeys::Over) d.add(over, i);
        if (p.fate[i] == Storeys::Own && ground(r.kinds[i])) d.add(below, i);
    }
    if (!over.empty()) {
        const Mask lower = to.mask(below);
        to.clip(to.mask(over));
        to.clip(lower);
        d.floor(&p.fate, 1u << Storeys::Own);
        to.fill(lower, kPaper, 0x40 / 255.0f);
        to.unclip();
        to.unclip();
    }
    p.image = to.take();
    return p;
}

uint8_t alpha(const Image& i, int x, int y) { return i.pixels[((size_t)y * i.w + x) * 4 + 3]; }

using Point = std::array<float, 2>;

Point end_of(const Image* b, Point from, Point to, float unit) {
    const float far = std::max(1.0f, std::hypot(to[0] - from[0], to[1] - from[1])), dx = (to[0] - from[0]) / far, dy = (to[1] - from[1]) / far;
    float last = 18 * unit;
    if (b) {
        last = -1;
        for (int t = 0; t < far; t++) {
            const int x = (int)(b->w / 2.0f + dx * t), y = (int)(b->h / 2.0f + dy * t);
            if (x < 0 || y < 0 || x >= b->w || y >= b->h) break;
            if (alpha(*b, x, y) > 128) last = (float)t;
        }
        if (last < 0) {
            float best = kMost;
            Point at{};
            for (int y = 0; y < b->h; y++)
                for (int x = 0; x < b->w; x++) {
                    const float d = std::hypot(x - b->w / 2.0f, y - b->h / 2.0f);
                    if (alpha(*b, x, y) <= 128 || d >= best) continue;
                    best = d;
                    at = {(float)x, (float)y};
                }
            return {from[0] + at[0] - b->w / 2.0f, from[1] + at[1] - b->h / 2.0f};
        }
    }
    last = std::min(far / 2, last + 7 * unit);
    return {from[0] + dx * last, from[1] + dy * last};
}

void dot(Raster& to, float x, float y, float radius, uint32_t colour) {
    to.fill(to.mask({{{x, x, x}, {y, y, y}}}, radius), colour);
}

void beyond(Plan& p, Raster& to, const Image& b, bool seen, const Image& from, Point middle, float u) {
    const Rect s = solid(b, 128);
    const float k = seen ? 1 : 40 * u / b.h, wide = s.w * k, high = s.h * k;
    float best = kMost, start_x = 0, start_y = 0, at_x = 0, at_y = 0, way_x = 0, way_y = 0;
    for (int turn = 0; turn < 16; turn++) {
        const float dx = std::cos(turn * kPi / 8), dy = std::sin(turn * kPi / 8);
        const Point edge = end_of(&from, middle, {middle[0] + 1000 * dx, middle[1] + 1000 * dy}, u);
        const float away = 30 * u + std::min(wide / 2 / std::max(.01f, std::fabs(dx)), high / 2 / std::max(.01f, std::fabs(dy)));
        const float mx = edge[0] + dx * away, my = edge[1] + dy * away;
        float cost = 0;
        for (float j = my - high / 2 - 8 * u; j <= my + high / 2 + 8 * u; j += 4 * u)
            for (float i = mx - wide / 2 - 8 * u; i <= mx + wide / 2 + 8 * u; i += 4 * u) {
                if (i < 0 || j < 0 || i >= to.w() || j >= to.h()) cost += 5;
                else if (to.at((int)i, (int)j)[3] > 0) cost++;
                for (const auto& [room, o] : p.corners)
                    if (std::min(std::hypot(i - o[0], j - o[1]), std::hypot(i - o[2], j - o[3])) < 14 * u) cost++;
            }
        if (cost >= best) continue;
        best = cost;
        start_x = edge[0], start_y = edge[1], at_x = mx, at_y = my, way_x = dx, way_y = dy;
    }
    for (int i = 0; i < 3; i++) dot(to, start_x + way_x * i * 10 * u, start_y + way_y * i * 10 * u, 2.6f * u, kPath);
    to.image(b, at_x - wide / 2 - s.x * k, at_y - high / 2 - s.y * k, b.w * k, b.h * k);
    if (seen) p.beyond = {{at_x + wide / 2, at_y - high / 2}};
}

}  // namespace

const Tones& area_tones(int area) { return kAreas[area]; }

uint32_t mix(uint32_t a, uint32_t b, float t) {
    uint32_t out = 0;
    for (int k = 0; k < 24; k += 8) out |= (uint32_t)std::lround(lerp((float)(a >> k & 255), (float)(b >> k & 255), t)) << k;
    return out;
}

std::string State::text(size_t at, size_t room) const { return {(const char*)raw_ + at, strnlen((const char*)raw_ + at, room)}; }

uint32_t State::number(size_t at) const { return (uint32_t)raw_[at] << 24 | raw_[at + 1] << 16 | raw_[at + 2] << 8 | raw_[at + 3]; }

float State::real(size_t at) const {
    const uint32_t v = number(at);
    float f;
    memcpy(&f, &v, 4);
    return f;
}

bool State::flag(int n) const {
    if (n < 0) return false;
    const int bit = n < 20000 ? n : n < 40000 ? n - 20000 + 8 * 0xA18 : n - 40000 + 8 * 0xBBC;
    return bit < 8 * (int)level::kFlagBytes && (number(level::kFlagsAt + 4 * (bit >> 5)) >> (bit & 31) & 1);
}

int State::value(int n) const {
    if (n == level_map::kVersion) {
        const std::string m = map();
        return m.ends_with("_A_PM") ? 3 : m.ends_with("_PM") ? 2 : m.ends_with("_A") ? 1 : 0;
    }
    if (n >= level_map::kRescue) {
        const int i = n - level_map::kRescue;
        return (int)(number(level::kScoresAt + 792 + 16 * (i / 64) + 4 * (i % 64 / 16)) >> 2 * (i % 16) & 3);
    }
    if (n >= level_map::kScore) {
        const int i = n - level_map::kScore, scores = (int)level::kScoreBytes;
        return i < scores ? raw_[level::kScoresAt + i] : i < scores + (int)level::kFlagBytes ? raw_[level::kFlagsAt + i - scores] : -1;
    }
    return flag(n) ? 1 : 0;
}

bool State::holds(const level_map::When& when) const {
    return std::any_of(when.begin(), when.end(), [&](const auto& all) {
        return std::all_of(all.begin(), all.end(), [&](const level_map::Rule& r) {
            const int v = value(r.what);
            return v >= r.least && v <= r.most;
        });
    });
}

int Room::ground(const State& now) const {
    int n = 0, all = 0;
    while (n < (int)map->changes.size() && !now.holds(map->changes[n])) n++;
    for (size_t i = 0; i < map->solids.size(); i++)
        if (now.holds(map->solids[i].when)) all |= 1 << i;
    return n + ((int)map->changes.size() + 1) * all;
}

void Room::stand(int which) {
    standing = which;
    const int count = (int)map->changes.size() + 1, n = which % count;
    const level_map::Ground& g = n + 1 == count ? *map : map->changed[n];
    std::copy_n(g.lo, 3, lo);
    std::copy_n(g.hi, 3, hi);
    floor = g.floor;
    kinds = g.kinds;
    kinds.resize(floor.size() / 9);
    for (size_t i = 0; i < map->solids.size(); i++) {
        if (!(which / count >> i & 1)) continue;
        floor.insert(floor.end(), map->solids[i].floor.begin(), map->solids[i].floor.end());
        kinds.resize(floor.size() / 9, level_map::Obstacle);
    }
}

bool Room::known() const {
    int off = 0, all = 0;
    for (const level_map::Mark& m : map->marks) {
        if (m.at[1] <= kNowhere || m.kind >= level_map::Save) continue;
        all++;
        if (!near(m.at[0], m.at[2])) off++;
    }
    return !floor.empty() && 2 * off <= all;
}

bool Room::near(float x, float z) const {
    for (size_t i = 0; i < floor.size(); i += 9) {
        float side = 0, edge = kMost;
        bool in = true;
        for (int k = 0; k < 3; k++) {
            const float *a = &floor[i + 3 * k], *b = &floor[i + 3 * ((k + 1) % 3)];
            const float ex = b[0] - a[0], ez = b[2] - a[2], px = x - a[0], pz = z - a[2], turn = ex * pz - ez * px;
            if (k == 0) side = turn;
            in &= turn * side >= 0;
            const float t = std::clamp((px * ex + pz * ez) / std::max(1e-6f, ex * ex + ez * ez), 0.0f, 1.0f);
            edge = std::min(edge, (px - t * ex) * (px - t * ex) + (pz - t * ez) * (pz - t * ez));
        }
        if (in || edge < kReach * kReach) return true;
    }
    return false;
}

Storeys::Storeys(const Room& r) : kinds_(r.kinds) {
    constexpr float kObstacleUp = 3.4f;
    const std::vector<float>& f = r.floor;
    base_.resize(kinds_.size());
    Extent e;
    for (size_t i = 0; i < base_.size(); i++) {
        base_[i] = std::min({f[9 * i + 1], f[9 * i + 4], f[9 * i + 7]}) - (kinds_[i] == level_map::Obstacle ? kObstacleUp : 0);
        for (int k = 0; k < 9 && !liquid(kinds_[i]); k += 3) e.reach(f[9 * i + k], f[9 * i + k + 2], 0);
    }
    x0_ = e.left;
    z0_ = e.top;
    w_ = e.left > e.right ? 0 : (int)(e.right - e.left) + 1;
    d_ = e.left > e.right ? 0 : (int)(e.bottom - e.top) + 1;
    first_.assign((size_t)w_ * d_ + 1, 0);
    struct Hit {
        int cell, face;
        float y;
    };
    std::vector<Hit> hits;
    for (size_t i = 0; i < base_.size(); i++) {
        if (liquid(kinds_[i])) continue;
        const float* t = &f[9 * i];
        const float ax = t[0] - x0_, az = t[2] - z0_, bx = t[3] - x0_, bz = t[5] - z0_, cx = t[6] - x0_, cz = t[8] - z0_;
        const float all = (bx - ax) * (cz - az) - (bz - az) * (cx - ax);
        const int left = (int)std::min({ax, bx, cx}), right = (int)std::max({ax, bx, cx}), up = (int)std::min({az, bz, cz}), down = (int)std::max({az, bz, cz});
        const size_t before = hits.size();
        for (int j = up; j <= down && all != 0; j++)
            for (int k = left; k <= right; k++) {
                const float px = k + .5f - ax, pz = j + .5f - az, v = (px * (cz - az) - pz * (cx - ax)) / all, s = ((bx - ax) * pz - (bz - az) * px) / all;
                if (v < 0 || s < 0 || v + s > 1) continue;
                hits.push_back({j * w_ + k, (int)i, t[1] + v * (t[4] - t[1]) + s * (t[7] - t[1]) - (kinds_[i] == level_map::Obstacle ? kObstacleUp : 0)});
            }
        if (hits.size() == before) hits.push_back({(int)((az + bz + cz) / 3) * w_ + (int)((ax + bx + cx) / 3), (int)i, base_[i]});
    }
    std::stable_sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.cell != b.cell ? a.cell < b.cell : a.y < b.y; });
    for (const Hit& h : hits) {
        first_[h.cell + 1]++;
        face_.push_back(h.face);
        high_.push_back(h.y);
    }
    for (int c = 0; c < w_ * d_; c++) first_[c + 1] += first_[c];
    for (int c = 0; c < w_ * d_; c++) floors_ += next(c, first_[c]) < first_[c + 1];
    divide();
}

int Storeys::next(int c, int e) const {
    while (e < first_[c + 1] && !ground(kinds_[face_[e]])) e++;
    return e;
}

void Storeys::top(double (&size)[level_map::DeepSand + 1]) const {
    for (int c = 0; c < w_ * d_; c++) {
        int best = -1;
        for (int e = next(c, first_[c]); e < first_[c + 1]; e = next(c, e + 1))
            if (best < 0 || high_[e] > high_[best] + .3f || face_[e] > face_[best]) best = e;
        if (best >= 0) size[kinds_[face_[best]]]++;
    }
}

constexpr float kGap = 6, kClear = 1.5f, kFine = .5f;

void Storeys::divide() {
    constexpr int kFewest = 25;
    constexpr size_t kMany = 6;
    if (high_.empty()) return;
    const auto [low, high] = std::minmax_element(high_.begin(), high_.end());
    const float lo = *low, hi = *high;
    const int bins = (int)((hi - lo) / kFine) + 2;
    std::vector<float> level(bins);
    for (const float y : high_)
        for (int b = std::max(0, (int)((y - lo - kSlack) / kFine)); b <= std::min((float)(bins - 1), (y - lo + kSlack) / kFine); b++) level[b] += .25f;
    while (cuts_.size() < kMany) {
        std::vector<int> over(bins + 1);
        for (int c = 0; c < w_ * d_; c++) {
            int e = next(c, first_[c]);
            for (int o; (o = next(c, std::min(e + 1, first_[c + 1]))) < first_[c + 1]; e = o) {
                if (high_[o] - high_[e] <= kGap) continue;
                if (std::any_of(cuts_.begin(), cuts_.end(), [&](float y) { return y > high_[e] && y < high_[o]; })) continue;
                over[(int)std::ceil((high_[e] + kClear - lo) / kFine)]++;
                over[(int)((high_[o] - kClear - lo) / kFine) + 1]--;
            }
        }
        int from = -1, to = -1;
        float best = kLeast;
        for (int b = 0, now = 0; b < bins; b++) {
            now += over[b];
            const float worth = now - level[b];
            if (now < kFewest || worth < best) continue;
            if (worth > best) from = b;
            else if (to != b - 1) continue;
            best = worth;
            to = b;
        }
        if (from < 0) return;
        cuts_.push_back(lo + (from + to) / 2.0f * kFine);
        std::sort(cuts_.begin(), cuts_.end());
    }
}

int Storeys::under(float x, float y, float z) const {
    const int cx = (int)std::floor(x - x0_), cz = (int)std::floor(z - z0_);
    for (int far = 0; far < 3; far++) {
        int best = -1;
        for (int j = std::max(0, cz - far); j <= std::min(d_ - 1, cz + far); j++)
            for (int k = std::max(0, cx - far); k <= std::min(w_ - 1, cx + far); k++) {
                if (std::max(std::abs(j - cz), std::abs(k - cx)) != far) continue;
                const int c = j * w_ + k;
                for (int e = next(c, first_[c]); e < first_[c + 1] && high_[e] <= y + kClear; e = next(c, e + 1))
                    if (best < 0 || high_[e] > high_[best]) best = e;
            }
        if (best >= 0) return best;
    }
    return -1;
}

int Storeys::storey(float x, float y, float z, int was, float slack) const {
    if (cuts_.empty()) return 0;
    const int e = under(x, y, z), n = (int)cuts_.size();
    int k = std::min(was, n);
    const float at = e < 0 || y - high_[e] > kInAir ? y : high_[e];
    while (k < n && at > cuts_[k] + slack) k++;
    while (k > 0 && at < cuts_[k - 1] - slack) k--;
    return k;
}

bool Storeys::hides(const Plan& p, float x, float y, float z) const {
    if (cuts_.empty()) return false;
    const int e = under(x, y, z);
    if (e < 0) return false;
    const auto fate = [&](int i) { return p.fate.empty() ? (uint8_t)Own : p.fate[face_[i]]; };
    if (fate(e) != Own) return fate(e) != High;
    const int c = (int)(std::upper_bound(first_.begin(), first_.end(), e) - first_.begin()) - 1;
    for (int o = next(c, e + 1); o < first_[c + 1]; o = next(c, o + 1))
        if (high_[o] - high_[e] > kGap && fate(o) == Own) return true;
    return false;
}

std::vector<uint8_t> Storeys::fate(int k) const {
    constexpr float kStep = 2.6f, kShare = .3f;
    const size_t n = base_.size();
    std::vector<int> part(n), size(n), over(n);
    std::vector<uint8_t> fate(n), covers(n);
    for (size_t i = 0; i < n; i++) part[i] = (int)i;
    const auto root = [&](int i) {
        while (part[i] != i) i = part[i] = part[part[i]];
        return i;
    };
    const float cut = cuts_[k];
    for (int j = 0; j < d_; j++)
        for (int i = 0; i < w_; i++) {
            const int c = j * w_ + i;
            for (int e = first_[c]; e < first_[c + 1]; e++) {
                if (base_[face_[e]] <= cut) continue;
                for (int near = 0; near < 3; near++) {
                    if ((near == 1 && i + 1 == w_) || (near == 2 && j + 1 == d_)) continue;
                    const int o = near == 0 ? c : near == 1 ? c + 1 : c + w_;
                    for (int q = first_[o]; q < first_[o + 1]; q++)
                        if (base_[face_[q]] > cut && std::fabs(high_[q] - high_[e]) < kStep) part[root(face_[q])] = root(face_[e]);
                }
            }
        }
    for (int c = 0; c < w_ * d_; c++) {
        float below = kMost;
        for (int e = next(c, first_[c]); e < first_[c + 1]; e = next(c, e + 1)) {
            const int t = face_[e];
            if (base_[t] <= cut) {
                below = std::min(below, high_[e]);
                continue;
            }
            const int all = root(t);
            size[all]++;
            if (high_[e] - below <= kGap) continue;
            over[all]++;
            covers[t] = 1;
        }
    }
    for (size_t i = 0; i < n; i++) {
        if (base_[i] <= cut || liquid(kinds_[i])) continue;
        const int all = root((int)i);
        fate[i] = over[all] > kShare * size[all] ? Other : covers[i] ? Over : High;
    }
    return fate;
}

Rect extent(const Room& r) {
    Extent e;
    for (size_t i = 0; i + 2 < r.floor.size(); i += 3)
        if (const AreaKind k = r.kinds[i / 9]; !liquid(k) && k != level_map::Obstacle) e.reach(r.floor[i], r.floor[i + 2], 0);
    for (const level_map::Mark& m : r.map->marks)
        if (m.at[1] > kNowhere && m.at[0] > r.lo[0] && m.at[0] < r.hi[0] && m.at[2] > r.lo[2] && m.at[2] < r.hi[2]) e.reach(m.at[0], m.at[2], 2);
    if (e.left > e.right) e = {r.lo[0], r.lo[2], r.hi[0], r.hi[2]};
    return {e.left, e.top, e.right - e.left, e.bottom - e.top};
}

AreaKind usual(const double (&size)[level_map::DeepSand + 1]) {
    double all = 0;
    for (double v : size) all += v;
    return size[level_map::Path] > all / 2 ? level_map::Path : size[level_map::Grass] > all / 2 ? level_map::Grass : level_map::Floor;
}

Plan room_plan(const Room& r, const Storeys& storeys, int storey, int area, AreaKind usual, float w, float h, float u) {
    return plan_of(r, extent(r), kAreas[area], w, h, 15 * u, 36 * u, kNearest * u, kLargestScale * u + 1, kSteps, u, usual, &storeys, storey);
}

std::array<ImagePtr, 4> edges(const Raster& back, float x, float y, float w, float h, float wide) {
    const int left = (int)std::lround(x), top = (int)std::lround(y), iw = (int)std::lround(w), ih = (int)std::lround(h), n = (int)std::lround(wide);
    const int at[4][4] = {{left, top, n, ih}, {left + iw - n, top, n, ih}, {left, top, iw, n}, {left, top + ih - n, iw, n}};
    std::array<ImagePtr, 4> out;
    for (int k = 0; k < 4; k++) {
        const int bw = at[k][2], bh = at[k][3];
        std::vector<uint8_t> p = back.cut(at[k][0], at[k][1], bw, bh)->pixels;
        for (int i = 0; i < bw * bh; i++) {
            const int from = k == 0 ? i % bw : k == 1 ? bw - 1 - i % bw : k == 2 ? i / bw : bh - 1 - i / bw;
            const float t = 1 - (from + .5f) / n, a = t * t * (3 - 2 * t);
            for (int c = 0; c < 4; c++) p[4 * i + c] = (uint8_t)std::lround(p[4 * i + c] * a);
        }
        out[k] = std::make_shared<Image>(bw, bh, std::move(p));
    }
    return out;
}

Rect Overview::cell(const Room& r) const {
    int columns = 1, rows = 1;
    for (const Room& o : rooms) {
        columns = std::max(columns, o.map->column + 1);
        rows = std::max(rows, o.map->row + 1);
    }
    const float cw = std::min(w / columns, 300 * unit), ch = std::min(h / rows, 200 * unit);
    return {w / 2 + (r.map->column + .5f - columns / 2.0f) * cw, h / 2 + (r.map->row + .5f - rows / 2.0f) * ch, cw, ch};
}

Plan overview(const Overview& o, const Room* current, const std::set<int>& known, bool all, const ImagePtr& question) {
    Plan p;
    const float u = o.unit;
    Raster to((int)o.w, (int)o.h);
    const Rect one = o.cell(o.rooms[0]);
    const float cw = one.w * .84f, ch = one.h * .8f;
    const Tones &own = kAreas[o.area], pale = {mix(own[0], 0xFFFFFF, .4f), own[1], mix(own[2], 0xFFFFFF, .3f)};
    std::map<const Room*, ImagePtr> images;
    const auto small = [&](const Room& r, const Tones& tones, float w, float h) {
        return plan_of(r, extent(r), tones, w, h, 5 * u, 5 * u, 0, u, kSmallSteps, u, o.usual, nullptr, 0).image;
    };
    const auto middle = [&](const Room& r) {
        const Rect c = o.cell(r);
        return Point{c.x, c.y};
    };
    const bool back = current && current->behind();
    for (const Room& r : o.rooms) {
        if (r.behind() != back || (!all && !known.count(r.index))) continue;
        const Tones& tones = &r == current ? own : pale;
        ImagePtr b = small(r, tones, cw, ch);
        int n = 0;
        for (size_t i = 3; i < b->pixels.size(); i += 4) n += b->pixels[i] > 128;
        if (n < 80 * u * u) {
            Raster place(*b);
            dot(place, b->w / 2.0f, b->h / 2.0f, 11 * u, tones[2]);
            dot(place, b->w / 2.0f, b->h / 2.0f, 9.5f * u, mix(tones[0], tones[1], .5f));
            b = place.take();
        }
        const Point at = middle(r);
        const float x = at[0] - cw / 2, y = at[1] - ch / 2;
        std::array<float, 4> corner{at[0], at[1], at[0], at[1]};
        float right = kLeast, left = kLeast;
        for (int j = 0; j < b->h; j++)
            for (int i = 0; i < b->w; i++) {
                if (alpha(*b, i, j) <= 128) continue;
                if (i - j > right) {
                    right = (float)(i - j);
                    corner[0] = x + i, corner[1] = y + j;
                }
                if (-i - j > left) {
                    left = (float)(-i - j);
                    corner[2] = x + i, corner[3] = y + j;
                }
            }
        images[&r] = b;
        p.corners[&r] = corner;
    }
    const auto image = [&](const Room& r) {
        const auto it = images.find(&r);
        return it == images.end() ? nullptr : it->second.get();
    };
    std::set<const Room*> hinted;
    const Room *near = nullptr, *far = nullptr;
    for (const auto& [i, j] : o.links) {
        const Room &a = o.rooms[i], &b = o.rooms[j];
        if (a.behind() != b.behind()) {
            near = a.behind() == back ? &a : &b;
            far = near == &a ? &b : &a;
            continue;
        }
        if (a.behind() != back || (!image(a) && !image(b))) continue;
        if (!image(a)) hinted.insert(&a);
        if (!image(b)) hinted.insert(&b);
        const Point from = middle(a), end = middle(b), start = end_of(image(a), from, end, u), stop = end_of(image(b), end, from, u);
        const int n = std::max(1, (int)(std::hypot(start[0] - stop[0], start[1] - stop[1]) / (11 * u)));
        for (int k = 0; k <= n; k++) dot(to, lerp(start[0], stop[0], k / (float)n), lerp(start[1], stop[1], k / (float)n), 2.6f * u, kPath);
    }
    for (const Room& r : o.rooms) {
        const Point at = middle(r);
        const Image* b = image(r);
        if (!b) {
            if (hinted.count(&r) && question) {
                const float tall = 44 * u, wide = tall * question->w / question->h;
                to.image(*question, at[0] - wide / 2, at[1] - tall / 2, wide, tall);
            }
            continue;
        }
        const float x = at[0] - cw / 2, y = at[1] - ch / 2;
        const uint32_t halo = 0xFFFAEB;
        for (int i = 0; i < 12 && &r == current; i++) to.image(*b, x + 3 * u * std::cos(i * kPi / 6), y + 3 * u * std::sin(i * kPi / 6), (float)b->w, (float)b->h, 1, &halo);
        to.image(*b, x, y, (float)b->w, (float)b->h);
    }
    if (near && image(*near)) {
        const Tones away = {mix(own[0], kPaper, .6f), mix(own[1], kPaper, .5f), mix(own[2], kPaper, .5f)};
        if (all || known.count(far->index)) beyond(p, to, *small(*far, away, cw * .5f, ch * .55f), true, *image(*near), middle(*near), u);
        else if (question) beyond(p, to, *question, false, *image(*near), middle(*near), u);
    }
    p.image = to.take();
    return p;
}

}  // namespace ui::level_plan
