#include "reproj.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

#include "runtime.h"
#include "vk_compile_journal.h"

namespace gfx::rp {
namespace {

#define RP_CUBIC R"glsl(
vec3 cubic(sampler2D tex, vec2 uv, float sharp) {
 ivec2 sz = textureSize(tex, 0);
 vec2 size = vec2(sz), tc = floor(uv * size - 0.5) + 0.5, f = uv * size - tc;
 vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)), w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
 vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f)), w3 = f * f * (-0.5 + 0.5 * f), w12 = w1 + w2;
 vec2 t0 = (tc - 1.0) / size, t3 = (tc + 2.0) / size, t12 = (tc + w2 / w12) / size;
 float a = w12.x * w0.y, b = w0.x * w12.y, m = w12.x * w12.y, d = w3.x * w12.y, e = w12.x * w3.y;
 vec3 c = (textureLod(tex, vec2(t12.x, t0.y), 0.0).rgb * a + textureLod(tex, vec2(t0.x, t12.y), 0.0).rgb * b +
           textureLod(tex, t12, 0.0).rgb * m + textureLod(tex, vec2(t3.x, t12.y), 0.0).rgb * d +
           textureLod(tex, vec2(t12.x, t3.y), 0.0).rgb * e) / (a + b + m + d + e);
 ivec2 i = clamp(ivec2(tc - 0.5), ivec2(0), sz - 2);
 vec3 p0 = texelFetch(tex, i, 0).rgb, p1 = texelFetch(tex, i + ivec2(1, 0), 0).rgb;
 vec3 p2 = texelFetch(tex, i + ivec2(0, 1), 0).rgb, p3 = texelFetch(tex, i + ivec2(1, 1), 0).rgb;
 c += sharp * (c - mix(mix(p0, p1, f.x), mix(p2, p3, f.x), f.y));
 return clamp(c, min(min(p0, p1), min(p2, p3)), max(max(p0, p1), max(p2, p3)));
}
)glsl"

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
layout(push_constant) uniform P { vec4 who; vec4 up; vec4 lens; vec4 opt; } p;
float per(float d) { return max((p.lens.w + p.lens.z) - (d * 2.0 - 1.0) * (p.lens.w - p.lens.z), 1e-6) / (2.0 * p.lens.z * p.lens.w); }
)glsl"

#define RP_MARIO R"glsl(
vec3 along(float turn) {
 vec3 side = normalize(vec3(1.0, 0.0, 0.0) - p.up.x * p.up.xyz);
 return side * cos(turn) + cross(p.up.xyz, side) * sin(turn);
}
bool isMario(vec2 q, float w) {
 vec3 d = vec3((q.x * 2.0 - 1.0) * p.lens.x, (1.0 - q.y * 2.0) * p.lens.y, -1.0) / w - p.who.xyz, flat_ = along(p.who.w), front = cross(p.up.xyz, flat_);
 float h = dot(d, p.up.xyz), lean = 0.045 * h - 0.13;
 bool low = h < 0.035;
 return h > -1.0 && h < 5.6 && abs(dot(d, flat_)) < (low ? 1.3 : 1.7) &&
        abs(dot(d, dot(front, p.who.xyz) > 0.0 ? -front : front) - lean) < (low ? 0.06 : 0.18 + p.up.w * h);
}
)glsl"

#define RP_DROPS R"glsl(
layout(set=0,binding=7) uniform Drops { vec4 count; vec4 drop[16]; } u;
int whose(vec2 q, float w, bool his) {
 vec3 v = vec3((q.x * 2.0 - 1.0) * p.lens.x, (1.0 - q.y * 2.0) * p.lens.y, -1.0) / w;
 int best = -1;
 float least = his ? 0.2 : 1e6;
 for (int k = 0; k < int(u.count.x); k++) {
  float r = u.drop[k].w;
  vec3 d = v - u.drop[k].xyz;
  float h = dot(d, p.up.xyz), e = length(d - h * p.up.xyz) / r, y = (h - 0.1) / (1.2 * r) - 1.0;
  if (e > 1.65 || h < 0.06 || y > 1.3) continue;
  float far = abs(length(vec2(e, y)) - 1.0);
  if (far < least) { least = far; best = k; }
 }
 return best;
}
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

const char* kNearMario = R"glsl(#version 450
)glsl" RP_HALF RP_MARIO RP_DROPS R"glsl(
bool his(ivec2 c, float w) {
 vec2 q = (vec2(c) + 0.5) * 2.0 / vec2(textureSize(depthImg, 0));
 return isMario(q, w) || whose(q, w, false) >= 0;
}
void main() {
 ivec2 c = ivec2(gl_FragCoord.xy), sz = (textureSize(depthImg, 0) + 1) / 2;
 float w = at(c);
 if (his(c, w)) {
  int hop = max(1, int(0.1 * w / p.lens.x * float(sz.x) * 0.5));
  for (int k = 1; k < 20; k++) {
   ivec2 l = c - ivec2(k * hop, 0), r = c + ivec2(k * hop, 0);
   float wl = l.x >= 0 ? at(l) : 1e6, wr = r.x < sz.x ? at(r) : 1e6;
   if (l.x < 0 || his(l, wl)) wl = 1e6;
   if (r.x >= sz.x || his(r, wr)) wr = 1e6;
   if (min(wl, wr) < 1e5) { w = min(w, min(wl, wr)); break; }
  }
 }
 result = vec4(w, 0.0, 0.0, 1.0);
}
)glsl";

const char* kNearDrops = R"glsl(#version 450
)glsl" RP_HALF RP_MARIO RP_DROPS R"glsl(
bool dropped(ivec2 c, float w) {
 vec2 q = (vec2(c) + 0.5) * 2.0 / vec2(textureSize(depthImg, 0));
 return whose(q, w, isMario(q, w)) >= 0;
}
bool his(ivec2 c, float w) { return p.opt.y > 0.5 && isMario((vec2(c) + 0.5) * 2.0 / vec2(textureSize(depthImg, 0)), w); }
void main() {
 ivec2 c = ivec2(gl_FragCoord.xy), sz = (textureSize(depthImg, 0) + 1) / 2;
 float w = at(c), own = w;
 if (!dropped(c, w)) discard;
 int hop = int(p.opt.z);
 for (int k = 1; k <= 32 && w == own; k++)
  for (int d = 0; d < 4; d++) {
   ivec2 to = c + k * hop * (d < 2 ? ivec2(2 * d - 1, 0) : ivec2(0, 2 * d - 5));
   if (any(lessThan(to, ivec2(0))) || any(greaterThanEqual(to, sz))) continue;
   float t = at(to);
   if (!dropped(to, t) && !his(to, t)) w = min(w, t);
  }
 result = vec4(w, 0.0, 0.0, 1.0);
}
)glsl";

const char* kTiles = R"glsl(#version 450
layout(set=0,binding=0) uniform sampler2D nearImg;
layout(location=0) out vec4 result;
void main() {
 ivec2 hi = textureSize(nearImg, 0) - 1, b = ivec2(gl_FragCoord.xy) * 8;
 float w = 0.0;
 for (int k = 0; k < 64; k++) w = max(w, texelFetch(nearImg, min(b + ivec2(k & 7, k >> 3), hi), 0).r);
 result = vec4(w, 0.0, 0.0, 1.0);
}
)glsl";

const char* kTilesAround = R"glsl(#version 450
layout(set=0,binding=0) uniform sampler2D tileImg;
layout(location=0) out vec4 result;
void main() {
 ivec2 hi = textureSize(tileImg, 0) - 1, c = ivec2(gl_FragCoord.xy);
 float w = 0.0;
 for (int k = 0; k < 9; k++) w = max(w, texelFetch(tileImg, clamp(c + ivec2(k % 3 - 1, k / 3 - 1), ivec2(0), hi), 0).r);
 result = vec4(w, 0.0, 0.0, 1.0);
}
)glsl";

const char* kLayer = R"glsl(#version 450
)glsl" RP_ONCE RP_MARIO RP_DROPS RP_ENC R"glsl(layout(set=0,binding=0) uniform sampler2D depthImg;
layout(set=0,binding=1) uniform sampler2D sceneImg;
float part_of(ivec2 c) {
 ivec2 sz = textureSize(depthImg, 0);
 c = clamp(c, ivec2(0), sz - 1);
 vec2 q = (vec2(c) + 0.5) / vec2(sz);
 float w = per(texelFetch(depthImg, c, 0).r);
 bool his = isMario(q, w);
 int k = whose(q, w, his);
 return k >= 0 ? float(16 + k) / 255.0 : his ? 1.0 : 0.0;
}
void main() {
 ivec2 c = ivec2(gl_FragCoord.xy);
 float part = part_of(c), beside = 0.0;
 for (int k = 0; k < 9 && part == 0.0; k++) beside = max(beside, part_of(c + 2 * ivec2(k % 3 - 1, k / 3 - 1)));
 if (part == 0.0 && beside > 0.0) part = beside > 0.25 ? 0.5 : 10.0 / 255.0;
 result = vec4(enc(texelFetch(sceneImg, c, 0).rgb, p.opt.x > 0.5), part);
}
)glsl";

const char* kBehind = R"glsl(#version 450
layout(set=0,binding=0) uniform sampler2D layerImg;
layout(set=0,binding=1) uniform sampler2D nearImg;
layout(location=0) out vec4 result;
void main() {
 ivec2 c = ivec2(gl_FragCoord.xy), sz = textureSize(layerImg, 0), half_ = textureSize(nearImg, 0) - 1;
 vec4 own = texelFetch(layerImg, c, 0);
 if (own.a > 0.03) {
  int hop = max(1, sz.y / 720);
  vec4 sum = vec4(0.0);
  for (int w = 0; w < 4 && (w < 2 || sum.a == 0.0); w++) {
   ivec2 way = w < 2 ? ivec2(2 * w - 1, 0) : ivec2(0, 2 * w - 5), across = way.yx * hop;
   for (int k = 1; k <= 34; k++) {
    ivec2 at = c + k * hop * way;
    if (any(lessThan(at, ivec2(0))) || any(greaterThanEqual(at, sz))) break;
    vec4 t = texelFetch(layerImg, at, 0);
    if (t.a > 0.03) continue;
    vec4 from = vec4(t.rgb, 1.0);
    for (int n = -2; n <= 2; n++) {
     vec4 b = texelFetch(layerImg, clamp(at + n * across + hop * way, ivec2(0), sz - 1), 0);
     if (b.a <= 0.03) from += vec4(b.rgb, 1.0);
    }
    float far = 1.0 / (max(texelFetch(nearImg, min(at / 2, half_), 0).r, 1e-4) * 40.0);
    sum += vec4(from.rgb / from.a, 1.0) * pow(far, 12.0) / float(k * k);
    break;
   }
  }
  if (sum.a > 0.0) own = sum / sum.a;
 }
 result = vec4(own.rgb, 1.0);
}
)glsl";

const char* kWithoutDrops = R"glsl(#version 450
)glsl" RP_ONCE R"glsl(layout(set=0,binding=0) uniform sampler2D layerImg;
bool dropped(float a) { return a > 0.03 && a < 0.25; }
void main() {
 ivec2 c = ivec2(gl_FragCoord.xy), sz = textureSize(layerImg, 0);
 vec4 own = texelFetch(layerImg, c, 0);
 if (!dropped(own.a)) discard;
 float most = p.opt.y > 0.5 ? 0.03 : 2.0;
 bool found = false;
 for (int k = 1; k <= 64 && !found; k++)
  for (int d = 0; d < 4 && !found; d++) {
   ivec2 way = d < 2 ? ivec2(2 * d - 1, 0) : ivec2(0, 2 * d - 5), at = c + (k * int(p.opt.z) + 2) * way;
   if (any(lessThan(at, ivec2(0))) || any(greaterThanEqual(at, sz))) continue;
   vec4 t = texelFetch(layerImg, at, 0);
   float nearer = texelFetch(layerImg, at - 2 * way, 0).a;
   if (dropped(t.a) || t.a > most || dropped(nearer) || nearer > most) continue;
   own = t;
   found = true;
  }
 vec3 v = own.rgb;
 if (p.opt.x > 0.5) v = mix(v / 12.92, pow((v + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), v));
 result = vec4(v, 1.0);
}
)glsl";

#define RP_GEN R"glsl(
layout(set=0,binding=0) uniform sampler2D comp;
layout(set=0,binding=1) uniform sampler2D covImg;
layout(set=0,binding=2) uniform sampler2D sceneImg;
layout(set=0,binding=3) uniform sampler2D nearImg;
layout(set=0,binding=4) uniform sampler2D tileImg;
layout(set=0,binding=5) uniform sampler2D layerImg;
layout(set=0,binding=6) uniform sampler2D behindImg;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
layout(push_constant) uniform P { vec4 r0; vec4 r1; vec4 t; vec4 rect; vec4 h0; vec4 h1; vec4 h2; vec4 box; } p;
vec2 moved(vec2 q, float w) {
 vec3 P = vec3((q.x * 2.0 - 1.0) * p.t.x, (1.0 - q.y * 2.0) * p.t.y, -1.0) - vec3(p.r0.w, p.r1.w, p.t.z) * w;
 vec3 g = p.r0.xyz * P.x + p.r1.xyz * P.y + cross(p.r0.xyz, p.r1.xyz) * P.z;
 return g.z > -1e-3 ? q : vec2(g.x / p.t.x, -g.y / p.t.y) / -g.z * 0.5 + 0.5;
}
float near(vec2 q) { return textureLod(nearImg, q, 0.0).r; }
vec2 source(vec2 to, out float w) {
 vec2 size = vec2(textureSize(sceneImg, 0));
 float was = textureLod(tileImg, to, 0.0).r;
 vec2 q = to + to - moved(to, was);
 w = near(q);
 q += to - moved(q, w);
 was = w;
 w = near(q);
 vec2 next = q + to - moved(q, w);
 was = w;
 w = near(next);
 vec2 a = moved(next, w), b = moved(next, was), gap = abs(a - b) * size;
 if (max(gap.x, gap.y) > 0.7) {
  next += to - (w > was ? a : b);
  w = min(w, was);
  return next;
 }
 return next + to - a;
}
vec3 look(sampler2D img, vec2 q, float how) {
 if (how > 1.5) return textureLod(img, q, 0.0).rgb;
 vec2 f = fract(q * vec2(textureSize(img, 0)) - 0.5);
 f = 4.0 * f * (1.0 - f);
 return cubic(img, q, how > 0.0 ? how : max(f.x, f.y));
}
)glsl"

#define RP_SHOW R"glsl(
void main() {
 vec2 tv = (uv - p.rect.xy) / p.rect.zw;
 float cov = any(lessThan(tv, vec2(0.0))) || any(greaterThan(tv, vec2(1.0))) ? 1.0 : textureLod(covImg, tv, 0.0).r;
 if (cov > 0.996) { result = textureLod(comp, uv, 0.0); return; }
 vec3 c = scene(tv);
 if (cov >= 0.004) c = clamp(textureLod(comp, uv, 0.0).rgb + (c - still(tv)) * (1.0 - cov), 0.0, 1.0);
 result = vec4(tint ? c * vec3(1.0, 0.6, 0.6) : c, 1.0);
}
)glsl"

#define RP_GEN_ORDER RP_CUBIC RP_ENC RP_GEN R"glsl(
bool tint = p.t.w > 7.5, srgb = mod(p.t.w, 8.0) > 3.5;
float how = mod(p.t.w, 4.0);
)glsl"

const char* kGen = R"glsl(#version 450
)glsl" RP_GEN_ORDER R"glsl(
vec3 still(vec2 tv) { return enc(textureLod(sceneImg, tv, 0.0).rgb, srgb); }
vec3 scene(vec2 tv) {
 float w;
 vec2 q = source(tv, w);
 return enc(look(sceneImg, q, how), srgb);
}
)glsl" RP_SHOW;

const char* kGenMario = R"glsl(#version 450
)glsl" RP_GEN_ORDER R"glsl(
vec3 still(vec2 tv) { return enc(textureLod(sceneImg, tv, 0.0).rgb, srgb); }
vec3 scene(vec2 tv) {
 float w;
 vec2 q = source(tv, w), lo = p.box.xy, hi = p.box.zw;
 vec3 c = all(greaterThan(q, lo)) && all(lessThan(q, hi)) ? look(behindImg, q, how) : enc(look(sceneImg, q, how), srgb);
 vec3 v = vec3(tv, 1.0), m = vec3(dot(p.h0.xyz, v), dot(p.h1.xyz, v), dot(p.h2.xyz, v));
 float mine = dot(vec3(p.h0.w, p.h1.w, p.h2.w), v);
 if (m.z <= 0.0 || mine <= 0.0 || 1.0 / mine > 1.0 / w + 0.25) return c;
 vec2 at = m.xy / m.z;
 if (any(lessThan(at, lo)) || any(greaterThan(at, hi))) return c;
 vec2 e = at * vec2(textureSize(layerImg, 0)) - 0.5, f = fract(e);
 ivec2 b = ivec2(floor(e));
 vec4 s = vec4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y), sum = vec4(0.0);
 for (int k = 0; k < 4; k++) {
  vec4 l = texelFetch(layerImg, clamp(b + ivec2(k & 1, k >> 1), ivec2(0), textureSize(layerImg, 0) - 1), 0);
  if (l.a > 0.75) sum += vec4(l.rgb, 1.0) * s[k];
 }
 if (sum.a < 0.004) return c;
 return sum.a > 0.99 ? look(layerImg, at, how) : c * (1.0 - sum.a) + sum.rgb;
}
)glsl" RP_SHOW;

const char* kGenDrop = R"glsl(#version 450
)glsl" RP_CUBIC R"glsl(
layout(set=0,binding=1) uniform sampler2D covImg;
layout(set=0,binding=3) uniform sampler2D nearImg;
layout(set=0,binding=5) uniform sampler2D layerImg;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
layout(push_constant) uniform P { vec4 rect; vec4 from; vec4 to; vec4 drop; vec4 h0; vec4 h1; vec4 h2; vec4 more; } p;
void main() {
 vec2 tv = (uv - p.rect.xy) / p.rect.zw, off = tv - p.to.xy;
 float cov = any(lessThan(tv, vec2(0.0))) || any(greaterThan(tv, vec2(1.0))) ? 1.0 : textureLod(covImg, tv, 0.0).r;
 vec2 size = vec2(textureSize(layerImg, 0)), at = p.from.xy + off * p.to.z, e = at * size - 0.5, f = fract(e);
 if (cov > 0.996 || any(lessThan(at, vec2(0.0))) || any(greaterThan(at, vec2(1.0)))) discard;
 ivec2 b = ivec2(floor(e));
 vec4 s = vec4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y), sum = vec4(0.0);
 vec2 side = off * 2.0 * p.drop.zw * p.drop.x / p.drop.y;
 int mine = int(p.to.w);
 bool whole = true;
 float inside = dot(side, side);
 for (int k = 0; k < 4; k++) {
  vec4 l = texelFetch(layerImg, clamp(b + ivec2(k & 1, k >> 1), ivec2(0), ivec2(size) - 1), 0);
  if (inside < 0.8 && int(l.a * 255.0 + 0.5) != mine) {
   whole = false;
   float hop = max(1.0, p.drop.y / (p.drop.x * p.to.z * p.drop.w) * size.y / 16.0);
   for (int n = 4; n < 24 && int(l.a * 255.0 + 0.5) != mine; n++) {
    vec2 way = (n & 2) == 0 ? vec2(1.0, 0.0) : vec2(0.0, 1.0);
    ivec2 to = b + ivec2(k & 1, k >> 1) + ivec2(way * float((n & 1) * 2 - 1) * hop * float(n >> 2));
    l = texelFetch(layerImg, clamp(to, ivec2(0), ivec2(size) - 1), 0);
   }
  }
  if (int(l.a * 255.0 + 0.5) == mine) sum += vec4(l.rgb, 1.0) * s[k];
 }
 if (sum.a < 0.004) discard;
 float z = p.drop.x - p.drop.y * sqrt(max(0.0, 1.0 - dot(side, side)));
 if (textureLod(nearImg, tv + p.from.zw, 0.0).r * (z - 0.1) > 1.0) discard;
 vec3 v = vec3(tv, 1.0), m = vec3(dot(p.h0.xyz, v), dot(p.h1.xyz, v), dot(p.h2.xyz, v));
 if (p.more.x > 0.5 && m.z > 0.0 && dot(vec3(p.h0.w, p.h1.w, p.h2.w), v) * z > 1.0) {
  vec2 his = m.xy / m.z;
  if (all(greaterThan(his, vec2(0.0))) && all(lessThan(his, vec2(1.0))) && texelFetch(layerImg, ivec2(his * size), 0).a > 0.75) discard;
 }
 float how = p.more.y;
 if (sum.a > 0.99 && whole) {
  vec2 g = 4.0 * f * (1.0 - f);
  sum = vec4(how > 1.5 ? textureLod(layerImg, at, 0.0).rgb : cubic(layerImg, at, how > 0.0 ? how : max(g.x, g.y)), 1.0);
 }
 result = sum * (1.0 - cov);
 if (p.more.z > 0.5) result.gb *= 0.6;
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
};

struct Push { float v[8][4]; };

struct Cam {
    scene_camera::View view{};
    uint64_t frame = 0;
    bool valid = false;
};

enum Skip { STILL, CUT, NO_CAMERA, NO_SCENE, OTHER_PICTURE, SKIPS };

constexpr int kDrops = (int)std::size(scene_camera::View{}.drop);

struct Motion {
    float axis[3] = {}, angle = 0, move[3] = {}, mario[3] = {}, turn = 0, rise = 0, drop[kDrops][3] = {};
    bool on = false, marioOn = false;
    Skip why = NO_CAMERA;
};

struct State {
    std::atomic<bool> enabled{false};
    std::mutex mu;
    Cam after, now, before;
    // the window-sized pictures handed to the present thread: real copies and generated ones (3 sets:
    // record()'s images stay unchanged until it was called twice more)
    Image real[3], gen[3][3];
    VkImageView realView[3]{}, genView[3][3]{};
    VkFramebuffer genFb[3][3]{};
    int next = 0, sets = 3, multiplier = 2;
    uint32_t w = 0, h = 0;
    Image scene, depth;
    uint64_t sceneFrame = ~0ull;
    uint32_t sceneAddr = 0, tvAddr = 0, drcAddr = 0;
    VkRenderPass pass = VK_NULL_HANDLE, nearPass = VK_NULL_HANDLE, scenePass = VK_NULL_HANDLE;
    VkFormat sceneFormat = VK_FORMAT_UNDEFINED;
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    std::vector<std::pair<const char*, VkPipeline>> pipelines;
    VkSampler nearest = VK_NULL_HANDLE;
    Target hudMask, nearer, tiles, tilesAround, layer, behind;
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

VkRenderPass create_pass(VkFormat format, VkImageLayout kept = VK_IMAGE_LAYOUT_UNDEFINED) {
    VkAttachmentDescription a{};
    a.format = format;
    a.samples = VK_SAMPLE_COUNT_1_BIT;
    a.loadOp = kept ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.initialLayout = kept;
    a.finalLayout = kept ? kept : VK_IMAGE_LAYOUT_GENERAL;  // read by the present thread
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sp{};
    sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sp.colorAttachmentCount = 1;
    sp.pColorAttachments = &ref;
    VkSubpassDependency deps[3] = {
        // the present thread's earlier read of the image, before it is written again
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0},
        // the sampled images were written by earlier passes and copies
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
         VK_ACCESS_SHADER_READ_BIT, 0},
        {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
         VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0}};
    VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rp.attachmentCount = 1;
    rp.pAttachments = &a;
    rp.subpassCount = 1;
    rp.pSubpasses = &sp;
    rp.dependencyCount = 3;
    rp.pDependencies = deps;
    VkRenderPass pass = VK_NULL_HANDLE;
    VK_CHECK(vkCreateRenderPass(R.device, &rp, nullptr, &pass));
    return pass;
}

constexpr int kInputs = 7;

void make_pass() {
    if (S.pass) return;
    S.pass = create_pass(VK_FORMAT_R8G8B8A8_UNORM);
    S.nearPass = create_pass(VK_FORMAT_R16_SFLOAT);
    VkDescriptorSetLayoutBinding b[kInputs + 1];
    for (uint32_t i = 0; i < kInputs; i++) b[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    b[kInputs] = {kInputs, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo dci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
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
}

// a full-screen pass's pipeline (the shared render pass and layout) for fragment shader `src`
VkPipeline create_pipeline(const char* src, VkRenderPass pass, bool over) {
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
    VkPipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = 15;
    blend.blendEnable = over;
    blend.srcColorBlendFactor = blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.dstColorBlendFactor = blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    VkPipelineColorBlendStateCreateInfo bs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    bs.attachmentCount = 1;
    bs.pAttachments = &blend;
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

VkPipeline pipeline_for(const char* src, VkRenderPass pass, bool over = false) {
    for (auto& [k, v] : S.pipelines)
        if (k == src) return v;
    VkPipeline pl = create_pipeline(src, pass, over);
    if (pl) S.pipelines.push_back({src, pl});
    return pl;
}

void release_images() {
    for (int i = 0; i < 3; i++) {
        for (int k = 0; k < 3; k++) {
            if (S.genFb[i][k]) vkDestroyFramebuffer(R.device, S.genFb[i][k], nullptr);
            if (S.genView[i][k]) vkDestroyImageView(R.device, S.genView[i][k], nullptr);
            if (S.gen[i][k].image) vmaDestroyImage(R.vma, S.gen[i][k].image, S.gen[i][k].alloc);
            S.genFb[i][k] = VK_NULL_HANDLE;
            S.genView[i][k] = VK_NULL_HANDLE;
            S.gen[i][k] = Image{};
        }
        if (S.realView[i]) vkDestroyImageView(R.device, S.realView[i], nullptr);
        if (S.real[i].image) vmaDestroyImage(R.vma, S.real[i].image, S.real[i].alloc);
        S.realView[i] = VK_NULL_HANDLE;
        S.real[i] = Image{};
    }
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
bool ensure_target(Target& t, uint32_t w, uint32_t h, VkFormat format = VK_FORMAT_R8G8B8A8_UNORM) {
    if (t.img.image && t.img.width == w && t.img.height == h) return true;
    if (t.img.image) {
        Target old = t;
        on_complete([old]() mutable { release_target(old); });
        t = Target{};
    }
    if (!create_image(t.img, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D,
                      format, w, h, 1, 1, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, false, false, false))
        return false;
    t.view = make_view(t.img, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
    VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fi.renderPass = format == VK_FORMAT_R8G8B8A8_UNORM ? S.pass : S.nearPass;
    fi.attachmentCount = 1;
    fi.pAttachments = &t.view;
    fi.width = w;
    fi.height = h;
    fi.layers = 1;
    VK_CHECK(vkCreateFramebuffer(R.device, &fi, nullptr, &t.fb));
    return true;
}

struct DropPlaces { float count[4], drop[kDrops][4]; };

struct Input {
    VkImageView view;
    VkSampler sampler;
    VkImageLayout layout;
};
struct Draw {
    VkPipeline pipe;
    VkRect2D area;
    const Push* push;
};
void run_pass(VkCommandBuffer cmd, VkRenderPass pass, VkFramebuffer fb, uint32_t w, uint32_t h, const VkRect2D& area, const Upload& drops, const std::vector<Input>& in, const std::vector<Draw>& draws, bool cleared = false) {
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
    const VkDescriptorBufferInfo bufferInfo{drops.buf, drops.offset, sizeof(DropPlaces)};
    wr[kInputs] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, kInputs, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &bufferInfo, nullptr};
    vkUpdateDescriptorSets(R.device, drops.buf ? kInputs + 1 : kInputs, wr, 0, nullptr);
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = pass;
    bi.framebuffer = fb;
    bi.renderArea = area;
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    if (cleared) {
        const VkClearAttachment gone{VK_IMAGE_ASPECT_COLOR_BIT, 0, {{{0, 0, 0, 10 / 255.0f}}}};
        const VkClearRect rect{area, 0, 1};
        vkCmdClearAttachments(cmd, 1, &gone, 1, &rect);
    }
    VkViewport vp{0, 0, (float)w, (float)h, 0, 1};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.layout, 0, 1, &set, 0, nullptr);
    for (const Draw& d : draws) {
        if (!d.area.extent.width || !d.area.extent.height) continue;
        vkCmdSetScissor(cmd, 0, 1, &d.area);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, d.pipe);
        vkCmdPushConstants(cmd, S.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof *d.push, d.push);
        vkCmdDraw(cmd, 3, 1, 0, 0);
    }
    vkCmdEndRenderPass(cmd);
}

bool keep(Image& kept, Image& from, VkImageAspectFlags aspect) {
    const bool depth = aspect == VK_IMAGE_ASPECT_DEPTH_BIT;
    if (kept.image && (kept.width != from.width || kept.height != from.height || kept.format != from.format)) {
        retire_image(kept);
        kept = Image{};
    }
    if (!kept.image && !create_image(kept, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, from.format, from.width, from.height, 1, 1, 1,
                                     VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | (depth ? 0 : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT), false, depth,
                                     (from.aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0)) {
        kept = Image{};
        return false;
    }
    prepare(from, Use::COPY_SRC);
    prepare(kept, Use::COPY_DST);
    VkImageCopy r{};
    r.srcSubresource = r.dstSubresource = {aspect, 0, 0, 1};
    r.extent = {from.width, from.height, 1};
    vkCmdCopyImage(command_buffer(), from.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, kept.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
    return true;
}
}  // namespace

bool enabled() { return S.enabled; }
int multiplier() { return S.multiplier; }
int real_slot(int steps) { return steps > 2 ? 1 : 0; }
void set_enabled(bool on, int multiplier) {
    S.enabled = on;
    S.multiplier = multiplier > 2 ? 4 : 2;
    LOG("[framegen] built-in %d fps generation %s", 30 * S.multiplier, on ? "on" : "off");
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

void scene_done(const uint32_t* regs, Surface* depth) {
    if (!S.enabled || S.sceneFrame == R.frame) return;
    Surface* color = color_target(regs, 0);
    if (!color || !color->img.image || !depth->img.image || color->img.type != VK_IMAGE_TYPE_2D || color->img.width != depth->img.width ||
        color->img.height != depth->img.height)
        return;
    if (!keep(S.scene, color->img, VK_IMAGE_ASPECT_COLOR_BIT) || !keep(S.depth, depth->img, VK_IMAGE_ASPECT_DEPTH_BIT)) return;
    S.sceneFrame = R.frame;
    S.sceneAddr = color->addr;
    hud_coverage_begin(color);
}

bool resize(uint32_t w, uint32_t h) {
    release_images();
    S.next = 0;
    S.sets = S.multiplier > 2 ? 2 : 3;
    for (int i = 0; i < S.sets; i++) {
        if (!create_image(S.real[i], VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, w, h, 1, 1, 1,
                          VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, false, false, false))
            return false;
        S.realView[i] = make_view(S.real[i], VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
        for (int k = 0; k < S.multiplier - 1; k++) {
            if (!create_image(S.gen[i][k], VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, w, h, 1, 1, 1,
                              VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, false, false, false))
                return false;
            S.genView[i][k] = make_view(S.gen[i][k], VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
        }
    }
    S.w = w;
    S.h = h;
    return true;
}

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

const scene_camera::Drop& drop_of(const scene_camera::View& v, uint32_t id) {
    static const scene_camera::Drop none{};
    for (uint32_t k = 0; k < v.drops; k++)
        if (v.drop[k].id == id) return v.drop[k];
    return none;
}

void to_eye(const scene_camera::View& v, const float at[3], float out[3]) {
    for (int j = 0; j < 3; j++) {
        out[j] = 0;
        for (int k = 0; k < 3; k++) out[j] += v.axes[k * 3 + j] * (at[k] - v.eye[k]);
    }
}

bool insideview(const scene_camera::View& v, const scene_camera::Drop& d) {
    float at[3];
    to_eye(v, d.at, at);
    const float room = 2 + 2 * d.size;
    return at[2] < -room && at[2] > -200 && std::abs(at[0]) < -at[2] * v.tanX + room && std::abs(at[1]) < -at[2] * v.tanY + room;
}

Motion motion(const Cam& from, const Cam& to, const Cam& at) {
    Motion m;
    if (!from.valid || !to.valid || from.frame + 1 != to.frame) return m;
    const scene_camera::View &a = from.view, &b = to.view, &c = at.view;
    m.why = CUT;
    if (!same_lens(a, b)) return m;
    float step[3], dist = 0, d[9], far = 0;
    for (int k = 0; k < 3; k++) {
        step[k] = b.eye[k] - a.eye[k];
        dist += step[k] * step[k];
    }
    if (std::sqrt(dist) >= 0.25f * c.distance) return m;
    for (int j = 0; j < 3; j++)
        for (int k = 0; k < 3; k++) {
            m.move[j] += c.axes[k * 3 + j] * step[k];
            m.mario[j] += c.axes[k * 3 + j] * (b.mario[k] - a.mario[k]);
        }
    for (int i = 0; i < 3; i++) {
        far += m.mario[i] * m.mario[i];
        for (int j = 0; j < 3; j++) {
            d[i * 3 + j] = 0;
            for (int k = 0; k < 3; k++) d[i * 3 + j] += a.axes[k * 3 + i] * b.axes[k * 3 + j];
        }
    }
    m.rise = b.mario[1] - a.mario[1];
    m.turn = std::remainder(b.marioTurn - a.marioTurn, 3.1415927f);
    m.marioOn = a.marioHere && b.marioHere && far < 4 && (far > 1e-6f || std::abs(m.turn) > 1e-3f);
    bool dropping = false;
    for (uint32_t k = 0; k < c.drops; k++) {
        const scene_camera::Drop &was = drop_of(a, c.drop[k].id), &is = drop_of(b, c.drop[k].id);
        float go[3] = {}, way = 0;
        for (int j = 0; j < 3; j++) {
            go[j] = is.at[j] - was.at[j];
            way += go[j] * go[j];
        }
        if (!was.id || !is.id || way < 1e-5f || way > 6.25f) continue;
        for (int j = 0; j < 3; j++)
            for (int i = 0; i < 3; i++) m.drop[k][j] += c.axes[i * 3 + j] * go[i];
        dropping |= insideview(c, c.drop[k]);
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
    m.on = m.angle > 0 || std::sqrt(dist) >= 1e-4f * c.distance || m.marioOn || dropping;
    return m;
}

struct Mat { double m[3][3]; };

Mat columns(const float* a, const float* b, const float* c, float tanX, float tanY) {
    const float* v[3] = {a, b, c};
    Mat r;
    for (int k = 0; k < 3; k++) {
        r.m[0][k] = 0.5 * (v[k][0] / tanX - v[k][2]);
        r.m[1][k] = 0.5 * (-v[k][1] / tanY - v[k][2]);
        r.m[2][k] = -v[k][2];
    }
    return r;
}

bool invert(const Mat& a, Mat& r) {
    double det = 0;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            const int a0 = (j + 1) % 3, a1 = (j + 2) % 3, b0 = (i + 1) % 3, b1 = (i + 2) % 3;
            r.m[i][j] = a.m[a0][b0] * a.m[a1][b1] - a.m[a0][b1] * a.m[a1][b0];
        }
    for (int k = 0; k < 3; k++) det += a.m[0][k] * r.m[k][0];
    if (std::abs(det) < 1e-9) return false;
    for (auto& row : r.m)
        for (double& x : row) x /= det;
    return true;
}

void mario_side(float out[3], const float up[3], float turn) {
    float side[3] = {1 - up[0] * up[0], -up[0] * up[1], -up[0] * up[2]};
    const float l = std::sqrt(side[0] * side[0] + side[1] * side[1] + side[2] * side[2]), c = std::cos(turn), s = std::sin(turn);
    for (float& v : side) v /= l;
    const float cross[3] = {up[1] * side[2] - up[2] * side[1], up[2] * side[0] - up[0] * side[2], up[0] * side[1] - up[1] * side[0]};
    for (int j = 0; j < 3; j++) out[j] = side[j] * c + cross[j] * s;
}

struct Box { float x0 = 1, y0 = 1, x1 = 0, y1 = 0; };

void take_in(Box& b, const float at[3], float tanX, float tanY) {
    if (at[2] > -0.05f) {
        b = {0, 0, 1, 1};
        return;
    }
    const float x = at[0] / tanX / -at[2] * 0.5f + 0.5f, y = -at[1] / tanY / -at[2] * 0.5f + 0.5f;
    b = {std::clamp(x, 0.0f, b.x0), std::clamp(y, 0.0f, b.y0), std::clamp(x, b.x1, 1.0f), std::clamp(y, b.y1, 1.0f)};
}

Box around_drop(const float middle[3], const float up[3], float r, float tanX, float tanY) {
    Box b;
    float reach[3];
    for (int j = 0; j < 3; j++) reach[j] = r * (1.65f * std::sqrt(std::max(0.0f, 1 - up[j] * up[j])) + 1.55f * std::abs(up[j]));
    for (int c = 0; c < 8; c++) {
        const float at[3] = {middle[0] + (c & 1 ? reach[0] : -reach[0]), middle[1] + (c & 2 ? reach[1] : -reach[1]), middle[2] + (c & 4 ? reach[2] : -reach[2])};
        take_in(b, at, tanX, tanY);
    }
    return b;
}

VkRect2D joined(const VkRect2D& a, const VkRect2D& b) {
    if (!a.extent.width || !a.extent.height) return b;
    if (!b.extent.width || !b.extent.height) return a;
    const int x0 = std::min(a.offset.x, b.offset.x), y0 = std::min(a.offset.y, b.offset.y);
    const int x1 = std::max(a.offset.x + (int)a.extent.width, b.offset.x + (int)b.extent.width), y1 = std::max(a.offset.y + (int)a.extent.height, b.offset.y + (int)b.extent.height);
    return {{x0, y0}, {(uint32_t)(x1 - x0), (uint32_t)(y1 - y0)}};
}

struct Moving {
    uint32_t k;
    float foot[3], middle[3], r;
    Push once;
    VkRect2D near, copy, own;
};

VkRect2D pixels(const Box& b, float x, float y, float w, float h, float more, uint32_t fullW, uint32_t fullH) {
    const int x0 = std::clamp((int)std::floor(x + b.x0 * w - more), 0, (int)fullW), y0 = std::clamp((int)std::floor(y + b.y0 * h - more), 0, (int)fullH);
    const int x1 = std::clamp((int)std::ceil(x + b.x1 * w + more), x0, (int)fullW), y1 = std::clamp((int)std::ceil(y + b.y1 * h + more), y0, (int)fullH);
    return {{x0, y0}, {(uint32_t)(x1 - x0), (uint32_t)(y1 - y0)}};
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

std::vector<const Image*> record(VkCommandBuffer cmd, const Image& comp, VkImageView compView, Screen& pic, const float picRect[4], const VkRect2D& window, float upscale, bool generate, int steps) {
    std::vector<const Image*> out;
    if (!S.w) return out;
    static uint64_t recorded = 0;
    if (++recorded % 600 == 599)
        LOG("[framegen] %llu in-between frames generated (%llu with the HUD's coverage); shown as the real one: %llu nothing moves, %llu a cut, %llu no camera, %llu no 3D scene, %llu another picture shown",
            (unsigned long long)S.generated, (unsigned long long)S.withCoverage, (unsigned long long)S.skipped[STILL], (unsigned long long)S.skipped[CUT],
            (unsigned long long)S.skipped[NO_CAMERA], (unsigned long long)S.skipped[NO_SCENE], (unsigned long long)S.skipped[OTHER_PICTURE]);
    const int i = S.next;
    S.next = (S.next + 1) % S.sets;
    // the real picture: a copy of the window picture (the composite is drawn again next frame)
    image_barrier(cmd, S.real[i].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageCopy c{};
    c.srcSubresource = c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.extent = {S.w, S.h, 1};
    vkCmdCopyImage(cmd, comp.image, VK_IMAGE_LAYOUT_GENERAL, S.real[i].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    image_barrier(cmd, S.real[i].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                  VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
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
    bool wanted[3] = {}, any = false;
    for (int k = 0; k < made; k++) {
        const Motion& m = time_of(k) < 0 ? back : ahead;
        wanted[k] = scene && S.sceneAddr == picAddr && m.on;
        any |= wanted[k];
        if (!wanted[k]) S.skipped[!scene ? NO_SCENE : S.sceneAddr != picAddr ? OTHER_PICTURE : m.why]++;
    }
    if (!any) return out;
    const float tanX = now.view.tanX, tanY = now.view.tanY, znear = now.view.znear, zfar = now.view.zfar;
    float mario[3] = {}, up[3], flat[3];
    for (int j = 0; j < 3; j++) {
        up[j] = now.view.axes[3 + j];
        flat[j] = std::cos(now.view.marioTurn) * now.view.axes[j] - std::sin(now.view.marioTurn) * now.view.axes[6 + j];
        for (int k = 0; k < 3; k++) mario[j] += now.view.axes[k * 3 + j] * (now.view.mario[k] - now.view.eye[k]);
    }
    const float turn = std::atan2(flat[1] * up[2] - flat[2] * up[1], flat[0]);
    static const float hudThreshold = getenv("PAINTSPLASH_FRAMEGEN_HUD") ? (float)atof(getenv("PAINTSPLASH_FRAMEGEN_HUD")) : 3.0f / 255.0f;
    static const bool tint = getenv("PAINTSPLASH_FRAMEGEN_TINT") != nullptr;
    const uint32_t tw = S.scene.width, th = S.scene.height, nw = (tw + 1) / 2, nh = (th + 1) / 2;
    const uint32_t mw = std::max(1u, (pic.img.width + 3) / 4), mh = std::max(1u, (pic.img.height + 3) / 4);
    const uint32_t bw = (nw + 7) / 8, bh = (nh + 7) / 8;
    Image* cov = hud_coverage(S.sceneFrame);
    if (S.sceneFormat != S.scene.format) {
        std::erase_if(S.pipelines, [](const auto& p) {
            if (p.first != kWithoutDrops) return false;
            on_complete([pipe = p.second, pass = S.scenePass] {
                vkDestroyPipeline(R.device, pipe, nullptr);
                vkDestroyRenderPass(R.device, pass, nullptr);
            });
            return true;
        });
        S.scenePass = create_pass(S.scene.format, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        S.sceneFormat = S.scene.format;
    }
    const VkPipeline nearDrops = pipeline_for(kNearDrops, S.nearPass), withoutDrops = pipeline_for(kWithoutDrops, S.scenePass), genDrop = pipeline_for(kGenDrop, S.pass, true);
    const VkPipeline nearPipe = pipeline_for(kNear, S.nearPass), nearMario = pipeline_for(kNearMario, S.nearPass), tilePipe = pipeline_for(kTiles, S.nearPass),
                     aroundPipe = pipeline_for(kTilesAround, S.nearPass), layerPipe = pipeline_for(kLayer, S.pass), behindPipe = pipeline_for(kBehind, S.pass),
                     genPipe = pipeline_for(kGen, S.pass), genMario = pipeline_for(kGenMario, S.pass), maskPipe = cov ? VK_NULL_HANDLE : pipeline_for(kHudMask, S.pass);
    if (!nearPipe || !nearMario || !tilePipe || !aroundPipe || !layerPipe || !behindPipe || !genPipe || !genMario || !nearDrops || !withoutDrops || !genDrop || (!cov && !maskPipe)) return out;
    if (!ensure_target(S.nearer, nw, nh, VK_FORMAT_R16_SFLOAT) || !ensure_target(S.tiles, bw, bh, VK_FORMAT_R16_SFLOAT) ||
        !ensure_target(S.tilesAround, bw, bh, VK_FORMAT_R16_SFLOAT) || !ensure_target(S.layer, tw, th) || !ensure_target(S.behind, tw, th) ||
        (!cov && !ensure_target(S.hudMask, mw, mh)))
        return out;
    const int timer = time_begin(cmd, made);

    // sampled images: layouts the renderer tracks (recorded into this command buffer before the pass)
    prepare(S.depth, Use::SAMPLED);
    prepare(pic.img, Use::SAMPLED);
    prepare(S.scene, Use::SAMPLED);
    // views made per frame (the depth surface may be recreated); released once the frame is done
    VkImageView depthView = make_view(S.depth, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_DEPTH_BIT);
    VkImageView scanView = make_view(pic.img, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
    VkImageView sceneView = make_view(S.scene, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
    on_complete([depthView, scanView, sceneView] {
        vkDestroyImageView(R.device, depthView, nullptr);
        vkDestroyImageView(R.device, scanView, nullptr);
        vkDestroyImageView(R.device, sceneView, nullptr);
    });
    for (int k = 0; k < made; k++) {
        if (S.genFb[i][k] || !wanted[k]) continue;
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = S.pass;
        fi.attachmentCount = 1;
        fi.pAttachments = &S.genView[i][k];
        fi.width = S.w;
        fi.height = S.h;
        fi.layers = 1;
        VK_CHECK(vkCreateFramebuffer(R.device, &fi, nullptr, &S.genFb[i][k]));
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
    const Input depthIn{depthView, S.nearest, read}, sceneIn{sceneView, R.linearClamp, read}, nearIn{S.nearer.view, S.nearest, general};
    auto whole = [](uint32_t w, uint32_t h) { return VkRect2D{{0, 0}, {w, h}}; };
    if (!cov) {
        const Push limit{{{hudThreshold}}};
        run_pass(cmd, S.pass, S.hudMask.fb, mw, mh, whole(mw, mh), {}, {{scanView, S.nearest, read}, {sceneView, S.nearest, read}}, {{maskPipe, whole(mw, mh), &limit}});
    }
    float way[3];
    mario_side(way, up, turn);
    const float front[3] = {up[1] * way[2] - up[2] * way[1], up[2] * way[0] - up[0] * way[2], up[0] * way[1] - up[1] * way[0]};
    const bool edgeOn = std::abs(front[0] * mario[0] + front[1] * mario[1] + front[2] * mario[2]) < 0.2f * std::sqrt(mario[0] * mario[0] + mario[1] * mario[1] + mario[2] * mario[2]);
    bool withMario = false;
    Box his;
    for (int k = 0; k < made; k++) withMario |= wanted[k] && !edgeOn && (time_of(k) < 0 ? back : ahead).marioOn;
    for (int k = 0; k < 8; k++) {
        const float at[3] = {mario[0] + (k & 1 ? 2.1f : -2.1f), mario[1] + (k & 2 ? 6.1f : -1.6f), mario[2] + (k & 4 ? 2.1f : -2.1f)};
        take_in(his, at, tanX, tanY);
    }
    const float rise = std::max(std::abs(ahead.rise), std::abs(back.rise)) > 1e-3f ? 0.2f : 0.02f;
    const Push once{{{mario[0], mario[1], mario[2], turn}, {up[0], up[1], up[2], rise}, {tanX, tanY, znear, zfar}, {pic.srgb ? 1.0f : 0.0f, withMario ? 1.0f : 0.0f}}};
    std::vector<Moving> drops;
    DropPlaces places{};
    for (uint32_t k = 0; k < now.view.drops; k++) {
        const scene_camera::Drop& d = now.view.drop[k];
        auto moves = [&](const Motion& m) { return m.drop[k][0] != 0 || m.drop[k][1] != 0 || m.drop[k][2] != 0; };
        if (!insideview(now.view, d) || (!moves(ahead) && !moves(back))) continue;
        Moving m{k};
        to_eye(now.view, d.at, m.foot);
        m.r = 0.14f + 0.56f * d.size;
        for (int j = 0; j < 3; j++) m.middle[j] = m.foot[j] + up[j] * (0.1f + 1.2f * m.r);
        const Box b = around_drop(m.middle, up, m.r, tanX, tanY);
        const float wide = m.r / tanY / std::max(0.05f, -m.middle[2]) * 0.5f * (float)th;
        m.once = once;
        m.once.v[3][1] = withMario || (now.view.marioHere && m.middle[2] < mario[2]) ? 1.0f : 0.0f;
        m.once.v[3][2] = std::ceil(wide / 26);
        m.near = pixels(b, 0, 0, (float)nw, (float)nh, 2, nw, nh);
        m.own = pixels(b, 0, 0, (float)tw, (float)th, 4, tw, th);
        m.copy = pixels(b, 0, 0, (float)tw, (float)th, 8 + 0.6f * wide, tw, th);
        std::copy_n(m.foot, 3, places.drop[drops.size()]);
        places.drop[drops.size()][3] = m.r;
        drops.push_back(m);
    }
    places.count[0] = (float)drops.size();
    const Upload dropsAt = upload(&places, sizeof places);
    std::vector<Draw> draws = {{nearPipe, whole(nw, nh), &once}};
    if (withMario) draws.push_back({nearMario, pixels(his, 0, 0, (float)nw, (float)nh, 2, nw, nh), &once});
    for (const Moving& m : drops) draws.push_back({nearDrops, m.near, &m.once});
    run_pass(cmd, S.nearPass, S.nearer.fb, nw, nh, whole(nw, nh), dropsAt, {depthIn}, draws);
    run_pass(cmd, S.nearPass, S.tiles.fb, bw, bh, whole(bw, bh), dropsAt, {nearIn}, {{tilePipe, whole(bw, bh), &once}});
    run_pass(cmd, S.nearPass, S.tilesAround.fb, bw, bh, whole(bw, bh), dropsAt, {{S.tiles.view, S.nearest, general}}, {{aroundPipe, whole(bw, bh), &once}});
    const Input layerIn{S.layer.view, S.nearest, general};
    VkRect2D copied{}, inside{};
    draws.clear();
    if (withMario) {
        const float px = (float)std::max(1u, th / 720), reach = 34 * px + 8;
        copied = pixels(his, 0, 0, (float)tw, (float)th, reach, tw, th);
        inside = pixels(his, 0, 0, (float)tw, (float)th, 4, tw, th);
        draws.push_back({layerPipe, copied, &once});
    }
    for (const Moving& m : drops) {
        copied = joined(copied, m.copy);
        draws.push_back({layerPipe, m.copy, &once});
    }
    if (!draws.empty()) run_pass(cmd, S.pass, S.layer.fb, tw, th, copied, dropsAt, {depthIn, sceneIn}, draws, !drops.empty());
    if (withMario) run_pass(cmd, S.pass, S.behind.fb, tw, th, inside, dropsAt, {layerIn, nearIn}, {{behindPipe, inside, &once}});
    if (!drops.empty()) {
        VkFramebuffer fb = VK_NULL_HANDLE;
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = S.scenePass;
        fi.attachmentCount = 1;
        fi.pAttachments = &sceneView;
        fi.width = tw;
        fi.height = th;
        fi.layers = 1;
        VK_CHECK(vkCreateFramebuffer(R.device, &fi, nullptr, &fb));
        on_complete([fb] { vkDestroyFramebuffer(R.device, fb, nullptr); });
        draws.clear();
        VkRect2D all{};
        for (const Moving& m : drops) {
            all = joined(all, m.own);
            draws.push_back({withoutDrops, m.own, &m.once});
        }
        prepare(S.scene, Use::COLOR);
        run_pass(cmd, S.scenePass, fb, tw, th, all, dropsAt, {layerIn}, draws);
        prepare(S.scene, Use::SAMPLED);
    }
    const float size = picRect[2] * (float)S.w / (float)tw;
    const float how = size > 1.05f ? upscale : size > 0.95f ? 0.0f : 2.0f;
    const std::vector<Input> in = {{compView, R.linearClamp, general}, {cov ? covView : S.hudMask.view, R.linearClamp, cov ? read : general}, sceneIn, nearIn,
                                   {S.tilesAround.view, S.nearest, general},
                                   withMario || !drops.empty() ? Input{S.layer.view, R.linearClamp, general} : sceneIn,
                                   withMario ? Input{S.behind.view, R.linearClamp, general} : sceneIn};
    for (int k = 0; k < made; k++) {
        if (!wanted[k]) continue;
        const float time = time_of(k);
        const Motion& step = time < 0 ? back : ahead;
        const float a = step.angle * time, co = std::cos(a), si = std::sin(a), t = 1 - co;
        const float x = step.axis[0], y = step.axis[1], z = step.axis[2];
        const float m[3][3] = {{t * x * x + co, t * x * y - si * z, t * x * z + si * y},
                               {t * x * y + si * z, t * y * y + co, t * y * z - si * x},
                               {t * x * z - si * y, t * y * z + si * x, t * z * z + co}};
        const float go[3] = {step.move[0] * time, step.move[1] * time, step.move[2] * time};
        Push p{{{m[0][0], m[0][1], m[0][2], go[0]}, {m[1][0], m[1][1], m[1][2], go[1]}, {tanX, tanY, go[2], how + (pic.srgb ? 4.0f : 0.0f) + (tint ? 8.0f : 0.0f)},
                {picRect[0], picRect[1], picRect[2], picRect[3]}}};
        auto turned = [&](const float v[3], float g[3]) {
            for (int c = 0; c < 3; c++) g[c] = m[0][c] * v[0] + m[1][c] * v[1] + m[2][c] * v[2];
        };
        VkRect2D area{};
        if (withMario) {
            const float along = step.marioOn ? time : 0;
            Box both = his;
            float at[3], g[3], side[3], place[3], rises[3];
            for (int c = 0; c < 8; c++) {
                const float corner[3] = {mario[0] + (c & 1 ? 2.1f : -2.1f), mario[1] + (c & 2 ? 6.1f : -1.6f), mario[2] + (c & 4 ? 2.1f : -2.1f)};
                for (int j = 0; j < 3; j++) at[j] = corner[j] + step.mario[j] * along - go[j];
                turned(at, g);
                take_in(both, g, tanX, tanY);
            }
            for (int j = 0; j < 3; j++) at[j] = mario[j] + step.mario[j] * along - go[j];
            turned(at, place);
            turned(up, rises);
            mario_side(at, up, turn + step.turn * along);
            turned(at, side);
            Mat toPlane, from = columns(way, up, mario, tanX, tanY);
            if (invert(columns(side, rises, place, tanX, tanY), toPlane))
                for (int r = 0; r < 3; r++) {
                    for (int c = 0; c < 3; c++) {
                        double sum = 0;
                        for (int j = 0; j < 3; j++) sum += from.m[r][j] * toPlane.m[j][c];
                        p.v[4 + r][c] = (float)sum;
                    }
                    p.v[4 + r][3] = (float)toPlane.m[2][r];
                }
            const float box[4] = {his.x0, his.y0, his.x1, his.y1};
            std::memcpy(p.v[7], box, sizeof box);
            area = pixels(both, picRect[0] * (float)S.w, picRect[1] * (float)S.h, picRect[2] * (float)S.w, picRect[3] * (float)S.h, 24 * std::max(1.0f, (float)S.h / 720), S.w, S.h);
        }
        draws = {{genPipe, whole(S.w, S.h), &p}, {genMario, area, &p}};
        struct Shown { float z; Push push; VkRect2D area; };
        std::vector<Shown> shown;
        for (size_t n = 0; n < drops.size(); n++) {
            const Moving& d = drops[n];
            float at[3], still[3], to[3];
            for (int j = 0; j < 3; j++) at[j] = d.middle[j] - go[j];
            turned(at, still);
            for (int j = 0; j < 3; j++) at[j] += step.drop[d.k][j] * time;
            turned(at, to);
            if (to[2] > -0.2f || still[2] > -0.2f || d.middle[2] > -0.2f) continue;
            auto x_of = [&](const float v[3]) { return v[0] / tanX / -v[2] * 0.5f + 0.5f; };
            auto y_of = [&](const float v[3]) { return -v[1] / tanY / -v[2] * 0.5f + 0.5f; };
            Shown one{to[2], {{{picRect[0], picRect[1], picRect[2], picRect[3]},
                               {x_of(d.middle), y_of(d.middle), x_of(d.middle) - x_of(still), y_of(d.middle) - y_of(still)},
                               {x_of(to), y_of(to), to[2] / d.middle[2], (float)(16 + n)},
                               {-to[2], d.r, tanX, tanY},
                               {}, {}, {},
                               {withMario ? 1.0f : 0.0f, how, tint ? 1.0f : 0.0f}}}, {}};
            std::copy_n(&p.v[4][0], 12, &one.push.v[4][0]);
            one.area = pixels(around_drop(to, up, d.r, tanX, tanY), picRect[0] * (float)S.w, picRect[1] * (float)S.h, picRect[2] * (float)S.w, picRect[3] * (float)S.h, 4, S.w, S.h);
            shown.push_back(one);
        }
        std::sort(shown.begin(), shown.end(), [](const Shown& a, const Shown& b) { return a.z < b.z; });
        for (const Shown& one : shown) draws.push_back({genDrop, one.area, &one.push});
        run_pass(cmd, S.pass, S.genFb[i][k], S.w, S.h, whole(S.w, S.h), dropsAt, in, draws);
    }
    finish(cov != nullptr);
    time_end(cmd, timer);
    return out;
}

void destroy() {
    release_images();
    for (Target* t : {&S.hudMask, &S.nearer, &S.tiles, &S.tilesAround, &S.layer, &S.behind}) release_target(*t);
    for (Image* kept : {&S.scene, &S.depth}) {
        if (kept->image) retire_image(*kept);
        *kept = Image{};
    }
}

}  // namespace gfx::rp
