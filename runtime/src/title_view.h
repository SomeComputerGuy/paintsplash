#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

struct Cpu;

namespace title_view {
struct View {
    float wide = 1, up = 1, down = 1;
    bool on() const { return wide > 1 || up + down > 2; }
    float lift() const { return (down - up) / 4; }
};

inline View view(float w, float h) {
    constexpr float kUpMost = 1.44f, kMost = 2.0f;
    View v;
    const float k = w * 9 / (h * 16);
    if (k > 1.01f && k <= kMost) v.wide = k;
    if (k < 0.99f && k >= 1 / kMost) {
        v.up = std::min(1 / k, kUpMost);
        v.down = 2 / k - v.up;
    }
    return v;
}

inline View scene(const View& v) {
    constexpr float kSky = 1.18f;
    if (v.wide <= kSky) return v;
    const float k = kSky / v.wide;
    return {kSky, v.up * k, v.down * k};
}

inline View whole_rows(const View& v) {
    auto part = [](float side, float half) { return 1 + std::round((side - 1) * half / 4) * 4 / half; };
    return {part(v.wide, 640), part(v.up, 360), part(v.down, 360)};
}

void put_back(Cpu* c);
void on_swap();
bool blank(char scene);
bool drawn(char scene);
bool once();
void set_once(bool on);
float lift();
float icon_up();
int state();
bool unseen();
float taller();
float wider();
bool shaped();
bool cut_in_picture(uint32_t camera);  // Off-TV Play: the camera draws into a taller TV picture
}
