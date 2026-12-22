#include "aspect.h"

#include <cmath>

namespace aspect {
namespace {
constexpr float kBase = 16.0f / 9.0f;

// horizontal/vertical widening of the 16:9 view for aspect a
void factors(float a, float& kx, float& ky) {
    kx = a >= kBase ? a / kBase : 1.0f;
    ky = a >= kBase ? 1.0f : kBase / a;
}

}  // namespace

bool drc_touch(float u, float v, float pictureAspect, float& x, float& y) {
    if (!(pictureAspect > 0.1f) || std::fabs(pictureAspect / kBase - 1.0f) < 0.01f) {
        x = u;
        y = v;
        return true;
    }
    float kx, ky;
    factors(pictureAspect, kx, ky);
    x = (u - 0.5f) * kx + 0.5f;  // the 16:9 screen in the middle of the picture
    y = (v - 0.5f) * ky + 0.5f;
    return x >= 0.0f && x <= 1.0f && y >= 0.0f && y <= 1.0f;  // outside: only background there
}
}  // namespace aspect
