#pragma once
#include <functional>

#include "vk.h"

namespace gfx::between {
struct Found {
    bool ahead = false, back = false;
};
struct Curve {
    float exposure = 1, white = 1, key = 1;
};
void drawn_from(const uint32_t* registers, uint32_t values);
Found gather(uint64_t frame, int ways, bool steady);
bool draw_solids(VkCommandBuffer cmd, float time);
bool any_over();
void draw_over(VkCommandBuffer cmd, Image& light, float time, const std::function<void(VkRenderPass, uint32_t, Image*)>& ground);
Image& through_mist(VkCommandBuffer cmd, Image& light, float time);
struct Pictures {
    Image *before = nullptr, *after = nullptr, *now = nullptr, *then = nullptr;
};
Pictures pictures();
Curve curve();
void drop();
}
