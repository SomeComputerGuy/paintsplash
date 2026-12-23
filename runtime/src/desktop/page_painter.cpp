#include "page_painter.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "../cut_top.h"
#include "../drc_shown.h"
#include "../drc_turn.h"
#include "../runtime.h"

namespace desktop {
namespace {

using namespace std::chrono_literals;
using gfx::R;

constexpr uint32_t kVertex[] = {
#include "page.vert.inc"
};
constexpr uint32_t kFragment[] = {
#include "page.frag.inc"
};
constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr float kFade = 0.4f;
constexpr auto kPatience = 1500ms, kReveal = 250ms;
constexpr uint64_t kKept = 240;

uint32_t dark(uint32_t veil) { return veil >> 24; }

}  // namespace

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
        page = page_;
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
    now_.shown = std::clamp(now_.shown + (on ? step : -step), 0.0f, 1.0f);
    now_.veil = now_.shown > 0 || held_ || now < until_ ? veil : 0;
    now_.page = now_.shown > 0 ? page : nullptr;
    visible_.store(on && now_.shown > 0.5f && dark(veil) < 128, std::memory_order_relaxed);
    return now_.shown < 1 || now_ != drawn_;
}

void PagePainter::objects() {
    if (layout_) return;
    const auto module = [](const uint32_t* code, size_t size) {
        VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        ci.codeSize = size;
        ci.pCode = code;
        VkShaderModule m;
        VK_CHECK(vkCreateShaderModule(R.device, &ci, nullptr, &m));
        return m;
    };
    vertex_ = module(kVertex, sizeof kVertex);
    fragment_ = module(kFragment, sizeof kFragment);
    const VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dl.bindingCount = 1;
    dl.pBindings = &b;
    VK_CHECK(vkCreateDescriptorSetLayout(R.device, &dl, nullptr, &set_layout_));
    const VkPushConstantRange pc{VK_SHADER_STAGE_VERTEX_BIT, 0, 8};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &set_layout_;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &pc;
    VK_CHECK(vkCreatePipelineLayout(R.device, &pl, nullptr, &layout_));
    VkAttachmentDescription a{};
    a.format = kFormat;
    a.samples = VK_SAMPLE_COUNT_1_BIT;
    a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    const VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sp{};
    sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sp.colorAttachmentCount = 1;
    sp.pColorAttachments = &ref;
    VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rp.attachmentCount = 1;
    rp.pAttachments = &a;
    rp.subpassCount = 1;
    rp.pSubpasses = &sp;
    VK_CHECK(vkCreateRenderPass(R.device, &rp, nullptr, &pass_));
}

VkPipeline PagePainter::pipeline(VkRenderPass pass, VkFormat format) {
    VkPipeline& p = pipelines_[(int)format];
    if (p) return p;
    VkPipelineShaderStageCreateInfo st[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    st[0].module = vertex_;
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    st[1].module = fragment_;
    st[0].pName = st[1].pName = "main";
    const VkVertexInputBindingDescription vb{0, sizeof(ui::Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription va[] = {{0, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ui::Vertex, x)},
                                                    {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ui::Vertex, u)},
                                                    {2, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(ui::Vertex, color)}};
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount = 1;
    vi.pVertexBindingDescriptions = &vb;
    vi.vertexAttributeDescriptionCount = 3;
    vi.pVertexAttributeDescriptions = va;
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState ba{};
    ba.blendEnable = VK_TRUE;
    ba.srcColorBlendFactor = ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    ba.dstColorBlendFactor = ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    ba.colorWriteMask = 0xF;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1;
    cb.pAttachments = &ba;
    const VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    ds.dynamicStateCount = 2;
    ds.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pi.stageCount = 2;
    pi.pStages = st;
    pi.pVertexInputState = &vi;
    pi.pInputAssemblyState = &ia;
    pi.pViewportState = &vp;
    pi.pRasterizationState = &rs;
    pi.pMultisampleState = &ms;
    pi.pColorBlendState = &cb;
    pi.pDynamicState = &ds;
    pi.layout = layout_;
    pi.renderPass = pass;
    VK_CHECK(gfx::create_graphics_pipeline(&pi, &p));
    return p;
}

void PagePainter::retire(Texture& t, VkFramebuffer frame) {
    if (t.image.image)
        gfx::on_complete([image = t.image.image, alloc = t.image.alloc, view = t.view, frame] {
            if (frame) vkDestroyFramebuffer(R.device, frame, nullptr);
            vkDestroyImageView(R.device, view, nullptr);
            vmaDestroyImage(R.vma, image, alloc);
        });
    t = {};
}

PagePainter::Texture& PagePainter::texture(const ui::ImagePtr& image) {
    static const ui::ImagePtr white = std::make_shared<ui::Image>(1, 1, std::vector<uint8_t>(4, 255));
    const ui::Image& from = image ? *image : *white;
    Texture& t = textures_[from.id];
    t.used = count_;
    if (t.view) return t;
    if (!gfx::create_image(t.image, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, kFormat, from.w, from.h, 1, 1, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, false, false, false))
        fatal("no memory for a picture of the level map (%d x %d)", from.w, from.h);
    const gfx::Upload data = gfx::upload(from.pixels.data(), from.pixels.size());
    gfx::prepare(t.image, gfx::Use::COPY_DST);
    gfx::end_pass();
    VkBufferImageCopy copy{};
    copy.bufferOffset = data.offset;
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {(uint32_t)from.w, (uint32_t)from.h, 1};
    vkCmdCopyBufferToImage(gfx::command_buffer(), data.buf, t.image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    gfx::prepare(t.image, gfx::Use::SAMPLED);
    t.view = gfx::make_view(t.image, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
    return t;
}

void PagePainter::bind(VkCommandBuffer cmd, VkRenderPass pass, VkFormat format, VkExtent2D size) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline(pass, format));
    const VkViewport vp{0, 0, (float)size.width, (float)size.height, 0, 1};
    const VkRect2D all{{0, 0}, size};
    const float scale[] = {(float)size.width, (float)size.height};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &all);
    vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof scale, scale);
}

void PagePainter::quads(VkCommandBuffer cmd, VkImageView view, const std::vector<ui::Vertex>& vertices) {
    if (vertices.empty()) return;
    const VkDescriptorSet set = gfx::alloc_descriptor_set(set_layout_);
    const VkDescriptorImageInfo ii{R.linearClamp, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &ii;
    vkUpdateDescriptorSets(R.device, 1, &w, 0, nullptr);
    const gfx::Upload data = gfx::upload(vertices.data(), vertices.size() * sizeof vertices[0]);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &set, 0, nullptr);
    vkCmdBindVertexBuffers(cmd, 0, 1, &data.buf, &data.offset);
    vkCmdDraw(cmd, (uint32_t)vertices.size(), 1, 0, 0);
}

void PagePainter::prepare() {
    objects();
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
    for (const ui::Batch& b : page.batches()) {
        const int x = (int)b.clip.x, y = (int)b.clip.y;
        const VkRect2D clip{{x, y}, {(uint32_t)std::max(0, (int)std::ceil(b.clip.right()) - x), (uint32_t)std::max(0, (int)std::ceil(b.clip.bottom()) - y)}};
        vkCmdSetScissor(cmd, 0, 1, &clip);
        quads(cmd, texture(b.image).view, b.vertices);
    }
    vkCmdEndRenderPass(cmd);
    gfx::prepare(target_.image, gfx::Use::SAMPLED);
    painted_ = now_.page;
    for (auto it = textures_.begin(); it != textures_.end();) {
        if (count_ - it->second.used <= kKept) {
            ++it;
            continue;
        }
        retire(it->second);
        it = textures_.erase(it);
    }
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
