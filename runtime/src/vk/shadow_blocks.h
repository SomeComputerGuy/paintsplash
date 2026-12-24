#pragma once
#include <cstdint>
#include <vector>

namespace shadow_blocks {
std::vector<uint32_t> at_hand_over();
void given(const uint32_t* words, uint32_t count);
const uint8_t* read(uint32_t addr, uint32_t size);
const uint8_t* read_for_map(uint32_t addr, uint32_t size);
void picture_over();
}
