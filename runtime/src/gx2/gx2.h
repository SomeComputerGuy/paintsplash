// Internal interfaces between the GX2 layer and the renderer.
#pragma once
#include <chrono>
#include <cstdint>
#include <functional>

struct LatteFetchShader;
namespace GX2 {
struct GX2ColorBuffer;
struct GX2DepthBuffer;
}

namespace gx2 {
uint32_t color_buffer_address(const GX2::GX2ColorBuffer* cb);
uint32_t color_buffer_slices(const GX2::GX2ColorBuffer* cb);
LatteFetchShader* build_fetch_shader(uint32_t program);  // from our encoded fetch "program"
bool note_gx2_init();
bool frozen();
}  // namespace gx2

// The renderer backend (Vulkan). All calls come from the thread executing GX2
// commands, in submission order. Guest structures are passed by guest address.
namespace gx2 {
constexpr uint32_t kDepthSlicesReg = 0xA002;  // our convention (unused register): depth buffer array size
}
// g_shader_reg_kind (gx2_core.cpp): what a change of a register means for the renderer's shader key
enum : uint8_t { kShaderRegNever = 0, kShaderRegAlways = 1, kShaderRegCheck = 2 };

namespace gfx {
const char* backend_name();      // "Vulkan"
void init();                     // create device; call on the main thread before the game starts
void draw(const uint32_t* regs, uint32_t prim, uint32_t count, uint32_t indexType, uint32_t indexAddr,
          uint32_t baseVertex, uint32_t instances);
void clear_color(const uint32_t* regs, uint32_t colorBuffer, const float rgba[4]);
void clear_depth_stencil(const uint32_t* regs, uint32_t depthBuffer, float depth, uint32_t stencil, uint32_t flags);
void copy_surface(uint32_t src, uint32_t srcMip, uint32_t srcSlice, uint32_t dst, uint32_t dstMip, uint32_t dstSlice);
void copy_to_scan(uint32_t colorBuffer, uint32_t target);  // target: 1 = TV, 4 = DRC (GamePad)
void drc_fill_next(float light);
void title_picture_load();
void title_picture(uint32_t colorBuffer, uint32_t kind, const float shape[3]);
void title_show();
void draw_corners();
void set_tv_shape(float wide, float up, float down, bool lasting);
bool tv_shape_lasts();
void tv_shape(float& wide, float& up, float& down);
void swap();                     // present the TV scan buffer
void show_again();
void show_page();
void leave();
void come_back();
bool low_memory();
void file_opened(const std::string& path);  // the game opened one of its own (vk/first_visit.h)
bool picture_wanted();
void cache_warm_held();          // the game holds without frames: more of the shader cache warming at once
// a render target of the TV picture's shape (not the GamePad's 854x480)
bool target_is_tv(uint32_t w, uint32_t h);
uint64_t frames_completed();
void wait_frames_completed(uint64_t frames, std::chrono::microseconds longest);
bool wait_frames_completed_parked(uint64_t frames, std::chrono::steady_clock::time_point deadline);
void set_tv_format(uint32_t gx2Format, bool tv);  // GX2SetTVBuffer / GX2SetDRCBuffer
void invalidate(uint32_t flags, uint32_t addr, uint32_t size);
void flush();                    // submit queued GPU work
void wait_idle();                // block until the GPU finished
void draw_done(bool idle);
extern bool g_occlusion_asked;
void occlusion_begin(uint32_t id);
bool occlusion_end(uint32_t id, std::function<void(uint64_t)> done);
void occlusion_forget();
void take_tv_dumps();
}  // namespace gfx
