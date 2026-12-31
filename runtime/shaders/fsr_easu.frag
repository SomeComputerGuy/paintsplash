#version 450
#extension GL_GOOGLE_include_directive : require
// The first step of FSR 1: the picture enlarged. The result is display encoded, times how.z.
// size: of the picture and of the larger one; how.y: 1 when the picture is linear light, how.x: its brightest light
layout(push_constant) uniform P { vec4 size; vec4 look; vec4 how; } pc;
layout(set = 0, binding = 0) uniform sampler2D tex;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 result;
#include "fsr.glsl"
#define FSR_EASU_F 1
AF4 seen(AF4 c) { return pc.how.y > 0.5 ? sqrt(clamp(c, 0.0, pc.how.x)) : c; }
AF4 FsrEasuRF(AF2 p) { return seen(textureGather(tex, p, 0)); }
AF4 FsrEasuGF(AF2 p) { return seen(textureGather(tex, p, 1)); }
AF4 FsrEasuBF(AF2 p) { return seen(textureGather(tex, p, 2)); }
#include "../third_party/fsr1/ffx_fsr1.h"
vec3 encoded(vec3 c) { return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c)); }
void main() {
    uvec4 a, b, c, d;
    FsrEasuCon(a, b, c, d, pc.size.x, pc.size.y, pc.size.x, pc.size.y, pc.size.z, pc.size.w);
    vec3 to;
    FsrEasuF(to, uvec2(gl_FragCoord.xy), a, b, c, d);
    result = vec4((pc.how.y > 0.5 ? encoded(to * to) : to) * pc.how.z, 1.0);
}
