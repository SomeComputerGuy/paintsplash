// What SMAA.hlsl (runtime/third_party/smaa, unchanged) needs to know: its macros for GLSL 4, the size of the picture, the preset
layout(push_constant) uniform P { vec4 size; vec4 look; vec4 how; } pc;  // size: 1 / width, 1 / height, width, height
#define SMAA_RT_METRICS pc.size
#define SMAA_PRESET_HIGH
#define SMAA_CUSTOM_SL
#define SMAATexture2D(tex) sampler2D tex
#define SMAATexturePass2D(tex) tex
#define SMAASampleLevelZero(tex, coord) textureLod(tex, coord, 0.0)
#define SMAASampleLevelZeroPoint(tex, coord) textureLod(tex, coord, 0.0)
#define SMAASampleLevelZeroOffset(tex, coord, offset) textureLodOffset(tex, coord, 0.0, offset)
#define SMAASample(tex, coord) texture(tex, coord)
#define SMAASampleOffset(tex, coord, offset) texture(tex, coord, offset)
#ifndef SMAASamplePoint
#define SMAASamplePoint(tex, coord) texture(tex, coord)
#endif
#define SMAAGather(tex, coord) textureGather(tex, coord)
#define SMAA_FLATTEN
#define SMAA_BRANCH
#define lerp(a, b, t) mix(a, b, t)
#define saturate(a) clamp(a, 0.0, 1.0)
#define mad(a, b, c) (a * b + c)
#define float2 vec2
#define float3 vec3
#define float4 vec4
#define int2 ivec2
#define int3 ivec3
#define int4 ivec4
#define bool2 bvec2
#define bool3 bvec3
#define bool4 bvec4
#include "../third_party/smaa/SMAA.hlsl"
