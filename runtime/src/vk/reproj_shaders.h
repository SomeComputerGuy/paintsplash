// The fragment shaders of the generated pictures (reproj.cpp), and their vertex shader
#pragma once

namespace gfx::rp {
namespace {

const char* kVertex = R"glsl(#version 450
layout(location=0) out vec2 uv;
void main() {
 vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
 uv = p;
 gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)glsl";

#define RP_ENC R"glsl(
vec3 enc(vec3 c, bool on) {
 return on ? mix(c * 12.92, 1.055 * pow(max(c, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c)) : c;
}
)glsl"

#define RP_SHOWN R"glsl(
vec3 shown(vec2 tv, bool enlarged, bool srgb) { return enc(clamp(look(pictureImg, tv, vec4(textureSize(pictureImg, 0), 1.0 / vec2(textureSize(pictureImg, 0))), enlarged ? 0.5 : 2.0), 0.0, TOP), srgb); }
)glsl"

#define RP_ONCE R"glsl(
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
layout(push_constant) uniform P { vec4 lens; } p;
float per(float d) { return max((p.lens.w + p.lens.z) - (d * 2.0 - 1.0) * (p.lens.w - p.lens.z), 1e-6) / (2.0 * p.lens.z * p.lens.w); }
)glsl"

// the depth texels read one by one: a gather on
// the game's depth-stencil image froze an Adreno 650 (Galaxy S20 FE) until it restarted and gave
// stray lines on others (LASRecomp-Android-Plus 08bbaef); plain fetches work on every driver
#define RP_HALF RP_ONCE R"glsl(layout(set=0,binding=0) uniform sampler2D depthImg;
float at(ivec2 c) {
 ivec2 hi = textureSize(depthImg, 0) - 1;
 float a = texelFetch(depthImg, min(2 * c, hi), 0).r, b = texelFetch(depthImg, min(2 * c + ivec2(1, 0), hi), 0).r;
 float d = texelFetch(depthImg, min(2 * c + ivec2(0, 1), hi), 0).r, e = texelFetch(depthImg, min(2 * c + 1, hi), 0).r;
 return per(min(min(a, b), min(d, e)));
}
)glsl"

const char* kNear = R"glsl(#version 450
)glsl" RP_HALF R"glsl(void main() { result = vec4(at(ivec2(gl_FragCoord.xy)), 0.0, 0.0, 1.0); }
)glsl";

const char* kNearFree = R"glsl(#version 450
)glsl" RP_ONCE R"glsl(
layout(set=0,binding=0) uniform sampler2D depthImg;
layout(set=0,binding=1) uniform sampler2D idImg;
// the marks are 0, half or 1: exact with half the precision too, and that saves registers on Adreno
mediump vec4 ids_at(ivec2 corner) { return textureGather(idImg, vec2(corner) / vec2(textureSize(idImg, 0)), 1); }
// single reads: no gather on the depth picture (see RP_HALF)
vec4 depths_at(ivec2 c) {
 ivec2 b = min(2 * c + 1, textureSize(depthImg, 0) - 1);
 c *= 2;
 return vec4(texelFetch(depthImg, ivec2(c.x, b.y), 0).r, texelFetch(depthImg, b, 0).r, texelFetch(depthImg, ivec2(b.x, c.y), 0).r, texelFetch(depthImg, c, 0).r);
}
float most_of(vec4 v) { return max(max(v.x, v.y), max(v.z, v.w)); }
float open_at(mediump vec4 ids, vec4 d) {
 d = mix(d, vec4(2.0), greaterThan(ids, vec4(0.0)));
 float first = min(min(d.x, d.y), min(d.z, d.w));
 return first > 1.5 ? 0.0 : per(first);
}
void main() {
 ivec2 c = ivec2(gl_FragCoord.xy), sz = (textureSize(depthImg, 0) + 1) / 2;
 mediump vec4 a = ids_at(2 * c), b = ids_at(2 * c + ivec2(2, 0)), e = ids_at(2 * c + ivec2(0, 2)), f = ids_at(2 * c + 2);
 vec4 d = depths_at(c);
 float most = most_of(max(max(a, b), max(e, f))), own = min(per(most_of(d)), 1.0), w = open_at(vec4(e.z, f.w, b.x, a.y), d);
 bool open = w > 0.0;
 for (int k = 1, hop = 1; w == 0.0 && k < 16; k++) {
  ivec2 l = c - ivec2(hop, 0), r = c + ivec2(hop, 0);
  a = l.x >= 0 ? ids_at(2 * l + 1) : vec4(1.0);
  b = r.x < sz.x ? ids_at(2 * r + 1) : vec4(1.0);
  float left = any(equal(a, vec4(0.0))) ? open_at(a, depths_at(l)) : 0.0, right = any(equal(b, vec4(0.0))) ? open_at(b, depths_at(r)) : 0.0;
  w = left > 0.0 && right > 0.0 ? min(left, right) : max(left, right);
  hop += max(1, hop / 3);
 }
 w = open ? w : w > 0.0 ? min(w, own * 0.99) : own * 0.99;
 result = vec4(w, most > 0.75 ? 1.0 : most > 0.0 ? 0.5 : 0.0, 0.0, 1.0);
}
)glsl";

const char* kTiles = R"glsl(#version 450
layout(set=0,binding=0) uniform sampler2D nearImg;
layout(location=0) out vec4 result;
void main() {
 ivec2 b = ivec2(gl_FragCoord.xy) * 4;
 vec4 w = vec4(0.0), g = vec4(0.0);
 for (int k = 0; k < 4; k++) {
  vec2 at = vec2(b + 1 + 2 * ivec2(k & 1, k >> 1)) / vec2(textureSize(nearImg, 0));
  w = max(w, textureGather(nearImg, at, 0));
  g = max(g, textureGather(nearImg, at, 1));
 }
 result = vec4(max(max(w.x, w.y), max(w.z, w.w)), max(max(g.x, g.y), max(g.z, g.w)), 0.0, 1.0);
}
)glsl";

const char* kTilesAround = R"glsl(#version 450
layout(set=0,binding=0) uniform sampler2D partImg;
layout(set=0,binding=13) uniform Cells { uvec4 of[160]; } cells;
layout(location=0) out vec4 result;
bool in_cells(int n, ivec2 at) { return (cells.of[80 * n + at.y][at.x >> 5] >> (at.x & 31) & 1u) != 0u; }
void main() {
 ivec2 c = ivec2(gl_FragCoord.xy);
 vec4 w = vec4(0.0), g = vec4(0.0);
 for (int k = 0; k < 9; k++) {
  vec2 at = vec2(2 * c - 1 + 2 * ivec2(k % 3, k / 3)) / vec2(textureSize(partImg, 0));
  w = max(w, textureGather(partImg, at, 0));
  g = max(g, textureGather(partImg, at, 1));
 }
 result = vec4(max(max(w.x, w.y), max(w.z, w.w)), (g != vec4(0.0) ? 1.0 : 0.0) + (in_cells(0, c >> 1) ? 2.0 : 0.0) + (in_cells(1, c >> 1) ? 4.0 : 0.0), 0.0, 1.0);
}
)glsl";

const char* kId = R"glsl(#version 450
layout(set=1,binding=0) uniform sampler2D depthImg;
layout(push_constant) uniform P { vec4 r0; vec4 r1; vec4 t; vec4 rect; vec4 view; vec4 how; } p;
layout(location=0) out vec4 result;
void main() {
 float d = texelFetch(depthImg, ivec2(gl_FragCoord.xy), 0).r;
 if (abs(d - gl_FragCoord.z) > 5e-7 + 0.02 * fwidth(gl_FragCoord.z)) discard;
 result = vec4(p.how.y, p.how.w, 0.0, 1.0);
}
)glsl";

#define RP_BESIDE R"glsl(
bool beside_figure(ivec2 c, float own) {
 if (texelFetch(nearImg, c / 2, 0).g < 0.75) return false;
 ivec2 hi = textureSize(idImg, 0) - 1;
 float d = texelFetch(depthImg, c, 0).r;
 for (int k = 0; k < 8; k++) {
  int j = k < 4 ? k : k + 1;
  ivec2 n = clamp(c + ivec2(j % 3, j / 3) - 1, ivec2(0), hi);
  vec2 id = texelFetch(idImg, n, 0).rg;
  if (id.g > 0.75 && abs(id.r - own) > 0.002 && texelFetch(depthImg, n, 0).r < d) return true;
 }
 return false;
}
)glsl"

#define RP_DIM R"glsl(
vec3 will = vec3(1.0), was = vec3(1.0);
bool spots = false;
bool dim(vec2 q, int k, int tile) {
 will = was = vec3(1.0);
 if (!shaded || (tile & 6) == 0 || q != clamp(q, p.inside.xy, p.inside.zw)) return false;
 spots = (tile & 4) != 0;
 vec4 lit = (tile & 2) != 0 ? textureLod(coverImg, q, 0.0) : vec4(1.0), spot = spots ? textureLod(spotImg, q, 0.0) : vec4(1.0);
 if (lit == vec4(1.0) && spot == vec4(1.0)) return false;
 vec2 base = textureLod(baseImg, q, 0.0).rg;
 vec3 deep = 1.0 - textureLod(deepImg, q, 0.0).rgb;
 was = (1.0 - deep * base.r) * mix(1.0, spot.a, base.g);
 float then = lit[k] == lit.a ? base.r : lit[k] > lit.a ? base.r * (1.0 - lit[k]) / (1.0 - lit.a) : 1.0 - (1.0 - base.r) * lit[k] / max(lit.a, 0.001);
 will = (1.0 - deep * then) * mix(1.0, spot[k], base.g);
 return true;
}
vec3 as_beside(vec3 c, vec2 q, float spot) {
 vec2 size = vec2(textureSize(idImg, 0)), hop = 3.0 * max(1.0, size.y / 720.0) / size;
 vec3 most = vec3(0.0);
 for (int k = 0; k < 4; k++) {
  vec2 b = q + (k < 2 ? vec2(float(2 * k - 1), 0.0) : vec2(0.0, float(2 * k - 5))) * hop;
  if (textureLod(coverImg, b, 0.0).a > 0.99 && textureLod(idImg, b, 0.0).g == 0.0) most = max(most, textureLod(sceneImg, b, 0.0).rgb * spot / (spots ? max(textureLod(spotImg, b, 0.0).a, 0.05) : 1.0));
 }
 return most == vec3(0.0) ? c : min(c, most);
}
)glsl"

#define RP_FREE R"glsl(
layout(set=0,binding=0) uniform sampler2D sceneImg;
layout(set=0,binding=1) uniform sampler2D idImg;
layout(set=0,binding=2) uniform sampler2D nearImg;
layout(set=0,binding=3) uniform sampler2D tileImg;
layout(set=0,binding=8) uniform sampler2D coverImg;
layout(set=0,binding=9) uniform sampler2D spotImg;
layout(set=0,binding=10) uniform sampler2D deepImg;
layout(set=0,binding=11) uniform sampler2D baseImg;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
layout(push_constant) uniform P { vec4 v[4]; vec4 inside; } p;
)glsl" RP_DIM R"glsl(
int tile = int(texelFetch(tileImg, ivec2(gl_FragCoord.xy) / 8, 0).g);
float light = 0.0;
vec4 plain(vec2 q) {
 vec4 c = textureLod(sceneImg, q, 0.0);
 if (light > 0.0 && dim(q, 3, int(texelFetch(tileImg, ivec2(clamp(q, vec2(0.0), vec2(0.999999)) * vec2(textureSize(sceneImg, 0))) >> 4, 0).g))) c.rgb = as_beside(c.rgb / mix(vec3(1.0), max(was, vec3(0.05)), light), q, 1.0);
 return c;
}
vec2 px = 1.0 / vec2(textureSize(sceneImg, 0));
bool near_one(vec2 q) {
 vec4 ids = vec4(0.0);
 for (int k = 0; k < 4; k++) ids += textureGather(idImg, q + (vec2(k & 1, k >> 1) * 2.0 - 1.0) * px, 1);
 return ids != vec4(0.0);
}
void main() {
 if (tile == 0) discard;
 if (shaded && (tile & 6) != 0) light = texelFetch(baseImg, ivec2(uv * vec2(textureSize(baseImg, 0))), 0).g;
 bool figures = (tile & 1) != 0 && near_one(uv);
 vec2 own = figures ? textureLod(nearImg, uv, 0.0).rg : vec2(0.0);
 float hop = max(1.0, float(textureSize(sceneImg, 0).y) / 720.0), reach = own.r * 1.04;
 vec4 sum = vec4(0.0);
 for (int w = figures ? own.g > 0.75 ? 0 : -1 : 4; w < 5; w++) {
  vec2 way = w < 2 ? vec2(float(2 * w - 1), 0.0) : vec2(0.0, float(2 * w - 5)), at = uv;
  float weight = 1.0;
  if (w > 1 && sum.a > 0.0) break;
  if (w >= 0 && w < 4) {
   weight = 0.0;
   for (float k = 2.0; k < 120.0; k *= k < 42.0 ? 1.3 : 1.7) {
    at = uv + k * hop * way * px;
    if (any(lessThan(at, vec2(0.0))) || any(greaterThan(at, vec2(1.0)))) break;
    if (textureLod(idImg, at, 0.0).g > 0.0) continue;
    vec2 there = textureLod(nearImg, at, 0.0).rg;
    if (there.r > reach) continue;
    if (there.g > 0.75) {
     at += way * 2.0 * px;
     if (near_one(at)) continue;
    }
    weight = pow(1.0 / (max(textureLod(nearImg, at, 0.0).r, 1e-4) * 40.0), 12.0) / (k * k);
    break;
   }
   if (weight == 0.0) continue;
  }
  vec4 from = vec4(0.0);
  for (int n = w < 0 ? 1 : 0, last = w == 4 ? 0 : w < 0 ? 4 : 5; n <= last; n++) {
   vec2 b = at;
   if (w < 0) {
    ivec2 c = min(2 * ivec2(gl_FragCoord.xy) + ivec2((n - 1) & 1, (n - 1) >> 1), textureSize(idImg, 0) - 1);
    if (texelFetch(idImg, c, 0).g > 0.0) continue;
    b = (vec2(c) + 0.5) / vec2(textureSize(idImg, 0));
   } else if (n > 0) {
    b = at + (float(n - 3) * way.yx + way) * hop * px;
    if (textureLod(idImg, b, 0.0).g > 0.0 || (n != 3 && textureLod(nearImg, b, 0.0).g >= 0.75)) continue;
   }
   from += vec4(plain(b).rgb, 1.0);
  }
  if (from.a > 0.0) sum += vec4(from.rgb / from.a, 1.0) * weight;
  if (w < 0 && from.a > 0.0) break;
 }
 result = vec4(sum.rgb / sum.a, 1.0);
}
)glsl"

#define RP_SHADED "#version 450\nconst bool shaded = true;\n"
#define RP_PLAIN "#version 450\nconst bool shaded = false;\n"

const char* kFree = RP_PLAIN RP_FREE;
const char* kFreeShaded = RP_SHADED RP_FREE;

#define RP_LOOK R"glsl(
vec3 look(sampler2D img, vec2 q, vec4 size, float how) {
 if (how > 1.5) return textureLod(img, q, 0.0).rgb;
 vec2 at = q * size.xy - 0.5, tc = floor(at), f = at - tc, r = 1.0 - f, h = f * r;
 vec2 w12 = 1.0 + 0.5 * h, w2 = f * (0.5 + f * (2.0 - 1.5 * f)), w1 = w12 - w2;
 vec2 mid = (tc + 1.0) * size.zw;
 vec4 red = textureGather(img, mid, 0), green = textureGather(img, mid, 1), blue = textureGather(img, mid, 2);
 vec3 low = vec3(min(min(red.x, red.y), min(red.z, red.w)), min(min(green.x, green.y), min(green.z, green.w)), min(min(blue.x, blue.y), min(blue.z, blue.w)));
 vec3 high = vec3(max(max(red.x, red.y), max(red.z, red.w)), max(max(green.x, green.y), max(green.z, green.w)), max(max(blue.x, blue.y), max(blue.z, blue.w)));
 vec2 t0 = (tc - 0.5) * size.zw, t3 = (tc + 2.5) * size.zw, t12 = (tc + 0.5 + w2 / w12) * size.zw;
 float sharp = how > 0.0 ? how : 4.0 * max(h.x, h.y), all = (1.0 + sharp) / (1.0 - 0.25 * h.x * h.y);
 vec2 e = f * sharp, b = w2 * all, a = w1 * all, o = -0.5 * all * h * w12.yx, d = r * sharp;
 vec4 k = vec4(w1.x * b.y - r.x * e.y, w2.x * b.y - f.x * e.y, w2.x * a.y - f.x * d.y, w1.x * a.y - r.x * d.y);
 vec4 n = vec4(o.y * r.y, o.y * f.y, o.x * r.x, o.x * f.x);
 vec3 c = textureLod(img, vec2(t12.x, t0.y), 0.0).rgb * n.x + textureLod(img, vec2(t12.x, t3.y), 0.0).rgb * n.y + textureLod(img, vec2(t0.x, t12.y), 0.0).rgb * n.z + textureLod(img, vec2(t3.x, t12.y), 0.0).rgb * n.w + vec3(dot(red, k), dot(green, k), dot(blue, k));
 return clamp(c, low, high);
}
)glsl"

#define RP_GEN R"glsl(
layout(set=0,binding=0) uniform sampler2D pictureImg;
layout(set=0,binding=1) uniform sampler2D covImg;
layout(set=0,binding=2) uniform sampler2D sceneImg;
layout(set=0,binding=3) uniform sampler2D nearImg;
layout(set=0,binding=4) uniform sampler2D tileImg;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
layout(push_constant) uniform P { vec4 x; vec4 y; vec4 z; vec4 rect; vec4 inside; vec4 which; vec4 size; vec4 flags; } p;
bool enlarged = p.flags.w > 0.5, tint = p.flags.z > 0.5, srgb = p.flags.y > 0.5;
float how = p.flags.x;
vec2 nearSize = floor((p.size.xy + 1.0) * 0.5);
ivec2 nearLast = ivec2(nearSize) - 1;
ivec2 cell(vec2 q) { return clamp(ivec2(q * nearSize), ivec2(0), nearLast); }
ivec2 tileAt = ivec2(0);
vec2 tileHeld = vec2(0.0);
int marks(ivec2 c) { return int((c >> 4) == tileAt ? tileHeld.g : texelFetch(tileImg, c >> 4, 0).g); }
vec2 source(vec2 to) {
 if (p.which.y > 0.5) return to;
 vec3 r = vec3(p.x.x, p.y.x, p.z.x) * to.x + (vec3(p.x.y, p.y.y, p.z.y) * to.y + vec3(p.x.z, p.y.z, p.z.z));
 vec2 far = r.xy / r.z, way = far * p.z.w - vec2(p.x.w, p.y.w);
 float most = p.which.w, w = tileHeld.r;
 vec2 q = w < most ? far + w * way : to;
 ivec2 at = cell(q);
 w = texelFetch(nearImg, at, 0).r;
 q = w < most ? far + w * way : to;
 ivec2 next = cell(q);
 if (next == at) return q;
 at = next;
 float was = w;
 w = texelFetch(nearImg, at, 0).r;
 q = w < most ? far + w * way : to;
 next = cell(q);
 if (next == at) return q;
 was = w;
 w = texelFetch(nearImg, next, 0).r;
 vec2 gap = abs(w - was) * abs(way) * p.size.xy;
 if (max(gap.x, gap.y) > 0.7) w = max(w, was);
 return w < most ? far + w * way : to;
}
)glsl"

#define RP_SHOW RP_SHOWN R"glsl(
void main() {
 vec2 tv = uv * p.rect.xy + p.rect.zw;
 result = vec4(0.0, 0.0, 0.0, 1.0);
 if (tv != clamp(tv, 0.0, 1.0)) return;
 tileAt = clamp(ivec2(tv * p.size.xy), ivec2(0), ivec2(p.size.xy) - 1) >> 4;
 tileHeld = texelFetch(tileImg, tileAt, 0).rg;
 float cov = textureLod(covImg, tv, 0.0).r;
 if (cov > 0.996) { result.rgb = shown(tv, enlarged, srgb) KEPT; return; }
 vec3 c = scene(tv);
 if (cov >= 0.004) c = clamp(shown(tv, enlarged, srgb) + (c - still(tv)) * (1.0 - cov), 0.0, TOP);
 result = vec4((tint ? c * vec3(1.0, 0.6, 0.6) : c) KEPT, 1.0);
}
)glsl"

#define RP_GEN_ORDER RP_LOOK RP_ENC RP_GEN R"glsl(
vec3 seen(vec2 q) { return p.which.z > 0.5 ? texelFetch(sceneImg, ivec2(q * p.size.xy), 0).rgb : look(sceneImg, q, p.size, how); }
)glsl"

const char* kGen = R"glsl(#version 450
)glsl" RP_GEN_ORDER R"glsl(
layout(set=0,binding=12) uniform sampler2D stillImg;
vec3 still(vec2 tv) { return enc(textureLod(stillImg, tv, 0.0).rgb, srgb); }
vec3 scene(vec2 tv) { return enc(seen(source(tv)), srgb); }
)glsl" RP_SHOW;

#define RP_BEHIND RP_GEN_ORDER R"glsl(
layout(set=0,binding=5) uniform sampler2D idImg;
layout(set=0,binding=6) uniform sampler2D depthImg;
layout(set=0,binding=7) uniform sampler2D freeImg;
layout(set=0,binding=8) uniform sampler2D coverImg;
layout(set=0,binding=9) uniform sampler2D spotImg;
layout(set=0,binding=10) uniform sampler2D deepImg;
layout(set=0,binding=11) uniform sampler2D baseImg;
layout(set=0,binding=12) uniform sampler2D stillImg;
)glsl" RP_DIM RP_BESIDE R"glsl(
vec3 still(vec2 tv) { return enc(textureLod(stillImg, tv, 0.0).rgb, srgb); }
int which = int(p.which.x);
vec3 scene(vec2 tv) {
 vec2 q = source(tv);
 ivec2 c = clamp(ivec2(q * p.size.xy), ivec2(0), ivec2(p.size.xy) - 1);
 int tile = marks(c);
 bool found = (tile & 1) != 0;
 if (found && (texelFetch(idImg, c, 0).g > 0.0 || beside_figure(c, 0.0))) {
  dim(q, which, tile);
  return enc(textureLod(freeImg, q, 0.0).rgb * will, srgb);
 }
 bool edge = found && any(greaterThan(textureGather(idImg, q, 1), vec4(0.0)));
 vec3 at = edge ? texelFetch(sceneImg, c, 0).rgb : seen(q);
 if (dim(edge ? (vec2(c) + 0.5) * p.size.zw : q, which, tile)) {
  vec3 by = will / max(was, vec3(0.05)), off = abs(by - 1.0);
  at *= by;
  float far = smoothstep(0.1, 0.35, max(max(off.r, off.g), off.b));
  vec4 ids = vec4(0.0);
  if (far > 0.0 && found)
   for (int k = 0; k < 4; k++) ids += textureGather(idImg, q + (vec2(k & 1, k >> 1) * 4.0 - 2.0) * p.size.zw, 1);
  if (far > 0.0 && ids == vec4(0.0)) at = mix(at, look(freeImg, q, vec4(textureSize(freeImg, 0), 1.0 / vec2(textureSize(freeImg, 0))), how) * will, far);
  if (any(greaterThan(by, vec3(1.02)))) at = as_beside(at, q, spots ? textureLod(spotImg, q, 0.0)[which] : 1.0);
 }
 return enc(at, srgb);
}
)glsl" RP_SHOW

const char* kGenBehind = RP_PLAIN RP_BEHIND;
const char* kGenBehindShaded = RP_SHADED RP_BEHIND;

const char* kGenMoving = R"glsl(#version 450
)glsl" RP_LOOK RP_ENC R"glsl(
layout(set=1,binding=0) uniform sampler2D pictureImg;
layout(set=1,binding=1) uniform sampler2D covImg;
layout(set=1,binding=2) uniform sampler2D sceneImg;
layout(set=1,binding=3) uniform sampler2D nearImg;
layout(set=1,binding=4) uniform sampler2D depthImg;
layout(set=1,binding=5) uniform sampler2D idImg;
layout(set=1,binding=8) uniform sampler2D stillImg;
layout(location=0) in vec4 was;
layout(location=1) in vec4 stay;
layout(location=0) out vec4 result;
layout(push_constant) uniform P { vec4 r0; vec4 r1; vec4 t; vec4 rect; vec4 view; vec4 how; vec4 size; } p;
)glsl" RP_SHOWN RP_BESIDE R"glsl(
float rim = 0.5, front = 0.0;
vec4 own(vec2 at, out float others) {
 others = 0.0;
 vec2 size = vec2(textureSize(sceneImg, 0)), e = clamp(at, vec2(0.0), vec2(1.0)) * size - 0.5, f = fract(e);
 ivec2 b = ivec2(floor(e)), hi = ivec2(size) - 1;
 vec4 s = vec4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y), sum = vec4(0.0);
 for (int k = 0; k < 4; k++) {
  ivec2 c = clamp(b + ivec2(k & 1, k >> 1), ivec2(0), hi);
  float id = texelFetch(idImg, c, 0).r;
  if (abs(id - p.how.y) < 0.002) {
   if (beside_figure(c, p.how.y)) others += s[k];
   else sum += vec4(texelFetch(sceneImg, c, 0).rgb, 1.0) * s[k];
  }
  else if (texelFetch(depthImg, c, 0).r < front) others += s[k];
  else if (p.how.w > 0.75) {
   vec4 a = textureGather(idImg, vec2(c) / size, 0), d = textureGather(idImg, vec2(c + 1) / size, 0);
   bvec4 mine = lessThan(abs(vec4(a.xz, d.xz) - p.how.y), vec4(0.002));
   float z = 1.0;
   if (mine.x) z = min(z, texelFetch(depthImg, c - ivec2(1, 0), 0).r);
   if (mine.y) z = min(z, texelFetch(depthImg, c - ivec2(0, 1), 0).r);
   if (mine.z) z = min(z, texelFetch(depthImg, c + ivec2(0, 1), 0).r);
   if (mine.w) z = min(z, texelFetch(depthImg, c + ivec2(1, 0), 0).r);
   if (any(mine) && z < texelFetch(depthImg, c, 0).r) sum += vec4(texelFetch(sceneImg, c, 0).rgb, 1.0) * s[k] * rim;
  }
 }
 return sum;
}
bvec4 mine(vec2 at) { return lessThan(abs(textureGather(idImg, at, 0) - p.how.y), vec4(p.how.w < 0.75 && textureLod(nearImg, at, 0.0).g > 0.75 ? 0.0 : 0.002)); }
bool whole(vec2 at, vec4 ids) { return all(lessThan(abs(ids - p.how.y), vec4(0.002))) && !(p.how.w < 0.75 && textureLod(nearImg, at, 0.0).g > 0.75); }
void main() {
 vec2 tv = (gl_FragCoord.xy / p.size.xy - p.rect.xy) / p.rect.zw;
 float cov = any(lessThan(tv, vec2(0.0))) || any(greaterThan(tv, vec2(1.0))) ? 1.0 : textureLod(covImg, tv, 0.0).r;
 vec2 at = p.view.xy + (was.xy / was.w * 0.5 + 0.5) * p.view.zw, there = p.view.xy + (stay.xy / stay.w * 0.5 + 0.5) * p.view.zw;
 vec2 ax = dFdx(at), ay = dFdy(at), tx = dFdx(there), ty = dFdy(there);
 bool thin = abs(ax.x * ay.y - ax.y * ay.x) < 0.3 * abs(tx.x * ty.y - tx.y * ty.x);
 vec2 off = (at - tv) * vec2(textureSize(sceneImg, 0));
 if (dot(off, off) < 0.1) at = tv, rim = 1.0;
 if (cov > 0.996 || was.w <= 0.0 || stay.w <= 0.0) discard;
 vec2 id = textureLod(idImg, there, 0.0).rg;
 float z = stay.z / stay.w;
 if (id.r == 0.0) {
  if (textureLod(depthImg, there, 0.0).r < z - 1e-6) discard;
 } else if (abs(id.r - p.how.y) > 0.002) {
  float still = textureLod(nearImg, there, 0.0).r, other = 1.0 / stay.w + (z - textureLod(depthImg, there, 0.0).r) / p.how.z;
  if (still * (stay.w - 0.25) > 1.0 && still < 0.985 * other) discard;
  if (id.g < 0.75 && p.how.w < 0.1) {
   vec2 step = 1.5 / vec2(textureSize(idImg, 0));
   vec4 x = there.x + vec4(-step.x, step.x, -step.x, step.x), y = there.y + vec4(-step.y, -step.y, step.y, step.y);
   vec2 a = textureLod(idImg, vec2(x.x, y.x), 0.0).rg, b = textureLod(idImg, vec2(x.y, y.y), 0.0).rg, c = textureLod(idImg, vec2(x.z, y.z), 0.0).rg, d = textureLod(idImg, vec2(x.w, y.w), 0.0).rg;
   vec4 i = vec4(a.r, b.r, c.r, d.r);
   if (all(greaterThan(i, vec4(0.0))) && all(lessThan(vec4(a.g, b.g, c.g, d.g), vec4(0.75))) && all(greaterThan(abs(i - p.how.y), vec4(0.002))) &&
       all(lessThan(vec4(textureLod(depthImg, vec2(x.x, y.x), 0.0).r, textureLod(depthImg, vec2(x.y, y.y), 0.0).r, textureLod(depthImg, vec2(x.z, y.z), 0.0).r, textureLod(depthImg, vec2(x.w, y.w), 0.0).r), vec4(z - 5e-5)))) discard;
  }
 }
 if (thin) at = there;
 float others = 0.0, none;
 vec4 sum = vec4(0.0);
 bool clean = all(mine(at));
 if (!clean) {
  front = was.z / was.w - 5e-5;
  sum = own(at, others);
  if (sum.a > 0.0) sum *= (sum.a + others) / sum.a;
 }
 if (!clean && sum.a + others < 0.004 && p.how.w < 0.75) {
  for (int k = 0; k < 4; k++) {
   vec2 q = at + (vec2(k & 1, k >> 1) * 2.0 - 1.0) / vec2(textureSize(idImg, 0));
   if (abs(textureLod(idImg, q, 0.0).r - p.how.y) < 0.002) sum += vec4(texelFetch(sceneImg, ivec2(q * vec2(textureSize(sceneImg, 0))), 0).rgb, 1.0);
  }
 }
 if (others > 0.0 && sum.a < 0.99 && !thin) {
  vec2 hop = max(1.0, float(textureSize(sceneImg, 0).y) / 720.0) / vec2(textureSize(sceneImg, 0)), x = vec2(hop.x, 0.0), y = vec2(0.0, hop.y);
  vec4 found = vec4(0.0);
  for (float r = 2.0; r < 40.0 && min(found.x, found.y) == 0.0; r *= 1.6) {
   vec4 a, b, c, d;
   if (found.x == 0.0) a = textureGather(idImg, at - y * r, 0);
   if (found.y == 0.0) b = textureGather(idImg, at + y * r, 0);
   if (found.z == 0.0) c = textureGather(idImg, at - x * r, 0);
   if (found.w == 0.0) d = textureGather(idImg, at + x * r, 0);
   if (found.x == 0.0 && whole(at - y * r, a)) found.x = r;
   if (found.y == 0.0 && whole(at + y * r, b)) found.y = r;
   if (found.z == 0.0 && whole(at - x * r, c)) found.z = r;
   if (found.w == 0.0 && whole(at + x * r, d)) found.w = r;
  }
  bool upright = min(found.x, found.y) > 0.0;
  vec2 way = upright ? y : x, f = upright ? found.xy : found.zw;
  if (min(f.x, f.y) > 0.0) {
   sum += vec4((textureLod(sceneImg, at - way * f.x, 0.0).rgb + textureLod(sceneImg, at + way * f.y, 0.0).rgb) * 0.5, 1.0) * (1.0 - sum.a);
  } else if (p.how.w < 0.75) {
   vec2 one = found.x > 0.0 ? at - y * found.x : found.y > 0.0 ? at + y * found.y : found.z > 0.0 ? at - x * found.z : at + x * found.w;
   bool some = found != vec4(0.0);
   sum += own(there, none) * (1.0 - min(sum.a, 1.0));
   if (some && sum.a < 1.0) sum += vec4(textureLod(sceneImg, one, 0.0).rgb, 1.0) * (1.0 - min(sum.a, 1.0));
  }
 }
 if (!clean && sum.a < 0.004) discard;
 bool srgb = mod(p.t.w, 8.0) > 3.5;
 float how = mod(p.t.w, 4.0);
 vec3 c = enc(clean || (sum.a > 0.99 && others == 0.0) ? look(sceneImg, at, vec4(textureSize(sceneImg, 0), 1.0 / vec2(textureSize(sceneImg, 0))), how) : sum.rgb / sum.a, srgb);
 if (clean || p.how.w < 0.75) sum.a = 1.0;
 if (mod(p.t.w, 16.0) > 7.5) c *= vec3(0.6, 1.0, 0.6);
 if (cov >= 0.004) c = clamp(shown(tv, p.t.w > 15.5, srgb) + (c - enc(textureLod(stillImg, tv, 0.0).rgb, srgb)) * (1.0 - cov), 0.0, TOP);
 result = vec4(c KEPT, 1.0) * sum.a;
}
)glsl";

#include "reproj_shades.h"

#define RP_LIGHT R"glsl(
layout(set=0,binding=0) uniform sampler2D lightImg;
layout(set=0,binding=1) uniform sampler2D nowImg;
layout(set=0,binding=2) uniform sampler2D thenImg;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
layout(push_constant) uniform P { vec4 solid; } p;
void mixed() {
 ivec2 at = ivec2(gl_FragCoord.xy), hi = textureSize(lightImg, 0) - 1;
 vec3 light = texelFetch(lightImg, at, 0).rgb;
 result = vec4(light, 1.0);
 if (p.solid.x == 0.0) return;
 vec3 now = texelFetch(nowImg, at, 0).rgb, then = texelFetch(thenImg, at, 0).rgb;
 if (max(now.r, then.r) > 5e4 || now == then) return;
 vec3 lit = light, bare = now;
 for (int k = 0; k < 24; k++) {
  int j = k + (k >= 12 ? 1 : 0);
  ivec2 c = clamp(at + (ivec2(j % 5, j / 5) - 2) * 2, ivec2(0), hi);
  vec3 a = texelFetch(nowImg, c, 0).rgb;
  if (a.r > 5e4) continue;
  lit += texelFetch(lightImg, c, 0).rgb;
  bare += a;
 }
 result.rgb = max(light + (then - now) * lit / max(bare, vec3(1e-3)), 0.0);
}
)glsl"

const char* kLight = R"glsl(#version 450
)glsl" RP_LIGHT R"glsl(
void main() { mixed(); }
)glsl";

const char* kLightDeep = R"glsl(#version 450
)glsl" RP_LIGHT R"glsl(
layout(set=0,binding=3) uniform sampler2D depthImg;
void main() {
 mixed();
 gl_FragDepth = texelFetch(depthImg, ivec2(gl_FragCoord.xy), 0).r;
}
)glsl";

const char* kThen = R"glsl(#version 450
layout(set=0,binding=0) uniform sampler2D sceneImg;
layout(set=0,binding=1) uniform sampler2D nowImg;
layout(set=0,binding=2) uniform sampler2D thenImg;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
layout(push_constant) uniform P { vec4 curve, look, how; } p;
const vec3 kWeight = vec3(0.298912, 0.586611, 0.114478);
vec3 shown(vec3 c) {
 c *= p.curve.x;
 float a = dot(c, kWeight) + 0.001, m = p.curve.z * a;
 return min(c * m * (m / (p.curve.y * p.curve.y) + 1.0) / (m + 1.0) / a, p.curve.w);
}
vec3 coloured(vec3 c) {  // colours.frag
 c = max(c * p.look.y, 0.0);
 if (p.how.y > 0.5) c = mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
 c = (pow(c, vec3(p.look.w)) - 0.5) * p.look.z + 0.5;
 c = max(mix(vec3(dot(c, vec3(0.2126, 0.7152, 0.0722))), c, p.look.x), 0.0);
 if (p.how.y > 0.5) c = mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
 return min(c, p.curve.w);
}
void main() {
 ivec2 at = ivec2(gl_FragCoord.xy);
 vec3 scene = texelFetch(sceneImg, at, 0).rgb, now = texelFetch(nowImg, at, 0).rgb, then = texelFetch(thenImg, at, 0).rgb;
 result = vec4(scene, 1.0);
 if (now == then) return;
 vec3 was = shown(now), will = shown(then);
 if (p.how.x > 0.5) was = coloured(was), will = coloured(will);
 result.rgb = clamp(scene + (will - was) * min(1.0, (dot(scene, kWeight) + 0.02) / (dot(was, kWeight) + 0.02)), 0.0, p.curve.w);
}
)glsl";

const char* kHudMask = R"glsl(#version 450
layout(set=0,binding=0) uniform sampler2D scanImg;
layout(set=0,binding=1) uniform sampler2D sceneImg;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
layout(push_constant) uniform P { vec4 limit; } p;
void main() {
 ivec2 sz = textureSize(scanImg, 0), b = ivec2(uv * vec2(sz) / 4.0) * 4;
 float m = 0.0;
 for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) {
  ivec2 c = min(b + ivec2(x, y), sz - 1);
  vec3 d = abs(texelFetch(scanImg, c, 0).rgb - texelFetch(sceneImg, c, 0).rgb);
  m = max(m, max(max(d.r, d.g), d.b));
 }
 result = vec4(m > p.limit.x ? 1.0 : 0.0, 0.0, 0.0, 1.0);
}
)glsl";

}  // namespace
}  // namespace gfx::rp
