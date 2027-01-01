#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace lz11 {
std::string patch();
bool decode(const uint8_t* in, size_t in_size, size_t out_size, std::vector<uint8_t>& out);
}
