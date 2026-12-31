#version 450
// present.frag for a window in HDR: the picture up to white as there, the light above it on top.
// light.x: brightness of white in cd/m2: > 0 HDR10, < 0 scRGB, 0 the normal range; light.y: what the input is divided by
layout(push_constant) uniform PC { vec4 rect; vec4 opts; vec2 cut; vec2 turn; vec2 sides; vec2 light; } pc;
layout(set = 0, binding = 0) uniform sampler2D tex;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
const float kPeak = 1000.0;
vec3 upscale(vec2 uv, float sharp) {  // as in present.frag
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
vec3 encoded(vec3 c) { return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c)); }
vec3 decoded(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c)); }
void main() {
    vec2 size = vec2(textureSize(tex, 0));
    vec2 d = max(fwidth(uv) * size, vec2(1e-4));
    bool enlarged = max(d.x, d.y) < 0.95;
    vec3 c = max(enlarged && pc.opts.y > 0.0 ? upscale(uv, pc.opts.y) : texture(tex, uv).rgb, 0.0) * pc.light.y;
    if (pc.light.x == 0.0) c = min(c, 1.0);
    float shade = (1.0 - pc.sides.y * smoothstep(1.0, 1.1, abs(uv.x * 2.0 - 1.0) * pc.sides.x)) * (1.0 - pc.opts.z);
    bool lin = pc.opts.x > 0.5;
    if (lin && (shade != 1.0 || pc.light.x == 0.0)) c = encoded(c), lin = false;
    if (!lin) c *= shade;
    if (pc.light.x == 0.0) {
        color = vec4(c, 1.0);
        return;
    }
    if (!lin) c = decoded(c);
    float white = abs(pc.light.x), most = max(c.r, max(c.g, c.b)), top = kPeak / white, knee = 0.5 * (1.0 + top);
    if (most > knee) c *= (top - (top - knee) * exp((knee - most) / (top - knee))) / most;
    if (pc.light.x < 0.0) {
        color = vec4(c * white / 80.0, 1.0);
        return;
    }
    c = mat3(0.627404, 0.069097, 0.016391, 0.329283, 0.919540, 0.088013, 0.043313, 0.011362, 0.895595) * c;
    vec3 y = pow(min(c * white / 10000.0, 1.0), vec3(0.1593017578125));
    color = vec4(pow((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), vec3(78.84375)), 1.0);
}
