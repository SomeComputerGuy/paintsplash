#include "setup_page.h"

#include <algorithm>
#include <cmath>

#include "assets.h"
#include "font.h"

namespace ui {
namespace {

constexpr float kImageW = 1920, kImageH = 1080, kTitleL = 514, kTitleT = 56, kTitleR = 1610, kTitleB = 287, kFreeL = 460, kFreeR = 1440, kMargin = 0.04f;
constexpr float kReferenceW = 832, kReferenceH = 468, kSp = 0.85f;
constexpr float kCard = 560, kEdge = 12, kGap = 8, kRowGap = 10, kButton = 52, kCancel = 46, kLeastCancel = 130, kLeastCard = 360, kCardArt = kReferenceH / 1080, kSmallest = 0.6f, kBar = 380;
constexpr float kPadX = 24, kPadY = 16, kStrip = 46, kStripPad = 40, kPaperText = 17, kStopWide = 190, kStopPad = 36, kStop = 48, kIcon = 100 / 1080.0f * kReferenceH, kGlide = 0.25f;
constexpr Color kInk = 0xFF2E3D47, kPaperInk = 0xFF2B2E24, kProblem = 0xFFB3261E;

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

std::vector<std::u32string> fit(const std::string& s, Face face, float& size, float room, float tall) {
    const std::u32string text = wide(s);
    const Font& f = font(face, text);
    const float full = size;
    std::vector<std::u32string> out = wrap(f, text, size, room);
    while (size > full * kSmallest && (float)out.size() * f.height(size) > tall) out = wrap(f, text, size -= full * 0.03f, room);
    return out;
}

float width_of(const std::string& s, Face face, float size) {
    const std::u32string t = wide(s);
    return font(face, t).width(t, size);
}

void line(Canvas& c, const std::u32string& t, Face face, Rect in, float size, Color color, float align) {
    const Font& f = font(face, t);
    const float w = f.width(t, size);
    if (w > in.w && w > 0) size *= in.w / w;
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

}  // namespace

SetupView::Icon SetupView::icon(int target) const { return target < (int)buttons_ || target - buttons_ >= icons_.size() ? None : icons_[target - buttons_]; }

void SetupView::corner(Canvas& c, Icon icon, Rect to, const SetupPage& p, const GameArt* art) {
    constexpr Color kDown = 0xFF9A9A9A;
    const int target = (int)at_.size();
    const Color tint = target == focus && target == pressed ? kDown : kWhite;
    if (!art && target == focus) c.round(to.inset(-to.w * 0.08f, -to.h * 0.08f), to.h, 0xFFFFD84A);
    if (!art) fitted(c, picture(icon == About ? "setup_help.png" : "setup_info.png"), to, 1, tint);
    else if (icon == Music) {
        fitted(c, art->get(p.music_on ? "Manual.01" : "Manual.02"), to, 1, tint);
        fitted(c, art->get(p.music_on ? "ThmbSnd.02" : "ThmbSnd.07"), to, 0.85f, tint);
    } else {
        fitted(c, art->get("Manual.01"), to, 1, tint);
        fitted(c, art->get("lg_UI_Fld_Tab_ManualQ.00"), to, 0.62f, tint);
    }
    at_.push_back(to);
    icons_.push_back(icon);
}

void SetupView::draw(Canvas& c, const SetupPage& p, const SetupLook* look, float seconds) {
    const float d = std::max(0.25f, std::min(c.width() / kReferenceW, c.height() / kReferenceH)), size = kIcon * d, m = kEdge * d;
    at_.assign(p.buttons.size(), {});
    buttons_ = at_.size();
    icons_.clear();
    const Rect left{m, m, size, size}, right{c.width() - m - size, m, size, size};
    if (look) {
        const bool music = !p.music.empty() && look->art->get("Manual.02") && look->art->get("ThmbSnd.02") && look->art->get("ThmbSnd.07"), info = !p.info.empty();
        box_ = {};
        scene(c, p, *look, d, seconds, music ? left : Rect{}, info ? right : Rect{});
        if (music) corner(c, Music, left, p, look->art.get());
        if (info) corner(c, Info, right, p, look->art.get());
        if (focus >= 0 && focus < (int)at_.size() && at_[focus].w > 0) {
            const Rect& at = at_[focus];
            cursor(c, *look->art, at.inset(-8 * d, -5 * d), std::min(at.h, std::max(at.w / 3, at.w < 2 * at.h ? at.h * 0.7f : 0.0f)) * kCursorSize);
        }
    } else {
        banner(c, p, d);
        if (!p.info.empty()) corner(c, Info, p.about ? left : right, p, nullptr);
        if (p.about) corner(c, About, right, p, nullptr);
    }
    wide_ = c.width();
    high_ = c.height();
}

void SetupView::banner(Canvas& c, const SetupPage& p, float d) {
    const float w = c.width(), h = c.height();
    const Banner b = place(w, h);
    c.fill({0, 0, w, h}, 0xFFC9A57C);
    c.image(picture("setup_background.webp"), {b.x, b.y, kImageW * b.scale, kImageH * b.scale});
    const float m = kEdge * d, l = std::max(m, kFreeL * b.scale + b.x), r = std::min(w - m, kFreeR * b.scale + b.x), top = std::max(m, kTitleB * b.scale + b.y);
    const float slot = std::min(r - l, kCard * d);
    box_ = {(l + r - slot) / 2, m, slot, h - 2 * m};
    if (!p.empty()) banner_card(c, p, {box_.x, top, slot, h - m - top}, d);
}

void SetupView::banner_card(Canvas& c, const SetupPage& p, Rect area, float d) {
    const NinePatch box = nine_patch("setup_box.9.png");
    if (!box.image) return;
    const float art = kCardArt * d, sp = d * kSp;
    const float il = box.content.x * art, it = box.content.y * art, ir = (box.image->w - box.content.right()) * art, ib = (box.image->h - box.content.bottom()) * art;
    const int n = (int)p.buttons.size();
    const bool works = p.done >= 0;
    const float room = area.w - il - ir;
    std::vector<float> texts, pads;
    float natural = 0;
    for (const Button& b : p.buttons) {
        texts.push_back(width_of(b.text, kPlain, 17 * sp));
        pads.push_back(28 * d);
        natural = std::max(natural, texts.back() + pads.back());
    }
    float inner = room, text = 15 * sp;
    if (!works) inner = std::clamp(std::max((float)n * natural + kGap * d * (float)(n - 1), width_of(p.words, kPlain, text) + 1), std::min(room, kLeastCard * d - il - ir), room);
    const ButtonGrid grid = works ? ButtonGrid{} : button_grid(texts, pads, n > 3 ? 2 : std::max(1, n), inner, kButton * d, kGap * d);
    const float bar_wide = std::min(inner, kBar * d), bar_tall = bar_wide * 530 / 4016, status = p.status.empty() ? 0 : text * 1.6f;
    const float work = works ? bar_tall + (n || p.stopping ? (4 + kCancel) * d : 0) : 0;
    const float fixed = it + ib + status + work + grid.height + (n && !works && !p.words.empty() ? kRowGap * d : 0);
    const std::vector<std::u32string> words = p.words.empty() ? std::vector<std::u32string>() : fit(p.words, kPlain, text, inner, area.h - fixed);
    const float line_tall = p.words.empty() ? 0 : font(kPlain, words[0]).height(text), tall = std::min(area.h, fixed + line_tall * (float)words.size());
    const Rect at{area.cx() - (inner + il + ir) / 2, area.bottom() - tall, inner + il + ir, tall};
    c.nine(box, at, art);
    const Rect in{at.x + il, at.y + it, inner, tall - it - ib};
    float y = in.y;
    for (const std::u32string& l : words) {
        line(c, l, kPlain, {in.x, y, in.w, line_tall}, text, p.problem ? kProblem : kInk, 0.5f);
        y += line_tall;
    }
    if (status > 0) {
        const float right = p.detail.empty() ? 0 : width_of(p.detail, kPlain, text) + 12 * d;
        line(c, wide(p.status), kPlain, {in.x, y, in.w - right, text * 1.5f}, text, kInk, 0);
        line(c, wide(p.detail), kPlain, {in.right() - right, y, right, text * 1.5f}, text, kInk, 1);
        y += status;
    }
    if (works) {
        bar(c, {in.cx() - bar_wide / 2, y, bar_wide, bar_tall}, p.done);
        if (p.buttons.empty()) return;
        const float wide = std::min(in.w, std::max(kLeastCancel * d, texts[0] * 15 / 17 + pads[0]));
        const Rect stop{in.cx() - wide / 2, y + bar_tall + 4 * d, wide, kCancel * d};
        if (!p.stopping) at_[0] = stop;
        return art_button(c, p.buttons[0], stop, 15 * sp, d, focus == 0, focus == 0 && pressed == 0, p.stopping ? 0.5f : 1);
    }
    if (!words.empty()) y += kRowGap * d;
    for (int i = 0; i < n; i++) {
        at_[i] = {in.x + grid.at[i].x, y + grid.at[i].y, grid.at[i].w, grid.at[i].h};
        art_button(c, p.buttons[i], at_[i], 17 * sp * grid.scale, d, focus == i, focus == i && pressed == i);
    }
}

void SetupView::scene(Canvas& c, const SetupPage& p, const SetupLook& look, float d, float seconds, Rect left, Rect right) {
    const GameArt& art = *look.art;
    const float wide_card = std::min(kCard * d, c.width() - 2 * kEdge * d), inner = wide_card - 2 * kPadX * d, sp = d * kSp;
    const bool works = p.done >= 0 || !p.status.empty();
    const int n = (int)p.buttons.size();
    float text = kPaperText * sp, tall = 2 * kPadY * d;
    std::vector<std::u32string> words;
    ButtonGrid grid;
    const float bar_wide = std::min(inner, kBar * d), bar_tall = bar_wide * kMeterTall / kMeterWide, line_tall = font(kText, U"0").height(text);
    if (works) {
        tall += kStrip * d;
        if (p.done >= 0) tall += 6 * d + line_tall + 2 * d + bar_tall;
        if (n) tall += (2 + kStop) * d;
        if (!p.words.empty()) words = fit(p.words, kText, text, inner, c.height() * 0.8f - tall - 14 * d);
        if (!words.empty()) tall += (float)words.size() * line_tall + 14 * d;
    } else if (!p.empty()) {
        std::vector<float> texts, pads;
        for (const Button& b : p.buttons) {
            const std::u32string t = wide(b.text);
            const Font& f = font(kTitle, t);
            texts.push_back(2 + f.width(t, kButton * d * 0.62f / f.height(1)));
            pads.push_back(36 * d);
        }
        grid = button_grid(texts, pads, n > 3 ? 2 : std::max(1, n), inner, kButton * d, 10 * d);
        words = fit(p.words, kText, text, inner, c.height() * 0.8f - tall - 14 * d - grid.height);
        tall += (float)words.size() * line_tall + 14 * d + grid.height;
    }
    if (p.keep && wide_ == c.width() && high_ == c.height()) tall = std::max(tall, tall_);
    tall_ = tall;
    scene_.place(c.width(), c.height(), left, right, look, tall, wide_card);
    scene_.draw(c, look, seconds);
    if (p.empty()) return;
    const Rect card{(c.width() - wide_card) / 2, scene_.card_top(), wide_card, tall}, in = card.inset(kPadX * d, kPadY * d);
    paper_.draw(c, card, d);
    float y = in.y;
    if (!works) {
        for (const std::u32string& l : words) {
            line(c, l, kText, {in.x, y, in.w, line_tall}, text, kPaperInk, 0.5f);
            y += line_tall;
        }
        y += 14 * d;
        for (int i = 0; i < n; i++) {
            at_[i] = {in.x + grid.at[i].x, y + grid.at[i].y, grid.at[i].w, grid.at[i].h};
            game_button(c, art, p.buttons[i], p.buttons[i].look == Button::Cancel, at_[i], kButton * d * 0.62f * grid.scale, focus == i, focus == i && pressed == i);
        }
        return;
    }
    const std::u32string t = wide(p.status);
    const Font& f = font(kTitle, t);
    const float cell = kStrip * d * 0.5f, w = std::min(inner, f.width(t, cell / f.height(1)) + 2 * kStripPad * d);
    const Rect strip{in.cx() - w / 2, y, w, kStrip * d};
    capped(c, art.get("InfoBar"), strip, 0xFF16295A);
    centred(c, t, kTitle, strip.inset(std::min(kStripPad * d, w * 0.1f), 0), cell, kWhite, kStripEdge);
    y += kStrip * d;
    if (p.done >= 0) {
        y += 6 * d;
        line(c, wide(p.detail), kText, {in.x, y, in.w, line_tall}, text, kPaperInk, 0.5f);
        y += line_tall + 2 * d;
        if (level_ < 0 || p.done < level_) level_ = p.done;
        else level_ = p.done - (p.done - level_) * std::exp(-std::max(0.0f, seconds - level_at_) / kGlide);
        level_at_ = seconds;
        draw_meter(c, art, {in.cx() - bar_wide / 2, y, bar_wide, bar_tall}, level_);
        y += bar_tall;
    }
    if (!words.empty()) y += 6 * d;
    for (const std::u32string& l : words) {
        line(c, l, kText, {in.x, y, in.w, line_tall}, text, kPaperInk, 0.5f);
        y += line_tall;
    }
    if (!words.empty()) y += 8 * d;
    if (!n) return;
    const float stop_cell = kStop * d * 0.62f, stop_wide = std::clamp(width_of(p.buttons[0].text, kTitle, stop_cell / font(kTitle, wide(p.buttons[0].text)).height(1)) + kStopPad * d, std::min(inner, kStopWide * d), inner);
    const Rect stop{in.cx() - stop_wide / 2, y + 2 * d, stop_wide, kStop * d};
    if (!p.stopping) at_[0] = stop;
    game_button(c, art, p.buttons[0], false, stop, stop_cell, focus == 0 && !p.stopping, focus == 0 && pressed == 0, p.stopping ? 0.5f : 1);
}

}  // namespace ui
