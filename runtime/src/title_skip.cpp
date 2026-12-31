// A at the title goes to the end of its animation, straight to "Press A"; the next press starts the game. Idea from Recolored (MPL-2.0).
#include "title_skip.h"

#include <cstdio>

#include "release.h"
#include "runtime.h"

namespace title_skip {
namespace {
constexpr uint32_t kStep = 0x40, kLayouts = 0x50, kLayout = 0x60, kColours = 0x164, kPlayer = 0x78, kTrack = 0x100, kAt = 0x48, kPressed = 0x1C, kA = 0x100;
enum Step : uint32_t { kPrepares = 1, kLoads = 5, kLogoComes = 8, kColoursCome = 9, kTextsCome = 10, kWaits = 11 };
constexpr uint32_t kLogo = 0, kCopyright = 2;
const release::Data kPad{0x100B5EDC};
const release::Code kModelOf{0x02414A40}, kEnded{0x026320CC}, kLastPicture{0x023584F0}, kGoTo{0x023584D0};
bool g_skips = false, g_starts = false;

bool ended(Cpu* c, uint32_t title) { return guest_call(c, kEnded, {title + kLayouts, kLogo}) && guest_call(c, kEnded, {title + kLayouts, kCopyright}); }

void to_end(Cpu* c, uint32_t model, uint32_t track) {
    const uint32_t player = model ? ld32(model + kPlayer) : 0;
    const float last = player ? guest_call_f32(c, kLastPicture, {player, track}) : 0;
    if (!player || ldf32(ld32(player) + track * kTrack + kAt) >= last) return;  // once: going there again would keep it from ending
    c->f[1].ps0 = c->f[1].ps1 = last;
    guest_call(c, kGoTo, {player, track});
}

void step(Cpu* c, uint32_t title) {
    const uint32_t at = ld32(title + kStep), pad = ld32(kPad);
    if (at != kPrepares && (at < kLoads || at > kWaits)) {
        g_skips = g_starts = false;
        return;
    }
    const bool texts = at == kTextsCome || at == kWaits, waits = texts && ended(c, title);
    if (pad && guest_call(c, ld32(ld32(pad) + kPressed), {pad}) & kA) (waits || g_skips ? g_starts : g_skips) = true;
    if (!g_skips || waits) return;
    if (at == kColoursCome) return to_end(c, ld32(title + kColours), 0);
    if (at != kLogoComes && !texts) return;
    const uint32_t layout = guest_call(c, kModelOf, {title + kLayout});
    to_end(c, layout, kLogo);
    if (texts) to_end(c, layout, kCopyright);
}
}

std::string patch() {
    char text[256];
    snprintf(text, sizeof text, R"ASM([TitleSkip]
moduleMatches = 0x7467d6cf, 0xca6b9a52
0x%08X = bla import.paintsplash.TitleSteps
0x%08X = bla import.paintsplash.TitleAsksPad
)ASM", release::code(0x02440298), release::code(0x0243FBA0));
    return text;
}

HLE(paintsplash, TitleSteps) {
    const uint32_t title = c->r[31];
    {
        GuestVolatileGuard guard(c);
        step(c, title);
    }
    c->r[11] = ld32(title + kStep);
}

// A second press while the texts still come in counts as well.
HLE(paintsplash, TitleAsksPad) {
    c->r[3] = guest_call(c, ld32(ld32(c->r[3]) + kPressed), {c->r[3]}) | (g_starts ? kA : 0);
}
}
