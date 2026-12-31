// Graphics > Colours and sharpness: over the 3D picture, before the game draws its counters and texts on it
#pragma once
#include "vk.h"

namespace gfx::looks {

struct Colours {
    float sharp = 0, saturation = 1, brightness = 1, contrast = 1, gamma = 1;
    bool recolours() const { return saturation != 1 || brightness != 1 || contrast != 1 || gamma != 1; }
    bool operator==(const Colours&) const = default;
    bool any() const { return sharp > 0 || recolours(); }
};
Colours colours();

using Frame = VkFramebuffer (*)(VkRenderPass, const VkImageView*, uint32_t, uint32_t, uint32_t);
// `to`, as large as `from`, gets the picture anew; `linear`: it is linear light, else display encoded
void colour(Image& from, Image& to, bool linear, Frame frame);

}  // namespace gfx::looks
