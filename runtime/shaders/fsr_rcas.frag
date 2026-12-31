#version 450
#extension GL_GOOGLE_include_directive : require
// The second step of FSR 1: the enlarged picture sharpened
layout(push_constant) uniform P { vec4 size; vec4 look; vec4 how; } pc;
layout(set = 0, binding = 0) uniform sampler2D tex;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 result;
#include "fsr.glsl"
#define FSR_RCAS_F 1
AF4 FsrRcasLoadF(ASU2 p) { return texelFetch(tex, clamp(p, ivec2(0), textureSize(tex, 0) - 1), 0); }
void FsrRcasInputF(inout AF1 r, inout AF1 g, inout AF1 b) {}
#include "../third_party/fsr1/ffx_fsr1.h"
void main() {
    uvec4 con;
    FsrRcasCon(con, 0.25);
    result.a = 1.0;
    FsrRcasF(result.r, result.g, result.b, uvec2(gl_FragCoord.xy), con);
}
