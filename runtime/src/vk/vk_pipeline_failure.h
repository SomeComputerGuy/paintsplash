// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <cstdint>
#include <vulkan/vulkan.h>

namespace gfx {
inline bool recoverable_pipeline_failure(VkResult result) {
    return result != VK_SUCCESS && result != VK_ERROR_OUT_OF_HOST_MEMORY &&
           result != VK_ERROR_OUT_OF_DEVICE_MEMORY && result != VK_ERROR_DEVICE_LOST;
}
}
