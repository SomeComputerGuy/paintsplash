#pragma once
#include <cstdint>
#include <vector>

// With one display the game writes the next picture's values into these blocks (cameras, bones) while the picture before is still being
// drawn: they are copied when the game hands a picture over.
namespace shadow_blocks {
std::vector<uint32_t> at_hand_over();
void given(const uint32_t* words, uint32_t count);
const uint8_t* read(uint32_t addr, uint32_t size);
const uint8_t* read_moving(uint32_t addr, uint32_t size);
void picture_over();
}
