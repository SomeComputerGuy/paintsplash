#include "gpu_clock.h"

#if defined(__APPLE__) && defined(__aarch64__)
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <SDL3/SDL.h>
#include <dlfcn.h>
#include <objc/message.h>
#include <pthread.h>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <memory>
#include <mutex>
#include <thread>
#include <type_traits>

#include "../frame_log.h"
#include "../no_destroy.h"
#include "../runtime.h"
#include "gpu_steps.h"

namespace desktop::gpu_clock {
namespace {

constexpr auto kEvery = std::chrono::seconds(10);

struct Release {
    void operator()(const void* p) const { CFRelease(p); }
};
template <class T> using Owned = std::unique_ptr<std::remove_pointer_t<T>, Release>;

template <class T> T as(CFTypeRef v, CFTypeID type) { return v && CFGetTypeID(v) == type ? (T)v : nullptr; }

std::vector<int> read_table() {
    io_iterator_t all = 0;
    if (IOServiceGetMatchingServices(MACH_PORT_NULL, IOServiceMatching("AppleARMIODevice"), &all) != KERN_SUCCESS) return {};
    std::vector<int> found;
    while (const io_object_t device = IOIteratorNext(all)) {
        io_name_t name{};
        if (found.empty() && IORegistryEntryGetName(device, name) == KERN_SUCCESS && (!strcmp(name, "pmgr") || !strcmp(name, "pmgr-child"))) {
            const Owned<CFTypeRef> value(IORegistryEntryCreateCFProperty(device, CFSTR("voltage-states9"), kCFAllocatorDefault, 0));
            if (const auto data = as<CFDataRef>(value.get(), CFDataGetTypeID())) found = gpu_steps::table(CFDataGetBytePtr(data), (size_t)CFDataGetLength(data));
        }
        IOObjectRelease(device);
    }
    IOObjectRelease(all);
    return found;
}

// -1: not known
int system_load() {
    const io_service_t chip = IOServiceGetMatchingService(MACH_PORT_NULL, IOServiceMatching("IOAccelerator"));
    if (!chip) return -1;
    const Owned<CFTypeRef> value(IORegistryEntryCreateCFProperty(chip, CFSTR("PerformanceStatistics"), kCFAllocatorDefault, 0));
    IOObjectRelease(chip);
    const auto all = as<CFDictionaryRef>(value.get(), CFDictionaryGetTypeID());
    const auto load = all ? as<CFNumberRef>(CFDictionaryGetValue(all, CFSTR("Device Utilization %")), CFNumberGetTypeID()) : nullptr;
    int percent = -1;
    return load && CFNumberGetValue(load, kCFNumberIntType, &percent) ? percent : -1;
}

// libIOReport is a private library of macOS: any part of it can be missing in another version
class Report {
public:
    bool open() {
        void* const lib = dlopen("/usr/lib/libIOReport.dylib", RTLD_NOW | RTLD_LOCAL);
        if (!lib) return false;
        const auto find = [&](auto& f, const char* name) { return (f = (std::remove_reference_t<decltype(f)>)dlsym(lib, name)) != nullptr; };
        CFDictionaryRef (*channels)(CFStringRef, CFStringRef, uint64_t, uint64_t, uint64_t) = nullptr;
        const void* (*subscribe)(const void*, CFMutableDictionaryRef, CFMutableDictionaryRef*, uint64_t, CFTypeRef) = nullptr;
        if (!find(channels, "IOReportCopyChannelsInGroup") || !find(subscribe, "IOReportCreateSubscription") || !find(sample_, "IOReportCreateSamples") ||
            !find(difference_, "IOReportCreateSamplesDelta") || !find(channel_, "IOReportChannelGetChannelName") || !find(count_, "IOReportStateGetCount") ||
            !find(name_, "IOReportStateGetNameForIndex") || !find(ticks_, "IOReportStateGetResidency"))
            return false;
        const Owned<CFDictionaryRef> group(channels(CFSTR("GPU Stats"), CFSTR("GPU Performance States"), 0, 0, 0));
        if (!group) return false;
        const Owned<CFMutableDictionaryRef> wanted(CFDictionaryCreateMutableCopy(kCFAllocatorDefault, 0, group.get()));
        CFMutableDictionaryRef given = nullptr;
        if (wanted) from_ = subscribe(nullptr, wanted.get(), &given, 0, nullptr);
        given_.reset(given);
        return from_ && given_ && !steps().empty();
    }

    // the time in each step since the last call (at the first one since the start of the computer); empty when it cannot be read
    std::vector<gpu_steps::Step> steps() {
        Owned<CFDictionaryRef> now(sample_(from_, given_.get(), nullptr));
        if (!now) return {};
        const Owned<CFDictionaryRef> difference(last_ ? difference_(last_.get(), now.get(), nullptr) : nullptr);
        const CFDictionaryRef from = last_ ? difference.get() : now.get();
        const auto items = from ? as<CFArrayRef>(CFDictionaryGetValue(from, CFSTR("IOReportChannels")), CFArrayGetTypeID()) : nullptr;
        std::vector<gpu_steps::Step> out;
        for (CFIndex i = 0; items && out.empty() && i < CFArrayGetCount(items); i++) {
            const auto item = as<CFDictionaryRef>(CFArrayGetValueAtIndex(items, i), CFDictionaryGetTypeID());
            const CFStringRef channel = item ? channel_(item) : nullptr;
            if (!channel || !CFEqual(channel, CFSTR("GPUPH"))) continue;
            for (int k = 0, n = count_(item); k < n && k < 64; k++) {
                char name[16] = "?";
                if (const CFStringRef s = name_(item, k)) CFStringGetCString(s, name, sizeof name, kCFStringEncodingUTF8);
                out.push_back({name, ticks_(item, k)});
            }
        }
        last_ = std::move(now);
        return out;
    }

private:
    CFDictionaryRef (*sample_)(const void*, CFMutableDictionaryRef, CFTypeRef) = nullptr;
    CFDictionaryRef (*difference_)(CFDictionaryRef, CFDictionaryRef, CFTypeRef) = nullptr;
    CFStringRef (*channel_)(CFDictionaryRef) = nullptr;
    int32_t (*count_)(CFDictionaryRef) = nullptr;
    CFStringRef (*name_)(CFDictionaryRef, int32_t) = nullptr;
    int64_t (*ticks_)(CFDictionaryRef, int32_t) = nullptr;
    const void* from_ = nullptr;
    Owned<CFMutableDictionaryRef> given_;
    Owned<CFDictionaryRef> last_;
};

struct State {
    std::mutex mutex;
    std::condition_variable changed;
    bool on = false;
};
NoDestroy<State> g_state;

void watch() {
    platform::set_thread_name("GPU clock");
    pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
    State& state = g_state.value;
    Report report;
    if (!report.open()) return LOG("[gpu-clock] not available");
    const std::vector<int> mhz = read_table();
    std::string list;
    for (const int m : mhz) list += " " + std::to_string(m);
    LOG("[gpu-clock] steps in MHz:%s", list.empty() ? " not known" : list.c_str());
    Uint64 from = SDL_GetTicks();
    frame_log::g_gpu_all = 0;
    for (bool was = true;;) {
        bool on;
        {
            std::unique_lock<std::mutex> lock(state.mutex);
            const auto other = [&] { return state.on != was; };
            if (was) state.changed.wait_for(lock, kEvery, other);
            else state.changed.wait(lock, other);
            on = state.on;
        }
        const std::vector<gpu_steps::Step> steps = report.steps();
        if (steps.empty()) return LOG("[gpu-clock] not available any more");
        const Uint64 now = SDL_GetTicks();
        const double ms = (double)std::max<Uint64>(now - from, 1), ours = (double)frame_log::g_gpu_all.exchange(0) / 1e6;
        from = now;
        std::string line = gpu_steps::shares(steps, mhz);
        if (line.empty()) line = "no time counted";
        if (ours > 0) line += ", by our count " + std::to_string(std::lround(100 * ours / ms)) + "%";
        if (const int load = system_load(); load >= 0) line += ", by the system's " + std::to_string(load) + "%";
        const id process = ((id(*)(id, SEL))objc_msgSend)((id)objc_getClass("NSProcessInfo"), sel_registerName("processInfo"));
        const long heat = ((long (*)(id, SEL))objc_msgSend)(process, sel_registerName("thermalState"));
        const bool saving = ((BOOL(*)(id, SEL))objc_msgSend)(process, sel_registerName("isLowPowerModeEnabled"));
        LOG("[gpu-clock] at %.1f s, %.1f s %s: %s, thermal state %ld, low power mode %s", (double)now / 1000, ms / 1000, was ? "of play" : "stopped", line.c_str(), heat, saving ? "on" : "off");
        was = on;
    }
}

}  // namespace

void playing(bool on) {
    static bool started = false;
    {
        std::lock_guard<std::mutex> lock(g_state.value.mutex);
        g_state.value.on = on;
    }
    g_state.value.changed.notify_one();
    if (on && !std::exchange(started, true)) std::thread(watch).detach();
}

}  // namespace desktop::gpu_clock
#endif
