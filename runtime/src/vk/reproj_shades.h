#pragma once

#define RP_SPOTS 32

#define RP_SUN R"glsl(#version 450
layout(set=0,binding=0) uniform sampler2D depthImg;
layout(set=0,binding=1) uniform sampler2D idImg;
layout(set=0,binding=2) uniform sampler2D nearImg;
layout(set=0,binding=3) uniform sampler2D normalImg;
layout(set=0,binding=4) uniform sampler2D coverImg;
layout(set=0,binding=5) uniform sampler2D sceneImg;
layout(set=0,binding=6) uniform sampler2D lightImg;
layout(set=0,binding=7) uniform sampler2D bareImg;
layout(set=0,binding=8) uniform sampler2D spotImg;
layout(set=0,binding=9) uniform sampler2D tileImg;
struct Spot { vec4 at[12]; vec4 middle[4]; vec4 how[4]; };
layout(set=0,binding=13) uniform Sun { vec4 clip[8]; vec4 world[3]; vec4 lens; vec4 dark; vec4 way; vec4 box[2]; vec4 cell[4]; vec4 atlas; uvec4 kept[80]; uvec4 held[16]; Spot spots[32]; } sun;
layout(push_constant) uniform P { vec4 what; } p;
layout(location=0) in vec2 uv;
ivec2 here = ivec2(gl_FragCoord.xy);
bool behind = false;
vec2 id = vec2(-1.0);
vec2 own_id() {
 if (id.r < 0.0) id = texelFetch(idImg, here, 0).rg;
 return id;
}
bool moves() { return !behind && own_id().r > 0.0; }
void find_figure() {
 if ((int(texelFetch(tileImg, here >> 4, 0).g) & 1) == 0) return;
 vec2 px = 1.0 / vec2(textureSize(idImg, 0));
 behind = own_id().g > 0.0 || (id.r == 0.0 && textureGather(idImg, uv - 0.5 * px, 1) + textureGather(idImg, uv + 0.5 * px, 1) != vec4(0.0));
}
vec4 place() {
 float n = behind ? textureLod(nearImg, uv, 0.0).r : sun.lens.x + sun.lens.y * texelFetch(depthImg, here, 0).r;
 return vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 1.0, n) / max(n, 1e-6);
}
vec3 normal() { return behind ? vec3(0.0, 1.0, 0.0) : texelFetch(normalImg, here, 0).rgb - 1.0; }
)glsl"

const char* kCast = R"glsl(#version 450
layout(set=1,binding=0) uniform sampler2D mapImg;
layout(push_constant) uniform P { vec4 r0; vec4 r1; vec4 t; vec4 rect; vec4 view; vec4 how; } p;
void main() {
 float slope = fwidth(gl_FragCoord.z);
 if (texelFetch(mapImg, ivec2(gl_FragCoord.xy - p.rect.xy), 0).r > gl_FragCoord.z + 2e-5 + 1.5 * slope) discard;
}
)glsl";

const char* kCastAgain = R"glsl(#version 450
layout(set=1,binding=0) uniform sampler2D mapImg;
layout(location=0) in vec4 was;
layout(location=1) in vec4 stay;
layout(push_constant) uniform P { vec4 r0; vec4 r1; vec4 t; vec4 rect; vec4 view; vec4 how; } p;
void main() {
 vec3 at = was.xyz / was.w;
 vec2 e = p.view.xy + (at.xy * 0.5 + 0.5) * p.view.zw - 0.5, f = fract(e);
 vec4 s = vec4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);
 ivec2 b = ivec2(floor(e)), hi = textureSize(mapImg, 0) - 1;
 vec3 a = dFdx(vec3(e, at.z)), c = dFdy(vec3(e, at.z));
 float d = a.x * c.y - a.y * c.x, sum = 0.0;
 float near = abs(d) < 1e-6 ? 1.0 : 2e-5 + 1.5 * (abs(a.z * c.y - c.z * a.y) + abs(c.z * a.x - a.z * c.x)) / abs(d);
 for (int k = 0; k < 4; k++) sum += texelFetch(mapImg, clamp(b + ivec2(k & 1, k >> 1), ivec2(0), hi), 0).r < at.z + near ? s[k] : 0.0;
 if (sum < 0.5) discard;
}
)glsl";

const char* kCover = RP_SUN R"glsl(
layout(location=0) out vec4 result;
bool held(int m, vec2 at) {
 vec4 box = sun.box[m];
 if (any(lessThan(at, box.xy)) || any(greaterThanEqual(at, box.zw))) return false;
 ivec2 c = min(ivec2((at - box.xy) * 32.0 / (box.zw - box.xy)), ivec2(31));
 return (sun.held[8 * m + c.y / 4][c.y % 4] >> c.x & 1u) != 0u;
}
float under(int m, int k, vec3 at, float slope) {
 vec4 box = sun.box[m];
 float size = sun.atlas.z;
 if (m == 1) size = sun.atlas.w;
 vec2 c = at.xy * size, to = m == 0 ? sun.cell[k].xy : sun.cell[k].zw;
 if (to.x < -1e5 || at.z != clamp(at.z, 0.0, 1.0) || any(lessThan(c, box.xy)) || any(greaterThanEqual(c, box.zw))) return 0.0;
 float z = at.z - slope, sum = 0.0;
 for (int i = 0; i < 4; i++) {
  vec2 t = clamp((at.xy + (vec2(i & 1, i >> 1) * 2.0 - 1.0) * 0.0006) * size - 0.5, box.xy, max(box.zw - 1.01, box.xy)), f = fract(t);
  ivec2 b = ivec2(floor(t) + to);
  vec4 g = step(vec4(z), vec4(texelFetch(bareImg, b, 0).r, texelFetch(bareImg, b + ivec2(1, 0), 0).r, texelFetch(bareImg, b + ivec2(0, 1), 0).r, texelFetch(bareImg, b + 1, 0).r));
  sum += mix(mix(g.x, g.y, f.x), mix(g.z, g.w, f.x), f.y);
 }
 return 1.0 - 0.25 * sum;
}
void main() {
 find_figure();
 vec4 at = place();
 vec3 q[2];
 float slope[2];
 for (int m = 0; m < 2; m++) {
  vec4 c = vec4(dot(sun.clip[4 * m], at), dot(sun.clip[4 * m + 1], at), dot(sun.clip[4 * m + 2], at), dot(sun.clip[4 * m + 3], at));
  q[m] = c.xyz / max(c.w, 1e-6);
  vec3 a = dFdx(q[m]), b = dFdy(q[m]);
  float d = a.x * b.y - a.y * b.x;
  slope[m] = abs(d) < 1e-12 ? 0.01 : min((abs(a.z * b.y - b.z * a.y) + abs(b.z * a.x - a.z * b.x)) / abs(d) / 512.0, 0.01);
 }
 result = vec4(1.0);
 if (at.z >= sun.lens.w) return;
 int m = at.z < sun.lens.z ? 0 : 1;
 if (!held(m, q[m].xy * (m == 0 ? sun.atlas.z : sun.atlas.w)) || moves()) return;
 vec4 c;
 for (int k = 0; k < 4; k++) c[k] = under(m, k, q[m], (m == 0 ? 0.2 : 0.6) * slope[m]);
 if (c == vec4(0.0)) return;
 if (!behind) c *= clamp(0.6 - dot(normal(), sun.way.xyz), 0.0, 1.0);
 result = 1.0 - c;
}
)glsl";

const char* kDeep = RP_SUN R"glsl(
layout(location=0) out vec4 result;
layout(location=1) out vec4 more;
float veil(ivec2 at) {
 vec3 was = texelFetch(bareImg, at, 0).rgb, now = texelFetch(sceneImg, at, 0).rgb;
 float k = dot(was, now) / max(dot(was, was), 1e-5), big = max(max(was.r, was.g), was.b) + 0.05;
 vec3 off = abs(now - min(k, 1.0) * was);
 return smoothstep(0.1, 0.3, max(max(off.r, off.g), off.b) / big);
}
bool kept(ivec2 at) { return (sun.kept[at.y >> 5][at.x >> 10] >> (at.x >> 5 & 31) & 1u) != 0u; }
float covered(ivec2 at) { return at == clamp(at, ivec2(p.what.xy), ivec2(p.what.zw)) ? 1.0 - texelFetch(coverImg, at, 0).a : 0.0; }
void main() {
 result = vec4(1.0);
 more = vec4(0.0);
 vec4 lit = texelFetch(coverImg, here, 0);
 if (all(greaterThan(lit, vec4(0.98))) && (sun.atlas.x == 0.0 || all(greaterThan(texelFetch(spotImg, here, 0), vec4(0.99))))) return;
 find_figure();
 if (moves()) return;
 float c = 1.0 - lit.a, over = behind ? 0.0 : veil(here);
 if (over > 0.5) return;
 vec3 dark = sun.dark.rgb, own = behind ? vec3(1.0) : texelFetch(lightImg, here, 0).rgb;
 vec4 sum = vec4(0.0);
 float all = 0.0, same = 0.0;
 if (!behind && c < 0.02) {
  sum = vec4(own, 1.0);
 } else {
  ivec2 hi = textureSize(coverImg, 0) - 1;
  float hop = max(1.0, float(textureSize(coverImg, 0).y) / 720.0), far = place().z;
  vec3 n = normal();
  for (int w = 0; w < 4; w++) {
   vec2 way = w < 2 ? vec2(float(2 * w - 1), 0.0) : vec2(0.0, float(2 * w - 5));
   bool past = !behind, met = !behind;
   for (float k = 1.5; k < 130.0; k *= 1.35) {
    ivec2 at = here + ivec2(round(way * k * hop));
    if (at != clamp(at, ivec2(0), hi) || !kept(at)) break;
    if (met && covered(at) > 0.006) continue;
    if (texelFetch(idImg, at, 0).r > 0.0) continue;
    if (!past) {
     past = true;
     k += 2.0;
     continue;
    }
    float there = 1.0 / (sun.lens.x + sun.lens.y * texelFetch(depthImg, at, 0).r);
    float gap = 0.02 * far * (1.0 + k / (behind ? 5.0 : 20.0));
    bool level = abs(there - far) <= gap;
    if (!met) {
     float weight = pow(there / 40.0, 12.0) / (k * k);
     all += weight;
     if (level && texelFetch(normalImg, at, 0).g > 1.8 && veil(at) < 0.5) same += weight;
     met = true;
     if (level && covered(at) > 0.006) continue;
    }
    if (!level) continue;
    if (!behind && dot(texelFetch(normalImg, at, 0).rgb - 1.0, n) < 0.9) continue;
    sum += vec4(texelFetch(lightImg, at, 0).rgb, 1.0) / (k * k);
    break;
   }
  }
 }
 own = max(own, vec3(1e-3));
 if (sum.a == 0.0) {
  if (!behind) result.rgb = mix(vec3(1.0), min(dark, own) / own, 1.0 - over);
  more.r = behind ? c : 0.0;
  more.g = behind ? 0.0 : 1.0;
  return;
 }
 vec3 open = max(sum.rgb / sum.a, vec3(1e-3)), low = min(dark, open);
 vec3 off = abs(mix(open, low, c) - own) / max(max(open.r, open.g), open.b);
 float trust = behind ? smoothstep(0.2, 0.8, same / max(all, 1e-9)) : 1.0 - smoothstep(0.12, 0.3, max(max(off.r, off.g), off.b));
 result.rgb = mix(vec3(1.0), mix(behind ? vec3(1.0) : min(dark, own) / own, low / open, trust), 1.0 - over);
 vec3 deep = open - low;
 if (!behind && c >= 0.02) c = clamp(dot(open - own, deep) / max(dot(deep, deep), 1e-6), 0.0, 1.0) * trust;
 more.r = c;
 more.g = behind ? trust : 1.0;
}
)glsl";

const char* kSpot = RP_SUN R"glsl(
layout(location=1) out vec4 more;
void main() {
 find_figure();
 if (moves()) discard;
 vec4 at = place();
 Spot s = sun.spots[int(p.what.x)];
 vec3 there = vec3(dot(sun.world[0], at), dot(sun.world[1], at), dot(sun.world[2], at)), n = normal();
 more = vec4(1.0);
 for (int k = 0; k < 4; k++) {
  if (sun.cell[k].x < -1e5) continue;
  vec3 q = vec3(dot(s.at[3 * k], at), dot(s.at[3 * k + 1], at), dot(s.at[3 * k + 2], at));
  if (any(greaterThan(abs(q), vec3(0.5)))) continue;
  float d = 2.0 * sqrt(4.0 * q.x * q.x * q.x * q.x + dot(q.yz, q.yz));
  float open = clamp(clamp(8.0 * dot(n, normalize(there - s.middle[k].xyz)) - 0.2 + s.how[k].z, 0.0, 1.0) + mix(d, 1.0, s.how[k].y), 0.0, 1.0);
  more[k] = mix(s.how[k].x, 1.0, open);
 }
}
)glsl";
