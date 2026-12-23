#include <SDL3/SDL.h>

#include <atomic>

#include "../vk/vk_vsync.h"

namespace gfx::refresh_clock {
namespace {
std::atomic<int64_t> g_shown{0}, g_period{0};
std::atomic<bool> g_wanted{false};
}

void want(bool on) {
    if (g_wanted.exchange(on) == on || !on) return;
    g_shown = 0;
    const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetPrimaryDisplay());
    g_period = mode && mode->refresh_rate > 0 ? (int64_t)(1e9 / mode->refresh_rate) : 0;
}

bool read(Clock& out) {
    out.at = g_shown;
    out.period = g_period;
    out.lead = out.period + 3'000'000;
    return out.at > 0 && out.period >= 2'000'000;
}

void shown_at(int64_t ns) {
    if (ns > 0) g_shown = ns;
}

}  // namespace gfx::refresh_clock
