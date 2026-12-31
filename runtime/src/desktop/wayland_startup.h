#pragma once

namespace desktop::wayland_startup {
// on a Wayland desktop SDL may choose X11, where no window has HDR
void choose_driver(bool hdr);  // before SDL_Init
bool hdr_after_restart();
void configure();
}
