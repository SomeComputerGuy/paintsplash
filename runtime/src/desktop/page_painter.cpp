#include "page_painter.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "../cut_top.h"
#include "../drc_shown.h"
#include "../drc_turn.h"
#include "../runtime.h"

namespace desktop {
namespace {

using namespace std::chrono_literals;
using gfx::R;

constexpr float kFade = 0.4f;
constexpr auto kPatience = 1500ms, kReveal = 250ms;
constexpr uint64_t kKept = 240;

uint32_t dark(uint32_t veil) { return veil >> 24; }

}  // namespace

void PagePainter::open() {
    std::lock_guard lock(mutex_);
    closing_ = false;
    gfx::set_drc_page(this);
}

void PagePainter::close(bool at_once) {
    std::lock_guard lock(mutex_);
    page_ = nullptr;
    ready_ = loading_ = false;
    closing_ = true;
    at_once_ = at_once;
}

void PagePainter::release() {
    retire(target_, std::exchange(frame_, VK_NULL_HANDLE));
    Quads::release();
    if (pass_) gfx::on_complete([pass = std::exchange(pass_, VK_NULL_HANDLE)] { vkDestroyRenderPass(R.device, pass, nullptr); });
    now_ = drawn_ = {};
    painted_ = nullptr;
    last_page_ = nullptr;
    screen_ = -1;
    last_veil_ = 0;
    leaving_ = held_ = stays_ = false;
    last_ = black_ = until_ = {};
}

void PagePainter::set(std::shared_ptr<const ui::Canvas> page, bool ready, bool loading) {
    std::lock_guard lock(mutex_);
    if (page) page_ = std::move(page);
    ready_ = ready;
    loading_ = loading;
}

uint32_t PagePainter::veil(uint32_t game, bool loading, Clock::time_point now) {
    if (dark(game) == 255) {
        black_ = now;
        black_colour_ = game;
        held_ = false;
        until_ = {};
        return game;
    }
    if (loading && now - black_ < kPatience && (held_ || now - black_ < kReveal)) {
        held_ = true;
        until_ = now + kReveal;
        return black_colour_;
    }
    if (now >= until_) return game;
    held_ = false;
    const uint32_t left = (uint32_t)(255 * std::chrono::duration<float>(until_ - now) / std::chrono::duration<float>(kReveal));
    return left > dark(game) ? left << 24 | (black_colour_ & 0xFFFFFF) : game;
}

bool PagePainter::changed() {
    const Clock::time_point now = Clock::now();
    const float dt = std::min(0.1f, std::chrono::duration<float>(now - last_).count());
    last_ = now;
    bool ready, loading;
    std::shared_ptr<const ui::Canvas> page;
    {
        std::lock_guard lock(mutex_);
        ready = ready_;
        loading = loading_;
        if (page_) last_page_ = std::move(page_), page_ = nullptr;
        page = last_page_;
        if (closing_ && (at_once_ || now_.shown <= 0)) {
            closing_ = false;
            gfx::set_drc_page(nullptr);
            release();
            visible_ = false;
            gone_ = true;
            return true;
        }
    }
    const drc_shown::View view = drc_shown::at(~0ull);
    float screen = view.screen;
    if (view.cut & cut_top::kSheet) screen = -1;
    else if (view.cut & cut_top::kBefore) screen = screen_ >= 0 ? 0 : screen_;
    const uint32_t veil = this->veil(view.veil, screen >= 0 && loading, now);
    const bool black = dark(veil) == 255;
    if (dark(veil) != dark(last_veil_)) leaving_ = dark(veil) > dark(last_veil_) && !black;
    last_veil_ = veil;
    if (screen != drc_turn::kHold && !leaving_) screen_ = screen;
    const bool on = page && screen_ >= 0 && (ready || (leaving_ && now_.shown > 0));
    const float step = black || now < until_ ? 1 : dt / kFade;
    if (on || now_.shown < 1 || !gfx::pad_old()) now_.shown = std::clamp(now_.shown + (on ? step : -step), 0.0f, 1.0f);
    stays_ = on && now_.shown >= 1;
    now_.veil = now_.shown > 0 || held_ || now < until_ ? veil : 0;
    now_.page = now_.shown > 0 ? page : nullptr;
    gone_.store(now_.shown <= 0, std::memory_order_relaxed);
    visible_.store(on && now_.shown > 0.5f && dark(veil) < 128, std::memory_order_relaxed);
    return now_.shown < 1 || now_ != drawn_;
}

void PagePainter::prepare() {
    if (now_.shown <= 0 && !now_.veil) return;
    objects();
    if (!pass_) pass_ = pass(kFormat, true);
    if (now_.veil) texture(nullptr);
    if (!now_.page || now_.page == painted_) return;
    const ui::Canvas& page = *now_.page;
    const VkExtent2D size{(uint32_t)page.width(), (uint32_t)page.height()};
    if (target_.image.width != size.width || target_.image.height != size.height) {
        retire(target_, frame_);
        if (!gfx::create_image(target_.image, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, kFormat, size.width, size.height, 1, 1, 1,
                               VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, false, false, false))
            fatal("no memory for the level map (%u x %u)", size.width, size.height);
        target_.view = gfx::make_view(target_.image, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = pass_;
        fi.attachmentCount = 1;
        fi.pAttachments = &target_.view;
        fi.width = size.width;
        fi.height = size.height;
        fi.layers = 1;
        VK_CHECK(vkCreateFramebuffer(R.device, &fi, nullptr, &frame_));
    }
    count_++;
    for (const ui::Batch& b : page.batches()) texture(b.image);
    gfx::prepare(target_.image, gfx::Use::COLOR);
    gfx::end_pass();
    VkCommandBuffer cmd = gfx::command_buffer();
    const VkClearValue clear{};
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = pass_;
    bi.framebuffer = frame_;
    bi.renderArea = {{0, 0}, size};
    bi.clearValueCount = 1;
    bi.pClearValues = &clear;
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    bind(cmd, pass_, kFormat, size);
    paint(cmd, page, size);
    vkCmdEndRenderPass(cmd);
    gfx::prepare(target_.image, gfx::Use::SAMPLED);
    painted_ = now_.page;
    forget(kKept);
}

void PagePainter::draw(VkCommandBuffer cmd, VkRenderPass pass, VkFormat format, VkExtent2D size) {
    drawn_ = now_;
    if (now_.shown <= 0 && !now_.veil) return;
    bind(cmd, pass, format, size);
    const auto fill = [&](VkImageView view, uint32_t colour) {
        const float w = (float)size.width, h = (float)size.height, wide = std::min(w, h * 16 / 9), high = std::min(h, w * 9 / 16), x = std::round((w - wide) / 2), y = std::round((h - high) / 2);
        const ui::Vertex a{x, y, 0, 0, colour}, b{x + wide, y, 1, 0, colour}, c{x + wide, y + high, 1, 1, colour}, d{x, y + high, 0, 1, colour};
        quads(cmd, view, {a, b, c, a, c, d});
    };
    if (now_.shown > 0) fill(target_.view, (uint32_t)std::lround(255 * now_.shown) << 24 | 0xFFFFFF);
    if (now_.veil) fill(texture(nullptr).view, now_.veil);
}

}  // namespace desktop
