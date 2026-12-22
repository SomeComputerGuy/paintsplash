#pragma once
#include <cstdint>

#include "drc_start.h"

namespace drc_shown {
struct View {
    float screen = -1;
    uint32_t veil = drc_start::kBlack;
};

void drawn(uint64_t frame, View v);
View at(uint64_t finished);
}
