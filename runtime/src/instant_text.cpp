#include "instant_text.h"

#include <algorithm>
#include <atomic>

#include "release.h"
#include "runtime.h"

namespace instant_text {
const char* const kPatch = R"ASM([ColorSplashUSv0]
moduleMatches = 0x7467d6cf
0x025E9704 = bla import.paintsplash.TextStarts
0x025E975C = bla import.paintsplash.TextRead
0x025E8E74 = bla import.paintsplash.TextSpoken
[ColorSplashEUv0]
moduleMatches = 0xca6b9a52
0x025E97E0 = bla import.paintsplash.TextStarts
0x025E9838 = bla import.paintsplash.TextRead
0x025E8F50 = bla import.paintsplash.TextSpoken
)ASM";

namespace {
constexpr uint32_t kWindow = 172, kVoice = 178, kPlace = 6404, kSpeed = 6436, kDelay = 6438, kLanguage = 6440, kWaits = 6448, kWaited = 6449, kAtOnce = 6452;
constexpr uint32_t kWindowSize = 48, kWindowWaits = 27, kSongs = 17, kDance = 40, kEnding = 41;
constexpr int kLongest = 0x7FFF;
enum Read : uint32_t { kEnd = 0, kLetter = 1, kNewLine = 2, kNothing = 6, kNextPage = 7, kScript = 8, kButton = 9, kPageButton = 10, kQuestion = 11, kCloses = 12, kAnyButton = 13 };
const release::Data kWindows{0x1008AB14};

std::atomic<bool> g_on{false};
bool g_writes = false, g_spoke = false;
int g_time = 0, g_delay = 1;
uint32_t g_place = 0;

bool film(uint32_t window) { return window == kSongs || window == kDance || window == kEnding; }
}

void enable(bool on) { g_on = on; }

HLE(paintsplash, TextStarts) {
    const uint32_t text = c->r[29];
    c->r[10] = ld32(text + kLanguage);
    g_writes = g_on && !film(ld32(text + kWindow)) && (int16_t)ld16(text + kDelay) <= 1;
    g_spoke = false;
    g_time = 0;
    g_delay = 1;
    g_place = ld16(text + kPlace);
    if (g_writes) st8(text + kAtOnce, 1);
}

HLE(paintsplash, TextRead) {
    const uint32_t text = c->r[29], read = c->r[3];
    const int speed = c->r[7] = (int16_t)ld16(text + kSpeed);
    if (!g_writes) return;
    const bool waits = ld8(kWindows + ld32(text + kWindow) * kWindowSize + kWindowWaits);
    g_time += g_delay - 1;
    if (g_time && (read == kNextPage || read == kCloses || (!waits && (read == kEnd || read == kScript)))) {
        st16(text + kPlace, g_place);
        st16(text + kDelay, std::min(g_time + 1, kLongest));
        st16(text + kSpeed, 1);
        st8(text + kAtOnce, 0);
        g_writes = false;
        c->r[3] = kNothing;
        c->r[7] = 1;
        return;
    }
    if (read == kButton || read == kPageButton || read == kQuestion || read == kAnyButton || (waits && read == kEnd)) st8(text + kWaits, ld8(text + kWaited));
    if (read != kNewLine && (speed || (read != kLetter && read != kNothing))) g_time++;
    g_delay = std::max<int>((int16_t)ld16(text + kDelay), 1);
    g_place = ld16(text + kPlace);
}

HLE(paintsplash, TextSpoken) {
    c->r[7] = g_writes && g_spoke ? 0 : ld8(c->r[31] + kVoice);
    g_spoke = true;
}
}
