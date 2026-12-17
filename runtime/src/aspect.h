#pragma once

namespace aspect {
enum Mode : int { kOriginal = 0, kWindow, k16x10, k21x9, k32x9, kCustom, kModes };
int mode();
void set_mode(int m);
const char* mode_name(int m);
float mode_value(int m);           // fixed aspect of a mode (0 for kWindow)
void set_window_aspect(float a);   // shape of the TV window's drawable (render thread, every present)
float requested();                 // what the setting asks for now
float on_swap(float& drc);
float game();
// The GamePad picture's shape (a second display that isn't 16:9, e.g. the AYN Thor's lower screen):
// 16:9 (0) or the display's aspect; see aspect.cpp "GamePad picture"
void set_drc_aspect(float a);
// a touch on the GamePad picture (u, v in 0..1 of the picture, whose aspect is given) -> the
// game's 16:9 touch screen in its middle
bool drc_touch(float u, float v, float pictureAspect, float& x, float& y);  // false: nothing there
}  // namespace aspect
