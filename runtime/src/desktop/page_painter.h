#pragma once
#include <chrono>
#include <memory>
#include <mutex>

#include "quads.h"

namespace desktop {

class PagePainter : public gfx::DrcPage, Quads {
public:
    void open();
    // the page goes as it came, or `at_once` where no window shows it; then everything is given back, on the thread that draws
    void close(bool at_once);
    void set(std::shared_ptr<const ui::Canvas> page, bool ready, bool loading);
    bool gone() const { return gone_.load(std::memory_order_relaxed); }  // nothing of the page is seen
    bool visible() const { return visible_.load(std::memory_order_relaxed); }

    bool changed() override;
    void prepare() override;
    bool covers() const override { return now_.shown >= 1 || now_.veil >> 24 == 255; }
    bool stays() const override { return stays_; }
    void draw(VkCommandBuffer cmd, VkRenderPass pass, VkFormat format, VkExtent2D size) override;

private:
    using Clock = std::chrono::steady_clock;
    struct Shown {
        std::shared_ptr<const ui::Canvas> page;
        float shown = 0;
        uint32_t veil = 0;
        bool operator==(const Shown&) const = default;
    };
    uint32_t veil(uint32_t game, bool loading, Clock::time_point now);
    void release();

    std::mutex mutex_;
    std::shared_ptr<const ui::Canvas> page_;
    bool ready_ = false, loading_ = false, closing_ = false, at_once_ = false;
    std::atomic<bool> visible_{false}, gone_{true};

    std::shared_ptr<const ui::Canvas> last_page_;  // only the thread that draws uses it
    Shown now_, drawn_;
    float screen_ = -1;
    uint32_t last_veil_ = 0;
    bool leaving_ = false, held_ = false, stays_ = false;
    uint32_t black_colour_ = 0;
    Clock::time_point last_{}, black_{}, until_{};

    VkRenderPass pass_ = VK_NULL_HANDLE;
    Texture target_;
    VkFramebuffer frame_ = VK_NULL_HANDLE;
    std::shared_ptr<const ui::Canvas> painted_;
};

}  // namespace desktop
