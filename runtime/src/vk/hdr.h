// Graphics > HDR: the game's light above white, which its tone curve cuts off, reaches a display that can show it
#pragma once
#include "game_effects.h"
#include "hdr_range.h"
#include "vk.h"

struct ANativeWindow;

namespace gfx::hdr {
constexpr int kWhite = 200, kPeak = 1000;                          // cd/m2; white where neither the player nor the system says
constexpr VkFormat kBetween = VK_FORMAT_A2B10G10R10_UNORM_PACK32;  // of generated pictures for a window in HDR (kKept)

bool wanted();  // the setting, as it was when the game started
bool live();    // the window shows HDR now
float highest();  // for the game's cuts: 1 cuts at white
bool open_cut(std::string& pixelShader, game_effects::Effect effect);  // highest() comes in the unused fourth number of its uniform

bool final_picture(const SurfaceDesc& d);
FormatInfo final_format();

void instance_extensions(std::vector<const char*>& to);
void device_extensions(const std::vector<VkExtensionProperties>& has, std::vector<const char*>& to);
void look_at(const std::vector<VkSurfaceFormatKHR>& offered);
bool changed();  // whether the display has HDR, since the last choose()
bool choose(const std::vector<VkSurfaceFormatKHR>& offered, VkSurfaceFormatKHR& to);
void created(ANativeWindow* window, VkSwapchainKHR swapchain, const VkSurfaceFormatKHR& format, bool on);
void push(float to[4], float scale);  // for present_hdr.frag; `scale`: what the picture's points are multiplied by first
}  // namespace gfx::hdr
