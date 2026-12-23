#pragma once

#include <cstdint>

#include "card_layout.h"

namespace drc_lists {

void place(uint32_t layout, uint32_t model, uint32_t matrix, card_layout::Scale part);
void pose(uint32_t model);
bool shown();
bool open();

}
