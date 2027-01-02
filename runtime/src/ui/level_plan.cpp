#include "level_plan.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <map>

namespace ui::level_plan {
namespace {

using level_map::AreaKind;

constexpr float kReach = 6, kFlat = .05f, kSteep = 3, kSoft = 3, kInAir = 12;
constexpr int kSlots = 10;
constexpr float kPi = 3.14159265f;
constexpr Tones kAreas[] = {{0xCE5C60, 0xFACEC8, 0x8C282E}, {0x4A7AD6, 0xBED4FA, 0x1E3C8C}, {0xE2823E, 0xFCD6B0, 0x964614},
                            {0xCEAC42, 0xFAECAA, 0x826414}, {0x68A448, 0xCEF0B4, 0x32641E}, {0x8E70D4, 0xDED0FA, 0x503296}};
constexpr uint32_t kHalo = 0xFFF6E6;  // the light edge that keeps lines readable on dark ground
constexpr float kHaloStrength = .7f;
constexpr float kMissing = .16f;    // the ground of what is only dashed
constexpr float kLeastBar = 16;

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

std::vector<std::array<std::array<float, 2>, 3>> pieces(level_layout::Points all) {
    std::vector<std::array<std::array<float, 2>, 3>> out;
    const auto turn = [](const auto& a, const auto& b, const auto& c) { return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]); };
    float area = 0;
    for (size_t i = 0; i < all.size(); i++) area += all[i][0] * all[(i + 1) % all.size()][1] - all[(i + 1) % all.size()][0] * all[i][1];
    if (area < 0) std::reverse(all.begin(), all.end());
    for (size_t i = 0, missed = 0; all.size() > 2 && missed <= all.size();) {
        const size_t n = all.size(), b = (i + 1) % n, c = (i + 2) % n;
        const auto &p = all[i % n], &q = all[b], &r = all[c];
        bool ear = turn(p, q, r) >= 0;
        for (size_t k = 0; k < n && ear; k++)
            if (k != i % n && k != b && k != c && turn(p, q, all[k]) > 0 && turn(q, r, all[k]) > 0 && turn(r, p, all[k]) > 0) ear = false;
        if (ear) {
            out.push_back({p, q, r});
            all.erase(all.begin() + (long)b);
            missed = 0;
            i = i % n ? i % n - 1 : 0;
        } else {
            i = (i + 1) % n;
            missed++;
        }
    }
    return out;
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
    case level_map::Spikes: return kSpikes;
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

struct Plan {
    float scale = 1, x = 0, z = 0;

    float px(float world_x) const { return (world_x - x) * scale; }
    float py(float world_z) const { return (world_z - z) * scale; }
};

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

bool inside(const level_layout::Piece& piece, const float* f, AreaKind kind) { return top_of(f) >= piece.low && top_of(f) <= piece.high + (kind == level_map::Obstacle ? kReach : 0); }

void storeyed(Raster& to, Drawing& d, const Room& r, const std::vector<uint8_t>& fate) {
    d.floor(&fate, 1u << Storeys::Own | 1u << Storeys::High | 1u << Storeys::Over);
    Shape over, below, here;
    for (size_t i = 0; i < fate.size(); i++) {
        if (fate[i] == Storeys::Over) d.add(over, i);
        if (fate[i] == Storeys::Own && ground(r.kinds[i])) d.add(below, i);
        if (fate[i] != Storeys::Other && !liquid(r.kinds[i])) d.add(here, i);
    }
    to.clip(to.mask(here, 2), true);
    d.floor(&fate, 1u << Storeys::Other);
    to.unclip();
    if (over.empty()) return;
    const Mask lower = to.mask(below);
    to.clip(to.mask(over));
    to.clip(lower);
    d.floor(&fate, 1u << Storeys::Own);
    to.fill(lower, kPaper, 0x40 / 255.0f);
    to.unclip();
    to.unclip();
}

}  // namespace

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

static bool within(const level_layout::Points& all, float x, float z) {
    bool in = false;
    for (size_t i = 0, k = all.size() - 1; i < all.size(); k = i++)
        if ((all[i][1] > z) != (all[k][1] > z) && x < all[k][0] + (z - all[k][1]) / (all[i][1] - all[k][1]) * (all[i][0] - all[k][0])) in = !in;
    return in;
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
    size_t kept = 0;
    for (size_t i = 0; i < kinds.size(); i++) {
        const float x = (floor[9 * i] + floor[9 * i + 3] + floor[9 * i + 6]) / 3, z = (floor[9 * i + 2] + floor[9 * i + 5] + floor[9 * i + 8]) / 3;
        if (std::any_of(cuts.begin(), cuts.end(), [&](const level_layout::Points& c) { return within(c, x, z); })) continue;
        std::copy_n(&floor[9 * i], 9, &floor[9 * kept]);
        kinds[kept++] = kinds[i];
    }
    floor.resize(9 * kept);
    kinds.resize(kept);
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
    connect();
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

template <class Used> std::vector<int> Storeys::joined(float step, const Used& used) const {
    std::vector<int> part(base_.size());
    for (size_t i = 0; i < part.size(); i++) part[i] = (int)i;
    const auto root = [&](int i) {
        while (part[i] != i) i = part[i] = part[part[i]];
        return i;
    };
    for (int c = 0; c < w_ * d_; c++)
        for (int e = first_[c]; e < first_[c + 1]; e++) {
            if (!used(face_[e])) continue;
            for (const int o : {c, c + 1, c + w_}) {
                if ((o == c + 1 && w_ > 1 && o % w_ == 0) || o >= w_ * d_) continue;
                for (int q = first_[o]; q < first_[o + 1]; q++)
                    if (used(face_[q]) && std::fabs(high_[q] - high_[e]) < step) part[root(face_[q])] = root(face_[e]);
            }
        }
    for (int& p : part) p = root(p);
    return part;
}

// two pieces are two floors where at least half of the smaller one lies over or under the other
void Storeys::connect() {
    part_ = joined(kGap, [&](int face) { return ground(kinds_[face]); });
    std::vector<int> size(base_.size());
    std::map<std::pair<int, int>, int> over;
    std::vector<std::pair<int, float>> here;
    for (int c = 0; c < w_ * d_; c++) {
        here.clear();
        for (int e = next(c, first_[c]); e < first_[c + 1]; e = next(c, e + 1)) {
            const int piece = part_[face_[e]];
            const auto had = std::find_if(here.begin(), here.end(), [&](const auto& h) { return h.first == piece; });
            if (had == here.end()) here.emplace_back(piece, high_[e]);
            else had->second = high_[e];
        }
        for (const auto& [low, y] : here) {
            size[low]++;
            for (const auto& [high, top] : here)
                if (top - y > kGap) over[{low, high}]++;
        }
    }
    for (const auto& [pair, n] : over)
        if (2 * n >= std::min(size[pair.first], size[pair.second])) over_.insert(pair);
}

int Storeys::part(float x, float y, float z) const {
    int e = under(x, y, z, kInAir);
    if (e < 0) e = under(x, y, z);
    return e < 0 ? -1 : part_[face_[e]];
}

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

int Storeys::under(float x, float y, float z, float drop) const {
    const int cx = (int)std::floor(x - x0_), cz = (int)std::floor(z - z0_);
    for (int far = 0; far < 3; far++) {
        int best = -1;
        for (int j = std::max(0, cz - far); j <= std::min(d_ - 1, cz + far); j++)
            for (int k = std::max(0, cx - far); k <= std::min(w_ - 1, cx + far); k++) {
                if (std::max(std::abs(j - cz), std::abs(k - cx)) != far) continue;
                const int c = j * w_ + k;
                for (int e = next(c, first_[c]); e < first_[c + 1] && high_[e] <= y + kClear; e = next(c, e + 1))
                    if (y - high_[e] <= drop && (best < 0 || high_[e] > high_[best])) best = e;
            }
        if (best >= 0) return best;
    }
    return -1;
}

int Storeys::storey(float x, float y, float z, int was, float slack) const {
    if (cuts_.empty()) return 0;
    const int n = (int)cuts_.size();
    int k = std::min(was, n);
    const float at = height(x, y, z);
    while (k < n && at > cuts_[k] + slack) k++;
    while (k > 0 && at < cuts_[k - 1] - slack) k--;
    return k;
}

float Storeys::height(float x, float y, float z) const {
    const int e = under(x, y, z);
    return e < 0 || y - high_[e] > kInAir ? y : high_[e];
}

std::vector<uint8_t> Storeys::fate(int k) const {
    constexpr float kStep = 2.6f, kShare = .3f;
    const size_t n = base_.size();
    const float cut = cuts_[k];
    const std::vector<int> part = joined(kStep, [&](int face) { return base_[face] > cut; });
    std::vector<int> size(n), over(n);
    std::vector<uint8_t> fate(n), covers(n);
    for (int c = 0; c < w_ * d_; c++) {
        float below = kMost;
        for (int e = next(c, first_[c]); e < first_[c + 1]; e = next(c, e + 1)) {
            const int t = face_[e];
            if (base_[t] <= cut) {
                below = std::min(below, high_[e]);
                continue;
            }
            const int all = part[t];
            size[all]++;
            if (high_[e] - below <= kGap) continue;
            over[all]++;
            covers[t] = 1;
        }
    }
    for (size_t i = 0; i < n; i++) {
        if (base_[i] <= cut || liquid(kinds_[i])) continue;
        const int all = part[i];
        fate[i] = over[all] > kShare * size[all] ? Other : covers[i] ? Over : High;
    }
    return fate;
}

Rect extent(const Room& r, const level_layout::Piece& piece) {
    Extent e;
    for (size_t i = 0; i < r.kinds.size(); i++) {
        const float* f = &r.floor[9 * i];
        if (liquid(r.kinds[i]) || r.kinds[i] == level_map::Obstacle || !inside(piece, f, r.kinds[i])) continue;
        for (int k = 0; k < 9; k += 3) e.reach(f[k], f[k + 2], 0);
    }
    return e.left > e.right ? Rect{} : Rect{e.left, e.top, e.right - e.left, e.bottom - e.top};
}

AreaKind usual(const double (&size)[level_map::DeepSand + 1]) {
    double all = 0;
    for (double v : size) all += v;
    return size[level_map::Path] > all / 2 ? level_map::Path : size[level_map::Grass] > all / 2 ? level_map::Grass : level_map::Floor;
}

std::array<ImagePtr, 4> edges(uint32_t paper, float w, float h, float wide) {
    const int iw = (int)std::lround(w), ih = (int)std::lround(h), n = (int)std::lround(wide);
    std::vector<std::array<uint8_t, 4>> fade(n);
    for (int i = 0; i < n; i++) {
        const float t = 1 - (i + .5f) / n, a = t * t * (3 - 2 * t);
        fade[i] = {(uint8_t)std::lround((paper >> 16 & 255) * a), (uint8_t)std::lround((paper >> 8 & 255) * a), (uint8_t)std::lround((paper & 255) * a), (uint8_t)std::lround(255 * a)};
    }
    std::array<ImagePtr, 4> out;
    for (int k = 0; k < 4; k++) {
        const int bw = k < 2 ? n : iw, bh = k < 2 ? ih : n;
        std::vector<uint8_t> p((size_t)bw * bh * 4);
        for (int i = 0; i < bw * bh; i++) {
            const int from = k == 0 ? i % bw : k == 1 ? bw - 1 - i % bw : k == 2 ? i / bw : bh - 1 - i / bw;
            std::copy_n(fade[from].data(), 4, &p[4 * (size_t)i]);
        }
        out[k] = std::make_shared<Image>(bw, bh, std::move(p));
    }
    return out;
}

Sprite lay(const Room& whole, const level_layout::Piece& piece, const level_layout::Place& place, int w, int h, int area, AreaKind usual, float unit, const Storeys* storeys, int storey) {
    constexpr float kAround = 14;
    Room part;
    part.map = whole.map;
    Extent e;
    for (size_t i = 0; i < whole.kinds.size(); i++) {
        const float* f = &whole.floor[9 * i];
        if (!inside(piece, f, whole.kinds[i])) continue;
        part.floor.insert(part.floor.end(), f, f + 9);
        part.kinds.push_back(whole.kinds[i]);
        for (int k = 0; k < 9; k += 3) e.reach(f[k], f[k + 2], 0);
    }
    if (part.kinds.empty()) return {};
    const float k = place.scale, x = place.x, y = place.z;
    const int left = std::max(-1, (int)std::floor(x + e.left * k - kAround)), top = std::max(-1, (int)std::floor(y + e.top * k - kAround)),
              right = std::min(w + 1, (int)std::ceil(x + e.right * k + kAround)), bottom = std::min(h + 1, (int)std::ceil(y + e.bottom * k + kAround));
    if (right <= left || bottom <= top) return {};
    Plan p;
    p.scale = k;
    p.x = ((float)left - x) / k;
    p.z = ((float)top - y) / k;
    Raster own(right - left, bottom - top);
    if (const Rect in = piece.in; in.w) {
        const float a = x + in.x * k - (float)left, b = y + in.y * k - (float)top, c = a + in.w * k, e = b + in.h * k;
        own.clip(own.mask({{{a, c, c}, {b, b, e}}, {{a, c, a}, {b, e, e}}}));
    }
    Drawing d(own, part, p, kAreas[area], kSteps, unit, usual);
    if (storeys && piece.whole() && storey < (int)storeys->cuts().size()) storeyed(own, d, part, storeys->fate(storey));
    else d.floor(nullptr, 0);
    return {own.take(), left, top};
}

void Rim::around(const Sprite& s, float wide) {
    constexpr int kTurns = 12;
    for (int i = 0; i < kTurns; i++) {
        const int dx = s.x - x_ + (int)std::lround(wide * std::cos(i * 2 * kPi / kTurns)), dy = s.y - y_ + (int)std::lround(wide * std::sin(i * 2 * kPi / kTurns));
        const int from = std::max(0, -dx), to = std::min(s.image->w, w_ - dx);
        for (int y = std::max(0, -dy); y < std::min(s.image->h, h_ - dy); y++) {
            const uint8_t* a = &s.image->pixels[(size_t)y * s.image->w * 4 + 3];
            uint8_t* o = &cover_[(size_t)(y + dy) * w_];
            for (int x = from; x < to; x++) o[x + dx] = std::max(o[x + dx], a[4 * x]);
        }
    }
}

void Rim::under(const Sprite& s) {
    for (int y = std::max(s.y, y_); y < std::min(s.y + s.image->h, y_ + h_); y++) {
        const uint8_t* a = &s.image->pixels[(size_t)(y - s.y) * s.image->w * 4 + 3];
        uint8_t* o = &cover_[(size_t)(y - y_) * w_];
        for (int x = std::max(s.x, x_); x < std::min(s.x + s.image->w, x_ + w_); x++) o[x - x_] = (uint8_t)(o[x - x_] * (255 - a[4 * (x - s.x)]) / 255);
    }
}

ImagePtr Rim::take(uint32_t rgb) const {
    std::vector<uint8_t> out(cover_.size() * 4);
    for (size_t i = 0; i < cover_.size(); i++)
        for (int k = 0; k < 4; k++) out[4 * i + k] = (uint8_t)((k == 3 ? 255 : rgb >> (16 - 8 * k) & 255) * cover_[i] / 255);
    return std::make_shared<Image>(w_, h_, std::move(out));
}

constexpr float kEdge = 1.2f;

uint32_t colour(uint32_t fill, int area) {
    const Tones& tones = kAreas[area];
    return fill == level_layout::kGround ? mix(tones[0], tones[1], .4f) : fill == level_layout::kPathway ? mix(tones[0], tones[1], .5f) : fill == level_layout::kWater ? 0x78AADC : fill == level_layout::kPaper ? kCardPaper : fill & 0xFFFFFF;
}

void polygon(Raster& to, const level_layout::Points& points, uint32_t fill, int area, float unit) {
    Shape shape;
    for (const auto& h : pieces(points)) shape.push_back({{h[0][0], h[1][0], h[2][0]}, {h[0][1], h[1][1], h[2][1]}});
    if (unit > 0) to.fill(to.mask(shape, kEdge * unit), 0x46301C);
    to.fill(to.mask(shape, unit > 0 ? 0 : kEdge), colour(fill, area));
}

void bar(Raster& to, level_layout::Points points, float unit) {
    float longest = .01f, x = 0, y = 0, u = 1, v = 0;
    for (size_t i = 0; i < points.size(); i++) {
        const auto &a = points[i], &b = points[(i + 1) % points.size()];
        x += a[0] / (float)points.size(), y += a[1] / (float)points.size();
        if (const float far = std::hypot(b[0] - a[0], b[1] - a[1]); far > longest) longest = far, u = (b[0] - a[0]) / far, v = (b[1] - a[1]) / far;
    }
    if (const float more = kLeastBar * unit / longest - 1; more > 0)  // only longer, not thicker
        for (auto& a : points) {
            const float along = ((a[0] - x) * u + (a[1] - y) * v) * more;
            a = {a[0] + along * u, a[1] + along * v};
        }
    Shape shape;
    for (const auto& h : pieces(points)) shape.push_back({{h[0][0], h[1][0], h[2][0]}, {h[0][1], h[1][1], h[2][1]}});
    to.fill(to.mask(shape, 4.4f * unit), kHalo);
    to.fill(to.mask(shape, 2 * unit), 0x9C1C1C);
}

void dashes(Raster& to, const level_layout::Points& points, float unit, float apart) {
    float around = 0;
    for (size_t i = 0; i < points.size(); i++) around += std::hypot(points[(i + 1) % points.size()][0] - points[i][0], points[(i + 1) % points.size()][1] - points[i][1]);
    const float fine = std::clamp(around / (8 * 19 * unit * apart), .55f, 1.0f), on_for = 11 * unit * apart * fine, off_for = 8 * unit * apart * fine;  // a small one has dashes on every side too
    Shape shape, all;
    for (const auto& h : pieces(points)) all.push_back({{h[0][0], h[1][0], h[2][0]}, {h[0][1], h[1][1], h[2][1]}});
    to.fill(to.mask(all, 0), kPath, kMissing);
    float left = on_for;
    bool on = true;
    for (size_t i = 0; i < points.size(); i++) {
        const auto &a = points[i], &b = points[(i + 1) % points.size()];
        const float dx = b[0] - a[0], dy = b[1] - a[1], far = std::hypot(dx, dy);
        for (float at = 0; at < far;) {
            const float to_end = std::min(far, at + left), x = a[0] + dx * at / far, y = a[1] + dy * at / far, u = a[0] + dx * to_end / far, v = a[1] + dy * to_end / far;
            if (on) shape.push_back({{x, u, u}, {y, v, v}});
            left -= to_end - at;
            at = to_end;
            if (left < .01f) on = !on, left = on ? on_for : off_for;
        }
    }
    to.fill(to.mask(shape, 2.9f * unit), kHalo, kHaloStrength);
    to.fill(to.mask(shape, 1.5f * unit), kPath);
}

void line(Raster& to, const level_layout::Points& way, level_layout::Line kind, float wide, int area, float unit, float apart) {
    const Tones& tones = kAreas[area];
    const auto draw = [&](float w, uint32_t colour) {
        Shape s;
        for (size_t i = 0; i + 1 < way.size(); i++) s.push_back({{way[i][0], way[i + 1][0], way[i + 1][0]}, {way[i][1], way[i + 1][1], way[i + 1][1]}});
        to.fill(to.mask(s, w / 2), colour);
    };
    const auto along = [&](float least, const auto& put) {
        float step = least * apart;
        while (step >= 2 * least) step /= 2;
        for (size_t i = 0; i + 1 < way.size(); i++) {
            const float dx = way[i + 1][0] - way[i][0], dy = way[i + 1][1] - way[i][1], far = std::max(.01f, std::hypot(dx, dy));
            for (float at = 0; at <= far; at += step) put(way[i][0] + dx * at / far, way[i][1] + dy * at / far, dx / far, dy / far);
        }
    };
    const auto triangle = [&](float ax, float ay, float bx, float by, float cx, float cy, float grow, uint32_t colour) { to.fill(to.mask({{{ax, bx, cx}, {ay, by, cy}}}, grow), colour); };
    if (kind == level_layout::Dots || kind == level_layout::Fall) {
        Shape all;
        along(20 * unit, [&](float x, float y, float, float) { all.push_back({{x, x, x}, {y, y, y}}); });
        to.fill(to.mask(all, 6.8f * unit), kHalo, kHaloStrength);
        to.fill(to.mask(all, 5.2f * unit), kPath);
        if (kind == level_layout::Dots || way.size() < 2) return;
        const auto &a = way[way.size() - 2], &b = way.back();
        const float far = std::max(.01f, std::hypot(b[0] - a[0], b[1] - a[1])), u = (b[0] - a[0]) / far * unit, v = (b[1] - a[1]) / far * unit;
        Shape head;
        for (const float side : {13.0f, -13.0f}) head.push_back({{b[0], b[0] - kHead * u - side * v, b[0] - 20 * u}, {b[1], b[1] - kHead * v + side * u, b[1] - 20 * v}});
        for (const bool halo : {true, false}) to.fill(to.mask(head, halo ? 1.8f * unit : .2f * unit), halo ? kHalo : kPath, halo ? kHaloStrength : 1);
        return;
    }
    const bool tube = kind == level_layout::Tube;
    draw(wide + 3, tube ? 0x14461E : tones[2]);
    draw(wide, tube ? 0x46B450 : mix(tones[0], tones[1], .5f));
    if (kind == level_layout::Stairs)
        along(7 * unit, [&](float x, float y, float u, float v) { triangle(x - v * wide / 2, y + u * wide / 2, x + v * wide / 2, y - u * wide / 2, x + v * wide / 2, y - u * wide / 2, unit, tones[2]); });
}

}  // namespace ui::level_plan
