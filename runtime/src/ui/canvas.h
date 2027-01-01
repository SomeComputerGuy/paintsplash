#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace ui {

using Color = uint32_t;
constexpr Color kWhite = 0xFFFFFFFF;

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    float right() const { return x + w; }
    float bottom() const { return y + h; }
    float cx() const { return x + w / 2; }
    float cy() const { return y + h / 2; }
    bool contains(float px, float py) const { return px >= x && px < right() && py >= y && py < bottom(); }
    Rect inset(float dx, float dy) const { return {x + dx, y + dy, w - 2 * dx, h - 2 * dy}; }
    Rect both(const Rect& o) const;
};

struct Image;
using ImagePtr = std::shared_ptr<const Image>;

struct Image {
    Image(int w, int h, std::vector<uint8_t> premultiplied);
    static ImagePtr straight(int w, int h, std::vector<uint8_t> rgba);
    ImagePtr smaller() const;
    const int w, h;
    const uint64_t id;
    mutable std::vector<uint8_t> pixels;
    mutable bool once = false;  // only for showing: a painter with a copy of its own may empty `pixels`

private:
    mutable ImagePtr half_;
};

struct Vertex {
    float x, y, u, v;
    Color color;
};

struct Batch {
    ImagePtr image;
    Rect clip;
    std::vector<Vertex> vertices;
};

struct NinePatch {
    ImagePtr image;
    float left = 0, top = 0, right = 0, bottom = 0;
    Rect content;
};

class Canvas {
public:
    void begin(float width, float height);
    float width() const { return width_; }
    float height() const { return height_; }
    const std::vector<Batch>& batches() const { return batches_; }

    void fill(Rect to, Color color) { gradient(to, color, color); }
    void gradient(Rect to, Color top, Color bottom);
    void image(ImagePtr image, Rect to, Color tint = kWhite);
    void image(ImagePtr image, Rect from, Rect to, Color tint = kWhite);
    void turned(ImagePtr image, float x, float y, float w, float h, float degrees, bool mirrored, Color tint = kWhite);
    void nine(const NinePatch& patch, Rect to, float scale, Color tint = kWhite);
    void round(Rect to, float radius, Color color);
    void polygon(const std::vector<std::pair<float, float>>& points, Color color);
    void push_clip(Rect clip);
    void pop_clip();

private:
    std::vector<Vertex>& batch(const ImagePtr& image, const Rect& clip);
    void quad(const ImagePtr& image, Rect uv, Rect to, Color top, Color bottom);

    float width_ = 0, height_ = 0;
    std::vector<Rect> clips_;
    std::vector<Batch> batches_;
};

class Painter {
public:
    virtual ~Painter() = default;
    virtual void paint(const Canvas& canvas) = 0;
};

}  // namespace ui
