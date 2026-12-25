#include <atomic>

#include "../vk/native_window.h"
#include "../vk/vk_vsync.h"

namespace gfx::refresh_clock {
namespace {
std::atomic<int64_t> g_shown{0};
std::atomic<bool> g_wanted{false};
}

void want(bool on) {
    if (g_wanted.exchange(on) != on && on) g_shown = 0;
}

bool read(Clock& out) {
    out.at = g_shown;
    out.period = (int64_t)(1e9 / native_window::display_rate());
    out.lead = out.period + 3'000'000;
    return out.at > 0 && out.period >= 2'000'000;
}

void shown_at(int64_t ns) {
    if (ns > 0) g_shown = ns;
}

void took(int64_t) {}

}  // namespace gfx::refresh_clock
