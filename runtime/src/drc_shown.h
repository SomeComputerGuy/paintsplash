#pragma once
#include <cstdint>

#include "drc_start.h"
#include "level_entry.h"

namespace drc_shown {
struct View {
    float screen = -1;
    uint32_t veil = drc_start::kBlack;
    level_entry::State entry;
    uint32_t cut = 0;
};

void drawn(uint64_t frame, View v);
View at(uint64_t finished);
uint32_t covered();
}
