// GX2 surface format mapping. Texel layouts follow Cemu's LatteTextureLoader decoders; the BC
// decoders follow the published BC1-BC5 (S3TC/RGTC) block layouts.
#include "vk_formats.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>

#include "../../third_party/paintsplash_vk/bc_reference.h"
#include "runtime.h"

namespace gfx {

static VkPhysicalDevice g_pd = VK_NULL_HANDLE;
static bool g_bcSupported = false;
static bool g_tegra = false;

void formats_init(VkPhysicalDevice pd) {
    g_pd = pd;
    VkPhysicalDeviceFeatures pf{};
    vkGetPhysicalDeviceFeatures(pd, &pf);
    g_bcSupported = pf.textureCompressionBC != VK_FALSE;
    VkPhysicalDeviceProperties pr{};
    vkGetPhysicalDeviceProperties(pd, &pr);
    g_tegra = pr.vendorID == 0x10DE && pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
}

static VkFormatFeatureFlags features(VkFormat f) {
    static std::unordered_map<int, VkFormatFeatureFlags> cache;
    static std::mutex m;
    std::lock_guard<std::mutex> lk(m);
    auto it = cache.find((int)f);
    if (it != cache.end()) return it->second;
    VkFormatProperties p{};
    vkGetPhysicalDeviceFormatProperties(g_pd, f, &p);
    cache[(int)f] = p.optimalTilingFeatures;
    return p.optimalTilingFeatures;
}
static bool sampleable(VkFormat f) { return (features(f) & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) != 0; }
static bool color_renderable(VkFormat f) { return (features(f) & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) != 0; }
static bool depth_renderable(VkFormat f) { return (features(f) & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0; }

static FormatInfo make(VkFormat p, uint32_t bpb, FormatInfo::Kind kind = FormatInfo::FLOAT, Convert cv = Convert::NONE,
                       uint32_t hostBpb = 0) {
    FormatInfo f;
    f.format = p;
    f.bytesPerBlock = bpb;
    f.hostBytesPerBlock = hostBpb ? hostBpb : bpb;
    f.convert = cv;
    f.kind = kind;
    return f;
}

static FormatInfo bc_format(VkFormat native, uint32_t bpb, Convert decode, VkFormat decoded, uint32_t decodedBpp) {
    FormatInfo f = make(native, bpb);
    f.compressed = true;
    static const bool forceDecode = [] {
        const char* e = getenv("PAINTSPLASH_VK_FORCE_BC_DECODE");
        return e != nullptr && strcmp(e, "0") != 0;
    }();
    constexpr VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                                            VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    if (g_bcSupported && (features(native) & needed) == needed && !forceDecode) {
        f.hostCompressed = true;
        return f;
    }
    f.format = decoded;
    f.convert = decode;
    f.hostBytesPerBlock = decodedBpp;
    return f;
}

// 16-bit normalized formats are optional on mobile GPUs: fall back to half floats
static FormatInfo norm16(VkFormat unorm, VkFormat snorm, VkFormat uint, VkFormat sint, VkFormat half, uint32_t bpb, bool isInt,
                         bool isSigned) {
    FormatInfo::Kind kind = isInt ? (isSigned ? FormatInfo::SINT : FormatInfo::UINT) : FormatInfo::FLOAT;
    if (isInt) return make(isSigned ? sint : uint, bpb, kind);
    VkFormat want = isSigned ? snorm : unorm;
    if (sampleable(want)) return make(want, bpb);
    return make(half, bpb, FormatInfo::FLOAT, isSigned ? Convert::SNORM16_F16 : Convert::UNORM16_F16);
}

static FormatInfo snorm8(VkFormat snorm, VkFormat half, uint32_t bpb) {
    constexpr VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT;
    if ((features(snorm) & needed) == needed) return make(snorm, bpb);
    return make(half, bpb, FormatInfo::FLOAT, Convert::SNORM8_F16, 2 * bpb);
}

static FormatInfo compute(uint32_t fmt, bool isDepth) {
    const uint32_t hw = fmt & 0x3F;
    bool isInt = fmt & 0x100, isSigned = fmt & 0x200, isSrgb = fmt & 0x400;
    if ((isInt || isSigned) &&
        (hw == 0x02 || hw == 0x08 || hw == 0x0A || hw == 0x0B || hw == 0x0C || hw == 0x1B || (isSigned && hw == 0x19))) {
        LOG("[vk] format %X: integer/signed packed form has no Vulkan equivalent; treating its texels as float", fmt);
        isInt = isSigned = false;
    }
    const auto kind = isInt ? (isSigned ? FormatInfo::SINT : FormatInfo::UINT) : FormatInfo::FLOAT;
    auto pick = [&](VkFormat unorm, VkFormat snorm, VkFormat uint, VkFormat sint) {
        if (isInt) return isSigned ? sint : uint;
        return isSigned ? snorm : unorm;
    };
    if (isDepth) {
        FormatInfo f;
        f.depth = true;
        switch (hw) {
        case 0x05: f.format = VK_FORMAT_D16_UNORM; f.bytesPerBlock = f.hostBytesPerBlock = 2; return f;
        case 0x0E:
            if (depth_renderable(VK_FORMAT_D32_SFLOAT)) {
                f.format = VK_FORMAT_D32_SFLOAT;
            } else {
                f.format = VK_FORMAT_X8_D24_UNORM_PACK32;
                f.convert = Convert::F32_D24PACK;
            }
            f.bytesPerBlock = f.hostBytesPerBlock = 4;
            return f;
        case 0x11: case 0x12: case 0x13: case 0x14: {
            const bool d32 = depth_renderable(VK_FORMAT_D32_SFLOAT_S8_UINT) && !(g_tegra && depth_renderable(VK_FORMAT_D24_UNORM_S8_UINT));
            f.format = d32 ? VK_FORMAT_D32_SFLOAT_S8_UINT : VK_FORMAT_D24_UNORM_S8_UINT;
            f.stencil = true;
            f.convert = d32 ? Convert::D24S8 : Convert::NONE;
            f.bytesPerBlock = 4;
            f.hostBytesPerBlock = d32 ? 8 : 4;
            return f;
        }
        case 0x1C: {
            const bool d32 = depth_renderable(VK_FORMAT_D32_SFLOAT_S8_UINT);
            f.format = d32 ? VK_FORMAT_D32_SFLOAT_S8_UINT : VK_FORMAT_D24_UNORM_S8_UINT;
            f.stencil = true;
            f.convert = d32 ? Convert::NONE : Convert::F32S8_D24PACK;
            f.bytesPerBlock = 8;
            f.hostBytesPerBlock = d32 ? 8 : 4;
            return f;
        }
        default:
            break;
        }
    }
    FormatInfo f;
    switch (hw) {
    case 0x01:
        f = isSigned && !isInt ? snorm8(VK_FORMAT_R8_SNORM, VK_FORMAT_R16_SFLOAT, 1)
                               : make(pick(VK_FORMAT_R8_UNORM, VK_FORMAT_R8_SNORM, VK_FORMAT_R8_UINT, VK_FORMAT_R8_SINT), 1, kind);
        break;
    case 0x02: f = make(VK_FORMAT_R8G8_UNORM, 1, kind, Convert::RG4, 2); break;
    case 0x05:
        f = norm16(VK_FORMAT_R16_UNORM, VK_FORMAT_R16_SNORM, VK_FORMAT_R16_UINT, VK_FORMAT_R16_SINT, VK_FORMAT_R16_SFLOAT, 2, isInt,
                   isSigned);
        break;
    case 0x06: f = make(VK_FORMAT_R16_SFLOAT, 2); break;
    case 0x07:
        f = isSigned && !isInt ? snorm8(VK_FORMAT_R8G8_SNORM, VK_FORMAT_R16G16_SFLOAT, 2)
                               : make(pick(VK_FORMAT_R8G8_UNORM, VK_FORMAT_R8G8_SNORM, VK_FORMAT_R8G8_UINT, VK_FORMAT_R8G8_SINT), 2, kind);
        break;
    case 0x08: f = make(VK_FORMAT_R8G8B8A8_UNORM, 2, kind, Convert::RGB565, 4); break;
    case 0x0A: f = make(VK_FORMAT_R8G8B8A8_UNORM, 2, kind, Convert::RGBA5551, 4); break;
    case 0x0B: f = make(VK_FORMAT_R8G8B8A8_UNORM, 2, kind, Convert::RGBA4, 4); break;
    case 0x0C: f = make(VK_FORMAT_R8G8B8A8_UNORM, 2, kind, Convert::ABGR1555, 4); break;
    case 0x0D: f = make(isSigned ? VK_FORMAT_R32_SINT : VK_FORMAT_R32_UINT, 4, isSigned ? FormatInfo::SINT : FormatInfo::UINT); break;
    case 0x0E: f = make(VK_FORMAT_R32_SFLOAT, 4); break;
    case 0x0F:
        f = norm16(VK_FORMAT_R16G16_UNORM, VK_FORMAT_R16G16_SNORM, VK_FORMAT_R16G16_UINT, VK_FORMAT_R16G16_SINT,
                   VK_FORMAT_R16G16_SFLOAT, 4, isInt, isSigned);
        break;
    case 0x10: f = make(VK_FORMAT_R16G16_SFLOAT, 4); break;
    case 0x16: case 0x15: f = make(VK_FORMAT_B10G11R11_UFLOAT_PACK32, 4); break;
    case 0x19: f = make(isInt ? VK_FORMAT_A2B10G10R10_UINT_PACK32 : VK_FORMAT_A2B10G10R10_UNORM_PACK32, 4, kind); break;
    case 0x1A:
        if (isSigned && !isInt && !isSrgb) f = snorm8(VK_FORMAT_R8G8B8A8_SNORM, VK_FORMAT_R16G16B16A16_SFLOAT, 4);
        else
            f = make(isSrgb ? VK_FORMAT_R8G8B8A8_SRGB
                            : pick(VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SNORM, VK_FORMAT_R8G8B8A8_UINT, VK_FORMAT_R8G8B8A8_SINT),
                     4, kind);
        break;
    case 0x1B: f = make(VK_FORMAT_A2B10G10R10_UNORM_PACK32, 4, kind); break;
    case 0x1D: f = make(isSigned ? VK_FORMAT_R32G32_SINT : VK_FORMAT_R32G32_UINT, 8, isSigned ? FormatInfo::SINT : FormatInfo::UINT); break;
    case 0x1E: f = make(VK_FORMAT_R32G32_SFLOAT, 8); break;
    case 0x1F:
        f = norm16(VK_FORMAT_R16G16B16A16_UNORM, VK_FORMAT_R16G16B16A16_SNORM, VK_FORMAT_R16G16B16A16_UINT,
                   VK_FORMAT_R16G16B16A16_SINT, VK_FORMAT_R16G16B16A16_SFLOAT, 8, isInt, isSigned);
        break;
    case 0x20: f = make(VK_FORMAT_R16G16B16A16_SFLOAT, 8); break;
    case 0x22:
        f = make(isSigned ? VK_FORMAT_R32G32B32A32_SINT : VK_FORMAT_R32G32B32A32_UINT, 16, isSigned ? FormatInfo::SINT : FormatInfo::UINT);
        break;
    case 0x23: f = make(VK_FORMAT_R32G32B32A32_SFLOAT, 16); break;
    case 0x31:
        f = bc_format(isSrgb ? VK_FORMAT_BC1_RGBA_SRGB_BLOCK : VK_FORMAT_BC1_RGBA_UNORM_BLOCK, 8, Convert::BC1,
               isSrgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM, 4);
        break;
    case 0x32:
        f = bc_format(isSrgb ? VK_FORMAT_BC2_SRGB_BLOCK : VK_FORMAT_BC2_UNORM_BLOCK, 16, Convert::BC2,
               isSrgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM, 4);
        break;
    case 0x33:
        f = bc_format(isSrgb ? VK_FORMAT_BC3_SRGB_BLOCK : VK_FORMAT_BC3_UNORM_BLOCK, 16, Convert::BC3,
               isSrgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM, 4);
        break;
    case 0x34:
        f = isSigned ? bc_format(VK_FORMAT_BC4_SNORM_BLOCK, 8, Convert::BC4S, VK_FORMAT_R8_SNORM, 1)
                     : bc_format(VK_FORMAT_BC4_UNORM_BLOCK, 8, Convert::BC4U, VK_FORMAT_R8_UNORM, 1);
        break;
    case 0x35:
        f = isSigned ? bc_format(VK_FORMAT_BC5_SNORM_BLOCK, 16, Convert::BC5S, VK_FORMAT_R8G8_SNORM, 2)
                     : bc_format(VK_FORMAT_BC5_UNORM_BLOCK, 16, Convert::BC5U, VK_FORMAT_R8G8_UNORM, 2);
        break;
    // depth formats sampled as color textures
    case 0x11: case 0x12: case 0x13: case 0x14: f = make(VK_FORMAT_R32_SFLOAT, 4, FormatInfo::FLOAT, Convert::D24_R32F, 4); break;
    default:
        LOG("[vk] format %X has no mapping; falling back to RGBA8", fmt);
        f = make(VK_FORMAT_R8G8B8A8_UNORM, 4);
        break;
    }
    return f;
}

FormatInfo format_info(uint32_t fmt, bool isDepth) {
    static std::unordered_map<uint32_t, FormatInfo> cache;
    static std::mutex m;
    uint32_t key = (fmt & 0xFFFF) | (isDepth ? 0x80000000u : 0);
    {
        std::lock_guard<std::mutex> lk(m);
        auto it = cache.find(key);
        if (it != cache.end()) return it->second;
    }
    FormatInfo f = compute(fmt, isDepth);
    f.renderable = f.depth ? depth_renderable(f.format) : (!f.hostCompressed && color_renderable(f.format));
    if (!sampleable(f.format) && !f.depth)
        LOG("[vk] format %X maps to VkFormat %d, which this device cannot sample", fmt, (int)f.format);
    std::lock_guard<std::mutex> lk(m);
    cache[key] = f;
    return f;
}

FormatInfo comparison_format_info(uint32_t fmt) {
    if (fmt == 0x1A) {
        const bool d32 = depth_renderable(VK_FORMAT_D32_SFLOAT);
        FormatInfo f = d32 ? make(VK_FORMAT_D32_SFLOAT, 4, FormatInfo::FLOAT, Convert::RGBA8_DEPTH)
                           : make(VK_FORMAT_X8_D24_UNORM_PACK32, 4, FormatInfo::FLOAT, Convert::RGBA8_DEPTH24);
        f.depth = true;
        f.renderable = depth_renderable(f.format);
        return f;
    }
    FormatInfo f = format_info(fmt, true);
    if (f.depth) return f;
    return FormatInfo{};
}


VkFormat vertex_format_raw(uint32_t hw) {
    // Latte E_HWFMT values (see Cafe/HW/Latte/ISA/LatteReg.h); data stays big-endian, the shader swaps
    switch (hw) {
    case 0x01: return VK_FORMAT_R8_UINT;                   // 8
    case 0x02: return VK_FORMAT_R8G8_UINT;                 // 4_4 (unused)
    case 0x05: case 0x06: return VK_FORMAT_R16_UINT;       // 16, 16_FLOAT
    case 0x07: return VK_FORMAT_R8G8_UINT;                 // 8_8
    case 0x0D: case 0x0E: return VK_FORMAT_R32_UINT;       // 32, 32_FLOAT
    case 0x0F: case 0x10: return VK_FORMAT_R16G16_UINT;    // 16_16, 16_16_FLOAT
    case 0x19: case 0x1B: return VK_FORMAT_R32_UINT;       // 10_10_10_2, 2_10_10_10
    case 0x1A: return VK_FORMAT_R8G8B8A8_UINT;             // 8_8_8_8
    case 0x1D: case 0x1E: return VK_FORMAT_R32G32_UINT;    // 32_32, 32_32_FLOAT
    case 0x1F: case 0x20: return VK_FORMAT_R16G16B16A16_UINT;  // 16_16_16_16(_FLOAT)
    case 0x22: case 0x23: return VK_FORMAT_R32G32B32A32_UINT;  // 32_32_32_32(_FLOAT)
    case 0x2C: return VK_FORMAT_R8G8B8_UINT;               // 8_8_8 (rare)
    case 0x2D: case 0x2E: return VK_FORMAT_R16G16B16_UINT; // 16_16_16(_FLOAT)
    case 0x2F: case 0x30: return VK_FORMAT_R32G32B32_UINT; // 32_32_32(_FLOAT)
    default: return VK_FORMAT_UNDEFINED;
    }
}

static bool vertex_supported(VkFormat f) {
    VkFormatProperties p{};
    vkGetPhysicalDeviceFormatProperties(g_pd, f, &p);
    return (p.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT) != 0;
}

uint32_t vertex_format_split_mask() {
    static const uint32_t mask = [] {
        const char* e = getenv("PAINTSPLASH_VK_VERTEX_FALLBACK");
        const bool force = e && strcmp(e, "1") == 0;
        uint32_t m = 0;
        const VkFormat raws[3] = {VK_FORMAT_R8G8B8_UINT, VK_FORMAT_R16G16B16_UINT, VK_FORMAT_R32G32B32_UINT};
        for (VkFormat raw : raws)
            if ((!vertex_supported(raw) || force) && vertex_supported(split_vertex_format(raw)) && vertex_supported(vertex_tail_format(raw))) m |= vertex_split_bit(raw);
        if (m) LOG("[vk] vertex formats split RG+B (mask %u)", m);
        return m;
    }();
    return mask;
}

bool vertex_format_splits(VkFormat rawFormat) { return (vertex_format_split_mask() & vertex_split_bit(rawFormat)) != 0; }

VkFormat vertex_format(uint32_t hw) {
    VkFormat f = vertex_format_raw(hw);
    if (f == VK_FORMAT_UNDEFINED) return f;
    if (vertex_format_splits(f)) return split_vertex_format(f);
    if (vertex_supported(f)) return f;
    if (f == VK_FORMAT_R8G8B8_UINT) return VK_FORMAT_R8G8B8A8_UINT;
    if (f == VK_FORMAT_R16G16B16_UINT) return VK_FORMAT_R16G16B16A16_UINT;
    return f;
}

// ---------------------------------------------------------------- texel conversion
static inline uint8_t ex5(uint32_t v) { return (uint8_t)((v << 3) | (v >> 2)); }
static inline uint8_t ex6(uint32_t v) { return (uint8_t)((v << 2) | (v >> 4)); }
static inline uint8_t ex4(uint32_t v) { return (uint8_t)((v << 4) | v); }

static uint16_t f32_to_f16(float f) {
    uint32_t x;
    memcpy(&x, &f, 4);
    uint32_t sign = (x >> 16) & 0x8000;
    int32_t e = (int32_t)((x >> 23) & 0xFF) - 127 + 15;
    uint32_t m = x & 0x7FFFFF;
    if (e <= 0) {  // subnormal or zero
        if (e < -10) return (uint16_t)sign;
        m = (m | 0x800000) >> (1 - e);
        return (uint16_t)(sign | ((m + 0x1000) >> 13));
    }
    if (e >= 31) return (uint16_t)(sign | 0x7C00);
    uint32_t h = sign | ((uint32_t)e << 10) | (m >> 13);
    if (m & 0x1000) h++;  // round to nearest
    return (uint16_t)h;
}

static float f16_to_f32(uint16_t h) {
    const int e = (h >> 10) & 31, m = h & 1023;
    const float v = e == 31 ? (m ? 0.0f : 2.0f) : std::ldexp((float)(e ? m + 1024 : m), (e ? e : 1) - 25);
    return h & 0x8000 ? -v : v;
}

bool restorable(Convert c) { return c == Convert::RGBA8_FLOAT11 || c == Convert::UNORM16_F16 || c == Convert::SNORM8_F16 || c == Convert::SNORM16_F16; }

uint32_t convert_count(const FormatInfo& f, uint32_t texels) {
    if (f.convert == Convert::SNORM8_F16) return texels * f.bytesPerBlock;
    return restorable(f.convert) && f.convert != Convert::RGBA8_FLOAT11 ? texels * f.bytesPerBlock / 2 : texels;
}

static float small_float(uint32_t v, int mantissa) {
    const int e = v >> mantissa, m = v & ((1 << mantissa) - 1), one = 1 << mantissa;
    return std::ldexp((float)(e ? m + one : m), (e ? e : 1) - 15 - mantissa);
}
static uint32_t to_small_float(uint8_t v, int mantissa) {
    if (!v) return 0;
    int e;
    const float m = std::frexp(v / 255.0f, &e);
    const int one = 1 << mantissa;
    return (uint32_t)((e + 13) * one + (int)std::lround(m * 2 * one));
}

void restore_row(Convert c, const uint8_t* src, uint8_t* dst, uint32_t n) {
    if (c == Convert::RGBA8_FLOAT11) {
        for (uint32_t i = 0; i < n; i++) {
            uint32_t v;
            memcpy(&v, src + 4 * i, 4);
            const float rgb[3] = {small_float(v & 0x7FF, 6), small_float(v >> 11 & 0x7FF, 6), small_float(v >> 22, 5)};
            for (int k = 0; k < 3; k++) dst[4 * i + k] = (uint8_t)std::lround(std::clamp(rgb[k], 0.0f, 1.0f) * 255);
            dst[4 * i + 3] = 255;
        }
        return;
    }
    const float low = c == Convert::UNORM16_F16 ? 0.0f : -1.0f;
    const float scale = c == Convert::UNORM16_F16 ? 65535.0f : c == Convert::SNORM16_F16 ? 32767.0f : 127.0f;
    for (uint32_t i = 0; i < n; i++) {
        const int v = (int)std::lround(std::clamp(f16_to_f32(((const uint16_t*)src)[i]), low, 1.0f) * scale);
        if (c == Convert::SNORM8_F16) dst[i] = (uint8_t)v;
        else ((uint16_t*)dst)[i] = (uint16_t)v;
    }
}

// BC4 channel block -> 16 values (signed: values are int8 stored as uint8)
static void decode_bc4(const uint8_t* b, uint8_t out[16], bool isSigned) {
    const auto v = bc::channel_palette(b, isSigned);
    uint64_t idx = 0;
    for (int i = 0; i < 6; i++) idx |= (uint64_t)b[2 + i] << (8 * i);
    for (int i = 0; i < 16; i++) out[i] = (uint8_t)v[(idx >> (3 * i)) & 7];
}

static uint32_t pack_depth24(float d) {
    if (!std::isfinite(d)) return 0;
    return d >= 1.0f ? 0xFFFFFFu : uint32_t(std::clamp(d, 0.0f, 1.0f) * 16777215.0f);
}

void convert_row(Convert c, const uint8_t* src, uint8_t* dst, uint32_t n, uint32_t dstPitch) {
    switch (c) {
    case Convert::NONE: break;
    case Convert::RGBA8_FLOAT11:
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t v = to_small_float(src[4 * i], 6) | to_small_float(src[4 * i + 1], 6) << 11 | to_small_float(src[4 * i + 2], 5) << 22;
            memcpy(dst + 4 * i, &v, 4);
        }
        break;
    case Convert::RGB565:
        for (uint32_t i = 0; i < n; i++) {
            uint16_t v = ((const uint16_t*)src)[i];
            dst[4 * i + 0] = ex5(v & 0x1F);
            dst[4 * i + 1] = ex6((v >> 5) & 0x3F);
            dst[4 * i + 2] = ex5((v >> 11) & 0x1F);
            dst[4 * i + 3] = 255;
        }
        break;
    case Convert::RGBA5551:
        for (uint32_t i = 0; i < n; i++) {
            uint16_t v = ((const uint16_t*)src)[i];
            dst[4 * i + 0] = ex5(v & 0x1F);
            dst[4 * i + 1] = ex5((v >> 5) & 0x1F);
            dst[4 * i + 2] = ex5((v >> 10) & 0x1F);
            dst[4 * i + 3] = (v >> 15) ? 255 : 0;
        }
        break;
    case Convert::ABGR1555:
        for (uint32_t i = 0; i < n; i++) {
            uint16_t v = ((const uint16_t*)src)[i];
            dst[4 * i + 0] = ex5((v >> 11) & 0x1F);
            dst[4 * i + 1] = ex5((v >> 6) & 0x1F);
            dst[4 * i + 2] = ex5((v >> 1) & 0x1F);
            dst[4 * i + 3] = (v & 1) ? 255 : 0;
        }
        break;
    case Convert::RGBA4:
        for (uint32_t i = 0; i < n; i++) {
            uint16_t v = ((const uint16_t*)src)[i];
            dst[4 * i + 0] = ex4(v & 0xF);
            dst[4 * i + 1] = ex4((v >> 4) & 0xF);
            dst[4 * i + 2] = ex4((v >> 8) & 0xF);
            dst[4 * i + 3] = ex4((v >> 12) & 0xF);
        }
        break;
    case Convert::RG4:
        for (uint32_t i = 0; i < n; i++) {
            uint8_t v = src[i];
            dst[2 * i + 0] = ex4(v >> 4);
            dst[2 * i + 1] = ex4(v & 0xF);
        }
        break;
    case Convert::D24_R32F:
        for (uint32_t i = 0; i < n; i++) {
            uint32_t v = ((const uint32_t*)src)[i];
            float d = (float)(v & 0xFFFFFF) / 16777215.0f;
            memcpy(dst + 4 * i, &d, 4);
        }
        break;
    case Convert::UNORM16_F16:
        // n counts 16-bit components here (the caller passes texels * components)
        for (uint32_t i = 0; i < n; i++) {
            uint16_t v = ((const uint16_t*)src)[i];
            ((uint16_t*)dst)[i] = f32_to_f16(v / 65535.0f);
        }
        break;
    case Convert::SNORM8_F16:
        for (uint32_t i = 0; i < n; i++) ((uint16_t*)dst)[i] = f32_to_f16(std::max((int8_t)src[i] / 127.0f, -1.0f));
        break;
    case Convert::SNORM16_F16:
        for (uint32_t i = 0; i < n; i++) {
            int16_t v = ((const int16_t*)src)[i];
            ((uint16_t*)dst)[i] = f32_to_f16(std::max(v / 32767.0f, -1.0f));
        }
        break;
    case Convert::RGBA8_DEPTH:
        for (uint32_t i = 0; i < n; i++) {
            float depth = float(src[4 * i]) / 255.0f;
            memcpy(dst + 4 * i, &depth, sizeof depth);
        }
        break;
    case Convert::RGBA8_DEPTH24:
        for (uint32_t i = 0; i < n; i++) {
            uint32_t p = pack_depth24(float(src[4 * i]) / 255.0f);
            memcpy(dst + 4 * i, &p, sizeof p);
        }
        break;
    case Convert::D24S8:
        for (uint32_t i = 0; i < n; i++) {
            uint32_t v;
            memcpy(&v, src + 4 * i, sizeof v);
            float d = (float)(v & 0xFFFFFF) / 16777215.0f;
            memcpy(dst + 8 * i, &d, 4);
            dst[8 * i + 4] = (uint8_t)(v >> 24);
            dst[8 * i + 5] = dst[8 * i + 6] = dst[8 * i + 7] = 0;
        }
        break;
    case Convert::F32S8_D24PACK:
        for (uint32_t i = 0; i < n; i++) {
            float d;
            memcpy(&d, src + 8 * i, 4);
            uint32_t p = pack_depth24(d) | ((uint32_t)src[8 * i + 4] << 24);
            memcpy(dst + 4 * i, &p, 4);
        }
        break;
    case Convert::F32_D24PACK:
        for (uint32_t i = 0; i < n; i++) {
            float d;
            memcpy(&d, src + 4 * i, 4);
            uint32_t p = pack_depth24(d);
            memcpy(dst + 4 * i, &p, 4);
        }
        break;
    case Convert::BC1: case Convert::BC2: case Convert::BC3: {
        const uint32_t bs = c == Convert::BC1 ? 8 : 16;
        const unsigned type = c == Convert::BC1 ? 1 : c == Convert::BC2 ? 2 : 3;
        for (uint32_t bi = 0; bi < n; bi++) {
            const uint8_t* b = src + bi * bs;
            uint8_t px[16][4];
            bc::decode_block(b, type, false, px[0]);
            for (int y = 0; y < 4; y++) memcpy(dst + y * dstPitch + bi * 16, px[y * 4], 16);
        }
        break;
    }
    case Convert::BC4U: case Convert::BC4S:
        for (uint32_t bi = 0; bi < n; bi++) {
            uint8_t v[16];
            decode_bc4(src + bi * 8, v, c == Convert::BC4S);
            for (int y = 0; y < 4; y++) memcpy(dst + y * dstPitch + bi * 4, v + y * 4, 4);
        }
        break;
    case Convert::BC5U: case Convert::BC5S:
        for (uint32_t bi = 0; bi < n; bi++) {
            uint8_t r[16], g[16];
            decode_bc4(src + bi * 16, r, c == Convert::BC5S);
            decode_bc4(src + bi * 16 + 8, g, c == Convert::BC5S);
            for (int y = 0; y < 4; y++)
                for (int x = 0; x < 4; x++) {
                    dst[y * dstPitch + (bi * 4 + x) * 2] = r[y * 4 + x];
                    dst[y * dstPitch + (bi * 4 + x) * 2 + 1] = g[y * 4 + x];
                }
        }
        break;
    }
}

}  // namespace gfx
