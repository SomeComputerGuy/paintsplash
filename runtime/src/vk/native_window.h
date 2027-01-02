#pragma once
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "vk.h"

#ifdef __ANDROID__
#include <android/native_window.h>
#else
struct ANativeWindow;
int32_t ANativeWindow_getWidth(ANativeWindow* w);
int32_t ANativeWindow_getHeight(ANativeWindow* w);
inline void ANativeWindow_acquire(ANativeWindow*) {}
inline void ANativeWindow_release(ANativeWindow*) {}
enum : int8_t { ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_DEFAULT = 0, ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE = 1 };
inline int32_t ANativeWindow_setFrameRate(ANativeWindow*, float, int8_t) { return 0; }
#endif

namespace gfx::native_window {

#ifdef __ANDROID__
constexpr bool kHiddenBlocks = false, kCanTear = false, kTurned = true, kAsksTimes = true, kWantsDueTime = false;
inline bool mailbox_never_tears() { return false; }
inline bool hidden_takes_fifo() { return false; }
inline bool covered(ANativeWindow*) { return false; }
inline int64_t slept() { return 0; }
inline const char* vulkan_library() { return "libvulkan.so"; }
inline double display_rate() {
    static const double hz = getenv("PAINTSPLASH_DISPLAY_HZ") ? atof(getenv("PAINTSPLASH_DISPLAY_HZ")) : 60;
    return hz;
}
inline std::vector<const char*> instance_extensions() { return {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME}; }
inline VkResult create_surface(VkInstance instance, ANativeWindow* window, VkSurfaceKHR* surface) {
    VkAndroidSurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
    info.window = window;
    return vkCreateAndroidSurfaceKHR(instance, &info, nullptr, surface);
}
inline VkExtent2D extent(ANativeWindow* window, const VkSurfaceCapabilitiesKHR&) {
    return {(uint32_t)ANativeWindow_getWidth(window), (uint32_t)ANativeWindow_getHeight(window)};
}
#else
constexpr bool kHiddenBlocks = true, kCanTear = true, kTurned = false, kAsksTimes = false;
#ifdef __APPLE__
constexpr bool kWantsDueTime = true;
#else
constexpr bool kWantsDueTime = false;
#endif
bool mailbox_never_tears();
bool hidden_takes_fifo();  // Wayland: the compositor does not hold up the pictures of a window that is not seen
bool covered(ANativeWindow* window);
int64_t slept();
double display_rate();
const char* vulkan_library();
std::vector<const char*> instance_extensions();
VkResult create_surface(VkInstance instance, ANativeWindow* window, VkSurfaceKHR* surface);
VkExtent2D extent(ANativeWindow* window, const VkSurfaceCapabilitiesKHR& caps);
#endif

}  // namespace gfx::native_window
