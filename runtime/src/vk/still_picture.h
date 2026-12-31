// While the game stands still, the picture it drew last is drawn again and again to see how long that takes (best_settings.cpp).
#pragma once
#include <cstdint>
#include <vector>

namespace still_picture {

struct Times {
    std::vector<float> ms;  // from the end of one picture to the end of the next, drawn without a pause
    double gpuMs = 0;       // the graphics chip's own work in them, 0 when it has no clock
    bool whole = true;      // no draw was left out because its shader is still being made
    uint64_t bytes = 0;     // of the pictures that follow the resolution, at `scale`
    float scale = 1;
};

// from any other thread, only while the game stands still; every begin() that succeeds needs an end()
enum class Begun { No, Yes, NoMemory };
Begun begin();
Times draw_for(int ms);
void end();

// render thread
bool on();
void serve(uint32_t what, uint32_t ms, void (*draw)());
void gpu_interval(double startNs, double endNs);

}  // namespace still_picture
