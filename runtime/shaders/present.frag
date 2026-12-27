#version 450
layout(push_constant) uniform PC { vec4 rect; vec4 opts; vec2 cut; vec2 turn; vec2 sides; } pc;
layout(set = 0, binding = 0) uniform sampler2D tex;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
// Sharp upscaling (opts.y = strength of the extra sharpening; 0 = bilinear, the classic view):
// Catmull-Rom bicubic in 4 bilinear taps and the 2x2 texels in the middle, sharpened against the
// bilinear picture and kept within those 2x2 source texels, so edges get crisper without halos.
// Only where the picture is enlarged.
vec3 upscale(vec2 uv, float sharp) {
    vec2 size = vec2(textureSize(tex, 0));
    vec2 pos = uv * size;
    vec2 tc = floor(pos - 0.5) + 0.5;
    vec2 f = pos - tc, r = 1.0 - f;
    vec2 w0 = -0.5 * f * r * r;
    vec2 w3 = -0.5 * r * f * f;
    vec2 w12 = 1.0 - w0 - w3;
    vec2 m = f * (0.5 + f * (2.0 - 1.5 * f)) / w12;
    vec2 t0 = (tc - 1.0) / size, t3 = (tc + 2.0) / size, t12 = (tc + m) / size, mid = (tc + 0.5) / size;
    vec4 red = textureGather(tex, mid, 0), green = textureGather(tex, mid, 1), blue = textureGather(tex, mid, 2);
    float all = (1.0 + sharp) / (w12.x + w12.y - w12.x * w12.y);
    vec4 k = vec4(vec2(1.0 - m.x, m.x) * m.y, vec2(m.x, 1.0 - m.x) * (1.0 - m.y)) * (w12.x * w12.y * all) -
             vec4(vec2(r.x, f.x) * f.y, vec2(f.x, r.x) * r.y) * sharp;
    vec3 c = textureLod(tex, vec2(t12.x, t0.y), 0.0).rgb * (w12.x * w0.y * all) + textureLod(tex, vec2(t12.x, t3.y), 0.0).rgb * (w12.x * w3.y * all) +
             textureLod(tex, vec2(t0.x, t12.y), 0.0).rgb * (w0.x * w12.y * all) + textureLod(tex, vec2(t3.x, t12.y), 0.0).rgb * (w3.x * w12.y * all) +
             vec3(dot(red, k), dot(green, k), dot(blue, k));
    vec3 low = vec3(min(min(red.x, red.y), min(red.z, red.w)), min(min(green.x, green.y), min(green.z, green.w)), min(min(blue.x, blue.y), min(blue.z, blue.w)));
    vec3 high = vec3(max(max(red.x, red.y), max(red.z, red.w)), max(max(green.x, green.y), max(green.z, green.w)), max(max(blue.x, blue.y), max(blue.z, blue.w)));
    return clamp(c, low, high);
}
void main() {
    vec2 size = vec2(textureSize(tex, 0));
    vec2 d = max(fwidth(uv) * size, vec2(1e-4));  // source texels per screen pixel
    bool enlarged = max(d.x, d.y) < 0.95;
    vec3 c = enlarged && pc.opts.y > 0.0 ? upscale(uv, pc.opts.y) : texture(tex, uv).rgb;
    c = clamp(c, 0.0, 1.0);
    // opts.x: the scan buffer is sRGB, i.e. the display encodes (the window surface is UNORM)
    if (pc.opts.x > 0.5) c = mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
    // opts.y < 0: only the shade, over a picture that is there already
    if (pc.opts.y < 0.0) c = vec3(1.0);
    // sides.x: width of the picture over that of 16:9, sides.y: how dark it is beside that
    c *= 1.0 - pc.sides.y * smoothstep(1.0, 1.1, abs(uv.x * 2.0 - 1.0) * pc.sides.x);
    color = vec4(c * (1.0 - pc.opts.z), 1.0);
}
