#pragma once
#include "vk.h"

namespace gfx::moving {
struct Push { float v[8][4]{}; };
struct Passes {
    VkRenderPass ids = VK_NULL_HANDLE, picture = VK_NULL_HANDLE;
    VkDescriptorSetLayout inputs = VK_NULL_HANDLE;
    const char *idShader = nullptr, *pictureShader = nullptr;
};
enum Way { AHEAD, BACK };
struct Found {
    uint32_t count = 0;
    bool ahead = false, back = false;
};
void use(const Passes& p);
void scene_done(uint32_t depth);
Found gather(uint64_t frame, const float eye[3], float pixel, int ways);
void draw_ids(VkCommandBuffer cmd, VkDescriptorSet inputs, uint32_t w, uint32_t h);
void draw_picture(VkCommandBuffer cmd, VkDescriptorSet inputs, Push push, Way way, float time, float w, float h, const VkViewport& shown, bool figures);
}
