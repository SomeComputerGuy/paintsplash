// 60 fps (generated): in-between frames made on the GPU by reprojecting the real frame (reproj.cpp)
#pragma once
#include <functional>

#include "../scene_camera.h"
#include "vk.h"

namespace gfx::rp {
bool enabled();
void set_enabled(bool on, int multiplier = 2);
int multiplier();
bool affordable();
// the graphics chip's time for the pictures in between, per picture of the game; 0 when not measured yet
struct Cost { float fixed, sized; };  // whatever the resolution, and at scale 1
Cost cost();
void forget_cost();
uint64_t scaled_bytes();
int real_slot(int steps);
void note_camera(const scene_camera::View& v);
void lit(Surface* picture, Surface* light, Surface* normals);
void scene_done(Surface* color, Surface* depth, bool uncleared = false);
void scene_ends(Surface* color, Surface* depth);
void scene_over();
Image& scene_depth();
bool copy_into(Image& kept, Image& from, VkImageAspectFlags aspect);
void picture_from(uint32_t addr, bool tv);
struct Shown {
    Screen* picture;
    float rect[4];
    VkExtent2D size;
    VkFormat format;
    bool bright;  // the pictures keep light above white (hdr_range.h)
    float upscale;
    int steps;
    float time[3];
    std::function<void(const bool (&wanted)[3], VkImageView (&to)[3])> take;
    std::function<void(VkCommandBuffer cmd, VkRenderPass pass)> over;
    std::function<VkCommandBuffer(VkCommandBuffer cmd, int made)> done;
};
void record(VkCommandBuffer cmd, const Shown& to);
// Begins a pass over a window picture of the last record(), cleared, for one that was made smaller there
VkRenderPass begin_shown(VkCommandBuffer cmd, VkImageView to, VkExtent2D size);
void forget_image(VkImage img);
void forget_window_views(bool immediate = false);
void sun_maps_changed();  // their size
void destroy();
}  // namespace gfx::rp
