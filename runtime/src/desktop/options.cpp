#include "options.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "../audio_out.h"
#include "../cheats.h"
#include "../card_menu.h"
#include "../card_piles.h"
#include "../card_upgrades.h"
#include "../game_menu.h"
#include "../fast_scene.h"
#include "../instant_text.h"
#include "../talk_on.h"
#include "../hp_bars.h"
#include "../map_hold.h"
#include "../card_shuffle.h"
#include "../intro_skip.h"
#include "../opening_skip.h"
#include "../platform.h"
#include "../runtime.h"
#include "../savestate.h"
#include "../sound_volume.h"
#include "../unused_cards.h"
#include "../vk/vk_window.h"
#include "desktop.h"
#include "lossless.h"
#include "menu_audio.h"
#include "profiles.h"

namespace desktop::options {
namespace {

std::string g_file;
std::map<std::string, std::string> g_values;

const std::map<std::string, int> kPlain = {{"res_scale", 100}, {"res_scale_drc", 100}, {"dyn_res", 0}, {"match_display", 0}, {"fsr", 0}, {"edge_smoothing", 1}, {"smaa", 0}, {"depth_of_field", 1}, {"bloom_strength", 100}, {"sharpening", 0}, {"saturation", 100}, {"brightness", 100}, {"contrast", 100}, {"gamma", 100},
                                           {"shadows", 2}, {"sharp_shadows", 0}, {"hdr", 0}, {"hdr_white", 0}, {"aniso", 0}, {"tv_aspect", 0}, {"frame_rate", 0}, {"auto_state", 0}, {"surround_sound", 0}, {"leave_state", 0},
                                           {"perf_hud", 0}, {"level_map", 0}, {"cut_top", 0}, {"skip_fade", 0}, {"intro_skip", 0}, {"skip_opening", 0}, {"shuffle_cards", 0}, {"instant_text", 0}, {"talk_on", 0}, {"auto_flick", 0}, {"fast_cards", 0}, {"battle_speed", 1}, {"hp_bars", 0}, {"show_damage", 0}, {"show_stats", 0}, {"fast_shaders", 0}, {"extra_thread", 0},
                                           {"challenges", 0}, {"challenge_enemy_dmg", 0}, {"challenge_enemy_hp", 0}, {"challenge_boss_paint", 0}, {"challenge_battle_sets", 0},
                                           {"challenge_unpainted", 0}, {"challenge_thing_paint", 0}, {"challenge_sleep_hammer", 0}, {"challenge_kamek_hide", 0},
                                           {"challenge_kamek_purple", 0}, {"challenge_fewer_1up", 0}, {"challenge_no_roshambo_coins", 0},
                                           {"challenge_faster", 0}, {"challenge_feints", 0}, {"challenge_unblockable", 0}, {"challenge_ambushes", 0}, {"challenge_hp_drain", 0}, {"challenge_defeat_coins", 0},
                                           {"cheats", 0}, {"cheat_coins", 0}, {"cheat_shop", 0}, {"cheat_stock", 0}, {"cheat_paint", 0}, {"cheat_scraps", 1}, {"cheat_card_slots", 1}, {"cheat_flee", 0}, {"cheat_leave_level", 0},
                                           {"cheat_cards", 0}, {"cheat_keep", 0}, {"cheat_replicas", 0}, {"cheat_copies", 0}, {"cheat_spin_things", 0},
                                           {"cheat_attack", 0}, {"cheat_block", 0}, {"cheat_hearts", 0}, {"cheat_mushrooms", 0}, {"cheat_hp", 0},
                                           {"cheat_kamek", 0}, {"cheat_spin", 0}, {"cheat_strike", 0}, {"cheat_things", 0},
                                           {"cheat_level_damage", 0}, {"cheat_no_oneshot", 0}, {"cheat_boss_partners", 0}, {"cheat_partner_dmg", 0},
                                           {"cheat_boss_spin", 0}, {"cheat_one_hit", 0}, {"cheat_level_paint", 0}, {"cheat_fast_mario", 0}, {"unused_cards", 0}, {"card_upgrades", 0}, {"card_piles", 0}};
std::map<std::string, int> g_plain;
bool g_is_plain = false, g_exchanged = false;

int raw_int(const char* name, int otherwise) {
    const auto it = g_values.find(name);
    return it == g_values.end() ? otherwise : atoi(it->second.c_str());
}

bool sanitize_conflicts() {
    static constexpr std::pair<const char*, const char*> kConflicts[] = {
        {"cheat_cards", "challenge_unpainted"},
        {"cheat_kamek", "challenge_kamek_hide"},
        {"cheat_kamek", "challenge_kamek_purple"},
        {"cheat_hp", "challenge_enemy_dmg"},
        {"cheat_hp", "challenge_hp_drain"},
        {"cheat_block", "challenge_unblockable"},
        {"cheat_one_hit", "challenge_enemy_hp"},
        {"cheat_paint", "challenge_thing_paint"},
        {"cheat_coins", "challenge_no_roshambo_coins"},
        {"cheat_coins", "challenge_defeat_coins"},
    };
    bool changed = false;
    for (const auto& [cheat, challenge] : kConflicts) {
        if (raw_int(cheat, 0) != 0 && raw_int(challenge, 0) != 0) {
            g_values[challenge] = "0";
            changed = true;
        }
    }
    return changed;
}

bool migrate_unused_cards() {
    if (g_values.contains("unused_cards_migrated")) return false;
    if (raw_int("cheats", 0) == 0 && raw_int("unused_cards", 0) != 0) g_values["unused_cards"] = "0";
    g_values["unused_cards_migrated"] = "1";
    return true;
}

// up to v0.8.0 the volume of the effects was theirs too: they start with it
bool split_volumes() {
    const std::string effects = std::to_string(raw_int("effects_volume", 100));
    const bool background = g_values.try_emplace("background_volume", effects).second;
    return g_values.try_emplace("gamepad_volume", effects).second || background;
}

bool save() {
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
    return ok && !e;
}

void apply(const std::string& name) {
    const auto on = [&](bool usual) { return number(name, usual) != 0; };
    if (name == "match_display" || name == "res_scale" || name == "frame_rate" || name == "tv_aspect") windows::match_display_soon(name == "match_display" ? 0 : 1000);
    if (name == "res_scale") gfx::set_resolution_scale(number(name, 0) / 100.0f);
    else if (name == "match_display") return;
    else if (name == "res_scale_drc") gfx::set_drc_resolution_scale(number(name, 0) / 100.0f);
    else if (name == "dyn_res") gfx::set_dynamic_resolution_min(on(false) ? 0.75f : 0);
    else if (name == "edge_smoothing") gfx::set_edge_smoothing(on(true));
    else if (name == "fsr") gfx::set_fsr(on(false));
    else if (name == "smaa") gfx::set_smaa(on(false));
    else if (name == "depth_of_field") gfx::set_depth_of_field(on(true));
    else if (name == "bloom_strength") gfx::set_bloom_strength(number(name, 100));
    else if (name == "sharpening") gfx::set_sharpening(number(name, 0));
    else if (name == "saturation") gfx::set_saturation(number(name, 100));
    else if (name == "brightness") gfx::set_brightness(number(name, 100));
    else if (name == "contrast") gfx::set_contrast(number(name, 100));
    else if (name == "gamma") gfx::set_gamma(number(name, 100));
    else if (name == "shadows") gfx::set_shadows(number(name, 2));
    else if (name == "sharp_shadows") gfx::set_sharp_shadows(on(false));
    else if (name == "hdr_white") gfx::set_hdr_white(number(name, 0));
    else if (name == "aniso") gfx::set_aniso(on(false));
    else if (name == "vsync") g_values.contains(name) || g_plain.contains(name) ? gfx::set_vsync(on(false)) : gfx::forget_vsync();
    else if (name == "tv_aspect") gfx::set_tv_aspect(number(name, 0));
    else if (name == "frame_rate" || name.starts_with("fg_")) lossless::apply();
    else if (name == "auto_state") ss::set_auto_interval(number(name, 0));
    else if (name == "audio_boost_db") {
        audio::set_boost_db(number(name, 0));
        menu_audio::set_boost(number(name, 0));
    }
    else if (name == "surround_sound") audio::set_surround(on(false));
    else if (name == "music_volume") {
        sound_volume::set_music(number(name, 100));
        menu_audio::set_music_volume(sound_volume::gain(number(name, 100)));
    }
    else if (name == "effects_volume") {
        sound_volume::set_effects(number(name, 100));
        menu_audio::set_effects_volume(sound_volume::gain(number(name, 100)));
    }
    else if (name == "background_volume") sound_volume::set_background(number(name, 100));
    else if (name == "gamepad_volume") audio::set_gamepad_volume(sound_volume::gain(number(name, 100)));
    else if (name == "cut_top") windows::options_changed();
    else if (name == "level_map") map_hold::enable(on(true));
    else if (name == "easy_buttons") {
        game_menu::set_easy(on(true));
        pad::tell_marks();
    }
    else if (name == "button_pictures") pad::tell_marks();
    else if (name == "unused_cards") unused_cards::enable(on(false));
    else if (name == "card_piles") card_piles::enable(on(card_piles::kOnByDefault));
    else if (name == "card_upgrades") card_upgrades::enable(on(true));
    else if (name == "hp_bars") hp_bars::enable(on(false));
    else if (name == "intro_skip") intro_skip::enable(on(false));
    else if (name == "skip_opening") opening_skip::enable(on(false));
    else if (name == "shuffle_cards") card_shuffle::enable(on(false));
    else if (name == "shuffle_number") card_shuffle::set_number(number(name, 0));
    else if (name == "instant_text") instant_text::enable(on(false));
    else if (name == "talk_on") talk_on::enable(on(false));
    else if (name == "fast_cards") card_menu::enable_fast(on(false));
    else if (name == "battle_speed") fast_scene::set_battle_speed(number(name, 1));
    else if (name == "fast_shaders") gfx::set_fast_shaders(on(false));
    else if (name == "rumble") pad::set_rumble(on(true));
    else if (name == "rumble_strength") pad::set_rumble_strength(number(name, 1));
    else if (name == "detailed_log") platform::set_detailed_log(on(false));
    else cheats::set_option(name, number(name, 0));
}

}  // namespace

void load(const std::string& file) {
    g_file = file;
    g_values.clear();
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);)
        if (const size_t at = line.find('='); at != line.npos) g_values[line.substr(0, at)] = line.substr(at + 1);
    sanitize_conflicts();
}

bool replace(const std::string& file) {
    const std::string own = g_file;
    const auto before = g_values;
    load(file);
    g_file = own;
    std::erase_if(g_values, [](const auto& v) { return v.first.starts_with("start_") || v.first == "forget_shaders"; });
    for (const char* name : {"auto_update", "update_wait", "update_failed", "update_skip"}) {
        g_values.erase(name);
        if (const auto it = before.find(name); it != before.end()) g_values.insert(*it);
    }
    g_values.try_emplace("profile", "0");
    if (!g_is_plain) migrate_unused_cards();
    split_volumes();
    sanitize_conflicts();
    if (!save()) {
        g_values = before;
        return false;
    }
    return g_exchanged = true;
}

bool exchanged() { return g_exchanged; }

void clear() {
    g_exchanged = true;
    g_values.clear();
    save();
    profiles::first_start();
}

bool empty() { return g_values.empty(); }

int number(const std::string& name, int otherwise) {
    if (const auto it = g_plain.find(name); it != g_plain.end()) return it->second;
    const auto it = g_values.find(name);
    return it == g_values.end() ? otherwise : atoi(it->second.c_str());
}

int saved(const std::string& name, int otherwise) { return raw_int(name.c_str(), otherwise); }

std::string word(const std::string& name, const std::string& otherwise) {
    const auto it = g_values.find(name);
    return it == g_values.end() ? otherwise : it->second;
}

std::map<std::string, std::string> all_of(const std::string& start) {
    std::map<std::string, std::string> all;
    for (auto it = g_values.lower_bound(start); it != g_values.end() && it->first.starts_with(start); ++it) all.insert(*it);
    return all;
}

void set(const std::string& name, const std::string& value) {
    g_plain.erase(name);
    g_values[name] = value;
    save();
    apply(name);
    profiles::changed(name, atoi(value.c_str()));
}

void change(const std::map<std::string, std::string>& values) {
    for (const auto& [name, value] : values) {
        g_plain.erase(name);
        if (value.empty()) g_values.erase(name);
        else g_values[name] = value;
    }
    save();
    for (const auto& [name, value] : values) apply(name);
}

void set(const std::string& name, int value) { set(name, std::to_string(value)); }

void apply_all() {
    bool dirty = split_volumes();
    if (!g_is_plain) {
        dirty |= migrate_unused_cards();
        dirty |= sanitize_conflicts();
    }
    if (dirty) save();
    for (const char* name : {"res_scale", "res_scale_drc", "dyn_res", "fsr", "edge_smoothing", "smaa", "depth_of_field", "bloom_strength", "sharpening", "saturation", "brightness", "contrast", "gamma", "shadows", "sharp_shadows", "hdr_white", "aniso", "vsync",
                             "tv_aspect", "frame_rate", "auto_state", "audio_boost_db", "surround_sound", "music_volume", "effects_volume", "background_volume", "gamepad_volume", "easy_buttons", "level_map", "rumble", "rumble_strength", "detailed_log",
                             "challenges", "challenge_enemy_dmg", "challenge_enemy_hp", "challenge_boss_paint", "challenge_battle_sets",
                             "challenge_unpainted", "challenge_thing_paint", "challenge_sleep_hammer", "challenge_kamek_hide",
                             "challenge_kamek_purple", "challenge_fewer_1up", "challenge_no_roshambo_coins",
                             "challenge_faster", "challenge_feints", "challenge_unblockable", "challenge_ambushes", "challenge_hp_drain", "challenge_defeat_coins",
                             "cheats", "cheat_coins", "cheat_shop", "cheat_stock", "cheat_paint", "cheat_scraps", "cheat_card_slots", "cheat_flee", "cheat_leave_level", "cheat_cards", "cheat_keep", "cheat_replicas",
                             "cheat_copies", "cheat_spin_things", "cheat_attack", "cheat_block", "cheat_hearts", "cheat_mushrooms", "cheat_hp", "cheat_kamek",
                             "cheat_spin", "cheat_strike", "cheat_things", "cheat_level_damage", "cheat_no_oneshot", "cheat_boss_partners", "cheat_partner_dmg",
                             "cheat_boss_spin", "cheat_one_hit", "cheat_level_paint", "cheat_fast_mario",
                             "unused_cards", "card_upgrades", "card_piles", "intro_skip", "skip_opening", "shuffle_number", "shuffle_cards", "instant_text", "auto_flick", "talk_on", "fast_cards", "battle_speed", "hp_bars", "show_damage", "show_stats", "fast_shaders"})
        if (g_values.contains(name) || g_plain.contains(name)) apply(name);
}

void plain() {
    g_plain = kPlain;
    g_is_plain = true;
}

bool is_plain() { return g_is_plain; }

}  // namespace desktop::options
