#pragma once
#include <cstdint>

namespace desktop::pointer {

void open();
void close();
void place(uint32_t state, bool possible);
void steer(uint32_t& buttons, float& left_x, float& left_y, float right_x, float right_y);
void finger(bool down);
void tick();
bool runs();

}  // namespace desktop::pointer
