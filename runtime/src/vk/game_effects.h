#pragma once
#include <cstdint>

namespace game_effects {

enum Effect : uint8_t { NONE, BLOOM_EXTRACT };

inline Effect of_pixel_program(uint64_t hash) {
    switch (hash) {
    case 0x3b2cd73208b393f1ull: return BLOOM_EXTRACT;
    default: return NONE;
    }
}

inline void scale_bloom(float* extractParams, int percent) {
    if (percent != 100) extractParams[1] *= percent / 100.0f;
}

}
