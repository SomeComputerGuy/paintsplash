// Grid of the half-size light buffer (the original project's 15035dcc). Scenes with point lights
// (torches) are lit into a 640x360 buffer next to a 640x360 copy of the depth, and every lit material
// reads the light back with a depth-aware upsample: from a uniform (2w, 2h, 1/2w, 1/2h), the screen's
// size for a w x h buffer, it puts the pixel on the buffer's grid, gathers the four depths around it
// and nudges one bilinear read of the light towards the texels whose depth matches its own. On upscaled
// buffers the gather returns texels a fraction of a grid cell apart while the grid stays the console's,
// so the light along silhouettes (a torch against the wall it lights) came out in console-sized blocks.
// For the units a shader gathers from, the renderer scales that uniform to the buffer's real size, so
// the grid is the upscaled buffer's texels (scale_gather_grid).
#pragma once
#include <cstdint>
#include <cstring>
#include <string>

namespace vk_area_sample {

// The texture units a decompiled pixel shader (Vulkan GLSL) gathers from (bit n = unit n).
inline uint32_t gathered_units(const char* src) {
    if (!src || !strstr(src, "textureGather(")) return 0;
    uint32_t units = 0;
    for (uint32_t unit = 0; unit < 32; unit++) {
        const std::string n = "textureGather(textureUnitPS" + std::to_string(unit) + ",";
        if (strstr(src, n.c_str())) units |= 1u << unit;
    }
    return units;
}

// The half-size light buffer's grid (see above): scales each vec4 of `uniforms` (count vec4s) that is
// (2w, 2h, 1/2w, 1/2h) for a gathered texture of guest size w x h to the texture's sx/sy texels per
// guest texel. Returns the number of vec4s scaled.
inline int scale_gather_grid(float* uniforms, size_t count, uint32_t w, uint32_t h, float sx, float sy) {
    if (!uniforms || !w || !h || (sx == 1.0f && sy == 1.0f)) return 0;
    const float gw = 2.0f * float(w), gh = 2.0f * float(h);
    int scaled = 0;
    for (size_t i = 0; i < count; i++) {
        float* v = uniforms + i * 4;
        if (v[0] != gw || v[1] != gh || v[2] * gw < 0.9999f || v[2] * gw > 1.0001f || v[3] * gh < 0.9999f ||
            v[3] * gh > 1.0001f)
            continue;
        v[0] *= sx; v[1] *= sy; v[2] /= sx; v[3] /= sy;
        scaled++;
    }
    return scaled;
}

}  // namespace vk_area_sample
