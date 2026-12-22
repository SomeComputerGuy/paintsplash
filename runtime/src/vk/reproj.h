// 60 fps (generated): in-between frames made on the GPU by reprojecting the real frame (reproj.cpp)
#pragma once
#include <vector>

#include "vk.h"

namespace gfx::rp {
bool enabled();
void set_enabled(bool on, int multiplier = 2);
int multiplier();
int real_slot(int steps);
// render thread: the frame's camera (OP_FRAMEGEN_CAMERA) and the start of a layout (OP_LAYOUT_ROOT)
void note_camera(const float eye[3], const float center[3], const float up[3], float fovy, float znear, float zfar);
void layout_root(const uint32_t* regs, bool tv);
void keep_depth(Surface* s);
// window-sized pictures, as fg::resize / fg::record / fg::view_of (vk_device.cpp present_frame_fg):
// record() returns `steps` pictures in the order they are shown: the real one (a copy of `comp`) at
// real_slot(steps), generated ones around it; the real one alone when none could be generated
bool resize(uint32_t w, uint32_t h);
std::vector<const Image*> record(VkCommandBuffer cmd, const Image& comp, VkImageView compView, const float tvRect[4], float upscale, bool generate, int steps);
VkImageView view_of(const Image* img);
void destroy();
}  // namespace gfx::rp
