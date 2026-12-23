#include "font.h"

#include <algorithm>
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

constexpr size_t kKeptLines = 256;
constexpr int kShadowPad = 5;
constexpr const char* kGameFonts[] = {"mario", "pop", "popL", "popO"};
constexpr const char* kJapanese = "jp";

using Pixels = std::vector<uint8_t>;

struct Mask {
    int w = 0, h = 0, left = 0, pad = 0;
    Pixels letter, edge;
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

Drawn coloured(const Mask& m, Color fill, Color edge, int style) {
    const Pixels shade = style & kShadow ? shadow(m.edge, m.w, m.h) : Pixels(m.edge.size());
    Pixels out(m.edge.size() * 4);
    for (size_t i = 0; i < m.edge.size(); i++) {
        const int t = m.letter[i], a = m.edge[i];
        for (int c = 0; c < 3; c++) {
            const int o = edge >> (16 - 8 * c) & 0xFF, f = fill >> (16 - 8 * c) & 0xFF;
            out[i * 4 + c] = (uint8_t)((o + (f - o) * t / 255) * a / 255);
        }
        out[i * 4 + 3] = (uint8_t)(a + shade[i] * (255 - a) / 255);
    }
    return {std::make_shared<Image>(m.w, m.h, std::move(out)), m.left, m.pad};
}

Pixels grown(const Pixels& ink, int w, int h, int r) {
    Pixels edge = ink;
    if (r <= 0) return edge;
    const int side = 2 * r + 1;
    std::vector<int> near((size_t)side * side);
    for (int i = 0; i < side * side; i++) near[i] = (int)std::lround(256 * std::clamp(r + 0.5f - std::hypot((float)(i % side - r), (float)(i / side - r)), 0.0f, 1.0f));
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
    const Drawn& get(const std::u32string& s, int size, Color fill, Color edge, int style, Make make) const {
        std::string key((const char*)s.data(), s.size() * sizeof(char32_t));
        for (uint32_t v : {(uint32_t)size, fill, edge, (uint32_t)style}) key.append((const char*)&v, sizeof v);
        const auto it = kept_.find(key);
        if (it != kept_.end()) return it->second;
        if (kept_.size() >= kKeptLines) kept_.clear();
        return kept_[key] = coloured(make(), fill, edge, style);
    }

private:
    mutable std::unordered_map<std::string, Drawn> kept_;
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
        return std::all_of(s.begin(), s.end(), [&](char32_t c) { return c == U'\n' || stbtt_FindGlyphIndex(&info_, (int)c) != 0; });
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
        const int px = std::max(1, (int)std::lround(size * 4));
        const Drawn& d = lines_.get(s, px, fill, edge, style, [&] { return mask(s, px / 4.0f, fill != edge); });
        canvas.image(d.image, {std::round(x) - d.left, std::round(y) - d.pad, (float)d.image->w, (float)d.image->h}, 0xFFFFFF | (fill & 0xFF000000));
    }

private:
    bool ready() const { return !data_.empty() && up_ > down_; }
    float scale(float size) const { return ready() ? stbtt_ScaleForMappingEmToPixels(&info_, size) : 0; }

    int advance(char32_t c) const {
        if (!ready()) return 0;
        const auto it = advances_.find(c);
        if (it != advances_.end()) return it->second;
        int a = 0, l = 0;
        stbtt_GetCodepointHMetrics(&info_, (int)c, &a, &l);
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
            stbtt_GetCodepointBitmapBoxSubpixel(&info_, (int)c, k, k, shift, 0, &x0, &y0, &x1, &y1);
            const int w = x1 - x0, h = y1 - y0;
            if (w > 0 && h > 0) {
                Pixels g((size_t)w * h);
                stbtt_MakeCodepointBitmapSubpixel(&info_, g.data(), w, h, w, k, k, shift, 0, (int)c);
                for (int y = 0; y < h; y++)
                    for (int x = 0; x < w; x++) {
                        const int dx = (int)std::floor(at) + x0 + x, dy = base + y0 + y;
                        if (dx >= 0 && dx < m.w && dy >= 0 && dy < m.h) ink[(size_t)dy * m.w + dx] = std::max(ink[(size_t)dy * m.w + dx], g[(size_t)y * w + x]);
                    }
            }
            at += advance(c) * k;
        }
        m.edge = grown(ink, m.w, m.h, r);
        m.letter = outlined ? std::move(ink) : Pixels(m.edge.size(), 255);
        return m;
    }

    std::string data_;
    stbtt_fontinfo info_{};
    int up_ = 0, down_ = 0, gap_ = 0;
    mutable std::unordered_map<char32_t, int> advances_;
    Lines lines_;
};

struct Sheets {
    struct Glyph {
        int sheet = 0, x = 0, y = 0, left = 0, w = 0, advance = 0, ink0 = -1, ink1 = -1;
    };
    int cell_w = 0, cell_h = 0, baseline = 0, sheet_w = 0, sheet_h = 0;
    std::vector<Pixels> letter, edge;
    std::unordered_map<char32_t, Glyph> glyphs;

    bool sheet(const std::string& file, int i) {
        std::ifstream in(file, std::ios::binary);
        uint32_t size[2] = {};
        Pixels px((size_t)sheet_w * sheet_h * 4);
        if (!in.read((char*)size, 8) || (int)size[0] != sheet_w || (int)size[1] != sheet_h || !in.read((char*)px.data(), (std::streamsize)px.size())) return false;
        letter[i].resize((size_t)sheet_w * sheet_h);
        edge[i].resize((size_t)sheet_w * sheet_h);
        for (int y = 0; y < sheet_h; y++)
            for (int x = 0; x < sheet_w; x++) {
                const size_t s = ((size_t)(sheet_h - 1 - y) * sheet_w + x) * 4, d = (size_t)y * sheet_w + x;
                letter[i][d] = px[s];
                edge[i][d] = px[s + 3];
            }
        return true;
    }

    bool load(const std::string& folder, const std::string& name) {
        std::ifstream in(folder + "/" + name + ".txt");
        std::string word;
        int cols = 0, rows = 0, n = 0;
        if (!(in >> word >> cell_w >> cell_h >> baseline >> cols >> rows >> sheet_w >> sheet_h >> n) || cell_w < 1 || cell_h < 1 || cols < 1 || rows < 1 || n < 1 || n > 255 ||
            sheet_w > 4096 || sheet_h > 4096 || cols * (cell_w + 1) > sheet_w || rows * (cell_h + 1) > sheet_h || baseline < 1 || baseline > cell_h)
            return false;
        letter.resize(n);
        edge.resize(n);
        for (int i = 0; i < n; i++)
            if (!sheet(folder + "/" + name + "_" + std::to_string(i) + ".rgba", i)) return false;
        uint32_t code;
        int index;
        for (Glyph g; in >> code >> index >> g.left >> g.w >> g.advance; g = {}) {
            const int per = cols * rows, k = index % per;
            g.sheet = index / per;
            g.x = k % cols * (cell_w + 1) + 1;
            g.y = k / cols * (cell_h + 1) + 1;
            if (index < 0 || g.sheet >= n || g.w < 0 || g.w > cell_w || g.advance < 0 || g.advance > 4 * cell_w || g.y + cell_h > sheet_h || g.x + cell_w > sheet_w) continue;
            for (int x = 0; x < cell_w; x++)
                for (int y = 0; y < cell_h; y++)
                    if (edge[g.sheet][(size_t)(g.y + y) * sheet_w + g.x + x]) {
                        if (g.ink0 < 0) g.ink0 = x;
                        g.ink1 = x;
                        break;
                    }
            glyphs[code] = g;
        }
        if (const auto space = glyphs.find(U' '); space != glyphs.end() && name != kJapanese) {
            const Glyph g = space->second;
            glyphs.emplace(U'\u00A0', g);
            glyphs.emplace(U'\u202F', g);
        }
        return true;
    }

    bool has(char32_t c) const { return glyphs.count(c) != 0; }

    struct Rows { int top = -1, end = 0, edge = -1; };
    Rows rows() const {
        const Glyph& g = glyphs.at(U'H');
        Rows r;
        for (int y = 0; y < cell_h; y++)
            for (int x = 0; x < cell_w; x++) {
                const size_t i = (size_t)(g.y + y) * sheet_w + g.x + x;
                if (edge[g.sheet][i] > 127 && r.edge < 0) r.edge = y;
                if (std::min(edge[g.sheet][i], letter[g.sheet][i]) <= 127) continue;
                if (r.top < 0) r.top = y;
                r.end = y + 1;
            }
        return r;
    }

    float sample(const Glyph& g, float x, float y) const {
        const int x0 = (int)std::floor(x), y0 = (int)std::floor(y);
        float v = 0;
        for (int j = 0; j < 2; j++)
            for (int i = 0; i < 2; i++) {
                const int px = x0 + i, py = y0 + j;
                if (px < 0 || px >= cell_w || py < 0 || py >= cell_h) continue;
                v += (i ? x - x0 : x0 + 1 - x) * (j ? y - y0 : y0 + 1 - y) * edge[g.sheet][(size_t)(g.y + py) * sheet_w + g.x + px];
            }
        return v;
    }
};

class GameFont final : public Font {
public:
    explicit GameFont(Sheets own) : own_(std::move(own)) {}

    void japanese(const std::shared_ptr<const Sheets>& jp, const Sheets& pop) {
        if (!own_.has(U'H') || !jp || !jp->has(U'H') || !pop.has(U'H')) return;
        const Sheets::Rows h = own_.rows(), j = jp->rows(), base = pop.rows();
        if (base.end <= base.top) return;
        jp_ = jp;
        zoom_ = (float)(h.end - h.top) / (float)(base.end - base.top);
        rim_ = std::max(0, h.top - h.edge);
        shift_ = h.end - (int)std::lround(j.end * zoom_);
    }

    bool covers(const std::u32string& s) const override {
        return std::all_of(s.begin(), s.end(), [&](char32_t c) { return c == U'\n' || own_.has(c); }) ||
               (jp_ && std::all_of(s.begin(), s.end(), [&](char32_t c) { return c == U'\n' || jp_->has(c) || own_.has(c); }));
    }

    float width(const std::u32string& s, float size) const override {
        int w = 0;
        const bool jp = mixed(s);
        for (char32_t c : s) w += glyph(c, jp).advance;
        return w * scale(size);
    }

    float height(float size) const override { return own_.cell_h * scale(size); }

    void draw(Canvas& canvas, const std::u32string& s, float x, float y, float size, Color fill, Color edge, int style) const override {
        if (s.empty()) return;
        const float k = scale(size);
        const Drawn& d = lines_.get(s, 0, fill, edge, style, [&] { return mask(s, style); });
        canvas.image(d.image, {x - d.left * k, y - d.pad * k, d.image->w * k, d.image->h * k}, 0xFFFFFF | (fill & 0xFF000000));
    }

private:
    struct Placed {
        int left = 0, w = 0, advance = 0, ink0 = -1, ink1 = -1;
        const Sheets::Glyph* from = nullptr;
        bool jp = false;
    };

    float scale(float size) const { return size * 0.95f / own_.baseline; }

    bool mixed(const std::u32string& s) const {
        return jp_ && !std::all_of(s.begin(), s.end(), [&](char32_t c) { return c == U'\n' || own_.has(c); });
    }

    Placed glyph(char32_t c, bool jp) const {
        Placed p;
        if (jp && jp_->has(c)) {
            const Sheets::Glyph& g = jp_->glyphs.at(c);
            p.from = &g;
            p.jp = true;
            p.advance = (int)std::lround(g.advance * zoom_);
            if (g.ink0 >= 0) {
                p.left = (int)std::lround((g.left + g.ink0) * zoom_) - rim_;
                p.w = (int)std::ceil((g.ink1 + 1 - g.ink0) * zoom_) + 2 * rim_;
                p.ink0 = 0;
                p.ink1 = p.w - 1;
            }
            return p;
        }
        const auto it = own_.glyphs.find(c);
        if (it == own_.glyphs.end()) return p;
        const Sheets::Glyph& g = it->second;
        p = {g.left, own_.cell_w, g.advance, g.ink0, g.ink1, &g, false};
        return p;
    }

    std::pair<Pixels, Pixels> zoomed(const Placed& p) const {
        const int w = p.w, h = own_.cell_h;
        Pixels ink((size_t)w * h);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const float v = jp_->sample(*p.from, p.from->ink0 + (x - rim_ + 0.5f) / zoom_ - 0.5f, (y - shift_ + 0.5f) / zoom_ - 0.5f);
                ink[(size_t)y * w + x] = (uint8_t)std::lround(std::clamp((v - 110) * zoom_ + 110, 0.0f, 255.0f));
            }
        Pixels edge = grown(ink, w, h, rim_);
        if (!rim_) std::fill(ink.begin(), ink.end(), 255);
        return {std::move(ink), std::move(edge)};
    }

    Mask mask(const std::u32string& s, int style) const {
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
        m.left = std::max(own_.cell_w / 3 + 2, 2 - lo) + pad;
        m.pad = pad;
        m.w = std::max(m.left + x, m.left + hi + 3) + pad;
        m.h = own_.cell_h + 2 * pad;
        m.letter.resize((size_t)m.w * m.h);
        m.edge.resize((size_t)m.w * m.h);
        x = m.left;
        for (char32_t c : s) {
            const Placed g = glyph(c, jp);
            if (g.from && g.w > 0) {
                std::pair<Pixels, Pixels> own;
                if (g.jp) own = zoomed(g);
                const Pixels &letter = g.jp ? own.first : own_.letter[g.from->sheet], &edge = g.jp ? own.second : own_.edge[g.from->sheet];
                const size_t row = g.jp ? g.w : own_.sheet_w, at = g.jp ? 0 : g.from->y * row + g.from->x;
                for (int y = 0; y < own_.cell_h; y++)
                    for (int gx = 0; gx < g.w; gx++)
                        for (int b = 0; b <= bold; b++) {
                            const int dx = x + g.left + gx + b;
                            if (dx < 0 || dx >= m.w) continue;
                            const size_t src = at + y * row + gx, dst = (size_t)(pad + y) * m.w + dx;
                            m.letter[dst] = std::max(m.letter[dst], letter[src]);
                            m.edge[dst] = std::max(m.edge[dst], edge[src]);
                        }
            }
            x += g.advance;
        }
        return m;
    }

    Sheets own_;
    std::shared_ptr<const Sheets> jp_;
    float zoom_ = 1;
    int rim_ = 0, shift_ = 0;
    Lines lines_;
};

SystemFont g_system;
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
    std::vector<Sheets> all(std::size(kGameFonts));
    auto jp = std::make_shared<Sheets>();
    const bool japanese = jp->load(folder, kJapanese);
    for (size_t i = 0; i < all.size(); i++)
        if (!all[i].load(folder, kGameFonts[i])) return;
    const Sheets pop = all[1];
    for (size_t i = 0; i < all.size(); i++) {
        g_game[i] = std::make_unique<GameFont>(std::move(all[i]));
        if (japanese) g_game[i]->japanese(jp, pop);
    }
}

bool has_game_fonts() { return g_game[0] != nullptr; }

const Font& font(Face face, const std::u32string& text) {
    if (face == kPlain) return g_system;
    for (const Face f : {face, kText})
        if (g_game[f - 1] && g_game[f - 1]->covers(text)) return *g_game[f - 1];
    return g_system;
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
