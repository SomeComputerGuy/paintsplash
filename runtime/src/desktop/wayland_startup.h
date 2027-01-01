#pragma once

namespace desktop::wayland_startup {
// on a Wayland desktop SDL may choose X11, where no window has HDR
void choose_driver(bool hdr);  // before SDL_Init
bool hdr_after_restart();
void configure();
bool has_fifo();  // wp_fifo_manager_v1 that can be relied on, once configured
}
