#include <atomic>
#include <cmath>
#include <set>
#include <tuple>
#include <unistd.h>
#include <unordered_set>
// Guest surfaces <-> Vulkan images: render targets, depth buffers, sampled textures. Tiled layouts are decoded with the vendored LatteAddrLib.
#include "Cafe/HW/Latte/ISA/LatteReg.h"
#include "Cafe/HW/Latte/ISA/RegDefines.h"
#include "Cafe/HW/Latte/LatteAddrLib/LatteAddrLib.h"
#include "game_state.h"
#include "gx2/gx2.h"
#include "looks.h"
#include "gx2_texture_regs.h"
#include "surface_key.h"
#include "mem_writes.h"
#include "runtime.h"
#include "savestate.h"
#include "still_picture.h"
#include "../../third_party/paintsplash_vk/bc_decoder_choice.h"
#include "../../third_party/paintsplash_vk/bc_reference.h"
#include "texture_levels.h"
#include "texture_swizzle.h"
#include "vk.h"
#include "reproj.h"
#include "resscale_core.h"
#include "vk_compile_journal.h"
#include "vk_window.h"
#if defined(__aarch64__) && defined(__linux__)
#include <arm_acle.h>
#include <sys/auxv.h>
#define SURF_HAS_CRC32 (getauxval(AT_HWCAP) & (1UL << 7))
#elif defined(__aarch64__) && defined(_WIN32)
#include <arm_acle.h>
#include <windows.h>
#define SURF_HAS_CRC32 IsProcessorFeaturePresent(PF_ARM_V8_CRC32_INSTRUCTIONS_AVAILABLE)
#elif defined(__aarch64__) && defined(__APPLE__)
#include <arm_acle.h>
#define SURF_HAS_CRC32 1
#elif defined(__SSE4_2__)
#include <nmmintrin.h>
#define SURF_HAS_SSE_CRC32 1
#endif


namespace gfx {

#ifdef SURF_HAS_CRC32
static const bool g_surf_has_crc = SURF_HAS_CRC32 != 0;

__attribute__((target("crc"))) static uint64_t content_hash_crc(const uint8_t* p, size_t n) {
    const size_t step = n > (1 << 16) ? 64 : 8;
    const size_t skew = step == 64 ? 8 : 0;
    uint32_t a = 0x243F6A88u, b = 0x13198A2Eu, c = 0xA4093822u, d = 0x082EFA98u;
    size_t i = 0;
    for (; i + 3 * step + skew + 8 <= n; i += 4 * step) {
        uint64_t w0, w1, w2, w3;
        memcpy(&w0, p + i, 8);
        memcpy(&w1, p + i + step + skew, 8);
        memcpy(&w2, p + i + 2 * step, 8);
        memcpy(&w3, p + i + 3 * step + skew, 8);
        a = __crc32cd(a, w0);
        b = __crc32cd(b, w1);
        c = __crc32cd(c, w2);
        d = __crc32cd(d, w3);
    }
    for (; i + 8 <= n; i += step) {
        uint64_t w;
        memcpy(&w, p + i, 8);
        a = __crc32cd(a, w);
    }
    if (step == 8)
        for (; i < n; i++) a = __crc32cb(a, p[i]);
    uint64_t lo = ((uint64_t)a << 32) | b, hi = ((uint64_t)c << 32) | d;
    return lo * 0xFF51AFD7ED558CCDull ^ (hi << 29 | hi >> 35) * 0xC4CEB9FE1A85EC53ull ^ n;
}
#endif

// The same on every processor: vk_letters.cpp knows pictures of the game by it
uint64_t picture_hash(const uint8_t* p, size_t n) {
    const size_t step = n > (1 << 16) ? 64 : 8;
    uint64_t a = 0x243F6A8885A308D3ull, b = 0x13198A2E03707344ull, c = 0xA4093822299F31D0ull, d = 0x082EFA98EC4E6C89ull;
    auto lane = [](uint64_t& h, const uint8_t* q) {
        uint64_t w;
        memcpy(&w, q, 8);
        h = (h ^ w) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 29;
    };
    const size_t skew = step == 64 ? 8 : 0;
    size_t i = 0;
    for (; i + 3 * step + skew + 8 <= n; i += 4 * step) {
        lane(a, p + i);
        lane(b, p + i + step + skew);
        lane(c, p + i + 2 * step);
        lane(d, p + i + 3 * step + skew);
    }
    for (; i + 8 <= n; i += step) lane(a, p + i);
    if (step == 8)
        for (; i < n; i++) a = (a ^ p[i]) * 0x100000001B3ull;
    return (a ^ (b << 17 | b >> 47)) * 0xFF51AFD7ED558CCDull ^ (c ^ (d << 41 | d >> 23)) * 0xC4CEB9FE1A85EC53ull ^ n;
}

uint64_t content_hash(const uint8_t* p, size_t n) {
#ifdef SURF_HAS_CRC32
    if (g_surf_has_crc) return content_hash_crc(p, n);
#endif
#ifdef SURF_HAS_SSE_CRC32
    const size_t step = n > (1 << 16) ? 64 : 8;
    const size_t skew = step == 64 ? 8 : 0;
    uint64_t a = 0x243F6A8885A308D3ull, b = 0x13198A2E03707344ull, c = 0xA4093822299F31D0ull, d = 0x082EFA98EC4E6C89ull;
    size_t i = 0;
    for (; i + 3 * step + skew + 8 <= n; i += 4 * step) {
        uint64_t w0, w1, w2, w3;
        memcpy(&w0, p + i, 8);
        memcpy(&w1, p + i + step + skew, 8);
        memcpy(&w2, p + i + 2 * step, 8);
        memcpy(&w3, p + i + 3 * step + skew, 8);
        a = _mm_crc32_u64(a, w0);
        b = _mm_crc32_u64(b, w1);
        c = _mm_crc32_u64(c, w2);
        d = _mm_crc32_u64(d, w3);
    }
    for (; i + 8 <= n; i += step) {
        uint64_t w;
        memcpy(&w, p + i, 8);
        a = _mm_crc32_u64(a, w);
    }
    if (step == 8)
        for (; i < n; i++) a = _mm_crc32_u8((uint32_t)a, p[i]);
    return (a ^ (b << 17 | b >> 47)) * 0xFF51AFD7ED558CCDull ^ (c ^ (d << 41 | d >> 23)) * 0xC4CEB9FE1A85EC53ull ^ n;
#else
    return picture_hash(p, n);
#endif
}

static uint64_t g_write_seq = 0;
static std::vector<Surface*> g_linear_targets;  // linear-aligned colour render targets (never freed: see evict_unused_textures)
static bool restore_evicted(Surface* s, bool forRendering = false);
static void take_cpu_writes(Surface* s);
uint64_t next_write_seq() { return ++g_write_seq; }
uint64_t write_seq() { return g_write_seq; }

// image shape for a surface: Vulkan image type, natural view type, layers, depth
static void image_shape(uint32_t dim, uint32_t slices, bool forRendering, VkImageType& type, VkImageViewType& view, uint32_t& layers,
                        uint32_t& depth, bool& cube) {
    type = VK_IMAGE_TYPE_2D;
    view = VK_IMAGE_VIEW_TYPE_2D;
    layers = 1;
    depth = 1;
    cube = false;
    switch ((Latte::E_DIM)dim) {
    case Latte::E_DIM::DIM_1D: type = VK_IMAGE_TYPE_1D; view = VK_IMAGE_VIEW_TYPE_1D; break;
    case Latte::E_DIM::DIM_1D_ARRAY: type = VK_IMAGE_TYPE_1D; view = VK_IMAGE_VIEW_TYPE_1D_ARRAY; layers = slices; break;
    case Latte::E_DIM::DIM_3D: type = VK_IMAGE_TYPE_3D; view = VK_IMAGE_VIEW_TYPE_3D; depth = slices; break;
    case Latte::E_DIM::DIM_CUBEMAP:
        layers = std::max<uint32_t>(slices / 6, 1) * 6;
        cube = true;
        view = layers > 6 ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : VK_IMAGE_VIEW_TYPE_CUBE;
        break;
    case Latte::E_DIM::DIM_2D_ARRAY: case Latte::E_DIM::DIM_2D_ARRAY_MSAA: view = VK_IMAGE_VIEW_TYPE_2D_ARRAY; layers = slices; break;
    default:
        if (slices > 1) { view = VK_IMAGE_VIEW_TYPE_2D_ARRAY; layers = slices; }
        break;
    }
    if (forRendering && type != VK_IMAGE_TYPE_2D) {  // render targets are 2D (arrays)
        type = VK_IMAGE_TYPE_2D;
        view = layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
        layers = std::max(layers, depth);
        depth = 1;
        cube = false;
    }
}

// Rendering at a higher (or lower) resolution than the console: render targets with the screen's
// 16:9 shape (the TV image and its post-processing chain, the GamePad image) are created this much
// larger. Shadow maps have a factor of their own; other square or array targets keep their size. Shaders still see guest
// units: viewports and scissors are scaled, and uf_fragCoordScale / uf_texNScale undo the scale.
// The factor can change while the game runs (app setting): it is requested from any thread and
// latched at the frame boundary; render targets made at another factor are reallocated when they
// are next rendered to (rescaled()), keeping their contents.
static float clamp_scale(float v) { return (v >= 0.25f && v <= 4.0f) ? v : 1.0f; }
static float env_scale(const char* name) {
    const char* e = getenv(name);
    if (!e || !*e || !strcmp(e, "auto")) return 0.0f;
    return clamp_scale((float)atof(e));
}
static std::atomic<float> g_tv_mode{env_scale("PAINTSPLASH_RES_SCALE")}, g_drc_mode{env_scale("PAINTSPLASH_DRC_RES_SCALE")};
static std::atomic<uint32_t> g_tv_phys{0}, g_drc_phys{0};
static uint32_t g_tv_phys_snap = 0, g_drc_phys_snap = 0;
static bool g_drc_letterboxed_snap = true;
static float tv_base_scale();
static void release_old_shapes();
static float g_res = [] {
    float v = resscale::effective(g_tv_mode.load(std::memory_order_relaxed), 1280, 720, 0, 0);
    if (v != 1.0f) LOG("[gfx] resolution scale %.2fx (3D view %.0fx%.0f)", v, 1280 * v, 720 * v);
    return v;
}();
static std::atomic<float> g_res_requested{0}, g_drc_requested{0};
static float g_res_setting = g_res;  // the setting; dynamic resolution may go below it
// for the performance overlay (read from the app's thread)
static std::atomic<float> g_res_shown{g_res};

float resolution_scale() { return g_res; }
void resolution_wanted(float out[2]) {
    const float asked[2] = {g_res_requested, g_drc_requested}, used[2] = {g_tv_mode, g_drc_mode};
    for (int i = 0; i < 2; i++) out[i] = asked[i] < 0 ? 0 : asked[i] > 0 ? asked[i] : used[i];
}

static void release_spares(Surface* s);
static void release_all_spares();
static void dynres_precreate();

void set_resolution_scale(float v) { g_res_requested = v > 0 ? clamp_scale(v) : -1.0f; }

void set_drc_resolution_scale(float v) { g_drc_requested = v > 0 ? clamp_scale(v) : -1.0f; }

static uint32_t pack_phys(uint32_t w, uint32_t h) { return (w && w < 65536 && h && h < 65536) ? (w << 16) | h : 0; }

void set_tv_physical(uint32_t w, uint32_t h) { g_tv_phys = pack_phys(w, h); }

void set_drc_physical(uint32_t w, uint32_t h) { g_drc_phys = pack_phys(w, h); }
void tv_physical(uint32_t& w, uint32_t& h) {
    const uint32_t v = g_tv_phys;
    w = v >> 16;
    h = v & 0xFFFF;
}
uint32_t drc_physical() { return g_drc_phys.load(std::memory_order_relaxed); }

void drc_physical(uint32_t& w, uint32_t& h) {
    const uint32_t v = g_drc_phys;
    w = v >> 16;
    h = v & 0xFFFF;
}

// The game's two sun shadow maps and the depth buffer they share have this size and format, and nothing else does (the idea and
// this description: Recolored by Flunnk, https://github.com/Flunnk/Recolored, MPL-2.0). All three change together.
static std::atomic<bool> g_sharp_shadows{false};
static std::atomic<float> g_sun_scale{1.0f};
enum class SunRoom { NotAsked, Yes, No, NotYet };  // NotYet: asked again in a level
static std::atomic<bool> g_game_loaded{false};  // a level was drawn for a while: the game holds its memory
static std::atomic<bool> g_sun_waits{false};  // the larger ones come at the next loading, not in the middle of play
static std::atomic<SunRoom> g_sun_room{SunRoom::NotAsked};  // asked when the option comes on
float sun_map_scale() { return g_sun_scale; }
bool sharp_shadows() { return g_sharp_shadows.load(std::memory_order_relaxed); }
void set_sharp_shadows(bool v) {
    if (g_sharp_shadows.exchange(v) != v) g_sun_waits = false, g_sun_room = SunRoom::NotAsked;
    LOG("[gfx] sharper sun shadows %s", v ? "on" : "off");
}
bool is_sun_map(const Surface* s) { return s->width == 1024 && s->height == 1024 && s->format == 0x80E && s->slices == 1 && s->mips <= 1; }
static void set_sun_scale(float to) {
    if (g_sun_scale.exchange(to) == to) return;
    rp::sun_maps_changed();
    forget_remembered_draws();  // their pipelines (pixel_module)
}
void refuse_larger_sun_maps() {
    if (g_sun_room.exchange(SunRoom::No) == SunRoom::No) return;
    LOG("[gfx] no memory for sharper sun shadows: the game's own size");
}
// before the larger ones are made: the three pictures grow by 45 MB together, the pieces of the interpolated pictures (reproj_shading.h) by
// at most 24 MB for each picture shown
static bool room_for_larger_sun_maps() {
    if (SunRoom known = g_sun_room; known != SunRoom::NotAsked) return known == SunRoom::Yes;
    if (!R.props.limits.maxImageDimension2D) return true;  // no device yet: not the moment to ask
    constexpr int kSpare = 96;   // below this the textures are given back too (evict_textures)
    constexpr int kGame = 1040;  // what app and game take up to Port Prisma (Tegra X1, 1080p: 1529 MB available with the app closed, 489 there)
    const int room = memory_room(), to_come = g_game_loaded ? 0 : kGame;
    const int needed = kSpare + 45 + (rp::enabled() ? 24 * rp::multiplier() : 0) + to_come;
    // interpolated pictures put up to four pieces of a map side by side (reproj_shading.h)
    const bool fits = R.props.limits.maxImageDimension2D >= 4 * 2048 && (g_sun_scale != 1.0f || room < 0 || room >= needed);
    SunRoom before = SunRoom::NotAsked;
    if (!g_sun_room.compare_exchange_strong(before, fits ? SunRoom::Yes : to_come ? SunRoom::NotYet : SunRoom::No)) return before == SunRoom::Yes;
    if (!fits) LOG("[gfx] sharper sun shadows stay at the game's own size: %d MB free, %d needed", room, needed);
    return fits;
}
bool sharp_shadows_left_out() { return sharp_shadows() && shadows() && !room_for_larger_sun_maps() && g_sun_room == SunRoom::No; }
static void latch_sun_scale() {
    constexpr int kAWhile = 300;  // pictures
    static int drawn = 0;
    static unsigned loads = 0;
    using namespace game_state;
    const uint32_t state = now();
    if (const unsigned n = ss::load_count(); n != loads) loads = n, drawn = 0;
    if ((state & (kReady | kTitle | kFading)) == kReady && ++drawn >= kAWhile) g_game_loaded = true;
    if (SunRoom early = SunRoom::NotYet; g_game_loaded && g_sun_room.compare_exchange_strong(early, SunRoom::NotAsked)) g_sun_waits = true;
    if ((state & (kFading | kPlaying)) == kFading) g_sun_waits = false;
    const bool on = sharp_shadows() && shadows();
    if (!on) g_sun_room = SunRoom::NotAsked;
    set_sun_scale(on && room_for_larger_sun_maps() && !g_sun_waits ? 2.0f : 1.0f);
}
void first_draw_begins() { latch_sun_scale(); }

void latch_resolution_scale() {
    latch_sun_scale();
    float v = g_res_requested.exchange(0);
    if (v < 0)
        g_tv_mode = 0.0f;
    else if (v > 0)
        g_tv_mode = v;
    v = g_drc_requested.exchange(0);
    if (v < 0)
        g_drc_mode = 0.0f;
    else if (v > 0)
        g_drc_mode = v;
    g_tv_phys_snap = g_tv_phys.load(std::memory_order_relaxed);
    g_drc_phys_snap = g_drc_phys.load(std::memory_order_relaxed);
    g_drc_letterboxed_snap = drc_shape() != 1 && !R.drc.fill && !drc_spread() && picture_shape() == 0;
    v = tv_base_scale();
    if (v != g_res_setting) {
        g_res_setting = v;
        LOG("[gfx] resolution scale setting %.2fx (3D view %.0fx%.0f)", v, 1280 * v, 720 * v);
    }
    v = dynres_scale(g_res_setting);
    if (v != g_res) {
        g_res = v;
        g_res_shown = v;
        if (!dynamic_resolution_on()) LOG("[gfx] resolution scale %.2fx (3D view %.0fx%.0f)", v, 1280 * v, 720 * v);
    }
    static bool wasOn = false;
    const bool on = dynamic_resolution_on();
    if (!on && wasOn) release_all_spares();
    release_old_shapes();
    wasOn = on;
    if (on) dynres_precreate();
}

void resolution_shown(float out[3]) {
    float s = g_res_shown;
    out[0] = s;
    out[1] = (float)std::max(1L, lroundf(1280 * s));
    out[2] = (float)std::max(1L, lroundf(720 * s));
}

static bool can_scale(const Surface* s) {
    if (is_sun_map(s)) return true;
    if (s->slices != 1 || s->width < 16 || s->height < 9) return false;
    float aspect = (float)s->width / (float)s->height;
    return aspect > 1.70f && aspect < 1.84f;
}

bool target_scales(const Surface* s) { return can_scale(s); }

uint64_t image_bytes(const Image& img) {
    if (!img.image || !img.alloc) return 0;
    VmaAllocationInfo ai;
    vmaGetAllocationInfo(R.vma, img.alloc, &ai);
    return ai.size;
}
uint64_t scaled_bytes() {
    uint64_t all = rp::enabled() ? rp::scaled_bytes() : 0;
    all += looks::scaled_bytes();
    for (auto& [addr, s] : R.surfaces) {
        if (!s->gpuWritten || resscale::match(s->width, s->height, s->format, s->tileMode, s->slices, s->isDepth, s->fmt.depth) != resscale::Which::Tv) continue;
        // one not drawn since the resolution changed has its old size still
        const double grows = (double)resolution_scale() / s->rscale, area = grows * grows;
        for (const Surface* one : {(const Surface*)s.get(), (const Surface*)s->feedbackCopy, (const Surface*)s->volume})
            if (one) all += (uint64_t)((double)image_bytes(one->img) * area);
    }
    return all;
}

static float tv_base_scale() {
    return resscale::effective(g_tv_mode.load(std::memory_order_relaxed), 1280, 720,
                                 g_tv_phys_snap >> 16, g_tv_phys_snap & 0xFFFF, tv_aspect() == 0 || tv_aspect() == 3);
}
static bool drc_shaped(uint32_t width, uint32_t height) {
    for (uint32_t w = 854, h = 480; w >= 32; w >>= 1, h >>= 1)
        if ((width == w || width == w + 1) && height == h) return true;
    return false;
}
static bool tv_shaped(uint32_t width, uint32_t height) {
    if (width < 32 || height < 18 || drc_shaped(width, height)) return false;
    float r = (float)width * 9.0f / ((float)height * 16.0f);
    return r > 0.97f && r < 1.03f;
}
static bool is_drc_864(uint32_t w, uint32_t h) { return (w == 864 && h == 480); }
bool target_is_tv(uint32_t w, uint32_t h) { return tv_shaped(w, h) && !is_drc_864(w, h); }

static float g_shape_up_last = 1.0f;
static float g_shape_wide = 1.0f, g_shape_up = 1.0f, g_shape_down = 1.0f;
static uint64_t g_shape_frame = 0;
static bool g_preComplete = false;
static bool g_shape_spares = false, g_shape_lasts = false, g_shape_lasted = false;
bool tv_shape_lasts() { return g_shape_lasts; }
void set_tv_shape(float wide, float up, float down, bool lasting) {
    g_shape_lasts = lasting;
    g_shape_lasted |= lasting;
    if (wide != 1.0f || up + down != 2.0f) g_shape_frame = R.frame, g_shape_up_last = up;
    g_shape_wide = wide;
    g_shape_up = up;
    g_shape_down = down;
}
void tv_shape(float& wide, float& up, float& down) {
    wide = g_shape_wide;
    up = g_shape_up;
    down = g_shape_down;
}
static void target_shape(const Surface* s, float& ax, float& ay) {
    const bool on = s->slices == 1 && s->mips <= 1 && !s->fmt.compressed && target_is_tv(s->width, s->height);
    ax = on ? g_shape_wide : 1.0f;
    ay = on ? (g_shape_up + g_shape_down) / 2 : 1.0f;
}

static float surface_scale(const Surface* s) {
    if (is_sun_map(s)) return g_sun_scale;
    resscale::Which which = resscale::match(s->width, s->height, s->format, s->tileMode, s->slices, s->isDepth, s->fmt.depth);
    if (which == resscale::Which::Tv) return resolution_scale();
    if (which == resscale::Which::None) return 1.0f;
    if (cut_full()) return std::min(4.0f, g_res_setting * 720 / 480);
    return resscale::effective(g_drc_mode.load(std::memory_order_relaxed), s->width, s->height,
                                 g_drc_phys_snap >> 16, g_drc_phys_snap & 0xFFFF, g_drc_letterboxed_snap);
}

static constexpr int kDynresPerFrame = 4;
static size_t g_preDoneSurfaces = 0;
static int g_preDoneLevel = -1, g_preDoneLowest = -1;
static float g_preDoneBase = 0;
static void release_spares(Surface* s);

static void drop_derived(Surface*& c) {
    if (!c) return;
    release_spares(c);
    retire_image(c->img);
    delete c;
    c = nullptr;
}

static void release_shape_spare(Surface* s) {
    Surface::ShapeSpare& k = s->shapeSpare;
    if (k.img.image) retire_image(k.img);
    for (Surface** c : {&k.feedbackCopy, &k.volume}) drop_derived(*c);
    k = {};
}

static void release_old_shapes() {
    if (!g_shape_spares || R.frame < g_shape_frame + 60) return;
    for (auto& [a, sp] : R.surfaces) release_shape_spare(sp.get());
    g_shape_spares = false;
}

static bool take_shape_spare(Surface* s, float scale, float ax, float ay) {
    Surface::ShapeSpare& k = s->shapeSpare;
    if (!k.img.image || std::fabs(k.rscale - scale) >= 1e-3f || k.ax != ax || k.ay != ay) return false;
    swap_images(s->img, k.img);
    std::swap(s->rscale, k.rscale);
    std::swap(s->ax, k.ax);
    std::swap(s->ay, k.ay);
    std::swap(s->feedbackCopy, k.feedbackCopy);
    std::swap(s->volume, k.volume);
    return true;
}

static void copy_middle(Image& from, Image& to) {
    if (from.pendingClear.on || (from.aspect & VK_IMAGE_ASPECT_DEPTH_BIT)) {
        to.pendingClear = {true, 0, to.aspect, from.pendingClear.value};
        if (!from.pendingClear.on) to.pendingClear.value.depthStencil = {1.0f, 0};
        return;
    }
    VkImageCopy c{};
    c.srcSubresource = {from.aspect, 0, 0, 1};
    c.dstSubresource = {to.aspect, 0, 0, 1};
    c.extent = {std::min(from.width, to.width), std::min(from.height, to.height), 1};
    c.srcOffset.x = (int32_t)(from.width - c.extent.width) / 2;
    c.srcOffset.y = std::clamp((int32_t)std::lround((g_shape_up_last - 1) / 2 * (float)to.height), 0, (int32_t)(from.height - c.extent.height));
    prepare(from, Use::COPY_SRC);
    prepare(to, Use::COPY_DST);
    vkCmdCopyImage(command_buffer(), from.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to.image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
}

static bool to_flat(Surface* s, float scale) {
    if (!take_shape_spare(s, scale, 1.0f, 1.0f)) {
        Surface was = *s;
        s->img = Image{};
        s->feedbackCopy = s->volume = nullptr;
        if (!create_surface_image(s, true)) {
            *s = was;
            return false;
        }
        release_shape_spare(s);
        Surface::ShapeSpare& k = s->shapeSpare;
        k.img = was.img;
        k.rscale = was.rscale;
        k.ax = was.ax;
        k.ay = was.ay;
        k.feedbackCopy = was.feedbackCopy;
        k.volume = was.volume;
        g_shape_spares = true;
    }
    copy_middle(s->shapeSpare.img, s->img);
    return true;
}

static void release_spares(Surface* s) {
    if (!s) return;
    release_shape_spare(s);
    if (s->dynresSpares.empty()) return;
    std::vector<Image> imgs;
    imgs.reserve(s->dynresSpares.size());
    for (auto& sp : s->dynresSpares) imgs.push_back(std::move(sp.img));
    s->dynresSpares.clear();
    retire_images(imgs);
}

static void release_all_spares() {
    for (auto& [a, sp] : R.surfaces) release_spares(sp.get());
    g_preComplete = false;
}

Surface* rescaled(Surface* s) {
    if (!s || !s->img.image || s->img.type != VK_IMAGE_TYPE_2D || s->mips > 1 || !can_scale(s)) return s;
    const bool isTv = resscale::match(s->width, s->height, s->format, s->tileMode, s->slices, s->isDepth, s->fmt.depth) == resscale::Which::Tv;
    float want = surface_scale(s), ax, ay;
    target_shape(s, ax, ay);
    if (std::fabs(s->rscale - want) < 1e-3f && s->ax == ax && s->ay == ay) return s;
    forget_depth_copy();
    forget_color_copy();
    before_write(s->img);
    if (s->ax != 1.0f || s->ay != 1.0f || ax != 1.0f || ay != 1.0f) {
        if (g_shape_lasted && (s->ax != ax || s->ay != ay)) g_preComplete = false;
        end_pass();
        if (ax == 1.0f && ay == 1.0f ? to_flat(s, want) : take_shape_spare(s, want, ax, ay)) return s;
        release_shape_spare(s);
    }
    Image old = s->img;
    float oldScale = s->rscale, oldAx = s->ax, oldAy = s->ay;
    s->img = Image{};
    bool tookSpare = false;
    if (dynamic_resolution_on() && isTv) {
        for (size_t i = 0; i < s->dynresSpares.size(); i++) {
            Surface::DynresSpare& sp = s->dynresSpares[i];
            if (std::fabs(sp.rscale - want) < 1e-3f && sp.ax == ax && sp.ay == ay) {
                s->img = std::move(sp.img);
                s->rscale = sp.rscale;
                s->ax = sp.ax;
                s->ay = sp.ay;
                s->img.pendingClear = Image::PendingClear{};
                s->dynresSpares.erase(s->dynresSpares.begin() + (std::ptrdiff_t)i);
                tookSpare = true;
                break;
            }
        }
    }
    if (!tookSpare && !create_surface_image(s, true)) {
        s->img = old;
        s->rscale = oldScale;
        s->ax = oldAx;
        s->ay = oldAy;
        return s;
    }
    // keep the contents: a clear still waiting for the next pass (lazy clears) moves to the new image;
    // else a filtered copy where the format allows, else a nearest one; formats the GPU can't
    // blit (depth + stencil on Adreno) start cleared (depth 1, stencil 0, colour 0). Before, the new
    // image started with whatever its memory held and the game's clear, waiting on the old image, was
    // dropped: a frame of block noise over the 3D picture at each change (dynamic resolution)
    VkFormatProperties fp;
    vkGetPhysicalDeviceFormatProperties(R.pd, s->img.format, &fp);
    VkFormatFeatureFlags f = fp.optimalTilingFeatures;
    const bool blit = (f & VK_FORMAT_FEATURE_BLIT_SRC_BIT) && (f & VK_FORMAT_FEATURE_BLIT_DST_BIT);
    const Image::PendingClear& pc = old.pendingClear;
    if (!blit || (pc.on && pc.layer == 0 && pc.aspects == s->img.aspect)) {
        Image::PendingClear& c = s->img.pendingClear;
        c.on = true;
        c.layer = 0;
        c.aspects = s->img.aspect;
        if (s->img.aspect & VK_IMAGE_ASPECT_COLOR_BIT) {
            if (pc.on && pc.layer == 0) c.value = pc.value;
        } else {
            c.value.depthStencil.depth = pc.on && pc.layer == 0 && (pc.aspects & VK_IMAGE_ASPECT_DEPTH_BIT) ? pc.value.depthStencil.depth : 1.0f;
            c.value.depthStencil.stencil = pc.on && pc.layer == 0 && (pc.aspects & VK_IMAGE_ASPECT_STENCIL_BIT) ? pc.value.depthStencil.stencil : 0;
        }
    } else {
        bool linear = !s->fmt.depth && (f & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT);
        prepare(old, Use::COPY_SRC);
        prepare(s->img, Use::COPY_DST);
        VkImageBlit b{};
        b.srcSubresource = {old.aspect, 0, 0, 1};
        b.dstSubresource = {s->img.aspect, 0, 0, 1};
        b.srcOffsets[1] = {(int32_t)old.width, (int32_t)old.height, 1};
        b.dstOffsets[1] = {(int32_t)s->img.width, (int32_t)s->img.height, 1};
        vkCmdBlitImage(command_buffer(), old.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s->img.image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
    }
    if (dynamic_resolution_on() && isTv && gpu_timestamps() && oldAx == ax && oldAy == ay) {
        s->dynresSpares.insert(s->dynresSpares.begin(), {old, oldScale, oldAx, oldAy});
        while (s->dynresSpares.size() > (size_t)kDynresPerFrame) {
            retire_image(s->dynresSpares.back().img);
            s->dynresSpares.pop_back();
        }
    } else {
        retire_image(old);
    }
    for (Surface** c : {&s->feedbackCopy, &s->volume}) drop_derived(*c);  // recreated at the new size when next needed
    static const bool log_rescale = getenv("PAINTSPLASH_LOG_RESCALE") != nullptr;
    static int logged = 0;
    if (log_rescale || logged++ < 3)
        LOG("[gfx] rescaled %08X %ux%u to %ux%u (%s)", s->addr, s->width, s->height, s->img.width, s->img.height,
            s->img.pendingClear.on ? "cleared" : "copied");
    return s;
}

bool create_surface_image_at(Surface* s, bool forRendering, float scaleOverride) {
    VkImageType type;
    VkImageViewType view;
    uint32_t layers, depth;
    bool cube;
    image_shape(s->dim, s->slices, forRendering, type, view, layers, depth, cube);
    VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (s->fmt.renderable && type == VK_IMAGE_TYPE_2D)
        usage |= s->fmt.depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    uint32_t w = s->width, h = type == VK_IMAGE_TYPE_1D ? 1 : s->height;
    s->rscale = 1.0f;
    s->ax = s->ay = 1.0f;
    if (forRendering && type == VK_IMAGE_TYPE_2D && can_scale(s)) target_shape(s, s->ax, s->ay);
    const float scale = scaleOverride >= 0.0f ? scaleOverride : surface_scale(s);
    if (forRendering && type == VK_IMAGE_TYPE_2D && (scale != 1.0f || s->ax != 1.0f || s->ay != 1.0f) && can_scale(s)) {
        s->rscale = scale;
        auto sz = resscale::scaled_size(s->width, s->height, s->rscale, s->ax, s->ay);
        w = sz.first;
        h = sz.second;
    }
    // a mip chain can't be longer than the size allows
    uint32_t maxMips = 1;
    for (uint32_t d = std::max({w, h, depth}); d > 1; d >>= 1) maxMips++;
    s->mips = std::min(s->mips, maxMips);
    if (cube && !R.features.imageCubeArray && layers > 6) layers = 6;
    static const bool dedicatedTextures = !getenv("PAINTSPLASH_TEXTURE_DEDICATED") || atoi(getenv("PAINTSPLASH_TEXTURE_DEDICATED")) != 0;
    const bool dedicated = dedicatedTextures && !forRendering && (uint64_t)w * h * depth * layers >= 65536;
    return create_image(s->img, type, view, s->fmt.format, w, h, depth, layers, s->mips, usage, cube, s->fmt.depth, s->fmt.stencil,
                        dedicated);
}

bool create_surface_image(Surface* s, bool forRendering) {
    if (create_surface_image_at(s, forRendering, -1.0f)) return true;
    if (!forRendering || !is_sun_map(s) || g_sun_scale == 1.0f) return false;
    refuse_larger_sun_maps();
    set_sun_scale(1.0f);
    for (auto& [a, other] : R.surfaces)
        if (other.get() != s && is_sun_map(other.get())) rescaled(other.get());
    return create_surface_image_at(s, forRendering, -1.0f);
}

static void dynres_precreate() {
    if (!gpu_timestamps()) return;
    const int level = dynamic_resolution_level(), lowest = dynamic_resolution_lowest();
    const float base = g_res_setting;
    if (g_preComplete && g_preDoneSurfaces == R.surfaces.size() && g_preDoneLevel == level && g_preDoneLowest == lowest && g_preDoneBase == base)
        return;
    const int lo = std::max(0, level - 1), hi = std::min(lowest, level + 1);
    int made = 0, dropped = 0;
    for (auto& [addr, sp] : R.surfaces) {
        Surface* s = sp.get();
        float ax = 1.0f, ay = 1.0f;
        if (g_shape_lasts) target_shape(s, ax, ay);
        if (!s->img.image || !s->gpuWritten || !s->fmt.renderable || s->mips > 1 ||
            s->img.type != VK_IMAGE_TYPE_2D || !can_scale(s) || s->ax != ax || s->ay != ay ||
            resscale::match(s->width, s->height, s->format, s->tileMode, s->slices, s->isDepth, s->fmt.depth) != resscale::Which::Tv)
            continue;
        for (size_t i = s->dynresSpares.size(); i > 0; i--) {
            const Surface::DynresSpare& k = s->dynresSpares[i - 1];
            const float r = k.rscale;
            const bool shaped = k.ax == s->ax && k.ay == s->ay;
            bool needed = shaped && std::fabs(r - s->rscale) < 1e-3f;
            for (int l = lo; shaped && !needed && l <= hi; l++)
                if (std::fabs(r - base * dynamic_resolution_level_factor(l)) < 1e-3f)
                    needed = true;
            if (!needed && dropped < kDynresPerFrame) {
                retire_image(s->dynresSpares[i - 1].img);
                s->dynresSpares.erase(s->dynresSpares.begin() + (std::ptrdiff_t)(i - 1));
                dropped++;
            }
        }
        for (int l = lo; l <= hi; l++) {
            const float want = base * dynamic_resolution_level_factor(l);
            if (std::fabs(want - s->rscale) < 1e-3f) continue;
            bool have = false;
            for (auto& k : s->dynresSpares)
                if (std::fabs(k.rscale - want) < 1e-3f && k.ax == s->ax && k.ay == s->ay) { have = true; break; }
            if (have) continue;
            if (made >= kDynresPerFrame) {
                g_preComplete = false;
                return;
            }
            Surface tmp = *s;
            tmp.img = Image{};
            tmp.dynresSpares.clear();
            tmp.feedbackCopy = tmp.volume = nullptr;
            tmp.shapeSpare = {};
            if (!create_surface_image_at(&tmp, true, want)) continue;
            for (uint32_t layer = 0; layer < tmp.img.layers; layer++) attachment_view(tmp.img, layer);
            s->dynresSpares.push_back({std::move(tmp.img), tmp.rscale, tmp.ax, tmp.ay});
            made++;
        }
    }
    if (dropped >= kDynresPerFrame) {
        g_preComplete = false;
        return;
    }
    g_preComplete = true;
    g_preDoneSurfaces = R.surfaces.size();
    g_preDoneLevel = level;
    g_preDoneLowest = lowest;
    g_preDoneBase = base;
}

static Surface* note_other_size(Surface* s, const SurfaceDesc& d) {
    static uint64_t seen[8];
    static int logged = 0;
    if ((s->width == d.width && s->height == d.height) || logged == 8) return s;
    const uint64_t id = (uint64_t)d.addr << 32 | d.width << 16 | d.height;
    if (std::find(seen, seen + logged, id) != seen + logged) return s;
    seen[logged++] = id;
    LOG("[gfx] texture %08X %ux%u (format %X, %u levels) is read from a picture drawn by the GPU of %ux%u (format %X, drawn in frame %llu, now %llu)", d.addr,
        d.width, d.height, d.format, d.mips, s->width, s->height, s->format, (unsigned long long)s->lastDrawFrame, (unsigned long long)R.frame);
    return s;
}

Surface* find_or_create_surface(const SurfaceDesc& desc, bool forRendering) {
    SurfaceDesc d = desc;
    {
        uint32_t swizzle = 0;
        d.addr = surface_key(d.addr, Latte::TM_IsMacroTiled((Latte::E_HWTILEMODE)d.tileMode), &swizzle);
        if (swizzle) d.swizzle = swizzle;
    }
    auto range = R.surfaces.equal_range(d.addr);
    Surface* exact = nullptr;
    // sampling a GPU-written surface: several can alias one address (mip chains rendered into the same
    // memory, a render target recreated as a texture array...). Prefer the same size, then the same
    // array size, then the most recent write.
    Surface* rendered = nullptr;
    auto score = [&](Surface* s) {
        return std::make_tuple(s->width == d.width && s->height == d.height, s->slices == d.slices, s->writeSeq);
    };
    auto consider = [&](Surface* s) { if (!rendered || score(s) > score(rendered)) rendered = s; };
    for (auto it = range.first; it != range.second; ++it) {
        Surface* s = it->second.get();
        // a rendered depth buffer sampled as a texture (fog, depth of field, shadow maps...)
        if (!forRendering && s->isDepth && !d.isDepth && s->gpuWritten && s->width == d.width && s->height == d.height)
            consider(s);
        if (s->isDepth != d.isDepth) continue;
        // a render target is one level: don't adopt a texture made first by sampling the address with
        // a mip chain (rendering would define level 0 only and mip-filtered reads would see the
        // never-rendered levels: black shadows for the session; original project efc9f66)
        if (forRendering && s->mips > 1) continue;
        if (s->width == d.width && s->height == d.height && s->format == d.format && s->slices == d.slices &&
            (forRendering || s->mips >= d.mips || s->gpuWritten)) {
            if (forRendering) {
                if (!restore_evicted(s, forRendering)) continue;
                take_cpu_writes(s);
                return s;
            }
            if (!exact || s->writeSeq > exact->writeSeq) exact = s;
            continue;
        }
        // render target being sampled with a compatible format but different view parameters
        if (!forRendering && s->gpuWritten && (s->format & 0x3F) == (d.format & 0x3F)) consider(s);
    }
    if (exact && (exact->gpuWritten || !rendered || exact->writeSeq > rendered->writeSeq)) {
        if (restore_evicted(exact, false)) return exact->gpuWritten ? adopt_newer_alias(exact) : exact;
        if (rendered) return note_other_size(rendered, d);
        LOG("[gfx] cannot restore surface at %08X", d.addr);
        return nullptr;
    }
    if (rendered) return note_other_size(rendered, d);
    if (exact) return exact;

    auto s = std::make_unique<Surface>();
    s->addr = d.addr;
    s->mipAddr = d.mipAddr;
    s->width = std::max(d.width, 1u);
    s->height = std::max(d.height, 1u);
    s->slices = std::max(d.slices, 1u);
    s->pitch = d.pitch;
    s->mips = forRendering ? 1 : std::max(d.mips, 1u);
    s->format = d.format;
    s->dim = d.dim;
    s->tileMode = d.tileMode;
    s->swizzle = d.swizzle;
    s->isDepth = d.isDepth;
    s->fmt = d.isDepth && !forRendering ? comparison_format_info(d.format) : format_info(d.format, d.isDepth);
    if (s->fmt.format == VK_FORMAT_UNDEFINED) {
        LOG("[gfx] unsupported surface format %X", d.format);
        return nullptr;
    }
    if (!create_surface_image(s.get(), forRendering)) {
        LOG("[gfx] cannot create %ux%ux%u image (format %X, vk %d)", s->width, s->height, s->slices, s->format, (int)s->fmt.format);
        return nullptr;
    }
    static const bool logSurfaces = getenv("PAINTSPLASH_LOG_SURFACES") != nullptr;
    if (logSurfaces && forRendering)
        LOG("[surface] %s %08X %ux%u x%u format %X tile %u", s->isDepth ? "depth" : "color", s->addr, s->width, s->height,
            s->slices, s->format, s->tileMode);
    Surface* raw = s.get();
    // another format view of the same texel bits at this address (adopt_newer_alias)
    if (!raw->isDepth)
        for (auto it = range.first; it != range.second; ++it)
            if (!it->second->isDepth && (it->second->format & 0x3F) == (raw->format & 0x3F)) raw->aliased = it->second->aliased = true;
    raw->lastSampledFrame = R.frame;
    R.surfaces.emplace(d.addr, std::move(s));
    if (forRendering && !raw->isDepth && raw->tileMode == (uint32_t)Latte::E_HWTILEMODE::TM_LINEAR_ALIGNED) g_linear_targets.push_back(raw);
    surfaces_changed();
    return raw;
}

Surface* adopt_newer_alias(Surface* s) {
    if (!s || !s->aliased || !s->img.image || s->isDepth || s->fmt.compressed || s->fmt.convert != Convert::NONE) return s;
    Surface* newest = nullptr;
    auto range = R.surfaces.equal_range(s->addr);
    for (auto it = range.first; it != range.second; ++it) {
        Surface* o = it->second.get();
        if (o == s || !o->gpuWritten || !o->img.image || o->isDepth || o->fmt.compressed || o->fmt.convert != Convert::NONE) continue;
        if (s->gpuWritten && o->writeSeq <= s->writeSeq) continue;
        if ((o->format & 0x3F) != (s->format & 0x3F) || o->fmt.hostBytesPerBlock != s->fmt.hostBytesPerBlock) continue;
        if (o->img.type != s->img.type || o->img.layers != s->img.layers || o->img.width != s->img.width ||
            o->img.height != s->img.height || o->img.depth != s->img.depth)
            continue;
        if (!newest || o->writeSeq > newest->writeSeq) newest = o;
    }
    if (!newest) return s;
    const ProfName name("other format", s->addr);
    prepare(newest->img, Use::COPY_SRC);
    prepare(s->img, Use::COPY_DST);
    VkImageCopy regions[16];
    uint32_t n = std::min({s->img.mips, newest->img.mips, 16u});
    for (uint32_t m = 0; m < n; m++) {
        regions[m] = {};
        regions[m].srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, s->img.layers};
        regions[m].dstSubresource = regions[m].srcSubresource;
        regions[m].extent = {std::max(s->img.width >> m, 1u), std::max(s->img.height >> m, 1u), std::max(s->img.depth >> m, 1u)};
    }
    vkCmdCopyImage(command_buffer(), newest->img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s->img.image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, n, regions);
    mark_gpu_written(s);
    static int logged = 0;
    if (logged++ < 8) LOG("[gfx] %08X: format %X view takes the texels of format %X", s->addr, s->format, newest->format);
    return s;
}

// ---------------------------------------------------------------- render targets
// CB_COLORn_BASE holds the full guest address; CB_COLORn_TILE/FRAG hold width/height (our convention).
constexpr uint32_t kDim2D = 1, kDim2DArray = 5;

// The target the same registers gave last time: which one it is depends only on them and on the
// surfaces there are, of which none is ever removed; an evicted one may be passed over.
struct TargetLookup {
    uint32_t w[6];
    size_t surfaces = 0;
    Surface* s = nullptr;
};
static TargetLookup g_target_lookups[9];

template <typename Describe>
static Surface* target_of(TargetLookup& last, const uint32_t (&w)[6], Describe describe) {
    if (last.s && last.surfaces == R.surfaces.size() && !last.s->evicted && !memcmp(last.w, w, sizeof w)) {
        take_cpu_writes(last.s);
        if (g_check_draws) check_same("the target looked up", find_or_create_surface(describe(), true) == last.s);
        return rescaled(last.s);
    }
    last.s = find_or_create_surface(describe(), true);
    last.surfaces = R.surfaces.size();
    memcpy(last.w, w, sizeof w);
    return rescaled(last.s);
}

Surface* color_target(const uint32_t* regs, int i, uint32_t* slice, bool adopt) {
    uint32_t base = regs[mmCB_COLOR0_BASE + i];
    if (!base) return nullptr;
    uint32_t size = regs[mmCB_COLOR0_SIZE + i], info = regs[mmCB_COLOR0_INFO + i];
    // our convention (GX2SetColorBuffer): TILE = width | array slices << 16, FRAG = height
    uint32_t w = regs[mmCB_COLOR0_TILE + i] & 0xFFFF, h = regs[mmCB_COLOR0_FRAG + i];
    uint32_t slices = std::max<uint32_t>(regs[mmCB_COLOR0_TILE + i] >> 16, 1);
    if (slice) *slice = slices > 1 ? std::min<uint32_t>(regs[mmCB_COLOR0_VIEW + i] & 0x7FF, slices - 1) : 0;
    static const uint32_t numberBits[8] = {0, 0x200, 0, 0, 0x100, 0x300, 0x400, 0x800};
    Surface* s = target_of(g_target_lookups[i], {base, size, info, w, h, slices}, [&] {
        uint32_t pitch = ((size & 0x3FF) + 1) * 8;
        uint32_t height = h ? h : (((size >> 10) & 0xFFFFF) + 1) * 64 / pitch;
        SurfaceDesc d;
        d.addr = base;
        d.width = w ? w : pitch;
        d.height = height;
        d.pitch = pitch;
        d.format = ((info >> 2) & 0x3F) | numberBits[(info >> 12) & 7];
        d.tileMode = (info >> 8) & 0xF;
        d.slices = slices;
        d.dim = slices > 1 ? kDim2DArray : kDim2D;
        return d;
    });
    return adopt ? adopt_newer_alias(s) : s;
}

Surface* depth_target(const uint32_t* regs, uint32_t* slice) {
    uint32_t base = regs[mmDB_DEPTH_BASE];
    if (!base) return nullptr;
    uint32_t slices = std::max<uint32_t>(regs[gx2::kDepthSlicesReg], 1);
    if (slice) *slice = slices > 1 ? std::min<uint32_t>(regs[mmDB_DEPTH_VIEW] & 0x7FF, slices - 1) : 0;
    uint32_t size = regs[mmDB_DEPTH_SIZE], info = regs[mmDB_DEPTH_INFO];
    uint32_t wh = regs[mmDB_HTILE_DATA_BASE];  // our convention: width << 16 | height
    static const uint32_t fmts[8] = {0, 0x005, 0, 0x011, 0, 0x811, 0x80E, 0x81C};
    return target_of(g_target_lookups[8], {base, size, info, wh, slices}, [&] {
        uint32_t pitch = ((size & 0x3FF) + 1) * 8;
        uint32_t height = wh ? (wh & 0xFFFF) : (((size >> 10) & 0xFFFFF) + 1) * 64 / pitch;
        SurfaceDesc d;
        d.addr = base;
        d.width = wh ? (wh >> 16) : pitch;
        d.height = height;
        d.pitch = pitch;
        d.format = fmts[info & 7];
        d.isDepth = true;
        d.slices = slices;
        d.dim = slices > 1 ? kDim2DArray : kDim2D;
        return d;
    });
}

Surface* surface_from_color_buffer(uint32_t addr, uint32_t* firstSlice, uint32_t* numSlices) {
    auto* cb = (GX2::GX2ColorBuffer*)mem::ptr(addr);
    SurfaceDesc d;
    uint32_t slices = gx2::color_buffer_slices(cb);
    d.slices = slices;
    d.dim = slices > 1 ? kDim2DArray : kDim2D;
    if (firstSlice) *firstSlice = std::min<uint32_t>(cb->viewFirstSlice, slices - 1);
    if (numSlices) *numSlices = std::clamp<uint32_t>(cb->viewNumSlices, 1, slices - std::min<uint32_t>(cb->viewFirstSlice, slices - 1));
    d.addr = gx2::color_buffer_address(cb);
    d.width = std::max<uint32_t>(cb->surface.width >> cb->viewMip, 1);
    d.height = std::max<uint32_t>(cb->surface.height >> cb->viewMip, 1);
    d.pitch = cb->surface.pitch;
    d.format = (uint32_t)cb->surface.format.value();
    d.tileMode = (uint32_t)cb->surface.tileMode.value();
    return rescaled(find_or_create_surface(d, true));
}

Surface* surface_from_depth_buffer(uint32_t addr, uint32_t* firstSlice, uint32_t* numSlices) {
    auto* db = (GX2::GX2DepthBuffer*)mem::ptr(addr);
    SurfaceDesc d;
    uint32_t slices = db->surface.dim.value() == Latte::E_DIM::DIM_2D_ARRAY ? std::max<uint32_t>(db->surface.depth, 1) : 1;
    d.slices = slices;
    d.dim = slices > 1 ? kDim2DArray : kDim2D;
    if (firstSlice) *firstSlice = std::min<uint32_t>(db->viewFirstSlice, slices - 1);
    if (numSlices) *numSlices = std::clamp<uint32_t>(db->viewNumSlices, 1, slices - std::min<uint32_t>(db->viewFirstSlice, slices - 1));
    d.addr = db->surface.imagePtr;
    d.width = db->surface.width;
    d.height = db->surface.height;
    d.pitch = db->surface.pitch;
    d.format = (uint32_t)db->surface.format.value();
    d.tileMode = (uint32_t)db->surface.tileMode.value();
    d.isDepth = true;
    return rescaled(find_or_create_surface(d, true));
}

// ---------------------------------------------------------------- sampled textures
static uint64_t sparse_hash(Surface* s);
uint64_t g_stat_full_checks, g_stat_uploads, g_stat_invalidates, g_stat_invalidated_surfaces;

static Surface* game_level(const SurfaceDesc& d, uint32_t level) {
    uint32_t a;
    if (level == 1) a = d.mipAddr;
    else {
        uint32_t sliceOffset = 0, sliceSize = 0;
        sint32 sub = 0;
        LatteAddrLib::CalculateMipAndSliceAddr(d.addr, d.mipAddr, (Latte::E_GX2SURFFMT)d.format, d.width, d.height, d.slices,
                                               (Latte::E_DIM)d.dim, (Latte::E_HWTILEMODE)d.tileMode, d.swizzle, 0, level, 0,
                                               &sliceOffset, &sliceSize, &sub);
        a = sliceOffset;
    }
    if (!a) return nullptr;
    a = surface_key(a, Latte::TM_IsMacroTiled((Latte::E_HWTILEMODE)d.tileMode), nullptr);
    const uint32_t w = std::max(d.width >> level, 1u), h = std::max(d.height >> level, 1u);
    Surface* best = nullptr;
    auto range = R.surfaces.equal_range(a);
    for (auto it = range.first; it != range.second; ++it) {
        Surface* l = it->second.get();
        if (!l->gpuWritten || !l->img.image || l->fmt.depth || l->width != w || l->height != h || (l->format & 0x3F) != (d.format & 0x3F))
            continue;
        if (!best || l->writeSeq > best->writeSeq) best = l;
    }
    if (best) {
        best->sampledSinceWrite = true;
        best->lastSampledFrame = R.frame;
    }
    return best;
}

static Surface* with_mip_chain(Surface* s, const SurfaceDesc& d, uint32_t maxLevels) {
    uint32_t mips = d.mips;
    if (mips <= 1 || s->fmt.depth || s->fmt.compressed || s->img.type != VK_IMAGE_TYPE_2D || s->img.layers != 1 ||
        (s->img.mips != 1 && !s->mipsInPlace) || !s->img.image)
        return s;
    const uint32_t w = s->img.width, h = s->img.height;
    uint32_t full = 1;
    while ((std::max(w, h) >> full) > 0) full++;
    mips = std::min(mips, full);
    if (mips <= 1) return s;
    const uint32_t need = std::min(mips, std::max(maxLevels, 1u));
    if (need <= 1) return s;
    static std::unordered_map<VkFormat, bool> blittable;
    auto bl = blittable.find(s->img.format);
    if (bl == blittable.end()) {
        VkFormatProperties fp;
        vkGetPhysicalDeviceFormatProperties(R.pd, s->img.format, &fp);
        const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
                                          VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        bl = blittable.emplace(s->img.format, (fp.optimalTilingFeatures & need) == need).first;
    }
    if (!bl->second) return s;
    // the game's own levels, and per level a key of what it is built from: the picture (level 0), the
    // game's own level, or the level below. The game renders its own downsampling chain a level at a
    // time and samples after each: only the levels from the first changed one on are built again
    // (rebuilding the whole chain each time cost copies, blits and barriers that drain Mali GPUs).
    Surface* levels[16] = {};
    uint64_t keys[16] = {};
    keys[0] = s->writeSeq * 0x9E3779B97F4A7C15ull + 1;
    for (uint32_t l = 1; l < mips && l < 16; l++) {
        levels[l] = game_level(d, l);
        keys[l] = levels[l] ? (levels[l]->writeSeq + 1) * 0xC2B2AE3D27D4EB4Full ^ l : (keys[l - 1] ^ l) * 0xFF51AFD7ED558CCDull;
    }
    if (s->img.mips != mips) {
        if (s->img.mips != 1) return s;  // (another level count than it was given: as without a chain)
        Image ni;
        if (!create_image(ni, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, s->img.format, w, h, 1, 1, mips,
                          VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                              VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
                          false, false, false))
            return s;
        prepare(s->img, Use::COPY_SRC);
        prepare(ni, Use::COPY_DST);
        VkImageCopy cp{};
        cp.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        cp.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        cp.extent = {w, h, 1};
        vkCmdCopyImage(command_buffer(), s->img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, ni.image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
        retire_image(s->img);  // (views, framebuffers and descriptor sets of the old image are dropped)
        s->img = std::move(ni);
        s->mipsInPlace = true;
        s->mipChainLevels = 0;
    }
    uint32_t from = 0;  // the first level to build
    while (from < need && from < s->mipChainLevels && s->mipChainKey[from] == keys[from]) from++;
    if (from >= need) return s;
    if (from == 0) {  // level 0 is the picture itself
        s->mipChainKey[0] = keys[0];
        from = 1;
    }
    for (uint32_t l = from; l < need; l++) s->mipChainKey[l] = keys[l];
    s->mipChainLevels = need;
    for (uint32_t l = from; l < need; l++)
        if (levels[l]) prepare(levels[l]->img, Use::COPY_SRC);
    prepare(s->img, Use::COPY_DST);  // all levels in TRANSFER_DST (the kept ones keep their contents)
    VkCommandBuffer cmd = command_buffer();
    auto to_src = [&](uint32_t level) {  // a finished level becomes the next blit's source
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = s->img.image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, 0, 1};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    };
    if (from >= 2) {  // the kept levels below the one the first blit reads: back to transfer sources
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = s->img.image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, from - 1, 0, 1};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    }
    uint32_t inSrc = from >= 2 ? ((1u << (from - 1)) - 1) : 0;
    uint32_t fromGame = 0;
    for (uint32_t l = from; l < need; l++) {
        const uint32_t dw = std::max(w >> l, 1u), dh = std::max(h >> l, 1u);
        Surface* g = l < 16 ? levels[l] : nullptr;
        if (g) {
            if (g->img.width == dw && g->img.height == dh && g->img.format == s->img.format) {
                VkImageCopy cp{};
                cp.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                cp.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1};
                cp.extent = {dw, dh, 1};
                vkCmdCopyImage(cmd, g->img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s->img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
            } else {
                VkImageBlit b{};
                b.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                b.srcOffsets[1] = {(int32_t)g->img.width, (int32_t)g->img.height, 1};
                b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1};
                b.dstOffsets[1] = {(int32_t)dw, (int32_t)dh, 1};
                vkCmdBlitImage(cmd, g->img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s->img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                               &b, VK_FILTER_LINEAR);
            }
            fromGame++;
        } else {
            if (!(inSrc & (1u << (l - 1)))) {
                to_src(l - 1);
                inSrc |= 1u << (l - 1);
            }
            VkImageBlit b{};
            b.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l - 1, 0, 1};
            b.srcOffsets[1] = {(int32_t)std::max(w >> (l - 1), 1u), (int32_t)std::max(h >> (l - 1), 1u), 1};
            b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1};
            b.dstOffsets[1] = {(int32_t)dw, (int32_t)dh, 1};
            vkCmdBlitImage(cmd, s->img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s->img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                           &b, VK_FILTER_LINEAR);
        }
    }
    VkImageMemoryBarrier tail[16];
    uint32_t nTail = 0;
    for (uint32_t l = 0; l < mips;) {
        if (l < 32 && (inSrc & (1u << l))) { l++; continue; }
        uint32_t start = l;
        while (l < mips && !(l < 32 && (inSrc & (1u << l)))) l++;
        VkImageMemoryBarrier& b = tail[nTail++];
        b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = s->img.image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, start, l - start, 0, 1};
    }
    if (nTail)
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, nTail, tail);
    s->img.layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;  // every level is now a transfer source
    s->img.use = Use::COPY_SRC;
    static int logged = 0;
    if (logged++ < 8)
        LOG("[gfx] mip chain for %08X %ux%u: levels %u-%u of %u built, %u of them the game's own", s->addr, w, h, from, need - 1, mips,
            fromGame);
    return s;
}

static Surface* with_volume(Surface* s, const SurfaceDesc& d) {
    if (d.dim != (uint32_t)Latte::E_DIM::DIM_3D || !s || s->img.type != VK_IMAGE_TYPE_2D || s->img.layers < 1 || s->fmt.depth ||
        !s->img.image)
        return s;
    const uint32_t w = s->img.width, h = s->img.height, n = s->img.layers;
    Surface* c = s->volume;
    if (c && (c->img.width != w || c->img.height != h || c->img.depth != n || c->img.format != s->img.format)) {
        release_spares(c);
        retire_image(c->img);
        delete c;
        c = s->volume = nullptr;
    }
    if (!c) {
        c = new Surface();
        c->width = s->width;
        c->height = s->height;
        c->slices = n;
        c->mips = 1;
        c->format = s->format;
        c->dim = d.dim;
        c->fmt = s->fmt;
        c->gpuWritten = true;
        if (!create_image(c->img, VK_IMAGE_TYPE_3D, VK_IMAGE_VIEW_TYPE_3D, s->img.format, w, h, n, 1, 1,
                          VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, false, false, false)) {
            delete c;
            return s;
        }
        s->volume = c;
        s->volumeSeq = ~0ull;
        LOG("[gfx] 3D texture %08X %ux%ux%u from its rendered slices", s->addr, w, h, n);
    }
    if (s->volumeSeq == s->writeSeq) return c;
    s->volumeSeq = s->writeSeq;
    prepare(s->img, Use::COPY_SRC);
    prepare(c->img, Use::COPY_DST);
    // layers of a 2D array -> slices of a 3D image (Vulkan 1.1: layer count = extent depth)
    VkImageCopy cp{};
    cp.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, n};
    cp.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    cp.extent = {w, h, n};
    vkCmdCopyImage(command_buffer(), s->img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, c->img.image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
    return c;
}

// The surface a set of texture words resolves to only changes when a surface is created or written
// (the choice among surfaces aliasing one address depends on that): remember recent lookups.
static Surface* check_texture(Surface* s);
struct TexLookup {
    uint32_t w[7];
    bool depthSampler;
    SurfaceDesc d;  // what the words describe (the mip chain is applied on every hit)
    uint64_t writeSeq;
    size_t surfaces;
    Surface* s;
    bool aliased;
    bool rendered;  // s was written by the GPU
    bool used;
};
static TexLookup g_tex_lookups[512];

Surface* sampled_texture(const uint32_t* w, bool isDepthSampler, uint32_t maxLevels) {
    uint64_t key = 0x9E3779B97F4A7C15ull;
    for (int i = 0; i < 7; i++) key = (key ^ w[i]) * 0xFF51AFD7ED558CCDull;
    TexLookup& tl = g_tex_lookups[(key ^ (key >> 29)) & 511];
    if (tl.used && tl.surfaces == R.surfaces.size() && tl.depthSampler == isDepthSampler &&
        (tl.writeSeq == g_write_seq || (!tl.aliased && tl.s && !tl.s->evicted && tl.s->gpuWritten == tl.rendered)) &&
        memcmp(tl.w, w, sizeof tl.w) == 0) {
        Surface* s = check_texture(tl.s);
        if (g_check_draws) {
            tl.used = false;
            Surface* const again = sampled_texture(w, isDepthSampler, maxLevels);
            check_same("the texture looked up", tl.s == s);
            return again;
        }
        if (s && s->gpuWritten && tl.d.dim == (uint32_t)Latte::E_DIM::DIM_3D) return with_volume(s, tl.d);
        if (s && s->gpuWritten && tl.d.mips > 1 && !isDepthSampler) return with_mip_chain(s, tl.d, maxLevels);
        return s;
    }
    Latte::LATTE_SQ_TEX_RESOURCE_WORD0_N w0;
    Latte::LATTE_SQ_TEX_RESOURCE_WORD1_N w1;
    Latte::LATTE_SQ_TEX_RESOURCE_WORD4_N w4;
    Latte::LATTE_SQ_TEX_RESOURCE_WORD5_N w5;
    memcpy(&w0, &w[0], 4);
    memcpy(&w1, &w[1], 4);
    memcpy(&w4, &w[4], 4);
    memcpy(&w5, &w[5], 4);
    uint32_t addr = w[2] << 8, mipAddr = w[3] << 8;
    if (!addr) return nullptr;
    auto dim = w0.get_DIM();
    uint32_t pitch = (w0.get_PITCH() + 1) << 3;
    uint32_t width = w0.get_WIDTH() + 1;
    uint32_t height = w1.get_HEIGHT() + 1;
    uint32_t depth = w1.get_DEPTH();
    if (dim == Latte::E_DIM::DIM_2D_ARRAY || dim == Latte::E_DIM::DIM_3D || dim == Latte::E_DIM::DIM_2D_ARRAY_MSAA ||
        dim == Latte::E_DIM::DIM_1D_ARRAY)
        depth += 1;
    else {
        if (dim == Latte::E_DIM::DIM_CUBEMAP) depth = 6 * (depth + 1);
        if (depth == 0) depth = 1;
    }
    if (dim == Latte::E_DIM::DIM_1D || dim == Latte::E_DIM::DIM_1D_ARRAY) height = 1;
    auto tileMode = w0.get_TILE_MODE();
    if (Latte::IsCompressedFormat(w1.get_DATA_FORMAT())) pitch /= 4;
    uint32_t swizzle = 0;
    addr = surface_key(addr, Latte::TM_IsMacroTiled(tileMode), &swizzle);
    SurfaceDesc d;
    d.addr = addr;
    d.mipAddr = mipAddr;
    d.width = width;
    d.height = height;
    d.slices = depth;
    d.pitch = pitch;
    d.mips = w5.get_LAST_LEVEL() + 1;
    d.format = (uint32_t)LatteTexture_ReconstructGX2Format(w1, w4);
    d.dim = (uint32_t)dim;
    d.tileMode = (uint32_t)tileMode;
    d.swizzle = swizzle;
    // A depth-compare (shadow) sampler looks for the depth surfaces at this address, as the original
    // project's renderer does: a GPU-written colour image aliasing the shadow map's memory must not
    // win over the cascade (the shadows alternated between two states).
    if (isDepthSampler) {
        Surface* renderedDepth = nullptr;
        auto range = R.surfaces.equal_range(d.addr);
        for (auto it = range.first; it != range.second; ++it) {
            Surface* c = it->second.get();
            if (!c->isDepth || !c->gpuWritten || c->width != d.width || c->height != d.height || c->slices != d.slices ||
                c->dim != d.dim)
                continue;
            if (!renderedDepth || c->writeSeq > renderedDepth->writeSeq) renderedDepth = c;
        }
        if (renderedDepth) {
            memcpy(tl.w, w, sizeof tl.w);
            tl.depthSampler = isDepthSampler;
            tl.d = d;
            tl.writeSeq = g_write_seq;
            tl.surfaces = R.surfaces.size();
            tl.s = renderedDepth;
            tl.aliased = R.surfaces.count(d.addr) > 1;
            tl.rendered = true;
            tl.used = true;
            return renderedDepth;
        }
    }
    d.isDepth = isDepthSampler;
    Surface* s = find_or_create_surface(d, false);
    s = check_texture(s);
    memcpy(tl.w, w, sizeof tl.w);
    tl.depthSampler = isDepthSampler;
    tl.d = d;
    tl.writeSeq = g_write_seq;  // after the check: an upload counts as a write
    tl.surfaces = R.surfaces.size();
    tl.s = s;
    tl.aliased = R.surfaces.count(d.addr) > 1;
    tl.rendered = s && s->gpuWritten;
    tl.used = true;
    if (s && s->gpuWritten && d.dim == (uint32_t)Latte::E_DIM::DIM_3D) return with_volume(s, d);
    if (s && s->gpuWritten && d.mips > 1 && !d.isDepth) return with_mip_chain(s, d, maxLevels);
    return s;
}

static void mem_log() {
    static const bool on = getenv("PAINTSPLASH_MEM_LOG") != nullptr;
    if (!on || R.frame % 600) return;
    uint64_t n[3] = {}, b[3] = {};  // CPU textures, GPU-written colour, depth
    for (auto& [a, sp] : R.surfaces) {
        const Surface* s = sp.get();
        int k = s->isDepth ? 2 : s->gpuWritten ? 1 : 0;
        n[k]++;
        if (s->img.alloc) {
            VmaAllocationInfo ai;
            vmaGetAllocationInfo(R.vma, s->img.alloc, &ai);
            b[k] += ai.size;
        }
    }
    VmaTotalStatistics st;
    vmaCalculateStatistics(R.vma, &st);
    LOG("[mem] textures %llu (%llu MB), gpu colour %llu (%llu MB), depth %llu (%llu MB); vma blocks %llu MB in %u, allocations %llu MB in %u",
        (unsigned long long)n[0], (unsigned long long)(b[0] >> 20), (unsigned long long)n[1], (unsigned long long)(b[1] >> 20),
        (unsigned long long)n[2], (unsigned long long)(b[2] >> 20), (unsigned long long)(st.total.statistics.blockBytes >> 20),
        st.total.statistics.blockCount, (unsigned long long)(st.total.statistics.allocationBytes >> 20), st.total.statistics.allocationCount);
}

static constexpr uint32_t kRedrawnStreak = 8;

static uint64_t texture_budget() {
    if (const char* e = getenv("PAINTSPLASH_TEXTURE_BUDGET_MB")) return strtoull(e, nullptr, 10) << 20;
    const uint64_t ram = (uint64_t)sysconf(_SC_PHYS_PAGES) * (uint64_t)sysconf(_SC_PAGESIZE);
    return std::max<uint64_t>(ram / 10, 384ull << 20);
}

static bool restore_evicted(Surface* s, bool forRendering) {
    if (!s->evicted) return s->img.image != VK_NULL_HANDLE;
    s->evicted = false;
    if (!create_surface_image(s, forRendering)) {
        LOG("[gfx] cannot restore evicted texture %08X %ux%u", s->addr, s->width, s->height);
        s->evicted = true;
        return false;
    }
    if (forRendering) {
        s->img.pendingClear = {true, 0, s->img.aspect, {}};
        if (s->img.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) s->img.pendingClear.value.depthStencil = {1.0f, 0};
    }
    s->dirty = true;
    s->contentHash = 0;
    s->sparseHash = 0;
    s->dataSize = 0;
    s->lastCheckedFrame = ~0ull;
    return true;
}

static uint32_t guest_bytes(const Surface* s, uint32_t tileMode) {
    LatteAddrLib::AddrSurfaceInfo_OUT info{};
    LatteAddrLib::GX2CalculateSurfaceInfo((Latte::E_GX2SURFFMT)s->format, s->width, s->height, s->slices, (Latte::E_DIM)s->dim,
                                          Latte::MakeGX2TileMode((Latte::E_HWTILEMODE)tileMode), 0, 0, &info);
    return (uint32_t)info.surfSize;
}

static void free_overwritten_targets(bool all) {
    constexpr uint32_t kPadHeight = 480;
    std::vector<Surface*> written, drop;
    for (auto& [a, sp] : R.surfaces)
        if (sp->gpuWritten && sp->img.image) written.push_back(sp.get());
    auto last_use = [](const Surface* s) {
        uint64_t last = 0;
        for (uint64_t f : {s->lastDrawFrame, s->lastWriteFrame, s->lastSampledFrame})
            if (f != ~0ull) last = std::max(last, f);
        return last;
    };
    auto overwritten = [&](const Surface* s) {
        const uint64_t end = s->addr + (uint64_t)guest_bytes(s, s->tileMode), last = last_use(s);
        for (const Surface* c : written)
            if (c != s && (c->clearSeq > s->writeSeq || (c->lastDrawFrame != ~0ull && c->lastDrawFrame > last)) && c->addr <= s->addr &&
                c->addr + (uint64_t)guest_bytes(c, c->tileMode) >= end)
                return true;
        return false;
    };
    for (auto& [a, sp] : R.surfaces) {
        Surface* s = sp.get();
        if (!all && s->height != kPadHeight) continue;
        if (!s->gpuWritten || !s->img.image || s->aliased || !s->fmt.renderable || s->mips != 1 || s->img.layers != 1 || tv_copy_waits(s)) continue;
        if (R.frame - last_use(s) > 300 && overwritten(s)) drop.push_back(s);
    }
    if (drop.empty()) return;
    forget_depth_copy();
    forget_color_copy();
    std::vector<Image> imgs;
    uint64_t bytes = 0;
    for (Surface* s : drop) {
        VmaAllocationInfo ai;
        vmaGetAllocationInfo(R.vma, s->img.alloc, &ai);
        bytes += ai.size;
        release_spares(s);
        drop_derived(s->feedbackCopy);
        drop_derived(s->volume);
        imgs.push_back(s->img);
        s->img = Image{};
        s->evicted = true;
        s->gpuWritten = false;
        s->mipsInPlace = false;
        s->mipChainLevels = 0;
        s->writeSeq = s->clearSeq = 0;
    }
    retire_images(imgs);
    next_write_seq();
    surfaces_changed();
    LOG("[gfx] freed %zu render targets others have overwritten (%llu MB)", drop.size(), (unsigned long long)(bytes >> 20));
}

struct GivenBack {
    Surface* s;
    uint32_t madeAnew;
};
static std::vector<GivenBack> g_given_back;

void give_back_redrawn() {
    std::vector<Image> imgs;
    forget_depth_copy();
    forget_color_copy();
    release_all_spares();
    for (auto& [a, sp] : R.surfaces) {
        Surface* s = sp.get();
        drop_derived(s->feedbackCopy);
        drop_derived(s->volume);
        s->volumeSeq = ~0ull;
        const Image& img = s->img;
        if (!s->gpuWritten || !img.image || !s->fmt.renderable || img.type != VK_IMAGE_TYPE_2D || img.layers != 1 || tv_copy_waits(s) ||
            img.usedIn != R.picture || img.madeAnew < kRedrawnStreak)
            continue;
        imgs.push_back(img);
        g_given_back.push_back({s, img.madeAnew});
        s->img = Image{};
        s->evicted = true;
        s->mipsInPlace = false;
        s->mipChainLevels = 0;
    }
    retire_images(imgs);
}

void make_redrawn() {
    for (const GivenBack& g : g_given_back) {
        Surface* s = g.s;
        if (!s->evicted || !create_surface_image_at(s, true, s->rscale)) continue;
        s->evicted = false;
        s->img.madeAnew = g.madeAnew;
        s->img.pendingClear = {true, 0, s->img.aspect, {}};
        if (s->isDepth) s->img.pendingClear.value.depthStencil = {1.0f, 0};
    }
    g_given_back.clear();
    next_write_seq();
}

void evict_unused_textures(bool all) {
    if (!all) {
        mem_log();
        // with one display the pictures of the GamePad's size are only used while the game starts
        if (const bool one = game_state::now() & game_state::kOffTv; (low_memory() || one) && R.frame % 300 == 0) free_overwritten_targets(low_memory());
    }
    static const uint64_t idle = getenv("PAINTSPLASH_TEXTURE_IDLE_FRAMES") ? strtoull(getenv("PAINTSPLASH_TEXTURE_IDLE_FRAMES"), nullptr, 10) : 7200;
    static const uint64_t budget = texture_budget();
    if (!all && (!idle || R.frame % 300)) return;
    static const int pressureLine = getenv("PAINTSPLASH_TEXTURE_HEADROOM_MB") ? atoi(getenv("PAINTSPLASH_TEXTURE_HEADROOM_MB")) : (low_memory() ? 256 : 768);
    const int headroom = memory_headroom();
    const uint64_t floorBytes = headroom >= 0 && headroom < 96 ? 0 : std::min<uint64_t>(budget / 2, 64ull << 20);
    const uint64_t limit = headroom >= 0 && headroom < pressureLine ? floorBytes : budget;
    auto bytes_of = [](const Surface* s) -> uint64_t {
        if (!s->img.alloc) return 0;
        VmaAllocationInfo ai;
        vmaGetAllocationInfo(R.vma, s->img.alloc, &ai);
        return ai.size;
    };
    auto evictable = [](const Surface* s) {
        return s->img.image && !s->evicted && !s->gpuWritten && !s->isDepth && !s->aliased && !s->feedbackCopy &&
               !s->volume && s->img.width == s->width &&
               (s->img.type == VK_IMAGE_TYPE_1D || s->img.height == s->height);
    };
    std::vector<std::pair<uint64_t, Surface*>> lru;  // last sampled frame, texture
    uint64_t total = 0;
    for (auto& [a, sp] : R.surfaces)
        if (evictable(sp.get())) {
            total += bytes_of(sp.get());
            lru.push_back({sp->lastSampledFrame, sp.get()});
        }
    std::sort(lru.begin(), lru.end(), [](auto& x, auto& y) { return x.first < y.first; });
    std::unordered_set<const Surface*> drop;
    uint64_t freed = 0;
    for (auto& [last, s] : lru) {
        const uint64_t age = R.frame - last;
        if (!all && (age <= 300 || (age <= idle && total - freed <= limit))) break;
        drop.insert(s);
        freed += bytes_of(s);
    }
    if (drop.empty()) return;
    std::vector<Image> imgs;
    for (auto& sp : R.surfaces) {
        Surface* s = sp.second.get();
        if (!drop.count(s)) continue;
        if (s->img.image) imgs.push_back(s->img);
        s->img = Image{};
        for (auto& spare : s->dynresSpares) imgs.push_back(std::move(spare.img));
        s->dynresSpares.clear();
        s->evicted = true;
    }
    retire_images(imgs);
    next_write_seq();  // texture lookups and the draw's fast path keep Surface pointers: look again
    surfaces_changed();
    LOG("[gfx] freed %zu unused textures (%llu MB; %llu MB of textures left, budget %llu MB%s)", drop.size(),
        (unsigned long long)(freed >> 20), (unsigned long long)((total - freed) >> 20), (unsigned long long)(budget >> 20),
        limit ? "" : ", memory short");
}

// a sampled CPU texture: upload it if its memory changed (checked once per frame)
// The sparse sample (256 words spread over the texture, nearly all cache misses: ~5% of the render
// thread at 60 fps) is skipped while the game hasn't written the texture's pages since the last
// comparison (mem_writes.h, as vertex buffers); still taken on one frame in 256 (spread by address),
// counting what the tracking missed, and after our own writes (lastCheckedFrame ~0: copies, readbacks).
static const bool g_track_texture_writes = [] { const char* e = getenv("PAINTSPLASH_TRACK_WRITES"); return !e || atoi(e) != 0; }();
uint64_t g_stat_texture_stale;
static Surface* check_texture(Surface* s) {
    if (s) {
        s->lastSampledFrame = R.frame;
        s->sampledSinceWrite = true;
    }
    if (s && s->evicted) restore_evicted(s);
    if (s && s->gpuWritten) take_cpu_writes(s);
    if (s && !s->gpuWritten && s->lastCheckedFrame != R.frame) {
        const bool forced = s->lastCheckedFrame == ~0ull;
        s->lastCheckedFrame = R.frame;
        bool full = s->dirty || !s->dataSize || (!g_track_texture_writes && ((R.frame + (s->addr >> 12)) & 63) == 0);
        if (!full) {
            const bool verify = forced || ((R.frame + (s->addr >> 12)) & 255) == 0;
            const bool tracked = g_track_texture_writes && memw::unchanged_since(s->addr, s->dataSize, s->checkGen);
            if (tracked && !verify) return s;
            const uint64_t gen = memw::now();  // before reading
            uint64_t h = sparse_hash(s);
            if (h != s->sparseHash) {
                full = true;
                if (tracked && !forced) g_stat_texture_stale++;
            } else {
                s->checkGen = gen;
            }
        }
        if (full) {
            g_stat_full_checks++;
            const uint64_t gen = memw::now();
            upload_surface(s);
            s->sparseHash = sparse_hash(s);
            s->checkGen = gen;
            s->dirty = false;
        }
    }
    return s;
}

static const uint32_t kBcDecodeSpv[] = {
#include "bc_decode.comp.inc"
};

namespace {
struct BcDecoderState {
    bool tried = false;
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipe = VK_NULL_HANDLE;
} g_bc;
}  // namespace

// the compute pipeline, created on first use; null if unavailable (then the CPU decodes)
static VkPipeline bc_decoder() {
    if (g_bc.tried) return g_bc.pipe;
    g_bc.tried = true;
    const char* env = getenv("PAINTSPLASH_BC_DECODE");
    const BcDecoderChoice choice = choose_bc_decoder(R.driverID, R.props.vendorID, R.props.driverVersion, env);
    if (choice.decoder == BcDecoder::Cpu) {
        LOG("[vk] BC textures: decoded on the CPU (%s)", choice.reason);
        return VK_NULL_HANDLE;
    }
    VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    mi.codeSize = sizeof kBcDecodeSpv;
    mi.pCode = kBcDecodeSpv;
    VkResult r = VK_ERROR_UNKNOWN;
    VkShaderModule mod;
    const uint64_t journalId = compile_journal::id_hash(kBcDecodeSpv, sizeof kBcDecodeSpv, 0x6D6F64756C65ull);
    const uint64_t pipelineId = compile_journal::pipeline_id(&journalId, 1);
    if (compile_journal::left_out(compile_journal::kModule, journalId)) {
        LOG("[vk] BC textures: decoded on the CPU (its shader crashed the driver compiler before)");
        return VK_NULL_HANDLE;
    }
    {
        compile_journal::Scope journal(compile_journal::kModule, journalId);
        r = vkCreateShaderModule(R.device, &mi, nullptr, &mod);
    }
    if (r != VK_SUCCESS) {
        LOG("[vk] BC textures: decoded on the CPU (shader module failed)");
        return VK_NULL_HANDLE;
    }
    VkDescriptorSetLayoutBinding b[2]{};
    for (uint32_t i = 0; i < 2; i++) {
        b[i].binding = i;
        b[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dl.bindingCount = 2;
    dl.pBindings = b;
    VK_CHECK(vkCreateDescriptorSetLayout(R.device, &dl, nullptr, &g_bc.dsl));
    VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &g_bc.dsl;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &pr;
    VK_CHECK(vkCreatePipelineLayout(R.device, &pl, nullptr, &g_bc.layout));
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module = mod;
    ci.stage.pName = "main";
    ci.layout = g_bc.layout;
    if (!compile_journal::left_out(compile_journal::kPipeline, pipelineId)) {
        compile_journal::Scope journal(compile_journal::kPipeline, pipelineId);
        r = create_compute_pipelines(1, &ci, &g_bc.pipe);
    }
    vkDestroyShaderModule(R.device, mod, nullptr);
    if (r != VK_SUCCESS) g_bc.pipe = VK_NULL_HANDLE;
    LOG("[vk] BC textures: %s", g_bc.pipe ? "decoded on the GPU" : "decoded on the CPU (pipeline failed)");
    return g_bc.pipe;
}

static bool bc_self_test();
static VkPipeline bc_decoder_checked() {
    static bool verified = false;
    VkPipeline p = bc_decoder();
    if (p && !verified) {
        verified = true;
        if (!bc_self_test()) {
            const char* env = getenv("PAINTSPLASH_BC_DECODE");
            if (env && (!strcmp(env, "gpu") || !strcmp(env, "0"))) {
                LOG("[vk] BC compute decoder self-test failed; keeping it (PAINTSPLASH_BC_DECODE=%s)", env);
            } else {
                LOG("[vk] BC compute decoder self-test failed; decoding on the CPU");
                vkDestroyPipeline(R.device, g_bc.pipe, nullptr);
                g_bc.pipe = VK_NULL_HANDLE;
                p = VK_NULL_HANDLE;
            }
        }
    }
    return p;
}

// records the decode of `blocks` (detiled BC blocks) into a fresh staging range; returns that range
static Upload bc_decode_gpu(const FormatInfo& f, const std::vector<uint8_t>& blocks, uint32_t bw, uint32_t bh, uint32_t slices) {
    const VkDeviceSize align = std::max<VkDeviceSize>(R.props.limits.minStorageBufferOffsetAlignment, 16);
    Upload in = upload(blocks.data(), blocks.size(), align);
    const VkDeviceSize outSize = (VkDeviceSize)bw * 4 * f.hostBytesPerBlock * bh * 4 * slices;
    Upload out = upload_alloc(outSize, align);
    VkDescriptorSet set = alloc_descriptor_set(g_bc.dsl);
    VkDescriptorBufferInfo bi[2] = {{in.buf, in.offset, blocks.size()}, {out.buf, out.offset, outSize}};
    VkWriteDescriptorSet w[2]{};
    for (int i = 0; i < 2; i++) {
        w[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w[i].dstSet = set;
        w[i].dstBinding = i;
        w[i].descriptorCount = 1;
        w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[i].pBufferInfo = &bi[i];
    }
    vkUpdateDescriptorSets(R.device, 2, w, 0, nullptr);
    VkCommandBuffer cmd = command_buffer();
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_bc.pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_bc.layout, 0, 1, &set, 0, nullptr);
    const uint32_t pc[4] = {(uint32_t)f.convert - (uint32_t)Convert::BC1, bw, bh, slices};
    vkCmdPushConstants(cmd, g_bc.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
    // one invocation per block, 8x8 blocks per workgroup, one workgroup layer per slice
    vkCmdDispatch(cmd, (bw + 7) / 8, (bh + 7) / 8, slices);
    return out;
}

static bool bc_self_test() {
    const uint32_t bw = 16, bh = 16;
    struct Run {
        Convert mode;
        unsigned type;
        bool sign;
    };
    const Run runs[] = {{Convert::BC1, 1, false}, {Convert::BC2, 2, false}, {Convert::BC3, 3, false},
                        {Convert::BC4U, 4, false}, {Convert::BC4S, 4, true}, {Convert::BC5U, 5, false}, {Convert::BC5S, 5, true}};
    struct Done {
        Upload out;
        std::vector<uint8_t> cpu;
        std::vector<uint8_t> gpu;
        unsigned mode;
    };
    std::vector<Done> done;
    for (const Run& run : runs) {
        FormatInfo f;
        f.convert = run.mode;
        f.hostBytesPerBlock = run.type <= 3 ? 4 : (run.type == 4 ? 1 : 2);
        const std::vector<uint8_t> blocks = bc::known_answer_blocks(run.type, bw * bh);
        const uint32_t rowBytes = bw * 4 * f.hostBytesPerBlock;
        const std::vector<uint8_t> reference =
            bc::decode(blocks, bw * 4, bh * 4, 1, run.type | (run.sign ? 256u : 0u));
        std::vector<uint8_t> cpu((size_t)rowBytes * bh * 4);
        for (uint32_t y = 0; y < bh; y++)
            for (uint32_t x = 0; x < bw; x++)
                for (uint32_t p = 0; p < 16; p++) {
                    const uint32_t px = x * 4 + p % 4, py = y * 4 + p / 4;
                    memcpy(&cpu[(size_t)py * rowBytes + px * f.hostBytesPerBlock],
                           &reference[((size_t)py * bw * 4 + px) * 4], f.hostBytesPerBlock);
                }
        Upload out = bc_decode_gpu(f, blocks, bw, bh, 1);
        done.push_back({out, std::move(cpu), {}, run.type | (run.sign ? 256u : 0u)});
    }
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(command_buffer(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, nullptr,
                         0, nullptr);
    on_complete([&done] {
        for (Done& d : done) {
            if (d.out.ptr) {
                d.gpu.resize(d.cpu.size());
                memcpy(d.gpu.data(), d.out.ptr, d.cpu.size());
            }
        }
    });
    wait_idle();
    for (const Done& d : done) {
        for (size_t i = 0; i < d.cpu.size(); i++) {
            if (d.gpu.size() != d.cpu.size() || d.gpu[i] != d.cpu[i]) {
                LOG("[vk] BC self-test: mode %u byte %zu GPU %d CPU %d", d.mode, i,
                    i < d.gpu.size() ? (int)d.gpu[i] : -1, (int)d.cpu[i]);
                return false;
            }
        }
    }
    LOG("[vk] BC compute decoder self-test passed (known-answer blocks, 7 formats)");
    return true;
}

// ---------------------------------------------------------------- upload (detile + convert)
// Decodes one mip level into `out` in host layout: texels, or 4x4 blocks if the host image is
// block compressed (or if `rawBC`: BC blocks left for the GPU decoder). outW/outH are the level's
// texel size.
template <uint32_t B>
static inline void detile_row_macro(uint8_t* dst, const uint8_t* src, uint32_t bw, uint32_t y, LatteAddrLib::CachedSurfaceAddrInfo& ci) {
    for (uint32_t x = 0; x < bw; x++) {
        uint32_t off = LatteAddrLib::ComputeSurfaceAddrFromCoordMacroTiledCached(x, y, &ci);
        memcpy(dst + x * B, src + off, B);
    }
}

template <uint32_t B>
static inline void detile_row_micro(uint8_t* dst, const uint8_t* src, uint32_t bw, uint32_t y, uint32_t z, uint32_t bpp, uint32_t pitch, uint32_t height,
                                    Latte::E_HWTILEMODE tm, bool depthData) {
    for (uint32_t x = 0; x < bw; x++) {
        uint32_t off = LatteAddrLib::ComputeSurfaceAddrFromCoordMicroTiled(x, y, z, bpp, pitch, height, tm, depthData);
        memcpy(dst + x * B, src + off, B);
    }
}

static void decode_level(Surface* s, uint32_t level, const texture_levels::Level& at, std::vector<uint8_t>& out, uint32_t& outW,
                         uint32_t& outH, uint32_t& outSlices, bool rawBC) {
    const FormatInfo& f = s->fmt;
    uint32_t w = std::max(s->width >> level, 1u), h = std::max(s->height >> level, 1u);
    uint32_t slices = s->dim == (uint32_t)Latte::E_DIM::DIM_3D ? std::max(s->slices >> level, 1u) : s->slices;
    uint32_t bw = f.compressed ? (w + 3) / 4 : w, bh = f.compressed ? (h + 3) / 4 : h;
    outW = w;
    outH = h;
    outSlices = slices;
    const bool decodeBC = is_bc_decode(f.convert) && !rawBC;
    const uint32_t hostRowBytes = rawBC ? bw * f.bytesPerBlock : decodeBC ? bw * 4 * f.hostBytesPerBlock : bw * f.hostBytesPerBlock;
    const uint32_t hostRows = decodeBC ? bh * 4 : bh;

    LatteAddrLib::AddrSurfaceInfo_OUT info{};
    LatteAddrLib::GX2CalculateSurfaceInfo((Latte::E_GX2SURFFMT)s->format, s->width, s->height, s->slices,
                                          (Latte::E_DIM)s->dim, Latte::MakeGX2TileMode((Latte::E_HWTILEMODE)s->tileMode),
                                          0, level, &info);
    uint32_t pitch = info.pitch, height = info.height;
    auto tm = (Latte::E_HWTILEMODE)info.hwTileMode;
    uint32_t bpp = f.bytesPerBlock * 8;
    const bool depthData = (f.depth && f.convert != Convert::RGBA8_DEPTH) || f.convert == Convert::D24_R32F;
    uint32_t pipeSwizzle = (at.swizzle >> 8) & 1, bankSwizzle = (at.swizzle >> 9) & 3;
    const size_t totalBytes = (size_t)hostRowBytes * hostRows * slices;
    out.resize(totalBytes);
    const bool directCopy = !decodeBC && (f.convert == Convert::NONE || rawBC);
    const bool linear = tm == Latte::E_HWTILEMODE::TM_LINEAR_GENERAL || tm == Latte::E_HWTILEMODE::TM_LINEAR_ALIGNED;
    const bool macro = !linear && Latte::TM_IsMacroTiled(tm);
    std::vector<uint8_t> row;
    if (!directCopy) row.resize(bw * f.bytesPerBlock);
    const uint8_t* src = mem::ptr(at.address);
    const uint32_t rowSrcBytes = bw * f.bytesPerBlock;
    for (uint32_t z = 0; z < slices; z++) {
        LatteAddrLib::CachedSurfaceAddrInfo ci;
        if (macro)
            LatteAddrLib::SetupCachedSurfaceAddrInfo(&ci, z, 0, bpp, pitch, height, slices, 1, tm, depthData, pipeSwizzle, bankSwizzle);
        for (uint32_t y = 0; y < bh; y++) {
            uint8_t* dst = &out[((size_t)z * hostRows + (decodeBC ? y * 4 : y)) * hostRowBytes];
            uint8_t* rowDst = directCopy ? dst : row.data();
            if (linear) {
                uint32_t off = LatteAddrLib::ComputeSurfaceAddrFromCoordLinear(0, y, z, 0, bpp, pitch, height, slices);
                memcpy(rowDst, src + off, rowSrcBytes);
            } else if (macro) {
                switch (f.bytesPerBlock) {
                case 1: detile_row_macro<1>(rowDst, src, bw, y, ci); break;
                case 2: detile_row_macro<2>(rowDst, src, bw, y, ci); break;
                case 4: detile_row_macro<4>(rowDst, src, bw, y, ci); break;
                case 8: detile_row_macro<8>(rowDst, src, bw, y, ci); break;
                case 16: detile_row_macro<16>(rowDst, src, bw, y, ci); break;
                default:
                    for (uint32_t x = 0; x < bw; x++)
                        memcpy(rowDst + x * f.bytesPerBlock, src + LatteAddrLib::ComputeSurfaceAddrFromCoordMacroTiledCached(x, y, &ci), f.bytesPerBlock);
                    break;
                }
            } else {
                switch (f.bytesPerBlock) {
                case 1: detile_row_micro<1>(rowDst, src, bw, y, z, bpp, pitch, height, tm, depthData); break;
                case 2: detile_row_micro<2>(rowDst, src, bw, y, z, bpp, pitch, height, tm, depthData); break;
                case 4: detile_row_micro<4>(rowDst, src, bw, y, z, bpp, pitch, height, tm, depthData); break;
                case 8: detile_row_micro<8>(rowDst, src, bw, y, z, bpp, pitch, height, tm, depthData); break;
                case 16: detile_row_micro<16>(rowDst, src, bw, y, z, bpp, pitch, height, tm, depthData); break;
                default:
                    for (uint32_t x = 0; x < bw; x++)
                        memcpy(rowDst + x * f.bytesPerBlock, src + LatteAddrLib::ComputeSurfaceAddrFromCoordMicroTiled(x, y, z, bpp, pitch, height, tm, depthData), f.bytesPerBlock);
                    break;
                }
            }
            if (!directCopy) {
                if (decodeBC) convert_row(f.convert, row.data(), dst, bw, hostRowBytes);
                else convert_row(f.convert, row.data(), dst, convert_count(f, bw));
            }
        }
    }
}

std::vector<uint8_t> stored_blocks(const Surface* s, uint32_t addr) {
    Surface like;
    like.width = s->width;
    like.height = s->height;
    like.format = s->format;
    like.dim = s->dim;
    like.tileMode = s->tileMode;
    like.fmt = s->fmt;
    std::vector<uint8_t> out;
    uint32_t w, h, slices;
    decode_level(&like, 0, {addr, s->swizzle}, out, w, h, slices, true);
    return out;
}

// samples 256 words spread over the base level
#ifdef SURF_HAS_CRC32
__attribute__((target("crc"))) static uint64_t sparse_hash_crc(Surface* s) {
    uint32_t a = 0x84222325u, b = 0xcbf29ce4u;
    uint32_t step = std::max<uint32_t>((s->dataSize / 256) & ~7u, 8);
    const uint8_t* base = mem::ptr(s->addr);
    for (uint32_t o = 0, k = 0; o + 8 <= s->dataSize; o += step, k++) {
        uint32_t at = o + ((k & 1) && step >= 16 && o + 16 <= s->dataSize ? 8 : 0);
        uint64_t v;
        memcpy(&v, base + at, 8);
        if (k & 1) b = __crc32cd(b, v);
        else a = __crc32cd(a, v);
    }
    uint64_t h = ((uint64_t)a << 32) | b;
    return h * 0x9E3779B97F4A7C15ull ^ (h >> 31);
}
#endif

static uint64_t sparse_hash(Surface* s) {
    if (!s->dataSize) return 0;
#ifdef SURF_HAS_CRC32
    if (g_surf_has_crc) return sparse_hash_crc(s);
#endif
    uint64_t h = 0xcbf29ce484222325ull;
    uint32_t step = std::max<uint32_t>((s->dataSize / 256) & ~7u, 8);
    for (uint32_t o = 0, k = 0; o + 8 <= s->dataSize; o += step, k++) {
        // (every other sample 8 bytes on: both halves of 16-byte blocks, as content_hash)
        uint32_t at = o + ((k & 1) && step >= 16 && o + 16 <= s->dataSize ? 8 : 0);
        uint64_t v;
        memcpy(&v, mem::ptr(s->addr + at), 8);
        h = (h ^ v) * 0x100000001b3ull;
    }
    return h;
}

void upload_surface(Surface* s) {
    if (s->evicted) restore_evicted(s);
    if (!s->img.image || s->gpuWritten) return;
    if (s->rscale != 1.0f || s->ax != 1.0f || s->ay != 1.0f) {
        Image scaled = s->img;
        s->img = Image{};
        if (!create_surface_image(s, false)) {
            s->img = scaled;
            return;
        }
        retire_image(scaled);
        s->contentHash = 0;
    }
    const FormatInfo& f = s->fmt;
    // cheap change detection on the base level
    LatteAddrLib::AddrSurfaceInfo_OUT info{};
    LatteAddrLib::GX2CalculateSurfaceInfo((Latte::E_GX2SURFFMT)s->format, s->width, s->height, s->slices, (Latte::E_DIM)s->dim,
                                          Latte::MakeGX2TileMode((Latte::E_HWTILEMODE)s->tileMode), 0, 0, &info);
    if (s->dataSize != (uint32_t)info.surfSize) {
        s->dataSize = (uint32_t)info.surfSize;
        surfaces_changed();  // invalidate's index (vk_device.cpp)
    }
    uint64_t hash = content_hash(mem::ptr(s->addr), (size_t)info.surfSize);
    if (hash == s->contentHash) return;
    s->contentHash = hash;
    s->letters = nullptr;
    s->writeSeq = next_write_seq();  // fresh CPU data is now the newest version of this memory
    g_stat_uploads++;

    prepare(s->img, Use::COPY_DST);
    std::vector<uint8_t> data;
    std::vector<VkBufferImageCopy> regions;
    const bool is3D = s->img.type == VK_IMAGE_TYPE_3D;
    // BC without device support: decode all levels with one dispatch each, then copy them after one barrier
    const bool gpuBC = is_bc_decode(f.convert) && bc_decoder_checked();
    std::vector<std::pair<Upload, VkBufferImageCopy>> decoded;
    for (uint32_t level = 0; level < s->img.mips; level++) {
        if (level && !s->mipAddr) break;
        // level 1 starts at the mip pointer without its swizzle bits (texture_levels.h)
        const texture_levels::Level at = texture_levels::level(s->addr, s->mipAddr, s->format, s->width, s->height, s->slices,
                                                               s->dim, s->tileMode, s->swizzle, level);
        uint32_t w, h, slices;
        decode_level(s, level, at, data, w, h, slices, gpuBC);
        if (level == 0) s->buttons = paint_buttons(s, data, gpuBC || f.hostCompressed);
        const bool splitDepth = f.depth && f.stencil && !gpuBC;
        Upload u;
        if (!splitDepth) u = gpuBC ? bc_decode_gpu(f, data, (w + 3) / 4, (h + 3) / 4, slices) : upload(data.data(), data.size(), 16);
        uint32_t layers = is3D ? 1 : std::min(slices, s->img.layers);
        uint32_t lw = std::max(s->img.width >> level, 1u), lh = std::max(s->img.height >> level, 1u);
        VkBufferImageCopy c{};
        c.bufferOffset = u.offset;
        // rows in the staging data: whole blocks (compressed), texels padded to whole blocks (decoded BC)
        if (f.compressed) {
            c.bufferRowLength = ((w + 3) / 4) * 4;
            c.bufferImageHeight = ((h + 3) / 4) * 4;
        }
        c.imageSubresource = {f.depth ? (VkImageAspectFlags)(VK_IMAGE_ASPECT_DEPTH_BIT | (f.stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0))
                                      : (VkImageAspectFlags)VK_IMAGE_ASPECT_COLOR_BIT,
                              level, 0, layers};
        c.imageExtent = {lw, lh, is3D ? slices : 1};
        if (gpuBC) {
            decoded.emplace_back(u, c);
            continue;
        }
        if (splitDepth) {
            const size_t count = (size_t)w * h * slices;
            const size_t stride = f.hostBytesPerBlock, stencilOff = stride == 8 ? 4 : 3;
            std::vector<uint8_t> packed(count * 5);
            for (size_t i = 0; i < count; i++) {
                memcpy(packed.data() + i * 4, data.data() + i * stride, 4);
                packed[count * 4 + i] = data[i * stride + stencilOff];
            }
            Upload u2 = upload(packed.data(), packed.size(), 16);
            VkBufferImageCopy d{};
            d.bufferOffset = u2.offset;
            d.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, level, 0, layers};
            d.imageExtent = {w, h, is3D ? slices : 1};
            VkBufferImageCopy st = d;
            st.bufferOffset += count * 4;
            st.imageSubresource.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
            regions.clear();
            regions.push_back(d);
            regions.push_back(st);
            vkCmdCopyBufferToImage(command_buffer(), u2.buf, s->img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2, regions.data());
            continue;
        }
        regions.clear();
        regions.push_back(c);
        vkCmdCopyBufferToImage(command_buffer(), u.buf, s->img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, regions.data());
    }
    s->letters = letter_sheet(s, data, gpuBC || f.hostCompressed);
    if (decoded.empty()) return;
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(command_buffer(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, nullptr,
                         0, nullptr);
    for (auto& [u, c] : decoded)
        vkCmdCopyBufferToImage(command_buffer(), u.buf, s->img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
}

struct LinearCopy {
    Surface* s;
    LatteAddrLib::AddrSurfaceInfo_OUT info;
    Latte::E_HWTILEMODE tm;
    uint32_t base, layer, slice, w, h;
};
static std::vector<LinearCopy> g_linear_copies;  // GPU copies into linear destinations since the last GX2DrawDone

static bool plain_texels(const FormatInfo& f) {
    return f.format != VK_FORMAT_UNDEFINED && !f.compressed && !f.depth &&
           (restorable(f.convert) || (f.convert == Convert::NONE && f.hostBytesPerBlock == f.bytesPerBlock));
}

static bool texels_readable(const Surface* s) {
    return plain_texels(s->fmt) && s->img.type == VK_IMAGE_TYPE_2D && s->img.image;
}

static bool can_write_back(const Surface* s) {
    bool ok = texels_readable(s);
    if (!ok) {
        static int logged = 0;
        if (logged++ < 4) LOG("[gfx] linear surface %08X (format %X) is not written back to guest memory", s->addr, s->format);
    }
    return ok;
}

static bool blit_layer(Image& src, uint32_t srcLayer, Image& dst, uint32_t dstLayer) {
    VkFormatProperties fp;
    vkGetPhysicalDeviceFormatProperties(R.pd, src.format, &fp);
    const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
    if ((fp.optimalTilingFeatures & need) != need) return false;
    const bool linear = (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
    prepare(src, Use::COPY_SRC);
    prepare(dst, Use::COPY_DST);
    VkImageBlit b{};
    b.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, srcLayer, 1};
    b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, dstLayer, 1};
    b.srcOffsets[1] = {(int32_t)src.width, (int32_t)src.height, 1};
    b.dstOffsets[1] = {(int32_t)dst.width, (int32_t)dst.height, 1};
    vkCmdBlitImage(command_buffer(), src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b,
                   linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
    return true;
}

static bool guest_size_image(const Surface* s, uint32_t w, uint32_t h, Image& temp) {
    return create_image(temp, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, s->img.format, w, h, 1, 1, 1,
                        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, false, false, false);
}

struct Readback {
    Surface* s = nullptr;
    Image temp;
    VkBuffer buf = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;
    VmaAllocationInfo info{};
    size_t size = 0;
};

static const uint8_t* readback_texels(Readback& rb) {
    vmaInvalidateAllocation(R.vma, rb.alloc, 0, VK_WHOLE_SIZE);
    auto* p = (uint8_t*)rb.info.pMappedData;
    const FormatInfo& f = rb.s->fmt;
    if (restorable(f.convert)) restore_row(f.convert, p, p, convert_count(f, (uint32_t)(rb.size / f.bytesPerBlock)));
    return p;
}

static void end_readback(Readback& rb) {
    vmaDestroyBuffer(R.vma, rb.buf, rb.alloc);
    rb.buf = VK_NULL_HANDLE;
    if (rb.temp.image) retire_image(rb.temp);
}

static bool start_readback(Surface* s, uint32_t layer, uint32_t w, uint32_t h, Readback& rb);

// one layer of s at the guest size w x h, read from the GPU (waits for it)
static bool read_guest_texels(Surface* s, uint32_t layer, uint32_t w, uint32_t h, std::vector<uint8_t>& out) {
    Readback rb;
    if (!start_readback(s, layer, w, h, rb)) return false;
    wait_idle();
    const uint8_t* raw = readback_texels(rb);
    out.assign(raw, raw + rb.size);
    end_readback(rb);
    return true;
}

static bool start_readback(Surface* s, uint32_t layer, uint32_t w, uint32_t h, Readback& rb) {
    Image* src = &s->img;
    uint32_t srcLayer = layer;
    if (s->img.width != w || s->img.height != h) {  // drawn at the internal resolution: filter it down first
        if (!guest_size_image(s, w, h, rb.temp)) return false;
        if (!blit_layer(s->img, layer, rb.temp, 0)) {
            retire_image(rb.temp);
            return false;
        }
        src = &rb.temp;
        srcLayer = 0;
    }
    rb.size = (size_t)w * h * s->fmt.bytesPerBlock;
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = (size_t)w * h * s->fmt.hostBytesPerBlock;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO;
    ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    if (vmaCreateBuffer(R.vma, &bi, &ai, &rb.buf, &rb.alloc, &rb.info) != VK_SUCCESS) {
        rb.buf = VK_NULL_HANDLE;
        if (src == &rb.temp) retire_image(rb.temp);
        return false;
    }
    prepare(*src, Use::COPY_SRC);
    VkBufferImageCopy c{};
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, srcLayer, 1};
    c.imageExtent = {w, h, 1};
    vkCmdCopyImageToBuffer(command_buffer(), src->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb.buf, 1, &c);
    VkBufferMemoryBarrier mb{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    mb.srcQueueFamilyIndex = mb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    mb.buffer = rb.buf;
    mb.size = VK_WHOLE_SIZE;
    vkCmdPipelineBarrier(command_buffer(), VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &mb, 0, nullptr);
    rb.s = s;
    return true;
}

static void write_guest_texels(Surface* s, const std::vector<uint8_t>& texels) {
    Image temp;
    Image* dst = &s->img;
    if (s->img.width != s->width || s->img.height != s->height) {
        if (!guest_size_image(s, s->width, s->height, temp)) return;
        dst = &temp;
    }
    std::vector<uint8_t> host;
    if (restorable(s->fmt.convert)) {
        host.resize((size_t)s->width * s->height * s->fmt.hostBytesPerBlock);
        convert_row(s->fmt.convert, texels.data(), host.data(), convert_count(s->fmt, s->width * s->height));
    }
    const std::vector<uint8_t>& data = host.empty() ? texels : host;
    Upload u = upload(data.data(), data.size(), 16);
    prepare(*dst, Use::COPY_DST);
    VkBufferImageCopy c{};
    c.bufferOffset = u.offset;
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageExtent = {s->width, s->height, 1};
    vkCmdCopyBufferToImage(command_buffer(), u.buf, dst->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    if (dst != &temp) return;
    blit_layer(temp, 0, s->img, 0);
    retire_image(temp);
}

static void take_cpu_writes(Surface* s) {
    if (!s || !s->gpuWritten) return;
    const uint32_t bytes = s->fmt.bytesPerBlock, pitch = std::max(s->pitch, s->width);
    if (!s->guest.cpu_replaced(s->writeSeq, s->addr, mem::ptr(s->addr), s->width * bytes, pitch * bytes, s->height)) return;
    std::vector<uint8_t> texels((size_t)s->width * s->height * bytes);
    for (uint32_t y = 0; y < s->height; y++)
        memcpy(texels.data() + (size_t)y * s->width * bytes, mem::ptr(s->addr + y * pitch * bytes), (size_t)s->width * bytes);
    write_guest_texels(s, texels);
    mark_gpu_written(s);
    s->writtenBackSeq = s->guest.seq = s->writeSeq;
    static int logged = 0;
    if (logged++ < 8) LOG("[gfx] linear target %08X %ux%u (format %X) changed by the CPU: picture replaced", s->addr, s->width, s->height, s->format);
}

// textures made from this memory see the new contents
static void guest_memory_written(uint32_t addr) {
    auto r = R.surfaces.equal_range(addr);
    for (auto it = r.first; it != r.second; ++it) it->second->lastCheckedFrame = ~0ull;
}

void write_back_linear() {
    if (still_picture::on()) return g_linear_copies.clear();
    std::vector<uint8_t> texels;
    for (Surface* s : g_linear_targets) {
        if (!s->gpuWritten || s->writtenBackSeq == s->writeSeq) continue;
        s->writtenBackSeq = s->writeSeq;
        if (s->img.layers != 1 || !can_write_back(s)) continue;
        const uint32_t bytes = s->fmt.bytesPerBlock, pitch = std::max(s->pitch, s->width);
        if (!read_guest_texels(s, 0, s->width, s->height, texels)) continue;
        for (uint32_t y = 0; y < s->height; y++)
            memcpy(mem::ptr(s->addr + y * pitch * bytes), texels.data() + (size_t)y * s->width * bytes, (size_t)s->width * bytes);
        guest_memory_written(s->addr);
        memw::mark(s->addr, s->height * pitch * bytes);  // (kept vertex copies, vk_draw.cpp)
        s->guest.written(s->writeSeq, mem::ptr(s->addr), s->width * bytes, pitch * bytes, s->height);
        static int logged = 0;
        if (logged++ < 8) LOG("[gfx] linear target %08X %ux%u (format %X) written to guest memory", s->addr, s->width, s->height, s->format);
    }
    auto copies = std::move(g_linear_copies);
    g_linear_copies.clear();
    for (const LinearCopy& lc : copies) {
        if (!can_write_back(lc.s) || lc.layer >= lc.s->img.layers) continue;
        if (!read_guest_texels(lc.s, lc.layer, lc.w, lc.h, texels)) continue;
        const uint32_t bytes = lc.s->fmt.bytesPerBlock;
        for (uint32_t y = 0; y < lc.h; y++)
            for (uint32_t x = 0; x < lc.w; x++) {
                uint32_t o = LatteAddrLib::ComputeSurfaceAddrFromCoordLinear(x, y, lc.slice, 0, bytes * 8, lc.info.pitch, lc.info.height,
                                                                            lc.info.depth);
                memcpy(mem::ptr(lc.base + o), texels.data() + ((size_t)y * lc.w + x) * bytes, bytes);
            }
        guest_memory_written(lc.base);
        memw::mark(lc.base, (uint32_t)std::min<uint64_t>(lc.info.surfSize, 0xFFFFFFFFu));
        static int logged = 0;
        if (logged++ < 8) LOG("[gfx] linear copy %08X %ux%u (format %X) written to guest memory", lc.base, lc.w, lc.h, lc.s->format);
    }
}

// ---------------------------------------------------------------- GX2CopySurface
static uint32_t level_address(GX2Surface* s, uint32_t level) {
    if (level == 0) return s->imagePtr;
    if (level == 1) return s->mipPtr;
    return s->mipPtr + s->mipOffset[level - 1];
}

static uint32_t element_offset(const LatteAddrLib::AddrSurfaceInfo_OUT& info, Latte::E_HWTILEMODE tm, uint32_t x, uint32_t y,
                               uint32_t slice, uint32_t bpp, uint32_t swizzle, LatteAddrLib::CachedSurfaceAddrInfo* ci) {
    if (tm == Latte::E_HWTILEMODE::TM_LINEAR_GENERAL || tm == Latte::E_HWTILEMODE::TM_LINEAR_ALIGNED)
        return LatteAddrLib::ComputeSurfaceAddrFromCoordLinear(x, y, slice, 0, bpp, info.pitch, info.height, info.depth);
    if (!Latte::TM_IsMacroTiled(tm))
        return LatteAddrLib::ComputeSurfaceAddrFromCoordMicroTiled(x, y, slice, bpp, info.pitch, info.height, tm, false);
    return LatteAddrLib::ComputeSurfaceAddrFromCoordMacroTiledCached(x, y, ci);
}

std::pair<Surface*, Surface*> g_game_copy;

void copy_surface_impl(uint32_t srcAddr, uint32_t srcMip, uint32_t srcSlice, uint32_t dstAddr, uint32_t dstMip, uint32_t dstSlice) {
    auto* s = (GX2Surface*)mem::ptr(srcAddr);
    auto* d = (GX2Surface*)mem::ptr(dstAddr);
    uint32_t sbase = level_address(s, srcMip), dbase = level_address(d, dstMip);
    for (uint32_t a : {sbase, dbase}) draw_tv_page(a);
    uint32_t w = std::max<uint32_t>(s->width >> srcMip, 1), h = std::max<uint32_t>(s->height >> srcMip, 1);
    FormatInfo f = format_info((uint32_t)s->format.value(), false);

    // GPU-produced source: copy image to image. Of its format views the one in the source's own format
    // (a newer view in another format is copied into it first), else the most recent.
    Surface* src = nullptr;
    {
        const uint32_t srcFormat = (uint32_t)s->format.value();
        auto range = R.surfaces.equal_range(sbase);
        for (auto it = range.first; it != range.second; ++it) {
            Surface* o = it->second.get();
            if (!o->gpuWritten || o->width != w || o->height != h) continue;
            if (!src || std::make_pair(o->format == srcFormat, o->writeSeq) > std::make_pair(src->format == srcFormat, src->writeSeq))
                src = o;
        }
        src = adopt_newer_alias(src);
        take_cpu_writes(src);
    }
    if (src) {
        SurfaceDesc dd;
        dd.addr = dbase;
        dd.width = std::max<uint32_t>(d->width >> dstMip, 1);
        dd.height = std::max<uint32_t>(d->height >> dstMip, 1);
        dd.pitch = d->pitch;
        dd.format = (uint32_t)d->format.value();
        dd.tileMode = (uint32_t)d->tileMode.value();
        // As the original project's renderer: the destination keeps the source's kind (a depth copy
        // goes into a depth surface, e.g. a shadow cascade, instead of a colour one whose format never
        // matched and dropped the copy) and its own array shape, and the copy honours the slices
        // (every cascade landed in slice 0 before).
        dd.swizzle = (uint32_t)d->swizzle;
        dd.isDepth = src->isDepth;
        dd.dim = (uint32_t)d->dim.value();
        dd.slices = (dd.dim == (uint32_t)Latte::E_DIM::DIM_2D || dd.dim == (uint32_t)Latte::E_DIM::DIM_1D)
                        ? 1 : std::max<uint32_t>((uint32_t)d->depth, 1);
        Surface* dst = rescaled(find_or_create_surface(dd, true));
        if (!dst || dst->img.format != src->img.format) return;
        if (srcSlice >= src->img.layers || dstSlice >= dst->img.layers) return;
        if (dst == src) return;  // same image: only a slice-to-itself copy reaches here in practice
        src->sampledSinceWrite = true;
        src->lastSampledFrame = R.frame;
        const ProfName name("made by the game", sbase);
        if (g_depth_copy.to == src) g_depth_copy.usedOtherwise = true;
        if (g_color_copy.waits && (src == g_color_copy.to || dst == g_color_copy.from)) make_color_copy();
        const bool linearDst = dst->tileMode == (uint32_t)Latte::E_HWTILEMODE::TM_LINEAR_GENERAL ||
                               dst->tileMode == (uint32_t)Latte::E_HWTILEMODE::TM_LINEAR_ALIGNED;
        const bool copied = (src->isDepth && leave_depth_copy(src, dst)) ||
                            (!src->isDepth && !linearDst && srcSlice == 0 && dstSlice == 0 && leave_color_copy(src, dst)) ||
                            copy_whole(src->img, dst->img);
        if (copied) g_game_copy = {src, dst};
        if (!copied) {
            prepare(src->img, Use::COPY_SRC);
            prepare(dst->img, Use::COPY_DST);
        }
        if (copied) {
        } else if (src->img.width == dst->img.width && src->img.height == dst->img.height) {
            VkImageCopy c{};
            c.srcSubresource = {src->img.aspect, 0, srcSlice, 1};
            c.dstSubresource = {dst->img.aspect, 0, dstSlice, 1};
            c.extent = {src->img.width, src->img.height, 1};
            vkCmdCopyImage(command_buffer(), src->img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst->img.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
        } else {  // different resolution scales: scale while copying
            // Adreno reports no BLIT_SRC/DST for D32_SFLOAT and D16_UNORM: a blit there is invalid
            // (original project ac81cff/81e57e0 draws such copies instead). The copy is left out; the
            // game clears depth before it renders into it again.
            static std::unordered_map<VkFormat, VkFormatFeatureFlags> features;
            const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
            auto bl = features.find(src->img.format);
            if (bl == features.end()) {
                VkFormatProperties fp;
                vkGetPhysicalDeviceFormatProperties(R.pd, src->img.format, &fp);
                bl = features.emplace(src->img.format, fp.optimalTilingFeatures).first;
                if ((bl->second & need) != need) LOG("[vk] format %d cannot be blitted: scaled surface copies of it are skipped", (int)src->img.format);
            }
            if ((bl->second & need) != need) return;
            const bool linear = !src->isDepth && (bl->second & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
            VkImageBlit b{};
            b.srcSubresource = {src->img.aspect, 0, srcSlice, 1};
            b.dstSubresource = {dst->img.aspect, 0, dstSlice, 1};
            b.srcOffsets[1] = {(int32_t)src->img.width, (int32_t)src->img.height, 1};
            b.dstOffsets[1] = {(int32_t)dst->img.width, (int32_t)dst->img.height, 1};
            vkCmdBlitImage(command_buffer(), src->img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst->img.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
        }
        mark_gpu_written(dst);
        if (copied) dst->clearSeq = dst->writeSeq;
        if (!dst->isDepth) {
            LinearCopy lc{};
            LatteAddrLib::GX2CalculateSurfaceInfo(d->format, d->width, d->height, d->depth, d->dim, d->tileMode, d->aa, dstMip, &lc.info);
            lc.tm = (Latte::E_HWTILEMODE)lc.info.hwTileMode;
            if ((lc.tm == Latte::E_HWTILEMODE::TM_LINEAR_GENERAL || lc.tm == Latte::E_HWTILEMODE::TM_LINEAR_ALIGNED) &&
                dstSlice < std::max<uint32_t>(lc.info.depth, 1)) {
                lc.s = dst;
                lc.base = dbase;
                lc.layer = dstSlice;
                lc.slice = dstSlice;
                lc.w = std::min(dd.width, w);
                lc.h = std::min(dd.height, h);
                g_linear_copies.push_back(lc);
                write_back_linear();  // the game reads it as soon as GX2CopySurface returns
            }
        }
        return;
    }

    // CPU-produced source: re-tile in guest memory; texture uploads pick up the change
    LatteAddrLib::AddrSurfaceInfo_OUT si{}, di{};
    LatteAddrLib::GX2CalculateSurfaceInfo(s->format, s->width, s->height, s->depth, s->dim, s->tileMode, s->aa, srcMip, &si);
    LatteAddrLib::GX2CalculateSurfaceInfo(d->format, d->width, d->height, d->depth, d->dim, d->tileMode, d->aa, dstMip, &di);
    auto stm = (Latte::E_HWTILEMODE)si.hwTileMode, dtm = (Latte::E_HWTILEMODE)di.hwTileMode;
    uint32_t bpp = f.bytesPerBlock * 8;
    uint32_t bw = f.compressed ? (w + 3) / 4 : w, bh = f.compressed ? (h + 3) / 4 : h;
    uint32_t sswz = s->swizzle, dswz = d->swizzle;
    LatteAddrLib::CachedSurfaceAddrInfo sci, dci;
    if (Latte::TM_IsMacroTiled(stm))
        LatteAddrLib::SetupCachedSurfaceAddrInfo(&sci, srcSlice, 0, bpp, si.pitch, si.height, si.depth, 1, stm, false, (sswz >> 8) & 1, (sswz >> 9) & 3);
    if (Latte::TM_IsMacroTiled(dtm))
        LatteAddrLib::SetupCachedSurfaceAddrInfo(&dci, dstSlice, 0, bpp, di.pitch, di.height, di.depth, 1, dtm, false, (dswz >> 8) & 1, (dswz >> 9) & 3);
    for (uint32_t y = 0; y < bh; y++)
        for (uint32_t x = 0; x < bw; x++) {
            uint32_t so = element_offset(si, stm, x, y, srcSlice, bpp, sswz, &sci);
            uint32_t dofs = element_offset(di, dtm, x, y, dstSlice, bpp, dswz, &dci);
            memcpy(mem::ptr(dbase + dofs), mem::ptr(sbase + so), f.bytesPerBlock);
        }
    g_inval_gen++;
    memw::mark(dbase, (uint32_t)std::min<uint64_t>(di.surfSize, 0xFFFFFFFFu));  // (kept vertex copies, vk_draw.cpp)
    // force re-upload of any texture made from the destination
    auto dr = R.surfaces.equal_range(dbase);
    for (auto it = dr.first; it != dr.second; ++it) {
        Surface* ds = it->second.get();
        if (g_color_copy.waits) {
            if (g_color_copy.from == ds) make_color_copy();
            else if (g_color_copy.to == ds) g_color_copy.waits = false;
        }
        ds->gpuWritten = false;
        ds->dirty = true;
        ds->lastCheckedFrame = ~0ull;
    }
    next_write_seq();
}

// a save state was loaded: every surface may differ from guest memory now
void ss_reset_surfaces() {
    reset_deferred_draws();
    reset_deferred_device_state();
    g_inval_gen++;
    for (auto& [a, s] : R.surfaces) {
        s->dirty = true;
        s->lastCheckedFrame = ~0ull;
    }
}

static constexpr uint64_t kStatePicturesCap = 32ull << 20;
static constexpr uint64_t kUnsampledPicturesBudget = 256ull << 10;
static constexpr uint64_t kSmallPicture = 64ull << 10;
static constexpr uint64_t kNewPictureFrames = 60;

static uint64_t picture_bytes(const Surface* s) { return (uint64_t)s->width * s->height * s->fmt.bytesPerBlock; }

static bool state_picture_shape(const Surface* s) {
    return s->gpuWritten && !s->evicted && !s->isDepth && s->mips == 1 && s->slices == 1 && s->img.layers == 1 && texels_readable(s);
}

static bool replaced_by_cpu(const Surface* s) {
    auto r = R.surfaces.equal_range(s->addr);
    for (auto it = r.first; it != r.second; ++it)
        if (!it->second->gpuWritten && it->second->writeSeq > s->writeSeq) return true;
    return false;
}

static bool newer_view_exists(const Surface* s) {
    auto r = R.surfaces.equal_range(s->addr);
    for (auto it = r.first; it != r.second; ++it) {
        const Surface* o = it->second.get();
        if (o != s && state_picture_shape(o) && o->writeSeq > s->writeSeq && o->width == s->width && o->height == s->height &&
            (o->format & 0x3F) == (s->format & 0x3F))
            return true;
    }
    return false;
}

static bool written_lately(const Surface* s, uint64_t frames) {
    return s->lastWriteFrame != ~0ull && s->lastWriteFrame + frames > R.frame;
}

static bool redrawn_every_frame(const Surface* s) {
    return s->writeStreak >= kRedrawnStreak && written_lately(s, 2) && picture_bytes(s) > kSmallPicture;
}

using PictureKey = std::tuple<uint32_t, uint32_t, uint32_t, uint32_t>;
static PictureKey picture_key(const Surface* s) { return {s->addr, s->width, s->height, s->format}; }

static void log_left_out(const std::vector<Surface*>& v, size_t from, const char* why) {
    if (from >= v.size()) return;
    uint64_t bytes = 0;
    for (size_t i = from; i < v.size(); i++) bytes += picture_bytes(v[i]);
    LOG("[gfx] save state: %zu rendered pictures (%llu KB) left out, %s", v.size() - from, (unsigned long long)(bytes >> 10), why);
}

void ss_save_surfaces(ss::Writer& w) {
    forget_color_copy();
    std::vector<Surface*> all, keep, unsampled;
    for (auto& [a, s] : R.surfaces)
        if (state_picture_shape(s.get()) && !replaced_by_cpu(s.get())) {
            take_cpu_writes(s.get());
            all.push_back(s.get());
            if (redrawn_every_frame(s.get()) || newer_view_exists(s.get())) continue;
            (s->sampledSinceWrite || written_lately(s.get(), kNewPictureFrames) ? keep : unsampled).push_back(s.get());
        }
    std::sort(unsampled.begin(), unsampled.end(), [](const Surface* a, const Surface* b) { return picture_bytes(a) < picture_bytes(b); });
    uint64_t total = 0;
    size_t fit = 0;
    while (fit < unsampled.size() && total + picture_bytes(unsampled[fit]) <= kUnsampledPicturesBudget) total += picture_bytes(unsampled[fit++]);
    log_left_out(unsampled, fit, "not sampled since drawn");
    keep.insert(keep.end(), unsampled.begin(), unsampled.begin() + fit);
    std::sort(keep.begin(), keep.end(), [](const Surface* a, const Surface* b) {
        if (a->lastSampledFrame != b->lastSampledFrame) return a->lastSampledFrame > b->lastSampledFrame;
        return picture_bytes(a) < picture_bytes(b);
    });
    std::vector<Surface*> over;
    total = 0;
    std::erase_if(keep, [&](Surface* s) {
        const bool fits = total + picture_bytes(s) <= kStatePicturesCap;
        if (fits) total += picture_bytes(s);
        else over.push_back(s);
        return !fits;
    });
    log_left_out(over, 0, "over the 32 MB limit");
    std::sort(keep.begin(), keep.end(), [](const Surface* a, const Surface* b) { return a->writeSeq < b->writeSeq; });
    std::vector<Readback> rbs(keep.size());
    uint32_t n = 0;
    for (size_t i = 0; i < keep.size(); i++)
        if (start_readback(keep[i], 0, keep[i]->width, keep[i]->height, rbs[i])) n++;
    if (n) wait_idle();
    w.u32(n);
    size_t start = w.b.size();
    w.b.reserve(start + total + (keep.size() * 10 + all.size() * 4 + 1) * 4);
    std::unordered_set<Surface*> saved;
    for (Readback& rb : rbs) {
        if (!rb.buf) continue;
        Surface* s = rb.s;
        for (uint32_t v : {s->addr, s->width, s->height, std::max(s->pitch, s->width), s->format, s->dim, s->tileMode, s->swizzle}) w.u32(v);
        w.u32(s->sampledSinceWrite);
        w.u32((uint32_t)rb.size);
        w.bytes(readback_texels(rb), rb.size);
        end_readback(rb);
        saved.insert(s);
    }
    LOG("[gfx] save state: %u rendered pictures (%zu KB)", n, (w.b.size() - start) >> 10);
    std::erase_if(all, [&](Surface* s) { return saved.count(s) != 0; });
    w.u32((uint32_t)all.size());
    for (Surface* s : all)
        for (uint32_t v : {s->addr, s->width, s->height, s->format}) w.u32(v);
}

static bool in_guest_memory(uint32_t addr, uint64_t size) {
    static const struct { uint32_t base, size; } regions[] = {
        {mem::kMem2Start, mem::kMem2End - mem::kMem2Start},
        {mem::kRuntimeStart, mem::kHostStart - mem::kRuntimeStart},
        {mem::kFgBucket, mem::kFgBucketSize},
        {mem::kMem1, mem::kMem1Size},
    };
    for (const auto& g : regions)
        if (addr >= g.base && (uint64_t)addr - g.base + size <= g.size) return true;
    return false;
}

static bool read_picture_header(ss::FileReader& r, SurfaceDesc& d, bool& sampled, uint32_t& size, bool& usable) {
    d.addr = r.u32();
    d.width = r.u32();
    d.height = r.u32();
    d.pitch = r.u32();
    d.format = r.u32();
    d.dim = r.u32();
    d.tileMode = r.u32();
    d.swizzle = r.u32();
    sampled = r.u32() != 0;
    size = r.u32();
    const FormatInfo f = format_info(d.format, false);
    usable = d.width != 0 && d.width <= 8192 && d.height != 0 && d.height <= 8192 && d.pitch >= d.width && d.pitch <= 8192 &&
             d.dim != (uint32_t)Latte::E_DIM::DIM_CUBEMAP && d.tileMode < 16 && plain_texels(f) &&
             size == (uint64_t)d.width * d.height * f.bytesPerBlock && in_guest_memory(d.addr, (uint64_t)d.pitch * d.height * f.bytesPerBlock);
    return r.ok && size <= r.left();
}

void ss_load_surfaces(ss::FileReader& r) {
    uint32_t n = r.u32();
    if (!r.ok) return;
    std::set<PictureKey> leftOut;
    {
        ss::FileReader q = r;
        SurfaceDesc d;
        bool sampled = false, usable = false;
        uint32_t size = 0, i = 0;
        for (; i < n && read_picture_header(q, d, sampled, size, usable); i++) q.bytes(nullptr, size);
        const uint32_t m = i == n ? q.u32() : 0;
        for (uint32_t j = 0; j < m && q.ok; j++) {
            uint32_t a = q.u32(), w = q.u32(), h = q.u32(), f = q.u32();
            if (q.ok) leftOut.insert({a, w, h, f});
        }
    }
    for (auto& [a, s] : R.surfaces) s->clearSeq = 0;
    for (auto& [a, s] : R.surfaces)
        if (state_picture_shape(s.get()) && !leftOut.count(picture_key(s.get()))) {
            s->gpuWritten = false;
            s->contentHash = 0;
        }
    next_write_seq();
    for (TexLookup& t : g_tex_lookups) t.used = false;
    std::vector<uint8_t> texels;
    uint32_t restored = 0, i = 0;
    for (; i < n; i++) {
        SurfaceDesc d;
        bool sampled = false, usable = false;
        uint32_t size = 0;
        if (!read_picture_header(r, d, sampled, size, usable)) break;
        if (!usable) {
            r.bytes(nullptr, size);
            continue;
        }
        texels.resize(size);
        if (!r.bytes(texels.data(), size)) break;
        Surface* s = find_or_create_surface(d, true);
        if (!s || s->slices != 1 || s->img.layers != 1 || !texels_readable(s)) continue;
        write_guest_texels(s, texels);
        mark_gpu_written(s);
        s->writeStreak = 1;
        s->lastSampledFrame = R.frame;
        s->sampledSinceWrite = sampled;
        if (s->tileMode == (uint32_t)Latte::E_HWTILEMODE::TM_LINEAR_ALIGNED) {
            const uint32_t bytes = s->fmt.bytesPerBlock, pitch = std::max(s->pitch, s->width);
            s->writtenBackSeq = s->writeSeq;
            s->guest.written(s->writeSeq, mem::ptr(s->addr), s->width * bytes, pitch * bytes, s->height);
        }
        restored++;
    }
    if (i < n) LOG("[gfx] save state: rendered picture %u of %u is damaged, the rest are left out", i + 1, n);
    LOG("[gfx] save state: %u of %u rendered pictures restored", restored, n);
}

}  // namespace gfx
