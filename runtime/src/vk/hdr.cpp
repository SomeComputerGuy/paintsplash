#include "hdr.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <utility>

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

std::atomic<int> g_white{0}, g_driver{-1}, g_display{0};  // g_white 0: automatic; g_driver -1: not asked since the display changed
std::atomic<float> g_system_white{0}, g_system_peak{0};
std::atomic<Out> g_out{Out::Normal};
int g_asked_for = -1;
float g_told_peak = 0;
constexpr uint32_t kFinal = 0x1A;  // 8 bits for each colour, linear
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

// 10000 is the end of the PQ scale: some desktops name it for a display they know nothing about
float peak() {
    const float system = g_system_peak.load(std::memory_order_relaxed);
    return std::max(system > 0 && system < 9000 ? system : (float)kPeak, 1.05f * white());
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

bool final_picture(const Surface& s) {
    return !s.isDepth && s.format == kFinal && s.slices == 1 && ((s.width == 1280 && s.height == 720) || (s.width == 854 && s.height == 480));
}

FormatInfo final_format(bool light) {
    FormatInfo f = format_info(kFinal, false);
    if (!light) return f;
    f.format = VK_FORMAT_R16G16B16A16_SFLOAT;  // finer than 8 bits everywhere; R11G11B10 is coarser from half of white on
    f.hostBytesPerBlock = 8;
    f.convert = Convert::UNORM8_F16;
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

bool changed() {
    const int now = g_display;
    return std::exchange(g_asked_for, now) != now;
}

bool choose(const std::vector<VkSurfaceFormatKHR>& offered, VkSurfaceFormatKHR& to) {
    if (!wanted()) return false;
    g_mark_window = false;
    if (!g_asked_for) return false;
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

void created(ANativeWindow* window, const VkSurfaceFormatKHR& format, bool on) {
    if (!wanted()) return;
    Out out = !on ? Out::Normal : g_mark_window ? Out::Pq : out_of(format);
#ifdef __ANDROID__
    if (on && g_mark_window && ANativeWindow_setBuffersDataSpace(window, ADATASPACE_BT2020_PQ) != 0) out = Out::Normal;
#else
    (void)window;
#endif
    g_out = out;
    LOG("[hdr] the window shows %s", out == Out::Pq ? "HDR10" : out == Out::Linear ? "scRGB" : "the normal range");
}

// only for HDR10: with it MoltenVK would let macOS change a linear picture once more
void tell_peak(VkSwapchainKHR swapchain, bool made) {
    const float now = peak();
    if (!g_metadata || g_out.load(std::memory_order_relaxed) != Out::Pq || (now == g_told_peak && !made)) return;
    g_told_peak = now;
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

void push(float to[4], float scale) {
    const bool linear = g_out.load(std::memory_order_relaxed) == Out::Linear;
    const float w = white();
    to[0] = linear ? -w / kUnit : w;
    to[1] = scale;
    to[2] = peak() / w;
    to[3] = linear ? kPower : 2.2f;
}

}  // namespace hdr

void set_hdr_white(int nits) { hdr::g_white = nits ? std::clamp(nits, 80, 500) : 0; }
bool hdr_running() { return hdr::wanted(); }
void set_hdr_display(bool on, float white, float peak) {
    const float before = hdr::g_system_white.exchange(white), peakBefore = hdr::g_system_peak.exchange(peak);
    if ((std::abs(before - white) >= 10 || std::abs(peakBefore - peak) >= 100) && hdr::wanted()) LOG("[hdr] the system says: white %.0f, brightest %.0f cd/m2", white, peak);
    if (hdr::g_display == on) return;
    hdr::g_driver = -1;  // its list may be another one now
    hdr::g_display = on;
    LOG("[hdr] the display %s HDR", on ? "has" : "has no");
}
HdrOffer hdr_offer() { return !hdr::g_display ? HdrOffer::NoDisplay : hdr::g_driver == 0 ? HdrOffer::NoDriver : HdrOffer::Yes; }

}  // namespace gfx
