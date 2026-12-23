#include "settings_view.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <tuple>
#include <utility>

#include "assets.h"

namespace ui {
namespace {

constexpr Color kInk = 0xFF2B2E24, kDark = 0xFF1E1923, kLabel = 0xFF3D3D3D, kStripEdge = 0xFF0D1A3A, kWash = 0x78FFFFFF, kDim = 0x99000000;
constexpr float kTitleSize = 22, kHintSize = 17, kHeadSize = 24, kHeadBig = 26, kRowGap = 8, kSectionGap = 16, kIndent = 28, kGutter = 25, kLine = 1.19f;
constexpr float kChosenText = 1.12f, kChosenPlate = 1.08f, kChosenHeight = 1.2f, kRest = 0.94f, kSlide = 0.8f, kPageStep = 0.7f, kPeekIn = 0.7f, kPeekFps = 60, kLean = 10, kCursorSize = 0.42f, kCursorSwing = 0.12f, kCursorPeriod = 0.8f;
constexpr float kPi = 3.14159265f;

struct Look {
    const char *on, *off;
    Color dark;
};
constexpr Look kAmber{"Item.00", "Item.03", 0xFF9E5A0C}, kBlue{"Panel.00", "Panel.03", 0xFF1C82B6}, kCoral{"Status.00", "Status.03", 0xFF94291C};
constexpr Look kLooks[] = {kAmber, kBlue, kCoral, kAmber, kBlue};

Color muted(Color c) {
    constexpr Color to = 0xFF5E7884;
    Color out = 0xFF;
    for (int s = 16; s >= 0; s -= 8) out = out << 8 | (Color)std::lround((c >> s & 0xFF) * 0.4f + (to >> s & 0xFF) * 0.6f);
    return out;
}

std::u32string upper(const std::string& s) {
    std::u32string w = wide(s);
    for (char32_t& c : w)
        if ((c >= U'a' && c <= U'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7) || (c >= 0x430 && c <= 0x44F)) c -= 0x20;
        else if (c >= 0x450 && c <= 0x45F) c -= 0x50;
    return w;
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

void pill(Canvas& c, const ImagePtr& i, Rect to, Color tint = kWhite) {
    if (!i) return;
    static std::unordered_map<uint64_t, Rect> kept;
    auto it = kept.find(i->id);
    if (it == kept.end()) it = kept.emplace(i->id, opaque(*i)).first;
    three(c, i, it->second, std::min(it->second.h, it->second.w) / 2, to, std::min(to.h, to.w) / 2, tint);
}

void capped(Canvas& c, const ImagePtr& i, Rect to, Color plain) {
    if (!i) return c.fill(to, plain);
    const float cap = i->h / 4.0f;
    three(c, i, {0, 0, (float)i->w, (float)i->h}, cap, to, std::min(cap * to.h / i->h, to.w / 2));
}

void upright(Canvas& c, const ImagePtr& i, Rect to) {
    if (!i) return;
    const float w = (float)i->w, h = (float)i->h, cap = w * 180 / 364, end = std::min(cap * to.w / w, to.h / 2);
    c.image(i, {0, 0, w, cap}, {to.x, to.y, to.w, end});
    c.image(i, {0, cap, w, h - 2 * cap}, {to.x, to.y + end, to.w, to.h - 2 * end});
    c.image(i, {0, h - cap, w, cap}, {to.x, to.bottom() - end, to.w, end});
}

Rect scaled(Rect r, float k) { return {r.cx() - r.w * k / 2, r.cy() - r.h * k / 2, r.w * k, r.h * k}; }

void centred(Canvas& c, const std::u32string& t, Face face, Rect in, float cell, Color fill, Color edge, int style = 0) {
    const Font& f = font(face, t);
    float size = cell / f.height(1);
    const float w = f.width(t, size);
    if (w > in.w && w > 0) size *= in.w / w;
    f.draw(c, t, in.cx() - f.width(t, size) / 2, in.cy() - f.height(size) / 2, size, fill, edge, style);
}

Color faded(Color c, float a) { return (c & 0xFFFFFF) | (Color)std::lround((c >> 24) * a) << 24; }

}  // namespace

void SettingsView::start(int tab) {
    pages_.clear();
    asking_ = held_ = on_info_ = false;
    tab_ = std::clamp(tab, 0, (int)tabs.size() - 1);
    zone_ = kTabs;
    row_ = -1;
    scroll_ = 0;
    slide_from_ = -10;
    peek();
    refill();
}

void SettingsView::peek() {
    peek_from_ = -1;
    if (peekers.empty()) return;
    const size_t n = peekers.size();
    peek_[0].who = (size_t)rand() % n;
    peek_[1].who = n > 1 ? (peek_[0].who + 1 + (size_t)rand() % (n - 1)) % n : 0;
    for (Peek& p : peek_) p.at = (float)rand() / (float)RAND_MAX;
}

bool SettingsView::can(int i) const {
    if (i < 0 || i >= (int)rows_.size()) return false;
    const Row& r = rows_[i];
    return r.enabled && r.kind != Row::Heading && r.kind != Row::Note && (r.kind != Row::Slot || r.first || r.second);
}

void SettingsView::refill() {
    rows_ = pages_.empty() ? tabs[tab_].rows() : pages_.back().rows();
    heights_.clear();
    if (row_ >= (int)rows_.size()) row_ = (int)rows_.size() - 1;
    while (row_ >= 0 && !can(row_)) row_--;
    if (row_ >= 0 && rows_[row_].kind == Row::Slot && !(sub_ ? rows_[row_].second : rows_[row_].first)) sub_ = !sub_;
}

void SettingsView::open(Rows page) {
    pages_.push_back({std::move(page), row_, scroll_});
    scroll_ = 0;
    sub_ = 0;
    row_ = -1;
    refill();
    zone_ = kRows;
    for (row_ = 0; row_ < (int)rows_.size() && (!can(row_) || rows_[row_].kind == Row::Title || rows_[row_].kind == Row::Delete); row_++) {}
    if (row_ == (int)rows_.size()) row_ = 0;
}

void SettingsView::play(Sound sound) {
    played_ = true;
    if (on_sound) on_sound(sound);
}

void SettingsView::answer(int button) {
    play(button == question_.cancel ? Sound::Cancel : Sound::Decide);
    asking_ = false;
    if (answer_) answer_(button);
}

void SettingsView::quit_asked() {
    play(Sound::Decide);
    on_quit();
}

void SettingsView::info_asked() {
    play(Sound::Decide);
    on_info();
}

void SettingsView::go_back() {
    played_ = true;
    if (pages_.empty()) {
        if (on_close) on_close();
        return;
    }
    play(Sound::Cancel);
    const Page last = pages_.back();
    pages_.pop_back();
    row_ = last.focus;
    scroll_ = last.scroll;
    zone_ = kRows;
    refill();
}

void SettingsView::choose_tab(int t) {
    const int n = (int)tabs.size();
    t = (t + n) % n;
    on_info_ = false;
    if (t == tab_ && pages_.empty()) return;
    play(Sound::Tab);
    slide_way_ = t > tab_ ? 1 : t < tab_ ? -1 : 0;
    slide_from_ = seconds_;
    pages_.clear();
    tab_ = t;
    zone_ = kTabs;
    row_ = -1;
    scroll_ = 0;
    poses_.clear();
    peek();
    refill();
}

void SettingsView::ask(SetupPage question, std::function<void(int)> answer) {
    question_ = std::move(question);
    answer_ = std::move(answer);
    asking_ = true;
    question_.face = kText;
    dialog_.focus = question_.buttons.empty() ? -1 : question_.first;
    dialog_.pressed = -1;
}

void SettingsView::say(SetupPage message) {
    if (!asking_) return ask(std::move(message), nullptr);
    if (message.buttons.size() != question_.buttons.size()) dialog_.focus = message.buttons.empty() ? -1 : message.first;
    question_ = std::move(message);
    question_.face = kText;
}

void SettingsView::press(const Row& pressed, int sub, int way) {
    const Row r = pressed;
    if (!r.enabled) return;
    const int n = (int)r.values.size();
    switch (r.kind) {
    case Row::Title: return go_back();
    case Row::Toggle:
        play(Sound::Decide);
        r.act(!r.at);
        break;
    case Row::Choice: {
        const int to = r.wrap ? (r.at + way + n) % n : std::clamp(r.at + way, 0, n - 1);
        if (to == r.at) return;
        play(Sound::Decide);
        r.act(to);
        break;
    }
    case Row::Slot:
        if (!(sub ? r.second : r.first)) return;
        play(Sound::Decide);
        r.act(sub);
        break;
    case Row::Open:
    case Row::Delete:
        play(Sound::Decide);
        return r.act(0);
    default: return;
    }
    refill();
}

float SettingsView::top_of(int row) const {
    float y = px(10);
    for (int i = 0; i <= row && i < (int)heights_.size(); i++) {
        if (i && rows_[i].kind == Row::Heading) y += px(kSectionGap);
        if (i < row) y += heights_[i] + px(kRowGap);
    }
    return y;
}

void SettingsView::move(int way) {
    if (zone_ == kRows && heights_.size() == rows_.size() && !rows_.empty()) {
        int to = row_ + way;
        while (to >= 0 && to < (int)rows_.size() && !can(to)) to += way;
        const bool last = to >= (int)rows_.size();
        const float end = scroll_ + view_.h;
        if (way > 0 ? (last ? content_ - 1 : top_of(to) + heights_[to] - view_.h) > end : scroll_ > 0 && (to < 0 || top_of(to) + view_.h < scroll_)) {
            scroll_ += way * view_.h * kPageStep;
            return;
        }
    }
    on_info_ = false;
    if (zone_ == kTabs) {
        if (way > 0) {
            for (int i = 0; i < (int)rows_.size(); i++)
                if (can(i)) {
                    zone_ = kRows;
                    row_ = i;
                    break;
                }
            if (zone_ == kTabs) zone_ = kFoot;
        }
    } else if (zone_ == kFoot) {
        if (way < 0) {
            zone_ = kTabs;
            for (int i = (int)rows_.size() - 1; i >= 0; i--)
                if (can(i)) {
                    zone_ = kRows;
                    row_ = i;
                    break;
                }
        }
    } else {
        int to = row_ + way;
        while (to >= 0 && to < (int)rows_.size() && !can(to)) to += way;
        if (to < 0) zone_ = kTabs;
        else if (to >= (int)rows_.size()) zone_ = kFoot, foot_ = 1;
        else row_ = to;
        if (zone_ == kRows && rows_[row_].kind == Row::Slot && !(sub_ ? rows_[row_].second : rows_[row_].first)) sub_ = !sub_;
    }
    reveal_ = true;
}

void SettingsView::input(Input key) {
    const auto place = [&] { return std::tuple(zone_, zone_ == kFoot ? foot_ : zone_ == kRows ? row_ : 0, sub_, on_info_, asking_, asking_ ? dialog_.focus : 0); };
    const auto was = place();
    played_ = false;
    handle(key);
    if (!played_ && place() != was) play(Sound::Cursor);
}

void SettingsView::handle(Input key) {
    if (asking_) {
        const auto go = [&](int dx, int dy) { dialog_.focus = dialog_.neighbour(dialog_.focus, dx, dy); };
        if (key == Input::Left) go(-1, 0);
        else if (key == Input::Right) go(1, 0);
        else if (key == Input::Up) go(0, -1);
        else if (key == Input::Down) go(0, 1);
        else if (question_.buttons.empty()) return;
        else if (key == Input::Ok || key == Input::Back) answer(key == Input::Ok ? dialog_.focus : question_.cancel);
        return;
    }
    switch (key) {
    case Input::Up: return move(-1);
    case Input::Down: return move(1);
    case Input::Back: return go_back();
    case Input::PreviousTab: return choose_tab(tab_ - 1);
    case Input::NextTab: return choose_tab(tab_ + 1);
    case Input::Left:
    case Input::Right: {
        const int way = key == Input::Right ? 1 : -1;
        if (zone_ == kTabs) {
            if (on_info && !on_info_ && tab_ + way == (way > 0 ? (int)tabs.size() : -1)) {
                on_info_ = true;
                return;
            }
            if (std::exchange(on_info_, false)) return choose_tab(way > 0 ? 0 : (int)tabs.size() - 1);
            return choose_tab(tab_ + way);
        }
        if (zone_ == kFoot) {
            foot_ = way > 0;
            return;
        }
        if (row_ < 0 || row_ >= (int)rows_.size()) return;
        const Row& r = rows_[row_];
        if (r.kind == Row::Choice) press(r, 0, way);
        else if (r.kind == Row::Open && way > 0) press(r, 0, 0);
        else if (r.kind == Row::Title && way < 0) go_back();
        else if (r.kind == Row::Slot && (way > 0 ? r.second : r.first)) sub_ = way > 0;
        return;
    }
    case Input::Ok:
        if (zone_ == kTabs) return on_info_ ? info_asked() : move(1);
        if (zone_ == kFoot) return foot_ ? go_back() : quit_asked();
        if (row_ >= 0 && row_ < (int)rows_.size()) press(rows_[row_], sub_, 1);
    }
}

void SettingsView::wheel(float lines) {
    if (!asking_) scroll_ -= lines * px(60);
}

void SettingsView::pointer(float x, float y, bool down, bool was_down) {
    if (asking_) {
        const int i = dialog_.at(x, y);
        if (down && !was_down) dialog_.pressed = i;
        if (i >= 0 && (dialog_.pressed < 0 || dialog_.pressed == i)) dialog_.focus = i;
        if (!down && was_down) {
            const bool same = i >= 0 && i == dialog_.pressed;
            dialog_.pressed = -1;
            if (same) answer(i);
        }
        return;
    }
    if (down && was_down) {
        if (held_ && (dragged_ || std::abs(y - press_y_) > px(12))) {
            dragged_ = true;
            scroll_ = press_scroll_ + press_y_ - y;
        }
        return;
    }
    int tab = -1, foot = -1, row = -1, sub = 0;
    for (size_t i = 0; i < tab_at_.size(); i++)
        if (tab_at_[i].contains(x, y)) tab = (int)i;
    for (int i = 0; i < 2; i++)
        if (foot_at_[i].contains(x, y)) foot = i;
    if (view_.contains(x, y))
        for (size_t i = 0; i < places_.size(); i++)
            if (can((int)i) && places_[i].all.contains(x, y)) row = (int)i;
    if (row >= 0 && rows_[row].kind == Row::Slot) sub = places_[row].second.contains(x, y) ? 1 : places_[row].button.contains(x, y) ? 0 : -1;
    if (row >= 0 && sub >= 0) {
        zone_ = kRows;
        row_ = row;
        sub_ = sub;
    } else if (foot >= 0) {
        zone_ = kFoot;
        foot_ = foot;
    }
    if (down) {
        held_ = view_.contains(x, y);
        dragged_ = false;
        press_x_ = x;
        press_y_ = y;
        press_scroll_ = scroll_;
        return;
    }
    if (!was_down) return;
    const bool click = !dragged_;
    held_ = dragged_ = false;
    if (!click) return;
    if (on_info && info_at_.contains(x, y)) return info_asked();
    if (tab >= 0) return choose_tab(tab);
    if (foot >= 0) return foot ? go_back() : quit_asked();
    if (row < 0 || sub < 0) return;
    const Rect& b = places_[row].button;
    press(rows_[row], sub, rows_[row].kind == Row::Choice && b.contains(x, y) && x < b.cx() ? -1 : 1);
}

float SettingsView::row_height(const Row& r, float width) const {
    const auto tall = [&](const std::string& s, Face face, float size, float room) {
        if (s.empty()) return 0.0f;
        const std::u32string t = wide(s);
        return wrap(font(face, t), t, sp(size), room).size() * sp(size) * kLine;
    };
    if (r.kind == Row::Heading) return sp(kHeadSize) * 1.3f + px(18);
    if (r.kind == Row::Title) return sp(kHeadBig) * 1.3f + px(18);
    if (r.kind == Row::Note) return tall(r.label, kText, kHintSize, width - px(24)) + px(18);
    const float button = r.kind == Row::Slot ? 2 * slot_width_ + px(10) + px(48) : r.kind == Row::Open && r.values.empty() ? px(48) * 1.3f : value_width_;
    const float room = width - px(32) - px(17) - button - (r.kind == Row::Slot ? px(128) : 0);
    return std::max(px(r.kind == Row::Slot ? 83 : 58), tall(r.label, kTextLight, kTitleSize, room) + tall(r.hint, kText, kHintSize, room) + px(20));
}

void SettingsView::draw_value(Canvas& c, const GameArt& art, Rect at, const std::string& text, bool left, bool right, bool focused, bool down, float dim) const {
    const Color label = faded(kLabel, dim), plate = faded(kWhite, dim);
    const Rect b = scaled(at, focused ? 1 : kRest);
    if (art.get("button")) {
        pill(c, art.get("button_shadow"), b, plate);
        pill(c, art.get(down ? "button_down" : "button"), b, plate);
    } else c.fill(b, faded(focused ? 0xFFFFD84A : 0xFFF2C21C, dim));
    const float h = at.h, side = h * 0.35f, arrow = h * 0.5f, pad = h * 0.45f;
    const Rect l{at.x + side, at.cy() - arrow / 2, arrow, arrow}, r{at.right() - side - arrow, at.cy() - arrow / 2, arrow, arrow};
    if (text.empty()) return centred(c, right ? U"\u2192" : U"\u2190", kText, {at.x, l.y, at.w, arrow}, arrow, label, label);
    if (left) centred(c, U"\u2190", kText, l, arrow, label, label);
    if (right) centred(c, U"\u2192", kText, r, arrow, label, label);
    const float x0 = left ? l.right() : at.x + pad, x1 = right ? r.x : at.right() - pad;
    centred(c, wide(text), kTitle, {x0, at.y, x1 - x0, h}, h * 0.62f, plate, label);
}

void SettingsView::draw_row(Canvas& c, const GameArt& art, const Row& r, const Place& at, bool focused, float seconds) const {
    const Rect& b = at.all;
    const float dim = r.enabled ? 1 : 0.4f;
    if (r.kind == Row::Heading || r.kind == Row::Title) {
        capped(c, art.get("InfoBar"), b, 0xFF16295A);
        const std::u32string t = wide(r.label);
        const float size = sp(r.kind == Row::Title ? kHeadBig : kHeadSize);
        const Font& f = font(kTextOutline, t);
        centred(c, t, kTextOutline, b.inset(px(56), 0), size * f.height(1), kWhite, kDark, kShadow);
        if (r.kind == Row::Title) centred(c, U"\u2190", kTextOutline, {b.x + px(20), b.y, px(40), b.h}, size * 1.2f, kWhite, kDark, kShadow);
    }
    if (focused && r.kind != Row::Note) {
        const Rect b = r.kind != Row::Slot ? at.all : (sub_ ? at.second : at.button).inset(-px(10), -px(6));
        const float size = std::min(b.h, b.w / 3) * kCursorSize, swing = size * kCursorSwing, in = swing - swing * (0.5f + 0.5f * std::sin(seconds * 2 * kPi / kCursorPeriod));
        static const char* const corners[] = {"Cur_LT", "Cur_RT", "Cur_LB", "Cur_RB"};
        for (int i = 0; i < 4; i++) c.image(art.get(corners[i]), {i % 2 ? b.right() - size - in : b.x + in, i < 2 ? b.y + in : b.bottom() - size - in, size, size});
    }
    const auto text = [&](const std::string& s, Face face, float size, float x, float y, float room, int style) {
        const std::u32string t = wide(s);
        const Font& f = font(face, t);
        for (const std::u32string& line : wrap(f, t, sp(size), room)) {
            f.draw(c, line, x, y + (sp(size) * kLine - f.height(sp(size))) / 2, sp(size), faded(kInk, dim), faded(kInk, dim), style);
            y += sp(size) * kLine;
        }
        return y;
    };
    if (r.kind == Row::Heading || r.kind == Row::Title) return;
    if (r.kind == Row::Note) {
        text(r.label, kText, kHintSize, b.x + px(12), b.y + px(4), b.w - px(24), 0);
        return;
    }
    float x = b.x + px(16);
    if (r.kind == Row::Slot) {
        const Rect frame{x, b.cy() - px(31.5f), px(112), px(63)};
        c.fill(frame, 0x33000000);
        if (r.picture) c.image(r.picture, frame);
        x += px(128);
    }
    x += px(5);
    const float room = at.button.x - px(12) - x;
    const auto lines = [&](const std::string& s, Face face, float size) {
        const std::u32string t = wide(s);
        return s.empty() ? 0.0f : wrap(font(face, t), t, sp(size), room).size() * sp(size) * kLine;
    };
    float y = b.cy() - (lines(r.label, kTextLight, kTitleSize) + lines(r.hint, kText, kHintSize)) / 2;
    y = text(r.label, kTextLight, kTitleSize, x, y, room, kBold);
    if (!r.hint.empty()) text(r.hint, kText, kHintSize, x, y, room, 0);
    const bool down = focused && held_ && !dragged_;
    if (r.kind == Row::Toggle) draw_value(c, art, at.button, r.values[r.at], false, false, focused, down, dim);
    else if (r.kind == Row::Choice) draw_value(c, art, at.button, r.values[r.at], true, true, focused, down, dim);
    else if (r.kind == Row::Open) draw_value(c, art, at.button, r.values.empty() ? "" : r.values[0], false, r.values.empty(), focused, down, dim);
    else if (r.kind == Row::Delete) {
        capped(c, art.get("InfoBar"), at.button, 0xFF16295A);
        centred(c, wide(r.values[0]), kTitle, at.button.inset(px(26), 0), at.button.h * 0.5f, kWhite, kStripEdge);
    } else if (r.kind == Row::Slot) {
        if (r.first) draw_value(c, art, at.button, r.values[0], false, false, focused && !sub_, down);
        if (r.second) draw_value(c, art, at.second, r.values[1], false, false, focused && sub_, down);
    }
}

void SettingsView::draw_tabs(Canvas& c, const GameArt& art, Rect page, float tall) {
    const int n = (int)tabs.size();
    std::vector<std::u32string> names;
    std::vector<float> w;
    for (const Tab& t : tabs) {
        names.push_back(upper(t.name));
        const Font& f = font(kTitle, names.back());
        w.push_back(f.width(names.back(), 1) / f.height(1));
    }
    const float margin = tall * 0.3f, gap = tall * 0.12f, side = on_info ? tall + gap : 0, avail = page.w - (n - 1) * gap - side;
    cell_ = tall * 0.58f;
    for (int chosen = 0; chosen < n; chosen++) {
        float sum = 0, margins = 0;
        for (int i = 0; i < n; i++) {
            sum += w[i] * (i == chosen ? kChosenText * kChosenPlate : 1);
            margins += 2 * margin * (i == chosen ? kChosenPlate : 1);
        }
        cell_ = std::min(cell_, (avail - margins) / sum);
    }
    tab_at_.clear();
    float x = page.x;
    for (int i = 0; i < n; i++) {
        const bool on = i == tab_;
        const Look& look = kLooks[i % std::size(kLooks)];
        const float text = cell_ * (on ? kChosenText : 1), width = (w[i] * text + 2 * margin) * (on ? kChosenPlate : 1), h = tall * (on ? kChosenHeight : 1);
        const Rect at{x, page.y, width, h};
        capped(c, art.get(on ? look.on : look.off), at, on ? 0xFFF0A630 : 0xFF2FC0F2);
        const Color dark = on ? look.dark : muted(look.dark);
        centred(c, names[i], kTitle, {at.x, at.y, at.w, h * 0.9f}, text, on ? dark : kWhite, on ? kWhite : dark);
        if (on && zone_ == kTabs && !on_info_) {
            const float size = h * kCursorSize * 0.8f;
            static const char* const corners[] = {"Cur_LT", "Cur_RT", "Cur_LB", "Cur_RB"};
            for (int k = 2; k < 4; k++) c.image(art.get(corners[k]), {k % 2 ? at.right() - size : at.x, at.bottom() - size, size, size});
        }
        tab_at_.push_back(at);
        x += width + gap;
    }
    if (!on_info) return;
    info_at_ = {page.right() - tall, page.y, tall, tall};
    const Rect at = scaled(info_at_, on_info_ && zone_ == kTabs ? 1 : 0.9f);
    const ImagePtr plate = art.get("Manual.01"), mark = art.get("lg_UI_Fld_Tab_ManualQ.00");
    const auto fit = [&](const ImagePtr& i, float size) {
        const float k = size / (float)std::max(i->w, i->h);
        c.image(i, {at.cx() - i->w * k / 2, at.cy() - i->h * k / 2, i->w * k, i->h * k});
    };
    if (plate && mark) {
        fit(plate, at.h);
        fit(mark, at.h * 0.62f);
    } else {
        c.round(at.inset(at.h * 0.1f, at.h * 0.1f), at.h, 0xFF2FC0F2);
        centred(c, U"?", kTitle, at, at.h * 0.7f, kWhite, kDark);
    }
    if (!on_info_ || zone_ != kTabs) return;
    const float size = tall * kCursorSize * 0.8f;
    static const char* const corners[] = {"Cur_LT", "Cur_RT", "Cur_LB", "Cur_RB"};
    for (int k = 0; k < 4; k++) c.image(art.get(corners[k]), {k % 2 ? info_at_.right() - size : info_at_.x, k < 2 ? info_at_.y : info_at_.bottom() - size, size, size});
}

void SettingsView::draw_peekers(Canvas& c, Rect page, float unit) const {
    if (peekers.empty() || peek_from_ < 0) return;
    const float t = std::max(0.0f, seconds_ - peek_from_), in = std::min(1.0f, t / kPeekIn), out = in * in * (3 - 2 * in);
    for (int side = 0; side < 2; side++) {
        const Peeker& p = peekers[peek_[side].who % peekers.size()];
        const float s = std::min(page.x / (0.6f * p.wide), 150 * unit / p.tall), w = p.wide * s, h = p.tall * s;
        const float x = -w / 2 + 0.6f * w * out, y = page.y + h + (page.h - 2 * h) * peek_[side].at;
        const ImagePtr& i = p.at(t * kPeekFps);
        const float lean = side ? -kLean : kLean, down = (h - i->h * s) / 2;
        c.turned(i, (side ? c.width() - x : x) - down * std::sin(lean * kPi / 180), y + down * std::cos(lean * kPi / 180), i->w * s, i->h * s, lean, side == 0);
    }
}

void SettingsView::draw_foot(Canvas& c, const GameArt& art, Rect page, float tall, float cell) {
    const std::string names[] = {quit, back};
    const char* const plates[][2] = {{"BtnOrg.0.red", "BtnOrg.1.red"}, {"BtnShopBack.0", "BtnShopBack.1"}};
    const Color edges[] = {0xFF94291C, 0xFF1E1E1E}, plain[] = {0xFF9A1410, 0xFF3A3A3A};
    for (int i = 0; i < 2; i++) {
        const std::u32string t = upper(names[i]);
        const Font& f = font(kTitle, t);
        const float w = f.width(t, 1) / f.height(1) * cell + 2 * tall * 0.3f;
        const bool chosen = zone_ == kFoot && foot_ == i;
        foot_at_[i] = {i ? page.right() - w : page.x, page.bottom() - tall, w, tall};
        const Rect at = scaled(foot_at_[i], chosen ? 1.06f : 1);
        if (const ImagePtr plate = art.get(plates[i][0])) pill(c, plate, at);
        else c.fill(at, plain[i]);
        centred(c, t, kTitle, at.inset(tall * 0.2f, 0), cell, kWhite, edges[i]);
    }
    float tallest = 0, widths = 0;
    if (poses_.size() != art.cast.size()) {
        poses_.clear();
        for (const auto& p : art.cast) poses_.push_back(p.empty() ? 0 : rand() % (int)p.size());
    }
    for (size_t i = 0; i < art.cast.size(); i++) {
        if (art.cast[i].empty()) return;
        tallest = std::max(tallest, art.cast[i][poses_[i]].seen.h);
        widths += art.cast[i][poses_[i]].seen.w;
    }
    if (tallest <= 0) return;
    const float left = foot_at_[0].right(), room = foot_at_[1].x - left, count = (float)art.cast.size();
    const float k = std::min(tall / tallest, (room - (count + 1) * tall * 0.12f) / widths), gap = (room - widths * k) / (count + 1);
    if (k <= 0) return;
    float x = left + gap;
    for (size_t i = 0; i < art.cast.size(); i++) {
        const GameArt::Figure& f = art.cast[i][poses_[i]];
        c.image(f.image, f.seen, {x, page.bottom() - f.seen.h * k, f.seen.w * k, f.seen.h * k});
        x += f.seen.w * k + gap;
    }
}

void SettingsView::draw(Canvas& c, const GameArt& art, float seconds) {
    seconds_ = seconds;
    const float w = c.width(), h = c.height(), unit = std::min(w / 1280, h / 720);
    px_ = unit * 1.309f;
    c.fill({0, 0, w, h}, 0xFFE64BC8);
    art.draw_space(c, seconds);
    const auto dialog = [&] { dialog_.card(c, question_, {w * 0.15f, 0, w * 0.7f, h * (question_.art ? 0.96f : 0.72f)}, std::min(w / 832, h / 468)); };
    if (bare) {
        if (asking_) dialog();
        return;
    }
    const float left = 64 * unit + px(8), top = std::max(0.0f, h / 2 - 360 * unit), tall = 92 * unit;
    const Rect page{left, top, w - 2 * left, std::min(h, h / 2 + 360 * unit) - 12 * unit - px(4) - top};
    if (peek_from_ < 0) peek_from_ = seconds;
    draw_peekers(c, page, unit);
    draw_tabs(c, art, page, tall);
    draw_foot(c, art, page, tall, cell_);

    const float y0 = page.y + tall * kChosenHeight + px(2), y1 = page.bottom() - tall - px(6), edge = unit * 32 / 3;
    const Rect frame{page.x, y0, page.w, y1 - y0};
    view_ = frame.inset(edge, edge);
    if (const ImagePtr paper = art.get("paper")) {
        for (const Rect& side : {Rect{frame.x, frame.y, frame.w, edge}, Rect{frame.x, view_.bottom(), frame.w, edge}, Rect{frame.x, view_.y, edge, view_.h},
                                 Rect{view_.right(), view_.y, edge, view_.h}}) {
            c.push_clip(side);
            c.image(paper, frame);
            c.pop_clip();
        }
        c.fill(view_, kWash);
    } else c.fill(frame, 0xFFEDEAD7);

    const float inset = px(kGutter), width = view_.w - 2 * inset, button = px(48);
    value_width_ = px(150);
    slot_width_ = px(112);
    for (const Row& r : rows_) {
        if (r.kind != Row::Toggle && r.kind != Row::Choice && r.kind != Row::Delete && r.kind != Row::Slot && r.kind != Row::Open) continue;
        for (const std::string& v : r.values) {
            const std::u32string t = wide(v);
            const Font& f = font(kTitle, t);
            if (r.kind == Row::Slot) {
                slot_width_ = std::clamp(f.width(t, button * 0.62f / f.height(1)) + button * 0.9f, slot_width_, px(190));
                continue;
            }
            const float pad = r.kind == Row::Choice ? button * 1.82f : r.kind == Row::Delete ? px(52) : button * 0.9f;
            value_width_ = std::max(value_width_, f.width(t, button * 0.62f / f.height(1)) + pad);
        }
    }
    value_width_ = std::min(value_width_, std::min(px(300), width * 0.45f));
    if (heights_for_ != width) heights_.clear();
    heights_for_ = width;
    const bool measured = heights_.size() == rows_.size();
    content_ = px(20);
    for (size_t i = 0; i < rows_.size(); i++) {
        const Row& r = rows_[i];
        if (!measured) heights_.push_back(row_height(r, width - (r.indent ? px(kIndent) : 0)));
        content_ += heights_[i] + px(kRowGap) + (i && r.kind == Row::Heading ? px(kSectionGap) : 0);
    }
    if (reveal_ && zone_ == kRows && row_ >= 0) {
        const float y = top_of(row_);
        const float space = px(12);
        if (y - space < scroll_ || row_ <= 1) scroll_ = row_ <= 1 ? 0 : y - space;
        if (y + heights_[row_] + space > scroll_ + view_.h) scroll_ = y + heights_[row_] + space - view_.h;
    }
    reveal_ = false;
    scroll_ = std::clamp(scroll_, 0.0f, std::max(0.0f, content_ - view_.h));

    const float t = std::clamp((seconds - slide_from_) / kSlide, 0.0f, 1.0f), slide = slide_way_ * view_.w * (1 - t * t * (3 - 2 * t));
    places_.assign(rows_.size(), {});
    c.push_clip(view_);
    float y = view_.y + px(10) - scroll_;
    for (size_t i = 0; i < rows_.size(); i++) {
        const Row& r = rows_[i];
        if (i && r.kind == Row::Heading) y += px(kSectionGap);
        const float in = r.indent ? px(kIndent) : 0;
        Place& p = places_[i];
        p.all = {view_.x + inset + in + slide, y, width - in, heights_[i]};
        const float right = p.all.right() - px(16), by = p.all.cy() - button / 2;
        if (r.kind == Row::Slot) {
            p.second = {right - slot_width_, by, slot_width_, button};
            p.button = {p.second.x - px(10) - slot_width_, by, slot_width_, button};
        } else {
            const float bw = r.kind == Row::Open && r.values.empty() ? button * 1.3f : value_width_;
            p.button = {right - bw, by, bw, button};
        }
        if (p.all.bottom() > view_.y && p.all.y < view_.bottom()) draw_row(c, art, r, p, zone_ == kRows && row_ == (int)i, seconds);
        y += heights_[i] + px(kRowGap);
    }
    c.pop_clip();
    if (content_ > view_.h) {
        const float bar = px(7), long_side = view_.h - px(4);
        const Rect track{view_.right() - bar - px(2), view_.y + px(2), bar, long_side};
        upright(c, picture("scroll_track.png"), track);
        const float thumb = std::max(px(40), long_side * view_.h / content_);
        upright(c, picture("scroll_thumb.png"), {track.x, track.y + (long_side - thumb) * scroll_ / (content_ - view_.h), bar, thumb});
    }
    if (!asking_) return;
    c.fill({0, 0, w, h}, kDim);
    dialog();
}

}  // namespace ui
