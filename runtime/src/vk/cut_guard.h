#pragma once
#include <vector>

#include "vk.h"

namespace gfx::cut {
void resize(const std::vector<VkImageView>& frames, const std::vector<VkImageView>& made);
bool compare(VkCommandBuffer cmd, size_t now, size_t before);
void hold(VkCommandBuffer cmd, size_t before, const std::vector<size_t>& made);
void release();
void destroy();
}
