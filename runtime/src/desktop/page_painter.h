#pragma once
#include <chrono>
#include <memory>
#include <mutex>
#include <unordered_map>

#include "../ui/canvas.h"
#include "../vk/vk.h"

namespace desktop {

class PagePainter : public gfx::DrcPage {
public:
    void set(std::shared_ptr<const ui::Canvas> page, bool ready, bool loading);
    bool visible() const { return visible_.load(std::memory_order_relaxed); }

    bool changed() override;
    void prepare() override;
    bool covers() const override { return now_.shown >= 1 || now_.veil >> 24 == 255; }
    void draw(VkCommandBuffer cmd, VkRenderPass pass, VkFormat format, VkExtent2D size) override;

private:
    using Clock = std::chrono::steady_clock;
    struct Texture {
        gfx::Image image;
        VkImageView view = VK_NULL_HANDLE;
        uint64_t used = 0;
    };
    struct Shown {
        std::shared_ptr<const ui::Canvas> page;
        float shown = 0;
        uint32_t veil = 0;
        bool operator==(const Shown&) const = default;
    };
    uint32_t veil(uint32_t game, bool loading, Clock::time_point now);
    void objects();
    VkPipeline pipeline(VkRenderPass pass, VkFormat format);
    Texture& texture(const ui::ImagePtr& image);
    void bind(VkCommandBuffer cmd, VkRenderPass pass, VkFormat format, VkExtent2D size);
    void quads(VkCommandBuffer cmd, VkImageView view, const std::vector<ui::Vertex>& vertices);
    static void retire(Texture& t, VkFramebuffer frame = VK_NULL_HANDLE);

    std::mutex mutex_;
    std::shared_ptr<const ui::Canvas> page_;
    bool ready_ = false, loading_ = false;
    std::atomic<bool> visible_{false};

    Shown now_, drawn_;
    float screen_ = -1;
    uint32_t last_veil_ = 0;
    bool leaving_ = false, held_ = false;
    uint32_t black_colour_ = 0;
    Clock::time_point last_{}, black_{}, until_{};

    VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkShaderModule vertex_ = VK_NULL_HANDLE, fragment_ = VK_NULL_HANDLE;
    VkRenderPass pass_ = VK_NULL_HANDLE;
    std::unordered_map<int, VkPipeline> pipelines_;
    std::unordered_map<uint64_t, Texture> textures_;
    Texture target_;
    VkFramebuffer frame_ = VK_NULL_HANDLE;
    std::shared_ptr<const ui::Canvas> painted_;
    uint64_t count_ = 0;
};

}  // namespace desktop
