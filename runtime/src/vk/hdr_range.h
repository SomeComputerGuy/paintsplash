// Light above white: what the pictures and shaders of a window in HDR agree on
#pragma once
#include <string>

namespace gfx::hdr {
constexpr float kLight = 8;    // highest light the tone curve lets through
constexpr float kKept = 0.4f;  // generated pictures are kept display encoded, times this: up to 2.5, where kLight is 2.45

// every fragment shader of the generated pictures goes through it; `bright`: for a window in HDR they keep light above white
inline std::string with_light_range(const char* src, bool bright) {
    std::string text = src;
    if (const size_t line = text.find('\n'); line != std::string::npos)
        text.insert(line + 1, bright ? "#define TOP 16.0\n#define KEPT * " + std::to_string((int)(kKept * 1000 + 0.5f)) + ".0 / 1000.0\n" : "#define TOP 1.0\n#define KEPT\n");
    return text;
}
}  // namespace gfx::hdr
