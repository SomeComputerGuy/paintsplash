#include "menu_bg.h"
#include "ui_icons.h"

#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <stdexcept>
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

bool boot_bg(const std::string& content, Texture& out, Crop& crop) {
    std::string dir = content + "/Graphics/UI/Title";
    std::vector<std::string> names;
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d)) {
            std::string n = e->d_name;
            if (n.rfind("BootBg.", 0) == 0 && n.size() > 9 && n.compare(n.size() - 9, 9, ".bfres.lz") == 0) names.push_back(n);
        }
        closedir(d);
    }
    std::sort(names.begin(), names.end());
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
          {"Pera_Albedo.0147", 0.63f}, {"Pera_Albedo.0158", 0.63f}, {"Pera_Albedo.0164", 0.63f}, {"Pera_Albedo.0178", 0.63f}}},
        {"Fld_TN", "Graphics/Character/Npc/KNP.Default.bfres",
         {{"Pera_Albedo.0058", 0.75f}, {"Pera_Albedo.0001", 0.75f}, {"Pera_Albedo.0004", 0.75f}, {"Pera_Albedo.0012", 0.75f},
          {"Pera_Albedo.0014", 0.75f}, {"Pera_Albedo.0019", 0.75f}, {"Pera_Albedo.0031", 0.75f}, {"Pera_Albedo.0047", 0.75f},
          {"Pera_Albedo.0056", 0.75f}, {"Pera_Albedo.0101", 0.75f}, {"Pera_Albedo.0104", 0.75f}, {"Pera_Albedo.0121", 0.75f}}},
        {"COMMON", "Graphics/Character/Npc/PKY.Default.bfres",
         {{"Pera_Albedo.0013", 0.82f}, {"Pera_Albedo.0001", 0.82f}, {"Pera_Albedo.0002", 0.82f}, {"Pera_Albedo.0004", 0.82f},
          {"Pera_Albedo.0005", 0.82f}, {"Pera_Albedo.0006", 0.82f}, {"Pera_Albedo.0011", 0.82f}, {"Pera_Albedo.0012", 0.82f},
          {"Pera_Albedo.0016", 0.82f}, {"Pera_Albedo.0022", 0.82f}, {"Pera_Albedo.0023", 0.82f}}},
        {"Fld_TN", "Graphics/Character/Npc/LUG.Default.bfres",
         {{"Pera_Albedo.0045", 0.64f}, {"Pera_Albedo.0001", 0.64f}, {"Pera_Albedo.0004", 0.64f}, {"Pera_Albedo.0006", 0.64f},
          {"Pera_Albedo.0010", 0.64f}, {"Pera_Albedo.0013", 0.64f}, {"Pera_Albedo.0028", 0.64f}, {"Pera_Albedo.0035", 0.64f},
          {"Pera_Albedo.0047", 0.64f}, {"Pera_Albedo.0050", 0.64f}, {"Pera_Albedo.0051", 0.38f}}},
        {"Fld_TN", "Graphics/Character/Npc/PCH.Default.bfres",
         {{"Pera_Albedo.0119", 0.55f}, {"Pera_Albedo.0001", 0.55f}, {"Pera_Albedo.0003", 0.55f}, {"Pera_Albedo.0014", 0.55f},
          {"Pera_Albedo.0021", 0.55f}, {"Pera_Albedo.0029", 0.55f}, {"Pera_Albedo.0044", 0.55f}, {"Pera_Albedo.0062", 0.234f},
          {"Pera_Albedo.0080", 0.55f}, {"Pera_Albedo.0096", 0.55f}, {"Pera_Albedo.0118", 0.55f}, {"Pera_Albedo.0120", 0.55f}}},
};

bool save(const std::string& file, int w, int h, const std::function<void(int, uint8_t*)>& row) {
    std::string tmp = file + ".tmp";
    Bytes line((size_t)w * 4);
    FILE* o = ui_icons::open_rgba(tmp, w, h);
    if (!o) return false;
    bool ok = true;
    for (int y = 0; y < h && ok; y++) {
        row(y, line.data());
        ok = fwrite(line.data(), 1, line.size(), o) == line.size();
    }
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
    return save(file, w, h, [&](int y, uint8_t* out) {
        card.row(y, c.data());
        blurred.row(y, s.data());
        mask.row(y, m.data());
        for (int x = 0; x < w; x++) {
            for (int i = 0; i < 3; i++) {
                float paint = c[x * 4 + i] * m[x];
                out[x * 4 + i] = byte(paint + s[x * 4 + i] * (1 - m[x]), 255.f);
            }
            out[x * 4 + 3] = 255;
        }
    });
}

bool cutout(const Texture& frame, float scale, const std::string& file) {
    int w = (int)std::lround(frame.w * scale), h = (int)std::lround(frame.h * scale);
    if (w < 1 || h < 1) return false;
    Resized small(frame, 0, 0, frame.w, frame.h, w, h);
    std::vector<float> row((size_t)w * 4);
    return save(file, w, h, [&](int y, uint8_t* out) {
        small.row(y, row.data());
        for (int x = 0; x < w; x++)
            for (int i = 0; i < 4; i++) out[x * 4 + i] = byte(row[x * 4 + i], i == 3 ? 255.f : row[x * 4 + 3]);
    });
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
                !cutout(frame, f.poses[j].scale * k, outDir + "/c" + std::to_string(i) + "_" + std::to_string(j) + ".rgba"))
                return false;
        }
    }
    if (!background(content, outDir + "/bg.rgba", w, h)) return false;
    int dir = open(outDir.c_str(), O_RDONLY | O_DIRECTORY);
    bool synced = dir >= 0 && fsync(dir) == 0;
    if (dir >= 0) close(dir);
    return synced;
}
}

bool build(const std::string& gameDir, const std::string& outDir, int w, int h) {
    try {
        return compose(gameDir, outDir, w, h);
    } catch (const std::exception&) {
        return false;
    }
}
}
