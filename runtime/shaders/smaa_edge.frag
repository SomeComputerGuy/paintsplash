#version 450
#extension GL_GOOGLE_include_directive : require
#define SMAA_INCLUDE_VS 0
// the edges are looked for in the picture as a display shows it; the game keeps linear light (how.y: 1)
#define SMAASamplePoint(tex, coord) as_shown(texture(tex, coord))
vec4 as_shown(vec4 c);
#include "smaa.glsl"
layout(set = 0, binding = 0) uniform sampler2D colorTex;
layout(location = 0) in vec2 at;
layout(location = 1) in vec4 offset[3];
layout(location = 0) out vec4 edges;
vec4 as_shown(vec4 c) { return pc.how.y > 0.5 ? mix(c * 12.92, 1.055 * pow(max(c, vec4(0.0)), vec4(1.0 / 2.4)) - 0.055, step(vec4(0.0031308), c)) : c; }
void main() { edges = vec4(SMAALumaEdgeDetectionPS(at, offset, colorTex), 0.0, 0.0); }
