#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace desktop::game_sounds {

struct Wave {
    int rate = 0, channels = 0;
    float volume = 0;
    std::vector<int16_t> samples;
};

std::vector<Wave> load(const std::string& archive, const std::vector<std::string>& names);

}  // namespace desktop::game_sounds
