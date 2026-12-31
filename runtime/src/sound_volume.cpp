#include "sound_volume.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <string_view>

#include "release.h"
#include "runtime.h"

namespace sound_volume {
const char* const kPatch = R"ASM([ColorSplashUSv0]
moduleMatches = 0x7467d6cf
0x026F7590 = bla import.paintsplash.SoundVolume
[ColorSplashEUv0]
moduleMatches = 0xca6b9a52
0x026F766C = bla import.paintsplash.SoundVolume
)ASM";

namespace {
constexpr uint32_t kNumber = 260, kOnTv = 0x14C, kOnGamePad = 0x19C, kArchive = 4, kIndex = 0xFFFFFF, kSounds = 8192, kHandles = 3;
const release::Data kSoundSystem{0x100B5F2C};
const release::Code kNameOf{0x026D0964};
enum Kind : uint8_t { kUnknown, kMusic, kEffect, kBackground };
std::array<std::atomic<uint8_t>, kSounds> g_kinds{};
std::atomic<float> g_music{1}, g_effects{1}, g_background{1};

Kind kind_of(Cpu* c, uint32_t sound) {
    const uint32_t index = sound & kIndex;
    if (index >= kSounds) return kEffect;
    if (const uint8_t known = g_kinds[index]) return (Kind)known;
    const uint32_t at = guest_call_preserving(c, kNameOf, {ld32(ld32(kSoundSystem) + kArchive), sound});
    const std::string_view name = at ? (const char*)ppc_ptr(at) : "";
    // the Roshambo Temples' crowds are streams beside the music; AMB_: the streams of the background; SE_AMB_: exactly the sounds of the archive's own SE_AMB sets
    const bool music = name.starts_with("BGM_") || (name.starts_with("FF_") && !name.starts_with("FF_AC_"));
    const Kind kind = music ? (name.ends_with("_Cheer") ? kBackground : kMusic) : name.starts_with("AMB_") || name.starts_with("SE_AMB_") ? kBackground : kEffect;
    g_kinds[index] = kind;
    return kind;
}
}

void set_music(int percent) { g_music = gain(percent); }
void set_effects(int percent) { g_effects = gain(percent); }
void set_background(int percent) { g_background = gain(percent); }
float gain(int percent) {
    const float part = (float)std::clamp(percent, 0, 100) / 100;
    return part * part;
}
float music() { return g_music; }

HLE(paintsplash, SoundVolume) {
    const float music = g_music, effects = g_effects, background = g_background;
    // on the GamePad alone: the GamePad speaker's volume is all it gets (hle/ax.cpp)
    const bool gamepad_only = ldf32(c->r[31] + kOnTv) == 0 && ldf32(c->r[31] + kOnGamePad) != 0;
    if (!gamepad_only && (music != 1 || effects != 1 || background != 1)) {
        const Kind kind = kind_of(c, ld32(c->r[31] + kNumber));
        c->f[31].ps0 = c->f[31].ps1 = (float)(c->f[31].ps0 * (kind == kMusic ? music : kind == kBackground ? background : effects));
    }
    c->r[6] = kHandles;
}
}
