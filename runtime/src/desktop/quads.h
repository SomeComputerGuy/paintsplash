#pragma once
#include <unordered_map>

#include "../ui/canvas.h"
#include "../vk/vk.h"

namespace desktop {

class Quads {
protected:
    struct Texture {
        gfx::Image image;
        VkImageView view = VK_NULL_HANDLE;
        uint64_t used = 0;
        std::weak_ptr<const ui::Image> of;
    };
    static constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;
    void objects();
    VkRenderPass pass(VkFormat format, bool clear);
    Texture& texture(const ui::ImagePtr& image);
    void forget(uint64_t kept);  // what was not used for so many pictures, and what nobody has any more
    void release();              // everything; it is made again when it is needed
    void paint(VkCommandBuffer cmd, const ui::Canvas& canvas, VkExtent2D size);
    void bind(VkCommandBuffer cmd, VkRenderPass pass, VkFormat format, VkExtent2D size, const ui::Canvas* canvas = nullptr);
    void quads(VkCommandBuffer cmd, VkImageView view, const std::vector<ui::Vertex>& vertices);
    static void retire(Texture& t, VkFramebuffer frame = VK_NULL_HANDLE);

    std::unordered_map<uint64_t, Texture> textures_;
    uint64_t count_ = 0;

private:
    VkPipeline pipeline(VkRenderPass pass, VkFormat format);

    VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkShaderModule vertex_ = VK_NULL_HANDLE, fragment_ = VK_NULL_HANDLE;
    std::unordered_map<int, VkPipeline> pipelines_;
};

}  // namespace desktop
