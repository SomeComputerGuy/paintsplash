#pragma once
#include <array>
#include <cstdint>

struct Cpu;

namespace cut_top {
constexpr uint32_t kBefore = 1, kSheet = 2, kTop = 4, kFull = 8;

struct Seen {
    bool cutout = false, one = false;
    uint32_t step = 0, phase = 0;
    float photo = 0, white = 0;
};

struct Now {
    uint32_t parts = 0;
    std::array<float, 2> missing{};
    float white = 0;
};

Now now(const Seen& s, bool wanted, bool extend);
void want(bool on);
void on_swap(Cpu* c);
const Now& next();
uint32_t veil(uint32_t other);
extern const char* const kPatch;
}
