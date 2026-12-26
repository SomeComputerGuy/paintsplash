#pragma once
#include <cstdint>
#include <vector>

namespace letters {
void enlarge(const uint8_t* in, int w, int h, uint8_t* out, bool crisp);
void enlarge_picture(const uint8_t* rgba, int w, int h, uint8_t* out);
std::vector<uint8_t> packed(const std::vector<uint8_t>* planes, int count, int w, int h);
}
