#include "level_page.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <memory>

#include "../game_menu.h"
#include "../ui/level_hud.h"
#include "../ui/texts.h"
#include "desktop.h"
#include "menu.h"
#include "menu_audio.h"
#include "options.h"
#include "page_painter.h"

namespace desktop::level_page {
namespace {

constexpr Uint64 kFrame = 15, kLook = 500;
constexpr float kNotch = 1.2f;

std::shared_ptr<ui::LevelRooms> g_rooms;
std::unique_ptr<ui::LevelHud> g_hud;
std::shared_ptr<const ui::Canvas> g_page;
PagePainter g_painter;
std::string g_game, g_folder, g_language;
std::shared_ptr<const ui::GameArt> g_art;
Uint64 g_last = 0;
bool g_all = false, g_touching = false, g_gone = true;

std::string rooms_option(const std::string& course) { return "level_rooms_" + course; }

std::set<std::string> seen(const std::string& course) {
    std::set<std::string> rooms;
    const std::string all = options::word(rooms_option(course));
    for (size_t from = 0; from < all.size();) {
        const size_t end = std::min(all.find(',', from), all.size());
        if (end > from) rooms.insert(all.substr(from, end - from));
        from = end + 1;
    }
    return rooms;
}

void remember(const std::string& course, const std::set<std::string>& rooms) {
    std::string all;
    for (const std::string& r : rooms) all += (all.empty() ? "" : ",") + r;
    options::set(rooms_option(course), all);
}

bool same(const ui::Rect& a, const ui::Rect& b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }

bool same(const ui::Canvas& a, const ui::Canvas& b) {
    return a.width() == b.width() && a.height() == b.height() &&
           std::equal(a.batches().begin(), a.batches().end(), b.batches().begin(), b.batches().end(), [](const ui::Batch& p, const ui::Batch& q) {
               return p.image == q.image && same(p.clip, q.clip) &&
                      std::equal(p.vertices.begin(), p.vertices.end(), q.vertices.begin(), q.vertices.end(),
                                 [](const ui::Vertex& v, const ui::Vertex& u) { return v.x == u.x && v.y == u.y && v.u == u.u && v.v == u.v && v.color == u.color; });
           });
}

}  // namespace

bool wanted() { return options::number("level_map", 1) != 0; }

void start(const std::string& game, const std::string& folder, const std::string& language, std::shared_ptr<const ui::GameArt> art) {
    g_game = game;
    g_folder = folder;
    g_language = language;
    g_art = std::move(art);
}

void tick() {
    int w = 0, h = 0;
    const bool used = g_art && wanted(), on = used && windows::pad_size(w, h);
    if (!used) g_rooms.reset();
    else if (!g_rooms) g_rooms = std::make_shared<ui::LevelRooms>(seen, remember);
    const bool all = options::number("level_map_all", 0) != 0;
    if (g_hud && (!on || all != g_all)) {
        g_painter.close(!on && used);
        g_hud.reset();
        g_page.reset();
        g_touching = false;
    }
    const Uint64 now = SDL_GetTicks();
    if (!on) {
        if (used && now - g_last >= kLook) {
            g_last = now;
            g_rooms->look();
        }
        return;
    }
    if (!g_hud) {
        g_all = all;
        g_hud = std::make_unique<ui::LevelHud>(ui::LevelHud::Source{g_game, g_folder, g_language, g_art, all, g_rooms, ui::LevelHud::Corner::Drawn, ui::text_list("level_map_signs")});
        g_painter.open();
        g_gone = true;
    }
    if (now - g_last < kFrame) return;
    const float dt = std::min(0.1f, (now - g_last) / 1000.0f);
    g_last = now;
    const float wide = std::min((float)w, h * 16 / 9.0f);
    const int width = std::max(1, (int)SDL_roundf(wide)), height = std::max(1, (int)SDL_roundf(wide * 9 / 16));
    const bool ready = g_hud->ready(width, height), gone = g_painter.gone();
    if (gone && !g_gone) {
        g_hud->hide();
        g_touching = false;
    }
    g_gone = gone;
    if (ready) {
        auto next = std::make_shared<ui::Canvas>();
        g_hud->draw(*next, dt);
        if (!g_page || !same(*g_page, *next)) g_page = std::move(next);
    }
    g_painter.set(ready ? g_page : nullptr, ready, g_hud->loading());
}

bool shown() { return g_hud != nullptr; }

ui::LevelHud* hud() { return g_hud.get(); }

bool held() { return g_touching; }

void fingers(const std::vector<ui::LevelHud::Point>& all) {
    if (g_touching && !menu::is_open()) g_hud->fingers(all);
}

void wheel(float x, float y, float notches) {
    if (g_hud && g_painter.visible() && !menu::is_open()) g_hud->zoom(std::pow(kNotch, notches), x, y);
}

bool touch(float x, float y, int down) {
    using Hit = ui::LevelHud::Hit;
    if (!g_hud || (down > 0 && !g_painter.visible()) || (down <= 0 && !g_touching)) return false;
    if (down > 0) {
        if (menu::is_open() || g_hud->press(x, y) == Hit::None) return false;
        g_touching = true;
        menu_audio::play(ui::Sound::Touch);
    } else if (down == 0) {
        g_touching = false;
        const Hit hit = x < 0 || menu::is_open() ? (g_hud->drop(), Hit::None) : g_hud->release(x, y);
        if (hit != Hit::None) menu_audio::play(ui::Sound::Release);
        if (hit == Hit::Game) game_menu::toggle();
        else if (hit == Hit::Settings) menu::open();
    } else fingers({{x, y}});
    return true;
}

void stop() {
    gfx::set_drc_page(nullptr);
    g_painter.set(nullptr, false, false);
    g_hud.reset();
    g_page.reset();
    g_rooms.reset();
    g_art.reset();
}

}  // namespace desktop::level_page
