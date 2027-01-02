#include "mods_menu.h"

#include <cstring>
#include <algorithm>
#include <array>
#include <cstdio>
#include <random>
#include <string_view>

#include "../card_piles.h"
#include "../card_shuffle.h"
#include "desktop.h"
#include "level_page.h"
#include "rows.h"

namespace desktop::mods_menu {
namespace {

using namespace menu;

Row scraps() {
    static constexpr std::array kTimes{1, 2, 5, 10};
    const auto now = std::ranges::find(kTimes, options::saved("cheat_scraps", 1));
    return {.kind = Row::Choice, .label = text("opt_cheat_scraps"), .hint = text("opt_cheat_scraps_hint"), .values = {text("opt_off"), "×2", "×5", "×10"},
            .at = now == kTimes.end() ? 0 : (int)(now - kTimes.begin()), .act = [](int i) { options::set("cheat_scraps", kTimes[i]); }, .indent = true, .usual = 0};
}

Row card_slots() {
    return {.kind = Row::Choice, .label = text("opt_cheat_card_slots"), .hint = text("opt_cheat_card_slots_hint"), .values = {text("opt_off"), "2", "3", "4"},
            .at = std::clamp(options::saved("cheat_card_slots", 1), 1, 4) - 1, .act = [](int i) { options::set("cheat_card_slots", i + 1); }, .indent = true, .usual = 0};
}

Row talk_on() {
    Row row = toggle("opt_talk_on", "opt_talk_on_hint", "talk_on", false);
    row.label = text("opt_talk_on", {pad::button(0)});
    row.hint = text("opt_talk_on_hint", {pad::button(0)});
    return row;
}

Row battle_speed() {
    return {.kind = Row::Choice, .label = text("opt_battle_speed"), .hint = text("opt_battle_speed_hint"), .values = {text("opt_off"), "×2", "×3"},
            .at = std::clamp(options::saved("battle_speed", 1), 1, 3) - 1, .act = [](int i) { options::set("battle_speed", i + 1); }, .usual = 0};
}

Row shuffled_cards() {
    Row r = toggle("opt_shuffle", "opt_shuffle_hint", "shuffle_cards", false);
    r.act = [](int on) {
        if (on && options::saved("shuffle_number", -1) < 0) options::set("shuffle_number", (int)(std::random_device{}() % card_shuffle::kNumbers));
        options::set("shuffle_cards", on);
        g_view.refill();
    };
    return r;
}

Row shuffle_digit(int digit) {
    const int worth = std::array{1000, 100, 10, 1}[digit], at = std::max(0, options::saved("shuffle_number", -1)) / worth % 10;
    Row r{.kind = Row::Choice, .label = text("opt_shuffle_digit", {std::to_string(digit + 1)}), .values = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9"}, .at = at};
    r.act = [worth](int to) {
        const int number = std::max(0, options::saved("shuffle_number", -1));
        options::set("shuffle_number", number + (to - number / worth % 10) * worth);
    };
    r.indent = true;
    return r;
}

void add_shuffle(std::vector<Row>& rows) {
    rows.push_back(shuffled_cards());
    const int game = card_shuffle::of_this_game();
    const bool on = options::saved("shuffle_cards", 0);
    char number[8];
    snprintf(number, sizeof number, "%04d", game - 1);
    if (game > 0 || (on && !game)) rows.push_back({.kind = Row::Note, .label = game ? text("shuffle_this_game", {number}) : text("shuffle_not")});
    for (int digit = 0; on && digit < 4; digit++) rows.push_back(shuffle_digit(digit));
}

std::vector<const char*> conflicts(std::string_view name) {
    if (name == "cheat_cards") return {"challenge_unpainted"};
    if (name == "challenge_unpainted") return {"cheat_cards"};
    if (name == "cheat_kamek") return {"challenge_kamek_hide", "challenge_kamek_purple"};
    if (name == "challenge_kamek_hide" || name == "challenge_kamek_purple") return {"cheat_kamek"};
    if (name == "cheat_hp") return {"challenge_enemy_dmg", "challenge_hp_drain"};
    if (name == "challenge_enemy_dmg" || name == "challenge_hp_drain") return {"cheat_hp"};
    if (name == "cheat_block") return {"challenge_unblockable"};
    if (name == "challenge_unblockable") return {"cheat_block"};
    if (name == "cheat_one_hit") return {"challenge_enemy_hp"};
    if (name == "challenge_enemy_hp") return {"cheat_one_hit"};
    if (name == "cheat_paint") return {"challenge_thing_paint"};
    if (name == "challenge_thing_paint") return {"cheat_paint"};
    if (name == "cheat_coins") return {"challenge_no_roshambo_coins", "challenge_defeat_coins"};
    if (name == "challenge_no_roshambo_coins" || name == "challenge_defeat_coins") return {"cheat_coins"};
    return {};
}

// a challenge or a cheat, or the switch above them
Row modifier(const std::string& name, bool under = true) {
    Row r = toggle(("opt_" + name).c_str(), under ? ("opt_" + name + "_hint").c_str() : "", name.c_str(), false);
    r.act = [name](int on) {
        options::set(name, on);
        if (on)
            for (const char* other : conflicts(name)) options::set(other, 0);
        g_view.refill();
    };
    r.indent = under;
    return r;
}

std::vector<Row> challenges_page() {
    std::vector<Row> all = {title("opt_group_challenges"), modifier("challenges", false)};
    if (!options::saved("challenges", 0)) return all;
    for (const char* name : {"challenge_enemy_dmg", "challenge_enemy_hp", "challenge_boss_paint", "challenge_battle_sets",
                             "challenge_faster", "challenge_feints", "challenge_unblockable", "challenge_ambushes", "challenge_hp_drain", "challenge_defeat_coins",
                             "challenge_unpainted", "challenge_thing_paint", "challenge_sleep_hammer",
                             "challenge_kamek_hide", "challenge_kamek_purple",
                             "challenge_fewer_1up", "challenge_no_roshambo_coins"})
        all.push_back(modifier(name));
    return all;
}

std::vector<Row> cheats_page() {
    std::vector<Row> all = {title("opt_group_cheats"), {.kind = Row::Note, .label = text("cheats_backup")}, modifier("cheats", false)};
    if (!options::saved("cheats", 0)) return all;
    for (const char* name : {"cheat_strike", "cheat_one_hit", "cheat_attack", "cheat_level_damage", "cheat_block", "cheat_no_oneshot",
                             "cheat_boss_partners", "cheat_partner_dmg", "cheat_kamek", "cheat_flee", "cheat_spin",
                             "cheat_hp", "cheat_hearts", "cheat_mushrooms",
                             "unused_cards", "cheat_keep", "cheat_cards", "cheat_replicas", "cheat_copies", "cheat_spin_things", "cheat_boss_spin",
                             "cheat_shop", "cheat_stock", "cheat_coins", "cheat_paint", "cheat_level_paint",
                             "cheat_fast_mario", "cheat_leave_level"}) {
        all.push_back(modifier(name));
        if (!strcmp(name, "cheat_cards") && options::saved(name, 0)) all.push_back(modifier("cheat_things"));
        if (!strcmp(name, "cheat_partner_dmg")) all.push_back(card_slots());
        if (!strcmp(name, "cheat_paint")) all.push_back(scraps());
    }
    return all;
}

Row switched_page(const char* label, const char* option, ui::Rows rows) {
    Row r = page(label, "", std::move(rows));
    r.values = {on_off()[options::saved(option, 0) != 0]};
    return r;
}

}  // namespace

std::vector<Row> rows() {
    std::vector<Row> all = {heading("opt_group_modifiers"), switched_page("opt_group_challenges", "challenges", challenges_page), switched_page("opt_group_cheats", "cheats", cheats_page),
                            heading("opt_group_battles"),
                            battle_speed(),
                            toggle("opt_auto_flick", "opt_auto_flick_hint", "auto_flick", false),
                            toggle("opt_fast_cards", "opt_fast_cards_hint", "fast_cards", false),
                            toggle("opt_hp_bars", "opt_hp_bars_hint", "hp_bars", false),
                            toggle("opt_show_damage", "opt_show_damage_hint", "show_damage", false),
                            toggle("opt_show_stats", "opt_show_stats_hint", "show_stats", false),
                            toggle("opt_card_piles", "opt_card_piles_hint", "card_piles", card_piles::kOnByDefault),
                            toggle("opt_card_upgrades", "opt_card_upgrades_hint", "card_upgrades", true),
                            heading("opt_group_speech"),
                            toggle("opt_instant_text", "opt_instant_text_hint", "instant_text", false),
                            talk_on(),
                            heading("opt_group_start"),
                            toggle("opt_skip_fade", "opt_skip_fade_hint", "skip_fade", true),
                            toggle("opt_intro_skip", "opt_intro_skip_hint", "intro_skip", false),
                            toggle("opt_skip_opening", "opt_skip_opening_hint", "skip_opening", false)};
    add_shuffle(all);
    const bool map = level_page::wanted(), two = options::number("two_windows", windows::count() == 2);
    if (map || two) all.push_back(heading("opt_page_screen"));
    if (map) all.push_back(toggle("opt_level_map_all", "opt_level_map_all_hint", "level_map_all", false));
    if (two) all.push_back(toggle("pc_cut_top", "pc_cut_top_hint", "cut_top", true));
    return all;
}

}  // namespace desktop::mods_menu
