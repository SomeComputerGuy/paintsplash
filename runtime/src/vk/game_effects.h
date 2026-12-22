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

struct ShadowMaps {
    static constexpr uint32_t kNearUnit = 10, kFarUnit = 11, kSize = 1024, kFloat32 = 0xE;
    uint32_t nearMap = 0, farMap = 0;
    uint64_t nearDrawnFrame = ~0ull;

    static bool is_map(const uint32_t* texture) {
        return texture[2] && ((texture[0] >> 19) & 0x1FFF) + 1 == kSize && (texture[1] & 0x1FFF) + 1 == kSize &&
               ((texture[1] >> 26) & 0x3F) == kFloat32;
    }
    void learn(const uint32_t* nearTexture, const uint32_t* farTexture) {
        if (!is_map(nearTexture) || !is_map(farTexture) || nearTexture[2] == farTexture[2]) return;
        nearMap = nearTexture[2] << 8;
        farMap = farTexture[2] << 8;
    }
    bool skip_target(uint32_t target, uint64_t frame) {
        if (!target) return false;
        if (target == nearMap) nearDrawnFrame = frame;
        return target == farMap && nearDrawnFrame == frame;
    }
};

}
