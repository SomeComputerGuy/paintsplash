// Graphics > HDR: the game's light above white, which its tone curve cuts off, reaches a display that can show it
#pragma once
#include "game_effects.h"
#include "hdr_range.h"
#include "vk.h"

namespace gfx::hdr {
constexpr int kWhite = 200, kPeak = 1000;                          // cd/m2, where neither the player nor the system says
constexpr VkFormat kBetween = VK_FORMAT_A2B10G10R10_UNORM_PACK32;  // of generated pictures for a window in HDR (kKept)

enum Window { kGame, kSecond };  // the TV picture's; the GamePad picture's on a display or in a window of its own

bool wanted();  // the setting, as it was when the game started
bool live(Window window = kGame);  // it shows HDR now
float highest();  // for the game's cuts: 1 cuts at white. Its finished picture is R11G11B10 with and without HDR and has room for more
bool open_cut(std::string& pixelShader, game_effects::Effect effect);  // highest() comes in the unused fourth number of its uniform

void instance_extensions(std::vector<const char*>& to);
void device_extensions(const std::vector<VkExtensionProperties>& has, std::vector<const char*>& to);
void look_at(Window window, const std::vector<VkSurfaceFormatKHR>& offered);
bool changed(Window window);  // whether the display has HDR, since the last question
bool choose(Window window, const std::vector<VkSurfaceFormatKHR>& offered, VkSurfaceFormatKHR& to);
void refused(Window window, VkResult why);  // the window that choose() asked for
void created(Window window, const VkSurfaceFormatKHR& format, bool on);
void closed(Window window);
void tell_peak(Window window, VkSwapchainKHR swapchain, bool made);  // to the display, when it is another one than before
void push(Window window, float to[4], float scale);  // for present_hdr.frag; `scale`: what the picture's points are multiplied by first
void encode(Window window, float (&colour)[3]);  // a colour for the window's points, as present_hdr.frag does it
}  // namespace gfx::hdr
