#pragma once
#include <cstdint>
#include <vector>

namespace letters {
void enlarge(const uint8_t* in, int w, int h, uint8_t* out, bool crisp);
void enlarge_picture(const uint8_t* rgba, int w, int h, uint8_t* out);
std::vector<uint8_t> three_times(const uint8_t* srgba, int w, int h);  // a linear filter reads the same from it as from the original
std::vector<uint8_t> packed(const std::vector<uint8_t>* planes, int count, int w, int h);
}
