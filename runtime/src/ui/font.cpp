#include "font.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <unordered_map>
#include <utility>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "stb_truetype.h"
#pragma clang diagnostic pop

namespace ui {
namespace {

constexpr size_t kKeptLines = 256, kKeptPixels = 16 << 20;
constexpr int kShadowPad = 5;
constexpr const char* kGameFonts[] = {"mario", "pop", "popL", "popO"};
constexpr const char* kJapanese = "jp";

constexpr std::pair<char32_t, char32_t> kStandIns[] = {{U'\u2192', U'\u00BB'}, {U'\u2190', U'\u00AB'}, {U'\u2212', U'\u2013'}, {U'\u2265', U'>'}};

using Pixels = std::vector<uint8_t>;

struct Mask {
    int w = 0, h = 0, left = 0, pad = 0;
    Pixels letter, edge, shade;
};

struct Drawn {
    ImagePtr image;
    int left = 0, pad = 0;
};

Pixels shadow(const Pixels& alpha, int w, int h) {
    Pixels s(alpha.size()), t(alpha.size());
    if (h > 2) std::copy(alpha.begin(), alpha.end() - 2 * w, s.begin() + 2 * w);
    for (int pass = 0; pass < 2; pass++) {
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                int sum = 0;
                for (int d = -2; d <= 2; d++) sum += s[y * w + std::clamp(x + d, 0, w - 1)];
                t[y * w + x] = (uint8_t)(sum / 5);
            }
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                int sum = 0;
                for (int d = -2; d <= 2; d++) sum += t[std::clamp(y + d, 0, h - 1) * w + x];
                s[y * w + x] = (uint8_t)(sum / 5);
            }
    }
    for (uint8_t& v : s) v = (uint8_t)(v * 45 / 100);
    return s;
}

Drawn coloured(const Mask& m, Color fill, Color edge) {
    Pixels out(m.edge.size() * 4);
    for (size_t i = 0; i < m.edge.size(); i++) {
        const int t = m.letter[i], a = m.edge[i];
        if (!a && (m.shade.empty() || !m.shade[i])) continue;
        for (int c = 0; c < 3; c++) {
            const int o = edge >> (16 - 8 * c) & 0xFF, f = fill >> (16 - 8 * c) & 0xFF;
            out[i * 4 + c] = (uint8_t)((o + (f - o) * t / 255) * a / 255);
        }
        out[i * 4 + 3] = (uint8_t)(m.shade.empty() ? a : a + m.shade[i] * (255 - a) / 255);
    }
    return {std::make_shared<Image>(m.w, m.h, std::move(out)), m.left, m.pad};
}

Pixels grown(const Pixels& ink, int w, int h, float reach) {
    Pixels edge = ink;
    if (reach <= 0) return edge;
    const int r = (int)std::ceil(reach);
    const int side = 2 * r + 1;
    std::vector<int> near((size_t)side * side);
    for (int i = 0; i < side * side; i++) near[i] = (int)std::lround(256 * std::clamp(reach + 0.5f - std::hypot((float)(i % side - r), (float)(i / side - r)), 0.0f, 1.0f));
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const int v = ink[y * w + x];
            if (!v) continue;
            if (x > 0 && x < w - 1 && y > 0 && y < h - 1 && ink[y * w + x - 1] >= v && ink[y * w + x + 1] >= v && ink[(y - 1) * w + x] >= v && ink[(y + 1) * w + x] >= v)
                continue;
            for (int dy = std::max(-r, -y); dy <= std::min(r, h - 1 - y); dy++)
                for (int dx = std::max(-r, -x); dx <= std::min(r, w - 1 - x); dx++) {
                    uint8_t& e = edge[(y + dy) * w + x + dx];
                    e = std::max(e, (uint8_t)std::min(255, v * near[(dy + r) * side + dx + r] >> 8));
                }
        }
    return edge;
}

class Lines {
public:
    template <class Make>
    const Drawn& get(const std::u32string& s, float size, Color fill, Color edge, int style, Make make) const {
        std::string key((const char*)s.data(), s.size() * sizeof(char32_t));
        for (uint32_t v : {std::bit_cast<uint32_t>(size), fill, edge, (uint32_t)style}) key.append((const char*)&v, sizeof v);
        const auto it = kept_.find(key);
        if (it != kept_.end()) return it->second;
        if (kept_.size() >= kKeptLines || pixels_ >= kKeptPixels) {
            kept_.clear();
            pixels_ = 0;
        }
        const Drawn& d = kept_[key] = coloured(make(), fill, edge);
        pixels_ += (size_t)d.image->w * d.image->h;
        return d;
    }

private:
    mutable std::unordered_map<std::string, Drawn> kept_;
    mutable size_t pixels_ = 0;
};

class SystemFont final : public Font {
public:
    bool load(const std::string& file, int index) {
        std::ifstream in(file, std::ios::binary);
        data_.assign(std::istreambuf_iterator<char>(in), {});
        const int offset = data_.size() > 64 ? stbtt_GetFontOffsetForIndex((const uint8_t*)data_.data(), index & 0xFFFF) : -1;
        if (offset < 0 || !stbtt_InitFont(&info_, (const uint8_t*)data_.data(), offset)) return false;
        stbtt_GetFontVMetrics(&info_, &up_, &down_, &gap_);
        return up_ > down_;
    }

    bool has(const std::u32string& s) const {
        return ready() && std::all_of(s.begin(), s.end(), [&](char32_t c) { return c == U'\n' || stbtt_FindGlyphIndex(&info_, (int)c) != 0; });
    }

    bool covers(const std::u32string&) const override { return true; }

    float width(const std::u32string& s, float size) const override {
        const float k = scale(size);
        float w = 0;
        for (char32_t c : s) w += advance(c) * k;
        return w;
    }

    float height(float size) const override { return ready() ? (up_ - down_ + gap_) * scale(size) : size * 1.2f; }

    void draw(Canvas& canvas, const std::u32string& s, float x, float y, float size, Color fill, Color edge, int style) const override {
        if (!ready() || s.empty()) return;
        const float px = std::max(1.0f, std::round(size * 4)) / 4;
        const Drawn& d = lines_.get(s, px, fill, edge, style, [&] {
            Mask m = mask(s, px, fill != edge);
            if (style & kShadow) m.shade = shadow(m.edge, m.w, m.h);
            return m;
        });
        canvas.image(d.image, {std::round(x) - d.left, std::round(y) - d.pad, (float)d.image->w, (float)d.image->h}, 0xFFFFFF | (fill & 0xFF000000));
    }

    bool ready() const { return !data_.empty() && up_ > down_; }

private:
    float scale(float size) const { return ready() ? stbtt_ScaleForMappingEmToPixels(&info_, size) : 0; }

    int drawn(char32_t c) const {
        if (!stbtt_FindGlyphIndex(&info_, (int)c))
            for (const auto& [missing, instead] : kStandIns)
                if (c == missing) return (int)instead;
        return (int)c;
    }

    int advance(char32_t c) const {
        if (!ready()) return 0;
        const auto it = advances_.find(c);
        if (it != advances_.end()) return it->second;
        int a = 0, l = 0;
        stbtt_GetCodepointHMetrics(&info_, drawn(c), &a, &l);
        return advances_[c] = a;
    }

    Mask mask(const std::u32string& s, float size, bool outlined) const {
        const float k = scale(size);
        const int r = outlined ? std::max(1, (int)std::lround(size * 0.08f)) : 0;
        Mask m;
        m.left = (int)std::ceil(size / 4) + r;
        m.pad = r + 1;
        m.w = (int)std::ceil(width(s, size)) + 2 * m.left;
        m.h = (int)std::ceil((up_ - down_) * k) + 2 * m.pad;
        Pixels ink((size_t)m.w * m.h);
        float at = (float)m.left;
        const int base = m.pad + (int)std::lround(up_ * k);
        for (char32_t c : s) {
            int x0, y0, x1, y1;
            const float shift = at - std::floor(at);
            const int code = drawn(c);
            stbtt_GetCodepointBitmapBoxSubpixel(&info_, code, k, k, shift, 0, &x0, &y0, &x1, &y1);
            const int w = x1 - x0, h = y1 - y0;
            if (w > 0 && h > 0) {
                Pixels g((size_t)w * h);
                stbtt_MakeCodepointBitmapSubpixel(&info_, g.data(), w, h, w, k, k, shift, 0, code);
                for (int y = 0; y < h; y++)
                    for (int x = 0; x < w; x++) {
                        const int dx = (int)std::floor(at) + x0 + x, dy = base + y0 + y;
                        if (dx >= 0 && dx < m.w && dy >= 0 && dy < m.h) ink[(size_t)dy * m.w + dx] = std::max(ink[(size_t)dy * m.w + dx], g[(size_t)y * w + x]);
                    }
            }
            at += advance(c) * k;
        }
        m.edge = grown(ink, m.w, m.h, (float)r);
        m.letter = outlined ? std::move(ink) : Pixels(m.edge.size(), 255);
        return m;
    }

    std::string data_;
    stbtt_fontinfo info_{};
    int up_ = 0, down_ = 0, gap_ = 0;
    mutable std::unordered_map<char32_t, int> advances_;
    Lines lines_;
};

struct Tile {
    int x = 0, y = 0, w = 0, h = 0;
    Pixels letter, edge;
};

struct Cells {
    struct Glyph {
        int index = 0, left = 0, advance = 0, ink0 = -1, ink1 = -1;
    };
    int cell_w = 0, cell_h = 0, baseline = 0, planes = 0, top = 0, end = 0, outer = 0;
    std::string data;
    std::unordered_map<char32_t, Glyph> glyphs;

    size_t plane() const { return (size_t)cell_w * cell_h * 4; }

    bool load(const std::string& folder, const std::string& name) {
        std::ifstream in(folder + "/" + name + ".txt"), big(folder + "/" + name + ".cells", std::ios::binary);
        std::string word;
        int n = 0;
        if (!(in >> word >> cell_w >> cell_h >> baseline >> n >> planes >> top >> end >> outer) || cell_w < 1 || cell_h < 1 || cell_w > 255 || cell_h > 255 || n < 1 || n > 0xFFFF || planes < 1 ||
            planes > 2 || baseline < 1 || baseline > cell_h)
            return false;
        data.assign(std::istreambuf_iterator<char>(big), {});
        if (data.size() != plane() * planes * n) return false;
        uint32_t code;
        for (Glyph g; in >> code >> g.index >> g.left >> g.advance >> g.ink0 >> g.ink1;)
            if (g.index >= 0 && g.index < n && g.advance >= 0 && g.ink0 <= g.ink1 && g.ink1 < cell_w) glyphs[code] = g;
        if (const auto space = glyphs.find(U' '); space != glyphs.end() && name != kJapanese) {
            const Glyph g = space->second;
            glyphs.emplace(U'\u00A0', g);
            glyphs.emplace(U'\u202F', g);
        }
        return true;
    }

    bool has(char32_t c) const { return glyphs.count(c) != 0; }

    // the file gives some letters of the outlined font (all Russian ones) one wide advance: they stand as in the font without the line
    void set_like(const Cells& plain) {
        for (auto& [c, g] : glyphs) {
            const auto p = plain.glyphs.find(c);
            if (p == plain.glyphs.end() || p->second.advance == g.advance || g.ink0 < 0) continue;
            g.left = p->second.left + p->second.ink0 - g.ink0 - (top - outer);
            g.advance = p->second.advance;
        }
    }

    Tile tile(const Glyph& g, float left, float up, float k, float spare = 0) const {
        Tile t;
        if (g.ink0 < 0) return t;
        const int around = (int)std::ceil(spare);
        t.x = (int)std::floor(left + (g.ink0 - 1) * k) - around;
        t.y = (int)std::floor(up - k) - around;
        t.w = (int)std::ceil(left + (g.ink1 + 2) * k) + around - t.x;
        t.h = (int)std::ceil(up + (cell_h + 1) * k) + around - t.y;
        const int parts = k < 1 ? 2 : 1, w = 2 * cell_w, h = 2 * cell_h;
        const float gain = std::max(1.0f, k * parts);
        struct Near {
            int at;
            float part;
        };
        const auto near = [&](int from, int count, float origin) {
            std::vector<Near> all((size_t)count * parts);
            for (size_t i = 0; i < all.size(); i++) {
                const float v = (from + (i + 0.5f) / parts - origin) / k * 2 - 0.5f;
                all[i] = {(int)std::floor(v), v - std::floor(v)};
            }
            return all;
        };
        const std::vector<Near> across = near(t.x, t.w, left), down = near(t.y, t.h, up);
        const size_t wide = across.size();
        std::vector<float> rows(3 * wide), sum(t.w);
        for (int p = 0; p < planes; p++) {
            const uint8_t* from = (const uint8_t*)data.data() + (g.index * (size_t)planes + p) * plane();
            Pixels& to = p + 1 < planes ? t.letter : t.edge;
            to.resize((size_t)t.w * t.h);
            int held[2] = {-2, -2};
            const auto row = [&](int y) {
                if (y < 0 || y >= h) return &rows[2 * wide];
                float* out = &rows[(y & 1) * wide];
                if (held[y & 1] == y) return out;
                held[y & 1] = y;
                const uint8_t* line = from + (size_t)y * w;
                for (size_t i = 0; i < wide; i++) {
                    const Near& n = across[i];
                    out[i] = (n.at >= 0 && n.at < w ? line[n.at] * (1 - n.part) : 0) + (n.at >= -1 && n.at + 1 < w ? line[n.at + 1] * n.part : 0);
                }
                return out;
            };
            for (int y = 0; y < t.h; y++) {
                std::fill(sum.begin(), sum.end(), 0.0f);
                for (int j = y * parts; j < (y + 1) * parts; j++) {
                    if (down[j].at < -1 || down[j].at >= h) continue;
                    const float *a = row(down[j].at), *b = row(down[j].at + 1), part = down[j].part;
                    for (int i = 0; i < parts; i++)
                        for (int x = 0; x < t.w; x++) {
                            const float v = a[x * parts + i] + (b[x * parts + i] - a[x * parts + i]) * part;
                            sum[x] += std::min(255.0f, std::max(0.0f, (v - 127.5f) * gain + 127.5f));
                        }
                }
                uint8_t* out = &to[(size_t)y * t.w];
                for (int x = 0; x < t.w; x++) out[x] = (uint8_t)(sum[x] / (float)(parts * parts) + 0.5f);
            }
        }
        if (planes == 1) t.letter.assign(t.edge.size(), 255);
        return t;
    }
};

class GameFont final : public Font {
public:
    explicit GameFont(std::shared_ptr<const Cells> own) : own_(std::move(own)) {}

    void japanese(const std::shared_ptr<const Cells>& jp, const Cells& pop) {
        if (!own_->has(U'H') || !jp->has(U'H') || !pop.has(U'H') || pop.end <= pop.top) return;
        jp_ = jp;
        zoom_ = (float)(own_->end - own_->top) / (float)(pop.end - pop.top);
        rim_ = std::max(0, own_->top - own_->outer);
        shift_ = own_->end - (int)std::lround(jp->end * zoom_);
    }

    bool covers(const std::u32string& s) const override {
        return std::all_of(s.begin(), s.end(), [&](char32_t c) { return c == U'\n' || own_->has(c); }) ||
               (jp_ && std::all_of(s.begin(), s.end(), [&](char32_t c) { return c == U'\n' || jp_->has(c) || own_->has(c); }));
    }

    float width(const std::u32string& s, float size) const override {
        int w = 0;
        const bool jp = mixed(s);
        for (char32_t c : s) w += glyph(c, jp).advance;
        return w * scale(size);
    }

    float height(float size) const override { return own_->cell_h * scale(size); }

    void draw(Canvas& canvas, const std::u32string& s, float x, float y, float size, Color fill, Color edge, int style) const override {
        const float k = scale(size);
        if (s.empty() || !(k > 0)) return;
        const Drawn& d = lines_.get(s, k, fill, edge, style, [&] { return mask(s, style, k); });
        canvas.image(d.image, {std::round(x - d.left * k), std::round(y - d.pad * k), (float)d.image->w, (float)d.image->h}, 0xFFFFFF | (fill & 0xFF000000));
    }

private:
    struct Placed {
        int left = 0, advance = 0, ink0 = -1, ink1 = -1;
        const Cells::Glyph* from = nullptr;
        bool jp = false;
    };

    float scale(float size) const { return size * 0.95f / own_->baseline; }

    bool mixed(const std::u32string& s) const {
        return jp_ && !std::all_of(s.begin(), s.end(), [&](char32_t c) { return c == U'\n' || own_->has(c); });
    }

    Placed glyph(char32_t c, bool jp) const {
        Placed p;
        if (jp && jp_->has(c)) {
            const Cells::Glyph& g = jp_->glyphs.at(c);
            p.from = &g;
            p.jp = true;
            p.advance = (int)std::lround(g.advance * zoom_);
            if (g.ink0 >= 0) {
                p.left = (int)std::lround((g.left + g.ink0) * zoom_) - rim_;
                p.ink0 = 0;
                p.ink1 = (int)std::ceil((g.ink1 + 1 - g.ink0) * zoom_) + 2 * rim_ - 1;
            }
            return p;
        }
        const auto it = own_->glyphs.find(c);
        if (it == own_->glyphs.end()) return p;
        const Cells::Glyph& g = it->second;
        return {g.left, g.advance, g.ink0, g.ink1, &g, false};
    }

    Tile tile(const Placed& p, int x, int pad, float k) const {
        if (!p.jp) return own_->tile(*p.from, (float)(x + p.left) * k, (float)pad * k, k);
        Tile t = jp_->tile(*p.from, ((float)(x + p.left + rim_) - p.from->ink0 * zoom_) * k, (float)(pad + shift_) * k, k * zoom_, rim_ * k);
        if (!rim_) return t;
        t.letter = t.edge;
        t.edge = grown(t.letter, t.w, t.h, (rim_ - 0.5f) * k + 0.5f);
        return t;
    }

    Mask mask(const std::u32string& s, int style, float k) const {
        const bool jp = mixed(s);
        const int pad = style & kShadow ? kShadowPad : 0, bold = style & kBold ? 1 : 0;
        int x = 0, lo = 0, hi = 0;
        for (char32_t c : s) {
            const Placed g = glyph(c, jp);
            if (g.ink0 >= 0) {
                lo = std::min(lo, x + g.left + g.ink0);
                hi = std::max(hi, x + g.left + g.ink1 + bold);
            }
            x += g.advance;
        }
        Mask m;
        m.left = std::max(own_->cell_w / 3 + 2, 2 - lo) + pad;
        m.pad = pad;
        const int wide = std::max(m.left + x, m.left + hi + 3) + pad, high = own_->cell_h + 2 * pad, thick = bold ? std::max(1, (int)std::lround(k)) : 0;
        m.w = std::max(1, (int)std::ceil(wide * k));
        m.h = std::max(1, (int)std::ceil(high * k));
        m.letter.resize((size_t)m.w * m.h);
        m.edge.resize((size_t)m.w * m.h);
        x = m.left;
        for (char32_t c : s) {
            const Placed g = glyph(c, jp);
            if (g.ink0 >= 0) {
                const Tile t = tile(g, x, pad, k);
                for (int b = 0; b <= thick; b++)
                    for (int ty = std::max(0, -t.y); ty < t.h && ty + t.y < m.h; ty++) {
                        const int from = std::max(0, -t.x - b), to = std::min(t.w, m.w - t.x - b);
                        const ptrdiff_t src = (ptrdiff_t)ty * t.w, dst = (ptrdiff_t)(ty + t.y) * m.w + t.x + b;
                        const auto lay = [&](Pixels& all, const Pixels& one) {
                            for (int tx = from; tx < to; tx++) all[dst + tx] = std::max(all[dst + tx], one[src + tx]);
                        };
                        lay(m.letter, t.letter);
                        lay(m.edge, t.edge);
                    }
            }
            x += g.advance;
        }
        if (pad) m.shade = shade(k == 1 ? m : mask(s, style, 1), m.w, m.h, k);
        return m;
    }

    static Pixels shade(const Mask& one, int w, int h, float k) {
        const Pixels soft = shadow(one.edge, one.w, one.h);
        Pixels out((size_t)w * h);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const float fx = std::clamp((x + 0.5f) / k - 0.5f, 0.0f, one.w - 1.0f), fy = std::clamp((y + 0.5f) / k - 0.5f, 0.0f, one.h - 1.0f);
                const int x0 = (int)fx, y0 = (int)fy, x1 = std::min(x0 + 1, one.w - 1), y1 = std::min(y0 + 1, one.h - 1);
                const float a = soft[(size_t)y0 * one.w + x0] * (1 - fx + x0) + soft[(size_t)y0 * one.w + x1] * (fx - x0), b = soft[(size_t)y1 * one.w + x0] * (1 - fx + x0) + soft[(size_t)y1 * one.w + x1] * (fx - x0);
                out[(size_t)y * w + x] = (uint8_t)std::lround(a + (b - a) * (fy - y0));
            }
        return out;
    }

    std::shared_ptr<const Cells> own_, jp_;
    float zoom_ = 1;
    int rim_ = 0, shift_ = 0;
    Lines lines_;
};

SystemFont g_system;
FindFont g_find;
std::unique_ptr<GameFont> g_game[std::size(kGameFonts)];

bool one_of(char32_t c, const char32_t* all) { return std::u32string_view(all).find(c) != std::u32string_view::npos; }

std::vector<std::u32string> pieces(const std::u32string& para) {
    constexpr const char32_t* kNotFirst = U"、。，．,・：；:;？！?!）)」』】〕〉》］｝”’ー～…％%々ぁぃぅぇぉっゃゅょゎァィゥェォッャュョヮヵヶ";
    constexpr const char32_t* kNotLast = U"（(「『【〔〈《［｛“‘";
    const auto letter = [](char32_t c) { return (c | 32) - U'a' < 26 || (c >= 0xC0 && c < 0x530); };
    std::vector<std::u32string> out;
    size_t from = 0;
    for (size_t i = 1; i < para.size(); i++) {
        const char32_t a = para[i - 1], b = para[i];
        const bool hyphen = a == U'-' && i > 1 && letter(para[i - 2]) && letter(b);
        if (!hyphen && b != U' ' && (a == U' ' || (a < 0x3000 && b < 0x3000) || one_of(b, kNotFirst) || one_of(a, kNotLast))) continue;
        out.push_back(para.substr(from, i - from));
        from = i;
    }
    out.push_back(para.substr(from));
    return out;
}

}  // namespace

std::u32string wide(const std::string& s) {
    std::u32string out;
    for (size_t i = 0; i < s.size();) {
        const uint8_t c = (uint8_t)s[i++];
        int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        char32_t v = more == 3 ? c & 7 : more == 2 ? c & 15 : more == 1 ? c & 31 : c;
        for (; more > 0 && i < s.size() && ((uint8_t)s[i] & 0xC0) == 0x80; more--) v = v << 6 | ((uint8_t)s[i++] & 63);
        out.push_back(v);
    }
    return out;
}

bool use_system_font(const std::string& file, int index, const std::u32string& needed) {
    g_system = {};
    if (g_system.load(file, index) && g_system.has(needed)) return true;
    g_system = {};
    return false;
}

void use_game_fonts(const std::string& folder) {
    for (auto& f : g_game) f.reset();
    std::shared_ptr<Cells> all[std::size(kGameFonts)];
    for (size_t i = 0; i < std::size(all); i++)
        if (!(all[i] = std::make_shared<Cells>())->load(folder, kGameFonts[i])) return;
    all[3]->set_like(*all[1]);
    const auto jp = std::make_shared<Cells>();
    const bool japanese = jp->load(folder, kJapanese);
    for (size_t i = 0; i < std::size(all); i++) {
        g_game[i] = std::make_unique<GameFont>(all[i]);
        if (japanese) g_game[i]->japanese(jp, *all[1]);
    }
}

void find_system_font(FindFont find) { g_find = std::move(find); }

bool has_game_fonts() { return g_game[0] != nullptr; }

const Font& font(Face face, const std::u32string& text) {
    if (face == kPlain) return g_system;
    for (const Face f : {face, kText})
        if (g_game[f - 1] && g_game[f - 1]->covers(text)) return *g_game[f - 1];
    if (g_find && !g_system.has(text))
        if (const auto [file, index] = g_find(text); !file.empty()) use_system_font(file, index, text);
    return !g_system.ready() && g_game[face - 1] ? (const Font&)*g_game[face - 1] : g_system;
}

std::vector<std::u32string> wrap(const Font& f, const std::u32string& text, float size, float room) {
    std::vector<std::u32string> out;
    for (size_t from = 0; from <= text.size();) {
        const size_t end = std::min(text.find(U'\n', from), text.size());
        std::u32string line;
        for (const std::u32string& piece : pieces(text.substr(from, end - from))) {
            const std::u32string word = !piece.empty() && piece[0] == U' ' ? piece.substr(1) : piece;
            if (!line.empty() && f.width(line + piece, size) <= room) {
                line += piece;
                continue;
            }
            if (!line.empty()) out.push_back(std::exchange(line, {}));
            for (char32_t c : word) {
                if (!line.empty() && f.width(line + c, size) > room) out.push_back(std::exchange(line, {}));
                line += c;
            }
        }
        out.push_back(line);
        from = end + 1;
    }
    return out;
}

}  // namespace ui
