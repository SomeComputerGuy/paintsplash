#include "power.h"

#include <SDL3/SDL.h>

#include <chrono>
#include <cmath>
#include <future>

#ifdef _WIN32
#include <windows.h>

#include <powrprof.h>
#elif defined(__APPLE__)
#include <CoreFoundation/CFNumber.h>
#include <IOKit/IOKitLib.h>
#include <objc/message.h>

#include "gpu_clock.h"
#else
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#endif

namespace desktop::power {
namespace {

constexpr Uint64 kEvery = 5000;
constexpr float kLeast = 0.5f, kMost = 300;  // watts of a computer that runs a game; anything else is a wrong unit or a chip that does not measure

#ifdef _WIN32
// The rate comes from the battery's own driver, in mW; Windows guarantees neither that it has one (then the number is far too large) nor that it is right
float drawn() {
    SYSTEM_BATTERY_STATE s{};
    if (CallNtPowerInformation(SystemBatteryState, nullptr, 0, &s, sizeof s) != 0 || !s.BatteryPresent || !s.Discharging) return -1;
    return std::fabs((float)(LONG)s.Rate) / 1000;
}
#elif defined(__APPLE__)
// Apple documents neither name; mA (below zero while it empties) and mV on every MacBook so far
float drawn() {
    const io_service_t battery = IOServiceGetMatchingService(MACH_PORT_NULL, IOServiceMatching("AppleSmartBattery"));
    if (!battery) return -1;
    const auto number = [&](CFStringRef name) {
        long long v = 0;
        if (const CFTypeRef n = IORegistryEntryCreateCFProperty(battery, name, kCFAllocatorDefault, 0)) {
            if (CFGetTypeID(n) == CFNumberGetTypeID()) CFNumberGetValue((CFNumberRef)n, kCFNumberLongLongType, &v);
            CFRelease(n);
        }
        return (double)v;
    };
    const double current = number(CFSTR("Amperage")), voltage = number(CFSTR("Voltage"));
    IOObjectRelease(battery);
    return current < 0 ? (float)(-current * voltage / 1e6) : -1;
}
#else
namespace fs = std::filesystem;

std::string word(const fs::path& file) {
    std::ifstream in(file);
    std::string w;
    in >> w;
    return w;
}

double number(const fs::path& file) {
    std::ifstream in(file);
    double v = 0;
    return in >> v ? v : 0;
}

// The kernel fixes the units (µW, µA, µV) but not the sign, and a battery need not have all files. While it charges they tell what goes into it,
// not what the computer draws.
float drawn() {
    double all = 0;
    std::error_code e;
    for (fs::directory_iterator it("/sys/class/power_supply", e), end; !e && it != end; it.increment(e)) {
        const fs::path& p = it->path();
        if (word(p / "type") != "Battery" || word(p / "scope") == "Device") continue;  // of a controller or a mouse
        const std::string status = word(p / "status");
        if (status == "Charging") return -1;
        if (status != "Discharging") continue;
        const double watts = std::fabs(number(p / "power_now")) / 1e6;
        all += watts > 0 ? watts : std::fabs(number(p / "current_now")) * number(p / "voltage_now") / 1e12;
    }
    return (float)all;
}
#endif

Battery look() {
    Battery b;
    if (!has_battery()) return b;
    SDL_GetPowerInfo(nullptr, &b.percent);
    if (const float w = drawn(); w >= kLeast && w <= kMost) b.watts = w;
    return b;
}

}  // namespace

Battery battery() {
    static Battery last;
    static std::future<Battery> next;
    static Uint64 at = 0;
    if (next.valid() && next.wait_for(std::chrono::seconds(0)) == std::future_status::ready) last = next.get();
    if (const Uint64 now = SDL_GetTicks(); !next.valid() && now >= at) {
        at = now + kEvery;
        next = std::async(std::launch::async, look);
    }
    return last;
}

bool has_battery() {
    static const bool has = [] {
        const SDL_PowerState s = SDL_GetPowerInfo(nullptr, nullptr);
        return s == SDL_POWERSTATE_ON_BATTERY || s == SDL_POWERSTATE_CHARGING || s == SDL_POWERSTATE_CHARGED;
    }();
    return has;
}

#ifdef __APPLE__
void playing(bool on) {
    static id activity = nullptr;
    static bool was = false;
    if (on == was) return;
    was = on;
    const id process = ((id(*)(id, SEL))objc_msgSend)((id)objc_getClass("NSProcessInfo"), sel_registerName("processInfo"));
    if (on) {
        // user initiated without a hold on the computer's sleep (SDL keeps the display on), and latency critical
        constexpr uint64_t kOptions = (0x00FFFFFFull & ~(1ull << 20)) | 0xFF00000000ull;
        activity = ((id(*)(id, SEL, uint64_t, CFStringRef))objc_msgSend)(process, sel_registerName("beginActivityWithOptions:reason:"), kOptions, CFSTR("a game is played"));
        if (activity) CFRetain((CFTypeRef)activity);
    } else if (activity) {
        ((void (*)(id, SEL, id))objc_msgSend)(process, sel_registerName("endActivity:"), activity);
        CFRelease((CFTypeRef)activity);
        activity = nullptr;
    }
#ifdef __aarch64__
    gpu_clock::playing(on);
#endif
}
#else
void playing(bool) {}
#endif

}  // namespace desktop::power
