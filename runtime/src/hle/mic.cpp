#include "../android/jni_bridge.h"
#include "../cheats.h"
#include "../input.h"
#include "../runtime.h"
#include "../savestate.h"
#include "mic_ring.h"

// Held A is the noise. The game wants 75 loud steps of 30 a second within the first 105: the first 1.3 s count as loud
// for everybody, which gives time to read the hint; not pressing still fails.
namespace {
constexpr int32_t kMicBadParam = -2, kMicNotInitialized = -7;
constexpr uint32_t kStateData = 2, kStateReady = 4;
constexpr uint64_t kGrace = timebase::kTicksPerSec * 13 / 10;

struct Mic {
    MicRing ring;
    uint32_t buffer = 0;
    bool ready = false;
} g_mic;

int32_t check(uint32_t handle) { return handle != 0 ? kMicBadParam : g_mic.ready ? 0 : kMicNotInitialized; }

void stop() {
    if (g_mic.ring.open) jni::mic_listening(false);
    g_mic.ring.stop();
}
}

void mic_ss_save(ss::Writer& w) { w.pod(g_mic); }

void mic_ss_load(ss::Reader r) {
    const bool was = g_mic.ring.open;
    g_mic = r.pod<Mic>();
    const bool show = g_mic.ring.open && !cheats::attacks_are_perfect();
    if (show || was) jni::mic_listening(show);
}

HLE(mic, MICInit) {
    uint32_t work = arg(c, 2), err = arg(c, 3);
    stop();
    g_mic = {};
    g_mic.ring.size = ld32(work);
    g_mic.buffer = ld32(work + 4);
    g_mic.ready = true;
    if (err) st32(err, 0);
    ret(c, 0);
}

HLE(mic, MICOpen) {
    int32_t e = check(arg(c, 0));
    if (e == 0 && !g_mic.ring.open) {
        g_mic.ring.start(timebase::guest_now());
        jni::mic_listening(!cheats::attacks_are_perfect());
    }
    ret(c, (uint32_t)e);
}

HLE(mic, MICClose) {
    int32_t e = check(arg(c, 0));
    if (e == 0) stop();
    ret(c, (uint32_t)e);
}

HLE(mic, MICGetStatus) {
    int32_t e = check(arg(c, 0));
    if (e == 0) {
        MicRing& m = g_mic.ring;
        const uint64_t now = timebase::guest_now();
        const bool loud = now - m.opened < kGrace || cheats::attacks_are_perfect() || input::held(input::kA);
        m.fill(now, timebase::kTicksPerSec, loud, [](uint32_t i, int16_t v) { st16(g_mic.buffer + i * 2, (uint16_t)v); });
        uint32_t out = arg(c, 1);
        st32(out, kStateReady | (m.open ? kStateData : 0));
        st32(out + 4, m.available);
        st32(out + 8, m.read);
    }
    ret(c, (uint32_t)e);
}

HLE(mic, MICSetDataConsumed) {
    int32_t e = check(arg(c, 0));
    if (e == 0) g_mic.ring.consume(arg(c, 1));
    ret(c, (uint32_t)e);
}

HLE(mic, MICUninit) {
    int32_t e = check(arg(c, 0));
    if (e == 0) {
        stop();
        g_mic.ready = false;
    }
    ret(c, (uint32_t)e);
}
