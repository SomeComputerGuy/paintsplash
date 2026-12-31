#include "mods_menu.h"

#include <cstring>
#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <random>
#include <string_view>

#include "../card_piles.h"
#include "../card_shuffle.h"
#include "chooser.h"
#include "desktop.h"
#include "files_menu.h"
#include "level_page.h"
#include "mods.h"
#include "rows.h"

namespace desktop::mods_menu {
namespace {

using namespace menu;

const std::vector<SDL_DialogFileFilter> kArchives = {{".zip, .rar, .7z", "zip;rar;7z"}, {"*", "*"}};

void bring_in(const std::vector<std::string>& files) {
    files_menu::work("packs_importing", [files]() -> std::function<void()> {
        std::string good, bad;
        for (const std::string& f : files) {
            std::string error;
            for (const std::string& name : mods::import(f, error)) good += "\n• " + name;
            if (!error.empty()) bad += "\n• " + std::filesystem::path(f).filename().string() + ": " + error;
        }
        return [good, bad] {
            g_view.refill();
            ask("opt_packs", (good.empty() ? "" : text("packs_imported") + good) + (good.empty() || bad.empty() ? "" : "\n\n") + (bad.empty() ? "" : text("packs_import_failed") + bad),
                {{text("opt_ok"), ui::Button::Close}}, nullptr);
        };
    });
}

std::vector<Row> details(const std::string& folder) {
    for (const mods::Pack& p : mods::all()) {
        if (p.folder != folder) continue;
        const mods::About a = mods::about(p);
        std::vector<Row> rows = {{.kind = Row::Title, .label = a.name}};
        if (!a.description.empty()) rows.push_back({.kind = Row::Note, .label = a.description});
        std::string words = a.summary();
        if (a.patches) words += "\n" + text("packs_groups", {std::to_string(a.groups), std::to_string(a.other_groups)});
        if (!a.versions.empty()) words += "\n" + text("packs_versions", {a.versions});
        if (a.added) words += "\n" + ui::count_text("packs_added", a.added);
        for (const std::string& f : a.added_files) words += "\n   " + f;
        for (const std::string& u : a.unsupported) words += "\n" + text("packs_unsupported", {u});
        for (const std::string& n : a.notes) words += "\n" + n;
        words += "\n" + text("packs_folder", {folder});
        rows.push_back({.kind = Row::Note, .label = words});
        rows.push_back(heading("opt_group_delete"));
        rows.push_back({.kind = Row::Delete, .label = text("packs_delete"), .values = {text("delete_save_go")}, .act = [folder, name = a.name](int) {
                            ask_titled(name, text("packs_delete_confirm"), {{text("opt_cancel"), ui::Button::Cancel}, {text("packs_delete"), ui::Button::Red}}, [folder](int i) {
                                if (i != 1) return;
                                mods::remove(folder);
                                g_view.input(ui::Input::Back);
                            });
                        }});
        return rows;
    }
    return {title("opt_packs")};
}

void order(std::vector<Row>& rows, const std::vector<mods::Pack>& packs, const std::map<std::string, std::string>& names) {
    std::vector<std::string> numbers;
    for (size_t i = 0; i < packs.size(); i++) numbers.push_back(std::to_string(i + 1));
    rows.push_back(heading("packs_order"));
    rows.push_back({.kind = Row::Note, .label = text("packs_order_note")});
    for (int i = 0; i < (int)packs.size(); i++) {
        std::string over;
        for (int j = 0; j < i; j++)
            if (const int n = mods::same_files(packs[i].folder, packs[j].folder))
                over += (over.empty() ? "" : ", ") + ui::count_text("packs_order_files", n, {names.at(packs[j].folder), std::to_string(n)});
        rows.push_back({.kind = Row::Choice, .label = names.at(packs[i].folder), .hint = over.empty() ? "" : text("packs_order_over", {over}), .values = numbers, .at = i,
                        .act = [folder = packs[i].folder, i](int to) {
                            mods::move(folder, to);
                            g_view.shift(to - i);
                        }, .wrap = false});
    }
}

std::vector<Row> packs_page() {
    std::vector<Row> rows = {title("opt_packs"), {.kind = Row::Note, .label = text("packs_about")},
                             {.kind = Row::Open, .label = text("packs_import"), .hint = text("packs_import_hint"), .act = [](int) {
                                  chooser::open(window(), kArchives, true, [](bool opened, const std::vector<std::string>& files) {
                                      if (!opened) tell_now(text("pc_drop_file"));
                                      else if (!files.empty()) bring_in(files);
                                  });
                              }}};
    std::vector<mods::Pack> packs = mods::all();
    std::vector<mods::Pack> listed = packs;
    std::sort(listed.begin(), listed.end(), [](const mods::Pack& a, const mods::Pack& b) { return a.folder < b.folder; });
    if (packs.empty()) rows.push_back({.kind = Row::Note, .label = text("packs_none")});
    std::map<std::string, std::string> names;
    for (const mods::Pack& p : listed) {
        const mods::About a = mods::about(p);
        names[p.folder] = a.name;
        rows.push_back({.kind = Row::Toggle, .label = a.name, .hint = a.summary(), .values = on_off(), .at = p.on, .act = [f = p.folder](int on) { mods::set_on(f, on); }});
        for (const mods::Category& c : a.categories) {
            const auto at = std::find(c.presets.begin(), c.presets.end(), c.active);
            if (p.on) rows.push_back({.kind = Row::Choice, .label = c.name.empty() ? text("packs_preset") : c.name, .values = c.presets, .at = at == c.presets.end() ? 0 : (int)(at - c.presets.begin()),
                                      .act = [f = p.folder, c](int i) { mods::choose(f, c.name, c.presets[i]); }, .indent = true});
        }
        rows.push_back({.kind = Row::Open, .label = text("packs_details"), .act = [f = p.folder](int) { g_view.open([f] { return details(f); }); }, .indent = true});
    }
    std::erase_if(packs, [](const mods::Pack& p) { return !p.on; });
    if (packs.size() >= 2) order(rows, packs, names);
    if (mods::pending().empty()) return rows;
    rows.push_back({.kind = Row::Note, .label = text("packs_restart_note") + (mods::states_lost() ? "\n\n" + text("packs_states_note") : "")});
    rows.push_back({.kind = Row::Open, .label = text("packs_restart"), .act = [](int) { want(Wish::Restart); }});
    return rows;
}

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
    const auto packs = mods::all();
    const int on = (int)std::count_if(packs.begin(), packs.end(), [](const mods::Pack& p) { return p.on; });
    Row open = page("opt_packs", text("opt_packs_hint"), packs_page);
    if (on) open.values = {text("packs_on_count", {std::to_string(on)})};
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
    if (options::number("two_windows", windows::count() == 2)) {
        all.push_back(heading("opt_page_screen"));
        if (level_page::wanted()) all.push_back(toggle("opt_level_map_all", "opt_level_map_all_hint", "level_map_all", false));
        all.push_back(toggle("pc_cut_top", "pc_cut_top_hint", "cut_top", true));
    }
    all.insert(all.end(), {heading("opt_group_third_party"), {.kind = Row::Note, .label = text("third_party_deprecated")}, open});
    return all;
}

bool dropped(const std::vector<std::string>& files) {
    if (g_view.asking()) return false;
    bring_in(files);
    return true;
}

bool ask_restart(std::function<void()> later) {
    static std::string asked;
    const std::string pending = mods::pending();
    if (pending.empty() || pending == asked) return false;
    asked = pending;
    ask("opt_packs", text("packs_restart_ask") + (mods::states_lost() ? "\n\n" + text("packs_states_note") : ""),
        {{text("res_restart_later"), ui::Button::Normal}, {text("packs_restart"), ui::Button::Main}}, [later](int i) {
            if (i == 1) want(Wish::Restart);
            else later();
        });
    return true;
}

}  // namespace desktop::mods_menu
