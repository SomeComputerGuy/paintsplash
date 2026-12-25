// 60 fps (generated): in-between frames made on the GPU by reprojecting the real frame (reproj.cpp)
#pragma once
#include <vector>

#include "../scene_camera.h"
#include "vk.h"

namespace gfx::rp {
bool enabled();
void set_enabled(bool on, int multiplier = 2);
int multiplier();
bool affordable();
int real_slot(int steps);
void note_camera(const scene_camera::View& v);
void lit(Surface* picture, Surface* light, Surface* normals);
void drawn_into(Surface* const* colors);
void scene_done(Surface* color, Surface* depth, bool cleared, bool uncleared = false);
void scene_ends(Surface* color, Surface* depth);
void scene_over();
Image& scene_depth();
bool copy_into(Image& kept, Image& from, VkImageAspectFlags aspect);
void picture_from(uint32_t addr, bool tv);
// window-sized pictures, as fg::resize / fg::record / fg::view_of (vk_device.cpp present_frame_fg):
// record() returns `steps` pictures in the order they are shown: the real one (drawn before into real_views()[next_real()]) at
// real_slot(steps), generated ones around it; the real one alone when none could be generated
bool resize(uint32_t w, uint32_t h);
std::vector<VkImageView> real_views();
int next_real();
std::vector<const Image*> record(VkCommandBuffer cmd, Screen& pic, const float picRect[4], const VkRect2D& window, float upscale, bool generate, int steps);
VkImageView view_of(const Image* img);
void destroy();
}  // namespace gfx::rp
