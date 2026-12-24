#pragma once
#include <cstddef>
#include <cstdint>
#include "input.h"

struct Cpu;

namespace menu_pad {
enum Dir { kNone, kLeft, kRight, kUp, kDown };

struct Box {
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    float x() const { return (x0 + x1) / 2; }
    float y() const { return (y0 + y1) / 2; }
};

int next(const Box* boxes, size_t n, const Box& from, Dir dir);
Dir direction(uint32_t buttons, float x, float y, Dir last);

struct Repeat {
    static constexpr int kFirst = 10, kNext = 4;
    Dir last = kNone;
    int wait = 0;
    Dir step(Dir now);
};

struct Shown {
    bool on = false;
    Box box;
    float held = 0;
};

void read(Cpu* c, input::PadState& pad);
bool buttons_used();
void move_frame(uint32_t panel);
void put_frame_back(uint32_t panel);
void set_listener(void (*changed)(const Shown& shown));
}
