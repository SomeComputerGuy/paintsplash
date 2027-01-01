// Shared Wii U GamePad input latch fed by the desktop and Android host frontends.
#include "input.h"

#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <vector>

#include "host_ui.h"
#include "runtime.h"

namespace gfx { extern uint64_t current_frame(); }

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
    static const bool log = getenv("PAINTSPLASH_TOUCH_LOG") != nullptr;
    if (log && down != g_touch) LOG("[touch] GamePad %s at %.3f %.3f", down ? "down" : "up", x, y);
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

struct Press { uint64_t from, to; uint32_t bits; };
static std::vector<Press> scripted() {
    std::vector<Press> v;
    if (const char* e = getenv("PAINTSPLASH_PRESS")) {
        unsigned long long a, b; unsigned bits; int n;
        while (sscanf(e, "%llu-%llu:%x%n", &a, &b, &bits, &n) == 3) {
            v.push_back({a, b, bits});
            e += n;
            if (*e != ',') break;
            e++;
        }
    }
    return v;
}

PadState read() {
    static const std::vector<Press> script = scripted();
    std::unique_lock<std::mutex> lk(g_mu);
    PadState s = g_pad;
    s.buttons |= g_latched;
    g_latched = 0;
    if (!script.empty()) {
        uint64_t frame = gfx::current_frame();
        for (const auto& p : script)
            if (frame >= p.from && frame <= p.to) s.buttons |= p.bits;
    }
    s.touch = g_touch || g_touch_latched;
    g_touch_latched = false;
    s.tx = g_tx;
    s.ty = g_ty;
    lk.unlock();
    return s;
}

bool held(uint32_t bits) {
    std::lock_guard<std::mutex> lk(g_mu);
    return (g_pad.buttons & bits) != 0;
}

}  // namespace input
