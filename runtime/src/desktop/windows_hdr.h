#pragma once

namespace desktop::windows_hdr {
// Whether the monitor a window is on shows HDR now, and how bright Windows shows white on it (cd/m2). SDL 3.4.22 does not ask again
// when a window goes to another monitor or the brightness of normal content is changed. `peak`: the brightest the monitor can show.
// What cannot be read keeps its value.
void read(void* window, bool second, bool& on, float& white, float& peak);
}
