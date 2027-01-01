#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace game_archive {
using Bytes = std::vector<uint8_t>;

bool read_file(const std::string& path, Bytes& out);
inline uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
inline uint16_t be16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }
}  // namespace game_archive
