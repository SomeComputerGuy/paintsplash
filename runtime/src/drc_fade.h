#pragma once
#include <cstdint>

namespace drc_fade {
enum Kind : uint32_t { kOut, kIn, kHeld };

struct Seen {
    bool any = false, colour = false;
    uint32_t kind = kIn, frame = 0, frames = 1, rgb = 0;
    bool film = false;
};

class Fade {
public:
    uint32_t step(const Seen& s);

private:
    float dark_ = 0;
    uint32_t rgb_ = 0;
};

void on_swap(char scene);
uint32_t next();
}
