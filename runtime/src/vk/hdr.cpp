#include "hdr.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>

#include "../runtime.h"
#include "lsfg.h"
#include "native_window.h"
#include "vk_window.h"

#ifdef __ANDROID__
#include <android/data_space.h>
#endif

namespace gfx {
namespace hdr {
namespace {

enum class Out : int { Normal, Pq, Linear };

std::atomic<int> g_white{0}, g_driver{-1}, g_display{0};  // g_white 0: automatic
std::atomic<float> g_system_white{0}, g_headroom{0};
std::atomic<Out> g_out{Out::Normal};
int g_chosen_for = -1;
bool g_colour_spaces = false, g_metadata = false, g_mark_window = false;

bool ten_bits(VkFormat f) { return f == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || f == VK_FORMAT_A2R10G10B10_UNORM_PACK32; }

Out out_of(const VkSurfaceFormatKHR& f) {
    if (ten_bits(f.format) && f.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT) return Out::Pq;
#ifndef __ANDROID__  // there it is a wide colour window, not an HDR one
    if (f.format == VK_FORMAT_R16G16B16A16_SFLOAT && f.colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT) return Out::Linear;
#endif
    return Out::Normal;
}

// Android's Vulkan loader need not list HDR10 on a display that has it; the window itself can be marked
bool markable(const VkSurfaceFormatKHR& f) {
#ifdef __ANDROID__
    return ten_bits(f.format) && (f.colorSpace == VK_COLOR_SPACE_PASS_THROUGH_EXT || f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
#else
    (void)f;
    return false;
#endif
}

float white() {
    if (const int chosen = g_white.load(std::memory_order_relaxed)) return (float)chosen;
    const float system = g_system_white.load(std::memory_order_relaxed);
    return system > 0 ? std::clamp(system, 80.0f, 500.0f) : (float)kWhite;
}

// macOS counts light in units of the display's white, not in cd/m2
#ifdef __APPLE__
constexpr Out kOrder[] = {Out::Linear, Out::Pq};
#else
constexpr Out kOrder[] = {Out::Pq, Out::Linear};
#endif

}  // namespace

bool wanted() {
    static const bool on = [] {
        const char* e = getenv("PAINTSPLASH_HDR");
        return e && atoi(e) != 0;
    }();
    return on;
}

bool live() { return g_out.load(std::memory_order_relaxed) != Out::Normal; }

float highest() { return live() && !fg::loaded() ? kLight : 1.0f; }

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

bool final_picture(const SurfaceDesc& d) {
    const bool tv = d.width == 1280 && d.height == 720, pad = d.width == 854 && d.height == 480;  // Off-TV Play plays in the GamePad's
    return wanted() && !d.isDepth && d.format == 0x1A && (tv || pad) && d.slices <= 1;
}

FormatInfo final_format() {
    FormatInfo f = format_info(0x816, false);
    f.convert = Convert::RGBA8_FLOAT11;
    return f;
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

void look_at(const std::vector<VkSurfaceFormatKHR>& offered) {
    bool some = false;
    for (const auto& f : offered) some |= out_of(f) != Out::Normal || markable(f);
    if (g_driver.exchange(some) == some) return;
    std::string all;
    for (const auto& f : offered) all += " " + std::to_string((int)f.format) + "/" + std::to_string((int)f.colorSpace);
    LOG("[hdr] the driver %s HDR for this window; formats/colour spaces:%s", some ? "offers" : "does not offer", all.c_str());
}

bool changed() { return wanted() && g_chosen_for >= 0 && g_chosen_for != g_display.load(std::memory_order_relaxed); }

bool choose(const std::vector<VkSurfaceFormatKHR>& offered, VkSurfaceFormatKHR& to) {
    if (!wanted()) return false;
    g_chosen_for = g_display.load(std::memory_order_relaxed);
    g_mark_window = false;
    if (!g_chosen_for) return false;
    for (const Out out : kOrder)
        for (const auto& f : offered)
            if (out_of(f) == out) {
                to = f;
                return true;
            }
    for (const auto& f : offered)
        if (markable(f)) {
            to = f;
            return g_mark_window = true;
        }
    return false;
}

void created(ANativeWindow* window, VkSwapchainKHR swapchain, const VkSurfaceFormatKHR& format, bool on) {
    if (!wanted()) return;
    Out out = !on ? Out::Normal : g_mark_window ? Out::Pq : out_of(format);
#ifdef __ANDROID__
    if (on && g_mark_window && ANativeWindow_setBuffersDataSpace(window, ADATASPACE_BT2020_PQ) != 0) out = Out::Normal;
#else
    (void)window;
#endif
    if (out != Out::Normal && g_metadata) {
        VkHdrMetadataEXT m{VK_STRUCTURE_TYPE_HDR_METADATA_EXT};
        m.displayPrimaryRed = {0.708f, 0.292f};
        m.displayPrimaryGreen = {0.170f, 0.797f};
        m.displayPrimaryBlue = {0.131f, 0.046f};
        m.whitePoint = {0.3127f, 0.3290f};
        m.maxLuminance = m.maxContentLightLevel = (float)kPeak;
        m.minLuminance = 0.001f;
        m.maxFrameAverageLightLevel = 400;
        vkSetHdrMetadataEXT(R.device, 1, &swapchain, &m);
    }
    g_out = out;
    LOG("[hdr] the window shows %s", out == Out::Pq ? "HDR10" : out == Out::Linear ? "scRGB" : "the normal range");
}

void push(float to[4], float scale) {
    float unit = white(), peak = kPeak, power = 2.2f;
    if (g_out.load(std::memory_order_relaxed) == Out::Linear) {
#ifdef __APPLE__
        const int chosen = g_white.load(std::memory_order_relaxed);
        unit = chosen ? (float)chosen / kWhite : 1.0f;
        peak = std::min(g_headroom.load(std::memory_order_relaxed), (float)kPeak / kWhite);
        power = 0;  // as macOS decodes the picture of a normal window
        to[2] = std::max(peak / unit, 1.05f);
#else
        to[2] = peak / unit;
        unit /= 80;
#endif
        unit = -unit;
    } else {
        to[2] = peak / unit;
    }
    to[0] = unit;
    to[1] = scale;
    to[3] = power;
}

}  // namespace hdr

void set_hdr_white(int nits) { hdr::g_white = nits ? std::clamp(nits, 80, 500) : 0; }
void set_hdr_display(bool on, float white, float headroom) {
    hdr::g_headroom = headroom;
    if (std::abs(hdr::g_system_white.exchange(white) - white) >= 10 && hdr::wanted()) LOG("[hdr] the system's white: %.0f cd/m2", white);
    if (hdr::g_display.exchange(on) != on) LOG("[hdr] the display %s HDR", on ? "has" : "has no");
}
HdrOffer hdr_offer() {
    const int driver = hdr::g_driver;
    return driver == 0 ? HdrOffer::NoDriver : !hdr::g_display ? HdrOffer::NoDisplay : HdrOffer::Yes;
}

}  // namespace gfx
