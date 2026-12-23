#version 450
layout(push_constant) uniform PC { vec2 size; } pc;
layout(location = 0) in vec2 at;
layout(location = 1) in vec2 from;
layout(location = 2) in vec4 bgra;
layout(location = 0) out vec2 uv;
layout(location = 1) out vec4 tint;
void main() {
    uv = from;
    tint = vec4(bgra.bgr * bgra.a, bgra.a);
    gl_Position = vec4(at / pc.size * 2.0 - 1.0, 0.0, 1.0);
}
