#pragma once
#include <algorithm>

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

void on_swap();
bool blank(char scene);
bool drawn(char scene);
float lift();
int state();
bool unseen();
}
