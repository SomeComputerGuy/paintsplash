#pragma once
#include <cstdint>

namespace scene_camera {
struct Drop {
    uint32_t id;
    float at[3], size;
};
struct View {
    float axes[9], eye[3];
    float distance;
    float tanX, tanY, znear, zfar;
    float mario[3], marioTurn, marioHere;
    uint32_t drops;
    Drop drop[16];
};
bool read(View& v);
}
