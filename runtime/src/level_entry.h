#pragma once
#include <cstdint>

struct Cpu;

namespace level_entry {
struct Part {
    const char* name = "";
    float frame = 0, frames = 0, x = 0, y = 0;
};

constexpr float kNone = 2;

struct State {
    uint32_t level = 0;
    float circle = kNone, fold = 0, tear = 0, travel = 0;
    bool shown = false;
    float paper = 1;
};

void add(State& s, const Part& p);
class Travel {
public:
    float step(bool shown, float frame);

private:
    float last_ = 0, step_ = 0, sum_ = 0;
};

bool fits(float w, float h);
void on_swap(Cpu* c);
const State& next();
}
