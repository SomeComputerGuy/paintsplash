#include "dialog.h"

#include <algorithm>
#include <cmath>

#include "assets.h"
#include "texts.h"

namespace ui {
namespace {

constexpr Color kInk = 0xFF2B2E24, kPlainInk = 0xFF2E3D47, kDark = 0xFF1E1923, kGreenEdge = 0xFF2F7A22;
constexpr float kSp = 0.85f, kFrame = 52 / 1.5375f, kWidest = 760, kLeast = 420, kSide = 64, kAway = 8, kTop = 28, kShare = 0.55f, kSpread = 1.1f;
constexpr float kTitle56 = 56, kUnderTitle = 14, kOverButtons = 18, kButton = 56, kLeastButton = 44, kArtButton = 52, kGap = 16, kLeastWide = 130;
constexpr float kWellX = 14, kWellY = 10, kReaderTall = 140, kReaderGap = 16, kReaderEms = 14, kLeastLines = 4, kField = 38, kFieldText = 24, kBox = 468 / 1080.0f;
constexpr float kToggle = 54, kToggleGap = 8, kToggleLeft = 18, kToggleRight = 14, kSwitch = 92, kSwitchTall = 38, kOff = 0.4f, kGlide = 0.06f;

int primary(const Dialog& q) {
    for (size_t i = 0; i < q.buttons.size(); i++)
        if (q.buttons[i].look == Button::Main) return (int)i;
    return (int)q.buttons.size() - 1;
}

bool has(const Dialog& q, Button::Look look) {
    return std::any_of(q.buttons.begin(), q.buttons.end(), [&](const Button& b) { return b.look == look; });
}

void entry(Canvas& c, const Dialog::Field& field, Rect to, float size, float d) {
    constexpr Color kWood = 0xFF8B5A2B, kPaper = 0xFFFFFBF0;
    c.round(to, 8 * d, kWood);
    const Rect in = to.inset(3 * d, 3 * d), room = in.inset(11 * d, 0);
    c.round(in, 5 * d, kPaper);
    const std::u32string before = wide(field.before), composing = wide(field.composing), after = wide(field.after);
    const Font& f = font(kPlain, before + composing + after);
    const float w0 = f.width(before, size), w1 = f.width(composing, size), all = w0 + w1 + f.width(after, size);
    const float x = room.x - std::clamp(w0 + w1 - room.w * 0.8f, 0.0f, std::max(0.0f, all + 2 * d - room.w)), y = to.cy() - f.height(size) / 2;
    c.push_clip(room.inset(-2 * d, 0));
    f.draw(c, before, x, y, size, kPlainInk, kPlainInk, 0);
    f.draw(c, composing, x + w0, y, size, kPlainInk, kPlainInk, 0);
    if (w1 > 0) c.fill({x + w0, y + f.height(size), w1, 1.5f * d}, kWood);
    f.draw(c, after, x + w0 + w1, y, size, kPlainInk, kPlainInk, 0);
    c.fill({x + w0 + w1, y, 2 * d, f.height(size)}, kWood);
    c.pop_clip();
}

void green_plate(Canvas& c, Rect b, float d) {
    const float s = 10 * d, e = 1.5f * d;
    c.polygon({{b.x + s - e, b.y - e}, {b.right() + 2 * e, b.y - e}, {b.right() - s + e, b.bottom() + e}, {b.x - 2 * e, b.bottom() + e}}, 0xCCFFFFFF);
    const Rect in = b.inset(e, e);
    constexpr int kSteps = 16;
    for (int i = 0; i < kSteps; i++) {
        const float t0 = (float)i / kSteps, t1 = (float)(i + 1) / kSteps;
        Color mix = 0xFF;
        for (int shift = 16; shift >= 0; shift -= 8) mix = mix << 8 | (Color)std::lround((0xB4EA86 >> shift & 255) * (1 - t0) + (0x5DBA42 >> shift & 255) * t0);
        const auto left = [&](float t) { return in.x + s * (1 - t); };
        const auto right = [&](float t) { return in.right() - s * t; };
        const float y0 = in.y + in.h * t0, y1 = in.y + in.h * t1;
        c.polygon({{left(t0), y0}, {right(t0), y0}, {right(t1), y1}, {left(t1), y1}}, mix);
    }
}

void ring(Canvas& c, Rect r, float radius, float wide, Color color) {
    constexpr int kSteps = 8;
    std::vector<std::pair<float, float>> out, in;
    for (int corner = 0; corner < 4; corner++) {
        const float x = corner == 0 || corner == 3 ? r.right() - radius : r.x + radius, y = corner < 2 ? r.bottom() - radius : r.y + radius;
        for (int i = 0; i <= kSteps; i++) {
            const float a = ((float)corner + (float)i / kSteps) * 1.5707963f;
            out.push_back({x + radius * std::cos(a), y + radius * std::sin(a)});
            in.push_back({x + (radius - wide) * std::cos(a), y + (radius - wide) * std::sin(a)});
        }
    }
    for (size_t i = 0, n = out.size(); i < n; i++) c.polygon({out[i], out[(i + 1) % n], in[(i + 1) % n], in[i]}, color);
}

const ImagePtr& reading(const GameArt& art, float seconds) {
    static constexpr int kKeys[] = {0, 0, 16, 1, 66, 0, 82, 2, 88, 0, 94, 2, 100, 0, 116, 1, 166, 0, 182, 2, 188, 0, 194, 2, 200};
    static const ImagePtr none;
    const int t = (int)(seconds * 60) % kKeys[std::size(kKeys) - 1];
    int k = 0;
    while (kKeys[k + 2] <= t) k += 2;
    const auto it = art.pictures.find("Pera_Albedo.004" + std::to_string(4 + kKeys[k + 1]));
    return it == art.pictures.end() ? none : it->second;
}

}  // namespace

int Dialog::focus() const {
    if (!toggles.empty()) return (int)buttons.size();
    if (first >= 0 || buttons.empty()) return first;
    const int best = primary(*this);
    if (buttons[best].look != Button::Red) return best;
    for (size_t i = 0; i < buttons.size(); i++)
        if (buttons[i].look != Button::Red) return (int)i;
    return best;
}

bool Dialog::flip(int target) {
    const int i = target - (int)buttons.size();
    if (i < 0 || i >= (int)toggles.size()) return false;
    toggles[i].on = !toggles[i].on;
    toggles[i].set(toggles[i].on);
    return true;
}

void DialogView::open(const Dialog& q) {
    wide_ = scroll_ = 0;
    from_ = -1;
    glides_ = false;
    pressed = -1;
    focus = q.focus();
    at_.clear();
}

bool DialogView::scroll(float lines) {
    const float was = scroll_;
    glides_ = false;
    scroll_ = std::clamp(scroll_ + lines * words_.line, 0.0f, most_);
    return scroll_ != was;
}

void DialogView::measure(const std::string& text, Face face, float size, float spread) {
    const std::u32string t = wide(text);
    const Font& f = font(face, t);
    if (words_.text == text && words_.size == size && words_.font == &f) return;
    words_ = {.text = text, .font = &f, .size = size, .line = f.height(size) * spread};
    for (size_t from = 0; from <= t.size();) {
        const size_t end = std::min(t.find(U'\n', from), t.size());
        words_.widest = std::max(words_.widest, f.width(t.substr(from, end - from), size));
        from = end + 1;
    }
}

void DialogView::wrap_to(float room) {
    if (words_.room == room || !words_.font) return;
    words_.room = room;
    words_.lines = words_.text.empty() ? std::vector<std::u32string>() : wrap(*words_.font, wide(words_.text), words_.size, room);
}

void DialogView::words(Canvas& c, Rect in, float top, bool centre) const {
    const Font& f = *words_.font;
    for (size_t i = std::max(0.0f, (in.y - top) / words_.line); i < words_.lines.size(); i++) {
        const float y = top + (float)i * words_.line;
        if (y > in.bottom()) break;
        const std::u32string& s = words_.lines[i];
        const float x = in.x + (centre ? (in.w - f.width(s, words_.size)) / 2 : 0);
        f.draw(c, s, x, y + (words_.line - f.height(words_.size)) / 2, words_.size, centre ? kInk : kPlainInk, centre ? kInk : kPlainInk, 0);
    }
}

void DialogView::toggle(Canvas& c, const Dialog::Toggle& t, const GameArt* art, Rect to, bool focused, bool down) const {
    constexpr Color kGlow = 0xFFFFF4AE, kEdge = 0xFFF2D21C;
    c.round(to, 14 * d_, focused ? kGlow : 0x1F000000);
    if (focused) ring(c, to, 14 * d_, 3 * d_, kEdge);
    const Rect button{to.right() - (kToggleRight + kSwitch) * d_, to.cy() - kSwitchTall / 2 * d_, kSwitch * d_, kSwitchTall * d_};
    const std::u32string label = wide(t.label);
    const Font& f = font(kPlain, label);
    const float x = to.x + kToggleLeft * d_, room = button.x - x - 6 * d_, size = std::min(17 * kSp * d_, 17 * kSp * d_ * room / std::max(1.0f, f.width(label, 17 * kSp * d_)));
    f.draw(c, label, x, to.cy() - f.height(size) / 2, size, kPlainInk, kPlainInk, 0);
    const Button b{ui::text(t.on ? "opt_on" : "opt_off")};
    if (art) game_button(c, *art, b, false, button, button.h * 0.62f, focused, down);
    else art_button(c, b, button, 15 * kSp * d_, d_, focused, down);
}

void DialogView::draw(Canvas& c, const Dialog& q, const GameArt* art, float d, float seconds, float text_scale, Rect within) {
    d_ = d;
    if (from_ < 0) from_ = seconds;
    const bool boxed = q.within && within.w > 0, game = !boxed && can_draw_dialogs(art), bare = q.text.empty() && !q.art && !q.field && q.toggles.empty(), well = game && (q.art || q.field || q.small);
    const float sp = d * kSp;
    const NinePatch box = nine_patch("setup_box.9.png");
    float left = (kFrame + 20) * d, right = left, top = (kFrame + 12) * d, bottom = (kFrame + 14) * d;
    if (boxed && box.image) {
        const float k = kBox * d;
        left = box.content.x * k + 6 * d;
        right = (box.image->w - box.content.right()) * k + 6 * d;
        top = box.content.y * k + 2 * d;
        bottom = (box.image->h - box.content.bottom()) * k + 4 * d;
    }
    const float most = boxed ? within.w : std::min(c.width() - kSide * d, kWidest * d), room = most - left - right, bar = 12 * d;
    const float well_x = well ? kWellX * d : 0, well_y = well ? kWellY * d : 0;
    measure(q.text, game && !q.small ? kText : kPlain, (q.small ? 13 : game ? 19 : 17) * sp * text_scale, game && !q.small ? 1 : kSpread);

    const std::u32string title = wide(q.title);
    const Font& head = font(game ? kTitle : kPlain, title);
    const float title_cell = game ? kTitle56 * d * 0.5f : head.height(22 * sp);
    const float title_text = title.empty() ? 0 : head.width(title, title_cell / head.height(1));
    float title_wide = title.empty() ? 0 : title_text + (game ? 88 : 50) * d;
    if (game && title_wide > room) title_wide = std::min(room, title_text + 40 * d);
    title_wide = std::min(title_wide, room);
    const float title_tall = title.empty() ? 0 : game ? kTitle56 * d : title_cell + 18 * d;

    const int n = (int)q.buttons.size();
    float tall = (game ? kButton : kArtButton) * d;
    const bool cancels = has(q, Button::Cancel);
    std::vector<float> texts(n), pads(n);
    const auto size_buttons = [&] {
        for (int i = 0; i < n; i++) {
            const Button& b = q.buttons[i];
            const ImagePtr p = b.picture ? picture(b.picture) : nullptr;
            const std::u32string t = wide(b.text);
            const Font& f = font(game ? kTitle : kPlain, t);
            texts[i] = p ? 0 : f.width(t, game ? tall * 0.62f / f.height(1) : 17 * sp) + 2;
            pads[i] = p ? tall * (float)p->w / (float)p->h : tall * (game ? 1.2f : 0.6f);
        }
    };
    size_buttons();
    ButtonGrid grid;
    float gap = game ? kGap * d : 12 * d, buttons_wide = 0, over_buttons = n ? kOverButtons * d : 0;
    std::vector<float> natural(n);
    for (int i = 0; i < n; i++) natural[i] = texts[i] > 0 ? std::max(kLeastWide * d, texts[i] + pads[i]) : pads[i];
    if (game && n) {
        const float widest = std::min(*std::max_element(natural.begin(), natural.end()), room);
        int per = std::clamp((int)((room + gap + 0.5f) / (widest + gap)), 1, n);
        const int rows = (n + per - 1) / per;
        per = (n + rows - 1) / rows;
        for (int i = 0; i < n; i++) {
            const int row = i / per, here = std::min(per, n - row * per);
            float all = gap * (float)(here - 1), before = 0;
            for (int k = row * per; k < row * per + here; k++) {
                const float w = texts[k] > 0 ? widest : pads[k];
                all += w;
                if (k < i) before += w + gap;
            }
            grid.at.push_back({before - all / 2, (float)row * (tall + gap / 2), texts[i] > 0 ? widest : pads[i], tall});
            buttons_wide = std::max(buttons_wide, all);
        }
        grid.height = (float)rows * (tall + gap / 2) - gap / 2;
    } else if (n) {
        float all = gap * (float)(n - 1);
        for (float w : natural) all += w;
        const int per = all <= room ? n : std::min(n, 2);
        grid = button_grid(texts, pads, per, std::min(all, room), tall, gap);
        if (all <= room) {
            float x = 0;
            for (int i = 0; i < n; i++) {
                grid.at[i] = {x, 0, natural[i], tall};
                x += natural[i] + gap;
            }
            grid.scale = 1;
        }
        buttons_wide = std::min(all, room);
    }

    const int m = (int)q.toggles.size();
    const bool all_off = m && std::none_of(q.toggles.begin(), q.toggles.end(), [](const Dialog::Toggle& t) { return t.on; });
    float toggles_wide = 0;
    for (const Dialog::Toggle& t : q.toggles) {
        const std::u32string label = wide(t.label);
        toggles_wide = std::max(toggles_wide, font(kPlain, label).width(label, 17 * sp) + (kToggleLeft + 6 + kSwitch + kToggleRight) * d);
    }
    const float extra = (q.art ? q.art_height * d + (q.text.empty() ? 0 : 8 * d) : 0) + (q.field ? kField * d + 14 * d : 0);
    const float want = std::max({words_.widest + 1, title_wide, buttons_wide, toggles_wide}) + 2 * well_x;
    float width = boxed ? most : bare ? std::min(most, want + left + right) : std::clamp(want + left + right, std::min(most, kLeast * d), most);
    if (!q.art && !q.field && !boxed) {
        wide_ = std::max(wide_, width / d);
        width = std::min(wide_ * d, most);
    }
    const float full = boxed ? within.h : c.height() - 2 * kAway * d, cap = c.height() * kShare;
    float inner = width - left - right - 2 * well_x;
    wrap_to(inner);
    bool beside = !game && !q.title.empty() && !q.text.empty() && !extra && !m && room - title_wide - 20 * d > 0;
    if (beside) {
        wrap_to(room - title_wide - 20 * d);
        beside = words_.lines.size() <= 2;
        if (!beside) wrap_to(inner);
        else if (!boxed) width = std::clamp(title_wide + 20 * d + words_.widest + 1 + left + right, std::min(most, kLeast * d), most);
    }

    const float head_tall = title.empty() ? 0 : beside ? std::max(title_tall, words_.height()) : title_tall + kUnderTitle * d;
    const auto fixed = [&] { return top + bottom + head_tall + (float)m * (kToggle + kToggleGap) * d + over_buttons + grid.height; };
    const auto body = [&] { return beside ? 0 : words_.height() + extra + 2 * well_y; };
    const auto seen = [&] { return std::max(0.0f, std::min({body(), cap, full - fixed()})); };

    const ImagePtr reader = q.reader && game ? reading(*art, seconds - from_) : nullptr;
    float reader_wide = 0, reader_tall = 0;
    if (reader) {
        reader_tall = std::min((float)reader->h, kReaderTall * d);
        reader_wide = reader_tall * (float)reader->w / (float)reader->h;
        const float with = std::min(most, width + reader_wide + kReaderGap * d), words = with - left - right - reader_wide - kReaderGap * d;
        wrap_to(words);
        if (words >= kReaderEms * words_.size && words_.height() <= std::min(cap, full - fixed()) && reader_tall <= std::max(words_.height(), full - fixed())) {
            width = with;
            inner = words;
        } else {
            reader_wide = 0;
            wrap_to(inner);
        }
    }
    if (game && n && !bare && seen() < std::min(body(), kLeastLines * words_.line)) {
        width = most;
        inner = width - left - right - 2 * well_x - (reader_wide > 0 ? reader_wide + kReaderGap * d : 0);
        wrap_to(inner);
        gap = 10 * d;
        for (float h = kButton; h >= kLeastButton; h -= 4) {
            tall = h * d;
            size_buttons();
            grid = button_grid(texts, pads, 3, room, tall, gap);
            if (seen() >= body()) break;
        }
        for (Rect& r : grid.at) r.x -= room / 2;
    }
    float shown = seen();
    const bool scrolls = shown < body() - 0.5f;
    if (scrolls) {
        wrap_to(inner - bar);
        shown = seen();
    }
    most_ = std::max(0.0f, body() - shown);
    if (glides_) scroll_ = most_ - (most_ - scroll_) * std::exp(-std::max(0.0f, seconds - seconds_) / kGlide);
    seconds_ = seconds;
    scroll_ = std::clamp(scroll_, 0.0f, most_);
    const float block = reader_wide > 0 ? std::max(shown, reader_tall) : shown, height = fixed() + block;

    const float x0 = boxed ? within.x : (c.width() - width) / 2;
    const float y0 = boxed ? within.y + (within.h - height) / 2 : q.top ? std::min(kTop * d, std::max(kAway * d, c.height() - height - kAway * d)) : (c.height() - height) / 2;
    const Rect card{x0, y0, width, height};
    if (boxed) c.nine(box, card, kBox * d);
    else paper_.draw(c, card, d);
    const Rect in{card.x + left, card.y + top, width - left - right, height - top - bottom};
    float y = in.y;
    if (!title.empty()) {
        const Rect plate{game || bare ? in.cx() - title_wide / 2 : in.x, y + (beside ? (head_tall - title_tall) / 2 : 0), title_wide, title_tall};
        if (game) {
            capped(c, art->get("InfoBar"), plate, 0xFF16295A);
            centred(c, title, kTitle, plate.inset(20 * d, 0), title_cell, kWhite, kDark);
        } else {
            green_plate(c, {plate.x, plate.y, plate.w, plate.h - 4 * d}, d);
            centred(c, title, kPlain, {plate.x + 24 * d, plate.y, plate.w - 50 * d, plate.h - 4 * d}, title_cell, kWhite, kGreenEdge);
        }
        if (beside) words(c, {plate.right() + 20 * d, y, in.right() - plate.right() - 20 * d, head_tall}, y + (head_tall - words_.height()) / 2, false);
        y += head_tall;
    }
    if (!beside && block > 0) {
        const Rect view{in.x, y + (block - shown) / 2, in.w - (reader_wide > 0 ? reader_wide + kReaderGap * d : 0), shown};
        if (well) {
            c.round(view, 10 * d, 0x14000000);
            ring(c, view, 10 * d, 1.5f * d, 0x33000000);
        }
        const Rect text_in{view.x + well_x, view.y, view.w - 2 * well_x - (scrolls ? bar : 0), view.h};
        const float from = view.y + well_y - scroll_;
        c.push_clip(view.inset(0, well_y / 2));
        words(c, text_in, from, game && !q.small);
        float under = from + words_.height();
        if (q.field) {
            field_ = {text_in.x, under + 14 * d, text_in.w, kField * d};
            entry(c, *q.field, field_, kFieldText * sp * 0.9f, d);
            under = field_.bottom();
        }
        if (q.art) q.art(c, {text_in.x, under + (q.text.empty() ? 0 : 8 * d), text_in.w, q.art_height * d});
        c.pop_clip();
        if (scrolls) scroll_bar(c, view, body(), scroll_, d);
        if (reader_wide > 0) c.image(reader, {in.right() - reader_wide, y + block - reader_tall, reader_wide, reader_tall});
    }
    y += block;
    at_.assign(n + m, {});
    for (int i = 0; i < m; i++) {
        at_[n + i] = {in.x, y + kToggleGap * d, in.w, kToggle * d};
        toggle(c, q.toggles[i], game ? art : nullptr, at_[n + i], n + i == focus, n + i == focus && n + i == pressed);
        y += (kToggle + kToggleGap) * d;
    }
    y += over_buttons;
    for (int i = 0; i < n; i++) {
        const Button& b = q.buttons[i];
        const bool chosen = i == focus, down = chosen && i == pressed;
        Rect at = grid.at[i];
        at.x += game ? in.cx() : bare ? in.cx() - buttons_wide / 2 : in.right() - buttons_wide;
        at.y += y;
        const bool off = all_off && i == n - 1;
        if (!off) at_[i] = at;
        if (game) game_button(c, *art, b, b.look == Button::Cancel || (b.look == Button::Close && !cancels), at, tall * 0.62f * grid.scale, chosen, down, off ? kOff : 1);
        else {
            Button plain = b;
            if (i == primary(q) && b.look != Button::Red) plain.look = Button::Main;
            art_button(c, plain, at, 17 * sp * grid.scale, d, chosen, down, off ? kOff : 1);
        }
    }
}

}  // namespace ui
