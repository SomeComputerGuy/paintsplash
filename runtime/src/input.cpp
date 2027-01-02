// Shared Wii U GamePad input latch fed by the desktop and Android host frontends.
#include "input.h"

#include <mutex>

#include "host_ui.h"
#include "runtime.h"

namespace input {

static std::mutex g_mu;
static PadState g_pad;
static bool g_touch;
static float g_tx, g_ty;
// Latches presses and touches that started since the game last polled the pad so a tap shorter
// than the game's 33 ms polling interval is still seen once.
static uint32_t g_latched;
static bool g_touch_latched;

void set_touch(bool down, float x, float y) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (down && !g_touch) g_touch_latched = true;
    g_touch = down;
    g_tx = x;
    g_ty = y;
}

void set_pad(uint32_t buttons, float lx, float ly, float rx, float ry) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_latched |= buttons & ~g_pad.buttons;
    g_pad.buttons = buttons;
    g_pad.lx = lx;
    g_pad.ly = ly;
    g_pad.rx = rx;
    g_pad.ry = ry;
}

void rumble(const uint8_t* pattern, int bits) { host::rumble(pattern, bits); }

PadState read() {
    std::unique_lock<std::mutex> lk(g_mu);
    PadState s = g_pad;
    s.buttons |= g_latched;
    g_latched = 0;
    s.touch = g_touch || g_touch_latched;
    g_touch_latched = false;
    s.tx = g_tx;
    s.ty = g_ty;
    lk.unlock();
    return s;
}

PadState now() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_pad;
}

bool held(uint32_t bits) {
    std::lock_guard<std::mutex> lk(g_mu);
    return (g_pad.buttons & bits) != 0;
}

}  // namespace input
