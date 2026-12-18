#include "menu_bg.h"
#include "ui_icons.h"

#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace menu_bg {
namespace {
using Bytes = std::vector<uint8_t>;

struct Image {
    int w = 0, h = 0, n = 4;
    std::vector<float> px;
    float* at(int x, int y) { return &px[((size_t)y * w + x) * n]; }
};

Image premultiplied(uint32_t w, uint32_t h, const Bytes& rgba) {
    Image m{(int)w, (int)h, 4, std::vector<float>((size_t)w * h * 4)};
    for (size_t i = 0; i < (size_t)w * h; i++) {
        float a = rgba[i * 4 + 3] / 255.f;
        for (int c = 0; c < 3; c++) m.px[i * 4 + c] = rgba[i * 4 + c] * a;
        m.px[i * 4 + 3] = rgba[i * 4 + 3];
    }
    return m;
}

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

Image resize(Image& src, int x0, int y0, int cw, int ch, int w, int h) {
    Taps tx = taps(x0, cw, w), ty = taps(y0, ch, h);
    Image mid{w, ch, 4, std::vector<float>((size_t)w * ch * 4)}, out{w, h, 4, std::vector<float>((size_t)w * h * 4)};
    for (int y = 0; y < ch; y++)
        for (int x = 0; x < w; x++) {
            float* o = mid.at(x, y);
            for (int k = 0; k < tx.count[x]; k++) {
                const float* s = src.at(tx.first[x] + k, y0 + y);
                float g = tx.weight[(size_t)x * tx.span + k];
                for (int c = 0; c < 4; c++) o[c] += s[c] * g;
            }
        }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float* o = out.at(x, y);
            for (int k = 0; k < ty.count[y]; k++) {
                const float* s = mid.at(x, ty.first[y] - y0 + k);
                float g = ty.weight[(size_t)y * ty.span + k];
                for (int c = 0; c < 4; c++) o[c] += s[c] * g;
            }
            for (int c = 0; c < 4; c++) o[c] = std::clamp(o[c], 0.f, 255.f);
        }
    return out;
}

void blur(Image& m, float sigma) {
    int r = (int)std::ceil(4 * sigma);
    std::vector<float> k(2 * r + 1);
    float sum = 0;
    for (int i = -r; i <= r; i++) sum += k[i + r] = std::exp(-(float)(i * i) / (2 * sigma * sigma));
    for (float& v : k) v /= sum;
    for (int pass = 0; pass < 2; pass++) {
        int n = pass ? m.h : m.w, lines = pass ? m.w : m.h;
        std::vector<float> line((size_t)n * m.n);
        for (int l = 0; l < lines; l++) {
            for (int i = 0; i < n; i++) memcpy(&line[(size_t)i * m.n], pass ? m.at(l, i) : m.at(i, l), m.n * sizeof(float));
            for (int i = 0; i < n; i++) {
                float acc[4] = {};
                for (int j = -r; j <= r; j++) {
                    const float* s = &line[(size_t)std::clamp(i + j, 0, n - 1) * m.n];
                    for (int c = 0; c < m.n; c++) acc[c] += s[c] * k[j + r];
                }
                memcpy(pass ? m.at(l, i) : m.at(i, l), acc, m.n * sizeof(float));
            }
        }
    }
}

Image card_mask() {
    const int x0 = 95, y0 = 140, x1 = 1830, y1 = 945, r = 40;
    Image m{W, H, 1, std::vector<float>((size_t)W * H)};
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            float dx = std::max({x0 + r - x - 0.f, 0.f, x - (x1 - r) + 0.f}), dy = std::max({y0 + r - y - 0.f, 0.f, y - (y1 - r) + 0.f});
            bool in = x >= x0 && x <= x1 && y >= y0 && y <= y1 && dx * dx + dy * dy <= r * r;
            *m.at(x, y) = in ? 183 / 255.f : 0;
        }
    blur(m, 18);
    return m;
}

bool texture(const Bytes& bfres, const char* name, Image& out) {
    uint32_t w, h;
    Bytes rgba;
    if (!ui_icons::texture(bfres, name, w, h, rgba) || (uint64_t)w * h > 2048 * 2048) return false;
    out = premultiplied(w, h, rgba);
    return true;
}

struct Crop {
    int x, y, w, h;
};

bool boot_bg(const std::string& content, Image& out, Crop& crop) {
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

struct Figure {
    const char* archive;
    const char* file;
    const char* frame;
    float scale;
};

const Figure CAST[] = {
        {"COMMON_PLAYER", "Graphics/Character/Player/MAR.Default.bfres", "Pera_Albedo.0017", 0.63f},
        {"Fld_TN", "Graphics/Character/Npc/KNP.Default.bfres", "Pera_Albedo.0058", 0.75f},
        {"COMMON", "Graphics/Character/Npc/PKY.Default.bfres", "Pera_Albedo.0013", 0.82f},
        {"Fld_TN", "Graphics/Character/Npc/LUG.Default.bfres", "Pera_Albedo.0045", 0.64f},
        {"Fld_TN", "Graphics/Character/Npc/PCH.Default.bfres", "Pera_Albedo.0119", 0.55f},
};

bool save(const std::string& file, const Image& m, bool opaque) {
    Bytes out((size_t)m.w * m.h * 4);
    for (size_t i = 0; i < out.size(); i++) {
        float top = opaque || i % 4 == 3 ? 255.f : std::clamp(m.px[i | 3], 0.f, 255.f);
        out[i] = opaque && i % 4 == 3 ? 255 : (uint8_t)std::lround(std::clamp(m.px[i], 0.f, top));
    }
    std::string tmp = file + ".tmp";
    return ui_icons::write_rgba(tmp, m.w, m.h, out) && rename(tmp.c_str(), file.c_str()) == 0;
}

bool compose(const std::string& gameDir, const std::string& outDir) {
    std::string content = gameDir + "/content";
    Image card, boot;
    Crop crop;
    Bytes b;
    {
        Image paper;
        if (!ui_icons::read_lz(content + "/Graphics/UI/WorldTran/TN_Bg.bfres.lz", b) || !texture(b, "TN_Bg", paper)) return false;
        b = {};
        card = resize(paper, 0, 0, paper.w, paper.h, W, H);
    }
    {
        Image mask = card_mask();
        for (size_t i = 0; i < (size_t)W * H; i++) {
            for (int c = 0; c < 3; c++) card.px[i * 4 + c] *= mask.px[i];
            card.px[i * 4 + 3] = mask.px[i];
        }
    }
    if (!boot_bg(content, boot, crop) || boot.w < crop.x + crop.w || boot.h < crop.y + crop.h) return false;
    Image scene = resize(boot, crop.x, crop.y, crop.w, crop.h, W, H);
    boot = {};
    blur(scene, 2.5f);
    for (size_t i = 0; i < (size_t)W * H; i++)
        for (int c = 0; c < 3; c++) scene.px[i * 4 + c] = card.px[i * 4 + c] + scene.px[i * 4 + c] * (1 - card.px[i * 4 + 3]);
    card = {};
    if (!save(outDir + "/bg.rgba", scene, true)) return false;
    scene = {};
    for (size_t i = 0; i < std::size(CAST); i++) {
        const Figure& f = CAST[i];
        Image frame;
        if (!ui_icons::lzarc_file(content + "/arc/" + f.archive + ".lzarc", f.file, b) || !texture(b, f.frame, frame)) return false;
        Image small = resize(frame, 0, 0, frame.w, frame.h, (int)std::lround(frame.w * f.scale), (int)std::lround(frame.h * f.scale));
        if (!save(outDir + "/c" + std::to_string(i) + ".rgba", small, false)) return false;
    }
    int dir = open(outDir.c_str(), O_RDONLY | O_DIRECTORY);
    bool synced = dir >= 0 && fsync(dir) == 0;
    if (dir >= 0) close(dir);
    return synced;
}
}

bool build(const std::string& gameDir, const std::string& outDir) {
    try {
        return compose(gameDir, outDir);
    } catch (const std::exception&) {
        return false;
    }
}
}
