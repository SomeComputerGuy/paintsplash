#pragma once

#include "card_layout.h"

struct Cpu;

namespace drc_talk {

void on_swap(card_layout::Scale part);
void place_bubble(Cpu* c);

}
