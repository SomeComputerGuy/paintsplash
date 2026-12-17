#include "aspect.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "runtime.h"

namespace aspect {
namespace {
constexpr float kBase = 16.0f / 9.0f;

int parse_env_mode(float& custom) {
    const char* e = getenv("PAINTSPLASH_ASPECT");
    if (!e || !*e) return kOriginal;
    if (!strcmp(e, "window") || !strcmp(e, "match")) return kWindow;
    if (!strcmp(e, "16:9")) return kOriginal;
    if (!strcmp(e, "16:10")) return k16x10;
    if (!strcmp(e, "21:9")) return k21x9;
    if (!strcmp(e, "32:9")) return k32x9;
    float a = 0;
    if (const char* c = strchr(e, ':')) a = (float)atof(e) / (float)atof(c + 1);
    else a = (float)atof(e);
    if (!(a > 0.5f && a < 8.0f)) return kOriginal;
    custom = a;
    return kCustom;
}
float g_custom = kBase;
std::atomic<int> g_mode{parse_env_mode(g_custom)};
std::atomic<float> g_window{kBase};
// aspect of the frame being built: written by the main thread at the swap, read by the threads
// that compute and record the frame
std::atomic<float> g_game{kBase};
// the GamePad picture's: requested (Java, the second display's shape) and latched for the frame
std::atomic<float> g_drc_requested{kBase}, g_drc_game{kBase};

float clamp_aspect(float a) { return std::fmin(std::fmax(a, 1.0f), 4.0f); }

// horizontal/vertical widening of the 16:9 view for aspect a
void factors(float a, float& kx, float& ky) {
    kx = a >= kBase ? a / kBase : 1.0f;
    ky = a >= kBase ? 1.0f : kBase / a;
}

bool same(float a, float b) { return std::fabs(a - b) <= 1e-4f * std::fmax(1.0f, std::fabs(a)); }

}  // namespace

const char* mode_name(int m) {
    static const char* n[kModes] = {"16:9 (original)", "Match window", "16:10", "21:9", "32:9", "custom"};
    return m >= 0 && m < kModes ? n[m] : "?";
}
float mode_value(int m) {
    switch (m) {
    case kOriginal: return kBase;
    case k16x10: return 16.0f / 10.0f;
    case k21x9: return 64.0f / 27.0f;  // 2560x1080 / 3440x1440-class monitors sold as 21:9
    case k32x9: return 32.0f / 9.0f;
    case kCustom: return g_custom;
    default: return 0;
    }
}
int mode() { return g_mode.load(std::memory_order_relaxed); }
void set_mode(int m) {
    if (m < 0 || m >= kModes) return;
    g_mode = m;
    LOG("[aspect] %s", mode_name(m));
}
void set_window_aspect(float a) {
    if (!(a > 0.1f && a < 20.0f)) return;
    // window resizes are continuous; steps of 0.5% keep render targets from being remade every frame
    float q = std::round(a * 200.0f) / 200.0f;
    if (std::fabs(q - kBase) < 0.006f) q = kBase;  // a 16:9 window (rounded pixel sizes) is 16:9
    g_window.store(q, std::memory_order_relaxed);
}
float requested() {
    int m = mode();
    return clamp_aspect(m == kWindow ? g_window.load(std::memory_order_relaxed) : mode_value(m));
}
float game() { return g_game; }

float on_swap(float& drc) {
    static uint64_t swaps = 0;
    static std::vector<std::pair<uint64_t, float>> at = [] {
        std::vector<std::pair<uint64_t, float>> v;
        if (const char* e = getenv("PAINTSPLASH_ASPECT_AT"))
            for (char* p = (char*)e; *p;) {
                uint64_t f = strtoull(p, &p, 10);
                if (*p++ != ':') break;
                v.push_back({f, (float)strtod(p, &p)});
                while (*p == ',') p++;
            }
        return v;
    }();
    swaps++;
    for (auto& [f, v] : at)
        if (f == swaps) {
            if (v == 0) set_mode(kWindow);
            else if (same(v, kBase)) set_mode(kOriginal);
            else { g_custom = v; set_mode(kCustom); }
        }
    float d = g_drc_requested.load(std::memory_order_relaxed);
    drc = g_drc_game.load();  // render targets one swap later, as for the TV
    if (!same(d, drc)) LOG("[aspect] GamePad picture aspect %.4f from swap %llu", d, (unsigned long long)swaps);
    g_drc_game = d;
    float a = requested();
    bool changed = !same(a, g_game);
    // the GPU work of the frame being submitted now was built with the camera of the previous
    // frame (the painter draws the previous pass's lists): render targets follow one swap later
    float render = g_game.load();
    g_game = a;
    if (changed) LOG("[aspect] game aspect %.4f from swap %llu", a, (unsigned long long)swaps);
    return render;
}

}  // namespace aspect

namespace aspect {
void set_drc_aspect(float a) {
    if (!(a > 0.1f && a < 20.0f)) a = kBase;
    float q = std::round(a * 200.0f) / 200.0f;  // as set_window_aspect
    if (std::fabs(q - kBase) < 0.006f) q = kBase;
    // portrait displays too (the screen stays centred; the TV's limit is 1:1)
    g_drc_requested.store(std::fmin(std::fmax(q, 0.5f), 4.0f), std::memory_order_relaxed);
}

bool drc_touch(float u, float v, float pictureAspect, float& x, float& y) {
    if (!(pictureAspect > 0.1f) || std::fabs(pictureAspect / kBase - 1.0f) < 0.01f) {
        x = u;
        y = v;
        return true;
    }
    float kx, ky;
    factors(pictureAspect, kx, ky);
    x = (u - 0.5f) * kx + 0.5f;  // the 16:9 screen in the middle of the picture
    y = (v - 0.5f) * ky + 0.5f;
    return x >= 0.0f && x <= 1.0f && y >= 0.0f && y <= 1.0f;  // outside: only background there
}
}  // namespace aspect
