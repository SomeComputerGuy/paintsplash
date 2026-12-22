#pragma once
#include <cstdint>

namespace settings_button {
struct Seen {
    char scene = 0;
    uint32_t map = 0, state = 0;
    bool otherCamera = false;
};

class Rule {
public:
    bool step(const Seen& s, double now);

private:
    char scene_ = 0;
    bool on_ = false;
    double since_ = -1;
};

char scene();
bool on_swap(uint32_t state);
}
