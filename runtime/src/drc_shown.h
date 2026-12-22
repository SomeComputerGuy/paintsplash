#pragma once
#include <cstdint>

namespace drc_shown {
struct View {
    float screen = -1;
    uint32_t veil = 0;
};

void drawn(uint64_t frame, View v);
View at(uint64_t finished);
}
