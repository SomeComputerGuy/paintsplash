#pragma once
#include <cstdint>

#include "card_layout.h"

namespace drc_shapes {

uint32_t reserve(uint32_t from);

void fit(uint32_t model, card_layout::Scale part, card_layout::Scale backdrop);
const char* name(uint32_t model);
void fit_shade(uint32_t model, card_layout::Scale window);
void fit_page(uint32_t model, int page, card_layout::Gaps gaps, card_layout::Scale part);

}
