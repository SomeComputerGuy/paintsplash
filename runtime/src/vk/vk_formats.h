// GX2 surface formats -> Vulkan formats, and texel conversion for formats the device can't use
// directly (mobile GPUs typically lack BC compression and some 16-bit normalized formats).
#pragma once
#include <volk.h>  // Vulkan through function pointers (no prototypes; see create_device)

#include <cstdint>
#include <regex>
#include <string>

namespace gfx {

enum class Convert : uint8_t {
    NONE,        // copy texels as stored
    RGB565,      // Latte 5_6_5 -> RGBA8
    RGBA5551,    // Latte 1_5_5_5 (R in low bits) -> RGBA8
    ABGR1555,    // Latte 5_5_5_1 -> RGBA8
    RGBA4,       // Latte 4_4_4_4 -> RGBA8
    RG4,         // Latte 4_4 -> RG8
    D24_R32F,    // 24-bit depth sampled as a color texture -> R32 float
    UNORM16_F16, // 16-bit normalized -> half float (device lacks the 16-bit normalized format)
    SNORM8_F16,
    SNORM16_F16,
    RGBA8_DEPTH,
    D24S8,
    F32S8_D24PACK,
    F32_D24PACK,
    BC1, BC2, BC3, BC4U, BC4S, BC5U, BC5S,  // block compressed -> decoded texels (device lacks BC)
};

struct FormatInfo {
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t bytesPerBlock = 0;      // guest (source) bytes per texel or per 4x4 block
    uint32_t hostBytesPerBlock = 0;  // host bytes per texel (or per 4x4 block if hostCompressed)
    bool compressed = false;         // guest data is in 4x4 blocks
    bool hostCompressed = false;     // host image is block compressed too
    bool depth = false;
    bool stencil = false;
    bool renderable = false;         // usable as a color/depth attachment on this device
    Convert convert = Convert::NONE;
    enum Kind : uint8_t { FLOAT, UINT, SINT } kind = FLOAT;  // shader-visible data type
};

// probe the device's format support once, before the first format_info call
void formats_init(VkPhysicalDevice pd);
// isDepth: the surface is used as a depth buffer (selects depth formats)
FormatInfo format_info(uint32_t gx2Format, bool isDepth);
FormatInfo comparison_format_info(uint32_t gx2Format);
bool bounded_color_format(VkFormat format);
// uint vertex format for a Latte vertex fetch format (the shader byte-swaps and decodes)
VkFormat vertex_format_raw(uint32_t hwFormat);
VkFormat vertex_format(uint32_t hwFormat);
uint32_t vertex_format_split_mask();
bool vertex_format_splits(VkFormat rawFormat);

inline VkFormat split_vertex_format(VkFormat format) {
    return format == VK_FORMAT_R8G8B8_UINT ? VK_FORMAT_R8G8_UINT : format == VK_FORMAT_R16G16B16_UINT ? VK_FORMAT_R16G16_UINT :
           format == VK_FORMAT_R32G32B32_UINT ? VK_FORMAT_R32G32_UINT : format;
}
inline VkFormat vertex_tail_format(VkFormat format) {
    return format == VK_FORMAT_R8G8B8_UINT ? VK_FORMAT_R8_UINT : format == VK_FORMAT_R16G16B16_UINT ? VK_FORMAT_R16_UINT :
           format == VK_FORMAT_R32G32B32_UINT ? VK_FORMAT_R32_UINT : VK_FORMAT_UNDEFINED;
}
inline uint32_t vertex_tail_offset(VkFormat format) {
    return format == VK_FORMAT_R8G8B8_UINT ? 2u : format == VK_FORMAT_R16G16B16_UINT ? 4u : format == VK_FORMAT_R32G32B32_UINT ? 8u : 0u;
}
inline uint32_t vertex_split_bit(VkFormat format) {
    return format == VK_FORMAT_R8G8B8_UINT ? 1u : format == VK_FORMAT_R16G16B16_UINT ? 2u : format == VK_FORMAT_R32G32B32_UINT ? 4u : 0u;
}
inline bool rewrite_vertex_split(std::string& source, const char* name, int location, uint32_t tailLocation) {
    std::string decl = "ATTR_LAYOUT(" + std::to_string(location) + ") in uvec4 " + name + ";";
    size_t pos = source.find(decl);
    std::string head = "ATTR_LAYOUT(" + std::to_string(location) + ") in uvec4 " + name + "Head;";
    if (pos == std::string::npos) {
        decl = std::string("in uvec4 ") + name + ";";
        pos = source.find(decl);
        head = std::string("in uvec4 ") + name + "Head;";
        if (pos == std::string::npos) {
            const std::string loc = std::to_string(location);
            const std::regex input("(?:layout\\s*\\(\\s*location\\s*=\\s*" + loc + "\\s*\\)|ATTR_LAYOUT\\(\\s*" + loc +
                "\\s*\\))\\s*(in\\s+uvec4\\s+([A-Za-z_][A-Za-z_0-9]*)\\s*;)");
            std::smatch match;
            if (!std::regex_search(source, match, input)) return false;
            const std::string iname = match.str(2);
            if (iname == std::string(name) + "Head") return false;
            source.replace(match.position(1), match.str(1).size(),
                "in uvec4 " + iname + "Head;\nlayout(location = " + std::to_string(tailLocation) + ") in uint " + iname +
                    "Tail;\n#define " + iname + " uvec4(" + iname + "Head.xy, " + iname + "Tail, 1u)\n");
            return true;
        }
    }
    std::string repl = head + "\nlayout(location = " + std::to_string(tailLocation) + ") in uint " + name + "Tail;\n#define " + name +
                       " uvec4(" + name + "Head.xy, " + name + "Tail, 1u)\n";
    source.replace(pos, decl.size(), repl);
    return true;
}

struct VertexWord {
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t offset = 0, first = 0;
};
inline VertexWord vertex_word(VkFormat raw, uint32_t offset) {
    const uint32_t at = offset & 3, base = offset & ~3u;
    if (at && (raw == VK_FORMAT_R8_UINT || (raw == VK_FORMAT_R8G8_UINT && at <= 2))) return {VK_FORMAT_R8G8B8A8_UINT, base, at};
    if (at == 2 && raw == VK_FORMAT_R16_UINT) return {VK_FORMAT_R16G16_UINT, base, 1};
    return {};
}
inline bool rewrite_vertex_word(std::string& source, const std::string& name, uint32_t first) {
    static const char* const from[4] = {"xyzw", "yzwx", "zwxy", "wxyz"};
    const std::string decl = "in uvec4 " + name + ";";
    const size_t pos = source.find(decl);
    if (pos == std::string::npos) return false;
    source.replace(pos, decl.size(), "in uvec4 " + name + "Word;\n#define " + name + " " + name + "Word." + from[first & 3]);
    return true;
}

// convert one row of `count` texels (or blocks, for compressed guest data) from guest layout to
// host layout. For decoded BC formats `dst` receives 4 texel rows: `dstPitch` bytes apart.
void convert_row(Convert c, const uint8_t* src, uint8_t* dst, uint32_t count, uint32_t dstPitch = 0);
bool restorable(Convert c);
uint32_t convert_count(const FormatInfo& f, uint32_t texels);
void restore_row(Convert c, const uint8_t* src, uint8_t* dst, uint32_t count);
inline bool is_bc_decode(Convert c) { return c >= Convert::BC1; }

}  // namespace gfx
