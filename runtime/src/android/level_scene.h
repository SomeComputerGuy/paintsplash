#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace level_scene {
std::vector<std::string> layers(const std::string& gameDir, const std::string& level);
bool texture(const std::string& gameDir, const std::string& layer, bool torn, uint32_t& w, uint32_t& h, std::vector<uint8_t>& rgba);
}
