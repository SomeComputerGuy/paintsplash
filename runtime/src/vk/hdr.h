// Graphics > HDR: the game's light above white, which its tone curve cuts off, reaches a display that can show it
#pragma once
#include "vk.h"

struct ANativeWindow;

namespace gfx::hdr {
constexpr int kWhite = 200, kPeak = 1000;  // cd/m2
constexpr VkFormat kPicture = VK_FORMAT_B10G11R11_UFLOAT_PACK32;    // of the finished picture, linear
constexpr VkFormat kBetween = VK_FORMAT_A2B10G10R10_UNORM_PACK32;   // of generated pictures: display encoded, halved
constexpr float kLight = 8;                                         // highest light the tone curve lets through

bool wanted();  // the setting, as it was when the game started
bool live();    // the window shows HDR now
float highest();  // for the tone curve: 1 cuts at white
void open_curve(std::string& pixelShader);  // the cut comes from the unused fourth number of its uniform

bool final_picture(const SurfaceDesc& d);
FormatInfo final_format();

void instance_extensions(std::vector<const char*>& to);
void device_extensions(const std::vector<VkExtensionProperties>& has, std::vector<const char*>& to);
void look_at(const std::vector<VkSurfaceFormatKHR>& offered);
bool changed();  // the display or the driver's formats since the last choose()
bool choose(const std::vector<VkSurfaceFormatKHR>& offered, VkSurfaceFormatKHR& to);
void created(ANativeWindow* window, VkSwapchainKHR swapchain, const VkSurfaceFormatKHR& format, bool on);
void push(float to[2], float scale);  // for present_hdr.frag
}  // namespace gfx::hdr
