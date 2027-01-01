#include "folders_menu.h"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>

#include "../kept_saves.h"
#include "../runtime.h"
#include "chooser.h"
#include "desktop.h"
#include "files_menu.h"
#include "places.h"
#include "rows.h"

namespace desktop::folders_menu {
namespace {

namespace fs = std::filesystem;
using namespace menu;
using folders::Fit;
using folders::Kind;
using places::shown;
using ui::Button;

void start_again(const folders::Job& job) {
    if (!places::all().want(job)) return tell_now(text("folder_not_saved"));
    want(Wish::Restart);
}

using Then = std::function<void()>;

Then tell(const std::string& words) {
    return [words] { tell_now(words); };
}

Then ask_change(const std::string& words, std::vector<Button> buttons, std::vector<folders::Job> jobs, const char* head = "folder_change_title", int first = -1) {
    buttons.insert(buttons.begin(), {text("opt_cancel"), Button::Cancel});
    return [=] {
        ask(head, words + "\n\n" + text("folder_restart"), buttons, [jobs](int i) {
            if (i >= 1 && i <= (int)jobs.size()) start_again(jobs[(size_t)i - 1]);
        }, first);
    };
}

// These look at both folders, on a thread of files_menu
Then change(Kind kind, const fs::path& to) {
    const folders::Places& all = places::all();
    const fs::path now = all.at(kind);
    const Fit fit = all.fit(kind, to);
    if (fit != Fit::Good) return tell(text(fit == Fit::Same ? "folder_same" : fit == Fit::Inside ? "folder_inside" : "folder_read_only", {shown(to.parent_path())}));
    std::error_code e;
    const bool there = folders::holds(kind, to), mine = folders::holds(kind, now);
    const folders::Job use{kind, false, to}, copy{kind, true, to};
    if (kind == Kind::Game && !there && fs::exists(to, e) && !fs::is_empty(to, e)) return tell(text("folder_other_files", {shown(to)}));
    if (!there && !mine) return ask_change(text("folder_use", {shown(to)}), {{text("folder_change"), Button::Normal}}, {use});
    if (!there) {
        const std::string size = std::to_string((folders::size_of(kind, now) + (1 << 20) - 1) >> 20);
        const bool stays = kind != Kind::Game || all.ours(now);
        return ask_change(text("folder_use", {shown(to)}) + "\n\n" + text("folder_copied", {size}) + " " + text(stays ? "folder_old_stay" : "folder_own_stay", {shown(now)}),
                          {{text("folder_change"), Button::Normal}}, {copy});
    }
    if (!mine) return ask_change(text("folder_there_only", {shown(to), places::day(folders::changed(kind, to))}), {{text("folder_use_those"), Button::Normal}}, {use});
    const int64_t a = folders::changed(kind, to), b = folders::changed(kind, now);
    const auto day = [](int64_t at, int64_t other) { return folders::newer(at, other) ? text("folder_newer", {places::day(at)}) : places::day(at); };
    return ask_change(text("folder_there", {shown(to), day(a, b), day(b, a), shown(now)}),
                      {{text("folder_use_those"), Button::Normal}, {text("folder_copy_mine"), Button::Normal}}, {use, copy}, "folder_both_title", 0);
}

Then change_game(const fs::path& chosen) {
    const folders::Places& all = places::all();
    for (const fs::path& game : {chosen, all.in(Kind::Game, chosen)}) {
        if (!folders::holds(Kind::Game, game)) continue;
        if (folders::same(game, all.at(Kind::Game))) return tell(text("folder_same"));
        if (!of_game(game.string())) return tell(text("pc_wrong_game"));
        return ask_change(text("folder_game_there", {shown(game), shown(all.at(Kind::Game))}), {{text("folder_use_those"), Button::Normal}}, {{Kind::Game, false, game}});
    }
    return change(Kind::Game, all.in(Kind::Game, chosen));
}

void choose(Kind kind) {
    const bool game = kind == Kind::Game;
    chooser::folder(window(), text("folder_choose"), game ? browse::Want::Folder : browse::Want::NewPlace, [kind](const std::vector<std::string>& chosen) {
        files_menu::look([kind, at = fs::path(chosen[0])] {
            const fs::path base = folders::base_of(kind, at);
            if (kind == Kind::Save && kept_saves::is_earlier(base)) return Then([base] { files_menu::dropped({base.string()}); });
            return kind == Kind::Game ? change_game(base) : change(kind, places::all().in(kind, base));
        });
    }, game && places::in_flatpak() ? chooser::Also{{"PaintSplash", browse::backups()}} : chooser::Also{});
}

void open_folder(Kind kind) {
    std::error_code e;
    fs::path at = places::all().at(kind);
    if (browse::away(at)) return tell_now(text("folder_not_opened"));
    if (!fs::is_directory(at, e)) at = at.parent_path();
    std::string address = "file://";
    const std::string path = fs::absolute(at, e).generic_string();
    if (!path.starts_with('/')) address += '/';
    for (const unsigned char c : path) {
        char out[4];
        snprintf(out, sizeof out, isalnum(c) || strchr("/:-_.~", c) ? "%c" : "%%%02X", c);
        address += out;
    }
    if (!SDL_OpenURL(address.c_str())) tell_now(text("folder_not_opened"));
}

void show(Kind kind) {
    std::vector<Button> buttons = {{text("opt_cancel"), Button::Cancel}, {text("folder_open"), Button::Normal}};
    const bool custom = places::all().custom(kind);
    if (custom) buttons.push_back({text("folder_usual"), Button::Normal});
    buttons.push_back({text("folder_choose"), Button::Normal});
    ask_titled(places::label(kind), text("folder_now", {shown(places::all().at(kind))}), buttons, [kind, custom](int i) {
        if (i == 1) open_folder(kind);
        else if (i == 2 && custom) files_menu::look([kind, usual = places::all().standard(kind)] { return kind == Kind::Game ? change_game(usual.parent_path()) : change(kind, usual); });
        else if (i >= 2) choose(kind);
    });
}

std::vector<Row> page() {
    std::vector<Row> rows = {title("folders_title")};
    if (!places::portable().empty() && !places::by_launcher()) rows.push_back({.kind = Row::Note, .label = text("portable_on", {shown(places::portable())})});
    if (places::from_hidden_copy()) rows.push_back({.kind = Row::Note, .label = text("portable_hidden")});
    for (int k = 0; k < folders::kKinds; k++) {
        const Kind kind = (Kind)k;
        const fs::path at = kind == Kind::Game ? fs::path(config::game_dir) : places::all().at(kind);
        rows.push_back({.kind = Row::Open, .label = places::label(kind), .hint = shown(at), .act = [kind](int) { show(kind); }, .enabled = folders::same(at, places::all().at(kind))});
    }
    const auto old = places::all().old();
    if (!old.empty()) rows.push_back(heading("folder_old"));
    for (const folders::Old& o : old) {
        if (o.newer) {
            rows.push_back({.kind = Row::Open, .label = places::label(o.kind), .hint = text("folder_newer_files", {shown(o.at)}), .act = [o](int) { files_menu::look([o] { return change(o.kind, o.at); }); }});
            continue;
        }
        rows.push_back({.kind = Row::Delete, .label = places::label(o.kind), .hint = shown(o.at), .values = {text("delete_save_go")}, .act = [o](int) {
                            sure("folder_old_title", text("folder_old_text", {shown(o.at)}), "delete_save_go", [o] {
                                files_menu::work("folder_deleting", [o]() -> std::function<void()> {
                                    const bool ok = folders::remove(o.kind, o.at);
                                    return [o, ok] {
                                        if (ok) places::all().drop_old(o);
                                        g_view.refill();
                                        if (!ok) tell_now(text("pc_not_deleted"));
                                    };
                                });
                            });
                        }});
    }
    return rows;
}

}  // namespace

ui::Row row() { return menu::page("folders_title", text("folders_hint"), page); }

}  // namespace desktop::folders_menu
