#pragma once
#include <cstdint>

namespace game_effects {

enum Effect : uint8_t { NONE, BLOOM_EXTRACT, DEPTH_OF_FIELD, EDGE_SMOOTHING, GLOW_BLUR, DARK_CORNERS, CONTACT_SHADOW, TONE_CURVE, CONTRAST };

inline Effect of_pixel_program(uint64_t hash) {
    switch (hash) {
    case 0x3b2cd73208b393f1ull: return BLOOM_EXTRACT;
    case 0x8bae9daf090fcf6aull:
    case 0x271f5309a1cdc21cull:
    case 0x8feaab31ab76f6f6ull:
    case 0x6761ba32e61254c9ull:
    case 0x2571c708a5a3b8a9ull: return DEPTH_OF_FIELD;
    case 0xb4ad3f6c36f5b964ull: return EDGE_SMOOTHING;
    case 0x0daca65844c8a09full: return GLOW_BLUR;
    case 0x46fa25e30cb7a300ull: return DARK_CORNERS;
    case 0xd59ab6be04f9d8c5ull: return CONTACT_SHADOW;
    case 0xedf675947edb339bull: return TONE_CURVE;
    case 0x3256d898cf9e54f2ull: return CONTRAST;
    default: return NONE;
    }
}

inline void scale_bloom(float* extractParams, int percent) {
    if (percent != 100) extractParams[1] *= percent / 100.0f;
}

inline void scale_texel_steps(float* params, Effect effect, float x, float y) {
    const int at = effect == GLOW_BLUR ? 2 : 0;
    params[at] /= x;
    params[at + 1] /= y;
}

inline bool rewrites_own_picture(uint32_t targetBase, const uint32_t* texture) {
    return texture[2] && (targetBase & ~0xFFu) == texture[2] << 8;
}

struct ShadowMaps {
    static constexpr uint32_t kNearUnit = 10, kFarUnit = 11, kSunBlock = 8, kSize = 1024, kFloat32 = 0xE;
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
    bool skip_target(uint32_t target, uint64_t frame, bool keepNear) {
        if (!target) return false;
        if (target == nearMap) {
            nearDrawnFrame = frame;
            return !keepNear;
        }
        return target == farMap && nearDrawnFrame == frame;
    }
};

}
