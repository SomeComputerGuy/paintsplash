#include "raster.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace ui {
namespace {

constexpr int kRows = 4, kColumns = 8;
constexpr float kPi = 3.14159265f;

void widen(float& left, float& right, float from, float to) {
    left = std::min(left, from);
    right = std::max(right, to);
}

// what of each row lies within `grow` of a triangle: between its sides moved out, or in the circles of its corners
class Spread {
public:
    // row r is at the height (r + 0.5) / kRows
    void set(const Hull& h, float grow, float x, float y, int first, int last) {
        first_ = first;
        left.assign((size_t)std::max(0, last - first + 1), 1e9f);
        right.assign(left.size(), -1e9f);
        for (int k = 0; k < 3; k++) {
            const int o = (k + 1) % 3;
            const float ax = h.x[k] - x, ay = h.y[k] - y, bx = h.x[o] - x, by = h.y[o] - y;
            if (grow <= 0) {
                side(ax, ay, bx, by);
                continue;
            }
            rows(ay - grow, ay + grow, [&](size_t r, float at) {
                const float half = std::sqrt(std::max(0.0f, grow * grow - (at - ay) * (at - ay)));
                widen(left[r], right[r], ax - half, ax + half);
            });
            const float ex = bx - ax, ey = by - ay, far = std::hypot(ex, ey);
            if (far < 1e-6f) continue;
            const float ox = -ey / far * grow, oy = ex / far * grow;
            side(ax - ox, ay - oy, bx - ox, by - oy);
            side(ax + ox, ay + oy, bx + ox, by + oy);
        }
    }
    std::vector<float> left, right;

private:
    template <class F> void rows(float top, float bottom, F f) const {
        const int from = std::max(0, (int)std::ceil(top * kRows - 0.5f) - first_), to = std::min((int)left.size() - 1, (int)std::floor(bottom * kRows - 0.5f) - first_);
        for (int r = from; r <= to; r++) f((size_t)r, ((float)(r + first_) + 0.5f) / kRows);
    }
    void side(float ax, float ay, float bx, float by) {
        if (ay == by) return rows(ay, by, [&](size_t r, float) { widen(left[r], right[r], std::min(ax, bx), std::max(ax, bx)); });
        const float slope = (bx - ax) / (by - ay);
        rows(std::min(ay, by), std::max(ay, by), [&](size_t r, float at) { widen(left[r], right[r], ax + slope * (at - ay), ax + slope * (at - ay)); });
    }
    int first_ = 0;
};

}  // namespace

Raster::Raster(int w, int h) : w_(std::max(1, w)), h_(std::max(1, h)), pixels_((size_t)w_ * h_ * 4) {}
Raster::Raster(const Image& from) : w_(from.w), h_(from.h), pixels_(from.pixels) {}

ImagePtr Raster::cut(int x, int y, int w, int h) const {
    std::vector<uint8_t> out((size_t)w * h * 4);
    for (int j = std::max(0, -y); j < h && y + j < h_; j++) {
        const int from = std::max(0, -x), to = std::min(w, w_ - x);
        if (to > from) std::copy_n(at(x + from, y + j), (size_t)(to - from) * 4, &out[((size_t)j * w + from) * 4]);
    }
    return std::make_shared<Image>(w, h, std::move(out));
}

Mask Raster::mask(const Shape& shape, float grow, float down) const {
    float l = 1e9f, t = 1e9f, r = -1e9f, b = -1e9f;
    for (const Hull& h : shape)
        for (int k = 0; k < 3; k++) {
            widen(l, r, h.x[k], h.x[k]);
            widen(t, b, h.y[k], h.y[k]);
        }
    Mask m;
    m.x = std::max(0, (int)std::floor(l - grow));
    m.y = std::max(0, (int)std::floor(t - grow + down));
    m.w = std::max(0, std::min(w_, (int)std::ceil(r + grow)) - m.x);
    m.h = std::max(0, std::min(h_, (int)std::ceil(b + grow + down)) - m.y);
    if (!m.w || !m.h) return m;
    std::vector<uint32_t> bits((size_t)m.w * m.h);
    std::vector<std::pair<int, int>> used(m.h, {m.w, 0});  // of each row
    Spread spread;
    for (const Hull& h : shape) {
        const float top = std::min({h.y[0], h.y[1], h.y[2]}) - grow + down, bottom = std::max({h.y[0], h.y[1], h.y[2]}) + grow + down;
        const int first = std::max(0, (int)std::floor((top - m.y) * kRows)), last = std::min(m.h * kRows - 1, (int)std::ceil((bottom - m.y) * kRows));
        spread.set(h, grow, (float)m.x, (float)m.y - down, first, last);
        for (int row = first; row <= last; row++) {
            const float left = spread.left[row - first], right = spread.right[row - first];
            if (left > right) continue;
            const int from = std::max(0, (int)std::ceil(left * kColumns - 0.5f)), to = std::min(m.w * kColumns, (int)std::ceil(right * kColumns - 0.5f));
            if (from >= to) continue;
            uint32_t* line = &bits[(size_t)(row / kRows) * m.w];
            const int shift = row % kRows * kColumns, a = from / kColumns, z = (to - 1) / kColumns;
            auto& [left_most, right_most] = used[row / kRows];
            left_most = std::min(left_most, a), right_most = std::max(right_most, z + 1);
            const uint32_t all = (1u << kColumns) - 1, begin = all << from % kColumns & all, end = all >> (kColumns - 1 - (to - 1) % kColumns);
            if (a == z) {
                line[a] |= (begin & end) << shift;
                continue;
            }
            line[a] |= begin << shift;
            for (int px = a + 1; px < z; px++) line[px] |= all << shift;
            line[z] |= end << shift;
        }
    }
    m.cover.resize(bits.size());
    for (int y = 0; y < m.h; y++)
        for (int x = used[y].first; x < used[y].second; x++) {
            const size_t i = (size_t)y * m.w + x;
            if (bits[i]) m.cover[i] = bits[i] == ~0u ? 255 : (uint8_t)((std::popcount(bits[i]) * 255 + 16) / (kRows * kColumns));
        }
    return m;
}

uint8_t Raster::seen(int x, int y) const {
    int a = 255;
    for (const Clip& c : clips_) {
        const int v = c.mask.at(x, y);
        a = a * (c.outside ? 255 - v : v) / 255;
    }
    return (uint8_t)a;
}

void Raster::fill(const Mask& m, uint32_t rgb, float alpha) {
    const int part = (int)std::lround(alpha * 255), c[3] = {(int)(rgb >> 16 & 255), (int)(rgb >> 8 & 255), (int)(rgb & 255)};
    for (int y = m.y; y < m.y + m.h; y++) {
        uint8_t* p = at(m.x, y);
        const uint8_t* v = &m.cover[(size_t)(y - m.y) * m.w];
        for (int x = m.x; x < m.x + m.w; x++, p += 4, v++) {
            if (!*v) continue;
            int a = *v * part / 255;
            if (!clips_.empty()) a = a * seen(x, y) / 255;
            if (!a) continue;
            for (int k = 0; k < 3; k++) p[k] = (uint8_t)((c[k] * a + p[k] * (255 - a) + 127) / 255);
            p[3] = (uint8_t)(a + (p[3] * (255 - a) + 127) / 255);
        }
    }
}

void Raster::shadow(const Mask& m, float dx, float dy, float blur, Color color) {
    if (!m.w || !m.h) return;
    const float sigma = blur * 0.57735f + 0.5f;
    const int reach = (int)std::ceil(3 * sigma);
    std::vector<float> weight(reach + 1);
    float sum = 0;
    for (int i = 0; i <= reach; i++) sum += (i ? 2 : 1) * (weight[i] = std::exp(-i * i / (2 * sigma * sigma)));
    for (float& v : weight) v /= sum;
    const int w = m.w + 2 * reach, h = m.h + 2 * reach;
    std::vector<float> a((size_t)w * h), b(a.size());
    for (int y = 0; y < m.h; y++)
        for (int x = 0; x < m.w; x++)
            if (const uint8_t v = m.cover[(size_t)y * m.w + x])
                for (int i = -reach; i <= reach; i++) a[(size_t)(y + reach) * w + x + reach + i] += v * weight[std::abs(i)];
    for (int y = 0; y < h; y++)
        for (int i = -reach; i <= reach; i++) {
            if (y + i < 0 || y + i >= h) continue;
            const float k = weight[std::abs(i)];
            const float* from = &a[(size_t)(y + i) * w];
            float* to = &b[(size_t)y * w];
            for (int x = 0; x < w; x++) to[x] += k * from[x];
        }
    const int ox = m.x - reach + (int)std::lround(dx), oy = m.y - reach + (int)std::lround(dy);
    const int x0 = std::max(0, ox), y0 = std::max(0, oy), x1 = std::min(w_, ox + w), y1 = std::min(h_, oy + h);
    if (x0 >= x1 || y0 >= y1) return;
    Mask soft{x0, y0, x1 - x0, y1 - y0, std::vector<uint8_t>((size_t)(x1 - x0) * (y1 - y0))};
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++)
            soft.cover[(size_t)(y - y0) * soft.w + (x - x0)] = (uint8_t)std::lround(std::min(255.0f, b[(size_t)(y - oy) * w + (x - ox)]));
    fill(soft, color & 0xFFFFFF, (color >> 24) / 255.0f);
}

void Raster::tile(const Image& from, Rect source, Rect to, Rect inside, bool mirror_x, bool mirror_y) {
    const Rect seen = to.both(inside);
    for (int y = std::max(0, (int)std::ceil(seen.y - 0.5f)); y + 0.5f < seen.bottom() && y < h_; y++)
        for (int x = std::max(0, (int)std::ceil(seen.x - 0.5f)); x + 0.5f < seen.right() && x < w_; x++) {
            float u = (x + 0.5f - to.x) / to.w, v = (y + 0.5f - to.y) / to.h;
            if (mirror_x) u = 1 - u;
            if (mirror_y) v = 1 - v;
            const float sx = std::clamp(source.x + u * source.w - 0.5f, source.x, source.right() - 1), sy = std::clamp(source.y + v * source.h - 0.5f, source.y, source.bottom() - 1);
            const int x0 = (int)sx, y0 = (int)sy, x1 = std::min(x0 + 1, (int)source.right() - 1), y1 = std::min(y0 + 1, (int)source.bottom() - 1);
            const float fx = sx - x0, fy = sy - y0;
            const uint8_t *a = &from.pixels[((size_t)y0 * from.w + x0) * 4], *b = &from.pixels[((size_t)y0 * from.w + x1) * 4],
                          *c = &from.pixels[((size_t)y1 * from.w + x0) * 4], *d = &from.pixels[((size_t)y1 * from.w + x1) * 4];
            float p[4];
            for (int k = 0; k < 4; k++) p[k] = (a[k] * (1 - fx) + b[k] * fx) * (1 - fy) + (c[k] * (1 - fx) + d[k] * fx) * fy;
            uint8_t* o = at(x, y);
            for (int k = 0; k < 4; k++) o[k] = (uint8_t)std::min(255L, std::lround(p[k] + o[k] * (255 - p[3]) / 255));
        }
}

void Raster::turned(const Image& source, float cx, float cy, float w, float h, float degrees, float alpha, const uint32_t* only) {
    const Image* from = &source;
    ImagePtr half;
    while (from->w >= 2 * w && from->h >= 2 * h) {
        half = from->smaller();
        if (!half) break;
        from = half.get();
    }
    const float x0 = cx - w / 2, y0 = cy - h / 2;
    if (degrees == 0 && alpha == 1 && !only && clips_.empty() && w == (float)from->w && h == (float)from->h && x0 == std::floor(x0) && y0 == std::floor(y0)) {
        for (int y = std::max(0, (int)y0); y < std::min((float)h_, y0 + h); y++) {
            const int left = std::max(0, (int)x0), right = std::min(w_, (int)x0 + from->w);
            const uint8_t* p = &from->pixels[((size_t)(y - (int)y0) * from->w + (left - (int)x0)) * 4];
            uint8_t* o = at(left, y);
            for (int x = left; x < right; x++, p += 4, o += 4) {
                if (p[3] == 255) std::copy_n(p, 4, o);
                else if (p[3])
                    for (int k = 0; k < 4; k++) o[k] = (uint8_t)std::min(255, p[k] + (o[k] * (255 - p[3]) + 127) / 255);
            }
        }
        return;
    }
    const float turn = degrees * kPi / 180, cs = std::cos(turn), sn = std::sin(turn);
    const float reach_x = (std::fabs(w * cs) + std::fabs(h * sn)) / 2 + 1, reach_y = (std::fabs(w * sn) + std::fabs(h * cs)) / 2 + 1;
    const auto texel = [&](int x, int y) { return x < 0 || y < 0 || x >= from->w || y >= from->h ? nullptr : &from->pixels[((size_t)y * from->w + x) * 4]; };
    struct Near {
        int at;
        float part;
    };
    const auto near = [](float v) {
        const float low = std::floor(v);
        return Near{(int)low, v - low};
    };
    const int left = std::max(0, (int)(cx - reach_x)), top = std::max(0, (int)(cy - reach_y));
    std::vector<Near> columns;  // upright pictures: the same for every row
    for (int x = left; degrees == 0 && x < w_ && x < cx + reach_x; x++) columns.push_back(near(((x + 0.5f - cx) / w + 0.5f) * from->w - 0.5f));
    for (int y = top; y < h_ && y < cy + reach_y; y++) {
        const float dy = y + 0.5f - cy;
        const Near row = near((dy / h + 0.5f) * from->h - 0.5f);
        for (int x = left; x < w_ && x < cx + reach_x; x++) {
            const float dx = x + 0.5f - cx;
            const Near u = degrees == 0 ? columns[x - left] : near(((dx * cs + dy * sn) / w + 0.5f) * from->w - 0.5f), v = degrees == 0 ? row : near(((dy * cs - dx * sn) / h + 0.5f) * from->h - 0.5f);
            const uint8_t* around[4];
            bool any = false;
            for (int i = 0; i < 4; i++) around[i] = texel(u.at + (i & 1), v.at + (i >> 1)), any |= around[i] && around[i][3];
            if (!any) continue;
            const float a = clips_.empty() ? alpha : alpha * (seen(x, y) / 255.0f);
            if (a <= 0) continue;
            const float part[4] = {(1 - u.part) * (1 - v.part), u.part * (1 - v.part), (1 - u.part) * v.part, u.part * v.part};
            float p[4] = {};
            for (int i = 0; i < 4; i++)
                for (int k = 0; k < 4 && around[i]; k++) p[k] += part[i] * around[i][k];
            if (p[3] <= 0) continue;
            if (only)
                for (int k = 0; k < 3; k++) p[k] = (*only >> (16 - 8 * k) & 255) * p[3] / 255;
            uint8_t* o = at(x, y);
            for (int k = 0; k < 4; k++) o[k] = (uint8_t)std::min(255, (int)(p[k] * a + o[k] * (255 - p[3] * a) / 255 + 0.5f));
        }
    }
}

static Rect solid(const uint8_t* pixels, int w, int h, int least) {
    int x0 = w, y0 = h, x1 = -1, y1 = -1;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            if (pixels[((size_t)y * w + x) * 4 + 3] < least) continue;
            x0 = std::min(x0, x);
            x1 = std::max(x1, x);
            y0 = std::min(y0, y);
            y1 = y;
        }
    return x1 < 0 ? Rect{} : Rect{(float)x0, (float)y0, (float)(x1 + 1 - x0), (float)(y1 + 1 - y0)};
}

Rect solid(const Image& image, int least) {
    const Rect r = solid(image.pixels.data(), image.w, image.h, least);
    return r.w > 0 ? r : Rect{0, 0, (float)image.w, (float)image.h};
}

Rect solid(const Raster& image, int least) { return solid(image.at(0, 0), image.w(), image.h(), least); }

ImagePtr trimmed(const ImagePtr& image) {
    const Rect r = solid(*image, 8);
    return Raster(*image).cut((int)r.x, (int)r.y, (int)r.w, (int)r.h);
}

ImagePtr rimmed(const ImagePtr& image, float edge) {
    const int pad = (int)std::ceil(edge);
    Raster out(image->w + 2 * pad, image->h + 2 * pad);
    const uint32_t white = 0xFFFFFF;
    for (int i = 0; i < 9; i++) out.image(*image, pad + (i % 3 - 1) * edge, pad + (i / 3 - 1) * edge, (float)image->w, (float)image->h, 1, &white);
    out.image(*image, (float)pad, (float)pad, (float)image->w, (float)image->h);
    return out.take();
}

ImagePtr shaded(const ImagePtr& image, const float (&m)[12]) {
    std::vector<uint8_t> out = image->pixels;
    for (size_t i = 0; i < out.size(); i += 4) {
        const float a = out[i + 3], c[3] = {(float)out[i], (float)out[i + 1], (float)out[i + 2]};
        for (int k = 0; k < 3; k++) out[i + k] = (uint8_t)std::lround(std::clamp(m[4 * k] * c[0] + m[4 * k + 1] * c[1] + m[4 * k + 2] * c[2] + m[4 * k + 3] * a / 255, 0.0f, a));
    }
    return std::make_shared<Image>(image->w, image->h, std::move(out));
}

}  // namespace ui
