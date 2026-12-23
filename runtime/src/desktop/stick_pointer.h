#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace desktop {

class StickPointer {
public:
    using Point = std::array<float, 2>;
    using Line = std::vector<float>;

    Point at{0.5f, 0.5f};
    bool visible = false, down = false, line = false, pad = false, shows_start = false;

    static bool moves(float x, float y);
    void set_line(bool on, std::optional<Point> start);
    void home(std::optional<Point> start, Line ahead, Line back);
    void step(uint64_t now, float x, float y, bool finger, bool walking);
    bool steers(bool pushed) { return steering_ = line || (steering_ && pushed); }
    void hide() { visible = down = pressed_ = false; }
    bool runs() const { return visible || starts_ || (line && shows_start); }
    uint32_t buttons(uint32_t bits);

private:
    bool begins(float x, float y);
    void cut(float left, float x, float y);
    void follow();
    void move(float step, float x, float y);
    float speed(uint64_t now, float x, float y);

    bool finger_was_ = false, swallow_ = false, over_ = false, starts_ = false, steering_ = false, pressed_ = false;
    float pad_x_ = 0, pad_y_ = 0, gone_ = 0;
    std::optional<Point> home_, start_;
    Line way_, ways_[2];
    uint64_t last_ = 0, used_ = 0, pad_since_ = 0, settled_ = 0;
};

}  // namespace desktop
