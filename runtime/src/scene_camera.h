#pragma once
#include <cstdint>

namespace scene_camera {
struct View {
    float axes[9], eye[3];
    float distance;
    float tanX, tanY, znear, zfar;
};
bool read(View& v);
}
