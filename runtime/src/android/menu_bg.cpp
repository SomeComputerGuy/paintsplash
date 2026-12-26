#include "menu_bg.h"
#include "ui_icons.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <functional>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

namespace menu_bg {
namespace {
using Bytes = std::vector<uint8_t>;

struct Texture {
    int w = 0, h = 0;
    Bytes rgba;
};

float mitchell(float x) {
    x = std::fabs(x);
    if (x < 1) return (7 * x * x * x - 12 * x * x + 16.f / 3) / 6;
    if (x < 2) return (-7.f / 3 * x * x * x + 12 * x * x - 20 * x + 32.f / 3) / 6;
    return 0;
}

struct Taps {
    std::vector<int> first, count;
    std::vector<float> weight;
    int span = 0;
};

Taps taps(int from, int len, int to) {
    Taps t;
    float scale = (float)len / to, stretch = std::max(scale, 1.f);
    t.span = (int)std::ceil(2 * stretch) * 2 + 1;
    t.first.resize(to);
    t.count.resize(to);
    t.weight.assign((size_t)to * t.span, 0);
    for (int i = 0; i < to; i++) {
        float centre = (i + 0.5f) * scale;
        int lo = std::max(0, (int)std::floor(centre - 2 * stretch)), hi = std::min(len - 1, (int)std::ceil(centre + 2 * stretch));
        hi = std::min(hi, lo + t.span - 1);
        float sum = 0;
        for (int k = lo; k <= hi; k++) sum += t.weight[(size_t)i * t.span + k - lo] = mitchell((k + 0.5f - centre) / stretch);
        for (int k = lo; k <= hi && sum != 0; k++) t.weight[(size_t)i * t.span + k - lo] /= sum;
        t.first[i] = from + lo;
        t.count[i] = hi - lo + 1;
    }
    return t;
}

class Resized {
public:
    Resized(const Texture& src, int x0, int y0, int cw, int ch, int w, int h)
        : src(src), tx(taps(x0, cw, w)), ty(taps(y0, ch, h)), w(w), lines((size_t)ty.span * w * 4), held(ty.span, -1) {}

    void row(int y, float* out) {
        std::fill(out, out + (size_t)w * 4, 0.f);
        for (int k = 0; k < ty.count[y]; k++) {
            const float* s = line(ty.first[y] + k);
            float g = ty.weight[(size_t)y * ty.span + k];
            for (int i = 0; i < w * 4; i++) out[i] += s[i] * g;
        }
        for (int i = 0; i < w * 4; i++) out[i] = std::clamp(out[i], 0.f, 255.f);
    }

private:
    const float* line(int sy) {
        int at = sy % ty.span;
        float* o = &lines[(size_t)at * w * 4];
        if (held[at] == sy) return o;
        held[at] = sy;
        std::fill(o, o + (size_t)w * 4, 0.f);
        const uint8_t* r = &src.rgba[(size_t)sy * src.w * 4];
        for (int x = 0; x < w; x++)
            for (int k = 0; k < tx.count[x]; k++) {
                const uint8_t* s = r + (size_t)(tx.first[x] + k) * 4;
                float g = tx.weight[(size_t)x * tx.span + k], a = s[3] / 255.f;
                for (int c = 0; c < 3; c++) o[x * 4 + c] += s[c] * a * g;
                o[x * 4 + 3] += s[3] * g;
            }
        return o;
    }

    const Texture& src;
    Taps tx, ty;
    int w;
    std::vector<float> lines;
    std::vector<int> held;
};

class Blurred {
public:
    using Source = std::function<void(int, float*)>;

    Blurred(int w, int h, int n, float sigma, Source src)
        : r((int)std::ceil(4 * sigma)), h(h), len(w * n), n(n), k(2 * r + 1), src(std::move(src)),
          lines((size_t)(2 * r + 1) * len), raw(len), last(len) {
        float sum = 0;
        for (int i = -r; i <= r; i++) sum += k[i + r] = std::exp(-(float)(i * i) / (2 * sigma * sigma));
        for (float& v : k) v /= sum;
    }

    void row(int y, float* out) {
        for (; made <= std::min(y + r, h - 1); made++) {
            this->src(made, raw.data());
            float* o = &lines[(size_t)(made % (2 * r + 1)) * len];
            if (made > 0 && raw == last) {
                memcpy(o, &lines[(size_t)((made - 1) % (2 * r + 1)) * len], len * sizeof(float));
                continue;
            }
            last = raw;
            int px = len / n;
            for (int i = 0; i < px; i++) {
                float acc[4] = {};
                for (int j = -r; j <= r; j++) {
                    const float* s = &raw[(size_t)std::clamp(i + j, 0, px - 1) * n];
                    for (int c = 0; c < n; c++) acc[c] += s[c] * k[j + r];
                }
                memcpy(&o[(size_t)i * n], acc, n * sizeof(float));
            }
        }
        std::fill(out, out + len, 0.f);
        for (int j = -r; j <= r; j++) {
            const float* s = &lines[(size_t)(std::clamp(y + j, 0, h - 1) % (2 * r + 1)) * len];
            for (int i = 0; i < len; i++) out[i] += s[i] * k[j + r];
        }
    }

private:
    int r, h, len, n, made = 0;
    std::vector<float> k;
    Source src;
    std::vector<float> lines, raw, last;
};

bool texture(const Bytes& bfres, const char* name, Texture& out) {
    uint32_t w, h;
    if (!ui_icons::texture(bfres, name, w, h, out.rgba) || (uint64_t)w * h > 2048 * 2048) return false;
    out.w = (int)w;
    out.h = (int)h;
    return true;
}

struct Crop {
    int x, y, w, h;
};

std::vector<std::string> titles(const std::string& dir, const std::string& prefix) {
    std::vector<std::string> names;
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d)) {
            std::string n = e->d_name;
            if (n.rfind(prefix, 0) == 0 && n.size() > prefix.size() + 9 && n.compare(n.size() - 9, 9, ".bfres.lz") == 0) names.push_back(n);
        }
        closedir(d);
    }
    std::sort(names.begin(), names.end());
    return names;
}

bool sync_dir(const std::string& dir) {
    int fd = open(dir.c_str(), O_RDONLY | O_DIRECTORY);
    bool synced = fd >= 0 && fsync(fd) == 0;
    if (fd >= 0) close(fd);
    return synced;
}

bool boot_bg(const std::string& content, Texture& out, Crop& crop) {
    std::string dir = content + "/Graphics/UI/Title";
    std::vector<std::string> names = titles(dir, "BootBg.");
    Bytes b;
    for (const std::string& n : names)
        if (ui_icons::read_lz(dir + "/" + n, b) && texture(b, "lg_UI_Title_BootBg_color", out)) {
            crop = n.rfind("BootBg.JPN_", 0) == 0 ? Crop{175, 196, 930, 523} : Crop{140, 158, 1000, 562};
            return true;
        }
    return false;
}

struct Pose {
    const char* frame;
    float scale;
};

struct Figure {
    const char* archive;
    const char* file;
    std::vector<Pose> poses;
};

const Figure CAST[] = {
        {"COMMON_PLAYER", "Graphics/Character/Player/MAR.Default.bfres",
         {{"Pera_Albedo.0017", 0.63f}, {"Pera_Albedo.0001", 0.63f}, {"Pera_Albedo.0003", 0.63f}, {"Pera_Albedo.0012", 0.63f},
          {"Pera_Albedo.0060", 0.63f}, {"Pera_Albedo.0138", 0.63f}, {"Pera_Albedo.0143", 0.63f}, {"Pera_Albedo.0145", 0.63f},
          {"Pera_Albedo.0147", 0.63f}, {"Pera_Albedo.0158", 0.63f}, {"Pera_Albedo.0164", 0.63f}, {"Pera_Albedo.0178", 0.63f},
          {"Pera_Albedo.0014", 0.63f}, {"Pera_Albedo.0064", 0.63f}, {"Pera_Albedo.0116", 0.63f}, {"Pera_Albedo.0129", 0.63f},
          {"Pera_Albedo.0154", 0.63f}, {"Pera_Albedo.0170", 0.63f}, {"Pera_Albedo.0208", 0.63f}, {"Pera_Albedo.0220", 0.63f},
          {"Pera_Albedo.0249", 0.63f}, {"Pera_Albedo.0253", 0.63f}, {"Pera_Albedo.0277", 0.63f}, {"Pera_Albedo.0295", 0.63f},
          {"Pera_Albedo.0316", 0.63f}, {"Pera_Albedo.0346", 0.63f}, {"Pera_Albedo.0364", 0.63f}, {"Pera_Albedo.0375", 0.63f}}},
        {"Fld_TN", "Graphics/Character/Npc/KNP.Default.bfres",
         {{"Pera_Albedo.0058", 0.75f}, {"Pera_Albedo.0001", 0.75f}, {"Pera_Albedo.0004", 0.75f}, {"Pera_Albedo.0012", 0.75f},
          {"Pera_Albedo.0014", 0.75f}, {"Pera_Albedo.0019", 0.75f}, {"Pera_Albedo.0031", 0.75f}, {"Pera_Albedo.0047", 0.75f},
          {"Pera_Albedo.0056", 0.75f}, {"Pera_Albedo.0101", 0.75f}, {"Pera_Albedo.0104", 0.75f}, {"Pera_Albedo.0121", 0.75f},
          {"Pera_Albedo.0002", 0.75f}, {"Pera_Albedo.0016", 0.75f}, {"Pera_Albedo.0044", 0.75f}, {"Pera_Albedo.0068", 0.75f},
          {"Pera_Albedo.0089", 0.75f}, {"Pera_Albedo.0122", 0.75f}, {"Pera_Albedo.0125", 0.75f}, {"Pera_Albedo.0130", 0.75f},
          {"Pera_Albedo.0135", 0.75f}}},
        {"COMMON", "Graphics/Character/Npc/PKY.Default.bfres",
         {{"Pera_Albedo.0013", 0.82f}, {"Pera_Albedo.0001", 0.82f}, {"Pera_Albedo.0002", 0.82f}, {"Pera_Albedo.0004", 0.82f},
          {"Pera_Albedo.0005", 0.82f}, {"Pera_Albedo.0006", 0.82f}, {"Pera_Albedo.0011", 0.82f}, {"Pera_Albedo.0012", 0.82f},
          {"Pera_Albedo.0016", 0.82f}, {"Pera_Albedo.0022", 0.82f}, {"Pera_Albedo.0023", 0.82f}, {"Pera_Albedo.0003", 0.82f},
          {"Pera_Albedo.0008", 0.82f}, {"Pera_Albedo.0017", 0.82f}}},
        {"Fld_TN", "Graphics/Character/Npc/LUG.Default.bfres",
         {{"Pera_Albedo.0045", 0.64f}, {"Pera_Albedo.0001", 0.64f}, {"Pera_Albedo.0004", 0.64f}, {"Pera_Albedo.0006", 0.64f},
          {"Pera_Albedo.0010", 0.64f}, {"Pera_Albedo.0013", 0.64f}, {"Pera_Albedo.0028", 0.64f}, {"Pera_Albedo.0035", 0.64f},
          {"Pera_Albedo.0047", 0.64f}, {"Pera_Albedo.0050", 0.64f}, {"Pera_Albedo.0051", 0.38f}, {"Pera_Albedo.0039", 0.64f},
          {"Pera_Albedo.0046", 0.64f}, {"Pera_Albedo.0048", 0.64f}}},
        {"Fld_TN", "Graphics/Character/Npc/PCH.Default.bfres",
         {{"Pera_Albedo.0119", 0.55f}, {"Pera_Albedo.0001", 0.55f}, {"Pera_Albedo.0003", 0.55f}, {"Pera_Albedo.0014", 0.55f},
          {"Pera_Albedo.0021", 0.55f}, {"Pera_Albedo.0029", 0.55f}, {"Pera_Albedo.0044", 0.55f}, {"Pera_Albedo.0062", 0.234f},
          {"Pera_Albedo.0080", 0.55f}, {"Pera_Albedo.0096", 0.55f}, {"Pera_Albedo.0118", 0.55f}, {"Pera_Albedo.0120", 0.55f},
          {"Pera_Albedo.0054", 0.55f}, {"Pera_Albedo.0058", 0.55f}, {"Pera_Albedo.0061", 0.55f}, {"Pera_Albedo.0065", 0.55f},
          {"Pera_Albedo.0066", 0.55f}, {"Pera_Albedo.0091", 0.55f}, {"Pera_Albedo.0097", 0.55f}, {"Pera_Albedo.0107", 0.55f},
          {"Pera_Albedo.0111", 0.55f}}},
};

constexpr int STRIP = 64, HEAD = 16;

struct Deflate {
    z_stream z{};
    bool ok = deflateInit(&z, 3) == Z_OK;
    ~Deflate() {
        if (ok) deflateEnd(&z);
    }
};

bool save(const std::string& file, int w, int h, int ch, const std::function<void(int, uint8_t*)>& row) {
    std::string tmp = file + ".tmp";
    size_t len = (size_t)w * ch;
    int n = (h + STRIP - 1) / STRIP;
    std::vector<uint32_t> size(n);
    Bytes line(len), prev(len), diff(len), packed(1 << 16);
    Deflate d;
    FILE* o = ui_icons::open_rgba(tmp, w, h);
    if (!o) return false;
    uint32_t form[2] = {(uint32_t)ch, (uint32_t)n};
    bool ok = d.ok && fwrite(form, 4, 2, o) == 2 && fwrite(size.data(), 4, n, o) == (size_t)n;
    for (int y = 0; y < h && ok; y++) {
        if (y % STRIP == 0) {
            std::fill(prev.begin(), prev.end(), 0);
            ok = deflateReset(&d.z) == Z_OK;
        }
        row(y, line.data());
        for (size_t i = 0; i < len; i++) diff[i] = line[i] - prev[i];
        std::swap(line, prev);
        int flush = y % STRIP == STRIP - 1 || y == h - 1 ? Z_FINISH : Z_NO_FLUSH, r;
        d.z.next_in = diff.data();
        d.z.avail_in = (uInt)len;
        do {
            d.z.next_out = packed.data();
            d.z.avail_out = (uInt)packed.size();
            r = deflate(&d.z, flush);
            size_t got = packed.size() - d.z.avail_out;
            size[y / STRIP] += (uint32_t)got;
            ok = r != Z_STREAM_ERROR && fwrite(packed.data(), 1, got, o) == got;
        } while (ok && (flush == Z_FINISH ? r != Z_STREAM_END : d.z.avail_out == 0));
    }
    ok = ok && fseek(o, HEAD, SEEK_SET) == 0 && fwrite(size.data(), 4, n, o) == (size_t)n;
    return ui_icons::close_rgba(o, ok) && rename(tmp.c_str(), file.c_str()) == 0;
}

uint8_t byte(float v, float top) { return (uint8_t)std::lround(std::clamp(v, 0.f, top)); }

bool background(const std::string& content, const std::string& file, int w, int h) {
    Texture paper, boot;
    Crop crop;
    {
        Bytes b;
        if (!ui_icons::read_lz(content + "/Graphics/UI/WorldTran/TN_Bg.bfres.lz", b) || !texture(b, "TN_Bg", paper)) return false;
    }
    if (!boot_bg(content, boot, crop) || boot.w < crop.x + crop.w || boot.h < crop.y + crop.h) return false;
    float sx = (float)w / W, sy = (float)h / H;
    int x0 = (int)std::lround(95 * sx), y0 = (int)std::lround(140 * sy), x1 = (int)std::lround(1830 * sx), y1 = (int)std::lround(945 * sy),
        r = (int)std::lround(40 * sy);
    Resized card(paper, 0, 0, paper.w, paper.h, w, h), scene(boot, crop.x, crop.y, crop.w, crop.h, w, h);
    Blurred blurred(w, h, 4, 2.5f * sy, [&](int y, float* o) { scene.row(y, o); });
    Blurred mask(w, h, 1, 18 * sy, [&](int y, float* o) {
        for (int x = 0; x < w; x++) {
            float dx = std::max({x0 + r - x - 0.f, 0.f, x - (x1 - r) + 0.f}), dy = std::max({y0 + r - y - 0.f, 0.f, y - (y1 - r) + 0.f});
            bool in = x >= x0 && x <= x1 && y >= y0 && y <= y1 && dx * dx + dy * dy <= r * r;
            o[x] = in ? 183 / 255.f : 0;
        }
    });
    std::vector<float> c((size_t)w * 4), s((size_t)w * 4), m(w);
    return save(file, w, h, 3, [&](int y, uint8_t* out) {
        card.row(y, c.data());
        blurred.row(y, s.data());
        mask.row(y, m.data());
        for (int x = 0; x < w; x++) {
            for (int i = 0; i < 3; i++) {
                float paint = c[x * 4 + i] * m[x];
                out[x * 3 + i] = byte(paint + s[x * 4 + i] * (1 - m[x]), 255.f);
            }
        }
    });
}

bool cutout(const Texture& frame, float scale, const std::string& file, int* tall = nullptr) {
    int w = (int)std::lround(frame.w * scale), h = (int)std::lround(frame.h * scale);
    if (w < 1 || h < 1) return false;
    Resized small(frame, 0, 0, frame.w, frame.h, w, h);
    std::vector<float> row((size_t)w * 4);
    int top = h;
    bool ok = save(file, w, h, 4, [&](int y, uint8_t* out) {
        small.row(y, row.data());
        for (int x = 0; x < w; x++) {
            for (int i = 0; i < 4; i++) out[x * 4 + i] = byte(row[x * 4 + i], i == 3 ? 255.f : row[x * 4 + 3]);
            if (out[x * 4 + 3]) top = std::min(top, y);
        }
    });
    if (tall) *tall = h - top;
    return ok;
}

bool compose(const std::string& gameDir, const std::string& outDir, int w, int h) {
    if (w < 16 || h < 9 || w > MAX_W || h > MAX_H) return false;
    std::string content = gameDir + "/content";
    float k = (float)h / H;
    for (size_t i = 0; i < std::size(CAST); i++) {
        const Figure& f = CAST[i];
        Bytes b;
        if (!ui_icons::lzarc_file(content + "/arc/" + f.archive + ".lzarc", f.file, b)) return false;
        for (size_t j = 0; j < f.poses.size(); j++) {
            Texture frame;
            if (!texture(b, f.poses[j].frame, frame) ||
                !cutout(frame, f.poses[j].scale * k, outDir + "/c" + std::to_string(i) + "_" + std::to_string(j) + ".img"))
                return false;
        }
    }
    return background(content, outDir + "/bg.img", w, h) && sync_dir(outDir);
}

const char* const STARS[] = {"Red", "Orange", "Yellow", "Green", "Blue", "Violet"};
constexpr uint32_t STEP = 4;

bool text(const std::string& file, const std::string& s) {
    std::string tmp = file + ".tmp";
    FILE* o = fopen(tmp.c_str(), "wb");
    return o && ui_icons::close_rgba(o, fwrite(s.data(), 1, s.size(), o) == s.size()) && rename(tmp.c_str(), file.c_str()) == 0;
}

bool scroll_line(const Bytes& b, std::string& out) {
    float from[6] = {0, 1, 1, 0, 0, 0}, to[6] = {0, 1, 1, 0, 0, 0};
    uint32_t frames = 0;
    if (!ui_icons::anim_param(b, 5, "Default", "texsrt0", 0, from, 6, &frames) || frames < 1 || frames > 100000 ||
        !ui_icons::anim_param(b, 5, "Default", "texsrt0", (float)frames, to, 6))
        return false;
    char v[64];
    snprintf(v, sizeof v, "scroll %.7f %.7f\n", (to[4] - from[4]) / frames, (to[5] - from[5]) / frames);
    out += v;
    return true;
}

bool colour_lines(const Bytes& b, const char* const* names, size_t count, uint32_t least, std::string& out) {
    char v[64];
    for (size_t i = 0; i < count; i++) {
        uint32_t n = 0;
        float a1[4] = {1, 1, 1, 1}, a2[4] = {1, 1, 1, 1};
        if (!ui_icons::anim_param(b, 3, names[i], "albedo1", 0, a1, 4, &n) || n < least || n > 6000) return false;
        snprintf(v, sizeof v, "%s %u %u", names[i], n, STEP);
        out += v;
        for (uint32_t f = 0; f < n; f += STEP) {
            if (!ui_icons::anim_param(b, 3, names[i], "albedo1", (float)f, a1, 4) || !ui_icons::anim_param(b, 3, names[i], "albedo2", (float)f, a2, 4))
                return false;
            for (float c : {a1[0], a1[1], a1[2], a2[0], a2[1], a2[2]}) {
                snprintf(v, sizeof v, " %.4f", std::clamp(c, 0.f, 8.f));
                out += v;
            }
        }
        out += "\n";
    }
    return true;
}

bool space_files(const Texture& star, const std::string& outDir, const std::string& name, const std::string& colours) {
    auto plane = [&](bool mask) {
        return [&star, mask](int y, uint8_t* o) {
            const uint8_t* r = &star.rgba[(size_t)y * star.w * 4];
            for (int x = 0; x < star.w; x++)
                for (int c = 0; c < 3; c++) o[x * 3 + c] = r[x * 4 + (mask ? 3 : c)];
        };
    };
    return save(outDir + "/tint.img", star.w, star.h, 3, plane(false)) && save(outDir + "/mask.img", star.w, star.h, 3, plane(true)) &&
           text(outDir + "/" + name, colours);
}

bool space(const std::string& content, const std::string& outDir) {
    Bytes b;
    Texture star;
    std::string out;
    return ui_icons::read_lz(content + "/Graphics/UI/Bg/BigStarSpace.bfres.lz", b) && texture(b, "BgBigStar", star) && scroll_line(b, out) &&
           colour_lines(b, STARS, std::size(STARS), STEP, out) && space_files(star, outDir, "space.txt", out);
}

bool parts(const std::string& file, const std::vector<std::pair<const char*, std::string>>& want, float scale) {
    Bytes b;
    if (!ui_icons::read_lz(file, b)) return false;
    for (const auto& [name, out] : want) {
        Texture t;
        if (!texture(b, name, t) || !cutout(t, scale, out)) return false;
    }
    return true;
}

constexpr float ROW_SCALE = 0.67f, ROW_CAP = 175.f, BIG_CAP = 210.f, FLY_SCALE = 1.f, GLOW_SCALE = 0.25f;

struct Walker {
    const char* kind;
    const char* code;
    const char* colour;
    int row = 0;
    const char* who = nullptr;
    int lift = 0;
    float cap = ROW_CAP;
};

const Walker LINEUP[] = {
        {"Player", "MAR", "Default", 1},
        {"Npc", "LUG", "Default", 1},
        {"Npc", "PCH", "Default", 1},
        {"Enemy", "KUR", "Default"},
        {"Enemy", "PKUR", "Default", 0, nullptr, 35},
        {"Enemy", "HKUR", "Default"},
        {"Enemy", "HEI", "Red"},
        {"Enemy", "HEI", "Yellow"},
        {"Enemy", "HEI", "Green"},
        {"Enemy", "BKHEI", "Default", 0, "HEI"},
        {"Enemy", "SBHEI", "Default"},
        {"Enemy", "DHEI", "Default"},
        {"Enemy", "MZHEI", "Default"},
        {"Enemy", "STHEI", "Pink"},
        {"Enemy", "MUC", "Blue"},
        {"Enemy", "STMUC", "Blue", 0, "MUC"},
        {"Enemy", "NOK", "Green"},
        {"Enemy", "NOK", "Red"},
        {"Enemy", "PAT", "Green", 0, nullptr, 40},
        {"Enemy", "HBRS", "Default"},
        {"Enemy", "JHBRS", "Default", 0, "HBRS"},
        {"Enemy", "BBRS", "Default"},
        {"Enemy", "JBBRS", "Default", 0, "BBRS"},
        {"Enemy", "FBRS", "Default"},
        {"Enemy", "IBRS", "Default"},
        {"Enemy", "MBRS", "Default"},
        {"Enemy", "BMBRS", "Default", 0, "MBRS"},
        {"Enemy", "BOM", "Default"},
        {"Enemy", "MET", "Default"},
        {"Enemy", "TMET", "Default"},
        {"Enemy", "TGZ", "Default"},
        {"Enemy", "KRN", "Default"},
        {"Enemy", "GBN", "Default"},
        {"Enemy", "CBN", "Default"},
        {"Enemy", "CHU", "Default"},
        {"Enemy", "SNB", "Default"},
        {"Enemy", "HKN", "Default"},
        {"Enemy", "LIT", "Default"},
        {"Enemy", "WAN", "Default"},
        {"Enemy", "TRS", "Default", 0, nullptr, 45},
        {"Enemy", "GES", "Blue", 0, nullptr, 40},
        {"Enemy", "BSA", "Default", 0, nullptr, 70},
        {"Enemy", "PUK", "Default", 0, nullptr, 40},
        {"Enemy", "BBL", "Default", 0, nullptr, 30},
        {"Enemy", "BBBL", "Default", 0, "BBL", 30},
        {"Enemy", "FPAC", "Default", 0, nullptr, 0, 135.f},
        {"Enemy", "BPK", "Default", 0, nullptr, 0, BIG_CAP},
        {"Npc", "KNP", "Default"},
        {"Npc", "CKNP", "Default"},
        {"Npc", "YOS", "Green"},
        {"Npc", "YOS", "Red"},
        {"Npc", "RCK", "Yellow"},
        {"Npc", "RCK", "Blue"},
        {"Boss", "MTN", "Default"},
        {"Boss", "LAR", "Default"},
        {"Boss", "IGY", "Default"},
        {"Boss", "WDY", "Default"},
        {"Boss", "LMY", "Default"},
        {"Boss", "ROY", "Default"},
        {"Boss", "LDW", "Default"},
        {"Boss", "KPA", "Default", 0, nullptr, -6, BIG_CAP},
        {"Enemy", "KMK", "Default", 2},
};

const char* const POSES[] = {"NML_Talk_1", "NML_Find_1", "GLD_Stand_1", "NML_Stand_2", "NML_Notice_1", "NML_Salute_1", "NML_Think_1", "NML_Confuse_1", "NML_Stand_1"};
constexpr int MAX_POSES = 4, MAX_KEYS = 512, GLOW_PAD = 64;

struct Planned {
    int index;
    float scale;
    long stand;
    std::vector<std::string> frames;
    std::string text;
    int wide = 0, tall = 0;
    bool written = true;
};

bool files(const std::string& dir, const Walker& f, Bytes& anims, Bytes& colours) {
    std::string base = dir + "/" + f.kind + "/" + f.code;
    return ui_icons::read_lz(base + ".bfres.lz", anims) && ui_icons::read_lz(base + "." + f.colour + ".bfres.lz", colours);
}

int clip(const Bytes& colours, const std::string& name, const ui_icons::Pattern& p, Planned& pl, uint64_t& budget, const std::string& outDir) {
    std::vector<std::pair<std::string, Texture>> add;
    uint64_t px = 0;
    std::string keys;
    for (const auto& [at, i] : p.keys) {
        const std::string& t = p.textures[i];
        size_t k = std::find(pl.frames.begin(), pl.frames.end(), t) - pl.frames.begin();
        if (k == pl.frames.size()) {
            k += std::find_if(add.begin(), add.end(), [&](const auto& a) { return a.first == t; }) - add.begin();
            if (k == pl.frames.size() + add.size()) {
                add.emplace_back(t, Texture{});
                if (!texture(colours, t.c_str(), add.back().second)) return -1;
                px += (uint64_t)std::lround(add.back().second.w * pl.scale) * std::lround(add.back().second.h * pl.scale);
            }
        }
        keys += " " + std::to_string(std::lround(at)) + " " + std::to_string(k);
    }
    if ((int)p.keys.size() > MAX_KEYS || px > budget) return 0;
    for (auto& [t, tex] : add) {
        int tall = 0;
        pl.written = cutout(tex, pl.scale, outDir + "/f" + std::to_string(pl.index) + "_" + std::to_string(pl.frames.size()) + ".img", &tall);
        if (!pl.written) return -1;
        pl.wide = std::max(pl.wide, (int)std::lround(tex.w * pl.scale));
        pl.tall = std::max(pl.tall, tall);
        pl.frames.push_back(t);
    }
    budget -= px;
    pl.text += "clip " + name + " " + std::to_string(p.frames) + (p.loop ? " 1 " : " 0 ") + std::to_string(p.keys.size()) + keys + "\n";
    return 1;
}

bool walker(const std::string& dir, const Walker& f, uint64_t& budget, const std::string& outDir, Planned& pl) {
    Bytes anims, colours;
    ui_icons::Pattern walk, stand, pose;
    const char* name = f.row == 2 ? "FLY_Stand_1" : "NML_Walk_1";
    if (!files(dir, f, anims, colours) || !ui_icons::tex_pattern(anims, name, walk)) return false;
    const ui_icons::Pattern& tall = f.row != 2 && ui_icons::tex_pattern(anims, "NML_Stand_1", stand) ? stand : walk;
    Texture first;
    if (!texture(colours, tall.textures[tall.keys[0].second].c_str(), first)) return false;
    pl.scale = f.row == 2 ? FLY_SCALE : std::min(ROW_SCALE, f.cap / first.h);
    pl.stand = std::lround(first.h * pl.scale);
    if (clip(colours, name, walk, pl, budget, outDir) != 1) return false;
    int added = 0;
    for (const char* p : POSES) {
        if (f.row == 2 || added == MAX_POSES || !ui_icons::tex_pattern(anims, p, pose)) continue;
        int r = clip(colours, p, pose, pl, budget, outDir);
        if (r < 0) return false;
        added += r;
    }
    return true;
}

bool logo(const std::string& content, const std::string& outDir) {
    std::string dir = content + "/Graphics/UI/Title";
    std::vector<std::string> names = titles(dir, "Title.");
    std::stable_sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) {
        return (a.find("_en.") != std::string::npos) > (b.find("_en.") != std::string::npos);
    });
    Texture t;
    Bytes b;
    for (const std::string& n : names)
        if (ui_icons::read_lz(dir + "/" + n, b) && texture(b, "lg_UI_Title_Logo", t)) break;
    if (!t.w || !cutout(t, 1.f, outDir + "/logo.img")) return false;
    int sw = std::max(1, (int)std::lround(t.w * GLOW_SCALE)), sh = std::max(1, (int)std::lround(t.h * GLOW_SCALE));
    int pad = (int)std::lround(GLOW_PAD * GLOW_SCALE), w = sw + 2 * pad, h = sh + 2 * pad;
    Resized small(t, 0, 0, t.w, t.h, sw, sh);
    std::vector<float> row((size_t)sw * 4), m(w);
    Blurred glow(w, h, 1, 4.f, [&](int y, float* o) {
        std::fill(o, o + w, 0.f);
        if (y < pad || y >= pad + sh) return;
        small.row(y - pad, row.data());
        for (int x = 0; x < sw; x++) o[pad + x] = row[x * 4 + 3];
    });
    return save(outDir + "/glow.img", w, h, 4, [&](int y, uint8_t* o) {
        glow.row(y, m.data());
        for (int x = 0; x < w; x++) std::fill(o + x * 4, o + x * 4 + 4, byte(m[x] * 1.6f, 255.f));
    });
}

const char* const TWIST[] = {"ColorBefore", "ColorAfter"};

struct DrcFigure {
    const char* kind;
    const char* code;
    const char* colour;
    int role;
    float tall;
    std::vector<const char*> clips;
};

constexpr float PEEK_TALL = 160.f;
const DrcFigure DRC_CAST[] = {
        {"Npc", "PKY", "Default", 0, 190.f, {"GLD_Stand_1"}},
        {"Player", "MAR", "Default", 1, 230.f, {"NML_Stand_1", "NML_Straighten_1"}},
        {"Npc", "KKNP", "Red", 2, 150.f, {"KEY_Stand_1"}},
        {"Npc", "KKNP", "Blue", 2, 150.f, {"KEY_Stand_1"}},
        {"Npc", "KKNP", "Yellow", 2, 150.f, {"KEY_Stand_1"}},
        {"Npc", "LUG", "Default", 3, 240.f, {"NML_Stand_1"}},
        {"Npc", "PCH", "Default", 4, 230.f, {"NML_Stand_1"}},
};
const char* const PEEKERS[] = {"KUR", "HEI.Red", "NOK.Green", "BOM", "HBRS", "MET", "TGZ", "MUC.Blue", "KRN", "GBN", "CHU", "SBHEI",
                               "BBRS", "FBRS", "CBN", "DHEI", "HKN", "JHBRS", "IBRS", "MZHEI", "TMET", "LIT", "STHEI.Pink", "HEI.Green",
                               "NOK.Red", "HEI.Yellow", "POO", "PHEI.Red", "TMUC", "CLHEI", "WHEI", "BKHEI", "HGHEI.Red", "JBBRS", "EXHEI"};

bool drc_figure(const std::string& dir, const DrcFigure& f, uint64_t& budget, const std::string& outDir, Planned& pl, std::string& out) {
    Walker w{f.kind, f.code, f.colour, f.role};
    Bytes anims, colours;
    std::vector<ui_icons::Pattern> clips(f.clips.size());
    if (!files(dir, w, anims, colours)) return false;
    for (size_t i = 0; i < clips.size(); i++)
        if (!ui_icons::tex_pattern(anims, f.clips[i], clips[i])) return false;
    Texture first;
    if (!texture(colours, clips[0].textures[clips[0].keys[0].second].c_str(), first)) return false;
    pl.scale = std::min(1.f, f.tall / first.h);
    pl.stand = std::lround(first.h * pl.scale);
    for (size_t i = 0; i < clips.size(); i++)
        if (clip(colours, f.clips[i], clips[i], pl, budget, outDir) != 1) return false;
    out += "figure " + std::to_string(f.role) + " " + std::to_string(pl.stand) + " " + std::to_string(pl.frames.size()) + "\n" + pl.text;
    return true;
}

bool eyecatch_paper(const std::string& content, const std::string& outDir) {
    std::string dir = content + "/Graphics/UI/Eyecatch";
    std::vector<std::string> names = titles(dir, "Eyecatch.");
    std::stable_sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) {
        return (a.find("_en.") != std::string::npos) > (b.find("_en.") != std::string::npos);
    });
    Bytes b;
    for (const std::string& n : names) {
        if (!ui_icons::read_lz(dir + "/" + n, b)) continue;
        static const char* const PAPER[] = {"FlowPaper.0", "FlowPaper.1", "FlowPaper.2", "FlowPaper.3", "FlowPaper.4", "FlowPaper.5", "FlowPaper.6", "FlowPaper.7"};
        bool all = true;
        for (size_t i = 0; i < std::size(PAPER) && all; i++) {
            Texture t;
            all = texture(b, PAPER[i], t) && cutout(t, 1.f, outDir + "/paper" + std::to_string(i) + ".img");
        }
        if (all) return true;
    }
    return false;
}

bool drc_art(const std::string& gameDir, const std::string& outDir, uint64_t budget) {
    std::string content = gameDir + "/content", ui = content + "/Graphics/UI/", dir = content + "/Graphics/Character", out = "glow " + std::to_string(GLOW_PAD) + "\n";
    Bytes b;
    Texture bg;
    std::string twist;
    if (!ui_icons::read_lz(ui + "Bg/TwistSpace.bfres.lz", b) || !texture(b, "Bg0", bg) || !scroll_line(b, twist) ||
        !colour_lines(b, TWIST, std::size(TWIST), 1, twist) || !space_files(bg, outDir, "twist.txt", twist) || !logo(content, outDir))
        return false;
    int index = 0;
    for (const DrcFigure& f : DRC_CAST) {
        Planned pl{index};
        if (!drc_figure(dir, f, budget, outDir, pl, out)) return false;
        index++;
    }
    int peeks = 0;
    for (const char* p : PEEKERS) {
        std::string code = p, colour = "Default";
        if (size_t dot = code.find('.'); dot != std::string::npos) colour = code.substr(dot + 1), code.resize(dot);
        DrcFigure f{"Enemy", code.c_str(), colour.c_str(), 5, PEEK_TALL, {"NML_Find_1"}};
        Planned pl{index};
        std::string one;
        if (!drc_figure(dir, f, budget, outDir, pl, one)) continue;
        out += one;
        index++, peeks++;
    }
    const char* const STAR_ICONS[] = {"PaintStar.00", "PaintStar.01", "PaintStar.02", "PaintStar.03", "PaintStar.04", "PaintStar.05"};
    std::vector<std::pair<const char*, std::string>> stars;
    for (size_t i = 0; i < std::size(STAR_ICONS); i++) stars.push_back({STAR_ICONS[i], outDir + "/star" + std::to_string(i) + ".img"});
    return peeks > 0 && parts(ui + "Fld/StatusPaintStar.bfres.lz", stars, 1.f) && eyecatch_paper(content, outDir) && text(outDir + "/drc.txt", out) &&
           sync_dir(outDir);
}

struct Mapped {
    int fd;
    size_t size = 0;
    const uint8_t* at = nullptr;
    explicit Mapped(const std::string& file) : fd(open(file.c_str(), O_RDONLY)) {
        struct stat st;
        if (fd < 0 || fstat(fd, &st) != 0 || st.st_size < HEAD) return;
        void* p = mmap(nullptr, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (p != MAP_FAILED) at = (const uint8_t*)p, size = st.st_size;
    }
    ~Mapped() {
        if (at) munmap((void*)at, size);
        if (fd >= 0) close(fd);
    }
};

bool strip(const uint8_t* in, size_t size, int w, int rows, int ch, uint8_t* out, size_t stride) {
    size_t len = (size_t)w * ch;
    Bytes line(len), prev(len);
    z_stream z{};
    if (inflateInit(&z) != Z_OK) return false;
    z.next_in = (Bytef*)in;
    z.avail_in = (uInt)size;
    bool ok = true;
    for (int y = 0; y < rows && ok; y++) {
        z.next_out = line.data();
        z.avail_out = (uInt)len;
        int r = inflate(&z, Z_NO_FLUSH);
        ok = z.avail_out == 0 && (y == rows - 1 ? r == Z_STREAM_END && z.avail_in == 0 : r == Z_OK || r == Z_BUF_ERROR);
        uint8_t* o = out + (size_t)y * stride;
        for (size_t i = 0; i < len; i++) prev[i] += line[i];
        if (ch == 4) memcpy(o, prev.data(), len);
        else
            for (int x = 0; x < w; x++) {
                memcpy(o + x * 4, &prev[x * 3], 3);
                o[x * 4 + 3] = 255;
            }
    }
    inflateEnd(&z);
    return ok;
}

bool unpack(const std::string& file, int w, int h, uint8_t* rgba, size_t stride, int box[4]) {
    Mapped m(file);
    if (!m.at) return false;
    uint32_t head[4];
    memcpy(head, m.at, HEAD);
    int ch = (int)head[2], n = (h + STRIP - 1) / STRIP;
    if ((int)head[0] != w || (int)head[1] != h || w < 1 || h < 1 || w > 4096 || h > 4096 || (ch != 3 && ch != 4) ||
        (int)head[3] != n || stride < (size_t)w * 4 || m.size < HEAD + (size_t)n * 4)
        return false;
    std::vector<size_t> at(n + 1, HEAD + (size_t)n * 4);
    for (int i = 0; i < n; i++) {
        uint32_t s;
        memcpy(&s, m.at + HEAD + (size_t)i * 4, 4);
        at[i + 1] = at[i] + s;
    }
    if (at[n] != m.size) return false;
    std::atomic<int> next{0};
    std::atomic<bool> ok{true};
    auto work = [&] {
        for (int i; ok && (i = next++) < n;)
            if (!strip(m.at + at[i], at[i + 1] - at[i], w, std::min(STRIP, h - i * STRIP), ch, rgba + (size_t)i * STRIP * stride, stride)) ok = false;
    };
    std::vector<std::thread> pool;
    for (int t = std::min({n, (int)std::thread::hardware_concurrency(), 8}); t > 1; t--) pool.emplace_back(work);
    work();
    for (std::thread& t : pool) t.join();
    if (!ok) return false;
    int l = ch == 3 ? 0 : w, t = ch == 3 ? 0 : h, r = ch == 3 ? w : 0, b = ch == 3 ? h : 0;
    for (int y = 0; y < h && ch == 4; y++)
        for (int x = 0; x < w; x++)
            if (rgba[(size_t)y * stride + x * 4 + 3]) {
                l = std::min(l, x);
                t = std::min(t, y);
                r = std::max(r, x + 1);
                b = std::max(b, y + 1);
            }
    box[0] = l, box[1] = t, box[2] = r, box[3] = b;
    return true;
}
}

bool build(const std::string& gameDir, const std::string& outDir, int w, int h) {
    try {
        return compose(gameDir, outDir, w, h);
    } catch (const std::exception&) {
        return false;
    }
}

bool read(const std::string& file, int w, int h, uint8_t* rgba, size_t stride, int box[4]) {
    try {
        return unpack(file, w, h, rgba, stride, box);
    } catch (const std::exception&) {
        return false;
    }
}

bool setup_file(const std::string& path) {
    static const std::string ui = "content/Graphics/UI/", characters = "content/Graphics/Character/", end = ".bfres.lz";
    if (path == ui + "Bg/BigStarSpace" + end || path == ui + "WorldTran/TN_Bg" + end || path == ui + "Cmn/BtnMenuDrc" + end) return true;
    if (path.rfind(ui + "Title/Title.", 0) == 0) return true;
    return path.rfind(characters, 0) == 0 && std::any_of(std::begin(LINEUP), std::end(LINEUP), [&](const Walker& f) {
               std::string base = characters + f.kind + "/" + f.code;
               return path == base + end || path == base + "." + f.colour + end;
           });
}

bool build_lineup(const std::string& gameDir, const std::string& outDir, uint64_t budget) try {
    std::string content = gameDir + "/content", dir = content + "/Graphics/Character", out = "glow " + std::to_string(GLOW_PAD) + "\n";
    if (!logo(content, outDir)) return false;
    int made = 0;
    std::set<std::string> walking;
    for (const Walker& f : LINEUP) {
        Planned pl{made};
        const bool whole = walker(dir, f, budget, outDir, pl);
        if (!pl.written) return false;
        if (!whole) continue;
        out += "figure " + std::to_string(f.row) + " " + std::to_string(pl.stand) + " " + std::to_string(pl.frames.size()) + " " + (f.who ? f.who : f.code) + " " +
               std::to_string(f.lift) + " " + std::to_string(pl.wide) + " " + std::to_string(pl.tall) + "\n" + pl.text;
        if (f.row != 2) walking.insert(f.who ? f.who : f.code);
        made++;
    }
    return walking.size() > 1 && text(outDir + "/lineup.txt", out) && sync_dir(outDir);
} catch (const std::exception&) {
    return false;
}

bool build_drc_art(const std::string& gameDir, const std::string& outDir, uint64_t budget) try {
    return drc_art(gameDir, outDir, budget);
} catch (const std::exception&) {
    return false;
}

bool build_art(const std::string& gameDir, const std::string& outDir) try {
    std::string content = gameDir + "/content", ui = content + "/Graphics/UI/";
    bool ok = space(content, outDir);
    ok = parts(ui + "WorldTran/TN_Bg.bfres.lz", {{"TN_Bg", outDir + "/paper.img"}, {"TN_Bg_End", outDir + "/paper_end.img"}}, 0.5f) && ok;
    ok = parts(ui + "Cmn/BtnMenuDrc.bfres.lz",
               {{"BtnMenuDrc.0", outDir + "/button.img"}, {"BtnMenuDrc.1", outDir + "/button_down.img"}, {"BtnMenuDrcSdw.0", outDir + "/button_shadow.img"}},
               1.f) &&
         ok;
    return sync_dir(outDir) && ok;
} catch (const std::exception&) {
    return false;
}
}
