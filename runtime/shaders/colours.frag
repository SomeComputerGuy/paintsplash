#version 450
#extension GL_GOOGLE_include_directive : require
// Graphics > Colours and sharpness, over the 3D picture before the game draws its counters and texts on it
// look: saturation, brightness, contrast, 1 / gamma, each 1 when neutral
// how.x: sharpening 0 to 1, how.y: 1 when the picture is linear light, how.z: the brightest light it may keep (1 is white)
layout(push_constant) uniform P { vec4 size; vec4 look; vec4 how; } pc;
layout(set = 0, binding = 0) uniform sampler2D tex;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 result;
#include "fsr.glsl"
#define FSR_RCAS_F 1
// sharpened as FSR asks for it: about as the eye sees it, and everything between 0 and 1
AF4 FsrRcasLoadF(ASU2 p) {
    vec4 c = max(texelFetch(tex, clamp(p, ivec2(0), textureSize(tex, 0) - 1), 0), 0.0);
    if (pc.how.y > 0.5) c.rgb = sqrt(c.rgb);
    if (pc.how.z > 1.0) c.rgb /= 1.0 + max(c.r, max(c.g, c.b));
    return c;
}
void FsrRcasInputF(inout AF1 r, inout AF1 g, inout AF1 b) {}
#include "../third_party/fsr1/ffx_fsr1.h"
vec3 encoded(vec3 c) { return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c)); }
vec3 decoded(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c)); }
vec3 coloured(vec3 c) {  // the same in kThen (reproj_shaders.h)
    c = max(c * pc.look.y, 0.0);
    if (pc.how.y > 0.5) c = encoded(c);
    c = (pow(c, vec3(pc.look.w)) - 0.5) * pc.look.z + 0.5;
    c = max(mix(vec3(dot(c, vec3(0.2126, 0.7152, 0.0722))), c, pc.look.x), 0.0);
    if (pc.how.y > 0.5) c = decoded(c);
    return min(c, pc.how.z);
}
void main() {
    ivec2 at = ivec2(gl_FragCoord.xy);
    result = texelFetch(tex, at, 0);
    if (pc.how.x > 0.0) {
        FsrRcasF(result.r, result.g, result.b, uvec2(at), uvec4(floatBitsToUint(pc.how.x), 0, 0, 0));
        if (pc.how.z > 1.0) result.rgb /= max(1.0 - max(result.r, max(result.g, result.b)), 1.0 / 64.0);
        if (pc.how.y > 0.5) result.rgb *= result.rgb;
    }
    if (pc.look != vec4(1.0)) result.rgb = coloured(result.rgb);
}
