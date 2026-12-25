#include "options.h"

#include <SDL3/SDL.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>

#include "../audio_out.h"
#include "../cheats.h"
#include "../card_upgrades.h"
#include "../game_menu.h"
#include "../intro_skip.h"
#include "../platform.h"
#include "../runtime.h"
#include "../savestate.h"
#include "../sound_volume.h"
#include "../unused_cards.h"
#include "../vk/vk_window.h"
#include "desktop.h"
#include "lossless.h"
#include "menu_audio.h"

namespace gfx {
void set_aniso(bool v);
void set_vsync(bool v);
void set_bloom_strength(int pct);
void set_shadows(int v);
void set_edge_smoothing(bool v);
void set_depth_of_field(bool v);
}  // namespace gfx

namespace desktop::options {
namespace {

std::string g_file;
std::map<std::string, std::string> g_values;

const std::map<std::string, int> kPlain = {{"res_scale", 100}, {"res_scale_drc", 100}, {"dyn_res", 0}, {"edge_smoothing", 1}, {"depth_of_field", 1}, {"bloom_strength", 100},
                                           {"shadows", 2}, {"aniso", 0}, {"tv_aspect", 0}, {"frame_rate", 0}, {"auto_state", 0}, {"leave_state", 0},
                                           {"perf_hud", 0}, {"level_map", 0}, {"cut_top", 0}, {"skip_fade", 0}, {"intro_skip", 0}, {"cheats", 0}, {"unused_cards", 0}, {"card_upgrades", 0}};
std::map<std::string, int> g_plain;
bool g_is_plain = false;

void save() {
    const std::string part = g_file + ".new";
    bool ok = false;
    {
        std::ofstream out(part, std::ios::trunc);
        for (const auto& [name, value] : g_values) out << name << "=" << value << "\n";
        ok = (bool)out.flush();
    }
    std::error_code e;
    if (ok) std::filesystem::rename(part, g_file, e);
    if (!ok || e) LOG("[settings] not written: %s", g_file.c_str());
}

void apply(const std::string& name) {
    const auto on = [&](bool usual) { return number(name, usual) != 0; };
    if (name == "res_scale") gfx::set_resolution_scale(number(name, 0) / 100.0f);
    else if (name == "res_scale_drc") gfx::set_drc_resolution_scale(number(name, 0) / 100.0f);
    else if (name == "dyn_res") gfx::set_dynamic_resolution_min(on(false) ? 0.75f : 0);
    else if (name == "edge_smoothing") gfx::set_edge_smoothing(on(true));
    else if (name == "depth_of_field") gfx::set_depth_of_field(on(true));
    else if (name == "bloom_strength") gfx::set_bloom_strength(number(name, 100));
    else if (name == "shadows") gfx::set_shadows(number(name, 2));
    else if (name == "aniso") gfx::set_aniso(on(false));
    else if (name == "vsync") gfx::set_vsync(on(false));
    else if (name == "tv_aspect") gfx::set_tv_aspect(number(name, 0));
    else if (name == "frame_rate" || name.starts_with("fg_")) lossless::apply();
    else if (name == "auto_state") ss::set_auto_interval(number(name, 0));
    else if (name == "cheats") cheats::enable(on(false));
    else if (name == "cheat_coins") cheats::keep_coins(on(false));
    else if (name == "cheat_paint") cheats::keep_paint(on(false));
    else if (name == "cheat_shop") cheats::free_shop(on(false));
    else if (name == "cheat_scraps") cheats::multiply_scraps(number(name, 1));
    else if (name == "cheat_cards") cheats::paint_cards(on(false));
    else if (name == "cheat_things") cheats::paint_real_things(on(false));
    else if (name == "cheat_kamek") cheats::keep_kamek_away(on(false));
    else if (name == "cheat_spin") cheats::free_spin(on(false));
    else if (name == "cheat_strike") cheats::win_first_strikes(on(false));
    else if (name == "cheat_hearts") cheats::fill_by_hearts(on(false));
    else if (name == "cheat_mushrooms") cheats::fill_by_mushrooms(on(false));
    else if (name == "cheat_hp") cheats::keep_hp(on(false));
    else if (name == "cheat_keep") cheats::keep_cards(on(false));
    else if (name == "cheat_attack") cheats::perfect_attacks(on(false));
    else if (name == "cheat_block") cheats::perfect_blocks(on(false));
    else if (name == "audio_boost_db") {
        audio::set_boost_db(number(name, 0));
        menu_audio::set_boost(number(name, 0));
    }
    else if (name == "music_volume") {
        sound_volume::set_music(number(name, 100));
        menu_audio::set_music_volume(sound_volume::gain(number(name, 100)));
    }
    else if (name == "effects_volume") {
        sound_volume::set_effects(number(name, 100));
        menu_audio::set_effects_volume(sound_volume::gain(number(name, 100)));
    }
    else if (name == "cut_top") windows::options_changed();
    else if (name == "easy_buttons") game_menu::set_easy(on(true));
    else if (name == "unused_cards") unused_cards::enable(on(unused_cards::kOnByDefault));
    else if (name == "card_upgrades") card_upgrades::enable(on(true));
    else if (name == "intro_skip") intro_skip::enable(on(false));
    else if (name == "rumble") pad::set_rumble(on(true));
    else if (name == "detailed_log") platform::set_detailed_log(on(false));
}

}  // namespace

void load(const std::string& file) {
    g_file = file;
    g_values.clear();
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);)
        if (const size_t at = line.find('='); at != line.npos) g_values[line.substr(0, at)] = line.substr(at + 1);
}

void replace(const std::string& file) {
    const std::string own = g_file;
    load(file);
    g_file = own;
    std::erase_if(g_values, [](const auto& v) { return v.first.starts_with("start_") || v.first == "forget_shaders"; });
    save();
}

void clear() {
    g_values.clear();
    save();
}

int number(const std::string& name, int otherwise) {
    if (const auto it = g_plain.find(name); it != g_plain.end()) return it->second;
    const auto it = g_values.find(name);
    return it == g_values.end() ? otherwise : atoi(it->second.c_str());
}

std::string word(const std::string& name, const std::string& otherwise) {
    const auto it = g_values.find(name);
    return it == g_values.end() ? otherwise : it->second;
}

void set(const std::string& name, const std::string& value) {
    g_plain.erase(name);
    g_values[name] = value;
    save();
    apply(name);
}

void set(const std::string& name, int value) { set(name, std::to_string(value)); }

void forget(const std::string& name) {
    if (g_values.erase(name)) save();
}

void apply_all() {
    for (const char* name : {"res_scale", "res_scale_drc", "dyn_res", "edge_smoothing", "depth_of_field", "bloom_strength", "shadows", "aniso", "vsync",
                             "tv_aspect", "frame_rate", "auto_state", "audio_boost_db", "music_volume", "effects_volume", "easy_buttons", "rumble", "detailed_log", "cheats", "cheat_coins", "cheat_shop", "cheat_paint", "cheat_scraps", "cheat_cards", "cheat_keep", "cheat_attack", "cheat_block", "cheat_hearts", "cheat_mushrooms", "cheat_hp", "cheat_kamek", "cheat_spin", "cheat_strike", "cheat_things", "unused_cards", "card_upgrades", "intro_skip"})
        if (g_values.contains(name) || g_plain.contains(name)) apply(name);
}

void plain() {
    g_plain = kPlain;
    g_is_plain = true;
}

bool is_plain() { return g_is_plain; }

}  // namespace desktop::options
