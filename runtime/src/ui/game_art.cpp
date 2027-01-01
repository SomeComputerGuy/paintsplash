#include "game_art.h"

#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "../android/menu_bg.h"
#include "../android/ui_icons.h"

namespace ui {
namespace {

namespace fs = std::filesystem;

constexpr int kVersion = 4, kPeekerVersion = 1, kPeekerRow = 5, kCast = 5, kMaxSide = 4096;
constexpr float kHold = 1.5f, kFade = 0.5f, kFps = 60;
constexpr const char* kStars[] = {"Red", "Orange", "Yellow", "Green", "Blue", "Violet"};
constexpr const char* kFonts[] = {"mario", "pop", "popL", "popO", "jp"};

const std::vector<ui_icons::Request>& wanted() {
    static const std::vector<ui_icons::Request> all = {
        {"Graphics/UI/Fld/TabItem", "Item.00"}, {"Graphics/UI/Fld/TabItem", "Item.03"}, {"Graphics/UI/Fld/TabPanel", "Panel.00"},
        {"Graphics/UI/Fld/TabPanel", "Panel.03"}, {"Graphics/UI/Fld/TabStatus", "Status.00"}, {"Graphics/UI/Fld/TabStatus", "Status.03"},
        {"Graphics/UI/Cmn/SelectCur", "Cur_LT"}, {"Graphics/UI/Cmn/SelectCur", "Cur_RT"}, {"Graphics/UI/Cmn/SelectCur", "Cur_LB"},
        {"Graphics/UI/Cmn/SelectCur", "Cur_RB"}, {"Graphics/UI/Fld/BtnOrg", "BtnOrg.0"}, {"Graphics/UI/Fld/BtnOrg", "BtnOrg.1"},
        {"Graphics/UI/Town/BtnShopBack", "BtnShopBack.0"}, {"Graphics/UI/Town/BtnShopBack", "BtnShopBack.1"}, {"Graphics/UI/Cmn/InfoBar", "InfoBar"},
        {"Graphics/UI/Fld/TabManual", "Manual.01"}, {"Graphics/UI/Fld/TabManual", "lg_UI_Fld_Tab_ManualQ.00"}, {"Graphics/UI/Fld/TabManual", "Manual.02"},
        {"Graphics/UI/Town/ThmbSnd", "ThmbSnd.02"}, {"Graphics/UI/Town/ThmbSnd", "ThmbSnd.07"}, {"Graphics/UI/Fld/BtnSort", "BtnSort.00"},
        {"Graphics/UI/Cmn/PaintMeter", "PaintMeterBG.000"}, {"Graphics/UI/Cmn/PaintMeter", "PaintMeterFrame.000"}, {"Graphics/UI/Cmn/PaintMeter", "PaintMeterScale"},
        {"Graphics/UI/Cmn/PaintMeter", "PaintMeterSpc"}, {"Graphics/UI/Cmn/PaintMeter", "PaintMeterPenk.000"}, {"Graphics/UI/Cmn/PaintMeter", "PaintMeterPenk.001"},
        {"Graphics/UI/Cmn/PaintMeter", "PaintMeterPenk.002"}, {"Graphics/UI/Fld/StatusPaintStar", "PaintStar.00"}, {"Graphics/UI/Fld/StatusPaintStar", "PaintStar.01"},
        {"Graphics/UI/Fld/StatusPaintStar", "PaintStar.02"}, {"Graphics/UI/Fld/StatusPaintStar", "PaintStar.03"}, {"Graphics/UI/Fld/StatusPaintStar", "PaintStar.04"},
        {"Graphics/UI/Fld/StatusPaintStar", "PaintStar.05"}, {"Graphics/Character/Npc/PCH.Default", "Pera_Albedo.0044"},
        {"Graphics/Character/Npc/PCH.Default", "Pera_Albedo.0045"}, {"Graphics/Character/Npc/PCH.Default", "Pera_Albedo.0046"}};
    return all;
}

std::string peeker_key(const std::string& game) {
    std::ostringstream key;
    key << kPeekerVersion << "\n" << game << "\n";
    for (const char* f : {"UI/Bg", "UI/Title", "UI/Fld", "UI/Eyecatch", "Character/Enemy", "Character/Npc", "Character/Player"}) {
        struct stat st{};
        stat((game + "/content/Graphics/" + f).c_str(), &st);
        key << f << " " << (long long)st.st_mtime << "\n";
    }
    return key.str();
}

std::string files_key(const std::string& game, const std::vector<std::string>& files) {
    std::ostringstream key;
    key << kVersion << "\n" << game << "\n";
    for (const std::string& f : files) {
        struct stat st{};
        stat((game + "/" + f).c_str(), &st);
        key << f << " " << (long long)st.st_size << " " << (long long)st.st_mtime << "\n";
    }
    return key.str();
}

std::string source_key(const std::string& game) { return files_key(game, game_art_files()); }

std::string cast_key(const std::string& game) { return files_key(game, {"content/arc/COMMON.lzarc", "content/arc/COMMON_PLAYER.lzarc", "content/arc/Fld_TN.lzarc"}); }

std::string whole(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

bool sides(const std::string& head, uint32_t& w, uint32_t& h) {
    if (head.size() < 8) return false;
    memcpy(&w, head.data(), 4);
    memcpy(&h, head.data() + 4, 4);
    return w > 0 && h > 0 && w <= kMaxSide && h <= kMaxSide;
}

ImagePtr raw(const fs::path& file) {
    const std::string s = whole(file);
    uint32_t w, h;
    if (!sides(s, w, h) || s.size() != 8 + (size_t)w * h * 4) return nullptr;
    return Image::straight((int)w, (int)h, {s.begin() + 8, s.end()});
}

bool packed(const fs::path& file, int& w, int& h, std::vector<uint8_t>& rgba, int box[4]) {
    std::string head(8, 0);
    uint32_t sw, sh;
    std::ifstream in(file, std::ios::binary);
    if (!in.read(head.data(), 8) || !sides(head, sw, sh)) return false;
    w = (int)sw;
    h = (int)sh;
    rgba.resize((size_t)w * h * 4);
    return menu_bg::read(file.string(), w, h, rgba.data(), (size_t)w * 4, box);
}

ImagePtr image(const fs::path& file, int box[4]) {
    int w, h;
    std::vector<uint8_t> rgba;
    return packed(file, w, h, rgba, box) ? Image::straight(w, h, std::move(rgba)) : nullptr;
}

ImagePtr dark_red(const ImagePtr& from) {
    if (!from) return nullptr;
    std::vector<uint8_t> p = from->pixels;
    for (size_t i = 0; i < p.size(); i += 4) {
        const float l = 0.3f * p[i] + 0.59f * p[i + 1] + 0.11f * p[i + 2];
        p[i] = (uint8_t)std::min((float)p[i + 3], l * 1.05f);
        p[i + 1] = (uint8_t)(l * 0.12f);
        p[i + 2] = (uint8_t)(l * 0.1f);
    }
    return std::make_shared<Image>(from->w, from->h, std::move(p));
}

bool load_space(const fs::path& dir, GameArt& a) {
    std::ifstream in(dir / "space.txt");
    std::string word;
    if (!(in >> word >> a.scroll_x >> a.scroll_y) || word != "scroll") return false;
    for (const char* name : kStars) {
        GameArt::Star star;
        if (!(in >> word >> star.frames >> a.step) || word != name || star.frames < 1 || a.step < 1) return false;
        star.colours.resize((star.frames + a.step - 1) / a.step);
        for (auto& colour : star.colours)
            for (float& c : colour)
                if (!(in >> c) || !(c >= 0 && c <= 8)) return false;
        a.stars.push_back(std::move(star));
    }
    int w, h, mw, mh, box[4];
    std::vector<uint8_t> tint, mask;
    if (!packed(dir / "tint.img", w, h, tint, box) || !packed(dir / "mask.img", mw, mh, mask, box) || mw != w || mh != h) return false;
    std::vector<uint8_t> second(tint.size());
    for (size_t i = 0; i < tint.size(); i += 4) {
        const int m = mask[i];
        for (int c = 0; c < 3; c++) second[i + c] = (uint8_t)(tint[i + c] * m / 255);
        second[i + 3] = (uint8_t)m;
        tint[i + 3] = 255;
    }
    a.space = std::make_shared<Image>(w, h, std::move(tint));
    a.space_mask = std::make_shared<Image>(w, h, std::move(second));
    return true;
}

bool build(const std::string& game, const fs::path& dir) {
    const std::string out = dir.string();
    std::error_code e;
    bool ok = ui_icons::extract(game, out, wanted()) == (int)wanted().size();
    for (const char* f : kFonts) ok = (ui_icons::extract_font(game, out, f) || !fs::exists(game + "/content/fonts/" + f + ".bffnt.lz", e)) && ok;
    return menu_bg::build_art(game, out) && ok;
}

Color colour(const float c[3]) {
    Color out = 0xFF;
    for (int i = 0; i < 3; i++) out = out << 8 | (Color)std::lround(255 * std::pow(std::clamp(c[i], 0.0f, 1.0f), 1 / 2.2f));
    return out;
}

}  // namespace

ImagePtr load_rgba(const std::string& file) { return raw(file); }
ImagePtr load_packed(const std::string& file, int box[4]) { return image(file, box); }

std::vector<std::string> game_art_files() {
    std::vector<std::string> all;
    for (const ui_icons::Request& r : wanted())
        if (const std::string f = "content/" + r.file + ".bfres.lz"; std::find(all.begin(), all.end(), f) == all.end()) all.push_back(f);
    for (const char* f : {"UI/Bg/BigStarSpace", "UI/WorldTran/TN_Bg", "UI/Cmn/BtnMenuDrc"}) all.push_back("content/Graphics/" + std::string(f) + ".bfres.lz");
    for (const char* f : kFonts) all.push_back("content/fonts/" + std::string(f) + ".bffnt.lz");
    return all;
}

bool has_game_art(const std::string& game, const std::string& folder) { return whole(fs::path(folder) / "done") == source_key(game); }

void keep_game_art(const std::string& from, const std::string& game, const std::string& folder) {
    const fs::path mark = fs::path(folder) / "done";
    if (whole(mark).starts_with(std::to_string(kVersion) + "\n" + from + "\n")) std::ofstream(mark, std::ios::binary) << source_key(game);
}

ImagePtr GameArt::get(const std::string& name) const {
    const auto it = pictures.find(name);
    return it == pictures.end() ? nullptr : it->second;
}

void GameArt::draw_space(Canvas& canvas, float seconds) const {
    if (!space || !space_mask) return;
    float c[6] = {};
    const auto add = [&](const Star& s, float weight) {
        const int n = (int)s.colours.size();
        const float at = std::fmod(seconds * kFps, (float)s.frames) / (float)step, f = at - std::floor(at);
        const int i = (int)at % n, j = (i + 1) % n;
        for (int k = 0; k < 6; k++) c[k] += weight * (s.colours[i][k] + (s.colours[j][k] - s.colours[i][k]) * f);
    };
    const int turn = (int)(seconds / kHold), n = (int)stars.size();
    float w = std::clamp((seconds - turn * kHold - (kHold - kFade)) / kFade, 0.0f, 1.0f);
    w = w * w * (3 - 2 * w);
    add(stars[turn % n], 1 - w);
    add(stars[(turn + 1) % n], w);
    const float scale = canvas.height() / 1080, tw = space->w * scale, th = space->h * scale, frame = seconds * kFps;
    const auto part = [](float v) { return v - std::floor(v); };
    const float x0 = -part(-scroll_x * frame) * tw, y0 = -part(-scroll_y * frame) * th;
    for (const auto& [layer, tint] : {std::pair{space, colour(c)}, std::pair{space_mask, colour(c + 3)}})
        for (float y = y0; y < canvas.height(); y += th)
            for (float x = x0; x < canvas.width(); x += tw) canvas.image(layer, {x, y, tw, th}, tint);
}

const ImagePtr& Peeker::at(float frame) const {
    const float f = std::fmod(frame, (float)frames);
    size_t i = 0;
    while (i + 1 < keys.size() && f >= (float)keys[i + 1].first) i++;
    return images[keys[i].second];
}

std::vector<Peeker> load_peekers(const std::string& game, const std::string& folder) {
    const fs::path dir = folder;
    std::error_code e;
    const std::string key = peeker_key(game);
    if (whole(dir / "done") != key) {
        fs::remove_all(dir, e);
        fs::create_directories(dir, e);
        if (!menu_bg::build_drc_art(game, dir.string())) return {};
        std::ofstream(dir / "done", std::ios::binary) << key;
    }
    std::ifstream in(dir / "drc.txt");
    std::string line, word;
    std::getline(in, line);
    std::vector<Peeker> all;
    int figure = -1;
    bool wanted = false, first = false;
    while (std::getline(in, line)) {
        std::istringstream words(line);
        words >> word;
        if (word == "figure") {
            int row = 0, stand = 0, images = 0;
            if (!(words >> row >> stand >> images) || images < 1 || images > 256) return {};
            figure++;
            wanted = row == kPeekerRow;
            first = true;
            if (!wanted) continue;
            Peeker p;
            for (int i = 0; i < images; i++) {
                int box[4];
                ImagePtr image = ui::image(dir / ("f" + std::to_string(figure) + "_" + std::to_string(i) + ".img"), box);
                if (!image) return {};
                p.wide = std::max(p.wide, (float)image->w);
                p.tall = std::max(p.tall, (float)(image->h - box[1]));
                p.images.push_back(std::move(image));
            }
            all.push_back(std::move(p));
        } else if (word == "clip" && wanted && std::exchange(first, false)) {
            std::string name;
            int loop = 0, keys = 0;
            Peeker& p = all.back();
            if (!(words >> name >> p.frames >> loop >> keys) || p.frames < 1 || keys < 1) return {};
            for (int i = 0, at = 0, image = 0; i < keys; i++) {
                if (!(words >> at >> image) || image < 0 || image >= (int)p.images.size()) return {};
                p.keys.push_back({at, image});
            }
        }
    }
    if (std::any_of(all.begin(), all.end(), [](const Peeker& p) { return p.keys.empty(); })) return {};
    return all;
}

std::shared_ptr<const GameArt> load_game_space(const std::string& game, const std::string& folder) {
    std::error_code e;
    const std::string key = files_key(game, {"content/Graphics/UI/Bg/BigStarSpace.bfres.lz"});
    if (whole(fs::path(folder) / "done") != key) {
        fs::remove_all(folder, e);
        fs::create_directories(folder, e);
        if (menu_bg::build_space(game, folder)) std::ofstream(fs::path(folder) / "done", std::ios::binary) << key;
    }
    auto a = std::make_shared<GameArt>();
    if (!load_space(folder, *a)) a->space = a->space_mask = nullptr;
    return a;
}

std::shared_ptr<const GameArt> load_game_art(const std::string& game, const std::string& folder, bool cast) {
    const fs::path dir = folder;
    std::error_code e;
    const std::string key = source_key(game);
    if (whole(dir / "done") != key) {
        fs::remove_all(dir, e);
        fs::create_directories(dir, e);
        if (build(game, dir)) std::ofstream(dir / "done", std::ios::binary) << key;
    }
    auto a = std::make_shared<GameArt>();
    int box[4];
    for (const ui_icons::Request& r : wanted())
        if (ImagePtr p = raw(dir / (r.texture + ".rgba"))) a->pictures[r.texture] = p;
    for (const char* name : {"paper", "button", "button_down", "button_shadow"})
        if (ImagePtr p = image(dir / (std::string(name) + ".img"), box)) a->pictures[name] = p;
    a->pictures["BtnOrg.0.red"] = dark_red(a->get("BtnOrg.0"));
    a->pictures["BtnOrg.1.red"] = dark_red(a->get("BtnOrg.1"));
    if (!load_space(dir, *a)) a->space = a->space_mask = nullptr;
    if (!cast) return a;
    if (const std::string key = cast_key(game); whole(dir / "cast") != key) {
        if (menu_bg::build(game, dir.string(), menu_bg::W, menu_bg::H)) std::ofstream(dir / "cast", std::ios::binary) << key;
    }
    for (int i = 0; i < kCast; i++) {
        std::vector<GameArt::Figure> poses;
        for (int pose = 0;; pose++) {
            ImagePtr p = image(dir / ("c" + std::to_string(i) + "_" + std::to_string(pose) + ".img"), box);
            if (!p) break;
            poses.push_back({p, {(float)box[0], (float)box[1], (float)(box[2] - box[0]), (float)(box[3] - box[1])}});
        }
        a->cast.push_back(std::move(poses));
    }
    return a;
}

}  // namespace ui
