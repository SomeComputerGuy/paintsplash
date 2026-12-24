// padscore: Wii Remote / Pro Controller (WPAD, KPAD). None is ever connected.
#include "../runtime.h"

namespace {
constexpr int32_t kWpadErrNone = 0, kWpadErrNoController = -1;
constexpr int32_t kKpadErrNoController = -2;
constexpr uint8_t kDevNone = 253;
}  // namespace

HLE(padscore, KPADInitEx) {}
HLE(padscore, KPADGetMplsWorkSize) { ret(c, 0x5FE0); }
HLE(padscore, KPADSetMplsWorkarea) {}
HLE(padscore, WPADEnableURCC) {}
HLE(padscore, WPADEnableWiiRemote) {}
HLE(padscore, WPADDisconnect) {}
HLE(padscore, WPADControlMotor) { ret(c, (uint32_t)kWpadErrNone); }
HLE(padscore, WPADGetBatteryLevel) { ret(c, 4); }  // full
HLE(padscore, WPADCanSendStreamData) { ret(c, 0); }
HLE(padscore, WPADSendStreamData) { ret(c, (uint32_t)kWpadErrNoController); }
HLE(padscore, WPADControlSpeaker) { ret(c, (uint32_t)kWpadErrNoController); }

HLE(padscore, WPADProbe) {
    // (chan, uint32* type) -> WPAD error
    if (uint32_t type = arg(c, 1)) st32(type, kDevNone);
    ret(c, (uint32_t)kWpadErrNoController);
}

HLE(padscore, KPADReadEx) {
    if (arg(c, 0) < 7 && arg(c, 3)) st32(arg(c, 3), (uint32_t)kKpadErrNoController);
    ret(c, 0);
}

HLE(padscore, KPADRead) { ret(c, 0); }

HLE(padscore, WENCGetEncodeData) { ret(c, 0); }

HLE(padscore, WPADDisableBluetooth) {}
