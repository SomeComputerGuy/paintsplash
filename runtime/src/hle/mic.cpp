#include "../runtime.h"
namespace {
constexpr int32_t kMicBadParam = -2, kMicNotInitialized = -7, kMicNotConnected = -8;
int32_t mic_handle_drc(uint32_t handle) { return handle > 1 ? kMicBadParam : kMicNotInitialized; }
}

HLE(mic, MICInit) {
    uint32_t err_ptr = arg(c, 3);
    if (err_ptr) st32(err_ptr, (uint32_t)kMicNotConnected);
    ret(c, (uint32_t)-1);
}

HLE(mic, MICOpen) { ret(c, (uint32_t)mic_handle_drc(arg(c, 0))); }
HLE(mic, MICClose) { ret(c, (uint32_t)mic_handle_drc(arg(c, 0))); }
HLE(mic, MICGetStatus) { ret(c, (uint32_t)mic_handle_drc(arg(c, 0))); }
HLE(mic, MICSetDataConsumed) { ret(c, (uint32_t)mic_handle_drc(arg(c, 0))); }
HLE(mic, MICUninit) { ret(c, (uint32_t)mic_handle_drc(arg(c, 0))); }
