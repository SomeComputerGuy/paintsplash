#pragma once

#include <cstdint>

#include "card_layout.h"

struct Cpu;

namespace drc_talk {

void on_swap(card_layout::Scale part);
void place_bubble(Cpu* c);
// A window or a part of the page in the scene of the speech has its shape from its own matrix, not from the camera: this takes the camera's share back.
void undo_camera(uint32_t model, card_layout::Scale& size, card_layout::Point& at);
void fit_touch(uint32_t model);

}
