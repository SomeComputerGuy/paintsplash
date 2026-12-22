#pragma once

namespace aspect {
// a touch on the GamePad picture (u, v in 0..1 of the picture, whose aspect is given) -> the
// game's 16:9 touch screen in its middle
bool drc_touch(float u, float v, float pictureAspect, float& x, float& y);  // false: nothing there
}  // namespace aspect
