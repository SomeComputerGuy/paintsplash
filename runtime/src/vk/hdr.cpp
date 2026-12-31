#include "hdr.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <utility>

#include "../runtime.h"
#include "lsfg.h"
#include "native_window.h"
#include "vk_window.h"

namespace gfx {
namespace hdr {
namespace {

enum class Out : int { Normal, Pq, Linear };
constexpr const char* kNames[] = {"game's", "second"};

// each window goes by the display it is on: one can show HDR and the other not
struct State {
    std::atomic<int> driver{-1}, display{0};  // driver -1: not asked since the display changed
    std::atomic<float> system_white{0}, system_peak{0};
    std::atomic<Out> out{Out::Normal};
    int asked_for = -1, failed = 0;
    float told_peak = 0;
    bool refused = false;
} g_windows[2];
std::atomic<int> g_white{0};  // 0: automatic
bool g_colour_spaces = false, g_metadata = false;

bool ten_bits(VkFormat f) { return f == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || f == VK_FORMAT_A2R10G10B10_UNORM_PACK32; }

Out out_of(const VkSurfaceFormatKHR& f) {
    if (ten_bits(f.format) && f.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT) return Out::Pq;
#ifndef __ANDROID__  // there it is a wide colour window, not an HDR one
    if (f.format == VK_FORMAT_R16G16B16A16_SFLOAT && f.colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT) return Out::Linear;
#endif
    return Out::Normal;
}

// Android's Vulkan loader need not list HDR10 with ten bits, but makes such a window. ANativeWindow_setBuffersDataSpace is no way
// there: on Android 11 it asks SurfaceFlinger something that apps may not ask, and refuses
bool unlisted(const State& at, const VkSurfaceFormatKHR& f) {
#ifdef __ANDROID__
    return g_colour_spaces && !at.refused && ten_bits(f.format) && (f.colorSpace == VK_COLOR_SPACE_PASS_THROUGH_EXT || f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
#else
    (void)at, (void)f;
    return false;
#endif
}

float white(const State& at) {
    if (const int chosen = g_white.load(std::memory_order_relaxed)) return (float)chosen;
    const float system = at.system_white.load(std::memory_order_relaxed);
    return system > 0 ? std::clamp(system, 80.0f, 500.0f) : (float)kWhite;
}

// 10000 is the end of the PQ scale: some desktops name it for a display they know nothing about, and none with HDR is darker than kWhite
float peak(const State& at) {
    const float system = at.system_peak.load(std::memory_order_relaxed);
    return std::max(system >= kWhite && system < 9000 ? system : (float)kPeak, 1.05f * white(at));
}

// kUnit: 1.0 of a linear window in cd/m2; on macOS it is the display's white, which counts as kWhite. kPower: as the system decodes the
// picture of a normal window (present_hdr.frag)
#ifdef __APPLE__
constexpr Out kOrder[] = {Out::Linear, Out::Pq};
constexpr float kUnit = kWhite, kPower = 0;
#else
constexpr Out kOrder[] = {Out::Pq, Out::Linear};
constexpr float kUnit = 80, kPower = 2.2f;
#endif

}  // namespace

bool wanted() {
    static const bool on = [] {
        const char* e = getenv("PAINTSPLASH_HDR");
        return e && atoi(e) != 0;
    }();
    return on;
}

bool live(Window window) { return g_windows[window].out.load(std::memory_order_relaxed) != Out::Normal; }

float highest() { return (live(kGame) || live(kSecond)) && !fg::loaded() ? kLight : 1.0f; }

bool open_cut(std::string& s, game_effects::Effect effect) {
    const bool curve = effect == game_effects::TONE_CURVE;
    const std::string highest = "intBitsToFloat(uf_remappedPS[0].w)";
    int n = 0;
    for (const std::string c : {"x", "y", "z"}) {
        const std::string cut = curve ? "min(PV1f" + c + ", 1.0)" : "clampFI32(R0i." + c + ")";
        const size_t at = s.find(cut);
        if (at != std::string::npos && ++n)
            s.replace(at, cut.size(), curve ? "min(PV1f" + c + ", " + highest + ")" : "floatBitsToInt(clamp(intBitsToFloat(R0i." + c + "), 0.0, " + highest + "))");
    }
    if (n != 3) LOG("[hdr] the %s looks different (%d of 3): highlights stay at white", curve ? "tone curve" : "contrast pass", n);
    return n == 3;
}

void instance_extensions(std::vector<const char*>& to) {
    uint32_t n = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> has(n);
    vkEnumerateInstanceExtensionProperties(nullptr, &n, has.data());
    for (const auto& e : has) g_colour_spaces |= !strcmp(e.extensionName, VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
    if (g_colour_spaces) to.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
}

void device_extensions(const std::vector<VkExtensionProperties>& has, std::vector<const char*>& to) {
    if (!wanted() || !g_colour_spaces) return;
    for (const auto& e : has) g_metadata |= !strcmp(e.extensionName, VK_EXT_HDR_METADATA_EXTENSION_NAME);
    if (g_metadata) to.push_back(VK_EXT_HDR_METADATA_EXTENSION_NAME);
}

void look_at(Window window, const std::vector<VkSurfaceFormatKHR>& offered) {
    State& at = g_windows[window];
    bool some = false;
    for (const auto& f : offered) some |= (!at.refused && out_of(f) != Out::Normal) || unlisted(at, f);
    if (at.driver.exchange(some) == some) return;
    std::string all;
    for (const auto& f : offered) all += " " + std::to_string((int)f.format) + "/" + std::to_string((int)f.colorSpace);
    LOG("[hdr] the driver %s HDR for the %s window; formats/colour spaces:%s", some ? "offers" : "does not offer", kNames[window], all.c_str());
}

bool changed(Window window) {
    State& at = g_windows[window];
    const int now = at.display;
    return std::exchange(at.asked_for, now) != now;
}

bool choose(Window window, const std::vector<VkSurfaceFormatKHR>& offered, VkSurfaceFormatKHR& to) {
    const State& at = g_windows[window];
    if (!wanted() || !at.asked_for || at.refused) return false;
    for (const Out out : kOrder)
        for (const auto& f : offered)
            if (out_of(f) == out) {
                to = f;
                return true;
            }
    for (const auto& f : offered)
        if (unlisted(at, f)) {
            to = {f.format, VK_COLOR_SPACE_HDR10_ST2084_EXT};
            return true;
        }
    return false;
}

void refused(Window window, VkResult why) {
    State& at = g_windows[window];
    // these two also come from a window that goes away; Android's loader says the first when the window refuses the format or colour space
    const bool maybeGone = why == VK_ERROR_SURFACE_LOST_KHR || why == VK_ERROR_NATIVE_WINDOW_IN_USE_KHR;
    if (at.refused || (++at.failed < 3 && maybeGone)) return;
    at.refused = true;
    LOG("[hdr] no HDR10 for the %s window (%d): the normal range", kNames[window], why);
}

void created(Window window, const VkSurfaceFormatKHR& format, bool on) {
    if (!wanted()) return;
    g_windows[window].failed = 0;
    const Out out = on ? out_of(format) : Out::Normal;
    g_windows[window].out = out;
    LOG("[hdr] the %s window shows %s", kNames[window], out == Out::Pq ? "HDR10" : out == Out::Linear ? "scRGB" : "the normal range");
}

void closed(Window window) { g_windows[window].out = Out::Normal; }

// only for HDR10: with it MoltenVK would let macOS change a linear picture once more
void tell_peak(Window window, VkSwapchainKHR swapchain, bool made) {
    State& at = g_windows[window];
    const float now = peak(at);
    if (!g_metadata || at.out.load(std::memory_order_relaxed) != Out::Pq || (now == at.told_peak && !made)) return;
    at.told_peak = now;
    VkHdrMetadataEXT m{VK_STRUCTURE_TYPE_HDR_METADATA_EXT};
    m.displayPrimaryRed = {0.708f, 0.292f};
    m.displayPrimaryGreen = {0.170f, 0.797f};
    m.displayPrimaryBlue = {0.131f, 0.046f};
    m.whitePoint = {0.3127f, 0.3290f};
    m.maxLuminance = m.maxContentLightLevel = now;
    m.minLuminance = 0.001f;
    m.maxFrameAverageLightLevel = std::min(400.0f, now);
    vkSetHdrMetadataEXT(R.device, 1, &swapchain, &m);
}

void push(Window window, float to[4], float scale) {
    const State& at = g_windows[window];
    const bool linear = at.out.load(std::memory_order_relaxed) == Out::Linear;
    const float w = white(at);
    to[0] = linear ? -w / kUnit : w;
    to[1] = scale;
    to[2] = peak(at) / w;
    to[3] = linear ? kPower : 2.2f;
}

void encode(Window window, float (&c)[3]) {
    if (!live(window)) return;
    float p[4];
    push(window, p, 1);
    for (float& v : c) v = p[3] > 0 ? std::pow(v, p[3]) : v < 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
    if (p[0] < 0) {
        for (float& v : c) v *= -p[0];
        return;
    }
    const float r = c[0], g = c[1], b = c[2];
    c[0] = 0.627404f * r + 0.329283f * g + 0.043313f * b;
    c[1] = 0.069097f * r + 0.919540f * g + 0.011362f * b;
    c[2] = 0.016391f * r + 0.088013f * g + 0.895595f * b;
    for (float& v : c) {
        const float y = std::pow(std::min(v * p[0] / 10000, 1.0f), 0.1593017578125f);
        v = std::pow((0.8359375f + 18.8515625f * y) / (1 + 18.6875f * y), 78.84375f);
    }
}

}  // namespace hdr

void set_hdr_white(int nits) { hdr::g_white = nits ? std::clamp(nits, 80, 500) : 0; }
bool hdr_running() { return hdr::wanted(); }
void set_hdr_display(bool on, float white, float peak, bool second) {
    hdr::State& at = hdr::g_windows[second];
    const char* const name = hdr::kNames[second];
    const float before = at.system_white.exchange(white), peakBefore = at.system_peak.exchange(peak);
    if ((std::abs(before - white) >= 10 || std::abs(peakBefore - peak) >= 100) && hdr::wanted()) LOG("[hdr] the system says for the %s window: white %.0f, brightest %.0f cd/m2", name, white, peak);
    if (at.display == on) return;
    at.driver = -1;  // its list may be another one now
    at.display = on;
    LOG("[hdr] the display of the %s window %s HDR", name, on ? "has" : "has no");
}
HdrOffer hdr_offer() {
    HdrOffer best = HdrOffer::NoDisplay;
    for (const hdr::State& at : hdr::g_windows) {
        if (!at.display) continue;
        if (at.driver != 0) return HdrOffer::Yes;
        best = HdrOffer::NoDriver;
    }
    return best;
}

}  // namespace gfx
