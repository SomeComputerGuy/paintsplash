// The game puts its sound library to stereo at the start. With 5.1 going out it is told surround instead, with which it
// places the effects in front and behind; it takes the change while it runs.
#include "tv_sound.h"

#include "audio_out.h"
#include "release.h"
#include "runtime.h"

namespace tv_sound {
const char* const kPatch = R"ASM([ColorSplashUSv0]
moduleMatches = 0x7467d6cf
0x025C2414 = bla import.paintsplash.TvSound
[ColorSplashEUv0]
moduleMatches = 0xca6b9a52
0x025C24F0 = bla import.paintsplash.TvSound
)ASM";

namespace {
constexpr uint32_t kModeOfTv = 4, kModeOfConsole = 0x10, kStereo = 1, kSurround = 2, kTv = 0;
const release::Data kSystem{0x100D1D10};
const release::Code kSetOutputMode{0x026DD900};
}

HLE(paintsplash, TvSound) {
    const uint32_t mode = audio::channels() == 6 ? kSurround : kStereo;
    if (ld32(kSystem + kModeOfTv) != mode || ld32(kSystem + kModeOfConsole) != mode) {
        LOG("[sound] the game mixes for %s", mode == kSurround ? "surround sound" : "stereo");
        st32(kSystem + kModeOfConsole, mode);  // decides over front and rear; the call then has every voice worked out again
        st32(kSystem + kModeOfTv, 0);
        guest_call_preserving(c, kSetOutputMode, {kSystem, mode, kTv});
    }
    c->r[3] = c->r[30];
}
}
