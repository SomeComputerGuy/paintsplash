#include "canvas.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>

namespace ui {
namespace {

std::atomic<uint64_t> g_next_image{1};

}  // namespace

Rect Rect::both(const Rect& o) const {
    const float l = std::max(x, o.x), t = std::max(y, o.y);
    return {l, t, std::max(0.0f, std::min(right(), o.right()) - l), std::max(0.0f, std::min(bottom(), o.bottom()) - t)};
}

Image::Image(int w, int h, std::vector<uint8_t> premultiplied) : w(w), h(h), id(g_next_image++), pixels(std::move(premultiplied)) {}

ImagePtr Image::straight(int w, int h, std::vector<uint8_t> rgba) {
    for (size_t i = 0; i + 3 < rgba.size(); i += 4)
        for (int c = 0; c < 3; c++) rgba[i + c] = (uint8_t)((rgba[i + c] * rgba[i + 3] + 127) / 255);
    return std::make_shared<Image>(w, h, std::move(rgba));
}

ImagePtr Image::smaller() const {
    static std::mutex making;
    std::lock_guard lock(making);
    if (half_ || w < 2 || h < 2 || pixels.empty()) return half_;
    const int hw = w / 2, hh = h / 2;
    std::vector<uint8_t> out((size_t)hw * hh * 4);
    for (int y = 0; y < hh; y++)
        for (int x = 0; x < hw; x++)
            for (int c = 0; c < 4; c++) {
                const uint8_t* a = &pixels[((size_t)y * 2 * w + x * 2) * 4 + c];
                const uint8_t* b = a + (size_t)w * 4;
                out[((size_t)y * hw + x) * 4 + c] = (uint8_t)((a[0] + a[4] + b[0] + b[4] + 2) / 4);
            }
    return half_ = std::make_shared<Image>(hw, hh, std::move(out));
}

void Canvas::begin(float width, float height) {
    width_ = width;
    height_ = height;
    clips_ = {{0, 0, width, height}};
    batches_.clear();
}

std::vector<Vertex>& Canvas::batch(const ImagePtr& image, const Rect& clip) {
    if (batches_.empty() || batches_.back().image != image || batches_.back().clip.x != clip.x || batches_.back().clip.y != clip.y ||
        batches_.back().clip.w != clip.w || batches_.back().clip.h != clip.h)
        batches_.push_back({image, clip, {}});
    return batches_.back().vertices;
}

void Canvas::quad(const ImagePtr& image, Rect uv, Rect to, Color top, Color bottom) {
    const Rect& clip = clips_.back();
    const Rect seen = to.both(clip);
    if (seen.w <= 0 || seen.h <= 0) return;
    const Vertex a{to.x, to.y, uv.x, uv.y, top}, b{to.right(), to.y, uv.right(), uv.y, top}, c{to.right(), to.bottom(), uv.right(), uv.bottom(), bottom},
        d{to.x, to.bottom(), uv.x, uv.bottom(), bottom};
    std::vector<Vertex>& out = batch(image, clip);
    out.insert(out.end(), {a, b, c, a, c, d});
}

void Canvas::gradient(Rect to, Color top, Color bottom) { quad(nullptr, {}, to, top, bottom); }

void Canvas::image(ImagePtr image, Rect to, Color tint) {
    if (image) this->image(image, {0, 0, (float)image->w, (float)image->h}, to, tint);
}

void Canvas::image(ImagePtr image, Rect from, Rect to, Color tint) {
    if (!image || from.w <= 0 || from.h <= 0) return;
    const float w = (float)image->w, h = (float)image->h;
    float shrink = std::min(from.w / std::max(1.0f, to.w), from.h / std::max(1.0f, to.h));
    for (; shrink >= 2; shrink /= 2) {
        ImagePtr s = image->smaller();
        if (!s) break;
        image = s;
    }
    quad(image, {from.x / w, from.y / h, from.w / w, from.h / h}, to, tint, tint);
}

void Canvas::turned(ImagePtr image, float x, float y, float w, float h, float degrees, bool mirrored, Color tint) {
    if (!image) return;
    while (image->w >= 2 * w && image->smaller()) image = image->smaller();
    const float angle = degrees * 3.14159265f / 180, cs = std::cos(angle), sn = std::sin(angle);
    std::vector<Vertex>& out = batch(image, clips_.back());
    for (const int i : {0, 1, 2, 1, 3, 2}) {
        const float u = (float)(i & 1), v = (float)(i >> 1), dx = (u - 0.5f) * w, dy = (v - 0.5f) * h;
        out.push_back({x + dx * cs - dy * sn, y + dx * sn + dy * cs, mirrored ? 1 - u : u, v, tint});
    }
}

void Canvas::nine(const NinePatch& p, Rect to, float scale, Color tint) {
    if (!p.image) return;
    const float w = (float)p.image->w, h = (float)p.image->h;
    const float left = std::round(to.x), top = std::round(to.y);
    to = {left, top, std::round(to.right()) - left, std::round(to.bottom()) - top};
    const float sx = std::min(scale, to.w / (p.left + p.right)), sy = std::min(scale, to.h / (p.top + p.bottom));
    const float fx[4] = {0, p.left, w - p.right, w}, fy[4] = {0, p.top, h - p.bottom, h};
    const float tx[4] = {to.x, std::round(to.x + p.left * sx), std::round(to.right() - p.right * sx), to.right()},
                ty[4] = {to.y, std::round(to.y + p.top * sy), std::round(to.bottom() - p.bottom * sy), to.bottom()};
    ImagePtr art = p.image;
    for (float s = scale; s <= 0.5f && art->smaller(); s *= 2) art = art->smaller();
    for (int y = 0; y < 3; y++)
        for (int x = 0; x < 3; x++)
            quad(art, {fx[x] / w, fy[y] / h, (fx[x + 1] - fx[x]) / w, (fy[y + 1] - fy[y]) / h}, {tx[x], ty[y], tx[x + 1] - tx[x], ty[y + 1] - ty[y]}, tint, tint);
}

void Canvas::round(Rect to, float radius, Color color) {
    static const ImagePtr disc = [] {
        constexpr int kSize = 128;
        std::vector<uint8_t> out((size_t)kSize * kSize * 4);
        for (int y = 0; y < kSize; y++)
            for (int x = 0; x < kSize; x++) {
                const float away = std::hypot(x + 0.5f - kSize / 2, y + 0.5f - kSize / 2);
                std::fill_n(&out[((size_t)y * kSize + x) * 4], 4, (uint8_t)std::lround(std::clamp(kSize / 2 - away, 0.0f, 1.0f) * 255));
            }
        return std::make_shared<Image>(kSize, kSize, std::move(out));
    }();
    const float half = disc->w / 2.0f, r = std::min({radius, to.w / 2, to.h / 2});
    if (r > 0) nine({disc, half, half, half, half, {}}, to, r / half, color);
}

void Canvas::polygon(const std::vector<std::pair<float, float>>& points, Color color) {
    std::vector<Vertex>& out = batch(nullptr, clips_.back());
    for (size_t i = 2; i < points.size(); i++)
        for (const auto& [x, y] : {points[0], points[i - 1], points[i]}) out.push_back({x, y, 0, 0, color});
}

void Canvas::push_clip(Rect clip) { clips_.push_back(clips_.back().both(clip)); }

void Canvas::pop_clip() { clips_.pop_back(); }

}  // namespace ui
