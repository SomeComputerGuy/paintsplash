#pragma once
#include <cstdint>
#include <vector>

#include "canvas.h"

namespace ui {

struct Hull {
    float x[3], y[3];
};
using Shape = std::vector<Hull>;

struct Mask {
    int x = 0, y = 0, w = 0, h = 0;
    std::vector<uint8_t> cover;
    uint8_t at(int px, int py) const { return px < x || py < y || px >= x + w || py >= y + h ? 0 : cover[(size_t)(py - y) * w + (px - x)]; }
};

class Raster {
public:
    Raster(int w, int h);
    explicit Raster(const Image& from);
    int w() const { return w_; }
    int h() const { return h_; }
    uint8_t* at(int x, int y) { return &pixels_[((size_t)y * w_ + x) * 4]; }
    const uint8_t* at(int x, int y) const { return &pixels_[((size_t)y * w_ + x) * 4]; }
    ImagePtr take() { return std::make_shared<Image>(w_, h_, std::move(pixels_)); }
    ImagePtr cut(int x, int y, int w, int h) const;

    Mask mask(const Shape& shape, float grow = 0, float down = 0) const;
    void clip(Mask to, bool outside = false) { clips_.push_back({std::move(to), outside}); }
    void unclip() { clips_.pop_back(); }

    void fill(const Mask& mask, uint32_t rgb, float alpha = 1);
    void shadow(const Mask& mask, float dx, float dy, float blur, Color color);
    void tile(const Image& from, Rect source, Rect to, Rect inside, bool mirror_x, bool mirror_y);
    void turned(const Image& from, float x, float y, float w, float h, float degrees, float alpha = 1, const uint32_t* only = nullptr);
    void image(const Image& from, float x, float y, float w, float h, float alpha = 1, const uint32_t* only = nullptr) {
        turned(from, x + w / 2, y + h / 2, w, h, 0, alpha, only);
    }

private:
    struct Clip {
        Mask mask;
        bool outside;
    };
    uint8_t seen(int x, int y) const;

    int w_, h_;
    std::vector<uint8_t> pixels_;
    std::vector<Clip> clips_;
};

Rect solid(const Image& image, int least);
Rect solid(const Raster& image, int least);  // nothing solid: an empty rectangle
ImagePtr trimmed(const ImagePtr& image);
ImagePtr rimmed(const ImagePtr& image, float edge);
ImagePtr shaded(const ImagePtr& image, const float (&matrix)[12]);

}  // namespace ui
