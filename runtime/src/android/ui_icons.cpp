#include "ui_icons.h"
#include "game_archive.h"

#include <array>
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
    gfx::Convert cv;
    uint32_t bb = 16;
    switch (gx2Format & 0x3F) {
        case 0x31: cv = gfx::Convert::BC1; ch = 4; bb = 8; break;
        case 0x33: cv = gfx::Convert::BC3; ch = 4; break;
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
    uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4;
    Bytes lin((size_t)bw * bh * bb);
    for (uint32_t y = 0; y < bh; y++)
        for (uint32_t x = 0; x < bw; x++) {
            uint32_t off = Latte::TM_IsMacroTiled(tm)
                               ? LatteAddrLib::ComputeSurfaceAddrFromCoordMacroTiled(x, y, slice, 0, bb * 8, info.pitch, info.height, 1, tm, false, pipe, bank)
                               : LatteAddrLib::ComputeSurfaceAddrFromCoordMicroTiled(x, y, slice, bb * 8, info.pitch, info.height, tm, false);
            if (off <= dataSize && bb <= dataSize - off) memcpy(&lin[((size_t)y * bw + x) * bb], &b[off], bb);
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
        if (name == std::string((const char*)&table[i * 0x94], strnlen((const char*)&table[i * 0x94], 0x80))) e = &table[i * 0x94];
    if (e) {
        uint64_t at = be32(e + 0x80), size = be32(e + 0x84);
        ok = size >= 8 && at <= fileSize && size <= fileSize - at;
        if (ok) {
            data.resize(size);
            ok = fseek(f, (long)at, SEEK_SET) == 0 && fread(data.data(), 1, data.size(), f) == data.size();
        }
    }
    fclose(f);
    return e && ok && data[0] == 0x13 && data[4] == 0x11 && lz11(data.data(), data.size(), 8, be32(e + 0x8C), out);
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
    return o && close_rgba(o, fwrite(rgba.data(), 1, rgba.size(), o) == rgba.size());
}

namespace {
void to_rgba(const Bytes& raw, uint32_t ch, Bytes& rgba) {
    if (ch == 4) {
        rgba = raw;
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

int64_t find_texture(const Bytes& b, const std::string& name) {
    if (b.size() < 0x50 || memcmp(b.data(), "FRES", 4) != 0 || !be32(&b[0x24])) return -1;
    int64_t g = rel(b, 0x24);
    if (!fits(b, g, 8)) return -1;
    uint64_t n = be32(&b[g + 4]);
    for (uint64_t i = 1; i <= n && fits(b, g + 8 + 16 * (int64_t)i, 16); i++) {
        size_t e = g + 8 + 16 * i;
        int64_t s = rel(b, e + 8);
        if (fits(b, s, 1) && name == std::string((const char*)&b[s], strnlen((const char*)&b[s], b.size() - s))) return rel(b, e + 12);
    }
    return -1;
}
}

bool texture(const Bytes& bfres, const std::string& name, uint32_t& w, uint32_t& h, Bytes& rgba) {
    return decode_ftex(bfres, find_texture(bfres, name), w, h, rgba);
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
    if (format != 13) return false;
    for (uint32_t i = 0; i < sheets; i++) {
        if (data > f.size() || (uint64_t)(i + 1) * sheetSize > f.size() - data) return false;
        Bytes raw, rgba;
        uint32_t ch;
        if (!decode_surface(&f[data], (i + 1) * sheetSize, sw, sh, 0x35, 4, 0, raw, ch, i)) return false;
        to_rgba(raw, ch, rgba);
        if (!write_rgba(outDir + "/" + font + "_" + std::to_string(i) + ".rgba", sw, sh, rgba)) return false;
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
    std::string out;
    char line[96];
    snprintf(line, sizeof line, "cell %u %u %u %u %u %u %u %u\n", cw, chh, baseline, cols, rows, sw, sh, sheets);
    out += line;
    std::vector<bool> seen(0x10000);
    auto put = [&](uint32_t code, uint32_t index) {
        if (index == 0xFFFF || code > 0xFFFF || seen[code]) return;
        seen[code] = true;
        const std::array<int, 3>& w = index < widths.size() ? widths[index] : def;
        snprintf(line, sizeof line, "%u %u %d %d %d\n", code, index, w[0], w[1], w[2]);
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
    FILE* o = fopen((outDir + "/" + font + ".txt").c_str(), "wb");
    if (!o) return false;
    bool ok = fwrite(out.data(), 1, out.size(), o) == out.size();
    return fclose(o) == 0 && ok;
} catch (const std::exception&) {
    return false;
}
}
