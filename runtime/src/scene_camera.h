#pragma once

namespace scene_camera {
struct View {
    float axes[9], eye[3];
    float distance;
    float tanX, tanY, znear, zfar;
    float mario[3], marioTurn, marioHere;
};
bool read(View& v);
}
