#version 450
#extension GL_GOOGLE_include_directive : require
#define SMAA_INCLUDE_VS 0
#include "smaa.glsl"
layout(set = 0, binding = 0) uniform sampler2D edgesTex;
layout(set = 0, binding = 1) uniform sampler2D areaTex;
layout(set = 0, binding = 2) uniform sampler2D searchTex;
layout(location = 0) in vec2 at;
layout(location = 1) in vec2 pixel;
layout(location = 2) in vec4 offset[3];
layout(location = 0) out vec4 weights;
void main() { weights = SMAABlendingWeightCalculationPS(at, pixel, offset, edgesTex, areaTex, searchTex, vec4(0.0)); }
