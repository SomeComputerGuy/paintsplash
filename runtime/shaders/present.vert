#version 450
layout(push_constant) uniform PC { vec4 rect; vec4 opts; vec2 cut; vec2 turn; vec2 sides; } pc;
layout(location = 0) out vec2 uv;
void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);   // triangle strip corners
    p.y *= 1.0 - (p.x > 0.0 ? pc.cut.y : pc.cut.x);
    vec2 ndc = pc.opts.w > 0.5 ? p * 0.5 : pc.rect.xy + p * 0.5 * pc.rect.zw;                    // 0..1 within the window
    uv = pc.opts.w > 0.5 ? (ndc - pc.rect.xy) / pc.rect.zw : p * 0.5;
    vec2 at = ndc * 2.0 - 1.0;
    gl_Position = vec4(at.x * pc.turn.x - at.y * pc.turn.y, at.x * pc.turn.y + at.y * pc.turn.x, 0.0, 1.0);
}
