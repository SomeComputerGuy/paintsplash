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

void cross(const Hull& h, float y, float& left, float& right) {
    for (int k = 0; k < 3; k++) {
        const int n = (k + 1) % 3;
        const float ya = h.y[k], yb = h.y[n];
        if (std::min(ya, yb) > y || std::max(ya, yb) < y) continue;
        if (ya == yb) {
            widen(left, right, std::min(h.x[k], h.x[n]), std::max(h.x[k], h.x[n]));
            continue;
        }
        const float x = h.x[k] + (h.x[n] - h.x[k]) * (y - ya) / (yb - ya);
        widen(left, right, x, x);
    }
}

void cross_grown(const Hull& h, float grow, float y, float& left, float& right) {
    for (int k = 0; k < 3; k++) {
        const int n = (k + 1) % 3;
        const float dy = y - h.y[k];
        if (std::fabs(dy) <= grow) {
            const float half = std::sqrt(grow * grow - dy * dy);
            widen(left, right, h.x[k] - half, h.x[k] + half);
        }
        const float ex = h.x[n] - h.x[k], ey = h.y[n] - h.y[k], far = std::hypot(ex, ey);
        if (far < 1e-6f) continue;
        const float ox = -ey / far * grow, oy = ex / far * grow;
        const Hull a{{h.x[k] - ox, h.x[n] - ox, h.x[n] + ox}, {h.y[k] - oy, h.y[n] - oy, h.y[n] + oy}};
        const Hull b{{h.x[k] - ox, h.x[n] + ox, h.x[k] + ox}, {h.y[k] - oy, h.y[n] + oy, h.y[k] + oy}};
        cross(a, y, left, right);
        cross(b, y, left, right);
    }
}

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
    for (const Hull& h : shape) {
        const float top = std::min({h.y[0], h.y[1], h.y[2]}) - grow + down, bottom = std::max({h.y[0], h.y[1], h.y[2]}) + grow + down;
        const int first = std::max(0, (int)std::floor((top - m.y) * kRows)), last = std::min(m.h * kRows - 1, (int)std::ceil((bottom - m.y) * kRows));
        for (int row = first; row <= last; row++) {
            const float y = m.y + (row + 0.5f) / kRows - down;
            float left = 1e9f, right = -1e9f;
            cross(h, y, left, right);
            if (grow > 0) cross_grown(h, grow, y, left, right);
            const int from = std::max(0, (int)std::ceil((left - m.x) * kColumns - 0.5f)), to = std::min(m.w * kColumns, (int)std::ceil((right - m.x) * kColumns - 0.5f));
            if (from >= to) continue;
            uint32_t* line = &bits[(size_t)(row / kRows) * m.w];
            const int shift = row % kRows * kColumns;
            for (int px = from / kColumns; px * kColumns < to; px++) {
                const int a = std::max(0, from - px * kColumns), z = std::min(kColumns, to - px * kColumns);
                line[px] |= ((1u << z) - (1u << a)) << shift;
            }
        }
    }
    m.cover.resize(bits.size());
    for (size_t i = 0; i < bits.size(); i++) m.cover[i] = (uint8_t)((std::popcount(bits[i]) * 255 + 16) / (kRows * kColumns));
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
    Mask soft{0, 0, w_, h_, std::vector<uint8_t>((size_t)w_ * h_)};
    const int ox = m.x - reach + (int)std::lround(dx), oy = m.y - reach + (int)std::lround(dy);
    for (int y = std::max(0, -oy); y < h && y + oy < h_; y++)
        for (int x = std::max(0, -ox); x < w && x + ox < w_; x++) soft.cover[(size_t)(y + oy) * w_ + x + ox] = (uint8_t)std::lround(std::min(255.0f, b[(size_t)y * w + x]));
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
    const float turn = degrees * kPi / 180, cs = std::cos(turn), sn = std::sin(turn);
    const float reach_x = (std::fabs(w * cs) + std::fabs(h * sn)) / 2 + 1, reach_y = (std::fabs(w * sn) + std::fabs(h * cs)) / 2 + 1;
    const auto texel = [&](int x, int y) { return x < 0 || y < 0 || x >= from->w || y >= from->h ? nullptr : &from->pixels[((size_t)y * from->w + x) * 4]; };
    for (int y = std::max(0, (int)(cy - reach_y)); y < h_ && y < cy + reach_y; y++)
        for (int x = std::max(0, (int)(cx - reach_x)); x < w_ && x < cx + reach_x; x++) {
            const float shown = clips_.empty() ? 1 : seen(x, y) / 255.0f;
            if (shown <= 0) continue;
            const float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            const float u = ((dx * cs + dy * sn) / w + 0.5f) * from->w - 0.5f, v = ((dy * cs - dx * sn) / h + 0.5f) * from->h - 0.5f;
            const int x0 = (int)std::floor(u), y0 = (int)std::floor(v);
            const float fx = u - x0, fy = v - y0, part[4] = {(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
            float p[4] = {};
            for (int i = 0; i < 4; i++)
                if (const uint8_t* t = texel(x0 + (i & 1), y0 + (i >> 1)))
                    for (int k = 0; k < 4; k++) p[k] += part[i] * t[k];
            if (p[3] <= 0) continue;
            if (only)
                for (int k = 0; k < 3; k++) p[k] = (*only >> (16 - 8 * k) & 255) * p[3] / 255;
            const float a = alpha * shown;
            uint8_t* o = at(x, y);
            for (int k = 0; k < 4; k++) o[k] = (uint8_t)std::min(255L, std::lround(p[k] * a + o[k] * (255 - p[3] * a) / 255));
        }
}

Rect solid(const Image& image, int least) {
    int x0 = image.w, y0 = image.h, x1 = -1, y1 = -1;
    for (int y = 0; y < image.h; y++)
        for (int x = 0; x < image.w; x++) {
            if (image.pixels[((size_t)y * image.w + x) * 4 + 3] < least) continue;
            x0 = std::min(x0, x);
            x1 = std::max(x1, x);
            y0 = std::min(y0, y);
            y1 = y;
        }
    return x1 < 0 ? Rect{0, 0, (float)image.w, (float)image.h} : Rect{(float)x0, (float)y0, (float)(x1 + 1 - x0), (float)(y1 + 1 - y0)};
}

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
