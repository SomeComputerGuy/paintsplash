#include "reproj.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <mutex>
#include <numeric>
#include <string>
#include <vector>

#include "between_draws.h"
#include "moving_draws.h"
#include "real60.h"
#include "runtime.h"
#include "vk_compile_journal.h"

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
float at(ivec2 c) {
 ivec2 hi = textureSize(depthImg, 0) - 1;
 float w = 0.0;
 for (int k = 0; k < 4; k++) {
  ivec2 t = min(2 * c + ivec2(k & 1, k >> 1), hi);
  if (texelFetch(idImg, t, 0).g == 0.0) w = max(w, per(texelFetch(depthImg, t, 0).r));
 }
 return w;
}
void main() {
 ivec2 c = ivec2(gl_FragCoord.xy), sz = (textureSize(depthImg, 0) + 1) / 2, hi = textureSize(depthImg, 0) - 1;
 vec4 ids = vec4(0.0);
 for (int k = 0; k < 4; k++) ids = max(ids, textureGather(idImg, vec2(2 * c + 2 * ivec2(k & 1, k >> 1)) / vec2(textureSize(idImg, 0)), 1));
 float most = max(max(ids.x, ids.y), max(ids.z, ids.w)), own = 1.0, w = 0.0;
 for (int k = 0; k < 4; k++) {
  ivec2 t = min(2 * c + ivec2(k & 1, k >> 1), hi);
  float n = per(texelFetch(depthImg, t, 0).r);
  own = min(own, n);
  if (most == 0.0 || texelFetch(idImg, t, 0).g == 0.0) w = max(w, n);
 }
 bool open = w > 0.0;
 for (int k = 1, hop = 1; w == 0.0 && k < 16; k++) {
  ivec2 l = c - ivec2(hop, 0), r = c + ivec2(hop, 0);
  float a = l.x >= 0 ? at(l) : 0.0, b = r.x < sz.x ? at(r) : 0.0;
  w = a > 0.0 && b > 0.0 ? min(a, b) : max(a, b);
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

const char* kTilesFar = R"glsl(#version 450
layout(set=0,binding=0) uniform sampler2D nearImg;
layout(location=0) out vec4 result;
void main() {
 ivec2 b = ivec2(gl_FragCoord.xy) * 4;
 vec4 w = vec4(0.0);
 for (int k = 0; k < 4; k++) w = max(w, textureGather(nearImg, vec2(b + 1 + 2 * ivec2(k & 1, k >> 1)) / vec2(textureSize(nearImg, 0)), 0));
 result = vec4(max(max(w.x, w.y), max(w.z, w.w)), 0.0, 0.0, 1.0);
}
)glsl";

#define RP_AROUND R"glsl(
layout(set=0,binding=0) uniform sampler2D partImg;
layout(set=0,binding=1) uniform sampler2D covImg;
layout(set=0,binding=13) uniform Cells { uvec4 of[160]; } cells;
layout(location=0) out vec4 result;
layout(push_constant) uniform P { vec4 size; } p;
bool menu(ivec2 c) {
 vec2 all = vec2(textureSize(covImg, 0)), by = all * p.size.zw * 16.0;
 ivec2 from = ivec2(floor(vec2(c) * by - 0.5)), to = ivec2(ceil(vec2(c + 1) * by - 0.5));
 for (int y = from.y; y <= to.y; y += 2)
  for (int x = from.x; x <= to.x; x += 2)
   if (textureGather(covImg, vec2(x + 1, y + 1) / all, 0) != vec4(0.0)) return true;
 return false;
}
bool in_cells(int n, ivec2 at) { return (cells.of[80 * n + at.y][at.x >> 5] >> (at.x & 31) & 1u) != 0u; }
void main() {
 ivec2 c = ivec2(gl_FragCoord.xy);
 vec4 w = vec4(0.0), g = vec4(0.0);
 for (int k = 0; k < 9; k++) {
  vec2 at = vec2(2 * c - 1 + 2 * ivec2(k % 3, k / 3)) / vec2(textureSize(partImg, 0));
  w = max(w, textureGather(partImg, at, 0));
  if (figures) g = max(g, textureGather(partImg, at, 1));
 }
 result = vec4(max(max(w.x, w.y), max(w.z, w.w)), (g != vec4(0.0) ? 1.0 : 0.0) + (in_cells(0, c >> 1) ? 2.0 : 0.0) + (in_cells(1, c >> 1) ? 4.0 : 0.0) + (menu(c) ? 8.0 : 0.0), 0.0, 1.0);
}
)glsl"

const char* kTilesAround = "#version 450\nconst bool figures = true;\n" RP_AROUND;
const char* kTilesAroundFar = "#version 450\nconst bool figures = false;\n" RP_AROUND;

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
 for (int k = 0; k < 9; k++) {
  ivec2 n = clamp(c + ivec2(k % 3, k / 3) - 1, ivec2(0), hi);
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
 float then = lit[k] > lit.a ? base.r * (1.0 - lit[k]) / (1.0 - lit.a) : 1.0 - (1.0 - base.r) * lit[k] / max(lit.a, 0.001);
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
int tile = int(texelFetch(tileImg, ivec2(gl_FragCoord.xy) / 8, 0).g) & 7;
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
 if ((tile & 1) == 0 || !near_one(uv)) { result = plain(uv); return; }
 vec2 own = textureLod(nearImg, uv, 0.0).rg;
 bool figure = own.g > 0.75;
 vec4 open = vec4(0.0);
 for (int k = 0; k < 4 && !figure; k++) {
  ivec2 c = min(2 * ivec2(gl_FragCoord.xy) + ivec2(k & 1, k >> 1), textureSize(idImg, 0) - 1);
  if (texelFetch(idImg, c, 0).g == 0.0) open += vec4(plain((vec2(c) + 0.5) / vec2(textureSize(idImg, 0))).rgb, 1.0);
 }
 if (open.a > 0.0) { result = vec4(open.rgb / open.a, 1.0); return; }
 float hop = max(1.0, float(textureSize(sceneImg, 0).y) / 720.0);
 float reach = own.r * 1.04;
 vec4 sum = vec4(0.0);
 for (int w = 0; w < 4 && (w < 2 || sum.a == 0.0); w++) {
  vec2 way = w < 2 ? vec2(float(2 * w - 1), 0.0) : vec2(0.0, float(2 * w - 5));
  for (float k = 2.0; k < 42.0; k *= 1.3) {
   vec2 at = uv + k * hop * way * px;
   if (any(lessThan(at, vec2(0.0))) || any(greaterThan(at, vec2(1.0)))) break;
   if (textureLod(idImg, at, 0.0).g > 0.0) continue;
   vec2 there = textureLod(nearImg, at, 0.0).rg;
   if (there.r > reach) continue;
   if (there.g > 0.75) {
    at += way * 2.0 * px;
    if (near_one(at)) continue;
   }
   vec4 from = vec4(plain(at).rgb, 1.0);
   for (float n = -2.0; n < 3.0; n++) {
    vec2 b = at + (n * way.yx + way) * hop * px;
    if (textureLod(idImg, b, 0.0).g == 0.0 && (n == 0.0 || textureLod(nearImg, b, 0.0).g < 0.75)) from += vec4(plain(b).rgb, 1.0);
   }
   float far = 1.0 / (max(textureLod(nearImg, at, 0.0).r, 1e-4) * 40.0);
   sum += vec4(from.rgb / from.a, 1.0) * pow(far, 12.0) / (k * k);
   break;
  }
 }
 result = sum.a > 0.0 ? vec4(sum.rgb / sum.a, 1.0) : plain(uv);
}
)glsl"

#define RP_SHADED "#version 450\nconst bool shaded = true;\n"
#define RP_PLAIN "#version 450\nconst bool shaded = false;\n"

const char* kFree = RP_PLAIN RP_FREE;
const char* kFreeShaded = RP_SHADED RP_FREE;

#define RP_LOOK R"glsl(
vec3 look(sampler2D img, vec2 q, vec4 size, float how, float even) {
 if (how > 1.5) return textureLod(img, q, 0.0).rgb;
 vec2 at = q * size.xy - 0.5, tc = floor(at), f = at - tc, r = 1.0 - f;
 vec2 w0 = -0.5 * f * r * r, w3 = -0.5 * r * f * f, w12 = 1.0 - w0 - w3, m = f * (0.5 + f * (2.0 - 1.5 * f)) / w12;
 vec2 mid = (tc + 1.0) * size.zw;
 vec4 red = textureGather(img, mid, 0), green = textureGather(img, mid, 1), blue = textureGather(img, mid, 2);
 vec3 low = vec3(min(min(red.x, red.y), min(red.z, red.w)), min(min(green.x, green.y), min(green.z, green.w)), min(min(blue.x, blue.y), min(blue.z, blue.w)));
 vec3 high = vec3(max(max(red.x, red.y), max(red.z, red.w)), max(max(green.x, green.y), max(green.z, green.w)), max(max(blue.x, blue.y), max(blue.z, blue.w)));
 if (all(lessThanEqual(high - low, vec3(even)))) {
  vec4 by = vec4(vec2(r.x, f.x) * f.y, vec2(f.x, r.x) * r.y);
  return vec3(dot(red, by), dot(green, by), dot(blue, by));
 }
 vec2 t0 = (tc - 0.5) * size.zw, t3 = (tc + 2.5) * size.zw, t12 = (tc + 0.5 + m) * size.zw, g = 4.0 * f * r;
 float sharp = how > 0.0 ? how : max(g.x, g.y), all = (1.0 + sharp) / (w12.x + w12.y - w12.x * w12.y);
 vec4 k = vec4(vec2(1.0 - m.x, m.x) * m.y, vec2(m.x, 1.0 - m.x) * (1.0 - m.y)) * (w12.x * w12.y * all) - vec4(vec2(r.x, f.x) * f.y, vec2(f.x, r.x) * r.y) * sharp;
 vec3 c = textureLod(img, vec2(t12.x, t0.y), 0.0).rgb * (w12.x * w0.y * all) + textureLod(img, vec2(t12.x, t3.y), 0.0).rgb * (w12.x * w3.y * all) +
          textureLod(img, vec2(t0.x, t12.y), 0.0).rgb * (w0.x * w12.y * all) + textureLod(img, vec2(t3.x, t12.y), 0.0).rgb * (w3.x * w12.y * all) + vec3(dot(red, k), dot(green, k), dot(blue, k));
 return clamp(c, low, high);
}
)glsl"

#define RP_GEN R"glsl(
layout(set=0,binding=0) uniform sampler2D comp;
layout(set=0,binding=1) uniform sampler2D covImg;
layout(set=0,binding=2) uniform sampler2D sceneImg;
layout(set=0,binding=3) uniform sampler2D nearImg;
layout(set=0,binding=4) uniform sampler2D tileImg;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
layout(push_constant) uniform P { vec4 x; vec4 y; vec4 z; vec4 rect; vec4 inside; vec4 which; vec4 size; } p;
bool tint = p.which.w > 7.5, srgb = mod(p.which.w, 8.0) > 3.5;
float how = mod(p.which.w, 4.0);
vec3 seen_from(vec2 q) { return vec3(p.x.x, p.y.x, p.z.x) * q.x + (vec3(p.x.y, p.y.y, p.z.y) * q.y + vec3(p.x.z, p.y.z, p.z.z)); }
vec2 moved(vec2 q, vec3 from, float w) {
 vec3 g = vec3(p.x.w, p.y.w, p.z.w) * w + from;
 return g.z > -1e-3 ? q : g.xy / g.z;
}
ivec2 held = ivec2(-1), nearLast = textureSize(nearImg, 0) - 1;
float kept = 0.0;
float near(vec2 q) {
 ivec2 c = clamp(ivec2(q * vec2(nearLast + 1)), ivec2(0), nearLast);
 if (c != held) kept = texelFetch(nearImg, c, 0).r;
 held = c;
 return kept;
}
ivec2 tileAt = ivec2(0);
vec2 tileHeld = vec2(0.0);
int marks(ivec2 c) { return int((c >> 4) == tileAt ? tileHeld.g : texelFetch(tileImg, c >> 4, 0).g); }
float covered(vec2 to) {
 if (to != clamp(to, 0.0, 1.0)) return 1.0;
 tileAt = min(ivec2(to * p.size.xy), ivec2(p.size.xy) - 1) >> 4;
 tileHeld = texelFetch(tileImg, tileAt, 0).rg;
 return tileHeld.g < 7.5 ? 0.0 : textureLod(covImg, to, 0.0).r;
}
vec2 source(vec2 to) {
 if (p.which.y > 0.5) return to;
 float was = tileHeld.r, w;
 vec2 q = to + to - moved(to, seen_from(to), was);
 w = near(q);
 q += to - moved(q, seen_from(q), w);
 was = w;
 w = near(q);
 vec2 next = q + to - moved(q, seen_from(q), w);
 was = w;
 w = near(next);
 vec3 from = seen_from(next);
 vec2 a = moved(next, from, w);
 if (w == was) return next + to - a;
 vec2 b = moved(next, from, was), gap = abs(a - b) * p.size.xy;
 if (max(gap.x, gap.y) > 0.7) {
  next += to - (w > was ? a : b);
  return next;
 }
 return next + to - a;
}
)glsl"

#define RP_SHOW R"glsl(
void main() {
 vec2 tv = uv * p.rect.xy + p.rect.zw;
 float cov = covered(tv);
 if (cov > 0.996) { result = textureLod(comp, uv, 0.0); return; }
 vec3 c = scene(tv);
 if (cov >= 0.004) c = clamp(textureLod(comp, uv, 0.0).rgb + (c - still(tv)) * (1.0 - cov), 0.0, 1.0);
 result = vec4(tint ? c * vec3(1.0, 0.6, 0.6) : c, 1.0);
}
)glsl"

#define RP_GEN_ORDER RP_LOOK RP_ENC RP_GEN R"glsl(
vec3 seen(vec2 q) { return p.which.z > 0.5 ? texelFetch(sceneImg, ivec2(q * p.size.xy), 0).rgb : look(sceneImg, q, p.size, how, srgb ? 0.0 : 0.004); }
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
  if (far > 0.0 && ids == vec4(0.0)) at = mix(at, look(freeImg, q, vec4(textureSize(freeImg, 0), 1.0 / vec2(textureSize(freeImg, 0))), how, srgb ? 0.0 : 0.004) * will, far);
  if (any(greaterThan(by, vec3(1.02)))) at = as_beside(at, q, spots ? textureLod(spotImg, q, 0.0)[which] : 1.0);
 }
 return enc(at, srgb);
}
)glsl" RP_SHOW

const char* kGenBehind = RP_PLAIN RP_BEHIND;
const char* kGenBehindShaded = RP_SHADED RP_BEHIND;

const char* kGenMoving = R"glsl(#version 450
)glsl" RP_LOOK RP_ENC R"glsl(
layout(set=1,binding=0) uniform sampler2D comp;
layout(set=1,binding=1) uniform sampler2D covImg;
layout(set=1,binding=2) uniform sampler2D sceneImg;
layout(set=1,binding=3) uniform sampler2D nearImg;
layout(set=1,binding=4) uniform sampler2D depthImg;
layout(set=1,binding=5) uniform sampler2D idImg;
layout(set=1,binding=8) uniform sampler2D stillImg;
layout(location=0) in vec4 was;
layout(location=1) in vec4 stay;
layout(location=0) out vec4 result;
layout(push_constant) uniform P { vec4 r0; vec4 r1; vec4 t; vec4 rect; vec4 view; vec4 how; } p;
)glsl" RP_BESIDE R"glsl(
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
vec4 whole_at(vec2 at) { return all(mine(at)) ? vec4(textureLod(sceneImg, at, 0.0).rgb, 1.0) : vec4(0.0); }
void main() {
 vec2 tv = (gl_FragCoord.xy / vec2(textureSize(comp, 0)) - p.rect.xy) / p.rect.zw;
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
  bool deep = max(id.g, p.how.w) < 0.75;
  for (int k = 0; k < 4 && deep; k++) {
   vec2 q = there + (vec2(k & 1, k >> 1) * 3.0 - 1.5) / vec2(textureSize(idImg, 0));
   vec2 i = textureLod(idImg, q, 0.0).rg;
   deep = i.r > 0.0 && i.g < 0.75 && abs(i.r - p.how.y) > 0.002 && textureLod(depthImg, q, 0.0).r < z - 5e-5;
  }
  if (deep && p.how.w < 0.1) discard;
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
  vec2 hop = max(1.0, float(textureSize(sceneImg, 0).y) / 720.0) / vec2(textureSize(sceneImg, 0));
  vec4 first = vec4(0.0);
  for (int k = 0; k < 2 && sum.a < 0.99; k++) {
   vec2 way = k > 0 ? vec2(hop.x, 0.0) : vec2(0.0, hop.y);
   vec4 a = vec4(0.0), b = vec4(0.0);
   for (float r = 2.0; r < 40.0 && min(a.a, b.a) == 0.0; r *= 1.6) {
    if (a.a == 0.0) a = whole_at(at - way * r);
    if (b.a == 0.0) b = whole_at(at + way * r);
   }
   if (first.a == 0.0) first = a.a > 0.0 ? a : b;
   if (min(a.a, b.a) > 0.0) sum += vec4((a.rgb + b.rgb) * 0.5, 1.0) * (1.0 - sum.a);
  }
  if (p.how.w < 0.75) {
   sum += own(there, none) * (1.0 - min(sum.a, 1.0));
   sum += first * (1.0 - min(sum.a, 1.0));
  }
 }
 if (!clean && sum.a < 0.004) discard;
 bool srgb = mod(p.t.w, 8.0) > 3.5;
 float how = mod(p.t.w, 4.0);
 vec3 c = enc(clean || (sum.a > 0.99 && others == 0.0) ? look(sceneImg, at, vec4(textureSize(sceneImg, 0), 1.0 / vec2(textureSize(sceneImg, 0))), how, srgb ? 0.0 : 0.004) : sum.rgb / sum.a, srgb);
 if (clean || p.how.w < 0.75) sum.a = 1.0;
 if (p.t.w > 7.5) c *= vec3(0.6, 1.0, 0.6);
 if (cov >= 0.004) c = clamp(texelFetch(comp, ivec2(gl_FragCoord.xy), 0).rgb + (c - enc(textureLod(stillImg, tv, 0.0).rgb, srgb)) * (1.0 - cov), 0.0, 1.0);
 result = vec4(c, 1.0) * sum.a;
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
layout(push_constant) uniform P { vec4 curve; } p;
const vec3 kWeight = vec3(0.298912, 0.586611, 0.114478);
vec3 shown(vec3 c) {
 c *= p.curve.x;
 float a = dot(c, kWeight) + 0.001, m = p.curve.z * a;
 return min(c * m * (m / (p.curve.y * p.curve.y) + 1.0) / (m + 1.0) / a, 1.0);
}
void main() {
 ivec2 at = ivec2(gl_FragCoord.xy);
 vec3 scene = texelFetch(sceneImg, at, 0).rgb, now = texelFetch(nowImg, at, 0).rgb, then = texelFetch(thenImg, at, 0).rgb;
 result = vec4(scene, 1.0);
 if (now == then) return;
 vec3 was = shown(now);
 result.rgb = clamp(scene + (shown(then) - was) * min(1.0, (dot(scene, kWeight) + 0.02) / (dot(was, kWeight) + 0.02)), 0.0, 1.0);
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

// a render target of the generation passes (GENERAL once drawn)
struct Target {
    Image img;
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer fb = VK_NULL_HANDLE;
    VkRect2D used{};
};

using Push = moving::Push;

struct Grid {
    uint32_t at[80][4] = {};
};

struct Pair {
    Image img[2];
    VkImageView view[2] = {};
    VkFramebuffer fb = VK_NULL_HANDLE, first = VK_NULL_HANDLE;
    uint32_t width = 0, height = 0;
};

struct Cam {
    scene_camera::View view{};
    uint64_t frame = 0;
    bool valid = false;
};

enum Skip { STILL, CUT, NO_CAMERA, NO_SCENE, OTHER_PICTURE, SKIPS };

struct Motion {
    float axis[3] = {}, angle = 0, move[3] = {};
    bool known = false, on = false;
    Skip why = NO_CAMERA;
};

struct Part {
    Surface* from = nullptr;
    uint64_t seq = 0;
    Image copy;
    bool copied = false;
    Image* now() { return copied ? &copy : from && from->img.image && !from->evicted && from->writeSeq == seq ? &from->img : nullptr; }
};

struct State {
    std::atomic<bool> enabled{false};
    std::mutex mu;
    Cam after, now, before;
    // the window-sized pictures handed to the present thread: real copies and generated ones (3 sets:
    // record()'s images stay unchanged until it was called twice more)
    Image real[3], gen[3][3];
    VkImageView realView[3]{}, genView[3][3]{};
    VkFramebuffer genFb[3][3]{}, movingFb[3][3]{};
    int next = 0, sets = 3, multiplier = 2;
    uint32_t w = 0, h = 0;
    Image scene, depth;
    bool rests = false;
    uint64_t sceneFrame = ~0ull, endingFrame = ~0ull, clearedFrame = ~0ull;
    Surface *endingColor = nullptr, *endingDepth = nullptr;
    uint32_t sceneAddr = 0, tvAddr = 0, drcAddr = 0;
    VkRenderPass pass = VK_NULL_HANDLE, nearPass = VK_NULL_HANDLE, scenePass = VK_NULL_HANDLE, idPass = VK_NULL_HANDLE, idAgainPass = VK_NULL_HANDLE, movingPass = VK_NULL_HANDLE, lightPass = VK_NULL_HANDLE;
    VkFormat sceneFormat = VK_FORMAT_UNDEFINED;
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    struct Made { const char* src; VkRenderPass pass; VkPipeline pipe; };
    std::vector<Made> pipelines;
    VkSampler nearest = VK_NULL_HANDLE;
    Target hudMask, nearer, tiles, tilesAround, ids, free, again, then;
    Pair maps, lit, deep;
    Part light, normals;
    Image bare;
    uint64_t litFrame = ~0ull;
    std::vector<VkRect2D> litAreas;
    Grid kept;
    VkRenderPass castPass = VK_NULL_HANDLE, litPass = VK_NULL_HANDLE, coverPass = VK_NULL_HANDLE, deepPass = VK_NULL_HANDLE;
    Image order;
    VkImageView orderView = VK_NULL_HANDLE;
    uint64_t generated = 0, withCoverage = 0, skipped[SKIPS] = {};
    VkQueryPool queries = VK_NULL_HANDLE;
    uint64_t timeMask = ~0ull;
    bool timed[3] = {};
    uint64_t asked = 0;
    double gpuMs = 0;
    int gpuSamples = 0;
} S;

VkShaderModule module(const char* src, bool vertex, uint64_t* journalIdOut) {
    std::vector<uint32_t> spirv;
    std::string log;
    if (!compile_glsl(src, vertex, spirv, log)) {
        LOG("[framegen] shader failed: %s", log.c_str());
        return VK_NULL_HANDLE;
    }
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = spirv.size() * 4;
    ci.pCode = spirv.data();
    VkShaderModule m = VK_NULL_HANDLE;
    const uint64_t journalId = compile_journal::module_id(spirv.data(), spirv.size() * 4);
    if (journalIdOut) *journalIdOut = journalId;
    if (compile_journal::left_out(compile_journal::kModule, journalId)) return VK_NULL_HANDLE;
    VkResult r;
    {
        compile_journal::Scope journal(compile_journal::kModule, journalId);
        r = vkCreateShaderModule(R.device, &ci, nullptr, &m);
    }
    if (r != VK_SUCCESS) return VK_NULL_HANDLE;
    return m;
}

constexpr VkFormat kOrderFormat = VK_FORMAT_D32_SFLOAT;

VkRenderPass create_pass(VkFormat format, bool shown, bool cleared = false, bool ordered = false, bool again = false) {
    VkAttachmentDescription both[2]{};
    VkAttachmentDescription& a = both[0];
    a.format = format;
    a.samples = VK_SAMPLE_COUNT_1_BIT;
    a.loadOp = cleared ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.finalLayout = shown ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;  // read by the present thread
    if (again) a.initialLayout = a.finalLayout;
    VkAttachmentDescription& z = both[1];
    z.format = kOrderFormat;
    z.samples = VK_SAMPLE_COUNT_1_BIT;
    z.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    z.storeOp = z.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    z.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    z.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    const VkAttachmentReference zref{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sp{};
    sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sp.colorAttachmentCount = 1;
    sp.pColorAttachments = &ref;
    if (ordered) sp.pDepthStencilAttachment = &zref;
    VkSubpassDependency deps[4] = {
        // the present thread's earlier read of the image, before it is written again
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0},
        // the sampled images were written by earlier passes and copies
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
         VK_ACCESS_SHADER_READ_BIT, 0},
        {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
         VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0},
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
         VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, 0}};
    VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rp.attachmentCount = ordered ? 2 : 1;
    rp.pAttachments = both;
    rp.subpassCount = 1;
    rp.pSubpasses = &sp;
    rp.dependencyCount = ordered ? 4 : 3;
    rp.pDependencies = deps;
    VkRenderPass pass = VK_NULL_HANDLE;
    VK_CHECK(vkCreateRenderPass(R.device, &rp, nullptr, &pass));
    return pass;
}

constexpr int kInputs = 13;
constexpr VkFormat kLitFormats[2] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM}, kDeepFormats[2] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8_UNORM};
VkRenderPass shade_pass(uint32_t colors, const VkFormat* formats);

void make_pass() {
    if (S.pass) return;
    S.pass = create_pass(VK_FORMAT_R8G8B8A8_UNORM, true);
    S.nearPass = create_pass(VK_FORMAT_R16G16_SFLOAT, false);
    S.idPass = create_pass(VK_FORMAT_R8G8_UNORM, false, true);
    S.idAgainPass = create_pass(VK_FORMAT_R8G8_UNORM, false, true, false, true);
    S.movingPass = create_pass(VK_FORMAT_R8G8B8A8_UNORM, true, false, true);
    S.castPass = shade_pass(0, &kOrderFormat);
    S.litPass = shade_pass(2, kLitFormats);
    S.coverPass = shade_pass(1, kLitFormats);
    S.deepPass = shade_pass(2, kDeepFormats);
    VkDescriptorSetLayoutBinding b[kInputs + 1];
    for (uint32_t i = 0; i < kInputs; i++) b[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo dci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    b[kInputs] = {kInputs, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    dci.bindingCount = kInputs + 1;
    dci.pBindings = b;
    VK_CHECK(vkCreateDescriptorSetLayout(R.device, &dci, nullptr, &S.dsl));
    VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo lci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    lci.setLayoutCount = 1;
    lci.pSetLayouts = &S.dsl;
    lci.pushConstantRangeCount = 1;
    lci.pPushConstantRanges = &push;
    VK_CHECK(vkCreatePipelineLayout(R.device, &lci, nullptr, &S.layout));

    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = si.minFilter = VK_FILTER_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod = 0;
    VK_CHECK(vkCreateSampler(R.device, &si, nullptr, &S.nearest));
    moving::use({S.idPass, S.movingPass, S.dsl, kId, kGenMoving, S.castPass, kCast, kCastAgain});
}

// a full-screen pass's pipeline (the shared render pass and layout) for fragment shader `src`
VkPipeline create_pipeline(const char* src, VkRenderPass pass, uint32_t outputs = 1) {
    uint64_t vsId, fsId;
    VkShaderModule vs = module(kVertex, true, &vsId), fs = module(src, false, &fsId);
    if (!vs || !fs) {
        if (vs) vkDestroyShaderModule(R.device, vs, nullptr);
        if (fs) vkDestroyShaderModule(R.device, fs, nullptr);
        return VK_NULL_HANDLE;
    }
    VkPipelineShaderStageCreateInfo stages[2]{};
    for (int i = 0; i < 2; i++) {
        stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        stages[i].module = i ? fs : vs;
        stages[i].pName = "main";
    }
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend[8]{};
    blend[0].colorWriteMask = blend[1].colorWriteMask = 15;
    if (src == kCover) blend[1].colorWriteMask = 0;
    if (src == kSpot) blend[0].colorWriteMask = 0, blend[1] = {VK_TRUE, VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ZERO, VK_BLEND_OP_ADD, VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_FACTOR_ZERO, VK_BLEND_OP_ADD, 15};
    VkPipelineDepthStencilStateCreateInfo zs{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    VkPipelineColorBlendStateCreateInfo bs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    bs.attachmentCount = pass == S.litPass || pass == S.deepPass ? 2 : outputs;
    bs.pAttachments = blend;
    VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    ds.dynamicStateCount = 2;
    ds.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo ci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    ci.stageCount = 2;
    ci.pStages = stages;
    ci.pVertexInputState = &vi;
    ci.pInputAssemblyState = &ia;
    ci.pViewportState = &vp;
    ci.pRasterizationState = &rs;
    ci.pMultisampleState = &ms;
    zs.depthWriteEnable = src == kLightDeep;
    zs.depthTestEnable = pass == S.movingPass || zs.depthWriteEnable;
    zs.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    ci.pDepthStencilState = &zs;
    ci.pColorBlendState = &bs;
    ci.pDynamicState = &ds;
    ci.layout = S.layout;
    ci.renderPass = pass;
    const uint64_t stageIds[2]{vsId, fsId};
    const uint64_t journalId = compile_journal::pipeline_id(stageIds, 2);
    VkPipeline pipe = VK_NULL_HANDLE;
    if (!compile_journal::left_out(compile_journal::kPipeline, journalId)) {
        VkResult r;
        {
            compile_journal::Scope journal(compile_journal::kPipeline, journalId);
            r = create_graphics_pipeline(&ci, &pipe);
        }
        if (r != VK_SUCCESS) pipe = VK_NULL_HANDLE;
    }
    vkDestroyShaderModule(R.device, vs, nullptr);
    vkDestroyShaderModule(R.device, fs, nullptr);
    return pipe;
}

VkPipeline pipeline_for(const char* src, VkRenderPass pass, uint32_t outputs = 1) {
    for (auto& made : S.pipelines)
        if (made.src == src && made.pass == pass) return made.pipe;
    VkPipeline pl = create_pipeline(src, pass, outputs);
    if (pl) S.pipelines.push_back({src, pass, pl});
    return pl;
}

void release_images() {
    for (int i = 0; i < 3; i++) {
        for (int k = 0; k < 3; k++) {
            for (VkFramebuffer* fb : {&S.genFb[i][k], &S.movingFb[i][k]}) {
                if (*fb) vkDestroyFramebuffer(R.device, *fb, nullptr);
                *fb = VK_NULL_HANDLE;
            }
            if (S.genView[i][k]) vkDestroyImageView(R.device, S.genView[i][k], nullptr);
            if (S.gen[i][k].image) vmaDestroyImage(R.vma, S.gen[i][k].image, S.gen[i][k].alloc);
            S.genView[i][k] = VK_NULL_HANDLE;
            S.gen[i][k] = Image{};
        }
        if (S.realView[i]) vkDestroyImageView(R.device, S.realView[i], nullptr);
        if (S.real[i].image) vmaDestroyImage(R.vma, S.real[i].image, S.real[i].alloc);
        S.realView[i] = VK_NULL_HANDLE;
        S.real[i] = Image{};
    }
    if (S.orderView) vkDestroyImageView(R.device, S.orderView, nullptr);
    if (S.order.image) vmaDestroyImage(R.vma, S.order.image, S.order.alloc);
    S.orderView = VK_NULL_HANDLE;
    S.order = Image{};
    S.w = S.h = 0;
}

void image_barrier(VkCommandBuffer cmd, VkImage img, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags srcStage,
                   VkAccessFlags srcAccess, VkPipelineStageFlags dstStage, VkAccessFlags dstAccess) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.oldLayout = from;
    b.newLayout = to;
    b.srcAccessMask = srcAccess;
    b.dstAccessMask = dstAccess;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

void release_target(Target& t) {
    if (t.fb) vkDestroyFramebuffer(R.device, t.fb, nullptr);
    if (t.view) vkDestroyImageView(R.device, t.view, nullptr);
    if (t.img.image) vmaDestroyImage(R.vma, t.img.image, t.img.alloc);
    t = Target{};
}

// a target of w x h (recreated when the size changes; the GPU may still read the old one:
// it is released once the frame is done)
bool ensure_target(Target& t, uint32_t w, uint32_t h, VkFormat format, VkRenderPass pass) {
    if (t.img.image && t.img.width == w && t.img.height == h && t.img.format == format) return true;
    if (t.img.image) {
        Target old = t;
        on_complete([old]() mutable { release_target(old); });
        t = Target{};
    }
    if (!create_image(t.img, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D,
                      format, w, h, 1, 1, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, false, false, false))
        return false;
    t.view = make_view(t.img, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
    VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fi.renderPass = pass;
    fi.attachmentCount = 1;
    fi.pAttachments = &t.view;
    fi.width = w;
    fi.height = h;
    fi.layers = 1;
    VK_CHECK(vkCreateFramebuffer(R.device, &fi, nullptr, &t.fb));
    return true;
}

struct Input {
    VkImageView view;
    VkSampler sampler;
    VkImageLayout layout;
};
struct Draw {
    VkPipeline pipe;
    const Push* push;
};
VkDescriptorSet inputs(const std::vector<Input>& in, const Upload* block = nullptr, VkDeviceSize size = 0) {
    VkDescriptorSet set = alloc_descriptor_set(S.dsl);
    VkDescriptorImageInfo ii[kInputs];
    VkWriteDescriptorSet wr[kInputs + 1]{};
    for (int k = 0; k < kInputs; k++) {
        const Input& x = in[k < (int)in.size() ? k : 0];  // unused bindings get the first input
        ii[k] = {x.sampler, x.view, x.layout};
        wr[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        wr[k].dstSet = set;
        wr[k].dstBinding = (uint32_t)k;
        wr[k].descriptorCount = 1;
        wr[k].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        wr[k].pImageInfo = &ii[k];
    }
    VkDescriptorBufferInfo bi;
    if (block) {
        bi = {block->buf, block->offset, size};
        wr[kInputs] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, (uint32_t)kInputs, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &bi, nullptr};
    }
    vkUpdateDescriptorSets(R.device, block ? kInputs + 1 : kInputs, wr, 0, nullptr);
    return set;
}
void begin(VkCommandBuffer cmd, VkRenderPass pass, VkFramebuffer fb, uint32_t w, uint32_t h, const VkRect2D* area = nullptr) {
    VkClearValue clear[2]{};
    clear[1].depthStencil.depth = 1;
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = pass;
    bi.framebuffer = fb;
    bi.renderArea = area ? *area : VkRect2D{{0, 0}, {w, h}};
    bi.clearValueCount = 2;
    bi.pClearValues = clear;
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport vp{0, 0, (float)w, (float)h, 0, 1};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &bi.renderArea);
}
void cover(VkCommandBuffer cmd, VkDescriptorSet set, const Draw& d) {
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.layout, 0, 1, &set, 0, nullptr);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, d.pipe);
    vkCmdPushConstants(cmd, S.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof *d.push, d.push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
}
void cover(VkCommandBuffer cmd, VkDescriptorSet set, const Draw& d, const std::vector<VkRect2D>& areas) {
    for (size_t n = 0; n < areas.size(); n++) {
        vkCmdSetScissor(cmd, 0, 1, &areas[n]);
        if (n) vkCmdDraw(cmd, 3, 1, 0, 0);
        else cover(cmd, set, d);
    }
}
void run_pass(VkCommandBuffer cmd, const char* what, VkRenderPass pass, const Target& to, const std::vector<Input>& in, const Draw& d, const Upload* block = nullptr, VkDeviceSize size = 0) {
    const ProfName name(what);
    begin(cmd, pass, to.fb, to.img.width, to.img.height);
    cover(cmd, inputs(in, block, size), d);
    vkCmdEndRenderPass(cmd);
}

struct Parts {
    std::vector<VkRect2D> near, far;
};
void run_parts(VkCommandBuffer cmd, const char* what, VkRenderPass pass, const Target& to, const std::vector<Input>& in, const Draw& near, VkPipeline far, const Parts& parts, const Upload* block = nullptr, VkDeviceSize size = 0) {
    const ProfName name(what);
    begin(cmd, pass, to.fb, to.img.width, to.img.height);
    const VkDescriptorSet set = inputs(in, block, size);
    cover(cmd, set, near, parts.near);
    cover(cmd, set, {far, near.push}, parts.far);
    vkCmdEndRenderPass(cmd);
}

bool take(Image& kept, Image& from) {
    if (from.type != VK_IMAGE_TYPE_2D || from.depth != 1 || from.layers != 1 || from.mips != 1 || from.cube) return false;
    if (kept.image && (kept.width != from.width || kept.height != from.height || kept.format != from.format || kept.usage != from.usage)) {
        retire_image(kept);
        kept = Image{};
    }
    if (!kept.image && !create_image(kept, from.type, from.viewType, from.format, from.width, from.height, 1, 1, 1, from.usage, false, true,
                                     (from.aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0)) {
        kept = Image{};
        return false;
    }
    end_pass();
    std::swap(kept, from);
    kept.lastPass = from.lastPass = {};
    return true;
}

bool keep(Image& kept, Image& from, VkImageAspectFlags aspect, const std::vector<VkRect2D>* areas = nullptr) {
    const bool depth = aspect == VK_IMAGE_ASPECT_DEPTH_BIT;
    if (kept.image && (kept.width != from.width || kept.height != from.height || kept.format != from.format)) {
        retire_image(kept);
        kept = Image{};
    }
    if (!kept.image && !create_image(kept, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, from.format, from.width, from.height, 1, 1, 1,
                                     VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | (depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT), false, depth,
                                     (from.aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0)) {
        kept = Image{};
        return false;
    }
    prepare(from, Use::COPY_SRC);
    prepare(kept, Use::COPY_DST);
    const std::vector<VkRect2D> whole{{{0, 0}, {from.width, from.height}}};
    std::vector<VkImageCopy> copies;
    for (const VkRect2D& a : areas ? *areas : whole) {
        VkImageCopy& r = copies.emplace_back();
        r.srcSubresource = r.dstSubresource = {aspect, 0, 0, 1};
        r.srcOffset = r.dstOffset = {a.offset.x, a.offset.y, 0};
        r.extent = {a.extent.width, a.extent.height, 1};
    }
    vkCmdCopyImage(command_buffer(), from.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, kept.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, (uint32_t)copies.size(), copies.data());
    return true;
}

#include "reproj_shading.h"
}  // namespace

bool enabled() { return S.enabled; }
Image& scene_depth() { return S.depth; }
bool copy_into(Image& kept, Image& from, VkImageAspectFlags aspect) {
    const between::Pictures p = between::pictures();
    const ProfName name(&kept == p.before ? "light before" : &kept == p.after ? "light after" : aspect == VK_IMAGE_ASPECT_DEPTH_BIT ? "depth before" : "read by see-through things");
    return keep(kept, from, aspect);
}
int multiplier() { return S.multiplier; }
int real_slot(int steps) { return steps > 2 ? 1 : 0; }
void set_enabled(bool on, int multiplier) {
    S.enabled = on;
    S.multiplier = multiplier > 2 ? 4 : 2;
    LOG("[framegen] built-in %d fps generation %s", real60::pictures(30) * S.multiplier, on ? "on" : "off");
}

void note_camera(const scene_camera::View& v) {
    std::lock_guard<std::mutex> lk(S.mu);
    if (S.after.frame != R.frame + 1) {
        S.before = S.now;
        S.now = S.after;
    }
    S.after = {v, R.frame + 1, true};
}

void picture_from(uint32_t addr, bool tv) { (tv ? S.tvAddr : S.drcAddr) = addr; }

static bool rests() {
    using Clock = std::chrono::steady_clock;
    static Clock::time_point last{}, until{};
    static uint64_t frame = ~0ull;
    static double mean = 1.0 / 30, rest = 60;
    static bool resting = false;
    const Clock::time_point now = Clock::now();
    const double passed = std::chrono::duration<double>(now - std::exchange(last, now)).count();
    if (std::exchange(frame, R.frame) + 1 != R.frame) {
        if (resting && now >= until) resting = false, mean = 1.0 / 30;
        return resting;
    }
    if (resting) return true;
    if (waited_for_shaders()) return false;
    mean += (std::min(passed, 0.05) - mean) * 0.01;
    if (mean < 0.036) return false;
    LOG("[framegen] %.1f real pictures a second: moving shadows, dust and water rest until the next place, at least %.0f s", 1 / mean, rest);
    until = now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(rest));
    rest = std::min(2 * rest, 300.0);
    return resting = true;
}

bool affordable() {
    static uint64_t frame = ~0ull;
    static bool fine = true;
    if (frame != R.frame) frame = R.frame, fine = !S.rests;
    return fine;
}

void lit(Surface* picture, Surface* light, Surface* normals) {
    if (!S.enabled || !affordable() || !picture || !picture->img.image || picture->img.type != VK_IMAGE_TYPE_2D || !light->img.image || !normals->img.image || light->img.type != VK_IMAGE_TYPE_2D || normals->img.type != VK_IMAGE_TYPE_2D) return;
    scene_camera::View view;
    {
        std::lock_guard<std::mutex> lk(S.mu);
        const Cam& cam = S.after.frame == R.frame ? S.after : S.now;
        if (!cam.valid || cam.frame != R.frame) return;
        view = cam.view;
    }
    float along[3];
    const uint32_t w = picture->img.width, h = picture->img.height;
    if (!fits(w, h)) return;
    S.kept = Grid{};
    for (const moving::Cast& c : moving::may_cast(along)) add_cells(S.kept, c, along, view, w, h, 32 * std::max(1.0f, (float)h / 720.0f));
    S.litAreas = areas_of(S.kept, w, h);
    if (S.litAreas.empty()) return;
    const ProfName name("shadow parts");
    if (!keep(S.bare, picture->img, VK_IMAGE_ASPECT_COLOR_BIT, &S.litAreas)) return;
    S.light.from = light, S.light.seq = light->writeSeq, S.light.copied = false;
    S.normals.from = normals, S.normals.seq = normals->writeSeq, S.normals.copied = false;
    S.litFrame = R.frame;
}

void drawn_into(Surface* const* colors) {
    if (S.litFrame != R.frame) return;
    for (Part* p : {&S.light, &S.normals}) {
        if (p->copied || std::find(colors, colors + 8, p->from) == colors + 8) continue;
        const ProfName name("shadow parts");
        p->copied = keep(p->copy, p->from->img, VK_IMAGE_ASPECT_COLOR_BIT, &S.litAreas);
    }
}

static void drop_shading() {
    if (!low_memory() || S.litFrame == ~0ull || R.frame - S.litFrame < 300) return;
    S.litFrame = ~0ull;
    for (Pair* p : {&S.maps, &S.lit, &S.deep}) {
        if (p->img[0].image) on_complete([old = *p]() mutable { release_pair(old); });
        *p = Pair{};
    }
    for (Image* kept : {&S.light.copy, &S.normals.copy, &S.bare}) {
        if (kept->image) retire_image(*kept);
        *kept = Image{};
    }
}

void scene_done(Surface* color, Surface* depth, bool cleared, bool uncleared) {
    if (!uncleared && color && color == S.endingColor) S.clearedFrame = R.frame;
    if (!S.enabled || S.sceneFrame == R.frame) return;
    drop_shading();
    if (!color || !color->img.image || !depth->img.image || color->img.type != VK_IMAGE_TYPE_2D || color->img.width != depth->img.width ||
        color->img.height != depth->img.height)
        return;
    S.rests = rests();
    const ProfName name("3D picture");
    if (!keep(S.scene, color->img, VK_IMAGE_ASPECT_COLOR_BIT)) return;
    if (!(cleared && take(S.depth, depth->img)) && !keep(S.depth, depth->img, VK_IMAGE_ASPECT_DEPTH_BIT)) return;
    S.sceneFrame = R.frame;
    S.sceneAddr = color->addr;
    moving::scene_done(depth->addr, uncleared);
    hud_coverage_begin(color);
}

void scene_ends(Surface* color, Surface* depth) {
    if (S.enabled && color && depth && depth->addr == R.mainDepthAddr) S.endingFrame = R.frame, S.endingColor = color, S.endingDepth = depth;
}

void scene_over() {
    if (std::exchange(S.endingFrame, ~0ull) != R.frame || S.sceneFrame == R.frame || S.clearedFrame + 1 == R.frame) return;
    scene_done(S.endingColor, S.endingDepth, false, true);
    if (S.litFrame == R.frame) S.litFrame--;
}

bool resize(uint32_t w, uint32_t h) {
    release_images();
    S.next = 0;
    S.sets = S.multiplier > 2 ? 2 : 3;
    for (int i = 0; i < S.sets; i++) {
        if (!create_image(S.real[i], VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, w, h, 1, 1, 1,
                          VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, false, false, false))
            return false;
        S.realView[i] = make_view(S.real[i], VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
        for (int k = 0; k < S.multiplier - 1; k++) {
            if (!create_image(S.gen[i][k], VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, w, h, 1, 1, 1,
                              VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, false, false, false))
                return false;
            S.genView[i][k] = make_view(S.gen[i][k], VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
        }
    }
    S.w = w;
    S.h = h;
    return true;
}

int next_real() { return S.next; }
std::vector<VkImageView> real_views() { return {S.realView, S.realView + S.sets}; }

VkImageView view_of(const Image* img) {
    for (int i = 0; i < 3; i++) {
        if (img == &S.real[i]) return S.realView[i];
        for (int k = 0; k < 3; k++)
            if (img == &S.gen[i][k]) return S.genView[i][k];
    }
    return VK_NULL_HANDLE;
}

bool same_lens(const scene_camera::View& a, const scene_camera::View& b) {
    return a.znear == b.znear && a.zfar == b.zfar && std::abs(a.tanX - b.tanX) < 1e-3f * b.tanX && std::abs(a.tanY - b.tanY) < 1e-3f * b.tanY;
}

Motion motion(const Cam& from, const Cam& to, const Cam& at) {
    Motion m;
    if (!from.valid || !to.valid || from.frame + 1 != to.frame) return m;
    const scene_camera::View &a = from.view, &b = to.view, &c = at.view;
    m.why = CUT;
    if (!same_lens(a, b)) return m;
    float step[3], dist = 0, d[9];
    for (int k = 0; k < 3; k++) {
        step[k] = b.eye[k] - a.eye[k];
        dist += step[k] * step[k];
    }
    if (std::sqrt(dist) >= 0.25f * c.distance) return m;
    for (int j = 0; j < 3; j++)
        for (int k = 0; k < 3; k++) m.move[j] += c.axes[k * 3 + j] * step[k];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            d[i * 3 + j] = 0;
            for (int k = 0; k < 3; k++) d[i * 3 + j] += a.axes[k * 3 + i] * b.axes[k * 3 + j];
        }
    const float ax[3] = {d[7] - d[5], d[2] - d[6], d[3] - d[1]};
    const float l = std::sqrt(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
    const float angle = std::atan2(l * 0.5f, (d[0] + d[4] + d[8] - 1) * 0.5f);
    if (angle >= 0.5f) return m;
    if (angle > 1e-5f) {
        for (int j = 0; j < 3; j++) m.axis[j] = ax[j] / l;
        m.angle = angle;
    }
    m.why = STILL;
    m.known = true;
    m.on = m.angle > 0 || std::sqrt(dist) >= 1e-4f * c.distance;
    return m;
}

bool make_queries() {
    if (S.queries || R.props.limits.timestampPeriod <= 0) return S.queries;
    uint32_t n = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(R.pd, &n, nullptr);
    std::vector<VkQueueFamilyProperties> qf(n);
    vkGetPhysicalDeviceQueueFamilyProperties(R.pd, &n, qf.data());
    const uint32_t bits = R.queueFamily < n ? qf[R.queueFamily].timestampValidBits : 0;
    if (!bits) return false;
    S.timeMask = bits >= 64 ? ~0ull : (1ull << bits) - 1;
    VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
    qi.queryCount = 6;
    if (vkCreateQueryPool(R.device, &qi, nullptr, &S.queries) != VK_SUCCESS) S.queries = VK_NULL_HANDLE;
    return S.queries;
}

int time_begin(VkCommandBuffer cmd, int made) {
    if (!make_queries()) return -1;
    const int slot = (int)(S.asked++ % 3);
    uint64_t t[2];
    if (S.timed[slot] && vkGetQueryPoolResults(R.device, S.queries, 2 * slot, 2, sizeof t, t, sizeof t[0], VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
        S.gpuMs += ((t[1] - t[0]) & S.timeMask) * R.props.limits.timestampPeriod * 1e-6;
        if (++S.gpuSamples == 300) {
            LOG("[framegen] built-in GPU time %.2f ms per game frame (%d generated)", S.gpuMs / S.gpuSamples, made);
            S.gpuMs = 0;
            S.gpuSamples = 0;
        }
    }
    S.timed[slot] = true;
    vkCmdResetQueryPool(cmd, S.queries, 2 * slot, 2);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, S.queries, 2 * slot);
    return slot;
}

void time_end(VkCommandBuffer cmd, int slot) {
    if (slot >= 0) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, S.queries, 2 * slot + 1);
}

void hold(VkCommandBuffer cmd, const Image& from, const Image& to, const VkRect2D& area) {
    image_barrier(cmd, to.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageCopy c{};
    c.srcSubresource = c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.srcOffset = c.dstOffset = {area.offset.x, area.offset.y, 0};
    c.extent = {area.extent.width, area.extent.height, 1};
    vkCmdCopyImage(cmd, from.image, VK_IMAGE_LAYOUT_GENERAL, to.image, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    image_barrier(cmd, to.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
}

bool ensure_between(uint32_t w, uint32_t h) {
    const between::Pictures p = between::pictures();
    if (!p.before->image || p.before->width != w || p.before->height != h || p.before->format != VK_FORMAT_B10G11R11_UFLOAT_PACK32) return false;
    if (!S.lightPass) S.lightPass = create_pass(VK_FORMAT_B10G11R11_UFLOAT_PACK32, false);
    return pipeline_for(kLight, S.lightPass) && pipeline_for(kThen, S.scenePass) && ensure_target(S.again, w, h, VK_FORMAT_B10G11R11_UFLOAT_PACK32, S.lightPass) &&
           ensure_target(S.then, w, h, S.scene.format, S.scenePass);
}

Input in_between(VkCommandBuffer cmd, const Input& scene, float time) {
    const VkImageLayout read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    const between::Pictures p = between::pictures();
    std::vector<VkImageView> views;
    auto input = [&](Image& img) {
        prepare(img, Use::SAMPLED);
        views.push_back(make_view(img, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT));
        return Input{views.back(), S.nearest, read};
    };
    const bool solid = [&] {
        const ProfName name("scrolling things");
        return between::draw_solids(cmd, time);
    }();
    const Input before = input(*p.before);
    std::vector<Input> parts{before, solid ? input(*p.now) : before, solid ? input(*p.then) : before};
    Image& light = S.again.img;
    const VkRect2D all{{0, 0}, {light.width, light.height}};
    const Push how{{{solid ? 1.0f : 0.0f}}};
    auto ground = [&](VkRenderPass pass, uint32_t outputs, Image* depth) {
        const VkPipeline pipe = pipeline_for(depth ? kLightDeep : kLight, pass, outputs);
        const VkViewport view{0, 0, (float)light.width, (float)light.height, 0, 1};
        vkCmdSetViewport(cmd, 0, 1, &view);
        vkCmdSetScissor(cmd, 0, 1, &all);
        if (depth) {
            views.push_back(make_view(*depth, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_DEPTH_BIT));
            parts.push_back({views.back(), S.nearest, read});
        }
        cover(cmd, inputs(parts), {pipe, &how});
    };
    const ProfName name("light in between");
    if (!between::any_over()) {
        begin(cmd, S.lightPass, S.again.fb, light.width, light.height);
        ground(S.lightPass, 1, nullptr);
        vkCmdEndRenderPass(cmd);
        image_barrier(cmd, light.image, read, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
        light.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        light.use = Use::COLOR;
    }
    between::draw_over(cmd, light, time, ground);
    const between::Curve c = between::curve();
    const Push curve{{{c.exposure, c.white, c.key}}};
    const ProfName mist("fog and blur");
    run_pass(cmd, "3D picture in between", S.scenePass, S.then, {scene, input(between::through_mist(cmd, *p.after, 0)), input(between::through_mist(cmd, light, time))}, {pipeline_for(kThen, S.scenePass), &curve});
    prepare(S.depth, Use::SAMPLED);
    on_complete([views] {
        for (VkImageView v : views) vkDestroyImageView(R.device, v, nullptr);
    });
    return {S.then.view, R.linearClamp, read};
}

std::vector<const Image*> record(VkCommandBuffer cmd, Screen& pic, const float picRect[4], const VkRect2D& window, float upscale, bool generate, int steps) {
    std::vector<const Image*> out;
    if (!S.w) return out;
    static uint64_t recorded = 0;
    if (++recorded % 600 == 599)
        LOG("[framegen] %llu in-between frames generated (%llu with the HUD's coverage); shown as the real one: %llu nothing moves, %llu a cut, %llu no camera, %llu no 3D scene, %llu another picture shown",
            (unsigned long long)S.generated, (unsigned long long)S.withCoverage, (unsigned long long)S.skipped[STILL], (unsigned long long)S.skipped[CUT],
            (unsigned long long)S.skipped[NO_CAMERA], (unsigned long long)S.skipped[NO_SCENE], (unsigned long long)S.skipped[OTHER_PICTURE]);
    const int i = S.next;
    S.next = (S.next + 1) % S.sets;
    const Image& comp = S.real[i];
    const VkImageView compView = S.realView[i];
    out.push_back(&S.real[i]);
    if (!generate) return out;
    make_pass();
    const int made = std::clamp(steps, 2, S.multiplier) - 1, realAt = real_slot(made + 1);
    out.assign(made + 1, &S.real[i]);

    Cam now;
    Motion ahead, back;
    {
        std::lock_guard<std::mutex> lk(S.mu);
        const Cam none;
        const Cam& next = S.after.frame == S.sceneFrame + 1 ? S.after : none;
        now = next.valid ? S.now : S.after;
        const Cam& before = next.valid ? S.before : S.now;
        if (now.frame != S.sceneFrame) now = none;
        ahead = motion(now, next, now);
        back = motion(before, now, now);
    }
    auto time_of = [&](int k) {
        const int slot = k < realAt ? k : k + 1;
        return (float)(slot - realAt) / (float)(made + 1);
    };
    const uint32_t picAddr = &pic == &R.tv ? S.tvAddr : S.drcAddr;
    const bool scene = S.sceneFrame + 1 == R.frame && S.scene.image && S.depth.image && pic.img.image;
    const moving::Found found = scene && S.sceneAddr == picAddr && (ahead.known || back.known) ? moving::gather(S.sceneFrame, now.view.eye, 2 * now.view.tanY / (float)S.scene.height, time_of(0) < 0 ? 2 : 1) : moving::Found{};
    const between::Found mixed = scene && S.sceneAddr == picAddr && (ahead.known || back.known) ? between::gather(S.sceneFrame, time_of(0) < 0 ? 2 : 1, ahead.known && back.known) : between::Found{};
    Shading shade;
    Image *const light = S.light.now(), *const normals = S.normals.now();
    auto fits_scene = [&](const Image* i) { return i && i->width == S.scene.width && i->height == S.scene.height; };
    if (found.count) {
        shade.now = moving::shades(S.sceneFrame, now.view.eye, 2 * now.view.tanY / (float)S.scene.height, time_of(0) < 0 ? 2 : 1);
        shade.on = R.features.independentBlend && shade.now.any() && S.litFrame == S.sceneFrame && fits_scene(light) && fits_scene(normals) && fits_scene(&S.bare);
    }
    ahead.on |= ahead.known && (found.ahead || mixed.ahead);
    back.on |= back.known && (found.back || mixed.back);
    bool wanted[3] = {}, any = false;
    for (int k = 0; k < made; k++) {
        const Motion& m = time_of(k) < 0 ? back : ahead;
        wanted[k] = scene && S.sceneAddr == picAddr && m.on;
        any |= wanted[k];
        if (!wanted[k]) S.skipped[!scene ? NO_SCENE : S.sceneAddr != picAddr ? OTHER_PICTURE : m.why]++;
    }
    if (!any) return out;
    const float tanX = now.view.tanX, tanY = now.view.tanY, znear = now.view.znear, zfar = now.view.zfar;
    static const float hudThreshold = getenv("PAINTSPLASH_FRAMEGEN_HUD") ? (float)atof(getenv("PAINTSPLASH_FRAMEGEN_HUD")) : 3.0f / 255.0f;
    static const bool tint = getenv("PAINTSPLASH_FRAMEGEN_TINT") != nullptr;
    const uint32_t tw = S.scene.width, th = S.scene.height, nw = (tw + 1) / 2, nh = (th + 1) / 2;
    const uint32_t mw = std::max(1u, (pic.img.width + 3) / 4), mh = std::max(1u, (pic.img.height + 3) / 4);
    const uint32_t bw = (nw + 7) / 8, bh = (nh + 7) / 8;
    Image* cov = hud_coverage(S.sceneFrame);
    if (S.sceneFormat != S.scene.format) {
        std::erase_if(S.pipelines, [](const auto& p) {
            if (p.src != kFree && p.src != kFreeShaded && p.src != kThen) return false;
            on_complete([pipe = p.pipe] { vkDestroyPipeline(R.device, pipe, nullptr); });
            return true;
        });
        if (S.scenePass) on_complete([pass = S.scenePass] { vkDestroyRenderPass(R.device, pass, nullptr); });
        S.scenePass = create_pass(S.scene.format, false);
        S.sceneFormat = S.scene.format;
    }
    const VkPipeline tileFar = pipeline_for(kTilesFar, S.nearPass), aroundFar = pipeline_for(kTilesAroundFar, S.nearPass), nearPipe = pipeline_for(kNear, S.nearPass), nearFree = pipeline_for(kNearFree, S.nearPass), tilePipe = pipeline_for(kTiles, S.nearPass), aroundPipe = pipeline_for(kTilesAround, S.nearPass),
                     freePipe = pipeline_for(kFree, S.scenePass), genPipe = pipeline_for(kGen, S.pass), genMoving = pipeline_for(kGenBehind, S.movingPass),
                     maskPipe = cov ? VK_NULL_HANDLE : pipeline_for(kHudMask, S.pass);
    for (auto [src, pass] : {std::pair{kCover, S.litPass}, {kCover, S.coverPass}, {kSpot, S.litPass}, {kDeep, S.deepPass}, {kFreeShaded, S.scenePass}, {kGenBehindShaded, S.movingPass}})
        shade.on = pipeline_for(src, pass) && shade.on;
    if (!nearPipe || !nearFree || !tilePipe || !aroundPipe || !tileFar || !aroundFar || !freePipe || !genPipe || !genMoving || (!cov && !maskPipe)) return out;
    if (!ensure_target(S.nearer, nw, nh, VK_FORMAT_R16G16_SFLOAT, S.nearPass) || !ensure_target(S.tiles, (nw + 3) / 4, (nh + 3) / 4, VK_FORMAT_R16G16_SFLOAT, S.nearPass) ||
        !ensure_target(S.tilesAround, bw, bh, VK_FORMAT_R16G16_SFLOAT, S.nearPass) || (!cov && !ensure_target(S.hudMask, mw, mh, VK_FORMAT_R8G8B8A8_UNORM, S.pass)))
        return out;
    if (found.count) {
        if (!ensure_target(S.ids, tw, th, VK_FORMAT_R8G8_UNORM, S.idPass) || !ensure_target(S.free, nw, nh, S.scene.format, S.scenePass)) return out;
        if (!S.order.image) {
            if (!create_image(S.order, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, kOrderFormat, S.w, S.h, 1, 1, 1, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT, false, true, false)) return out;
            S.orderView = make_view(S.order, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_DEPTH_BIT);
        }
    }
    for (int k = 0; k < made; k++) shade.shown[k] = wanted[k], shade.time[k] = time_of(k);
    shade.shown[kReal] = true;
    shade.on = shade.on && plan(shade, now.view, S.kept) && ensure_shading(shade, tw, th);
    const bool between = (mixed.ahead || mixed.back) && ensure_between(tw, th);
    const bool placed = found.bounded && fits(tw, th);
    const VkRect2D full{{0, 0}, {tw, th}};
    Grid figures, beside;
    if (placed) {
        const float hop = std::max(1.0f, (float)th / 720.0f);
        figures = around(found.boxes, now.view, tw, th, 16 * hop), beside = around(found.boxes, now.view, tw, th, 40 + 8 * hop);
    }
    auto parts_of = [&](const Grid& near, uint32_t by) {
        if (!placed) return Parts{{part_of(full, by)}, {}};
        Parts p{areas_of(near, tw, th), areas_of(rest_of(near, tw, th), tw, th)};
        for (auto* list : {&p.near, &p.far})
            for (VkRect2D& r : *list) r = part_of(r, by);
        return p;
    };
    const int timer = time_begin(cmd, made);

    // sampled images: layouts the renderer tracks (recorded into this command buffer before the pass)
    prepare(S.depth, Use::SAMPLED);
    prepare(pic.img, Use::SAMPLED);
    prepare(S.scene, Use::SAMPLED);
    // views made per frame (the depth surface may be recreated); released once the frame is done
    VkImageView depthView = make_view(S.depth, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_DEPTH_BIT);
    VkImageView scanView = make_view(pic.img, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
    VkImageView sceneView = make_view(S.scene, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
    auto view_now = [&](Image& img) {
        prepare(img, Use::SAMPLED);
        const VkImageView view = make_view(img, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
        on_complete([view] { vkDestroyImageView(R.device, view, nullptr); });
        return Input{view, S.nearest, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    };
    Input lightIn{}, normalIn{}, bareIn{}, mapIn[2]{};
    if (shade.on) {
        lightIn = view_now(*light), normalIn = view_now(*normals), bareIn = view_now(S.bare);
        for (int m = 0; m < 2; m++)
            if (shade.now.casters[m]) mapIn[m] = view_now(shade.now.map[m]->img);
    }
    on_complete([depthView, scanView, sceneView] {
        vkDestroyImageView(R.device, depthView, nullptr);
        vkDestroyImageView(R.device, scanView, nullptr);
        vkDestroyImageView(R.device, sceneView, nullptr);
    });
    for (int k = 0; k < made; k++) {
        VkFramebuffer& fb = found.count ? S.movingFb[i][k] : S.genFb[i][k];
        if (fb || !wanted[k]) continue;
        const VkImageView views[2] = {S.genView[i][k], S.orderView};
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = found.count ? S.movingPass : S.pass;
        fi.attachmentCount = found.count ? 2 : 1;
        fi.pAttachments = views;
        fi.width = S.w;
        fi.height = S.h;
        fi.layers = 1;
        VK_CHECK(vkCreateFramebuffer(R.device, &fi, nullptr, &fb));
    }
    auto finish = [&](bool withCov) {
        for (int k = 0; k < made; k++) {
            if (!wanted[k]) continue;
            out[k < realAt ? k : k + 1] = &S.gen[i][k];
            if (window.extent.width && window.extent.height) hold(cmd, comp, S.gen[i][k], window);
            S.generated++;
            if (withCov) S.withCoverage++;
        }
    };
    VkImageView covView = VK_NULL_HANDLE;
    if (cov) {
        prepare(*cov, Use::SAMPLED);
        covView = make_view(*cov, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
        on_complete([covView] { vkDestroyImageView(R.device, covView, nullptr); });
    }
    const VkImageLayout read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, general = VK_IMAGE_LAYOUT_GENERAL;
    const Input depthIn{depthView, S.nearest, read}, sceneIn{sceneView, R.linearClamp, read}, nearIn{S.nearer.view, S.nearest, read}, idIn{S.ids.view, S.nearest, read};
    if (!cov) {
        const Push limit{{{hudThreshold}}};
        run_pass(cmd, "HUD", S.pass, S.hudMask, {{scanView, S.nearest, read}, {sceneView, S.nearest, read}}, {maskPipe, &limit});
    }
    const Input covIn{cov ? covView : S.hudMask.view, R.linearClamp, cov ? read : general};
    const Push points{{{(float)tw, (float)th, 1 / (float)tw, 1 / (float)th}}};
    const Push lens{{{tanX, tanY, znear, zfar}}};
    Push open = lens;
    if (shade.on) {
        const VkRect2D& a = shade.all;
        const float in[4] = {((float)a.offset.x + 1) / (float)tw, ((float)a.offset.y + 1) / (float)th, ((float)(a.offset.x + (int)a.extent.width) - 1) / (float)tw, ((float)(a.offset.y + (int)a.extent.height) - 1) / (float)th};
        std::copy_n(in, 4, open.v[4]);
    }
    const Input other = shade.on ? Input{S.lit.view[0], R.linearClamp, read} : sceneIn;
    const Input shadeIn[4] = {other, shade.on ? Input{S.lit.view[!shade.spots.empty()], R.linearClamp, read} : sceneIn, shade.on ? Input{S.deep.view[0], R.linearClamp, read} : sceneIn, shade.on ? Input{S.deep.view[1], R.linearClamp, read} : sceneIn};
    if (found.count) {
        const ProfName name("figures");
        const bool fresh = !S.ids.used.extent.width;
        VkRect2D area = placed ? bounds_of(areas_of(figures, tw, th)) : full;
        if (!area.extent.width) area.extent = {1, 1};
        const VkRect2D cleared = fresh ? full : both_of(area, S.ids.used);
        S.ids.used = area;
        begin(cmd, fresh ? S.idPass : S.idAgainPass, S.ids.fb, tw, th, &cleared);
        moving::draw_ids(cmd, inputs({depthIn}), area);
        vkCmdEndRenderPass(cmd);
        run_parts(cmd, "distance", S.nearPass, S.nearer, {depthIn, idIn}, {nearFree, &lens}, nearPipe, parts_of(figures, 2));
    } else {
        run_pass(cmd, "distance", S.nearPass, S.nearer, {depthIn}, {nearPipe, &lens});
    }
    run_parts(cmd, "tiles", S.nearPass, S.tiles, {nearIn}, {tilePipe, &lens}, tileFar, parts_of(figures, 8));
    const Upload cells = shade.on ? upload(shade.cells, sizeof(Grid[2]), 256) : upload(std::array<Grid, 2>{}.data(), sizeof(Grid[2]), 256);
    run_parts(cmd, "tiles", S.nearPass, S.tilesAround, {{S.tiles.view, S.nearest, read}, covIn}, {aroundPipe, &points}, aroundFar, parts_of(beside, 16), &cells, sizeof(Grid[2]));
    const Input aroundIn{S.tilesAround.view, S.nearest, read};
    if (shade.on) draw_shading(cmd, shade, now.view, mapIn, depthIn, idIn, nearIn, sceneIn, lightIn, bareIn, normalIn, aroundIn);
    if (found.count) {
        const ProfName name("behind figures");
        const std::vector<VkRect2D> areas = parts_of(shade.on ? both_of(beside, both_of(shade.cells[0], shade.cells[1])) : beside, 2).near;
        const VkRect2D all = bounds_of(areas);
        if (all.extent.width) {
            begin(cmd, S.scenePass, S.free.fb, nw, nh, &all);
            cover(cmd, inputs({sceneIn, idIn, nearIn, aroundIn, sceneIn, sceneIn, sceneIn, sceneIn, shadeIn[0], shadeIn[1], shadeIn[2], shadeIn[3]}), {shade.on ? pipeline_for(kFreeShaded, S.scenePass) : freePipe, &open}, areas);
            vkCmdEndRenderPass(cmd);
        }
    }
    const float size = picRect[2] * (float)S.w / (float)tw;
    const float how = size > 1.05f ? upscale : size > 0.95f ? 0.0f : 2.0f;
    auto whole = [](float at) { return std::abs(at - std::round(at)) < 1e-3f; };
    const bool same = picRect[2] * (float)S.w == (float)tw && picRect[3] * (float)S.h == (float)th && whole(picRect[0] * (float)S.w) && whole(picRect[1] * (float)S.h);
    const Input compIn{compView, R.linearClamp, general};
    auto sets = [&](const Input& from) {
        return std::pair{inputs({compIn, covIn, from, nearIn, aroundIn, found.count ? idIn : sceneIn, depthIn, found.count ? Input{S.free.view, R.linearClamp, read} : sceneIn, shadeIn[0], shadeIn[1], shadeIn[2], shadeIn[3], sceneIn}),
                         found.count ? inputs({compIn, covIn, from, nearIn, depthIn, idIn, from, from, sceneIn}) : VK_NULL_HANDLE};
    };
    const auto real = sets(sceneIn);
    for (int k = 0; k < made; k++) {
        if (!wanted[k]) continue;
        const float time = time_of(k);
        const Motion& step = time < 0 ? back : ahead;
        const auto [behind, before] = between && (time < 0 ? mixed.back : mixed.ahead) ? sets(in_between(cmd, sceneIn, time)) : real;
        const float a = step.angle * time, co = std::cos(a), si = std::sin(a), t = 1 - co;
        const float x = step.axis[0], y = step.axis[1], z = step.axis[2];
        const float m[3][3] = {{t * x * x + co, t * x * y - si * z, t * x * z + si * y},
                               {t * x * y + si * z, t * y * y + co, t * y * z - si * x},
                               {t * x * z - si * y, t * y * z + si * x, t * z * z + co}};
        const float go[3] = {step.move[0] * time, step.move[1] * time, step.move[2] * time};
        Push p{{{m[0][0], m[0][1], m[0][2], go[0]}, {m[1][0], m[1][1], m[1][2], go[1]}, {tanX, tanY, go[2], how + (pic.srgb ? 4.0f : 0.0f) + (tint ? 8.0f : 0.0f)},
                {picRect[0], picRect[1], picRect[2], picRect[3]}}};
        Push drawn;
        float over[3];
        for (int i = 0; i < 3; i++) over[i] = m[0][(i + 1) % 3] * m[1][(i + 2) % 3] - m[0][(i + 2) % 3] * m[1][(i + 1) % 3];
        float from[3][4];
        for (int i = 0; i < 3; i++) from[i][0] = 2 * m[0][i] * tanX, from[i][1] = -2 * m[1][i] * tanY, from[i][2] = m[1][i] * tanY - m[0][i] * tanX - over[i], from[i][3] = -(m[0][i] * go[0] + m[1][i] * go[1] + over[i] * go[2]);
        for (int c = 0; c < 4; c++) drawn.v[0][c] = 0.5f * (from[2][c] - from[0][c] / tanX), drawn.v[1][c] = 0.5f * (from[2][c] + from[1][c] / tanY), drawn.v[2][c] = from[2][c];
        const float seen[4] = {1 / picRect[2], 1 / picRect[3], -picRect[0] / picRect[2], -picRect[1] / picRect[3]};
        std::copy_n(seen, 4, drawn.v[3]);
        std::copy_n(open.v[4], 4, drawn.v[4]);
        std::copy_n(points.v[0], 4, drawn.v[6]);
        const bool still = m[0][0] == 1 && m[0][1] == 0 && m[0][2] == 0 && m[1][0] == 0 && m[1][1] == 1 && m[1][2] == 0 && go[0] == 0 && go[1] == 0 && go[2] == 0;
        drawn.v[5][0] = (float)k, drawn.v[5][1] = still, drawn.v[5][2] = still && same, drawn.v[5][3] = p.v[2][3];
        const ProfName name("picture in between");
        begin(cmd, found.count ? S.movingPass : S.pass, found.count ? S.movingFb[i][k] : S.genFb[i][k], S.w, S.h);
        if (found.count) {
            const VkViewport shown{picRect[0] * (float)S.w, picRect[1] * (float)S.h, picRect[2] * (float)S.w, picRect[3] * (float)S.h, 0, 1}, last{0, 0, (float)S.w, (float)S.h, 1, 1};
            const VkRect2D all{{0, 0}, {S.w, S.h}};
            const moving::Way way = time < 0 ? moving::BACK : moving::AHEAD;
            Push q = p;
            q.v[5][2] = znear;
            moving::draw_picture(cmd, before, q, way, time, (float)tw, (float)th, shown, false);
            vkCmdSetViewport(cmd, 0, 1, &last);
            vkCmdSetScissor(cmd, 0, 1, &all);
            cover(cmd, behind, {shade.on ? pipeline_for(kGenBehindShaded, S.movingPass) : genMoving, &drawn});
            moving::draw_picture(cmd, before, q, way, time, (float)tw, (float)th, shown, true);
        } else {
            cover(cmd, behind, {genPipe, &drawn});
        }
        vkCmdEndRenderPass(cmd);
    }
    finish(cov != nullptr);
    time_end(cmd, timer);
    return out;
}

void destroy() {
    release_images();
    for (Target* t : {&S.hudMask, &S.nearer, &S.tiles, &S.tilesAround, &S.ids, &S.free, &S.again, &S.then}) release_target(*t);
    for (Pair* p : {&S.maps, &S.lit, &S.deep}) release_pair(*p);
    for (Image* kept : {&S.scene, &S.depth, &S.light.copy, &S.normals.copy, &S.bare}) {
        if (kept->image) retire_image(*kept);
        *kept = Image{};
    }
    between::drop();
}

}  // namespace gfx::rp
