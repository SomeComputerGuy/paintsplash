#include "plates.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

#include "assets.h"
#include "raster.h"

namespace ui {
namespace {

constexpr float kReadable = 0.8f;

class JavaRandom {
public:
    explicit JavaRandom(uint64_t seed) : seed_((seed ^ 0x5DEECE66DULL) & kMask) {}
    float next() {
        seed_ = (seed_ * 0x5DEECE66DULL + 0xB) & kMask;
        return (float)(seed_ >> 24) / (float)(1 << 24);
    }

private:
    static constexpr uint64_t kMask = (1ULL << 48) - 1;
    uint64_t seed_;
};

using Points = std::vector<std::pair<float, float>>;

Points torn(Rect r, float step, float jitter, uint64_t seed) {
    JavaRandom random(seed);
    const auto off = [&] { return (random.next() - 0.5f) * jitter; };
    Points p = {{r.x, r.y}};
    for (float x = r.x + step; x < r.right(); x += step) p.push_back({x, r.y + off()});
    p.push_back({r.right(), r.y});
    for (float y = r.y + step; y < r.bottom(); y += step) p.push_back({r.right() + off(), y});
    p.push_back({r.right(), r.bottom()});
    for (float x = r.right() - step; x > r.x; x -= step) p.push_back({x, r.bottom() + off()});
    p.push_back({r.x, r.bottom()});
    for (float y = r.bottom() - step; y > r.y; y -= step) p.push_back({r.x + off(), y});
    return p;
}

Shape filled(const Points& p, Rect r) {
    Shape s;
    for (size_t i = 0; i < p.size(); i++) {
        const auto &a = p[i], &b = p[(i + 1) % p.size()];
        s.push_back({{a.first, b.first, r.cx()}, {a.second, b.second, r.cy()}});
    }
    return s;
}

Shape outline(const Points& p) {
    Shape s;
    for (size_t i = 0; i < p.size(); i++) {
        const auto &a = p[i], &b = p[(i + 1) % p.size()];
        s.push_back({{a.first, b.first, b.first}, {a.second, b.second, b.second}});
    }
    return s;
}

ImagePtr parchment(int w, int h, float d) {
    constexpr uint32_t kFringe = 0xA9DDF0, kEdge = 0xD8D1B4;
    constexpr float kTop[] = {0xED, 0xEA, 0xD7}, kBottom[] = {0xE4, 0xE0, 0xCA};
    const Rect outer{0, 0, (float)w, (float)h}, inner = outer.inset(7 * d, 7 * d);
    Raster r(w, h);
    r.fill(r.mask(filled(torn(outer, 16 * d, 6 * d, 1), outer)), kFringe);
    const Points edge = torn(inner, 16 * d, 5 * d, 2);
    const Mask paper = r.mask(filled(edge, inner));
    for (int y = paper.y; y < paper.y + paper.h; y++) {
        const float t = std::clamp((y + 0.5f - inner.y) / inner.h, 0.0f, 1.0f);
        for (int x = paper.x; x < paper.x + paper.w; x++) {
            const int a = paper.at(x, y);
            if (!a) continue;
            uint8_t* p = r.at(x, y);
            for (int c = 0; c < 3; c++) p[c] = (uint8_t)std::lround(((kTop[c] + (kBottom[c] - kTop[c]) * t) * a + p[c] * (255 - a)) / 255);
            p[3] = (uint8_t)std::max<int>(p[3], a);
        }
    }
    r.fill(r.mask(outline(edge), 0.75f * d), kEdge);
    return r.take();
}

Rect opaque(const Image& i) {
    int l = i.w, t = i.h, r = 0, b = 0;
    for (int y = 0; y < i.h; y++)
        for (int x = 0; x < i.w; x++)
            if (i.pixels[((size_t)y * i.w + x) * 4 + 3] >= 64) {
                l = std::min(l, x);
                t = std::min(t, y);
                r = std::max(r, x + 1);
                b = std::max(b, y + 1);
            }
    return r > l ? Rect{(float)l, (float)t, (float)(r - l), (float)(b - t)} : Rect{0, 0, (float)i.w, (float)i.h};
}

void three(Canvas& c, const ImagePtr& i, Rect o, float cap, Rect to, float side, Color tint = kWhite) {
    c.image(i, {o.x, o.y, cap, o.h}, {to.x, to.y, side, to.h}, tint);
    c.image(i, {o.x + cap, o.y, o.w - 2 * cap, o.h}, {to.x + side, to.y, to.w - 2 * side, to.h}, tint);
    c.image(i, {o.right() - cap, o.y, cap, o.h}, {to.right() - side, to.y, side, to.h}, tint);
}

void upright(Canvas& c, const ImagePtr& i, Rect to) {
    if (!i) return;
    const float w = (float)i->w, h = (float)i->h, cap = w * 180 / 364, end = std::min(cap * to.w / w, to.h / 2);
    c.image(i, {0, 0, w, cap}, {to.x, to.y, to.w, end});
    c.image(i, {0, cap, w, h - 2 * cap}, {to.x, to.y + end, to.w, to.h - 2 * end});
    c.image(i, {0, h - cap, w, cap}, {to.x, to.bottom() - end, to.w, end});
}

}  // namespace

int Targets::at(float x, float y) const {
    for (size_t i = 0; i < at_.size(); i++)
        if (at_[i].contains(x, y)) return (int)i;
    return -1;
}

int Targets::neighbour(int from, int dx, int dy) const {
    if (at_.empty()) return -1;
    if (from < 0 || from >= (int)at_.size() || at_[from].w <= 0) {
        for (size_t i = 0; i < at_.size(); i++)
            if (at_[i].w > 0) return (int)i;
        return -1;
    }
    int best = from;
    const float aside = dx ? 4 : 2;
    constexpr float kOtherRow = 1e6f;  // left and right stay in the row as long as it has something there
    float nearest = 1e9f;
    for (size_t i = 0; i < at_.size(); i++) {
        if (at_[i].w <= 0) continue;
        const float x = at_[i].cx() - at_[from].cx(), y = at_[i].cy() - at_[from].cy(), along = x * dx + y * dy, across = std::abs(x * dy) + std::abs(y * dx);
        const float way = along + aside * across + (dx && across > std::max(at_[i].h, at_[from].h) / 2 ? kOtherRow : 0);
        if (along > 1 && way < nearest) {
            nearest = way;
            best = (int)i;
        }
    }
    return best;
}

int Targets::next(int from, int way) const {
    const int n = (int)at_.size();
    for (int i = 1; i <= n; i++) {
        const int to = ((from < 0 && way < 0 ? 0 : from) + way * i + n * 2) % n;
        if (at_[to].w > 0) return to;
    }
    return -1;
}

ButtonGrid button_grid(const std::vector<float>& texts, const std::vector<float>& pads, int most, float room, float tall, float gap) {
    ButtonGrid g;
    const int n = (int)texts.size();
    std::vector<std::pair<int, int>> rows;
    for (int from = 0, to; from < n; from = to) {
        float used = 0;
        for (to = from; to < n && to - from < most; to++) {
            const float need = (to > from ? gap : 0) + pads[to] + texts[to] * kReadable;
            if (to > from && used + need > room) break;
            used += need;
        }
        rows.push_back({from, to});
    }
    int columns = 1;
    for (const auto& [from, to] : rows) columns = std::max(columns, to - from);
    g.at.resize(n);
    float y = 0;
    for (const auto& [from, to] : rows) {
        const float cell = (room - gap * (float)(columns - 1)) / (float)columns;
        float text = 0, pad = 0, all = gap * (float)(to - from - 1);
        bool even = true;
        for (int i = from; i < to; i++) {
            even &= pads[i] + texts[i] <= cell;
            text += texts[i];
            pad += pads[i];
        }
        const float spare = room - all - pad;
        const auto width = [&](int i) { return even || text <= 0 ? cell : pads[i] + texts[i] * spare / text; };
        for (int i = from; i < to; i++) all += width(i);
        float x = (room - all) / 2;
        for (int i = from; i < to; i++) {
            const float w = width(i), wide = texts[i] > 0 ? w : std::min(w, pads[i]);
            g.at[i] = {x + (w - wide) / 2, y, wide, tall};
            if (texts[i] > 0) g.scale = std::min(g.scale, (w - pads[i]) / texts[i]);
            x += w + gap;
        }
        y += tall + gap;
    }
    g.height = std::max(0.0f, y - gap);
    return g;
}

void Parchment::draw(Canvas& c, Rect to, float d) {
    const int w = std::max(1, (int)std::lround(to.w)), h = std::max(1, (int)std::lround(to.h));
    if (!image_ || image_->w != w || image_->h != h || d_ != d) image_ = parchment(w, h, d);
    d_ = d;
    c.image(image_, {std::round(to.x), std::round(to.y), (float)w, (float)h});
}

Rect scaled(Rect r, float k) { return {r.cx() - r.w * k / 2, r.cy() - r.h * k / 2, r.w * k, r.h * k}; }

Color faded(Color c, float a) { return (c & 0xFFFFFF) | (Color)std::lround((c >> 24) * a) << 24; }

void capped(Canvas& c, const ImagePtr& i, Rect to, Color plain) {
    if (!i) return c.fill(to, plain);
    const float cap = i->h / 4.0f;
    three(c, i, {0, 0, (float)i->w, (float)i->h}, cap, to, std::min(cap * to.h / i->h, to.w / 2));
}

void pill(Canvas& c, const ImagePtr& i, Rect to, Color tint) {
    if (!i) return;
    static std::unordered_map<uint64_t, Rect> kept;
    auto it = kept.find(i->id);
    if (it == kept.end()) it = kept.emplace(i->id, opaque(*i)).first;
    three(c, i, it->second, std::min(it->second.h, it->second.w) / 2, to, std::min(to.h, to.w) / 2, tint);
}

void yellow_pill(Canvas& c, const GameArt& art, Rect to, bool focused, bool down, float dim) {
    const Rect b = scaled(to, focused ? 1 : kRest);
    if (!art.get("button")) return c.fill(b, faded(focused ? 0xFFFFD84A : 0xFFF2C21C, dim));
    pill(c, art.get("button_shadow"), b, faded(kWhite, dim));
    pill(c, art.get(down ? "button_down" : "button"), b, faded(kWhite, dim));
}

void game_button(Canvas& c, const GameArt& art, const Button& b, bool dismiss, Rect to, float cell, bool focused, bool down, float dim) {
    constexpr Color kPictureDown = 0xFF9A9A9A, kPictureChosen = 0xFFB4B4B4;
    if (b.picture) return c.image(picture(b.picture), to, down ? kPictureDown : focused ? kPictureChosen : kWhite);
    const Rect words = to.inset(to.h * 0.3f, 0);
    if (b.look != Button::Red && !dismiss) {
        yellow_pill(c, art, to, focused, down, dim);
        return centred(c, wide(b.text), kTitle, words, cell, faded(kWhite, dim), faded(kLabelEdge, dim));
    }
    const bool red = b.look == Button::Red;
    const ImagePtr chosen = art.get("BtnSort.00");
    pill(c, down ? art.get(red ? "BtnOrg.1.red" : "BtnShopBack.1") : focused && chosen ? chosen : art.get(red ? "BtnOrg.0.red" : "BtnShopBack.0"), to, faded(kWhite, dim));
    const bool lit = focused && !down && chosen;
    centred(c, wide(b.text), kTitle, words, cell, faded(lit ? kFocusInk : kWhite, dim), faded(down ? kFocusInk : lit ? kWhite : red ? kRedEdge : kBackEdge, dim));
}

void art_button(Canvas& c, const Button& b, Rect to, float size, float d, bool focused, bool down, float dim) {
    constexpr Color kOnMain = 0xFF0B1A0B, kPictureDown = 0xFF9A9A9A, kPictureChosen = 0xFFB4B4B4;
    if (b.picture) return c.image(picture(b.picture), to, down ? kPictureDown : focused ? kPictureChosen : kWhite);
    const bool red = b.look == Button::Red;
    const char* name = down ? (red ? "setup_btn_red_pressed.9.png" : "setup_btn_pressed.9.png") : focused ? "setup_btn_selected.9.png"
                       : red ? "setup_btn_red.9.png" : b.look == Button::Main ? "setup_btn_main.9.png" : "setup_btn_normal.9.png";
    const NinePatch patch = nine_patch(name);
    if (!patch.image) return;
    c.nine(patch, to, to.h / patch.image->h, faded(kWhite, dim));
    const std::u32string t = wide(b.text);
    centred(c, t, kPlain, to.inset(14 * d, 0), size * font(kPlain, t).height(1), faded(!down && (focused || (b.look == Button::Main && !red)) ? kOnMain : kWhite, dim), 0);
}

void centred(Canvas& c, const std::u32string& t, Face face, Rect in, float cell, Color fill, Color edge, int style) {
    const Font& f = font(face, t);
    float size = cell / f.height(1);
    const float w = f.width(t, size);
    if (w > in.w && w > 0) size *= in.w / w;
    f.draw(c, t, in.cx() - f.width(t, size) / 2, in.cy() - f.height(size) / 2, size, fill, edge ? edge : fill, style);
}

void fitted(Canvas& c, const ImagePtr& i, Rect in, float share, Color tint) {
    if (!i) return;
    const float k = std::min(in.w, in.h) * share / (float)std::max(i->w, i->h);
    c.image(i, {in.cx() - i->w * k / 2, in.cy() - i->h * k / 2, i->w * k, i->h * k}, tint);
}

void scroll_bar(Canvas& c, Rect view, float content, float scroll, float unit) {
    if (content <= view.h) return;
    const float bar = 7 * unit, long_side = view.h - 4 * unit;
    const Rect track{view.right() - bar - 2 * unit, view.y + 2 * unit, bar, long_side};
    upright(c, picture("scroll_track.png"), track);
    const float thumb = std::max(40 * unit, long_side * view.h / content);
    upright(c, picture("scroll_thumb.png"), {track.x, track.y + (long_side - thumb) * scroll / (content - view.h), bar, thumb});
}

void cursor(Canvas& c, const GameArt& art, Rect to, float size, float in, int from) {
    static const char* const corners[] = {"Cur_LT", "Cur_RT", "Cur_LB", "Cur_RB"};
    for (int i = from; i < 4; i++) c.image(art.get(corners[i]), {i % 2 ? to.right() - size - in : to.x + in, i < 2 ? to.y + in : to.bottom() - size - in, size, size});
}

bool can_draw_dialogs(const GameArt* art) { return art && has_game_fonts() && art->get("button") && art->get("InfoBar") && art->get("BtnShopBack.0") && art->get("BtnOrg.0.red"); }

}  // namespace ui
