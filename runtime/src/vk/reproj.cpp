#include "reproj.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "runtime.h"
#include "vk_compile_journal.h"

namespace gfx::rp {
namespace {

#define RP_CUBIC R"glsl(
vec3 cubic(sampler2D tex, vec2 uv, float sharp) {
 ivec2 sz = textureSize(tex, 0);
 vec2 size = vec2(sz), tc = floor(uv * size - 0.5) + 0.5, f = uv * size - tc;
 vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)), w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
 vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f)), w3 = f * f * (-0.5 + 0.5 * f), w12 = w1 + w2;
 vec2 t0 = (tc - 1.0) / size, t3 = (tc + 2.0) / size, t12 = (tc + w2 / w12) / size;
 float a = w12.x * w0.y, b = w0.x * w12.y, m = w12.x * w12.y, d = w3.x * w12.y, e = w12.x * w3.y;
 vec3 c = (textureLod(tex, vec2(t12.x, t0.y), 0.0).rgb * a + textureLod(tex, vec2(t0.x, t12.y), 0.0).rgb * b +
           textureLod(tex, t12, 0.0).rgb * m + textureLod(tex, vec2(t3.x, t12.y), 0.0).rgb * d +
           textureLod(tex, vec2(t12.x, t3.y), 0.0).rgb * e) / (a + b + m + d + e);
 c += sharp * (c - textureLod(tex, uv, 0.0).rgb);
 ivec2 i = clamp(ivec2(tc - 0.5), ivec2(0), sz - 2);
 vec3 p0 = texelFetch(tex, i, 0).rgb, p1 = texelFetch(tex, i + ivec2(1, 0), 0).rgb;
 vec3 p2 = texelFetch(tex, i + ivec2(0, 1), 0).rgb, p3 = texelFetch(tex, i + ivec2(1, 1), 0).rgb;
 return clamp(c, min(min(p0, p1), min(p2, p3)), max(max(p0, p1), max(p2, p3)));
}
)glsl"

const char* kVertex = R"glsl(#version 450
layout(location=0) out vec2 uv;
void main() {
 vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
 uv = p;
 gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)glsl";

#define RP_MARIO R"glsl(layout(set=0,binding=0) uniform sampler2D depthImg;
layout(push_constant) uniform P { vec4 r0; vec4 r1; vec4 r2; vec4 t; vec4 z; vec4 rect; vec4 a; vec4 who; } p;
float reach(float d) {
 float n = p.z.x, f = p.z.y;
 return 2.0 * n * f / max((f + n) - (d * 2.0 - 1.0) * (f - n), 1e-6);
}
float reachAt(ivec2 c) { return reach(texelFetch(depthImg, clamp(c, ivec2(0), textureSize(depthImg, 0) - 1), 0).r); }
vec3 view(vec2 q, float z) { return vec3((q.x * 2.0 - 1.0) * p.t.x, (1.0 - q.y * 2.0) * p.t.y, -1.0) * z; }
vec3 upward() { return vec3(p.t.zw, p.a.y); }
vec3 along(float turn) {
 vec3 up = upward(), side = normalize(vec3(1.0, 0.0, 0.0) - up.x * up);
 return side * cos(turn) + cross(up, side) * sin(turn);
}
bool hasMario() { return p.who.w > -9.0; }
bool isMario(vec3 at) {
 vec3 up = upward(), flat_ = along(p.who.w), d = at - p.who.xyz;
 float h = dot(d, up);
 bool low = h < 0.035;
 return h > -1.0 && h < 5.6 && abs(dot(d, flat_)) < (low ? 1.3 : 1.7) && abs(dot(d, cross(up, flat_))) < (low ? 0.05 : 0.15 + p.rect.z * h);
}
bool marioAt(ivec2 c) { return isMario(view((vec2(c) + 0.5) / vec2(textureSize(depthImg, 0)), reachAt(c))); }
vec3 toGen(vec3 at) {
 vec3 P = at - vec3(p.r0.w, p.r1.w, p.r2.w);
 return p.r0.xyz * P.x + p.r1.xyz * P.y + p.r2.xyz * P.z;
}
float far(float z) { return clamp(log(max(z, p.z.x) / p.z.x) / log(p.z.y / p.z.x), 0.0, 1.0) * 0.99; }
)glsl"

const char* kGridVertex = R"glsl(#version 450
)glsl" RP_MARIO R"glsl(
layout(location=0) out vec2 src;
layout(location=1) out float away;
layout(location=2) out float mario;
// the 2x2 depth texels around q, as textureGather would return them, read one by one: a gather on
// the game's depth-stencil image froze an Adreno 650 (Galaxy S20 FE) until it restarted and gave
// stray lines on others (LASRecomp-Android-Plus 08bbaef); plain fetches work on every driver
vec4 gatherDepth(vec2 q) {
 ivec2 sz = textureSize(depthImg, 0), b = ivec2(floor(q * vec2(sz) - 0.5));
 ivec2 lo = ivec2(0), hi = sz - 1;
 return vec4(texelFetch(depthImg, clamp(b + ivec2(0, 1), lo, hi), 0).r, texelFetch(depthImg, clamp(b + ivec2(1, 1), lo, hi), 0).r,
             texelFetch(depthImg, clamp(b + ivec2(1, 0), lo, hi), 0).r, texelFetch(depthImg, clamp(b, lo, hi), 0).r);
}
float viewDepth(vec2 q) {
 vec4 m = gatherDepth(q);
 return reach(min(min(m.x, m.y), min(m.z, m.w)));
}
void main() {
 // (unsigned: a signed division by a variable is what some mobile shader compilers get wrong)
 uint cols = uint(p.rect.x), rows = uint(p.rect.y), vi = uint(gl_VertexIndex);
 vec2 g = vec2(vi % cols, vi / cols) / vec2(cols - 1u, rows - 1u);
 const float m = 0.08;
 vec2 q = g * (1.0 + 2.0 * m) - m;
 vec2 qc = clamp(q, vec2(0.0), vec2(1.0));
 float z = viewDepth(qc);
 vec3 beside = view(qc, -p.who.z) - p.who.xyz;
 mario = hasMario() && abs(beside.x) < 2.1 && abs(beside.y - 2.3) < 3.8 ? 1.0 : 0.0;
 if (mario > 0.0 && isMario(view(qc, z))) {
  float hop = 0.1 / (z * p.t.x);
  for (float k = 1.0; k < 20.0; k += 1.0) {
   vec2 l = vec2(qc.x - k * hop, qc.y), r = vec2(qc.x + k * hop, qc.y);
   float zl = l.x > 0.0 ? viewDepth(l) : 0.0, zr = r.x < 1.0 ? viewDepth(r) : 0.0;
   bool ol = l.x > 0.0 && !isMario(view(l, zl)), or_ = r.x < 1.0 && !isMario(view(r, zr));
   if (ol || or_) { z = max(z, max(ol ? zl : 0.0, or_ ? zr : 0.0)); break; }
  }
 }
 vec3 at = toGen(view(q, z));
 vec2 d = at.z > -1e-4 ? q : vec2(at.x / p.t.x, -at.y / p.t.y) / -at.z * 0.5 + 0.5;
 src = qc;
 away = log(max(z, p.z.x));
 gl_Position = vec4(d * 2.0 - 1.0, far(z), 1.0);
}
)glsl";

// the scene's pixel the mesh brings here (display encoded, as the window picture); a.z: sRGB scan buffer
#define RP_SCENE R"glsl(layout(set=0,binding=1) uniform sampler2D sceneImg;
vec3 enc(vec3 c) {
 return p.a.z > 0.5 ? mix(c * 12.92, 1.055 * pow(max(c, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c)) : c;
}
)glsl" RP_CUBIC

const char* kGridFragment = R"glsl(#version 450
)glsl" RP_MARIO RP_SCENE R"glsl(
layout(location=0) in vec2 src;
layout(location=1) in float away;
layout(location=2) in float mario;
layout(location=0) out vec4 result;
layout(depth_greater) out float gl_FragDepth;
bool near(ivec2 c) {
 for (int k = 0; k < 9; k++)
  if (marioAt(c + 2 * ivec2(k % 3 - 1, k / 3 - 1))) return true;
 return false;
}
void main() {
 vec2 ds = vec2(textureSize(sceneImg, 0));
 vec2 dx = dFdx(src) * ds, dy = dFdy(src) * ds;
 float det = dx.x * dy.y - dx.y * dy.x;
 vec2 g = vec2(dFdx(away) * dy.y - dFdy(away) * dx.y, dFdy(away) * dx.x - dFdx(away) * dy.x);
 bool gap = length(dx - vec2(1.0, 0.0)) + length(dy - vec2(0.0, 1.0)) > 0.3 && length(g) > 0.004 * abs(det);
 vec2 behind = src + (gap ? normalize(g) * sign(det) * 4.0 / ds : vec2(0.0));
 vec2 sub = fract(src * ds - 0.5);
 sub = 4.0 * sub * (1.0 - sub);
 gl_FragDepth = gap ? 0.995 : gl_FragCoord.z;
 ivec2 c = ivec2(src * ds);
 if (mario > 0.0 && near(c)) {
  int hop = 2 * max(1, int(ds.y) / 720);
  ivec2 side = ivec2(0);
  for (int k = 1; k <= 16 && side == ivec2(0); k++)
   for (int w = 0; w < 4 && side == ivec2(0); w++) {
    ivec2 way = hop * (w < 2 ? ivec2(2 * w - 1, 0) : ivec2(0, 2 * w - 5));
    if (!marioAt(c + k * way) && !marioAt(c + (k + 1) * way) && !near(c + (k + 1) * way)) side = (k + 1) * way;
   }
  result = vec4(enc(textureLod(sceneImg, src + vec2(near(c + 2 * side) ? side : 2 * side) / ds, 0.0).rgb), 1.0);
  return;
 }
 result = vec4(enc(gap ? textureLod(sceneImg, behind, 0.0).rgb : cubic(sceneImg, src, max(sub.x, sub.y))), 1.0);
}
)glsl";

const char* kMarioVertex = R"glsl(#version 450
)glsl" RP_MARIO R"glsl(
layout(location=0) out vec2 at;
void main() {
 at = vec2((gl_VertexIndex & 1) == 0 ? -1.7 : 1.7, (gl_VertexIndex & 2) == 0 ? -1.0 : 5.6);
 vec3 g = toGen(p.who.xyz + vec3(p.z.zw, p.a.x) + along(p.rect.w) * at.x + upward() * at.y);
 gl_Position = vec4(g.x / p.t.x, -g.y / p.t.y, 0.0, -g.z);
}
)glsl";

const char* kMarioFragment = R"glsl(#version 450
)glsl" RP_MARIO RP_SCENE R"glsl(
layout(location=0) in vec2 at;
layout(location=0) out vec4 result;
void main() {
 vec3 from = p.who.xyz + along(p.who.w) * at.x + upward() * at.y;
 if (from.z > -p.z.x) discard;
 vec2 ds = vec2(textureSize(depthImg, 0)), q = vec2(from.x / p.t.x, -from.y / p.t.y) / -from.z * 0.5 + 0.5;
 vec2 e = q * ds - 0.5, f = fract(e);
 ivec2 b = ivec2(floor(e));
 vec4 w = vec4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);
 vec3 sum = vec3(0.0);
 float part = 0.0, z = 0.0;
 for (int k = 0; k < 4; k++) {
  ivec2 c = b + ivec2(k & 1, k >> 1);
  if (w[k] < 0.002 || any(lessThan(c, ivec2(0))) || any(greaterThanEqual(c, ivec2(ds))) || !marioAt(c)) continue;
  sum += texelFetch(sceneImg, c, 0).rgb * w[k];
  z += reachAt(c) * w[k];
  part += w[k];
 }
 if (part < 0.004) discard;
 vec2 sub = 4.0 * f * (1.0 - f);
 result = vec4(enc(part > 0.99 ? cubic(sceneImg, q, max(sub.x, sub.y)) : sum / part), part);
 gl_FragDepth = far(1.0 / gl_FragCoord.w + z / part + from.z);
}
)glsl";

// the in-between window picture from the warped scene (TV uv: binding 1) and the HUD's coverage
// (binding 2: coverage, or the HUD mask where this frame has none); a.z: sRGB scan buffer
const char* kCompose = R"glsl(#version 450
layout(set=0,binding=0) uniform sampler2D comp;
layout(set=0,binding=1) uniform sampler2D warpImg;
layout(set=0,binding=2) uniform sampler2D covImg;
layout(set=0,binding=3) uniform sampler2D sceneImg;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
layout(push_constant) uniform P { vec4 r0; vec4 r1; vec4 r2; vec4 t; vec4 z; vec4 rect; vec4 a; } p;
vec3 enc(vec3 c) {
 return p.a.z > 0.5 ? mix(c * 12.92, 1.055 * pow(max(c, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c)) : c;
}
)glsl" RP_CUBIC R"glsl(void main() {
 vec4 c0 = textureLod(comp, uv, 0.0);
 vec2 tv = (uv - p.rect.xy) / p.rect.zw;
 vec2 d = max(vec2(abs(dFdx(tv.x)), abs(dFdy(tv.y))) * vec2(textureSize(warpImg, 0)), vec2(1e-4));
 bool enlarged = max(d.x, d.y) < 0.95;
 if (any(lessThan(tv, vec2(0.0))) || any(greaterThan(tv, vec2(1.0)))) { result = c0; return; }
 float c = textureLod(covImg, tv, 0.0).r;
 if (c > 0.996) { result = c0; return; }
 vec3 moved = enlarged ? cubic(warpImg, tv, p.a.w) : textureLod(warpImg, tv, 0.0).rgb;
 if (c < 0.004) result = vec4(moved, c0.a);  // no HUD here: the moved scene
 else result = vec4(clamp(c0.rgb + (moved - enc(textureLod(sceneImg, tv, 0.0).rgb)) * (1.0 - c), 0.0, 1.0), c0.a);
 if (p.t.w > 0.5) result.rgb *= vec3(1.0, 0.6, 0.6);
}
)glsl";

const char* kHudMask = R"glsl(#version 450
layout(set=0,binding=0) uniform sampler2D scanImg;
layout(set=0,binding=1) uniform sampler2D sceneImg;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
layout(push_constant) uniform P { vec4 r0; vec4 r1; vec4 r2; vec4 t; vec4 z; vec4 rect; vec4 a; } p;
void main() {
 ivec2 sz = textureSize(scanImg, 0), b = ivec2(uv * vec2(sz) / 4.0) * 4;
 float m = 0.0;
 for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) {
  ivec2 c = min(b + ivec2(x, y), sz - 1);
  vec3 d = abs(texelFetch(scanImg, c, 0).rgb - texelFetch(sceneImg, c, 0).rgb);
  m = max(m, max(max(d.r, d.g), d.b));
 }
 result = vec4(m > p.t.z ? 1.0 : 0.0, 0.0, 0.0, 1.0);
}
)glsl";


// a small render target of the generation passes (RGBA8, GENERAL once drawn)
struct Target {
    Image img;
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer fb = VK_NULL_HANDLE;
};

constexpr float kNoMario = -10;
struct Push { float r0[4], r1[4], r2[4], t[4], z[4], rect[4], a[4], who[4]; };

struct Cam {
    scene_camera::View view{};
    uint64_t frame = 0;
    bool valid = false;
};

enum Skip { STILL, CUT, NO_CAMERA, NO_SCENE, OTHER_PICTURE, SKIPS };

struct Motion {
    float axis[3] = {}, angle = 0, move[3] = {}, mario[3] = {}, turn = 0, rise = 0;
    bool on = false, marioOn = false;
    Skip why = NO_CAMERA;
};

struct State {
    std::atomic<bool> enabled{false};
    std::mutex mu;
    Cam after, now, before;
    // the window-sized pictures handed to the present thread: real copies and generated ones (3 sets:
    // record()'s images stay unchanged until it was called twice more)
    Image real[3], gen[3][3];
    VkImageView realView[3]{}, genView[3][3]{};
    VkFramebuffer genFb[3][3]{};
    int next = 0, sets = 3, multiplier = 2;
    uint32_t w = 0, h = 0;
    Image scene, depth;
    uint64_t sceneFrame = ~0ull;
    uint32_t sceneAddr = 0, tvAddr = 0;
    VkRenderPass pass = VK_NULL_HANDLE;
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    std::vector<std::pair<const char*, VkPipeline>> pipelines;
    VkSampler nearest = VK_NULL_HANDLE;
    Target hudMask;
    uint64_t generated = 0, withCoverage = 0, skipped[SKIPS] = {};
    // the warped mesh: its pass (colour + depth), layout, pipeline, index buffer and targets
    VkRenderPass gridPass = VK_NULL_HANDLE;
    VkDescriptorSetLayout gridDsl = VK_NULL_HANDLE;
    VkPipelineLayout gridLayout = VK_NULL_HANDLE;
    VkPipeline gridPipe = VK_NULL_HANDLE, marioPipe = VK_NULL_HANDLE;
    bool gridFailed = false;
    VkBuffer gridIndex = VK_NULL_HANDLE;
    VmaAllocation gridIndexAlloc = nullptr;
    uint32_t gridCols = 0, gridRows = 0, gridIndices = 0;
    Image gridColor, gridDepth;
    VkImageView gridColorView = VK_NULL_HANDLE, gridDepthView = VK_NULL_HANDLE;
    VkFramebuffer gridFb = VK_NULL_HANDLE;
} S;

VkShaderModule module(const char* src, bool vertex, uint64_t* journalIdOut) {
    std::vector<uint32_t> spirv;
    std::string log;
    if (!compile_glsl(src, vertex, spirv, log)) {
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

void make_pass() {
    if (S.pass) return;
    VkAttachmentDescription a{};
    a.format = VK_FORMAT_R8G8B8A8_UNORM;
    a.samples = VK_SAMPLE_COUNT_1_BIT;
    a.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    a.finalLayout = VK_IMAGE_LAYOUT_GENERAL;  // read by the present thread
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sp{};
    sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sp.colorAttachmentCount = 1;
    sp.pColorAttachments = &ref;
    VkSubpassDependency deps[2] = {
        // the present thread's earlier read of the image, before it is written again
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0},
        // the sampled images were written by earlier passes and copies
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
         VK_ACCESS_SHADER_READ_BIT, 0}};
    VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rp.attachmentCount = 1;
    rp.pAttachments = &a;
    rp.subpassCount = 1;
    rp.pSubpasses = &sp;
    rp.dependencyCount = 2;
    rp.pDependencies = deps;
    VK_CHECK(vkCreateRenderPass(R.device, &rp, nullptr, &S.pass));

    VkDescriptorSetLayoutBinding b[4];
    for (uint32_t i = 0; i < 4; i++) b[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo dci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dci.bindingCount = 4;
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
VkPipeline create_pipeline(const char* src) {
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
    VkPipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = 15;
    VkPipelineColorBlendStateCreateInfo bs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    bs.attachmentCount = 1;
    bs.pAttachments = &blend;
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
    ci.pColorBlendState = &bs;
    ci.pDynamicState = &ds;
    ci.layout = S.layout;
    ci.renderPass = S.pass;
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

VkPipeline pipeline_for(const char* src) {
    for (auto& [k, v] : S.pipelines)
        if (k == src) return v;
    VkPipeline pl = create_pipeline(src);
    if (pl) S.pipelines.push_back({src, pl});
    return pl;
}

void release_images() {
    for (int i = 0; i < 3; i++) {
        for (int k = 0; k < 3; k++) {
            if (S.genFb[i][k]) vkDestroyFramebuffer(R.device, S.genFb[i][k], nullptr);
            if (S.genView[i][k]) vkDestroyImageView(R.device, S.genView[i][k], nullptr);
            if (S.gen[i][k].image) vmaDestroyImage(R.vma, S.gen[i][k].image, S.gen[i][k].alloc);
            S.genFb[i][k] = VK_NULL_HANDLE;
            S.genView[i][k] = VK_NULL_HANDLE;
            S.gen[i][k] = Image{};
        }
        if (S.realView[i]) vkDestroyImageView(R.device, S.realView[i], nullptr);
        if (S.real[i].image) vmaDestroyImage(R.vma, S.real[i].image, S.real[i].alloc);
        S.realView[i] = VK_NULL_HANDLE;
        S.real[i] = Image{};
    }
    S.w = S.h = 0;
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

// a small RGBA8 target of w x h (recreated when the size changes; the GPU may still read the old one:
// it is released once the frame is done)
bool ensure_target(Target& t, uint32_t w, uint32_t h) {
    if (t.img.image && t.img.width == w && t.img.height == h) return true;
    if (t.img.image) {
        Target old = t;
        on_complete([old]() mutable { release_target(old); });
        t = Target{};
    }
    if (!create_image(t.img, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D,
                      VK_FORMAT_R8G8B8A8_UNORM,
                      w, h, 1, 1, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, false, false, false))
        return false;
    t.view = make_view(t.img, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
    VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fi.renderPass = S.pass;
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
// one full-screen pass of `pipe` into framebuffer `fb` (w x h); up to 4 sampled inputs
void run_pass(VkCommandBuffer cmd, VkPipeline pipe, VkFramebuffer fb, uint32_t w, uint32_t h, const Input* in, int n, const Push& pc) {
    VkDescriptorSet set = alloc_descriptor_set(S.dsl);
    VkDescriptorImageInfo ii[4];
    VkWriteDescriptorSet wr[4]{};
    for (int k = 0; k < 4; k++) {
        const Input& x = in[k < n ? k : 0];  // unused bindings get the first input
        ii[k] = {x.sampler, x.view, x.layout};
        wr[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        wr[k].dstSet = set;
        wr[k].dstBinding = (uint32_t)k;
        wr[k].descriptorCount = 1;
        wr[k].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        wr[k].pImageInfo = &ii[k];
    }
    vkUpdateDescriptorSets(R.device, 4, wr, 0, nullptr);
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = S.pass;
    bi.framebuffer = fb;
    bi.renderArea = {{0, 0}, {w, h}};
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport vp{0, 0, (float)w, (float)h, 0, 1};
    VkRect2D sc{{0, 0}, {w, h}};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &sc);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.layout, 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, S.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
}


// ---- the warped mesh (kGridVertex / kGridFragment) ----
VkPipeline create_grid_pipeline(const char* vertex, const char* fragment, bool soft) {
    uint64_t vsId, fsId;
    VkShaderModule vs = module(vertex, true, &vsId), fs = module(fragment, false, &fsId);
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
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    ia.primitiveRestartEnable = VK_TRUE;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo dss{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    dss.depthTestEnable = VK_TRUE;
    dss.depthWriteEnable = VK_TRUE;
    dss.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    VkPipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = 15;
    blend.blendEnable = soft;
    blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    VkPipelineColorBlendStateCreateInfo bs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    bs.attachmentCount = 1;
    bs.pAttachments = &blend;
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
    ci.pDepthStencilState = &dss;
    ci.pColorBlendState = &bs;
    ci.pDynamicState = &ds;
    ci.layout = S.gridLayout;
    ci.renderPass = S.gridPass;
    const uint64_t stageIds[2]{vsId, fsId};
    const uint64_t journalId = compile_journal::pipeline_id(stageIds, 2);
    VkPipeline pipe = VK_NULL_HANDLE;
    VkResult r = VK_ERROR_UNKNOWN;
    if (!compile_journal::left_out(compile_journal::kPipeline, journalId)) {
        compile_journal::Scope journal(compile_journal::kPipeline, journalId);
        r = create_graphics_pipeline(&ci, &pipe);
    }
    vkDestroyShaderModule(R.device, vs, nullptr);
    vkDestroyShaderModule(R.device, fs, nullptr);
    if (r != VK_SUCCESS) {
        LOG("[framegen] warped mesh pipeline failed (%d): no in-between frames", (int)r);
        return VK_NULL_HANDLE;
    }
    return pipe;
}

bool make_grid_pipeline() {
    if (S.marioPipe) return true;
    if (S.gridFailed) return false;
    S.gridFailed = true;  // until it is made
    VkAttachmentDescription a[2]{};
    a[0].format = VK_FORMAT_R8G8B8A8_UNORM;
    a[0].samples = VK_SAMPLE_COUNT_1_BIT;
    a[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    a[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    a[0].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    a[1] = a[0];
    a[1].format = VK_FORMAT_D16_UNORM;
    a[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkAttachmentReference cref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, dref{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sp{};
    sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sp.colorAttachmentCount = 1;
    sp.pColorAttachments = &cref;
    sp.pDepthStencilAttachment = &dref;
    VkSubpassDependency deps[2] = {
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
         VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
             VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
         VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, 0},
        {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, 0}};
    VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rp.attachmentCount = 2;
    rp.pAttachments = a;
    rp.subpassCount = 1;
    rp.pSubpasses = &sp;
    rp.dependencyCount = 2;
    rp.pDependencies = deps;
    if (vkCreateRenderPass(R.device, &rp, nullptr, &S.gridPass) != VK_SUCCESS) return false;
    VkDescriptorSetLayoutBinding b[2];
    for (uint32_t i = 0; i < 2; i++)
        b[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo dci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dci.bindingCount = 2;
    dci.pBindings = b;
    if (vkCreateDescriptorSetLayout(R.device, &dci, nullptr, &S.gridDsl) != VK_SUCCESS) return false;
    VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo lci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    lci.setLayoutCount = 1;
    lci.pSetLayouts = &S.gridDsl;
    lci.pushConstantRangeCount = 1;
    lci.pPushConstantRanges = &push;
    if (vkCreatePipelineLayout(R.device, &lci, nullptr, &S.gridLayout) != VK_SUCCESS) return false;
    S.gridPipe = create_grid_pipeline(kGridVertex, kGridFragment, false);
    S.marioPipe = S.gridPipe ? create_grid_pipeline(kMarioVertex, kMarioFragment, true) : VK_NULL_HANDLE;
    if (!S.marioPipe) return false;
    S.gridFailed = false;
    return true;
}

void release_grid_targets() {
    if (S.gridFb) vkDestroyFramebuffer(R.device, S.gridFb, nullptr);
    if (S.gridColorView) vkDestroyImageView(R.device, S.gridColorView, nullptr);
    if (S.gridDepthView) vkDestroyImageView(R.device, S.gridDepthView, nullptr);
    if (S.gridColor.image) vmaDestroyImage(R.vma, S.gridColor.image, S.gridColor.alloc);
    if (S.gridDepth.image) vmaDestroyImage(R.vma, S.gridDepth.image, S.gridDepth.alloc);
    S.gridFb = VK_NULL_HANDLE;
    S.gridColorView = S.gridDepthView = VK_NULL_HANDLE;
    S.gridColor = S.gridDepth = Image{};
}

// the warped scene's targets at the TV picture's size, and the mesh's index buffer (strips, one per
// row of cells, joined by primitive restarts) for `cols` x `rows` vertices
bool ensure_grid(uint32_t w, uint32_t h, uint32_t cols, uint32_t rows) {
    if (!S.gridColor.image || S.gridColor.width != w || S.gridColor.height != h) {
        if (S.gridColor.image) {
            VkFramebuffer fb = S.gridFb;
            VkImageView cv = S.gridColorView, dv = S.gridDepthView;
            Image c = S.gridColor, d = S.gridDepth;
            on_complete([fb, cv, dv, c, d] {
                vkDestroyFramebuffer(R.device, fb, nullptr);
                vkDestroyImageView(R.device, cv, nullptr);
                vkDestroyImageView(R.device, dv, nullptr);
                vmaDestroyImage(R.vma, c.image, c.alloc);
                vmaDestroyImage(R.vma, d.image, d.alloc);
            });
            S.gridFb = VK_NULL_HANDLE;
            S.gridColorView = S.gridDepthView = VK_NULL_HANDLE;
            S.gridColor = S.gridDepth = Image{};
        }
        if (!create_image(S.gridColor, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, w, h, 1, 1, 1,
                          VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, false, false, false) ||
            !create_image(S.gridDepth, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_D16_UNORM, w, h, 1, 1, 1,
                          VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, false, true, false)) {
            release_grid_targets();
            return false;
        }
        S.gridColorView = make_view(S.gridColor, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
        S.gridDepthView = make_view(S.gridDepth, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_DEPTH_BIT);
        VkImageView views[2] = {S.gridColorView, S.gridDepthView};
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = S.gridPass;
        fi.attachmentCount = 2;
        fi.pAttachments = views;
        fi.width = w;
        fi.height = h;
        fi.layers = 1;
        if (vkCreateFramebuffer(R.device, &fi, nullptr, &S.gridFb) != VK_SUCCESS) {
            S.gridFb = VK_NULL_HANDLE;
            release_grid_targets();
            return false;
        }
    }
    if (S.gridIndex && S.gridCols == cols && S.gridRows == rows) return true;
    if (S.gridIndex) {
        VkBuffer b = S.gridIndex;
        VmaAllocation al = S.gridIndexAlloc;
        on_complete([b, al] { vmaDestroyBuffer(R.vma, b, al); });
        S.gridIndex = VK_NULL_HANDLE;
    }
    std::vector<uint32_t> idx;
    idx.reserve((size_t)2 * cols * (rows - 1) + rows);
    for (uint32_t y = 0; y + 1 < rows; y++) {
        for (uint32_t x = 0; x < cols; x++) {
            idx.push_back(y * cols + x);
            idx.push_back((y + 1) * cols + x);
        }
        idx.push_back(0xFFFFFFFFu);
    }
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = idx.size() * 4;
    bi.usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO;
    ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo info{};
    const VkResult made = vmaCreateBuffer(R.vma, &bi, &ai, &S.gridIndex, &S.gridIndexAlloc, &info);
    if (made != VK_SUCCESS || !info.pMappedData) {
        if (made == VK_SUCCESS) vmaDestroyBuffer(R.vma, S.gridIndex, S.gridIndexAlloc);
        S.gridIndex = VK_NULL_HANDLE;
        S.gridIndexAlloc = VK_NULL_HANDLE;
        return false;
    }
    std::memcpy(info.pMappedData, idx.data(), idx.size() * 4);
    vmaFlushAllocation(R.vma, S.gridIndexAlloc, 0, VK_WHOLE_SIZE);
    S.gridCols = cols;
    S.gridRows = rows;
    S.gridIndices = (uint32_t)idx.size();
    return true;
}

// draws the warped mesh into the grid targets
void run_grid(VkCommandBuffer cmd, const Input* in, const Push& pc) {
    VkDescriptorSet set = alloc_descriptor_set(S.gridDsl);
    VkDescriptorImageInfo ii[2];
    VkWriteDescriptorSet wr[2]{};
    for (int k = 0; k < 2; k++) {
        ii[k] = {in[k].sampler, in[k].view, in[k].layout};
        wr[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        wr[k].dstSet = set;
        wr[k].dstBinding = (uint32_t)k;
        wr[k].descriptorCount = 1;
        wr[k].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        wr[k].pImageInfo = &ii[k];
    }
    vkUpdateDescriptorSets(R.device, 2, wr, 0, nullptr);
    const uint32_t w = S.gridColor.width, h = S.gridColor.height;
    VkClearValue clears[2];
    clears[0].color = {{0, 0, 0, 0}};
    clears[1].depthStencil = {1.0f, 0};
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = S.gridPass;
    bi.framebuffer = S.gridFb;
    bi.renderArea = {{0, 0}, {w, h}};
    bi.clearValueCount = 2;
    bi.pClearValues = clears;
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport vp{0, 0, (float)w, (float)h, 0, 1};
    VkRect2D sc{{0, 0}, {w, h}};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &sc);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.gridPipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.gridLayout, 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, S.gridLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
    vkCmdBindIndexBuffer(cmd, S.gridIndex, 0, VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexed(cmd, S.gridIndices, 1, 0, 0, 0);
    if (pc.who[3] > kNoMario) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.marioPipe);
        vkCmdDraw(cmd, 4, 1, 0, 0);
    }
    vkCmdEndRenderPass(cmd);
}

bool keep(Image& kept, Image& from, VkImageAspectFlags aspect) {
    const bool depth = aspect == VK_IMAGE_ASPECT_DEPTH_BIT;
    if (kept.image && (kept.width != from.width || kept.height != from.height || kept.format != from.format)) {
        retire_image(kept);
        kept = Image{};
    }
    if (!kept.image && !create_image(kept, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, from.format, from.width, from.height, 1, 1, 1,
                                     VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, false, depth,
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
}  // namespace

bool enabled() { return S.enabled; }
int multiplier() { return S.multiplier; }
int real_slot(int steps) { return steps > 2 ? 1 : 0; }
void set_enabled(bool on, int multiplier) {
    S.enabled = on;
    S.multiplier = multiplier > 2 ? 4 : 2;
    LOG("[framegen] built-in %d fps generation %s", 30 * S.multiplier, on ? "on" : "off");
}

void note_camera(const scene_camera::View& v) {
    std::lock_guard<std::mutex> lk(S.mu);
    if (S.after.frame != R.frame + 1) {
        S.before = S.now;
        S.now = S.after;
    }
    S.after = {v, R.frame + 1, true};
}

void tv_picture(uint32_t addr) { S.tvAddr = addr; }

void scene_done(const uint32_t* regs, Surface* depth) {
    if (!S.enabled || S.sceneFrame == R.frame) return;
    Surface* color = color_target(regs, 0);
    if (!color || !color->img.image || !depth->img.image || color->img.type != VK_IMAGE_TYPE_2D || color->img.width != depth->img.width ||
        color->img.height != depth->img.height)
        return;
    if (!keep(S.scene, color->img, VK_IMAGE_ASPECT_COLOR_BIT) || !keep(S.depth, depth->img, VK_IMAGE_ASPECT_DEPTH_BIT)) return;
    S.sceneFrame = R.frame;
    S.sceneAddr = color->addr;
    hud_coverage_begin(color);
}

bool resize(uint32_t w, uint32_t h) {
    release_images();
    S.next = 0;
    S.sets = S.multiplier > 2 ? 2 : 3;
    for (int i = 0; i < S.sets; i++) {
        if (!create_image(S.real[i], VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, w, h, 1, 1, 1,
                          VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, false, false, false))
            return false;
        S.realView[i] = make_view(S.real[i], VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
        for (int k = 0; k < S.multiplier - 1; k++) {
            if (!create_image(S.gen[i][k], VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, w, h, 1, 1, 1,
                              VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, false, false, false))
                return false;
            S.genView[i][k] = make_view(S.gen[i][k], VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
        }
    }
    S.w = w;
    S.h = h;
    return true;
}

VkImageView view_of(const Image* img) {
    for (int i = 0; i < 3; i++) {
        if (img == &S.real[i]) return S.realView[i];
        for (int k = 0; k < 3; k++)
            if (img == &S.gen[i][k]) return S.genView[i][k];
    }
    return VK_NULL_HANDLE;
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
    float step[3], dist = 0, d[9], far = 0;
    for (int k = 0; k < 3; k++) {
        step[k] = b.eye[k] - a.eye[k];
        dist += step[k] * step[k];
    }
    if (std::sqrt(dist) >= 0.25f * c.distance) return m;
    for (int j = 0; j < 3; j++)
        for (int k = 0; k < 3; k++) {
            m.move[j] += c.axes[k * 3 + j] * step[k];
            m.mario[j] += c.axes[k * 3 + j] * (b.mario[k] - a.mario[k]);
        }
    for (int i = 0; i < 3; i++) {
        far += m.mario[i] * m.mario[i];
        for (int j = 0; j < 3; j++) {
            d[i * 3 + j] = 0;
            for (int k = 0; k < 3; k++) d[i * 3 + j] += a.axes[k * 3 + i] * b.axes[k * 3 + j];
        }
    }
    m.rise = b.mario[1] - a.mario[1];
    m.turn = std::remainder(b.marioTurn - a.marioTurn, 3.1415927f);
    m.marioOn = a.marioHere && b.marioHere && far < 4 && (far > 1e-6f || std::abs(m.turn) > 1e-3f);
    const float ax[3] = {d[7] - d[5], d[2] - d[6], d[3] - d[1]};
    const float l = std::sqrt(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
    const float angle = std::atan2(l * 0.5f, (d[0] + d[4] + d[8] - 1) * 0.5f);
    if (angle >= 0.5f) return m;
    if (angle > 1e-5f) {
        for (int j = 0; j < 3; j++) m.axis[j] = ax[j] / l;
        m.angle = angle;
    }
    m.why = STILL;
    m.on = m.angle > 0 || std::sqrt(dist) >= 1e-4f * c.distance || m.marioOn;
    return m;
}

void hold(VkCommandBuffer cmd, const Image& from, const Image& to, const VkRect2D& area) {
    image_barrier(cmd, to.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageCopy c{};
    c.srcSubresource = c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.srcOffset = c.dstOffset = {area.offset.x, area.offset.y, 0};
    c.extent = {area.extent.width, area.extent.height, 1};
    vkCmdCopyImage(cmd, from.image, VK_IMAGE_LAYOUT_GENERAL, to.image, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    image_barrier(cmd, to.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
}

std::vector<const Image*> record(VkCommandBuffer cmd, const Image& comp, VkImageView compView, const float tvRect[4], const VkRect2D& window, float upscale, bool generate, int steps) {
    std::vector<const Image*> out;
    if (!S.w) return out;
    static uint64_t recorded = 0;
    if (++recorded % 600 == 599)
        LOG("[framegen] %llu in-between frames generated (%llu with the HUD's coverage); shown as the real one: %llu nothing moves, %llu a cut, %llu no camera, %llu no 3D scene, %llu other picture on the TV",
            (unsigned long long)S.generated, (unsigned long long)S.withCoverage, (unsigned long long)S.skipped[STILL], (unsigned long long)S.skipped[CUT],
            (unsigned long long)S.skipped[NO_CAMERA], (unsigned long long)S.skipped[NO_SCENE], (unsigned long long)S.skipped[OTHER_PICTURE]);
    const int i = S.next;
    S.next = (S.next + 1) % S.sets;
    // the real picture: a copy of the window picture (the composite is drawn again next frame)
    image_barrier(cmd, S.real[i].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageCopy c{};
    c.srcSubresource = c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.extent = {S.w, S.h, 1};
    vkCmdCopyImage(cmd, comp.image, VK_IMAGE_LAYOUT_GENERAL, S.real[i].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    image_barrier(cmd, S.real[i].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                  VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    out.push_back(&S.real[i]);
    if (!generate || !make_grid_pipeline()) return out;
    make_pass();
    const int made = std::clamp(steps, 2, S.multiplier) - 1, realAt = real_slot(made + 1);
    out.assign(made + 1, &S.real[i]);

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
    auto time_of = [&](int k) {
        const int slot = k < realAt ? k : k + 1;
        return (float)(slot - realAt) / (float)(made + 1);
    };
    const bool scene = S.sceneFrame + 1 == R.frame && S.scene.image && S.depth.image && R.tv.img.image;
    bool wanted[3] = {}, any = false;
    for (int k = 0; k < made; k++) {
        const Motion& m = time_of(k) < 0 ? back : ahead;
        wanted[k] = scene && S.sceneAddr == S.tvAddr && m.on;
        any |= wanted[k];
        if (!wanted[k]) S.skipped[!scene ? NO_SCENE : S.sceneAddr != S.tvAddr ? OTHER_PICTURE : m.why]++;
    }
    if (!any) return out;
    const float tanX = now.view.tanX, tanY = now.view.tanY, znear = now.view.znear, zfar = now.view.zfar;
    float mario[3] = {}, up[3], flat[3];
    for (int j = 0; j < 3; j++) {
        up[j] = now.view.axes[3 + j];
        flat[j] = std::cos(now.view.marioTurn) * now.view.axes[j] - std::sin(now.view.marioTurn) * now.view.axes[6 + j];
        for (int k = 0; k < 3; k++) mario[j] += now.view.axes[k * 3 + j] * (now.view.mario[k] - now.view.eye[k]);
    }
    const float turn = std::atan2(flat[1] * up[2] - flat[2] * up[1], flat[0]);
    static const float hudThreshold = getenv("PAINTSPLASH_FRAMEGEN_HUD") ? (float)atof(getenv("PAINTSPLASH_FRAMEGEN_HUD")) : 3.0f / 255.0f;
    Push pc{{}, {}, {}, {tanX, tanY, hudThreshold, getenv("PAINTSPLASH_FRAMEGEN_TINT") ? 1.0f : 0.0f}, {znear, zfar, 1, 0}, {tvRect[0], tvRect[1], tvRect[2], tvRect[3]},
            {}};

    // sampled images: layouts the renderer tracks (recorded into this command buffer before the pass)
    prepare(S.depth, Use::SAMPLED);
    prepare(R.tv.img, Use::SAMPLED);
    prepare(S.scene, Use::SAMPLED);
    // views made per frame (the depth surface may be recreated); released once the frame is done
    VkImageView depthView = make_view(S.depth, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_DEPTH_BIT);
    VkImageView scanView = make_view(R.tv.img, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
    VkImageView sceneView = make_view(S.scene, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
    on_complete([depthView, scanView, sceneView] {
        vkDestroyImageView(R.device, depthView, nullptr);
        vkDestroyImageView(R.device, scanView, nullptr);
        vkDestroyImageView(R.device, sceneView, nullptr);
    });
    auto camera_at = [&](Push& p, float time) {
        const Motion& step = time < 0 ? back : ahead;
        const float a = step.angle * time, co = std::cos(a), si = std::sin(a), t = 1 - co;
        const float x = step.axis[0], y = step.axis[1], z = step.axis[2];
        const float m[9] = {t * x * x + co,     t * x * y - si * z, t * x * z + si * y, t * x * y + si * z, t * y * y + co,
                            t * y * z - si * x, t * x * z - si * y, t * y * z + si * x, t * z * z + co};
        float* rows[3] = {p.r0, p.r1, p.r2};
        for (int j = 0; j < 3; j++) {
            for (int c = 0; c < 3; c++) rows[j][c] = m[j * 3 + c];
            rows[j][3] = step.move[j] * time;
        }
        p.z[2] = step.mario[0] * time;
        p.z[3] = step.mario[1] * time;
        p.a[0] = step.mario[2] * time;
        p.who[3] = step.marioOn ? turn : kNoMario;
        p.rect[3] = turn + step.turn * time;
    };
    for (int k = 0; k < made; k++) {
        if (S.genFb[i][k] || !wanted[k]) continue;
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = S.pass;
        fi.attachmentCount = 1;
        fi.pAttachments = &S.genView[i][k];
        fi.width = S.w;
        fi.height = S.h;
        fi.layers = 1;
        VK_CHECK(vkCreateFramebuffer(R.device, &fi, nullptr, &S.genFb[i][k]));
    }
    auto finish = [&](bool withCov) {
        for (int k = 0; k < made; k++) {
            if (!wanted[k]) continue;
            out[k < realAt ? k : k + 1] = &S.gen[i][k];
            if (window.extent.width && window.extent.height) hold(cmd, comp, S.gen[i][k], window);
            S.generated++;
            if (withCov) S.withCoverage++;
        }
    };
    VkPipeline composePipe = pipeline_for(kCompose);
    Image* cov = hud_coverage(S.sceneFrame);
    VkPipeline maskPipe = cov ? VK_NULL_HANDLE : pipeline_for(kHudMask);
    const uint32_t tw = S.scene.width, th = S.scene.height;
    // a vertex every 2 TV pixels at 720 lines, every 3 at 1080 (about the same on the screen)
    const uint32_t cell = std::max(2u, (th + 359) / 360);
    const float margin = 0.08f;
    const uint32_t cols = (uint32_t)((tw * (1 + 2 * margin)) / cell) + 2, rows = (uint32_t)((th * (1 + 2 * margin)) / cell) + 2;
    const uint32_t mw = std::max(1u, (R.tv.img.width + 3) / 4), mh = std::max(1u, (R.tv.img.height + 3) / 4);
    if (composePipe && ensure_grid(tw, th, cols, rows) && (cov || (maskPipe && ensure_target(S.hudMask, mw, mh)))) {
        VkImageView covView = VK_NULL_HANDLE;
        if (cov) {
            prepare(*cov, Use::SAMPLED);
            covView = make_view(*cov, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
            on_complete([covView] { vkDestroyImageView(R.device, covView, nullptr); });
        } else {
            Input min_[2] = {{scanView, S.nearest, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                             {sceneView, S.nearest, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
            run_pass(cmd, maskPipe, S.hudMask.fb, mw, mh, min_, 2, pc);
        }
        Push gp = pc;
        gp.rect[0] = (float)cols;
        gp.rect[1] = (float)rows;
        gp.rect[2] = std::max(std::abs(ahead.rise), std::abs(back.rise)) > 1e-3f ? 0.35f : 0.15f;
        gp.a[2] = R.tv.srgb ? 1.0f : 0.0f;
        gp.a[1] = up[2];
        gp.t[2] = up[0];
        gp.t[3] = up[1];
        for (int k = 0; k < 3; k++) gp.who[k] = mario[k];
        Input gin[2] = {{depthView, S.nearest, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                        {sceneView, R.linearClamp, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        Push cp = pc;
        cp.a[2] = gp.a[2];
        cp.a[3] = upscale;
        Input cin[4] = {{compView, R.linearClamp, VK_IMAGE_LAYOUT_GENERAL},
                        {S.gridColorView, R.linearClamp, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                        {cov ? covView : S.hudMask.view, R.linearClamp, cov ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL},
                        {sceneView, R.linearClamp, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        for (int k = 0; k < made; k++) {
            if (!wanted[k]) continue;
            camera_at(gp, time_of(k));
            run_grid(cmd, gin, gp);
            run_pass(cmd, composePipe, S.genFb[i][k], S.w, S.h, cin, 4, cp);
        }
        finish(cov != nullptr);
        return out;
    }
    return out;
}

void destroy() {
    release_images();
    release_grid_targets();
    if (S.gridIndex) vmaDestroyBuffer(R.vma, S.gridIndex, S.gridIndexAlloc);
    S.gridIndex = VK_NULL_HANDLE;
    S.gridCols = S.gridRows = 0;
    release_target(S.hudMask);
    for (Image* kept : {&S.scene, &S.depth}) {
        if (kept->image) retire_image(*kept);
        *kept = Image{};
    }
}

}  // namespace gfx::rp
