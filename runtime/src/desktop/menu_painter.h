#pragma once
#include <atomic>
#include <memory>
#include <mutex>

#include "quads.h"

namespace desktop {

class MenuPainter : public gfx::DrcPage, Quads {
public:
    explicit MenuPainter(void (*place)(gfx::DrcPage*) = gfx::set_page) : place_(place) {}
    void show(std::shared_ptr<const ui::Canvas> page, float share = 1);
    bool taken() const { return taken_; }

    bool changed() override;
    void prepare() override;
    bool covers() const override { return now_ != nullptr; }
    float share() const override { return now_share_; }
    void draw(VkCommandBuffer cmd, VkRenderPass pass, VkFormat format, VkExtent2D size) override;

private:
    void (*const place_)(gfx::DrcPage*);
    std::mutex mutex_;
    std::shared_ptr<const ui::Canvas> page_, now_;
    float share_ = 1, now_share_ = 1;
    std::atomic<bool> taken_{true};
};

}  // namespace desktop
