#include "intro_skip.h"

#include <atomic>

#include "release.h"
#include "runtime.h"

namespace intro_skip {
const char* const kPatch = R"ASM([ColorSplashUSv0]
moduleMatches = 0x7467d6cf
0x024430E4 = bla import.paintsplash.IntroFilm
[ColorSplashEUv0]
moduleMatches = 0xca6b9a52
0x024431C0 = bla import.paintsplash.IntroFilm
)ASM";

namespace {
constexpr uint32_t kFilm = 64, kNextPlace = 68, kEnds = 3, kLoads = 1;
const release::Code kPlay{0x024433BC};
std::atomic<bool> g_on{false};
}

void enable(bool on) { g_on = on; }

HLE(paintsplash, IntroFilm) {
    const uint32_t scene = c->r[3];
    if (!g_on) {
        guest_call(c, kPlay, {scene, c->r[4]});
        return;
    }
    LOG("[game] the intro film is skipped");
    st32(scene + kFilm, kEnds);
    st32(scene + kNextPlace, kLoads);
}
}
