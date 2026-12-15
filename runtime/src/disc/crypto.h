#pragma once
#include <cstddef>
#include <cstdint>

namespace disc {

void sha1(const uint8_t* data, size_t n, uint8_t out[20]);

}  // namespace disc
