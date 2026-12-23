#include "setup_art.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <utility>

#include "../android/menu_bg.h"
#include "font.h"
#include "plates.h"

namespace ui {
namespace {

namespace fs = std::filesystem;

constexpr float kPi = 3.14159265f, kFps = 60, kGap = 24, kLeast = 60, kLogoTall = 0.3f, kLogoWide = 0.6f, kRowShare = 0.4f, kSpacing = 42, kBob = 4;
constexpr float kLoop = 30, kStop = 1.6f, kStopEvery = 7.5f, kFirstStop = 3;
constexpr float kStar = 120, kStarShare = 0.34f, kStarSpeed = 65, kApart = 1.5f, kEdge = 6, kClear = 16, kLogoGap = 25;
constexpr float kPeekIn = 0.6f, kPeekHold = 2.6f, kPeek = 2 * kPeekIn + kPeekHold, kPeekEvery = 8, kPeekFirst = 2, kPeekGap = 14, kPeekScale = 1.49f, kPeekOut = 0.8f, kPeekLeastOut = 0.5f,
                kTilt = 10, kPeekLeast = 0.6f, kFigure = 180, kLow = 90;
constexpr int kStarColours = 6, kUpperRow = 22, kSmallestStar = 6, kVersion = 1;
constexpr const char* kStarNames[kStarColours] = {"PaintStar.00", "PaintStar.01", "PaintStar.02", "PaintStar.03", "PaintStar.04", "PaintStar.05"};
constexpr const char* kNeeded[] = {"button", "button_down", "button_shadow", "InfoBar", "BtnOrg.0.red", "BtnOrg.1.red", "BtnShopBack.0", "BtnShopBack.1", "BtnSort.00", "Manual.01",
                                   "lg_UI_Fld_Tab_ManualQ.00", "PaintMeterBG.000", "PaintMeterFrame.000", "PaintMeterScale", "PaintMeterSpc", "PaintMeterPenk.000",
                                   "PaintMeterPenk.001", "PaintMeterPenk.002"};

std::string lineup_key(const std::string& game) {
    std::ostringstream key;
    key << kVersion << "\n" << game << "\n";
    for (const char* f : {"UI/Title", "Character/Enemy", "Character/Npc", "Character/Boss", "Character/Player"}) {
        std::error_code e;
        const auto time = fs::last_write_time(game + "/content/Graphics/" + f, e);
        key << f << " " << (e ? 0 : (long long)time.time_since_epoch().count()) << "\n";
    }
    return key.str();
}

std::string lineup_folder(const std::string& folder) { return folder + "-lineup"; }

std::string whole(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

void mark(const fs::path& folder, const std::string& key) { std::ofstream(folder / "done", std::ios::binary) << key; }

bool read_clip(std::istringstream& words, int images, Lineup::Clip& clip) {
    std::string name;
    int loop = 0, keys = 0;
    if (!(words >> name >> clip.frames >> loop >> keys) || clip.frames < 1 || keys < 1) return false;
    clip.loop = loop == 1;
    for (int i = 0, at = 0, image = 0; i < keys; i++) {
        if (!(words >> at >> image) || image < 0 || image >= images) return false;
        clip.at.push_back(at);
        clip.images.push_back(image);
    }
    return true;
}

float half_of(const Image& logo) {
    int first = logo.w, last = 0;
    for (int y = 0; y < logo.h; y += 2)
        for (int x = 0; x < logo.w; x++)
            if (logo.pixels[((size_t)y * logo.w + x) * 4 + 3] > 128) {
                first = std::min(first, x);
                last = std::max(last, x);
            }
    return std::max((float)logo.w / 2 - (float)first, (float)last + 1 - (float)logo.w / 2) / (float)logo.w;
}

bool load_lineup(const fs::path& dir, Lineup& l) {
    std::ifstream in(dir / "lineup.txt");
    std::string line, word;
    if (!std::getline(in, line)) return false;
    std::istringstream head(line);
    if (!(head >> word >> l.glow_pad) || word != "glow") return false;
    int box[4], index = -1, images = 0, clips = 0, row = 0;
    Lineup::Figure* now = nullptr;
    const auto finish = [&] {
        if (!now) return true;
        if (!clips) return false;
        for (const Lineup::Clip* c : {&now->walk, &now->pose})
            for (int i : c->images) {
                if (now->images[i]) continue;
                ImagePtr p = load_packed((dir / ("f" + std::to_string(index) + "_" + std::to_string(i) + ".img")).string(), box);
                if (!p) return false;
                now->wide = std::max(now->wide, (float)p->w);
                now->tall = std::max(now->tall, (float)(p->h - box[1]));
                now->images[i] = std::move(p);
            }
        return true;
    };
    while (std::getline(in, line)) {
        std::istringstream words(line);
        words >> word;
        if (word == "figure") {
            if (!finish()) return false;
            int stand = 0;
            if (!(words >> row >> stand >> images) || images < 1 || images > 256) return false;
            index++;
            clips = 0;
            now = nullptr;
            if (row > 1) continue;
            now = &(row ? l.bottom : l.top).emplace_back();
            now->row = row;
            now->images.resize(images);
        } else if (word == "clip" && now && clips++ < 2 && !read_clip(words, images, clips == 1 ? now->walk : now->pose)) return false;
    }
    if (!finish()) return false;
    l.logo = load_packed((dir / "logo.img").string(), box);
    l.glow = load_packed((dir / "glow.img").string(), box);
    if (!l.logo || !l.glow || l.top.empty() || l.bottom.empty()) return false;
    l.logo_half = half_of(*l.logo);
    return true;
}

std::vector<size_t> peekers(size_t row) {
    std::vector<size_t> all;
    if (row != kUpperRow) return all;
    for (size_t i = 0; i < row; i++)
        if (i != 1 && i != 2 && i != 8 && i != 19 && i != 20) all.push_back(i);
    uint64_t seed = (153 ^ 0x5DEECE66DULL) & ((1ULL << 48) - 1);
    const auto below = [&](int n) {
        for (;;) {
            seed = (seed * 0x5DEECE66DULL + 0xB) & ((1ULL << 48) - 1);
            const int r = (int)(seed >> 17);
            if ((n & -n) == n) return (int)((n * (int64_t)r) >> 31);
            const int v = r % n;
            if ((int64_t)r - v + (n - 1) <= INT32_MAX) return v;
        }
    };
    for (int i = (int)all.size(); i > 1; i--) std::swap(all[i - 1], all[below(i)]);
    return all;
}

float stop_at(int n) { return kFirstStop + (float)n * kStopEvery; }
int last_stop(float t) { return (int)std::floor((t - kFirstStop) / kStopEvery); }

float walked(float t) {
    const int n = last_stop(t);
    return n < 0 ? t : t - (float)n * kStop - std::min(kStop, t - stop_at(n));
}

float tallest(const std::vector<Lineup::Figure>& row) {
    float t = 0;
    for (const Lineup::Figure& f : row) t = std::max(t, f.tall);
    return t;
}

float half_wide(const Lineup::Figure& f) { return (f.wide * std::cos(kTilt * kPi / 180) + f.tall * std::sin(kTilt * kPi / 180)) / 2; }

}  // namespace

int Lineup::Clip::image(float frame) const {
    const float f = loop ? std::fmod(frame, (float)frames) : std::min(frame, (float)frames);
    size_t i = 0;
    while (i + 1 < at.size() && f >= (float)at[i + 1]) i++;
    return images[i];
}

ImagePtr Lineup::Figure::shown(float frame, bool posing) const { return images[(posing && !pose.images.empty() ? pose : walk).image(frame)]; }

bool setup_file(const std::string& path) {
    if (menu_bg::setup_file(path)) return true;
    const std::vector<std::string> art = game_art_files();
    return std::find(art.begin(), art.end(), path) != art.end();
}

bool has_setup_look(const std::string& game, const std::string& folder) { return has_game_art(game, folder) && whole(fs::path(lineup_folder(folder)) / "done") == lineup_key(game); }

std::shared_ptr<const SetupLook> load_setup_look(const std::string& game, const std::string& folder) {
    auto look = std::make_shared<SetupLook>();
    look->art = load_game_art(game, folder, false);
    for (const char* name : kNeeded)
        if (!look->art->get(name)) return nullptr;
    if (!look->art->space) return nullptr;
    const fs::path dir = lineup_folder(folder);
    const std::string key = lineup_key(game);
    std::error_code e;
    if (whole(dir / "done") != key) {
        fs::remove_all(dir, e);
        fs::create_directories(dir, e);
        if (!menu_bg::build_lineup(game, dir.string())) return nullptr;
        mark(dir, key);
    }
    if (!load_lineup(dir, look->lineup)) return nullptr;
    look->peekers = peekers(look->lineup.top.size());
    return look;
}

void keep_setup_look(const std::string& from, const std::string& game, const std::string& folder) {
    keep_game_art(from, game, folder);
    const fs::path dir = lineup_folder(folder);
    std::string key = whole(dir / "done");
    if (key.starts_with(std::to_string(kVersion) + "\n" + from + "\n")) mark(dir, lineup_key(game));
}

std::vector<std::string> setup_look_folders(const std::string& folder) { return {folder, lineup_folder(folder)}; }

void SetupScene::place(float w, float h, Rect icon_left, Rect icon_right, const SetupLook& look, float card_tall, float card_wide) {
    const std::vector<float> now = {w, h, icon_left.w, icon_right.w, card_tall, card_wide, (float)look.lineup.logo->id};
    if (now == placed_) return;
    placed_ = now;
    w_ = w;
    h_ = h;
    const float side = std::min(w, h), row_tall = tallest(look.lineup.bottom), shape = (float)look.lineup.logo->w / (float)look.lineup.logo->h;
    k_ = std::min(side, 1.5f * w) / 1080;
    const float gap = kGap * k_, least = kLeast * k_, spare = std::max(0.0f, h - card_tall - 4 * gap);
    float row = std::min(row_tall * k_, kRowShare * spare);
    if (row < least) row = 0;
    row_scale_ = row / row_tall;
    float logo = std::min(kLogoTall * side, spare - row);
    if (logo < least) logo = 0;
    const float slack = std::max(0.0f, h - card_tall - row - logo - (logo > 0 ? 3 : 2) * gap - (row > 0 ? gap : 0)) / 3;
    logo_mid_ = gap + slack + logo / 2;
    card_top_ = std::clamp(gap + slack + (logo > 0 ? logo + gap + slack : slack / 2), 0.0f, std::max(0.0f, h - card_tall));
    logo_wide_ = std::min(kLogoWide * w, logo * shape);

    slots_.clear();
    float x = 0;
    for (const Lineup::Figure& f : look.lineup.bottom) {
        slots_.push_back(x + f.wide * row_scale_ / 2);
        x += (f.wide + kSpacing) * row_scale_;
    }
    slots_.push_back(x);

    const Rect card{(w - card_wide) / 2, card_top_, card_wide, card_tall};
    std::vector<Rect> taken[2], both;
    if (icon_left.w > 0) taken[0].push_back(icon_left), taken[1].push_back({w - icon_left.right(), icon_left.y, icon_left.w, icon_left.h});
    if (icon_right.w > 0) taken[0].push_back(icon_right), taken[1].push_back({w - icon_right.right(), icon_right.y, icon_right.w, icon_right.h});
    both = taken[0];
    both.insert(both.end(), taken[1].begin(), taken[1].end());
    const float row_top = row_scale_ > 0 ? h - gap - row_tall * row_scale_ : h;
    reach_ = w / 2 - logo_wide_ * look.lineup.logo_half * 1.01f - kLogoGap * k_;
    const float size = std::min(kStar * k_, kStarShare * reach_);
    Path same;
    star_size_ = size;
    for (int part = 10; part >= kSmallestStar && same.points.empty(); part--) {
        same = path(size * (float)part / 10, card.y, both);
        if (!same.points.empty()) star_size_ = size * (float)part / 10;
    }
    star_gap_ = std::max(1.0f, kApart * star_size_);
    for (int s = 0; s < 2; s++) {
        path_[s] = same.points.empty() ? path(star_size_, card.y, taken[s]) : same;
        spot_[s] = spot(card, row_top, taken[s]);
    }
}

SetupScene::Path SetupScene::path(float size, float low, const std::vector<Rect>& taken) const {
    constexpr int kSteps = 96;
    const float r = size / 2, m = r + kEdge * k_, x = reach_ - r - kEdge * k_, y = low - r - kClear * k_;
    if (x < size || y < size || size <= 0) return {};
    for (int bend = 9; bend <= 20; bend++) {
        const float cx = std::min(1.0f, (float)bend / 20) * x, cy = (float)bend / 40 * y;
        Path p;
        bool clear = true;
        for (int i = 0; i <= kSteps && clear; i++) {
            const float t = (float)i / kSteps, u = 1 - t, px = u * u * -m + 2 * u * t * cx + t * t * x, py = u * u * y + 2 * u * t * cy + t * t * -m;
            p.along.push_back(i ? p.along.back() + std::hypot(px - p.points.back().first, py - p.points.back().second) : 0);
            p.points.push_back({px, py});
            if (px < -r || py < -r) continue;
            for (const Rect& b : taken)
                clear &= std::hypot(std::max({0.0f, b.x - px, px - b.right()}), std::max({0.0f, b.y - py, py - b.bottom()})) > r + kClear * k_;
        }
        if (clear) return p;
    }
    return {};
}

SetupScene::Spot SetupScene::spot(Rect card, float row_top, const std::vector<Rect>& taken) const {
    const float gap = kPeekGap * k_;
    const auto spare = [&](float wide, float from, float to) {
        std::vector<float> tops = {from};
        for (const Rect& b : taken)
            if (b.x < wide + gap) tops.push_back(std::max(from, b.bottom() + gap));
        Spot best;
        for (float top : tops) {
            float low = to;
            for (const Rect& b : taken)
                if (b.x < wide + gap && b.bottom() + gap > top) low = std::min(low, b.y - gap);
            if (low - top > (best.tall > 0 ? best.tall : kLow * k_)) best = {(top + low) / 2, wide, low - top};
        }
        return best;
    };
    const auto size = [&](const Spot& s) { return std::min({kFigure * k_, s.tall, s.wide / kPeekOut}); };
    const Spot beside = spare(card.x - gap, card.y, row_top - gap), below = spare(w_ / 3, card.bottom() + gap, row_top - gap);
    return size(below) > size(beside) ? below : beside;
}

float SetupScene::peek_scale(const Spot& s, const Lineup::Figure& f) const {
    if (s.tall <= 0) return 0;
    const float cs = std::cos(kTilt * kPi / 180), sn = std::sin(kTilt * kPi / 180);
    const float k = std::min({kPeekScale * k_, s.tall / (f.tall * cs + f.wide * sn), s.wide / (2 * kPeekLeastOut * half_wide(f))});
    return k < kPeekLeast * k_ ? 0 : k;
}

void SetupScene::star(Canvas& c, const SetupLook& look, int side, int i, float along, float t) const {
    const Path& p = path_[side];
    if (p.points.empty() || along < 0 || along >= p.along.back()) return;
    const size_t n = std::upper_bound(p.along.begin(), p.along.end(), along) - p.along.begin();
    const float f = (along - p.along[n - 1]) / std::max(0.001f, p.along[n] - p.along[n - 1]);
    const float x = p.points[n - 1].first + (p.points[n].first - p.points[n - 1].first) * f, y = p.points[n - 1].second + (p.points[n].second - p.points[n - 1].second) * f;
    c.turned(look.art->get(kStarNames[i]), side ? w_ - x : x, y, star_size_, star_size_, (side ? -8.0f : 8.0f) * std::sin(t * 2 * kPi / 4 + (float)i * 0.7f), false);
}

void SetupScene::peek(Canvas& c, const SetupLook& look, float t) const {
    const int n = (int)(t / kPeekEvery), count = (int)look.peekers.size();
    const float into = t - (float)n * kPeekEvery - kPeekFirst;
    if (into < 0 || into >= kPeek || !count) return;
    const Lineup::Figure* who = nullptr;
    int side = n % 2 ? 0 : 1;
    for (int turn = 0; turn < 2 && !who; turn++) {
        if (turn) side = 1 - side;
        for (int i = 0; i < count && !who; i++) {
            const Lineup::Figure& f = look.lineup.top[look.peekers[(size_t)((int64_t)n * 5 + i) % count]];
            if (peek_scale(spot_[side], f) > 0) who = &f;
        }
    }
    if (!who) return;
    const float s = peek_scale(spot_[side], *who), half = half_wide(*who) * s, rest = std::min(2 * kPeekOut * half, spot_[side].wide);
    const float a = std::min(1.0f, std::min(into, kPeek - into) / kPeekIn), x = rest * a * a * (3 - 2 * a) - half, lean = (side ? -kTilt : kTilt) * kPi / 180;
    const ImagePtr i = who->shown(std::max(0.0f, into - kPeekIn) * kFps, true);
    const float down = who->tall * s / 2 - i->h * s / 2;
    c.turned(i, (side ? w_ - x : x) - down * std::sin(lean), spot_[side].mid + down * std::cos(lean), i->w * s, i->h * s, side ? -kTilt : kTilt, side == 0);
}

void SetupScene::draw(Canvas& c, const SetupLook& look, float t) {
    look.art->draw_space(c, t);
    float longest = 0;
    for (const Path& p : path_) longest = std::max(longest, p.along.empty() ? 0 : p.along.back());
    const float moved = t * kStarSpeed * k_;
    if (longest > 0)
        for (int i = (int)std::ceil((moved - longest) / star_gap_); (float)i * star_gap_ < moved; i++)
            for (int s = 0; s < 2; s++) star(c, look, s, ((i % kStarColours) + kStarColours) % kStarColours, moved - (float)i * star_gap_, t);
    peek(c, look, t);
    if (logo_wide_ > 0) {
        const Lineup& l = look.lineup;
        const float lw = logo_wide_ * (1 + 0.01f * std::sin(t * 2 * kPi / 11)), lh = lw * (float)l.logo->h / (float)l.logo->w;
        const float y = logo_mid_ + kBob * k_ * std::sin(t * 2 * kPi / 7), pad = l.glow_pad * lw / (float)l.logo->w;
        const Rect at{w_ / 2 - lw / 2, y - lh / 2, lw, lh};
        c.image(l.glow, at.inset(-pad, -pad));
        c.image(l.logo, at);
    }
    if (row_scale_ <= 0) return;
    const float len = slots_.back(), walk = walked(t), moved_row = len / (kLoop - kLoop / kStopEvery * kStop) * walk, feet = h_ - kGap * k_;
    const int n = last_stop(t);
    const bool stopped = n >= 0 && t - stop_at(n) < kStop;
    for (size_t i = 0; i < look.lineup.bottom.size(); i++) {
        const Lineup::Figure& f = look.lineup.bottom[i];
        const float half = f.wide * row_scale_ / 2;
        float x = std::fmod(slots_[i] + moved_row, len) + w_ / 2 - len / 2;
        x -= len * std::ceil((x + half) / len);
        const bool posing = stopped && !f.pose.images.empty();
        const ImagePtr p = f.shown(posing ? (t - stop_at(n)) * kFps : walk * kFps + (float)i * 13, posing);
        const float pw = p->w * row_scale_, ph = p->h * row_scale_;
        for (; x - half < w_; x += len)
            if (x + half > 0) c.turned(p, x, feet - ph / 2, pw, ph, 0, true);
    }
}

void draw_meter(Canvas& c, const GameArt& art, Rect to, float level) {
    constexpr int kTubes = 3;
    constexpr float kLong = 120, kWide = 32, kBetween = 1, kPad = 6, kIn = 2;
    static constexpr const char* kPaints[kTubes] = {"PaintMeterPenk.000", "PaintMeterPenk.002", "PaintMeterPenk.001"};
    const float s = to.w / kMeterWide;
    for (int i = 0; i < kTubes; i++) {
        const float x = to.x + (float)i * (kLong + kBetween) * s, cy = to.y + (kPad + kWide / 2) * s;
        const auto tube = [&](const char* name, Color tint) { c.turned(art.get(name), x + kLong / 2 * s, cy, kWide * s, kLong * s, 90, false, tint); };
        tube("PaintMeterBG.000", kWhite);
        if (const float share = std::clamp(level * kTubes - (float)i, 0.0f, 1.0f); share > 0) {
            const float long_side = share * (kLong - 2 * kIn);
            c.turned(art.get(kPaints[i]), x + (kIn + long_side / 2) * s, cy, (kWide - 2 * kIn) * s, long_side * s, 90, false);
        }
        tube("PaintMeterSpc", 0x33FFFFFF);
        tube("PaintMeterScale", kWhite);
        tube("PaintMeterFrame.000", kWhite);
    }
}

}  // namespace ui
