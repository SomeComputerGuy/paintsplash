#include "ui_icons.h"
#include "game_archive.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>

#include <sys/stat.h>
#include <unistd.h>

#include "Cafe/HW/Latte/ISA/LatteReg.h"
#include "Cafe/HW/Latte/LatteAddrLib/LatteAddrLib.h"
#include "../vk/vk_formats.h"

namespace ui_icons {
using game_archive::be16;
using game_archive::be32;
using game_archive::Bytes;

namespace {
bool decode_surface(const uint8_t* b, uint32_t dataSize, uint32_t w, uint32_t h, uint32_t gx2Format, uint32_t tileMode,
                    uint32_t swizzle, Bytes& out, uint32_t& ch, uint32_t slice = 0) {
    gfx::Convert cv{};
    uint32_t bb = 16;
    bool plain = false;
    switch (gx2Format & 0x3F) {
        case 0x1A: plain = true; ch = 4; bb = 4; break;
        case 0x31: cv = gfx::Convert::BC1; ch = 4; bb = 8; break;
        case 0x33: cv = gfx::Convert::BC3; ch = 4; break;
        case 0x34: cv = gfx::Convert::BC4U; ch = 1; bb = 8; break;
        case 0x35: cv = gfx::Convert::BC5U; ch = 2; break;
        default: return false;
    }
    if (!w || !h || w > 4096 || h > 4096) return false;
    LatteAddrLib::AddrSurfaceInfo_OUT info{};
    LatteAddrLib::GX2CalculateSurfaceInfo((Latte::E_GX2SURFFMT)gx2Format, w, h, 1, Latte::E_DIM::DIM_2D,
                                          Latte::MakeGX2TileMode((Latte::E_HWTILEMODE)(tileMode & 31)), 0, 0, &info);
    if (info.surfSize > dataSize / (slice + 1)) return false;
    auto tm = (Latte::E_HWTILEMODE)info.hwTileMode;
    uint32_t pipe = (swizzle >> 8) & 1, bank = (swizzle >> 9) & 3;
    uint32_t bw = plain ? w : (w + 3) / 4, bh = plain ? h : (h + 3) / 4;
    Bytes lin((size_t)bw * bh * bb);
    for (uint32_t y = 0; y < bh; y++)
        for (uint32_t x = 0; x < bw; x++) {
            uint32_t off = Latte::TM_IsMacroTiled(tm)
                               ? LatteAddrLib::ComputeSurfaceAddrFromCoordMacroTiled(x, y, slice, 0, bb * 8, info.pitch, info.height, 1, tm, false, pipe, bank)
                               : LatteAddrLib::ComputeSurfaceAddrFromCoordMicroTiled(x, y, slice, bb * 8, info.pitch, info.height, tm, false);
            if (off <= dataSize && bb <= dataSize - off) memcpy(&lin[((size_t)y * bw + x) * bb], &b[off], bb);
        }
    if (plain) {
        out = std::move(lin);
        return true;
    }
    uint32_t pw = bw * 4;
    Bytes tex((size_t)pw * bh * 4 * ch);
    for (uint32_t y = 0; y < bh; y++) gfx::convert_row(cv, &lin[(size_t)y * bw * bb], &tex[(size_t)y * 4 * pw * ch], bw, pw * ch);
    out.resize((size_t)w * h * ch);
    for (uint32_t y = 0; y < h; y++) memcpy(&out[(size_t)y * w * ch], &tex[(size_t)y * pw * ch], (size_t)w * ch);
    return true;
}
}

namespace {
bool lz11(const uint8_t* in, size_t size, size_t p, size_t n, Bytes& out) {
    out.clear();
    if (p > size || n > (256u << 20) || n > (size - p) * 0x4000) return false;
    out.reserve(n);
    while (out.size() < n && p < size) {
        uint8_t flags = in[p++];
        for (int i = 0; i < 8 && out.size() < n; i++) {
            if (!(flags & (0x80 >> i))) {
                if (p >= size) return false;
                out.push_back(in[p++]);
                continue;
            }
            uint32_t a = p < size ? in[p] : 0, len, dist;
            if (p + (a >> 4 == 1 ? 4 : a >> 4 == 0 ? 3 : 2) > size) return false;
            if (a >> 4 == 0) {
                len = ((a & 15) << 4 | in[p + 1] >> 4) + 0x11;
                dist = ((in[p + 1] & 15) << 8 | in[p + 2]) + 1;
                p += 3;
            } else if (a >> 4 == 1) {
                len = ((a & 15) << 12 | in[p + 1] << 4 | in[p + 2] >> 4) + 0x111;
                dist = ((in[p + 2] & 15) << 8 | in[p + 3]) + 1;
                p += 4;
            } else {
                len = (a >> 4) + 1;
                dist = ((a & 15) << 8 | in[p + 1]) + 1;
                p += 2;
            }
            if (dist > out.size()) return false;
            for (uint32_t k = 0; k < len && out.size() < n; k++) out.push_back(out[out.size() - dist]);
        }
    }
    return out.size() == n;
}

uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
}

bool unpack_lz(const Bytes& in, Bytes& out) {
    if (in.size() < 16 || in[8] != 0x13 || in[12] != 0x11) return false;
    return lz11(in.data(), in.size(), 16, le32(&in[4]), out);
}

bool read_lz(const std::string& path, Bytes& out) {
    Bytes packed;
    return game_archive::read_file(path, packed) && unpack_lz(packed, out);
}

bool lzarc_file(const std::string& path, const std::string& name, Bytes& out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    struct stat st;
    uint8_t hd[12];
    Bytes table, data;
    bool ok = fstat(fileno(f), &st) == 0 && fread(hd, 1, 12, f) == 12;
    uint64_t fileSize = ok ? (uint64_t)st.st_size : 0;
    uint32_t count = ok ? be32(&hd[8]) : 0;
    ok = ok && count < 0x10000 && (uint64_t)count * 0x94 <= fileSize - 12;
    if (ok) {
        table.resize((size_t)count * 0x94);
        ok = fread(table.data(), 1, table.size(), f) == table.size();
    }
    const uint8_t* e = nullptr;
    for (uint32_t i = 0; ok && i < count && !e; i++)
        if (std::string entry((const char*)&table[i * 0x94], strnlen((const char*)&table[i * 0x94], 0x80));
            entry == name || (name[0] == '*' && entry.size() >= name.size() && !entry.compare(entry.size() - name.size() + 1, std::string::npos, name, 1)))
            e = &table[i * 0x94];
    if (e) {
        uint64_t at = be32(e + 0x80), size = be32(e + 0x84);
        ok = size >= 8 && at <= fileSize && size <= fileSize - at;
        if (ok) {
            data.resize(size);
            ok = fseek(f, (long)at, SEEK_SET) == 0 && fread(data.data(), 1, data.size(), f) == data.size();
        }
    }
    fclose(f);
    return e && ok && data[0] == 0x13 && data[4] == 0x11 && lz11(data.data(), data.size(), 8, be32(e + 0x90), out);
}

FILE* open_rgba(const std::string& path, uint32_t w, uint32_t h) {
    FILE* o = fopen(path.c_str(), "wb");
    uint32_t hd[2] = {w, h};
    if (o && fwrite(hd, 4, 2, o) != 2) {
        fclose(o);
        return nullptr;
    }
    return o;
}

bool close_rgba(FILE* o, bool ok) {
    ok = ok && fflush(o) == 0 && fsync(fileno(o)) == 0;
    return fclose(o) == 0 && ok;
}

bool write_rgba(const std::string& path, uint32_t w, uint32_t h, const Bytes& rgba) {
    FILE* o = open_rgba(path, w, h);
    if (o && close_rgba(o, fwrite(rgba.data(), 1, rgba.size(), o) == rgba.size())) return true;
    remove(path.c_str());
    return false;
}

namespace {
void to_rgba(const Bytes& raw, uint32_t ch, Bytes& rgba) {
    if (ch == 4) {
        rgba = raw;
        return;
    }
    if (ch == 1) {
        rgba.assign(raw.size() * 4, 255);
        for (size_t i = 0; i < raw.size(); i++) rgba[i * 4 + 3] = raw[i];
        return;
    }
    rgba.resize(raw.size() * 2);
    for (size_t i = 0; i < raw.size() / 2; i++) rgba[i * 4] = rgba[i * 4 + 1] = rgba[i * 4 + 2] = raw[i * 2], rgba[i * 4 + 3] = raw[i * 2 + 1];
}

bool fits(const Bytes& b, int64_t at, size_t len) { return at >= 0 && (uint64_t)at <= b.size() && len <= b.size() - (size_t)at; }

int64_t rel(const Bytes& b, size_t at) { return (int64_t)(int32_t)be32(&b[at]) + (int64_t)at; }

bool decode_ftex(const Bytes& b, int64_t t, uint32_t& w, uint32_t& h, Bytes& rgba) {
    if (!fits(b, t, 0xB4) || memcmp(&b[t], "FTEX", 4) != 0) return false;
    w = be32(&b[t + 8]);
    h = be32(&b[t + 12]);
    uint32_t format = be32(&b[t + 0x18]), size = be32(&b[t + 0x24]);
    int64_t data = rel(b, t + 0xB0);
    if (!fits(b, data, size)) return false;
    Bytes raw;
    uint32_t ch;
    if (!decode_surface(&b[data], size, w, h, format, be32(&b[t + 0x34]), be32(&b[t + 0x38]), raw, ch)) return false;
    to_rgba(raw, ch, rgba);
    return true;
}

bool entry_name(const Bytes& b, int64_t g, uint64_t i, std::string& name) {
    int64_t e = g + 8 + 16 * (int64_t)i;
    if (!fits(b, e, 16)) return false;
    int64_t s = rel(b, e + 8);
    if (!fits(b, s, 1)) return false;
    name.assign((const char*)&b[s], strnlen((const char*)&b[s], b.size() - s));
    return true;
}

int64_t find_entry(const Bytes& b, int group, const std::string& name) {
    size_t at = 0x20 + 4 * (size_t)group;
    if (b.size() < 0x50 || memcmp(b.data(), "FRES", 4) != 0 || group < 0 || group > 11 || !be32(&b[at])) return -1;
    int64_t g = rel(b, at);
    if (!fits(b, g, 8)) return -1;
    uint64_t n = be32(&b[g + 4]);
    std::string s;
    for (uint64_t i = 1; i <= n && entry_name(b, g, i, s); i++)
        if (s == name) return rel(b, g + 8 + 16 * i + 12);
    return -1;
}

float bef(const Bytes& b, size_t at) {
    uint32_t v = be32(&b[at]);
    float f;
    memcpy(&f, &v, 4);
    return f;
}

bool curve_value(const Bytes& b, int64_t c, float frame, float& out) {
    if (!fits(b, c, 36)) return false;
    uint32_t flags = be16(&b[c]), n = be16(&b[c + 2]), ft = flags & 3, kt = (flags >> 2) & 3, ct = (flags >> 4) & 7;
    uint32_t per = ct == 0 ? 4 : ct == 1 ? 2 : ct == 4 || ct == 6 ? 1 : 0;
    float scale = bef(b, c + 16), offset = bef(b, c + 20);
    int64_t fr = rel(b, c + 28), ky = rel(b, c + 32);
    uint32_t fsize = ft == 0 ? 4 : ft == 1 ? 2 : 1, ksize = kt == 0 ? 4 : kt == 1 ? 2 : 1;
    if (!n || !per || ft == 3 || kt == 3 || !fits(b, fr, (size_t)n * fsize) || !fits(b, ky, (size_t)n * per * ksize)) return false;
    auto at = [&](uint32_t i) {
        return ft == 0 ? bef(b, fr + 4 * i) : ft == 1 ? (int16_t)be16(&b[fr + 2 * i]) / 32.f : (float)b[fr + i];
    };
    auto key = [&](uint32_t i) {
        return kt == 0 ? bef(b, ky + 4 * i) : kt == 1 ? (float)(int16_t)be16(&b[ky + 2 * i]) : (float)(int8_t)b[ky + i];
    };
    uint32_t i = 0;
    while (i + 1 < n && frame >= at(i + 1)) i++;
    float t = 0;
    if (i + 1 < n && at(i + 1) > at(i)) t = std::clamp((frame - at(i)) / (at(i + 1) - at(i)), 0.f, 1.f);
    float v = key(i * per);
    if (per == 4) v += t * (key(i * 4 + 1) + t * (key(i * 4 + 2) + t * key(i * 4 + 3)));
    else if (per == 2) v += t * key(i * 2 + 1);
    out = offset + scale * v;
    return std::isfinite(out);
}
}

bool anim_param(const Bytes& bfres, int group, const std::string& anim, const std::string& param, float frame, float* out, int n,
                uint32_t* frames) {
    int64_t a = find_entry(bfres, group, anim);
    if (bfres.size() < 8 || be32(&bfres[4]) < 0x03040000 || !fits(bfres, a, 52) || memcmp(&bfres[a], "FSHU", 4) != 0) return false;
    if (frames) *frames = be32(&bfres[a + 16]);
    uint32_t mats = be16(&bfres[a + 20]);
    int64_t m = rel(bfres, a + 44);
    for (uint32_t k = 0; k < mats; k++, m += 32) {
        if (!fits(bfres, m, 32)) return false;
        uint32_t params = be16(&bfres[m]);
        int64_t info = rel(bfres, m + 20), curves = rel(bfres, m + 24), consts = rel(bfres, m + 28);
        for (uint32_t p = 0; p < params; p++) {
            int64_t q = info + 16 * (int64_t)p;
            if (!fits(bfres, q, 16)) return false;
            int64_t s = rel(bfres, q + 12);
            if (!fits(bfres, s, 1) || param != std::string((const char*)&bfres[s], strnlen((const char*)&bfres[s], bfres.size() - s))) continue;
            uint32_t c0 = be16(&bfres[q]), nc = be16(&bfres[q + 2]) + be16(&bfres[q + 4]), k0 = be16(&bfres[q + 6]), nk = be16(&bfres[q + 8]);
            for (uint32_t i = 0; i < nk; i++) {
                int64_t e = consts + 8 * (int64_t)(k0 + i);
                if (!fits(bfres, e, 8)) return false;
                uint32_t slot = be32(&bfres[e]) / 4;
                if (slot < (uint32_t)n) out[slot] = bef(bfres, e + 4);
            }
            for (uint32_t i = 0; i < nc; i++) {
                int64_t c = curves + 36 * (int64_t)(c0 + i);
                float v;
                if (!curve_value(bfres, c, frame, v)) return false;
                uint32_t slot = be32(&bfres[c + 4]) / 4;
                if (slot < (uint32_t)n) out[slot] = v;
            }
            return true;
        }
    }
    return false;
}

bool tex_pattern(const Bytes& b, const std::string& anim, Pattern& p) {
    int64_t a = find_entry(b, 6, anim);
    if (b.size() < 8 || be32(&b[4]) < 0x03040000 || !fits(b, a, 0x38) || memcmp(&b[a], "FTXP", 4) != 0 || !be16(&b[a + 22]) ||
        !be32(&b[a + 44]) || !be32(&b[a + 48]))
        return false;
    p = Pattern{};
    p.loop = be16(&b[a + 12]) & 4;
    p.frames = std::max<uint32_t>(1, be32(&b[a + 16]));
    int64_t d = rel(b, a + 48), m = rel(b, a + 44);
    if (p.frames < 1 || p.frames > 100000 || !fits(b, d, 8) || !fits(b, m, 28) || !be16(&b[m]) || !be32(&b[m + 16])) return false;
    uint64_t n = be32(&b[d + 4]);
    if (n < 1 || n > 4096) return false;
    p.textures.resize(n);
    for (uint64_t i = 0; i < n; i++)
        if (!entry_name(b, d, i + 1, p.textures[i])) return false;
    int64_t info = rel(b, m + 16);
    if (!fits(b, info, 8)) return false;
    int ci = (int8_t)b[info];
    uint32_t base = 0;
    if (be32(&b[m + 24])) {
        int64_t at = rel(b, m + 24);
        if (!fits(b, at, 2)) return false;
        base = be16(&b[at]);
    }
    if (ci < 0 || ci >= be16(&b[m + 2])) {
        p.keys = {{0.f, base}};
        return base < n;
    }
    int64_t c = rel(b, m + 20) + 36 * (int64_t)ci;
    if (!fits(b, c, 36)) return false;
    uint32_t flags = be16(&b[c]), keys = be16(&b[c + 2]), ft = flags & 3, kt = (flags >> 2) & 3;
    int64_t fr = rel(b, c + 28), ky = rel(b, c + 32);
    uint32_t fsize = ft == 0 ? 4 : ft == 1 ? 2 : 1, ksize = kt == 0 ? 4 : kt == 1 ? 2 : 1;
    if (((flags >> 4) & 7) != 4 || !keys || ft == 3 || kt == 3 || !fits(b, fr, (size_t)keys * fsize) || !fits(b, ky, (size_t)keys * ksize))
        return false;
    int32_t offset = (int32_t)be32(&b[c + 20]);
    for (uint32_t i = 0; i < keys; i++) {
        float f = ft == 0 ? bef(b, fr + 4 * i) : ft == 1 ? (int16_t)be16(&b[fr + 2 * i]) / 32.f : (float)b[fr + i];
        int64_t v = (int64_t)offset + (kt == 0 ? (int32_t)be32(&b[ky + 4 * i]) : kt == 1 ? (int16_t)be16(&b[ky + 2 * i]) : (int8_t)b[ky + i]);
        if (!std::isfinite(f) || v < 0 || (uint64_t)v >= n || (i && f < p.keys.back().first)) return false;
        p.keys.push_back({f, (uint32_t)v});
    }
    return true;
}

bool texture(const Bytes& bfres, const std::string& name, uint32_t& w, uint32_t& h, Bytes& rgba) {
    return decode_ftex(bfres, find_entry(bfres, 1, name), w, h, rgba);
}

int extract(const std::string& gameDir, const std::string& outDir, const std::vector<Request>& requests) try {
    int written = 0;
    std::string last;
    Bytes res;
    for (const Request& r : requests) {
        if (r.file != last) {
            if (!read_lz(gameDir + "/content/" + r.file + ".bfres.lz", res)) res.clear();
            last = r.file;
        }
        uint32_t w, h;
        Bytes rgba;
        if (texture(res, r.texture, w, h, rgba) && write_rgba(outDir + "/" + r.texture + ".rgba", w, h, rgba)) written++;
    }
    return written;
} catch (const std::exception&) {
    return 0;
}

namespace {
void doubled(const std::vector<float>& in, int w, int h, std::vector<float>& mid, std::vector<float>& out) {
    constexpr float kNear[4] = {-0.0703125f, 0.8671875f, 0.2265625f, -0.0234375f};
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float before = 0, after = 0;
            for (int d = -2; d <= 2; d++) {
                if (x + d < 0 || x + d >= w) continue;
                const float v = in[(size_t)y * w + x + d];
                if (d < 2) before += v * kNear[1 - d];
                if (d > -2) after += v * kNear[1 + d];
            }
            mid[((size_t)y * w + x) * 2] = before;
            mid[((size_t)y * w + x) * 2 + 1] = after;
        }
    const int wide = 2 * w;
    std::fill(out.begin(), out.end(), 0.f);
    for (int y = 0; y < h; y++)
        for (int d = -2; d <= 2; d++) {
            if (y + d < 0 || y + d >= h) continue;
            const float *from = &mid[(size_t)(y + d) * wide], up = d < 2 ? kNear[1 - d] : 0, down = d > -2 ? kNear[1 + d] : 0;
            float *before = &out[(size_t)y * 2 * wide], *after = before + wide;
            for (int x = 0; x < wide; x++) before[x] += from[x] * up, after[x] += from[x] * down;
        }
}

void enlarge(const uint8_t* cell, int w, int h, uint8_t* out) {
    int x0 = w, y0 = h, x1 = -1, y1 = -1;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (cell[y * w + x]) x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = y;
    if (x1 < 0) return;
    x0 = std::max(0, x0 - 2), y0 = std::max(0, y0 - 2), x1 = std::min(w - 1, x1 + 2), y1 = std::min(h - 1, y1 + 2);
    const int bw = x1 + 1 - x0, bh = y1 + 1 - y0, wide = 2 * bw;
    const size_t n = (size_t)bw * bh;
    std::vector<float> small(n), left(n), mid(2 * n), more(4 * n), big(4 * n);
    for (int y = 0; y < bh; y++)
        for (int x = 0; x < bw; x++) left[(size_t)y * bw + x] = small[(size_t)y * bw + x] = cell[(y0 + y) * w + x0 + x] / 255.f;
    const auto step = [](float v) { return std::clamp(2 * v - 0.5f, 0.f, 1.f); };
    for (int pass = 0; pass < 4; pass++) {
        if (pass)
            for (int y = 0; y < bh; y++)
                for (int x = 0; x < bw; x++) {
                    const float *a = &big[(size_t)(2 * y * wide + 2 * x)], *b = a + wide;
                    left[(size_t)y * bw + x] = small[(size_t)y * bw + x] - (step(a[0]) + step(a[1]) + step(b[0]) + step(b[1])) / 4;
                }
        doubled(left, bw, bh, mid, more);
        for (size_t i = 0; i < big.size(); i++) big[i] = std::clamp(big[i] + more[i], 0.f, 1.f);
    }
    for (int y = 0; y < 2 * bh; y++)
        for (int x = 0; x < wide; x++) out[(size_t)(2 * y0 + y) * 2 * w + 2 * x0 + x] = (uint8_t)std::lround(255 * big[(size_t)y * wide + x]);
}
}

bool extract_font(const std::string& gameDir, const std::string& outDir, const std::string& font) try {
    Bytes f;
    if (!read_lz(gameDir + "/content/fonts/" + font + ".bffnt.lz", f) || f.size() < 0x40 || memcmp(f.data(), "FFNT", 4) != 0) return false;
    const uint8_t *finf = nullptr, *tglp = nullptr;
    std::vector<const uint8_t*> cwdh, cmap;
    for (size_t p = be16(&f[6]); p + 8 <= f.size();) {
        uint32_t sz = be32(&f[p + 4]);
        if (sz < 8 || sz > f.size() - p) break;
        bool small = false;
        if (!memcmp(&f[p], "FINF", 4)) finf = &f[p], small = sz < 20;
        else if (!memcmp(&f[p], "TGLP", 4)) tglp = &f[p], small = sz < 32;
        else if (!memcmp(&f[p], "CWDH", 4)) cwdh.push_back(&f[p]), small = sz < 16;
        else if (!memcmp(&f[p], "CMAP", 4)) cmap.push_back(&f[p]), small = sz < 22;
        if (small) return false;
        p += sz;
    }
    if (!finf || !tglp) return false;
    uint32_t cw = tglp[8], chh = tglp[9], sheets = tglp[10], sheetSize = be32(tglp + 12), baseline = be16(tglp + 16);
    uint32_t format = be16(tglp + 18) & 0x7FFF, cols = be16(tglp + 20), rows = be16(tglp + 22), sw = be16(tglp + 24), sh = be16(tglp + 26);
    uint32_t data = be32(tglp + 28);
    if (format != 12 && format != 13) return false;
    if (!cw || !chh || !sheets || !cols || !rows || cols * (cw + 1) > sw || rows * (chh + 1) > sh || !baseline || baseline > chh) return false;
    const uint32_t planes = format == 12 ? 1 : 2, per = cols * rows, cell = cw * chh;
    std::vector<Bytes> sheet(sheets);
    for (uint32_t i = 0; i < sheets; i++) {
        if (data > f.size() || (uint64_t)(i + 1) * sheetSize > f.size() - data) return false;
        uint32_t ch;
        if (!decode_surface(&f[data], (i + 1) * sheetSize, sw, sh, format == 12 ? 0x34 : 0x35, 4, 0, sheet[i], ch, i)) return false;
    }
    const std::array<int, 3> def = {(int8_t)finf[16], finf[17], finf[18]};
    std::vector<std::array<int, 3>> widths;
    for (const uint8_t* c : cwdh) {
        uint32_t first = be16(c + 8), last = be16(c + 10);
        if (last < first || 16 + (last - first + 1) * 3 > be32(c + 4)) continue;
        if (widths.size() <= last) widths.resize(last + 1, def);
        for (uint32_t g = first; g <= last; g++) {
            const uint8_t* e = c + 16 + (g - first) * 3;
            widths[g] = {(int8_t)e[0], e[1], e[2]};
        }
    }
    struct Ink {
        int from = -1, to = -1;
    };
    std::vector<Bytes> cells(per * sheets);
    std::vector<Ink> ink(cells.size());
    size_t used = 0;
    const auto fetch = [&](uint32_t index) {
        if (!cells[index].empty()) return;
        used = std::max<size_t>(used, index + 1);
        Bytes& c = cells[index];
        c.resize((size_t)cell * planes);
        const uint32_t x0 = index % per % cols * (cw + 1) + 1, y0 = index % per / cols * (chh + 1) + 1;
        for (uint32_t p = 0; p < planes; p++)
            for (uint32_t y = 0; y < chh; y++)
                for (uint32_t x = 0; x < cw; x++) c[(p * chh + y) * cw + x] = sheet[index / per][((size_t)(sh - 1 - y0 - y) * sw + x0 + x) * planes + p];
        const uint8_t* edge = &c[(size_t)cell * (planes - 1)];
        for (uint32_t i = 0; i < cell; i++)
            if (const int x = (int)(i % cw); edge[i]) ink[index].from = ink[index].from < 0 ? x : std::min(ink[index].from, x), ink[index].to = std::max(ink[index].to, x);
    };
    int top = -1, end = 0, outer = -1;
    std::string out;
    char line[96];
    std::vector<bool> seen(0x10000);
    auto put = [&](uint32_t code, uint32_t index) {
        if (index == 0xFFFF || code > 0xFFFF || seen[code]) return;
        seen[code] = true;
        const std::array<int, 3>& w = index < widths.size() ? widths[index] : def;
        if (index >= cells.size() || w[1] > (int)cw || w[2] > 4 * (int)cw) return;
        fetch(index);
        if (code == 'H')
            for (uint32_t i = 0; i < cell; i++) {
                const int y = (int)(i / cw), edge = cells[index][cell * (planes - 1) + i];
                if (edge > 127 && outer < 0) outer = y;
                if (std::min(edge, (int)cells[index][i]) <= 127) continue;
                if (top < 0) top = y;
                end = y + 1;
            }
        snprintf(line, sizeof line, "%u %u %d %d %d %d\n", code, index, w[0], w[2], ink[index].from, ink[index].to);
        out += line;
    };
    for (const uint8_t* m : cmap) {
        uint32_t first = be16(m + 8), last = be16(m + 10), method = be16(m + 12), size = be32(m + 4);
        const uint8_t* d = m + 20;
        if (method == 0) {
            for (uint32_t c = first; c <= last; c++) put(c, be16(d) + (c - first));
        } else if (method == 1) {
            if (20 + (last - first + 1) * 2 > size) continue;
            for (uint32_t c = first; c <= last; c++) put(c, be16(d + (c - first) * 2));
        } else {
            uint32_t n = be16(d);
            if (22 + n * 4 > size) continue;
            for (uint32_t k = 0; k < n; k++) put(be16(d + 2 + k * 4), be16(d + 4 + k * 4));
        }
    }
    snprintf(line, sizeof line, "cell %u %u %u %zu %u %d %d %d\n", cw, chh, baseline, used, planes, top, end, outer);
    out.insert(0, line);
    Bytes big(used * planes * cell * 4);
    for (size_t i = 0; i < used; i++)
        for (uint32_t p = 0; p < planes && !cells[i].empty(); p++) enlarge(&cells[i][(size_t)p * cell], (int)cw, (int)chh, &big[(i * planes + p) * cell * 4]);
    const auto write = [&](const char* end, const void* from, size_t size) {
        FILE* o = fopen((outDir + "/" + font + end).c_str(), "wb");
        if (!o) return false;
        const bool ok = fwrite(from, 1, size, o) == size;
        return fclose(o) == 0 && ok;
    };
    return write(".cells", big.data(), big.size()) && write(".txt", out.data(), out.size());
} catch (const std::exception&) {
    return false;
}
}
