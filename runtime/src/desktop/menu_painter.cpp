#include "menu_painter.h"

#include "../gx2/gx2_cmd.h"

namespace desktop {
namespace {

constexpr uint64_t kKept = 120;

}  // namespace

void MenuPainter::show(std::shared_ptr<const ui::Canvas> page, float share) {
    {
        std::lock_guard lock(mutex_);
        page_ = std::move(page);
        share_ = share;
        taken_ = false;
    }
    place_(this);
    gx2::show_page();
}

bool MenuPainter::changed() {
    std::lock_guard lock(mutex_);
    if (!page_ && now_) {
        count_++;
        forget(0);
    }
    now_ = page_;
    now_share_ = share_;
    taken_ = true;
    return true;
}

void MenuPainter::prepare() {
    objects();
    count_++;
    for (const ui::Batch& b : now_->batches()) texture(b.image);
    forget(kKept);
}

void MenuPainter::draw(VkCommandBuffer cmd, VkRenderPass pass, VkFormat format, VkExtent2D size) {
    bind(cmd, pass, format, size, now_.get());
    paint(cmd, *now_, size);
}

}  // namespace desktop
