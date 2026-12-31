#include "reproj.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <mutex>
#include <numeric>
#include <string>
#include <vector>

#include "between_draws.h"
#include "hdr.h"
#include "looks.h"
#include "moving_draws.h"
#include "native_rate.h"
#include "reproj_shaders.h"
#include "runtime.h"
#include "still_picture.h"
#include "vk_compile_journal.h"

namespace gfx::rp {
namespace {

// a render target of the generation passes (GENERAL once drawn)
struct Target {
    Image img;
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer fb = VK_NULL_HANDLE;
    VkRect2D used{};
};

using Push = moving::Push;

struct Grid {
    uint32_t at[80][4] = {};
};

struct Pair {
    Image img[2];
    VkImageView view[2] = {};
    VkFramebuffer fb = VK_NULL_HANDLE, first = VK_NULL_HANDLE;
    uint32_t width = 0, height = 0;
};

struct Cam {
    scene_camera::View view{};
    uint64_t frame = 0;
    bool valid = false;
};

enum Skip { STILL, CUT, NO_CAMERA, NO_SCENE, OTHER_PICTURE, SKIPS };

struct Motion {
    float axis[3] = {}, angle = 0, move[3] = {};
    bool known = false, on = false;
    Skip why = NO_CAMERA;
};

struct State {
    std::atomic<bool> enabled{false};
    std::mutex mu;
    Cam after, now, before;
    int multiplier = 2;
    KeptImage scene, depth;
    bool rests = false;
    uint64_t sceneFrame = ~0ull, endingFrame = ~0ull, clearedFrame = ~0ull;
    Surface *endingColor = nullptr, *endingDepth = nullptr;
    uint32_t sceneAddr = 0, tvAddr = 0, drcAddr = 0;
    VkRenderPass pass = VK_NULL_HANDLE, maskPass = VK_NULL_HANDLE, nearPass = VK_NULL_HANDLE, scenePass = VK_NULL_HANDLE, idPass = VK_NULL_HANDLE, idAgainPass = VK_NULL_HANDLE, movingPass = VK_NULL_HANDLE, clearedPass = VK_NULL_HANDLE, lightPass = VK_NULL_HANDLE;
    VkFormat sceneFormat = VK_FORMAT_UNDEFINED;
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    struct Made { const char* src; VkRenderPass pass; VkPipeline pipe; };
    std::vector<Made> pipelines;
    VkSampler nearest = VK_NULL_HANDLE;
    Target hudMask, nearer, tiles, tilesAround, ids, free, again, then;
    Pair maps, lit, deep;
    KeptImage light, normals, bare;
    uint64_t litFrame = ~0ull;
    std::vector<VkRect2D> litAreas;
    Grid kept;
    VkRenderPass castPass = VK_NULL_HANDLE, litPass = VK_NULL_HANDLE, coverPass = VK_NULL_HANDLE, deepPass = VK_NULL_HANDLE;
    Image order;
    VkImageView orderView = VK_NULL_HANDLE;
    struct CachedView { VkImage img; VkImageAspectFlags aspect; VkImageView view; };
    struct CachedFb { VkRenderPass pass; VkImageView v0, v1; uint32_t w, h; VkFramebuffer fb; };
    std::vector<CachedView> viewCache;
    std::mutex fbMutex;
    std::vector<CachedFb> fbCache;
    uint64_t generated = 0, withCoverage = 0, skipped[SKIPS] = {};
    VkQueryPool queries = VK_NULL_HANDLE;
    uint64_t timeMask = ~0ull;
    bool timed[3] = {};
    float timedScale[3] = {};
    uint64_t asked = 0;
    double gpuMs = 0;
    int gpuSamples = 0;
} S;

// the passes that draw the finished pictures; a window that goes into or out of HDR changes format and shaders
struct Window {
    VkFormat format;
    bool bright;
    VkRenderPass pass, movingPass, clearedPass;
};
std::vector<Window> g_windows;  // kept: a pass's address must never come back with another format
bool g_bright = false;

VkShaderModule module(const char* src, bool vertex, uint64_t* journalIdOut) {
    std::vector<uint32_t> spirv;
    std::string log;
    const std::string text = hdr::with_light_range(src, g_bright);
    if (!compile_glsl(text.c_str(), vertex, spirv, log)) {
        LOG("[framegen] shader failed: %s", log.c_str());
        return VK_NULL_HANDLE;
    }
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = spirv.size() * 4;
    ci.pCode = spirv.data();
    VkShaderModule m = VK_NULL_HANDLE;
    const uint64_t journalId = compile_journal::module_id(spirv.data(), spirv.size() * 4);
    if (journalIdOut) *journalIdOut = journalId;
    if (compile_journal::left_out(compile_journal::kModule, journalId)) return VK_NULL_HANDLE;
    VkResult r;
    {
        compile_journal::Scope journal(compile_journal::kModule, journalId);
        r = vkCreateShaderModule(R.device, &ci, nullptr, &m);
    }
    if (r != VK_SUCCESS) return VK_NULL_HANDLE;
    return m;
}

constexpr VkFormat kOrderFormat = VK_FORMAT_D32_SFLOAT;

VkRenderPass create_pass(VkFormat format, bool shown, bool cleared = false, bool ordered = false, bool again = false) {
    VkAttachmentDescription both[2]{};
    VkAttachmentDescription& a = both[0];
    a.format = format;
    a.samples = VK_SAMPLE_COUNT_1_BIT;
    a.loadOp = cleared ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.finalLayout = shown ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    if (again) a.initialLayout = a.finalLayout;
    VkAttachmentDescription& z = both[1];
    z.format = kOrderFormat;
    z.samples = VK_SAMPLE_COUNT_1_BIT;
    z.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    z.storeOp = z.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    z.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    z.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    const VkAttachmentReference zref{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sp{};
    sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sp.colorAttachmentCount = 1;
    sp.pColorAttachments = &ref;
    if (ordered) sp.pDepthStencilAttachment = &zref;
    VkSubpassDependency deps[4] = {
        {VK_SUBPASS_EXTERNAL, 0, VkPipelineStageFlags(shown ? VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT), VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0},
        // the sampled images were written by earlier passes and copies
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
         VK_ACCESS_SHADER_READ_BIT, 0},
        {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
         VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0},
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
         VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, 0}};
    VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rp.attachmentCount = ordered ? 2 : 1;
    rp.pAttachments = both;
    rp.subpassCount = 1;
    rp.pSubpasses = &sp;
    rp.dependencyCount = ordered ? 4 : 3;
    rp.pDependencies = deps;
    VkRenderPass pass = VK_NULL_HANDLE;
    VK_CHECK(vkCreateRenderPass(R.device, &rp, nullptr, &pass));
    return pass;
}

constexpr int kInputs = 13;
constexpr VkFormat kLitFormats[2] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM}, kDeepFormats[2] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8_UNORM};
VkRenderPass shade_pass(uint32_t colors, const VkFormat* formats);

void use_window(VkFormat format, bool bright) {
    auto w = std::find_if(g_windows.begin(), g_windows.end(), [&](const Window& w) { return w.format == format && w.bright == bright; });
    if (w == g_windows.end()) w = g_windows.insert(w, {format, bright, create_pass(format, true), create_pass(format, true, false, true), create_pass(format, true, true)});
    if (S.pass == w->pass) return;
    S.pass = w->pass;
    S.movingPass = w->movingPass;
    S.clearedPass = w->clearedPass;
    g_bright = bright;
    moving::use({S.idPass, S.movingPass, S.dsl, kId, kGenMoving, S.castPass, kCast, kCastAgain, bright});
}

void make_passes() {
    if (S.maskPass) return;
    S.maskPass = create_pass(VK_FORMAT_R8G8B8A8_UNORM, false);
    S.nearPass = create_pass(VK_FORMAT_R16G16_SFLOAT, false);
    S.idPass = create_pass(VK_FORMAT_R8G8_UNORM, false, true);
    S.idAgainPass = create_pass(VK_FORMAT_R8G8_UNORM, false, true, false, true);
    S.castPass = shade_pass(0, &kOrderFormat);
    S.litPass = shade_pass(2, kLitFormats);
    S.coverPass = shade_pass(1, kLitFormats);
    S.deepPass = shade_pass(2, kDeepFormats);
    VkDescriptorSetLayoutBinding b[kInputs + 1];
    for (uint32_t i = 0; i < kInputs; i++) b[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo dci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    b[kInputs] = {kInputs, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    dci.bindingCount = kInputs + 1;
    dci.pBindings = b;
    VK_CHECK(vkCreateDescriptorSetLayout(R.device, &dci, nullptr, &S.dsl));
    VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo lci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    lci.setLayoutCount = 1;
    lci.pSetLayouts = &S.dsl;
    lci.pushConstantRangeCount = 1;
    lci.pPushConstantRanges = &push;
    VK_CHECK(vkCreatePipelineLayout(R.device, &lci, nullptr, &S.layout));

    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = si.minFilter = VK_FILTER_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod = 0;
    VK_CHECK(vkCreateSampler(R.device, &si, nullptr, &S.nearest));
}

// a full-screen pass's pipeline (the shared render pass and layout) for fragment shader `src`
VkPipeline create_pipeline(const char* src, VkRenderPass pass, uint32_t outputs = 1) {
    uint64_t vsId, fsId;
    VkShaderModule vs = module(kVertex, true, &vsId), fs = module(src, false, &fsId);
    if (!vs || !fs) {
        if (vs) vkDestroyShaderModule(R.device, vs, nullptr);
        if (fs) vkDestroyShaderModule(R.device, fs, nullptr);
        return VK_NULL_HANDLE;
    }
    VkPipelineShaderStageCreateInfo stages[2]{};
    for (int i = 0; i < 2; i++) {
        stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        stages[i].module = i ? fs : vs;
        stages[i].pName = "main";
    }
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend[8]{};
    blend[0].colorWriteMask = blend[1].colorWriteMask = 15;
    if (src == kCover) blend[1].colorWriteMask = 0;
    if (src == kSpot) blend[0].colorWriteMask = 0, blend[1] = {VK_TRUE, VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ZERO, VK_BLEND_OP_ADD, VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_FACTOR_ZERO, VK_BLEND_OP_ADD, 15};
    VkPipelineDepthStencilStateCreateInfo zs{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    VkPipelineColorBlendStateCreateInfo bs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    bs.attachmentCount = pass == S.litPass || pass == S.deepPass ? 2 : outputs;
    bs.pAttachments = blend;
    VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    ds.dynamicStateCount = 2;
    ds.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo ci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    ci.stageCount = 2;
    ci.pStages = stages;
    ci.pVertexInputState = &vi;
    ci.pInputAssemblyState = &ia;
    ci.pViewportState = &vp;
    ci.pRasterizationState = &rs;
    ci.pMultisampleState = &ms;
    zs.depthWriteEnable = src == kLightDeep;
    zs.depthTestEnable = pass == S.movingPass || zs.depthWriteEnable;
    zs.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    ci.pDepthStencilState = &zs;
    ci.pColorBlendState = &bs;
    ci.pDynamicState = &ds;
    ci.layout = S.layout;
    ci.renderPass = pass;
    const uint64_t stageIds[2]{vsId, fsId};
    const uint64_t journalId = compile_journal::pipeline_id(stageIds, 2);
    VkPipeline pipe = VK_NULL_HANDLE;
    if (!compile_journal::left_out(compile_journal::kPipeline, journalId)) {
        VkResult r;
        {
            compile_journal::Scope journal(compile_journal::kPipeline, journalId);
            r = create_graphics_pipeline(&ci, &pipe);
        }
        if (r != VK_SUCCESS) pipe = VK_NULL_HANDLE;
    }
    vkDestroyShaderModule(R.device, vs, nullptr);
    vkDestroyShaderModule(R.device, fs, nullptr);
    return pipe;
}

VkPipeline pipeline_for(const char* src, VkRenderPass pass, uint32_t outputs = 1) {
    for (auto& made : S.pipelines)
        if (made.src == src && made.pass == pass) return made.pipe;
    VkPipeline pl = create_pipeline(src, pass, outputs);
    if (pl) S.pipelines.push_back({src, pass, pl});
    return pl;
}

void release_order() {
    if (!S.order.image) return;
    forget_window_views();
    on_complete([img = S.order, view = S.orderView] {
        vkDestroyImageView(R.device, view, nullptr);
        vmaDestroyImage(R.vma, img.image, img.alloc);
    });
    S.orderView = VK_NULL_HANDLE;
    S.order = Image{};
}

void image_barrier(VkCommandBuffer cmd, VkImage img, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags srcStage,
                   VkAccessFlags srcAccess, VkPipelineStageFlags dstStage, VkAccessFlags dstAccess) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.oldLayout = from;
    b.newLayout = to;
    b.srcAccessMask = srcAccess;
    b.dstAccessMask = dstAccess;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

void release_target(Target& t) {
    if (t.fb) vkDestroyFramebuffer(R.device, t.fb, nullptr);
    if (t.view) vkDestroyImageView(R.device, t.view, nullptr);
    if (t.img.image) vmaDestroyImage(R.vma, t.img.image, t.img.alloc);
    t = Target{};
}

// a target of w x h (recreated when the size changes; the GPU may still read the old one:
// it is released once the frame is done)
bool ensure_target(Target& t, uint32_t w, uint32_t h, VkFormat format, VkRenderPass pass) {
    if (t.img.image && t.img.width == w && t.img.height == h && t.img.format == format) return true;
    if (t.img.image) {
        Target old = t;
        on_complete([old]() mutable { release_target(old); });
        t = Target{};
    }
    if (!create_image(t.img, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D,
                      format, w, h, 1, 1, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, false, false, false))
        return false;
    t.view = make_view(t.img, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
    VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fi.renderPass = pass;
    fi.attachmentCount = 1;
    fi.pAttachments = &t.view;
    fi.width = w;
    fi.height = h;
    fi.layers = 1;
    VK_CHECK(vkCreateFramebuffer(R.device, &fi, nullptr, &t.fb));
    return true;
}

struct Input {
    VkImageView view;
    VkSampler sampler;
    VkImageLayout layout;
};
struct Draw {
    VkPipeline pipe;
    const Push* push;
};
VkDescriptorSet inputs(const std::vector<Input>& in, const Upload* block = nullptr, VkDeviceSize size = 0) {
    VkDescriptorSet set = alloc_descriptor_set(S.dsl);
    VkDescriptorImageInfo ii[kInputs];
    VkWriteDescriptorSet wr[kInputs + 1]{};
    for (int k = 0; k < kInputs; k++) {
        const Input& x = in[k < (int)in.size() ? k : 0];  // unused bindings get the first input
        ii[k] = {x.sampler, x.view, x.layout};
        wr[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        wr[k].dstSet = set;
        wr[k].dstBinding = (uint32_t)k;
        wr[k].descriptorCount = 1;
        wr[k].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        wr[k].pImageInfo = &ii[k];
    }
    VkDescriptorBufferInfo bi;
    if (block) {
        bi = {block->buf, block->offset, size};
        wr[kInputs] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, (uint32_t)kInputs, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &bi, nullptr};
    }
    vkUpdateDescriptorSets(R.device, block ? kInputs + 1 : kInputs, wr, 0, nullptr);
    return set;
}
void begin(VkCommandBuffer cmd, VkRenderPass pass, VkFramebuffer fb, uint32_t w, uint32_t h, const VkRect2D* area = nullptr) {
    VkClearValue clear[2]{};
    clear[1].depthStencil.depth = 1;
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = pass;
    bi.framebuffer = fb;
    bi.renderArea = area ? *area : VkRect2D{{0, 0}, {w, h}};
    bi.clearValueCount = 2;
    bi.pClearValues = clear;
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport vp{0, 0, (float)w, (float)h, 0, 1};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &bi.renderArea);
}
void cover(VkCommandBuffer cmd, VkDescriptorSet set, const Draw& d) {
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.layout, 0, 1, &set, 0, nullptr);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, d.pipe);
    vkCmdPushConstants(cmd, S.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof *d.push, d.push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
}
void cover(VkCommandBuffer cmd, VkDescriptorSet set, const Draw& d, const std::vector<VkRect2D>& areas) {
    for (size_t n = 0; n < areas.size(); n++) {
        vkCmdSetScissor(cmd, 0, 1, &areas[n]);
        if (n) vkCmdDraw(cmd, 3, 1, 0, 0);
        else cover(cmd, set, d);
    }
}
void run_pass(VkCommandBuffer cmd, const char* what, VkRenderPass pass, const Target& to, const std::vector<Input>& in, const Draw& d, const Upload* block = nullptr, VkDeviceSize size = 0) {
    const ProfName name(what);
    begin(cmd, pass, to.fb, to.img.width, to.img.height);
    cover(cmd, inputs(in, block, size), d);
    vkCmdEndRenderPass(cmd);
}

struct Parts {
    std::vector<VkRect2D> near, far;
};
void run_parts(VkCommandBuffer cmd, const char* what, VkRenderPass pass, const Target& to, const std::vector<Input>& in, const Draw& near, VkPipeline far, const Parts& parts) {
    const ProfName name(what);
    begin(cmd, pass, to.fb, to.img.width, to.img.height);
    const VkDescriptorSet set = inputs(in);
    cover(cmd, set, near, parts.near);
    cover(cmd, set, {far, near.push}, parts.far);
    vkCmdEndRenderPass(cmd);
}

bool keep(Image& kept, Image& from, VkImageAspectFlags aspect) {
    const bool depth = aspect == VK_IMAGE_ASPECT_DEPTH_BIT;
    if (kept.image && (kept.width != from.width || kept.height != from.height || kept.format != from.format)) {
        retire_image(kept);
        kept = Image{};
    }
    if (!kept.image && !create_image(kept, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, from.format, from.width, from.height, 1, 1, 1,
                                     VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | (depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT), false, depth,
                                     (from.aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0)) {
        kept = Image{};
        return false;
    }
    prepare(from, Use::COPY_SRC);
    prepare(kept, Use::COPY_DST);
    VkImageCopy r{};
    r.srcSubresource = r.dstSubresource = {aspect, 0, 0, 1};
    r.extent = {from.width, from.height, 1};
    vkCmdCopyImage(command_buffer(), from.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, kept.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
    return true;
}

#include "reproj_shading.h"
}  // namespace

bool enabled() { return S.enabled; }
Image& scene_depth() { return *kept_in(S.depth, S.sceneFrame); }
bool copy_into(Image& kept, Image& from, VkImageAspectFlags aspect) {
    const ProfName name("fog and blur");
    return keep(kept, from, aspect);
}
int multiplier() { return S.multiplier; }
int real_slot(int steps) { return steps > 2 ? 1 : 0; }
void forget_cost();
void set_enabled(bool on, int multiplier) {
    S.enabled = on;
    S.multiplier = std::clamp(multiplier, 2, 4);
    forget_cost();
    LOG("[framegen] built-in %d fps generation %s", native_rate::pictures(30) * S.multiplier, on ? "on" : "off");
}

static std::atomic<float> g_fixed_ms{0}, g_sized_ms{0};
Cost cost() { return {g_fixed_ms, g_sized_ms}; }
void forget_cost() {
    g_fixed_ms = g_sized_ms = 0;
    std::fill_n(S.timed, 3, false);
}
uint64_t scaled_bytes() {
    uint64_t all = 0;
    for (const Target* t : {&S.hudMask, &S.nearer, &S.tiles, &S.tilesAround, &S.ids, &S.free, &S.again, &S.then}) all += image_bytes(t->img);
    for (const Pair* p : {&S.lit, &S.deep}) all += image_bytes(p->img[0]) + image_bytes(p->img[1]);
    for (const KeptImage* k : {&S.scene, &S.depth, &S.light, &S.normals, &S.bare}) all += image_bytes(k->own);
    return all;
}

void note_camera(const scene_camera::View& v) {
    std::lock_guard<std::mutex> lk(S.mu);
    if (S.after.frame != R.frame + 1) {
        S.before = S.now;
        S.now = S.after;
    }
    S.after = {v, R.frame + 1, true};
}

void picture_from(uint32_t addr, bool tv) { (tv ? S.tvAddr : S.drcAddr) = addr; }

static bool rests() {
    using Clock = std::chrono::steady_clock;
    static Clock::time_point last{}, until{};
    static uint64_t frame = ~0ull;
    static int pace = 30;
    static double mean = 1.0 / pace, rest = 60;
    static bool resting = false, still = false;
    if (still_picture::on()) {  // drawn as fast or as slow as it goes: tells nothing about play
        still = true;
        return resting;
    }
    const Clock::time_point now = Clock::now();
    if (std::exchange(still, false)) {
        last = now;
        frame = R.frame;
        return resting;
    }
    const double passed = std::chrono::duration<double>(now - std::exchange(last, now)).count();
    if (const int wanted = native_rate::pictures(30); std::exchange(pace, wanted) != wanted) resting = false, mean = 1.0 / pace;
    if (std::exchange(frame, R.frame) + 1 != R.frame) {
        if (resting && now >= until) resting = false, mean = 1.0 / pace;
        return resting;
    }
    if (resting) return true;
    static uint64_t shaders = 0;
    if (waited_for_shaders(shaders)) return false;
    mean += (std::min(passed, 1.5 / pace) - mean) * 0.3 / pace;
    if (mean < 1.08 / pace) return false;
    LOG("[framegen] %.1f real pictures a second: moving shadows, dust and water rest until the next place, at least %.0f s", 1 / mean, rest);
    until = now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(rest));
    rest = std::min(2 * rest, 300.0);
    return resting = true;
}

bool affordable() {
    static uint64_t frame = ~0ull;
    static bool fine = true;
    if (frame != R.frame) frame = R.frame, fine = !S.rests;
    return fine;
}

void lit(Surface* picture, Surface* light, Surface* normals) {
    if (!S.enabled || !affordable() || !picture || !picture->img.image || picture->img.type != VK_IMAGE_TYPE_2D || !light->img.image || !normals->img.image || light->img.type != VK_IMAGE_TYPE_2D || normals->img.type != VK_IMAGE_TYPE_2D) return;
    scene_camera::View view;
    {
        std::lock_guard<std::mutex> lk(S.mu);
        const Cam& cam = S.after.frame == R.frame ? S.after : S.now;
        if (!cam.valid || cam.frame != R.frame) return;
        view = cam.view;
    }
    float along[3];
    const uint32_t w = picture->img.width, h = picture->img.height;
    if (!fits(w, h)) return;
    S.kept = Grid{};
    for (const moving::Cast& c : moving::may_cast(along)) add_cells(S.kept, c, along, view, w, h, 32 * std::max(1.0f, (float)h / 720.0f));
    S.litAreas = areas_of(S.kept, w, h);
    if (S.litAreas.empty()) return;
    for (auto [kept, from] : {std::pair{&S.bare, picture}, {&S.light, light}, {&S.normals, normals}}) keep_later(*kept, from->img, "shadow parts", S.litAreas);
    S.litFrame = R.frame;
}

static void drop_pair(Pair& p) {
    if (p.img[0].image) on_complete([old = p]() mutable { release_pair(old); });
    p = Pair{};
}

void sun_maps_changed() { drop_pair(S.maps); }

static void drop_shading() {
    if (!low_memory() || S.litFrame == ~0ull || R.frame - S.litFrame < 300) return;
    S.litFrame = ~0ull;
    for (Pair* p : {&S.maps, &S.lit, &S.deep}) drop_pair(*p);
    for (KeptImage* kept : {&S.light, &S.normals, &S.bare}) forget(*kept);
}

void scene_done(Surface* color, Surface* depth, bool uncleared) {
    if (!uncleared && color && color == S.endingColor) S.clearedFrame = R.frame;
    if (!S.enabled || S.sceneFrame == R.frame) return;
    drop_shading();
    if (!color || !color->img.image || !depth->img.image || color->img.type != VK_IMAGE_TYPE_2D || color->img.width != depth->img.width ||
        color->img.height != depth->img.height)
        return;
    S.rests = rests();
    for (auto [kept, from] : {std::pair{&S.scene, color}, {&S.depth, depth}}) keep_later(*kept, from->img, "3D picture");
    S.sceneFrame = R.frame;
    S.sceneAddr = color->addr;
    moving::scene_done(depth->addr, uncleared);
    hud_coverage_begin(color);
}

void scene_ends(Surface* color, Surface* depth) {
    if (S.enabled && color && depth && depth->addr == R.mainDepthAddr) S.endingFrame = R.frame, S.endingColor = color, S.endingDepth = depth;
}

void scene_over() {
    if (std::exchange(S.endingFrame, ~0ull) != R.frame || S.sceneFrame == R.frame || S.clearedFrame + 1 == R.frame) return;
    scene_done(S.endingColor, S.endingDepth, true);
    if (S.litFrame == R.frame) S.litFrame--;
}

bool same_lens(const scene_camera::View& a, const scene_camera::View& b) {
    return a.znear == b.znear && a.zfar == b.zfar && std::abs(a.tanX - b.tanX) < 1e-3f * b.tanX && std::abs(a.tanY - b.tanY) < 1e-3f * b.tanY;
}

Motion motion(const Cam& from, const Cam& to, const Cam& at) {
    Motion m;
    if (!from.valid || !to.valid || from.frame + 1 != to.frame) return m;
    const scene_camera::View &a = from.view, &b = to.view, &c = at.view;
    m.why = CUT;
    if (!same_lens(a, b)) return m;
    float step[3], dist = 0, d[9];
    for (int k = 0; k < 3; k++) {
        step[k] = b.eye[k] - a.eye[k];
        dist += step[k] * step[k];
    }
    if (std::sqrt(dist) >= 0.25f * c.distance) return m;
    for (int j = 0; j < 3; j++)
        for (int k = 0; k < 3; k++) m.move[j] += c.axes[k * 3 + j] * step[k];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            d[i * 3 + j] = 0;
            for (int k = 0; k < 3; k++) d[i * 3 + j] += a.axes[k * 3 + i] * b.axes[k * 3 + j];
        }
    const float ax[3] = {d[7] - d[5], d[2] - d[6], d[3] - d[1]};
    const float l = std::sqrt(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
    const float angle = std::atan2(l * 0.5f, (d[0] + d[4] + d[8] - 1) * 0.5f);
    if (angle >= 0.5f) return m;
    if (angle > 1e-5f) {
        for (int j = 0; j < 3; j++) m.axis[j] = ax[j] / l;
        m.angle = angle;
    }
    m.why = STILL;
    m.known = true;
    m.on = m.angle > 0 || std::sqrt(dist) >= 1e-4f * c.distance;
    return m;
}

bool make_queries() {
    if (S.queries || R.props.limits.timestampPeriod <= 0) return S.queries;
    uint32_t n = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(R.pd, &n, nullptr);
    std::vector<VkQueueFamilyProperties> qf(n);
    vkGetPhysicalDeviceQueueFamilyProperties(R.pd, &n, qf.data());
    const uint32_t bits = R.queueFamily < n ? qf[R.queueFamily].timestampValidBits : 0;
    if (!bits) return false;
    S.timeMask = bits >= 64 ? ~0ull : (1ull << bits) - 1;
    VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
    qi.queryCount = 9;
    if (vkCreateQueryPool(R.device, &qi, nullptr, &S.queries) != VK_SUCCESS) S.queries = VK_NULL_HANDLE;
    return S.queries;
}

int time_begin(VkCommandBuffer cmd, int made) {
    if (!make_queries()) return -1;
    const int slot = (int)(S.asked++ % 3);
    uint64_t t[3];
    if (S.timed[slot] && vkGetQueryPoolResults(R.device, S.queries, 3 * slot, 3, sizeof t, t, sizeof t[0], VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
        const auto ms = [&](int from, int to) { return (float)(((t[to] - t[from]) & S.timeMask) * R.props.limits.timestampPeriod * 1e-6); };
        const float took = ms(0, 2), area = S.timedScale[slot] * S.timedScale[slot], usual = g_fixed_ms + g_sized_ms * area;
        // a still scene costs next to nothing: stays near the moving ones
        const float share = usual <= 0 ? 1.0f : took > usual ? 0.1f : 0.002f;
        g_fixed_ms = g_fixed_ms + (ms(1, 2) - g_fixed_ms) * share;
        g_sized_ms = g_sized_ms + (ms(0, 1) / area - g_sized_ms) * share;
        S.gpuMs += took;
        if (++S.gpuSamples == 300) {
            LOG("[framegen] built-in GPU time %.2f ms per game frame (%d generated)", S.gpuMs / S.gpuSamples, made);
            S.gpuMs = 0;
            S.gpuSamples = 0;
        }
    }
    S.timed[slot] = true;
    S.timedScale[slot] = resolution_scale();
    vkCmdResetQueryPool(cmd, S.queries, 3 * slot, 3);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, S.queries, 3 * slot);
    return slot;
}

// `part` 1: what follows has the window's size, 2: over
void time_part(VkCommandBuffer cmd, int slot, uint32_t part) {
    if (slot >= 0) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, S.queries, 3 * (uint32_t)slot + part);
}

bool ensure_between(uint32_t w, uint32_t h) {
    const between::Pictures p = between::pictures();
    if (!p.before || !p.after || p.before->width != w || p.before->height != h || p.before->format != VK_FORMAT_B10G11R11_UFLOAT_PACK32) return false;
    if (!S.lightPass) S.lightPass = create_pass(VK_FORMAT_B10G11R11_UFLOAT_PACK32, false);
    return pipeline_for(kLight, S.lightPass) && pipeline_for(kThen, S.scenePass) && ensure_target(S.again, w, h, VK_FORMAT_B10G11R11_UFLOAT_PACK32, S.lightPass) &&
           ensure_target(S.then, w, h, S.sceneFormat, S.scenePass);
}

Input in_between(VkCommandBuffer cmd, const Input& scene, float time) {
    const VkImageLayout read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    const between::Pictures p = between::pictures();
    std::vector<VkImageView> views;
    auto input = [&](Image& img) {
        prepare(img, Use::SAMPLED);
        views.push_back(make_view(img, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT));
        return Input{views.back(), S.nearest, read};
    };
    const bool solid = [&] {
        const ProfName name("scrolling things");
        return between::draw_solids(cmd, time);
    }();
    const Input before = input(*p.before);
    std::vector<Input> parts{before, solid ? input(*p.now) : before, solid ? input(*p.then) : before};
    Image& light = S.again.img;
    const VkRect2D all{{0, 0}, {light.width, light.height}};
    const Push how{{{solid ? 1.0f : 0.0f}}};
    auto ground = [&](VkRenderPass pass, uint32_t outputs, Image* depth) {
        const VkPipeline pipe = pipeline_for(depth ? kLightDeep : kLight, pass, outputs);
        const VkViewport view{0, 0, (float)light.width, (float)light.height, 0, 1};
        vkCmdSetViewport(cmd, 0, 1, &view);
        vkCmdSetScissor(cmd, 0, 1, &all);
        if (depth) {
            views.push_back(make_view(*depth, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_DEPTH_BIT));
            parts.push_back({views.back(), S.nearest, read});
        }
        cover(cmd, inputs(parts), {pipe, &how});
    };
    const ProfName name("light in between");
    if (!between::any_over()) {
        begin(cmd, S.lightPass, S.again.fb, light.width, light.height);
        ground(S.lightPass, 1, nullptr);
        vkCmdEndRenderPass(cmd);
        light.layout = read;
        light.use = Use::SAMPLED;
    } else {
        between::draw_over(cmd, light, time, ground);
    }
    const between::Curve c = between::curve();
    const looks::Colours own = looks::colours();
    const Push curve{{{c.exposure, c.white, c.key, hdr::highest()}, {own.saturation, own.brightness, own.contrast, 1 / own.gamma}, {own.recolours() ? 1.0f : 0.0f, R.tv.srgb ? 1.0f : 0.0f}}};
    const ProfName mist("fog and blur");
    run_pass(cmd, "3D picture in between", S.scenePass, S.then, {scene, input(between::through_mist(cmd, *p.after, 0)), input(between::through_mist(cmd, light, time))}, {pipeline_for(kThen, S.scenePass), &curve});
    prepare(scene_depth(), Use::SAMPLED);
    on_complete([views] {
        for (VkImageView v : views) vkDestroyImageView(R.device, v, nullptr);
    });
    return {S.then.view, R.linearClamp, read};
}

void back_from(const float on[3][4], float to[][4]) {
    float all = 0;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) to[j][i] = on[(i + 1) % 3][(j + 1) % 3] * on[(i + 2) % 3][(j + 2) % 3] - on[(i + 1) % 3][(j + 2) % 3] * on[(i + 2) % 3][(j + 1) % 3];
    for (int j = 0; j < 3; j++) all += on[0][j] * to[j][0];
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) to[i][j] /= all;
        to[i][3] = to[i][0] * on[0][3] + to[i][1] * on[1][3] + to[i][2] * on[2][3];
    }
}

static VkFramebuffer window_frame(VkRenderPass pass, VkImageView v0, VkImageView v1, uint32_t w, uint32_t h) {
    std::lock_guard<std::mutex> lk(S.fbMutex);
    for (const auto& c : S.fbCache)
        if (c.pass == pass && c.v0 == v0 && c.v1 == v1 && c.w == w && c.h == h) return c.fb;
    const VkImageView views[2] = {v0, v1};
    VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fi.renderPass = pass;
    fi.attachmentCount = v1 ? 2 : 1;
    fi.pAttachments = views;
    fi.width = w;
    fi.height = h;
    fi.layers = 1;
    VkFramebuffer fb = VK_NULL_HANDLE;
    VK_CHECK(vkCreateFramebuffer(R.device, &fi, nullptr, &fb));
    S.fbCache.push_back({pass, v0, v1, w, h, fb});
    return fb;
}

VkRenderPass begin_shown(VkCommandBuffer cmd, VkImageView to, VkExtent2D size) {
    begin(cmd, S.clearedPass, window_frame(S.clearedPass, to, VK_NULL_HANDLE, size.width, size.height), size.width, size.height);
    return S.clearedPass;
}

void record(VkCommandBuffer cmd, const Shown& to) {
    static uint64_t recorded = 0;
    if (++recorded % 600 == 599)
        LOG("[framegen] %llu in-between frames generated (%llu with the HUD's coverage); shown as the real one: %llu nothing moves, %llu a cut, %llu no camera, %llu no 3D scene, %llu another picture shown",
            (unsigned long long)S.generated, (unsigned long long)S.withCoverage, (unsigned long long)S.skipped[STILL], (unsigned long long)S.skipped[CUT],
            (unsigned long long)S.skipped[NO_CAMERA], (unsigned long long)S.skipped[NO_SCENE], (unsigned long long)S.skipped[OTHER_PICTURE]);
    if (to.steps < 2) return;
    make_passes();
    use_window(to.format, to.bright);
    Screen& pic = *to.picture;
    const float* const picRect = to.rect;
    const uint32_t w = to.size.width, h = to.size.height;
    const int made = std::clamp(to.steps, 2, S.multiplier) - 1;

    Cam now;
    Motion ahead, back;
    {
        std::lock_guard<std::mutex> lk(S.mu);
        const Cam none;
        const Cam& next = S.after.frame == S.sceneFrame + 1 ? S.after : none;
        now = next.valid ? S.now : S.after;
        const Cam& before = next.valid ? S.before : S.now;
        if (now.frame != S.sceneFrame) now = none;
        ahead = motion(now, next, now);
        back = motion(before, now, now);
    }
    auto time_of = [&](int k) { return to.time[k]; };
    const uint32_t picAddr = &pic == &R.tv ? S.tvAddr : S.drcAddr;
    Image *const picture = kept_in(S.scene, S.sceneFrame), *const depth = kept_in(S.depth, S.sceneFrame);
    const bool scene = S.sceneFrame + 1 == R.frame && picture && depth && pic.img.image;
    const moving::Found found = scene && S.sceneAddr == picAddr && (ahead.known || back.known) ? moving::gather(S.sceneFrame, now.view.eye, 2 * now.view.tanY / (float)picture->height, time_of(0) < 0 ? 2 : 1) : moving::Found{};
    const between::Found mixed = scene && S.sceneAddr == picAddr && (ahead.known || back.known) ? between::gather(S.sceneFrame, time_of(0) < 0 ? 2 : 1, ahead.known && back.known) : between::Found{};
    Shading shade;
    Image *const light = kept_in(S.light, S.sceneFrame), *const normals = kept_in(S.normals, S.sceneFrame), *const bare = kept_in(S.bare, S.sceneFrame);
    auto fits_scene = [&](const Image* i) { return i && i->width == picture->width && i->height == picture->height; };
    if (found.count) {
        shade.now = moving::shades(S.sceneFrame, now.view.eye, 2 * now.view.tanY / (float)picture->height, time_of(0) < 0 ? 2 : 1);
        shade.on = R.features.independentBlend && shade.now.any() && S.litFrame == S.sceneFrame && fits_scene(light) && fits_scene(normals) && fits_scene(bare);
    }
    ahead.on |= ahead.known && (found.ahead || mixed.ahead);
    back.on |= back.known && (found.back || mixed.back);
    bool wanted[3] = {}, any = false;
    for (int k = 0; k < made; k++) {
        const Motion& m = time_of(k) < 0 ? back : ahead;
        wanted[k] = scene && S.sceneAddr == picAddr && m.on;
        any |= wanted[k];
        if (!wanted[k]) S.skipped[!scene ? NO_SCENE : S.sceneAddr != picAddr ? OTHER_PICTURE : m.why]++;
    }
    if (!any) return;
    const float tanX = now.view.tanX, tanY = now.view.tanY, znear = now.view.znear, zfar = now.view.zfar;
    static const float hudThreshold = getenv("PAINTSPLASH_FRAMEGEN_HUD") ? (float)atof(getenv("PAINTSPLASH_FRAMEGEN_HUD")) : 3.0f / 255.0f;
    static const bool tint = getenv("PAINTSPLASH_FRAMEGEN_TINT") != nullptr;
    const uint32_t tw = picture->width, th = picture->height, nw = (tw + 1) / 2, nh = (th + 1) / 2;
    const uint32_t mw = std::max(1u, (pic.img.width + 3) / 4), mh = std::max(1u, (pic.img.height + 3) / 4);
    const uint32_t bw = (nw + 7) / 8, bh = (nh + 7) / 8;
    Image* cov = hud_coverage(S.sceneFrame);
    if (S.sceneFormat != picture->format) {
        std::erase_if(S.pipelines, [](const auto& p) {
            if (p.src != kFree && p.src != kFreeShaded && p.src != kThen) return false;
            on_complete([pipe = p.pipe] { vkDestroyPipeline(R.device, pipe, nullptr); });
            return true;
        });
        if (S.scenePass) on_complete([pass = S.scenePass] { vkDestroyRenderPass(R.device, pass, nullptr); });
        S.scenePass = create_pass(picture->format, false);
        S.sceneFormat = picture->format;
    }
    const VkPipeline nearPipe = pipeline_for(kNear, S.nearPass), nearFree = pipeline_for(kNearFree, S.nearPass), tilePipe = pipeline_for(kTiles, S.nearPass), aroundPipe = pipeline_for(kTilesAround, S.nearPass),
                     freePipe = pipeline_for(kFree, S.scenePass), genPipe = pipeline_for(kGen, S.pass), genMoving = pipeline_for(kGenBehind, S.movingPass),
                     maskPipe = cov ? VK_NULL_HANDLE : pipeline_for(kHudMask, S.maskPass);
    for (auto [src, pass] : {std::pair{kCover, S.litPass}, {kCover, S.coverPass}, {kSpot, S.litPass}, {kDeep, S.deepPass}, {kFreeShaded, S.scenePass}, {kGenBehindShaded, S.movingPass}})
        shade.on = pipeline_for(src, pass) && shade.on;
    if (!nearPipe || !nearFree || !tilePipe || !aroundPipe || !freePipe || !genPipe || !genMoving || (!cov && !maskPipe)) return;
    if (!ensure_target(S.nearer, nw, nh, VK_FORMAT_R16G16_SFLOAT, S.nearPass) || !ensure_target(S.tiles, (nw + 3) / 4, (nh + 3) / 4, VK_FORMAT_R16G16_SFLOAT, S.nearPass) ||
        !ensure_target(S.tilesAround, bw, bh, VK_FORMAT_R16G16_SFLOAT, S.nearPass) || (!cov && !ensure_target(S.hudMask, mw, mh, VK_FORMAT_R8G8B8A8_UNORM, S.maskPass)))
        return;
    if (found.count) {
        if (!ensure_target(S.ids, tw, th, VK_FORMAT_R8G8_UNORM, S.idPass) || !ensure_target(S.free, nw, nh, S.sceneFormat, S.scenePass)) return;
        if (S.order.width != w || S.order.height != h) release_order();
        if (!S.order.image) {
            if (!create_image(S.order, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, kOrderFormat, w, h, 1, 1, 1, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT, false, true, false)) return;
            S.orderView = make_view(S.order, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_DEPTH_BIT);
        }
    }
    for (int k = 0; k < made; k++) shade.shown[k] = wanted[k], shade.time[k] = time_of(k);
    shade.shown[kReal] = true;
    shade.on = shade.on && plan(shade, now.view, S.kept) && ensure_shading(shade, tw, th);
    const bool between = (mixed.ahead || mixed.back) && ensure_between(tw, th);
    const bool placed = found.bounded && fits(tw, th);
    const VkRect2D full{{0, 0}, {tw, th}};
    Grid figures, beside;
    if (placed) {
        const float hop = std::max(1.0f, (float)th / 720.0f);
        figures = around(found.boxes, now.view, tw, th, 16 * hop), beside = around(found.boxes, now.view, tw, th, 40 + 8 * hop);
    }
    auto parts_of = [&](const Grid& near, uint32_t by) {
        if (!placed) return Parts{{part_of(full, by)}, {}};
        Parts p{areas_of(near, tw, th), areas_of(rest_of(near, tw, th), tw, th)};
        for (auto* list : {&p.near, &p.far})
            for (VkRect2D& r : *list) r = part_of(r, by);
        return p;
    };
    VkImageView window[3] = {};
    to.take(wanted, window);
    for (int k = 0; k < made; k++) wanted[k] = window[k] != VK_NULL_HANDLE;
    if (std::count(wanted, wanted + made, true) == 0) return;
    const int timer = time_begin(cmd, made);

    auto cached_view = [](Image& img, VkImageAspectFlags aspect) -> VkImageView {
        for (const auto& c : S.viewCache)
            if (c.img == img.image && c.aspect == aspect) return c.view;
        VkImageView v = make_view(img, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, aspect);
        S.viewCache.push_back({img.image, aspect, v});
        return v;
    };
    // sampled images: layouts the renderer tracks (recorded into this command buffer before the pass)
    prepare(*depth, Use::SAMPLED);
    prepare(pic.img, Use::SAMPLED);
    prepare(*picture, Use::SAMPLED);
    VkImageView depthView = cached_view(*depth, VK_IMAGE_ASPECT_DEPTH_BIT);
    VkImageView scanView = cached_view(pic.img, VK_IMAGE_ASPECT_COLOR_BIT);
    VkImageView sceneView = cached_view(*picture, VK_IMAGE_ASPECT_COLOR_BIT);
    auto view_now = [&](Image& img) {
        prepare(img, Use::SAMPLED);
        return Input{cached_view(img, VK_IMAGE_ASPECT_COLOR_BIT), S.nearest, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    };
    Input lightIn{}, normalIn{}, bareIn{}, mapIn[2]{};
    if (shade.on) {
        lightIn = view_now(*light), normalIn = view_now(*normals), bareIn = view_now(*bare);
        for (int m = 0; m < 2; m++)
            if (shade.now.casters[m]) mapIn[m] = view_now(shade.now.map[m]->img);
    }
    VkImageView covView = VK_NULL_HANDLE;
    if (cov) {
        prepare(*cov, Use::SAMPLED);
        covView = cached_view(*cov, VK_IMAGE_ASPECT_COLOR_BIT);
    }
    const VkImageLayout read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    const Input depthIn{depthView, S.nearest, read}, sceneIn{sceneView, R.linearClamp, read}, nearIn{S.nearer.view, S.nearest, read}, idIn{S.ids.view, S.nearest, read};
    if (!cov) {
        const Push limit{{{hudThreshold}}};
        run_pass(cmd, "HUD", S.maskPass, S.hudMask, {{scanView, S.nearest, read}, {sceneView, S.nearest, read}}, {maskPipe, &limit});
    }
    const Push lens{{{tanX, tanY, znear, zfar}}};
    Push open = lens;
    if (shade.on) {
        const VkRect2D& a = shade.all;
        const float in[4] = {((float)a.offset.x + 1) / (float)tw, ((float)a.offset.y + 1) / (float)th, ((float)(a.offset.x + (int)a.extent.width) - 1) / (float)tw, ((float)(a.offset.y + (int)a.extent.height) - 1) / (float)th};
        std::copy_n(in, 4, open.v[4]);
    }
    const Input other = shade.on ? Input{S.lit.view[0], R.linearClamp, read} : sceneIn;
    const Input shadeIn[4] = {other, shade.on ? Input{S.lit.view[!shade.spots.empty()], R.linearClamp, read} : sceneIn, shade.on ? Input{S.deep.view[0], R.linearClamp, read} : sceneIn, shade.on ? Input{S.deep.view[1], R.linearClamp, read} : sceneIn};
    if (found.count) {
        const ProfName name("figures");
        const bool fresh = !S.ids.used.extent.width;
        VkRect2D area = placed ? bounds_of(areas_of(figures, tw, th)) : full;
        if (!area.extent.width) area.extent = {1, 1};
        const VkRect2D cleared = fresh ? full : both_of(area, S.ids.used);
        S.ids.used = area;
        begin(cmd, fresh ? S.idPass : S.idAgainPass, S.ids.fb, tw, th, &cleared);
        moving::draw_ids(cmd, inputs({depthIn}), area);
        vkCmdEndRenderPass(cmd);
        run_parts(cmd, "distance", S.nearPass, S.nearer, {depthIn, idIn}, {nearFree, &lens}, nearPipe, parts_of(figures, 2));
    } else {
        run_pass(cmd, "distance", S.nearPass, S.nearer, {depthIn}, {nearPipe, &lens});
    }
    run_pass(cmd, "tiles", S.nearPass, S.tiles, {nearIn}, {tilePipe, &lens});
    const Upload cells = shade.on ? upload(shade.cells, sizeof(Grid[2]), 256) : upload(std::array<Grid, 2>{}.data(), sizeof(Grid[2]), 256);
    run_pass(cmd, "tiles", S.nearPass, S.tilesAround, {{S.tiles.view, S.nearest, read}}, {aroundPipe, &lens}, &cells, sizeof(Grid[2]));
    const Input aroundIn{S.tilesAround.view, S.nearest, read};
    if (shade.on) draw_shading(cmd, shade, now.view, mapIn, depthIn, idIn, nearIn, sceneIn, lightIn, bareIn, normalIn, aroundIn);
    Input freeIn = sceneIn;
    if (found.count) {
        const ProfName name("behind figures");
        const std::vector<VkRect2D> areas = parts_of(shade.on ? both_of(beside, both_of(shade.cells[0], shade.cells[1])) : beside, 2).near;
        const VkRect2D all = bounds_of(areas);
        if (all.extent.width) {
            begin(cmd, S.scenePass, S.free.fb, nw, nh, &all);
            cover(cmd, inputs({sceneIn, idIn, nearIn, aroundIn, sceneIn, sceneIn, sceneIn, sceneIn, shadeIn[0], shadeIn[1], shadeIn[2], shadeIn[3]}), {shade.on ? pipeline_for(kFreeShaded, S.scenePass) : freePipe, &open}, areas);
            vkCmdEndRenderPass(cmd);
            freeIn = {S.free.view, R.linearClamp, read};
        }
    }
    const float size = picRect[2] * (float)w / (float)tw;
    const float how = size > 1.05f ? to.upscale : size > 0.95f ? 0.0f : 2.0f;
    auto whole = [](float at) { return std::abs(at - std::round(at)) < 1e-3f; };
    const bool same = picRect[2] * (float)w == (float)tw && picRect[3] * (float)h == (float)th && whole(picRect[0] * (float)w) && whole(picRect[1] * (float)h);
    const Input picIn{scanView, R.linearClamp, read}, covIn{cov ? covView : S.hudMask.view, R.linearClamp, read};
    const bool enlarged = std::max((float)pic.img.width / (picRect[2] * (float)w), (float)pic.img.height / (picRect[3] * (float)h)) < 0.95f;
    auto sets = [&](const Input& from) {
        return std::pair{inputs({picIn, covIn, from, nearIn, aroundIn, found.count ? idIn : sceneIn, depthIn, freeIn, shadeIn[0], shadeIn[1], shadeIn[2], shadeIn[3], sceneIn}),
                         found.count ? inputs({picIn, covIn, from, nearIn, depthIn, idIn, from, from, sceneIn}) : VK_NULL_HANDLE};
    };
    const auto real = sets(sceneIn);
    time_part(cmd, timer, 1);
    for (int k = 0; k < made; k++) {
        if (!wanted[k]) continue;
        const float time = time_of(k);
        const Motion& step = time < 0 ? back : ahead;
        const auto [behind, before] = between && (time < 0 ? mixed.back : mixed.ahead) ? sets(in_between(cmd, sceneIn, time)) : real;
        const float a = step.angle * time, co = std::cos(a), si = std::sin(a), t = 1 - co;
        const float x = step.axis[0], y = step.axis[1], z = step.axis[2];
        const float m[3][3] = {{t * x * x + co, t * x * y - si * z, t * x * z + si * y},
                               {t * x * y + si * z, t * y * y + co, t * y * z - si * x},
                               {t * x * z - si * y, t * y * z + si * x, t * z * z + co}};
        const float go[3] = {step.move[0] * time, step.move[1] * time, step.move[2] * time};
        Push p{{{m[0][0], m[0][1], m[0][2], go[0]}, {m[1][0], m[1][1], m[1][2], go[1]}, {tanX, tanY, go[2], how + (pic.srgb ? 4.0f : 0.0f) + (tint ? 8.0f : 0.0f) + (enlarged ? 16.0f : 0.0f)},
                {picRect[0], picRect[1], picRect[2], picRect[3]}}};
        Push drawn;
        float over[3];
        for (int i = 0; i < 3; i++) over[i] = m[0][(i + 1) % 3] * m[1][(i + 2) % 3] - m[0][(i + 2) % 3] * m[1][(i + 1) % 3];
        float from[3][4];
        for (int i = 0; i < 3; i++) from[i][0] = 2 * m[0][i] * tanX, from[i][1] = -2 * m[1][i] * tanY, from[i][2] = m[1][i] * tanY - m[0][i] * tanX - over[i], from[i][3] = -(m[0][i] * go[0] + m[1][i] * go[1] + over[i] * go[2]);
        float on[3][4];
        for (int c = 0; c < 4; c++) on[0][c] = 0.5f * (from[2][c] - from[0][c] / tanX), on[1][c] = 0.5f * (from[2][c] + from[1][c] / tanY), on[2][c] = from[2][c];
        back_from(on, drawn.v);
        const float seen[4] = {1 / picRect[2], 1 / picRect[3], -picRect[0] / picRect[2], -picRect[1] / picRect[3]}, points[4] = {(float)tw, (float)th, 1 / (float)tw, 1 / (float)th};
        std::copy_n(seen, 4, drawn.v[3]);
        std::copy_n(open.v[4], 4, drawn.v[4]);
        std::copy_n(points, 4, drawn.v[6]);
        const bool still = m[0][0] == 1 && m[0][1] == 0 && m[0][2] == 0 && m[1][0] == 0 && m[1][1] == 1 && m[1][2] == 0 && go[0] == 0 && go[1] == 0 && go[2] == 0;
        drawn.v[5][0] = (float)k, drawn.v[5][1] = still, drawn.v[5][2] = still && same, drawn.v[5][3] = drawn.v[2][3] < 0 ? 0.999f / -drawn.v[2][3] : 1e9f;
        drawn.v[7][0] = how, drawn.v[7][1] = pic.srgb, drawn.v[7][2] = tint, drawn.v[7][3] = enlarged;
        const ProfName name("picture in between");
        const VkRenderPass pass = found.count ? S.movingPass : S.pass;
        const VkImageView v0 = window[k], v1 = found.count ? S.orderView : VK_NULL_HANDLE;
        begin(cmd, pass, window_frame(pass, v0, v1, w, h), w, h);
        if (found.count) {
            const VkViewport shown{picRect[0] * (float)w, picRect[1] * (float)h, picRect[2] * (float)w, picRect[3] * (float)h, 0, 1}, last{0, 0, (float)w, (float)h, 1, 1};
            const VkRect2D all{{0, 0}, {w, h}};
            const moving::Way way = time < 0 ? moving::BACK : moving::AHEAD;
            Push q = p;
            q.v[5][2] = znear;
            q.v[6][0] = (float)w, q.v[6][1] = (float)h;
            moving::draw_picture(cmd, before, q, way, time, (float)tw, (float)th, shown, false);
            vkCmdSetViewport(cmd, 0, 1, &last);
            vkCmdSetScissor(cmd, 0, 1, &all);
            cover(cmd, behind, {shade.on ? pipeline_for(kGenBehindShaded, S.movingPass) : genMoving, &drawn});
            moving::draw_picture(cmd, before, q, way, time, (float)tw, (float)th, shown, true);
        } else {
            cover(cmd, behind, {genPipe, &drawn});
        }
        to.over(cmd, pass);
        vkCmdEndRenderPass(cmd);
        cmd = to.done(cmd, k);
        S.generated++;
        if (cov) S.withCoverage++;
    }
    time_part(cmd, timer, 2);
}

void forget_image(VkImage img) {
    if (!img) return;
    for (auto it = S.viewCache.begin(); it != S.viewCache.end();) {
        if (it->img == img) {
            VkImageView v = it->view;
            on_complete([v] { vkDestroyImageView(R.device, v, nullptr); });
            it = S.viewCache.erase(it);
        } else ++it;
    }
}

void forget_window_views(bool immediate) {
    decltype(S.fbCache) old;
    {
        std::lock_guard<std::mutex> lk(S.fbMutex);
        if (S.fbCache.empty()) return;
        old = std::move(S.fbCache);
        S.fbCache.clear();
    }
    if (immediate) {
        for (const auto& c : old) vkDestroyFramebuffer(R.device, c.fb, nullptr);
    } else {
        on_complete([old = std::move(old)] {
            for (const auto& c : old) vkDestroyFramebuffer(R.device, c.fb, nullptr);
        });
    }
}

void destroy() {
    forget_window_views(true);
    for (const auto& c : S.viewCache) vkDestroyImageView(R.device, c.view, nullptr);
    S.viewCache.clear();
    release_order();
    for (Target* t : {&S.hudMask, &S.nearer, &S.tiles, &S.tilesAround, &S.ids, &S.free, &S.again, &S.then}) release_target(*t);
    for (Pair* p : {&S.maps, &S.lit, &S.deep}) release_pair(*p);
    for (KeptImage* kept : {&S.scene, &S.depth, &S.light, &S.normals, &S.bare}) forget(*kept);
    g_twin.of = g_twin.asked = nullptr;
    if (g_twin.target.img.image) retire_image(std::exchange(g_twin.target.img, Image{}));
    between::drop();
}

}  // namespace gfx::rp
