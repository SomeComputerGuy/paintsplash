#version 450
#extension GL_GOOGLE_include_directive : require
#define SMAA_INCLUDE_PS 0
#include "smaa.glsl"
layout(location = 0) out vec2 at;
layout(location = 1) out vec4 offset;
void main() {
    at = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    SMAANeighborhoodBlendingVS(at, offset);
    gl_Position = vec4(at * 2.0 - 1.0, 0.0, 1.0);
}
