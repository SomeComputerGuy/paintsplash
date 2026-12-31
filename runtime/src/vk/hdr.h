// Graphics > HDR: the game's light above white, which its tone curve cuts off, reaches a display that can show it
#pragma once
#include "game_effects.h"
#include "hdr_range.h"
#include "vk.h"

struct ANativeWindow;

namespace gfx::hdr {
constexpr int kWhite = 200, kPeak = 1000;                          // cd/m2, where neither the player nor the system says
constexpr VkFormat kBetween = VK_FORMAT_A2B10G10R10_UNORM_PACK32;  // of generated pictures for a window in HDR (kKept)

bool wanted();  // the setting, as it was when the game started
bool live();    // the window shows HDR now
float highest();  // for the game's cuts: 1 cuts at white
bool open_cut(std::string& pixelShader, game_effects::Effect effect);  // highest() comes in the unused fourth number of its uniform

bool final_picture(const Surface& s);  // the TV's and the GamePad's: both, because Off-TV Play plays in the GamePad's
FormatInfo final_format(bool light);  // with room for light above white

void instance_extensions(std::vector<const char*>& to);
void device_extensions(const std::vector<VkExtensionProperties>& has, std::vector<const char*>& to);
void look_at(const std::vector<VkSurfaceFormatKHR>& offered);
bool changed();  // whether the display has HDR, since the last question
bool choose(const std::vector<VkSurfaceFormatKHR>& offered, VkSurfaceFormatKHR& to);
void created(ANativeWindow* window, const VkSurfaceFormatKHR& format, bool on);
void tell_peak(VkSwapchainKHR swapchain, bool made);  // to the display, when it is another one than before
void push(float to[4], float scale);  // for present_hdr.frag; `scale`: what the picture's points are multiplied by first
}  // namespace gfx::hdr
