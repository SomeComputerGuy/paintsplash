// Vulkan renderer internals.
#pragma once
#include <volk.h>  // Vulkan through function pointers (no prototypes; see create_device)

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "guest_picture.h"
#include "pass_stores.h"
#include "vk_formats.h"
#include "vk_mem_alloc.h"
#include "vk_record.h"

namespace gfx {

// the GPU driver lost the device (it hung or crashed): leaves a note for the app's next start, which
// offers to load another GPU driver (vk_device.cpp)
void vk_note_device_lost();
// vkWaitForFences for one fence without a time limit, but a submission that doesn't finish in 10 s
// counts as a GPU hang (a lost device the driver doesn't report): noted as above, then fatal, so the
// app shows its crash dialog at the next start instead of staying frozen (vk_device.cpp)
void wait_fence(VkFence f);
// vkCreateGraphicsPipelines with the pipeline cache, one at a time where the driver needs it (vk_device.cpp)
VkResult create_graphics_pipeline(const VkGraphicsPipelineCreateInfo* ci, VkPipeline* out, bool prepared = false);
VkResult create_compute_pipelines(uint32_t count, const VkComputePipelineCreateInfo* cis, VkPipeline* out);
bool pipeline_cached(uint64_t content);
bool pipeline_prepared(uint64_t content);  // ... in the cache of those not drawn yet (first_visit.h)
void note_cached_pipeline(uint64_t content, bool prepared = false);
void note_made_pipeline(uint64_t content, uint64_t lasting, bool prepared);  // the driver made it; 0 = no name
size_t prepared_pipeline_bytes();
size_t most_prepared_bytes();
bool cached_pipelines_known();
void renew_pipeline_caches();
void request_cache_saves();
void save_caches_by_time();
#define VK_CHECK(x)                                                                     \
    do {                                                                                \
        VkResult r_ = (x);                                                              \
        if (r_ == VK_ERROR_DEVICE_LOST) ::gfx::vk_note_device_lost();                   \
        if (r_ != VK_SUCCESS) fatal("%s failed: VkResult %d (%s:%d)", #x, (int)r_, __FILE__, __LINE__); \
    } while (0)

// what an image is about to be used for; decides its layout and the barrier before that use
enum class Use : uint8_t { NONE, SAMPLED, COLOR, DEPTH, DEPTH_READ, COPY_SRC, COPY_DST };

// A Vulkan image with its tracked layout (one layout for all subresources).
struct Image {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageType type = VK_IMAGE_TYPE_2D;
    VkImageViewType viewType = VK_IMAGE_VIEW_TYPE_2D;  // natural view type
    uint32_t width = 0, height = 0, depth = 1, layers = 1, mips = 1;
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    Use use = Use::NONE;
    // while sampled: the shader stages its last write was made visible to, and the use that wrote it
    // (a reader in another stage needs a barrier of its own)
    VkPipelineStageFlags readStages = 0;
    Use writtenAs = Use::NONE;
    bool cube = false;  // created cube compatible
    std::vector<VkImageView> attachViews;  // per layer, for rendering
    // A clear of one layer not recorded yet (clear_surface): the next render pass that draws into all
    // of it clears it with its load op (no separate pass over the image, which tiled GPUs pay dearly
    // for); any other use records it first (prepare).
    struct PendingClear {
        bool on = false;
        uint32_t layer = 0;
        VkImageAspectFlags aspects = 0;
        VkClearValue value{};
    } pendingClear;
    VkImageUsageFlags usage = 0;
    ImagePass lastPass;
    struct UnreadCopy {
        uint64_t commands = 0;
        size_t at = 0;
    } unreadCopy;
    uint64_t contents = 0;
    uint64_t usedIn = 0;
    uint32_t madeAnew = 0;
};

struct LetterSheet;

// A host image backing a guest surface (render target, depth buffer or sampled texture).
struct Surface {
    Image img;
    uint32_t addr = 0, mipAddr = 0;
    uint32_t width = 0, height = 0, slices = 1, pitch = 0, mips = 1;
    uint32_t format = 0;       // E_GX2SURFFMT
    uint32_t dim = 1;          // E_DIM
    uint32_t tileMode = 0;     // E_HWTILEMODE
    uint32_t swizzle = 0;
    bool isDepth = false;
    bool gpuWritten = false;   // contents produced by the GPU; never reload from guest memory
    bool evicted = false;
    uint64_t writeSeq = 0;     // when the GPU last wrote it (several surfaces can alias one address)
    uint64_t contentHash = 0;  // hash of guest data at last upload
    uint64_t lastCheckedFrame = ~0ull;
    uint64_t lastSampledFrame = 0;  // CPU textures: the last frame a draw sampled it (evict_unused_textures)
    uint64_t sparseHash = 0;   // cheap per-frame change check (a few hundred samples)
    uint64_t checkGen = 0;     // write tracking (mem_writes.h) when the contents were last compared
    uint32_t dataSize = 0;     // base level size in guest memory
    uint64_t clearSeq = 0;
    bool dirty = true;         // new, or invalidated by the game: do a full check
    FormatInfo fmt;
    float rscale = 1.0f;              // resolution scale: image size / guest size (render targets only)
    float ax = 1.0f, ay = 1.0f;
    Surface* feedbackCopy = nullptr;  // copy sampled while this surface is a bound attachment
    uint64_t mipChainKey[16] = {};    // per coarser level: what it was built from (with_mip_chain)
    uint32_t mipChainLevels = 0;      // ... and how many of its levels are valid
    bool mipsInPlace = false;         // the image itself was given the levels (with_mip_chain)
    LetterSheet* letters = nullptr;
    bool buttons = false;             // shows a button of the controller (button_pictures.h)
    Surface* volume = nullptr;        // a render target with slices, as the 3D texture the game samples
    uint64_t volumeSeq = ~0ull;       // writeSeq of the source when volume was last copied
    bool aliased = false;             // another colour surface of the same texel bits shares the address
    uint64_t writtenBackSeq = 0;      // linear render targets: writeSeq when last written to guest memory
    GuestPicture guest;
    uint64_t lastDrawFrame = ~0ull;   // render targets: the last frame drawn into
    uint64_t lastWriteFrame = ~0ull;
    uint32_t writeStreak = 0;
    bool sampledSinceWrite = false;
    struct DynresSpare {
        Image img;
        float rscale = 1.0f, ax = 1.0f, ay = 1.0f;
    };
    std::vector<DynresSpare> dynresSpares;
    struct ShapeSpare : DynresSpare {
        Surface *feedbackCopy = nullptr, *volume = nullptr;
    };
    ShapeSpare shapeSpare;
};

// A display output: the TV or the GamePad screen, composed into the Android surface.
struct Screen {
    Image img;                          // last image copied to the scan buffer
    VkImageView view = VK_NULL_HANDLE;  // for presentation
    VkImage viewed = VK_NULL_HANDLE;
    std::atomic<bool> srgb{false};      // scan buffer is sRGB: presentation applies the encoding
    bool fill = false, fillNext = false;
    float dark = 0, darkNext = 0;
    float tall = 1, wide = 1;
    bool exact = false;  // as large as it is drawn: put on whole pixels
    float scale = 1;     // what brings its points to the display's range
};

struct DrcPage {
    virtual ~DrcPage() = default;
    virtual bool changed() = 0;
    virtual void prepare() = 0;
    virtual bool covers() const = 0;
    virtual bool stays() const { return false; }
    virtual void draw(VkCommandBuffer cmd, VkRenderPass pass, VkFormat format, VkExtent2D size) = 0;
};
void set_drc_page(DrcPage* page);
void set_page(DrcPage* page);

struct DrcMarks {
    virtual ~DrcMarks() = default;
    virtual void draw(Image& picture, bool linear, float across, float page) = 0;  // shares of the width and the height the GamePad page has in it
};
void set_drc_marks(DrcMarks* marks);

uint64_t next_write_seq();
uint64_t write_seq();  // the latest; changes whenever a surface is written, uploaded or invalidated

// Transient GPU-visible memory for one draw's data (vertices, indices, uniforms, uploads).
struct Upload {
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    uint8_t* ptr = nullptr;  // mapped
};

struct Renderer {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice pd = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t queueFamily = 0;
    VmaAllocator vma = nullptr;
    VkPhysicalDeviceProperties props{};
    std::string driverInfo;  // the running driver's name and version
    VkDriverId driverID = (VkDriverId)0;  // VkPhysicalDeviceDriverProperties::driverID (0: unknown)
    VkPhysicalDeviceFeatures features{};  // enabled features
    bool mirrorClampToEdge = false;
    bool uploadCached = false;   // transient upload memory is CPU-cached (copy_deduped compares in it)
    bool shaderFloat16 = false;  // 16-bit float arithmetic in shaders (frame generation)
    std::mutex queueMutex;  // vkQueueSubmit/Present from the render thread, waits from the UI thread
    // vkAcquireNextImageKHR (render thread) and vkQueuePresentKHR (record thread) on the same swapchain
    // need external synchronization; taken before queueMutex
    std::mutex swapchainMutex;

    VkCommandPool cmdPool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;  // recording, or null
    uint64_t cmdSerial = 0;                // increments with every command buffer begun
    // open render pass
    VkRenderPass pass = VK_NULL_HANDLE;
    Surface* passColor[8] = {};
    Surface* passDepth = nullptr;
    bool passDepthRead = false;
    uint32_t mainDepthAddr = 0;  // guest address of the last TV-sized (1280x720) depth buffer drawn with (peek_z)
    uint32_t passColorSlice[8] = {}, passDepthSlice = 0;
    uint32_t passWidth = 0, passHeight = 0;

    Screen tv, drc;
    VkSampler linearClamp = VK_NULL_HANDLE;

    // surfaces keyed by guest address (several may share an address with different shapes)
    std::unordered_multimap<uint32_t, std::unique_ptr<Surface>> surfaces;

    uint64_t frame = 0, picture = 1;
    uint64_t drawCount = 0;
};
extern bool g_store_none;
extern Renderer R;
inline void first_use(Image& img, bool replaced) {
    if (img.usedIn == R.picture) return;
    img.usedIn = R.picture;
    img.madeAnew = replaced ? img.madeAnew + 1 : 0;
}
inline void mark_gpu_written(Surface* s) {
    s->gpuWritten = true;
    s->writeSeq = next_write_seq();
    s->sampledSinceWrite = false;
    if (s->lastWriteFrame != R.frame) {
        s->writeStreak = s->lastWriteFrame + 1 == R.frame ? s->writeStreak + 1 : 1;
        s->lastWriteFrame = R.frame;
    }
}

// ---- command recording (render thread)
VkCommandBuffer command_buffer();  // begins one if needed
void end_pass();                   // close the open render pass, if any
// run `fn` once the GPU finished everything recorded so far (on the render thread, during a later poll)
void on_complete(std::function<void()> fn);
// descriptor sets live until the command buffer they are used in has completed
VkDescriptorSet alloc_descriptor_set(VkDescriptorSetLayout layout);
uint32_t& draws_since_commit();  // draws recorded since the last submission
// make an image ready for `use` (records a barrier; ends the render pass if needed)
void prepare(Image& img, Use use);
bool copy_whole(Image& from, Image& to);
extern std::pair<Surface*, Surface*> g_game_copy;
struct DepthCopy {
    Surface *from = nullptr, *to = nullptr;
    bool waits = false, usedOtherwise = false, made = false;
};
extern DepthCopy g_depth_copy;
struct ColorCopy {
    Surface *from = nullptr, *to = nullptr;
    bool waits = false;
};
extern ColorCopy g_color_copy;
struct PictureTwin {
    Surface target;
    const Image *of = nullptr, *asked = nullptr;
};
extern PictureTwin g_twin;
bool leave_depth_copy(Surface* from, Surface* to);
void make_depth_copy();
void forget_depth_copy();
bool leave_color_copy(Surface* from, Surface* to);
void make_color_copy();
void forget_color_copy();
bool depth_read_while_attached(VkFormat f);
bool interchangeable(const Image& a, const Image& b);
struct KeptImage {
    Image own;
    Image* at = nullptr;
    uint64_t frame = ~0ull;
    std::vector<VkRect2D> areas;
    const char* name = "";
};
extern const bool g_check_draws;  // PAINTSPLASH_CHECK_DRAWS
void check_same(const char* what, bool same);
extern uint64_t g_keeps;  // calls of keep_later
void keep_later(KeptImage& k, Image& from, const char* name, std::vector<VkRect2D> areas = {});
Image* kept_in(KeptImage& k, uint64_t frame);
void forget(KeptImage& k);
void forget_image(const Image& old);
void before_write(Image& img, bool replaced = false);
extern uint64_t g_image_swap_gen;
extern uint64_t g_inval_gen;
void swap_images(Image& a, Image& b);
// for sampling by these shader stages only (VK_PIPELINE_STAGE_VERTEX/FRAGMENT_SHADER_BIT): the GPU
// can still overlap the other stages' work with the write before
void prepare_read(Image& img, VkPipelineStageFlags stages);
// a clear waiting for the render pass that draws into all of layer `layer` (w x h): taken over as its load op
bool take_pending_clear(Image& img, uint32_t layer, uint32_t w, uint32_t h, VkImageAspectFlags& aspects, VkClearValue& value);
void drop_last_store(Image& img, uint32_t layer);

// a surface was added or its data size changed (invalidate's address index)
void surfaces_changed();

void prof_cmd_begin();
void prof_cmd_end();
void prof_pass_begin(uint32_t w, uint32_t h, const VkFormat* colors, uint32_t nColors, VkFormat depth, uint32_t addr);
void prof_pass_end();
void prof_draw(uint32_t ps);
void prof_op_begin(VkCommandBuffer cmd, const char* kind, uint32_t w = 0, uint32_t h = 0);
void prof_op_end(VkCommandBuffer cmd);
bool prof_timed();
void prof_shown_begin(VkCommandBuffer cmd, uint32_t slot, bool timed, const char* kind, uint32_t w, uint32_t h);
void prof_shown_end(VkCommandBuffer cmd, uint32_t slot);
struct ProfName {
    explicit ProfName(const char* name, uint32_t addr = 0);
    ~ProfName();
    const char* before;
    uint32_t beforeAddr;
};
void prof_frame();
bool gpu_timestamps();  // the GPU can time command buffers

void occlusion_prepare();
void occlusion_draw(float imagePixelsPerGuestPixel);
void occlusion_pause();

// ---- transient memory
Upload upload_alloc(VkDeviceSize size, VkDeviceSize align = 256);
Upload upload(const void* data, VkDeviceSize size, VkDeviceSize align = 256);

// ---- images
bool create_image(Image& img, VkImageType type, VkImageViewType viewType, VkFormat format, uint32_t w, uint32_t h,
                  uint32_t depth, uint32_t layers, uint32_t mips, VkImageUsageFlags usage, bool cube, bool isDepth, bool stencil,
                  bool dedicated = false);
VkImageView attachment_view(Image& img, uint32_t layer);
VkImageView make_view(Image& img, VkImageViewType type, uint32_t baseLayer, uint32_t layers, VkComponentMapping sw,
                      VkImageAspectFlags aspect);

// ---- surfaces
struct SurfaceDesc {
    uint32_t addr = 0, mipAddr = 0, width = 0, height = 0, slices = 1, pitch = 0, mips = 1;
    uint32_t format = 0, dim = 1, tileMode = 0, swizzle = 0;
    bool isDepth = false;
};
Surface* find_or_create_surface(const SurfaceDesc& d, bool forRendering);
Surface* color_target(const uint32_t* regs, int index, uint32_t* slice = nullptr, bool adopt = true);
Surface* adopt_newer_alias(Surface* s);
Surface* depth_target(const uint32_t* regs, uint32_t* slice = nullptr);             // from DB_DEPTH_* registers
Surface* surface_from_color_buffer(uint32_t gx2ColorBuffer, uint32_t* firstSlice = nullptr, uint32_t* numSlices = nullptr);
Surface* surface_from_depth_buffer(uint32_t gx2DepthBuffer, uint32_t* firstSlice = nullptr, uint32_t* numSlices = nullptr);
// from SQ_TEX_RESOURCE words; maxLevels: the mip levels the sampler can reach (a rendered picture's
// mip chain is built that far)
Surface* sampled_texture(const uint32_t* texWords, bool isDepthSampler, uint32_t maxLevels = 16);
void write_back_linear();  // GX2DrawDone: render results the CPU reads, to guest memory
void shader_cache_flush();
void upload_surface(Surface* s);
uint64_t content_hash(const uint8_t* p, size_t n);
uint64_t picture_hash(const uint8_t* p, size_t n);
std::vector<uint8_t> stored_blocks(const Surface* s, uint32_t addr);
bool paint_buttons(const Surface* s, std::vector<uint8_t>& data, bool blocks);
LetterSheet* letter_sheet(const Surface* s, const std::vector<uint8_t>& data, bool blocks);
void follow_controller();  // frame boundary
Image* sharp_letters(LetterSheet* sheet);
// a private image like `like` (render targets the game doesn't know about)
bool create_surface_image(Surface* s, bool forRendering);
bool create_surface_image_at(Surface* s, bool forRendering, float scale);
float resolution_scale();
bool is_sun_map(const Surface* s);
float sun_map_scale();
void resolution_wanted(float out[2]);  // the settings for the TV and the GamePad picture, also when not in use yet; 0: the display's
uint64_t image_bytes(const Image& img);
uint64_t scaled_bytes();  // of the pictures that follow the resolution (render thread)
void first_draw_begins();
void forget_remembered_draws();
void refuse_larger_sun_maps();
void latch_resolution_scale();  // frame boundary (swap)
// the overlay: {scale in effect, 3D view width, height} (any thread)
void resolution_shown(float out[3]);
// ---- dynamic resolution (vk_dynres.cpp): the scale goes down to `min` when the GPU holds the game
// below its frame rate, and back up to the Rendering resolution setting; 0 = off
void set_dynamic_resolution_min(float min);
float dynamic_resolution_min();
bool dynamic_resolution_on();
float dynamic_resolution_busy();      // GPU busy share 0..1 over the last half second, -1 when off
void dynres_gpu_interval(double startNs, double endNs);
bool low_memory();
bool tv_copy_waits(const Surface* s);
bool tv_page_unseen(const Surface* s);
bool shown_copy_waits(const Surface* s);
void draw_tv_page(uint32_t addr);
void reset_deferred_draws();
void reset_deferred_device_state();
float dynres_scale(float setting);
int dynamic_resolution_level();
int dynamic_resolution_lowest();
float dynamic_resolution_level_factor(int level);
// a render target made at another scale: reallocate it at the current one, keeping its contents
Surface* rescaled(Surface* s);
// forget everything that refers to `old` and free it once the GPU is done with it
void retire_image(const Image& old);
void retire_images(const std::vector<Image>& olds);  // several at once (one cache flush)
void evict_unused_textures(bool all);  // frame boundary: textures the game hasn't sampled for minutes
void give_back_made_again();
void give_back_kept_buffers();
void give_back_redrawn();
void make_redrawn();
int memory_line();      // MB above the low-memory line that stay free (vk_dynres.cpp)
int memory_room();      // as memory_headroom, read now
int memory_headroom();  // MB above Android's low-memory line (set_memory_headroom), -1 when not known
// 60 fps (generated, reproj.cpp): from the first layout on the TV picture each HUD draw also writes how
// much it covers (vk_draw.cpp); the coverage of `frame`'s HUD if every HUD draw wrote it, else null
void hud_coverage_begin(Surface* tv);
void hud_coverage_end(Surface* picture);
Image* hud_coverage(uint64_t frame);
bool off_tv_drawn();
bool scene_unseen();
bool pad_left_out(const Surface* target);
bool waited_for_shaders(uint64_t& before);  // since the last call with this `before`
bool pad_old();

// ---- shaders (vk_shader.cpp)
void shader_compiler_init();
void compile_journal_open_early();
// GLSL (Cemu decompiler output, Vulkan flavour) -> SPIR-V; false and a log message on errors
bool compile_glsl(const char* src, bool vertex, std::vector<uint32_t>& spirv, std::string& log, bool relaxedPrecision = false);

// ---- debugging (vk_device.cpp)
using TakePng = std::function<void(std::vector<uint8_t>)>;  // on a thread of its own; empty: no picture
bool dump_texture(Image& img, const char* name, bool async, bool srgbEncode, TakePng take = {});  // take: gets the PNG instead of a file
bool log_this_frame();

}  // namespace gfx
