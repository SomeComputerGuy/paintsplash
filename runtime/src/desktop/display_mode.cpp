#include "display_mode.h"

#include <cmath>
#include <cstdlib>
#include <memory>
#include <tuple>

#include "lossless.h"
#include "native_rate.h"
#include "options.h"

namespace desktop::display_mode {
namespace {

struct Listed {
    std::unique_ptr<SDL_DisplayMode*, decltype(&SDL_free)> all;
    int count = 0;
    explicit Listed(SDL_DisplayID display) : all(nullptr, SDL_free) { all.reset(SDL_GetFullscreenDisplayModes(display, &count)); }
    SDL_DisplayMode** begin() const { return all.get(); }
    SDL_DisplayMode** end() const { return all.get() + (all ? count : 0); }
};

int pixels(int points, const SDL_DisplayMode& m) { return (int)std::lround(points * (m.pixel_density > 0 ? m.pixel_density : 1)); }
int64_t area(const SDL_DisplayMode& m) { return (int64_t)pixels(m.w, m) * pixels(m.h, m); }
bool shaped(const SDL_DisplayMode& m, float shape) { return std::fabs((float)m.w / (float)m.h / shape - 1) < 0.01f; }

}  // namespace

float rate(const SDL_DisplayMode* mode) { return mode && mode->refresh_rate > 0 ? mode->refresh_rate : 60; }

bool same(const SDL_DisplayMode* a, const SDL_DisplayMode* b) {
    if (!a || !b) return a == b;
    return a->displayID == b->displayID && a->w == b->w && a->h == b->h && a->pixel_density == b->pixel_density && a->refresh_rate == b->refresh_rate;
}

std::vector<float> rates(const SDL_DisplayMode& mode) {
    std::vector<float> out{rate(SDL_GetDesktopDisplayMode(mode.displayID))};
    for (const SDL_DisplayMode* m : Listed(mode.displayID))
        if (m->w == mode.w && m->h == mode.h && m->pixel_density == mode.pixel_density) out.push_back(rate(m));
    return out;
}

std::optional<SDL_DisplayMode> wanted(SDL_DisplayID display) {
    const int scale = options::number("res_scale", 0);  // 0: as large as the display
    const SDL_DisplayMode* desktop = SDL_GetDesktopDisplayMode(display);
    if (!options::number("match_display", 0) || scale <= 0 || !desktop || desktop->w <= 0 || desktop->h <= 0) return {};
    const int width = 1280 * scale / 100, height = 720 * scale / 100;
    const float hz = rate(desktop);
    const int asked = options::number("frame_rate", 0), possible = lossless::chosen(hz);

    const Listed all(display);
    const auto best_of = [&](float shape) {
        std::optional<SDL_DisplayMode> best;
        // smallest first, then the chosen frame rate, then a rate its pictures divide evenly, then the one nearest to the desktop's
        std::tuple<int64_t, bool, bool, float> best_rank;
        for (const SDL_DisplayMode* m : all) {
            if (!shaped(*m, shape) || pixels(m->w, *m) < width || pixels(m->h, *m) < height || area(*m) >= area(*desktop)) continue;
            const int now = lossless::chosen(rate(m));
            if (now != asked && now != possible) continue;
            const std::tuple rank{area(*m), now != asked, !native_rate::even(lossless::pictures(now), rate(m)), std::fabs(rate(m) - hz)};
            if (best && rank >= best_rank) continue;
            best = *m;
            best_rank = rank;
        }
        return best;
    };
    // graphics drivers may stretch another shape over the whole display; and a picture as wide or tall as the display needs the display's own
    const auto best = best_of((float)desktop->w / (float)desktop->h);
    return best || options::number("tv_aspect", 0) ? best : best_of(16 / 9.0f);
}

}  // namespace desktop::display_mode
