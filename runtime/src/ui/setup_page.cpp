#include "setup_page.h"

#include <algorithm>
#include <cmath>

#include "assets.h"
#include "font.h"

namespace ui {
namespace {

constexpr float kImageW = 1920, kImageH = 1080, kTitleL = 514, kTitleT = 56, kTitleR = 1610, kTitleB = 287, kFreeL = 460, kFreeR = 1440, kMargin = 0.04f;
constexpr float kReferenceW = 832, kReferenceH = 468;
constexpr float kCard = 560, kEdge = 12, kGap = 8, kRowGap = 10, kButton = 52, kCardArt = kReferenceH / 1080, kTextSize = 13, kTitleSize = 16, kButtonText = 14.5f, kSmallest = 0.6f, kField = 34, kFieldText = 18;
constexpr Color kInk = 0xFF2E3D47, kProblem = 0xFFB3261E, kOnMain = 0xFF0B1A0B;

struct Banner {
    float scale, x, y;
};

Banner at(float s, float fl, float ft, float fr, float fb, float w, float h) {
    return {s, w > kImageW * s ? (w - kImageW * s) / 2 : std::clamp((fl + fr) / 2 - (kTitleL + kTitleR) / 2 * s, w - kImageW * s, 0.0f),
            h > kImageH * s ? 0 : std::clamp((ft + fb) / 2 - (kTitleT + kTitleB) / 2 * s, h - kImageH * s, 0.0f)};
}

Banner place(float w, float h) {
    const float fl = w * kMargin, ft = h * kMargin, fr = w - fl, fb = h - ft, cover = std::max(w / kImageW, h / kImageH);
    for (float s = cover; s <= cover * 4; s *= 1.005f) {
        const Banner b = at(s, fl, ft, fr, fb, w, h);
        if (kTitleL * s + b.x >= fl && kTitleR * s + b.x <= fr && kTitleT * s + b.y >= ft && kTitleB * s + b.y <= fb) return b;
    }
    return at(std::min((fr - fl) / (kTitleR - kTitleL), (fb - ft) / (kTitleB - kTitleT)), fl, ft, fr, fb, w, h);
}

struct Line {
    std::u32string text;
    Color color;
    float size;
    bool centred;
    const Font* font;
};

std::vector<Line> lines(const SetupPage& p, float d, float shrink, float room) {
    std::vector<Line> out;
    const auto add = [&](const std::string& s, Color c, float size, bool centred) {
        if (s.empty()) return;
        const std::u32string text = wide(s);
        const Font& f = font(p.face, text);
        if (!out.empty()) out.push_back({U"", c, size * d * shrink * 0.6f, false, &f});
        for (const std::u32string& l : wrap(f, text, size * d * shrink, room)) out.push_back({l, c, size * d * shrink * (l.empty() ? 0.6f : 1), centred, &f});
    };
    add(p.title, kInk, kTitleSize, true);
    add(p.problem, kProblem, kTextSize, false);
    add(p.text, kInk, kTextSize, false);
    return out;
}

float height(const std::vector<Line>& all) {
    float h = 0;
    for (const Line& l : all) h += l.font->height(l.size);
    return h;
}

void text(Canvas& c, const std::string& s, Rect in, float size, Color color, float align, Face face) {
    const std::u32string t = wide(s);
    const Font& f = font(face, t);
    const float w = f.width(t, size);
    if (w > in.w) size *= in.w / w;
    f.draw(c, t, in.x + (in.w - f.width(t, size)) * align, in.y + (in.h - f.height(size)) / 2, size, color, color, 0);
}

void bar(Canvas& c, Rect to, float done) {
    constexpr float kTrackW = 3616, kTrackH = 452, kPadX = 200, kHead = 530, kL = 122, kR = 3456, kT = 118, kB = 333;
    constexpr float kFillW = 1808, kFillH = 226, kBodyL = 27, kBodyR = 1781, kBodyT = 34, kBodyB = 172, kCap = 120, kInset = 0.92f;
    const float s = to.w / (kTrackW + 2 * kPadX), top = (kHead - kTrackH) / 2, middle = top + (kT + kB) / 2;
    const auto rect = [&](float x0, float y0, float x1, float y1) { return Rect{to.x + x0 * s, to.y + y0 * s, (x1 - x0) * s, (y1 - y0) * s}; };
    const float edge = kPadX + kL + (kR - kL) * std::clamp(done, 0.0f, 1.0f);
    c.image(picture("progress_track.png"), rect(kPadX, top, kPadX + kTrackW, top + kTrackH));
    const float k = (kB - kT) * kInset / (kBodyB - kBodyT), y0 = middle - (kBodyT + kBodyB) / 2 * k, y1 = y0 + kFillH * k;
    const float x0 = kPadX + kL + (kB - kT) * (1 - kInset) / 2 - kBodyL * k;
    if (edge > x0 + kBodyL * k) {
        const float cap = std::min(kCap * k, (edge - x0) / 2), cx = x0 + cap, m = (edge - cx) / (kBodyR - kCap);
        const ImagePtr fill = picture("progress_fill.png");
        c.push_clip(rect(kPadX + kL, top + kT, kPadX + kR, top + kB));
        c.image(fill, {0, 0, kCap, kFillH}, rect(x0, y0, cx, y1));
        c.image(fill, {kCap, 0, kFillW - kCap, kFillH}, rect(cx, y0, cx + (kFillW - kCap) * m, y1));
        c.pop_clip();
    }
    c.image(picture("progress_head.png"), rect(edge - kHead / 2, middle - kHead / 2, edge + kHead / 2, middle + kHead / 2));
}

void entry(Canvas& c, const SetupPage::Field& field, Rect to, float size, float d, Face face) {
    constexpr Color kWood = 0xFF8B5A2B, kPaper = 0xFFFFFBF0;
    c.fill(to, kWood);
    const Rect in = to.inset(2 * d, 2 * d), room = in.inset(6 * d, 0);
    c.fill(in, kPaper);
    const std::u32string before = wide(field.before), composing = wide(field.composing), after = wide(field.after);
    const Font& f = font(face, before + composing + after);
    const float w0 = f.width(before, size), w1 = f.width(composing, size), all = w0 + w1 + f.width(after, size);
    const float x = room.x - std::clamp(w0 + w1 - room.w * 0.8f, 0.0f, std::max(0.0f, all + 2 * d - room.w)), y = to.cy() - f.height(size) / 2;
    c.push_clip(in);
    f.draw(c, before, x, y, size, kInk, kInk, 0);
    f.draw(c, composing, x + w0, y, size, kInk, kInk, 0);
    if (w1 > 0) c.fill({x + w0, to.bottom() - 7 * d, w1, 1.5f * d}, kWood);
    f.draw(c, after, x + w0 + w1, y, size, kInk, kInk, 0);
    c.fill({x + w0 + w1, y, 1.5f * d, f.height(size)}, kWood);
    c.pop_clip();
}

}  // namespace

void SetupView::draw(Canvas& c, const SetupPage& p) {
    const float w = c.width(), h = c.height(), d = std::max(0.25f, std::min(w / kReferenceW, h / kReferenceH));
    const Banner b = place(w, h);
    c.fill({0, 0, w, h}, 0xFF000000);
    c.image(picture("setup_background.webp"), {b.x, b.y, kImageW * b.scale, kImageH * b.scale});
    const float m = kEdge * d, l = std::max(m, kFreeL * b.scale + b.x), r = std::min(w - m, kFreeR * b.scale + b.x), top = std::max(m, kTitleB * b.scale + b.y);
    card(c, p, {l, top, r - l, h - m - top}, d);
}

void SetupView::card(Canvas& c, const SetupPage& p, Rect area, float d) {
    const float width = std::min(area.w, kCard * d), room = area.h;
    const NinePatch box = nine_patch("setup_box.9.png");
    if (!box.image) return;
    const float art = kCardArt * d;
    const float il = box.content.x * art, it = box.content.y * art, ir = (box.image->w - box.content.right()) * art, ib = (box.image->h - box.content.bottom()) * art;
    const float inner = width - il - ir;
    const int n = (int)p.buttons.size(), columns = p.status.empty() ? std::min(n, 2) : 1, rows = columns ? (n + columns - 1) / columns : 0;
    const float buttons = rows ? rows * (kButton + kGap) * d - kGap * d + kRowGap * d : 0;
    const float barWidth = std::min(inner, 380 * d), barHeight = barWidth * 530 / 4016;
    const float status = p.status.empty() ? 0 : kTextSize * 1.5f * d, work = p.done < 0 ? 0 : barHeight + kGap * d;
    const float field = p.field ? (kField + kGap) * d : 0, art_height = p.art ? p.art_height * d + kGap * d : 0;
    const float fixed = it + ib + buttons + status + work + field + art_height;
    float shrink = 1;
    std::vector<Line> all = lines(p, d, shrink, inner);
    while (shrink > kSmallest && fixed + height(all) > room) all = lines(p, d, shrink -= 0.03f, inner);
    const float tall = std::min(room, fixed + height(all));
    const Rect at{area.cx() - width / 2, area.bottom() - tall, width, tall};
    c.nine(box, at, art);
    float y = at.y + it;
    for (const Line& line : all) {
        const Font& f = *line.font;
        const float x = at.x + il + (line.centred ? (inner - f.width(line.text, line.size)) / 2 : 0);
        f.draw(c, line.text, x, y, line.size, line.color, line.color, 0);
        y += f.height(line.size);
    }
    if (status > 0) {
        const std::u32string detail = wide(p.detail);
        const float dw = p.detail.empty() ? 0 : font(p.face, detail).width(detail, kTextSize * d) + kGap * d;
        text(c, p.status, {at.x + il, y, inner - dw, status}, kTextSize * d, kInk, 0, p.face);
        text(c, p.detail, {at.x + il + inner - dw, y, dw, status}, kTextSize * d, kInk, 1, p.face);
        y += status;
    }
    if (work > 0) {
        bar(c, {at.x + il + (inner - barWidth) / 2, y, barWidth, barHeight}, p.done);
        y += work;
    }
    if (p.field) {
        field_ = {at.x + il, y + kGap * d, inner, kField * d};
        entry(c, *p.field, field_, kFieldText * d, d, p.face);
        y += field;
    }
    if (p.art) {
        p.art(c, {at.x + il, y + kGap * d, inner, p.art_height * d});
        y += art_height;
    }
    at_.assign(n, {});
    if (!n) return;
    y += kRowGap * d;
    const float gap = kGap * d, bh = kButton * d, one = (inner - gap * (columns - 1)) / columns;
    float size = kButtonText * d;
    for (int i = 0; i < n; i++) {
        const bool alone = columns == 1 || (i == n - 1 && n % columns);
        const float bw = columns == 1 ? std::min(inner, 260 * d) : one;
        const float x = at.x + il + (alone ? (inner - bw) / 2 : (i % columns) * (one + gap));
        at_[i] = {x, y + (i / columns) * (bh + gap), bw, bh};
        const std::u32string t = wide(p.buttons[i].text);
        const float tw = font(p.face, t).width(t, size), free = bw - bh * 0.7f;
        if (tw > free) size *= free / tw;
    }
    for (int i = 0; i < n; i++) {
        const Button& button = p.buttons[i];
        const bool down = i == pressed && i == focus, chosen = i == focus;
        const char* name = button.look == Button::Red ? (down ? "setup_btn_red_pressed.9.png" : "setup_btn_red.9.png")
                           : down                     ? "setup_btn_pressed.9.png"
                           : chosen                   ? "setup_btn_selected.9.png"
                           : button.look == Button::Main ? "setup_btn_main.9.png" : "setup_btn_normal.9.png";
        const NinePatch patch = nine_patch(name);
        if (!patch.image) continue;
        if (button.look == Button::Red && chosen && !down) c.nine(nine_patch("setup_btn_selected.9.png"), at_[i].inset(-3 * d, -3 * d), (bh + 6 * d) / patch.image->h);
        c.nine(patch, at_[i], bh / patch.image->h);
        const Color ink = button.look != Button::Red && (chosen || button.look == Button::Main) ? kOnMain : kWhite;
        text(c, button.text, at_[i].inset(bh * 0.35f, 0), size, ink, 0.5f, p.face);
    }
}

int SetupView::at(float x, float y) const {
    for (size_t i = 0; i < at_.size(); i++)
        if (at_[i].contains(x, y)) return (int)i;
    return -1;
}

int SetupView::neighbour(int from, int dx, int dy) const {
    if (at_.empty()) return -1;
    if (from < 0 || from >= (int)at_.size()) return 0;
    int best = from;
    float nearest = 1e9f;
    for (size_t i = 0; i < at_.size(); i++) {
        const float x = at_[i].cx() - at_[from].cx(), y = at_[i].cy() - at_[from].cy(), along = x * dx + y * dy, across = std::abs(x * dy) + std::abs(y * dx);
        if (along > 1 && along + 2 * across < nearest) {
            nearest = along + 2 * across;
            best = (int)i;
        }
    }
    return best;
}

}  // namespace ui
