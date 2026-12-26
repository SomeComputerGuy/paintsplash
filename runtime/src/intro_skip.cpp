#include "intro_skip.h"

#include <atomic>

#include "fast_scene.h"
#include "release.h"
#include "runtime.h"

extern "C" void imp_snd_core_AXSetVoiceVeDelta(Cpu* c);

namespace intro_skip {
const char* const kPatch = R"ASM([ColorSplashUSv0]
moduleMatches = 0x7467d6cf
0x024430E4 = bla import.paintsplash.IntroFilm
0x02443150 = bla import.paintsplash.IntroFilmKey
[ColorSplashEUv0]
moduleMatches = 0xca6b9a52
0x024431C0 = bla import.paintsplash.IntroFilm
0x0244322C = bla import.paintsplash.IntroFilmKey
)ASM";

namespace {
constexpr uint32_t kFilm = 64, kNextPlace = 68, kEnds = 3, kLoads = 1, kLoaded = 4;
constexpr uint32_t kPlayer = 76, kSound = 48, kVoices[] = {44, 48}, kFade = -0x8000 / (3 * 96) - 1;
const release::Code kPlay{0x024433BC};
std::atomic<bool> g_on{false};
bool g_ends = false, g_fades = false;
}

void enable(bool on) { g_on = on; }

HLE(paintsplash, IntroFilm) {
    const uint32_t scene = c->r[3];
    g_ends = g_fades = false;
    if (!g_on) {
        guest_call(c, kPlay, {scene, c->r[4]});
        return;
    }
    LOG("[game] the intro film is skipped");
    st32(scene + kFilm, kEnds);
    st32(scene + kNextPlace, kLoads);
}

HLE(paintsplash, IntroFilmKey) {
    const uint32_t scene = c->r[3];
    if (fast_scene::ends_film()) g_ends = true;
    if (g_ends && ld32(scene + kNextPlace) == kLoaded) {
        if (!g_fades) {
            const uint32_t sound = ld32(ld32(scene + kPlayer) + kSound);
            for (const uint32_t voice : kVoices) {
                c->r[3] = ld32(sound + voice);
                c->r[4] = kFade;
                imp_snd_core_AXSetVoiceVeDelta(c);
            }
        } else {
            LOG("[game] the intro film ends early");
            st32(scene + kFilm, kEnds);
        }
        g_ends = g_fades = !g_fades;
    }
    c->r[3] = 0;
}
}
