#include "quads.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>

#include "../runtime.h"

namespace desktop {
namespace {

using gfx::R;

constexpr uint32_t kVertex[] = {
#include "page.vert.inc"
};
constexpr uint32_t kFragment[] = {
#include "page.frag.inc"
};

}  // namespace

void Quads::objects() {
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
}

VkRenderPass Quads::pass(VkFormat format, bool clear) {
    VkAttachmentDescription a{};
    a.format = format;
    a.samples = VK_SAMPLE_COUNT_1_BIT;
    a.loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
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
    VkRenderPass pass;
    VK_CHECK(vkCreateRenderPass(R.device, &rp, nullptr, &pass));
    return pass;
}

VkPipeline Quads::pipeline(VkRenderPass pass, VkFormat format) {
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

void Quads::retire(Texture& t, VkFramebuffer frame) {
    if (t.image.image)
        gfx::on_complete([image = t.image.image, alloc = t.image.alloc, view = t.view, frame] {
            if (frame) vkDestroyFramebuffer(R.device, frame, nullptr);
            vkDestroyImageView(R.device, view, nullptr);
            vmaDestroyImage(R.vma, image, alloc);
        });
    t = {};
}

Quads::Texture& Quads::texture(const ui::ImagePtr& image) {
    static const ui::ImagePtr white = std::make_shared<ui::Image>(1, 1, std::vector<uint8_t>(4, 255));
    const ui::Image& from = image ? *image : *white;
    Texture& t = textures_[from.id];
    t.used = count_;
    if (t.view) return t;
    t.of = image ? image : white;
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

void Quads::bind(VkCommandBuffer cmd, VkRenderPass pass, VkFormat format, VkExtent2D size, const ui::Canvas* canvas) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline(pass, format));
    const VkViewport vp{0, 0, (float)size.width, (float)size.height, 0, 1};
    const VkRect2D all{{0, 0}, size};
    const float scale[] = {canvas ? canvas->width() : (float)size.width, canvas ? canvas->height() : (float)size.height};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &all);
    vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof scale, scale);
}

void Quads::quads(VkCommandBuffer cmd, VkImageView view, const std::vector<ui::Vertex>& vertices) {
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

void Quads::forget(uint64_t kept) {
    std::erase_if(textures_, [&](auto& t) {
        if (count_ - t.second.used <= kept && !t.second.of.expired()) return false;
        retire(t.second);
        return true;
    });
}

void Quads::release() {
    for (auto& t : textures_) retire(t.second);
    textures_.clear();
    if (!layout_) return;
    std::vector<VkPipeline> pipelines;
    for (const auto& p : pipelines_) pipelines.push_back(p.second);
    pipelines_.clear();
    gfx::on_complete([pipelines, layout = std::exchange(layout_, VK_NULL_HANDLE), set = std::exchange(set_layout_, VK_NULL_HANDLE), vertex = std::exchange(vertex_, VK_NULL_HANDLE), fragment = std::exchange(fragment_, VK_NULL_HANDLE)] {
        for (const VkPipeline p : pipelines) vkDestroyPipeline(R.device, p, nullptr);
        vkDestroyPipelineLayout(R.device, layout, nullptr);
        vkDestroyDescriptorSetLayout(R.device, set, nullptr);
        vkDestroyShaderModule(R.device, vertex, nullptr);
        vkDestroyShaderModule(R.device, fragment, nullptr);
    });
}

void Quads::paint(VkCommandBuffer cmd, const ui::Canvas& canvas, VkExtent2D size) {
    const float kx = (float)size.width / canvas.width(), ky = (float)size.height / canvas.height();
    for (const ui::Batch& b : canvas.batches()) {
        const int x = (int)(b.clip.x * kx), y = (int)(b.clip.y * ky);
        const VkRect2D clip{{x, y}, {(uint32_t)std::max(0, (int)std::ceil(b.clip.right() * kx) - x), (uint32_t)std::max(0, (int)std::ceil(b.clip.bottom() * ky) - y)}};
        vkCmdSetScissor(cmd, 0, 1, &clip);
        quads(cmd, texture(b.image).view, b.vertices);
    }
}

}  // namespace desktop
