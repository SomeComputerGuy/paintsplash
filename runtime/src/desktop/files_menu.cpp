#include "files_menu.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <future>

#include "../on_thread.h"
#include "backup.h"
#include "chooser.h"
#include "places.h"
#include "rows.h"

namespace desktop::files_menu {
namespace {

using namespace menu;
using backup::Found;
using backup::Parts;

const std::vector<SDL_DialogFileFilter> kZip = {{"Paint Splash .zip", "zip"}}, kBackup = {{".zip, .bin, .png", "zip;bin;png"}, {"*", "*"}};

std::future<std::function<void()>> g_job;
Parts g_parts, g_has;
Found g_found;
std::atomic<bool> g_stop{false};
bool g_looks = false;

bool stopped() { return g_stop; }

void part(ui::Dialog& d, const std::string& label, bool Parts::*which) {
    if (g_has.*which) d.toggles.push_back({label, g_parts.*which, [which](bool on) { g_parts.*which = on; }});
}

void choose_parts(ui::Dialog d, const char* go, std::function<void()> then) {
    if (d.toggles.empty()) return;
    d.buttons = {{text("opt_cancel"), ui::Button::Cancel}, {text(go), ui::Button::Normal}};
    g_view.ask(std::move(d), [then](int i) {
        if (i == 1) then();
    });
}

void write(const std::string& file) {
    work("backup_exporting", [file, parts = g_parts]() -> std::function<void()> {
        const std::string error = backup::write(file, parts);
        return [error, file] {
            tell_now(error.empty() ? text("backup_exported", {places::shown(file)}) : text("backup_failed", {error}), "backup_title");
        };
    });
}

void choose_file() {
    const std::string name = backup::name(g_parts);
    chooser::save(window(), text("backup_save_file"), kZip, name, [](const std::vector<std::string>& files) {
        namespace fs = std::filesystem;
        fs::path to = files[0];
        if (to.extension() != ".zip" && !places::in_flatpak()) to += ".zip";  // in a Flatpak a chosen file must keep its name
        write(to.string());
    });
}

void put_back(bool from_kept) {
    work("backup_importing", [parts = g_parts, from_kept]() -> std::function<void()> {
        std::vector<int> refused;
        const std::string error = backup::restore(parts, refused, from_kept);
        return [parts, refused, error] {
            static const char* const why[] = {"", "backup_states_older_app", "backup_states_newer_app", "backup_states_other_edition", "backup_states_damaged"};
            std::string said = error;
            const auto line = [&](const std::string& s) { said += (said.empty() ? "" : "\n") + s; };
            int no = 0;
            for (int n : refused) no += n;
            if (error.empty()) {
                if (parts.save) line(text("backup_imported_save"));
                if (parts.states && no < (int)g_found.slots.size()) line(text("backup_imported_states"));
                if (parts.settings) line(text("backup_imported_settings"));
            }
            for (int i = 1; i < 5 && i < (int)refused.size(); i++)
                if (refused[i]) line(text(why[i]));
            if (!backup::unfinished() && (!error.empty() || !(parts.save || parts.settings))) return tell_now(said, "backup_title");
            ask("backup_title", said + "\n" + text("backup_restarts"), {{text("res_restart_now"), ui::Button::Main}}, [](int) { want(Wish::Restart); });
        };
    });
}

void take(const cemu_save::Save& save);

std::vector<Row> which_save(const Found& found) {
    std::vector<Row> rows = {title("backup_cemu_choose")};
    for (const cemu_save::Save& s : found.saves)
        rows.push_back({.kind = Row::Open, .label = backup::day(s), .hint = s.account.empty() ? s.folder.string() : backup::whose(s), .act = [s](int) { take(s); }});
    if (found.cut_short) rows.push_back({.kind = Row::Note, .label = text("backup_cemu_limit")});
    return rows;
}

void show_found(const Found& found) {
    if (!found.error.empty()) return tell_now(found.error, "backup_title");
    if (!found.saves.empty()) return g_view.open([found] { return which_save(found); });
    g_found = found;
    g_has = g_parts = found.parts;
    const bool mine = backup::there().save;
    g_parts.save = found.parts.save && (!mine || !(found.parts.states || found.parts.settings));
    std::string slots;
    for (int n : g_found.slots) slots += (slots.empty() ? "" : ", ") + std::to_string(n);
    ui::Dialog d;
    d.title = text("backup_import_title");
    for (const std::string& line : {found.about, found.cut_short ? text("backup_cemu_limit") : "", g_has.save || g_has.settings ? text("backup_import_note") : ""})
        if (!line.empty()) d.text += (d.text.empty() ? "" : "\n\n") + line;
    part(d, text(mine ? "backup_import_save" : "backup_save"), &Parts::save);
    part(d, text("backup_import_states", {slots}), &Parts::states);
    part(d, text("backup_import_settings"), &Parts::settings);
    choose_parts(std::move(d), "backup_import_go", [] { put_back(false); });
}

void take(const cemu_save::Save& save) {
    work("backup_scanning", [save]() -> std::function<void()> {
        const Found found = backup::take(save);
        return [found] { show_found(found); };
    });
}

void look_at(const std::vector<std::string>& files) {
    work("backup_scanning", [files]() -> std::function<void()> {
        const Found found = backup::read(files, stopped);
        return [found] { show_found(found); };
    }, true);
}

void ask_cemu() {
    const auto home = browse::home();
    chooser::folder(window(), text("backup_cemu"), browse::Want::Folder, [](const std::vector<std::string>& chosen) {
        work("backup_scanning", [folder = chosen[0]]() -> std::function<void()> {
            const Found found = backup::read_cemu(folder, stopped);
            return [found] { show_found(found); };
        }, true);
    }, {{"Cemu", home / ".local/share/Cemu"}, {"Cemu (Flatpak)", home / ".var/app/info.cemu.Cemu/data/Cemu"}});
}

void ask_files() {
    ask("opt_import", text("backup_import_how"), {{text("opt_cancel"), ui::Button::Cancel}, {text("backup_choose_files")}}, [](int i) {
        if (i != 1) return;
        chooser::open(window(), text("backup_choose_files"), kBackup, browse::Want::FileOrFolder, look_at);
    });
}

std::vector<Row> restore_page() {
    return {title("opt_import"), {.kind = Row::Open, .label = text("backup_choose_files"), .act = [](int) { ask_files(); }},
            {.kind = Row::Open, .label = text("backup_cemu"), .hint = text("backup_cemu_hint"), .act = [](int) { ask_cemu(); }}};
}

void bring_back(const std::string& folder) {
    work("backup_scanning", [folder]() -> std::function<void()> {
        const Found found = backup::read_kept(folder);
        return [found] {
            if (!found.error.empty()) return tell_now(found.error, "backup_title");
            g_found = found;
            g_parts = {.save = true};
            put_back(true);
        };
    });
}

void restart_for(const char* task, const char* title) {
    if (places::later(task)) want(Wish::Restart);
    else tell_now(text("backup_failed", {text("files_not_written")}), title);
}

std::vector<Row> kept_page() {
    std::vector<Row> rows = {title("opt_kept_saves")};
    if (!backup::room_to_keep()) rows.push_back({.kind = Row::Note, .label = text("kept_saves_full")});
    for (const auto& k : backup::kept())
        rows.push_back({.kind = Row::Open, .label = k.when, .hint = k.about + (k.imported && !k.about.empty() ? "\n" : "") + (k.imported ? text("opt_import_aside") : ""), .act = [k](int) {
                            ask("kept_save_title", text("kept_save_text", {k.when}), {{text("opt_cancel"), ui::Button::Cancel}, {text("kept_save_go"), ui::Button::Main}}, [folder = k.folder](int i) {
                                if (i == 1) bring_back(folder);
                            });
                        }});
    if (rows.back().kind != Row::Open) rows.push_back({.kind = Row::Note, .label = text("kept_saves_none")});
    return rows;
}

}  // namespace

ui::Row back_up() {
    return {.kind = Row::Open, .label = text("opt_export"), .hint = text("opt_export_hint"), .act = [](int) {
                g_has = g_parts = backup::there();
                ui::Dialog d;
                d.title = text("opt_export");
                part(d, text("backup_save"), &Parts::save);
                part(d, text("backup_states", {std::to_string(backup::states_megabytes())}), &Parts::states);
                part(d, text("backup_import_settings"), &Parts::settings);
                choose_parts(std::move(d), "backup_save_file", choose_file);
            }};
}

ui::Row restore() {
    return {.kind = Row::Open, .label = text("opt_import"), .hint = text("opt_import_hint"), .act = [](int) { g_view.open(restore_page); }};
}

ui::Row kept_saves() {
    return {.kind = Row::Open, .label = text("opt_kept_saves"), .hint = text("opt_kept_saves_hint"), .act = [](int) { g_view.open(kept_page); }};
}

ui::Row new_game() {
    return {.kind = Row::Open, .label = text("opt_new_game"), .hint = text("opt_new_game_hint"), .act = [](int) {
                ask("new_game_title", text("new_game_text"), {{text("opt_cancel"), ui::Button::Cancel}, {text("new_game_go"), ui::Button::Main}}, [](int i) {
                    if (i != 1) return;
                    restart_for("new_game", "new_game_title");
                });
            }, .enabled = backup::there().save};
}

ui::Row delete_save() {
    return {.kind = Row::Delete, .label = text("opt_delete_save"), .hint = text("opt_delete_save_hint"), .values = {text("delete_save_go")}, .act = [](int) {
                sure("delete_save_title", text("delete_save_text"), "delete_save_go", [] {
                    restart_for("delete_save", "delete_save_title");
                });
            }, .enabled = backup::there().save || !backup::kept().empty()};
}

ui::Row remove_game() {
    return {.kind = Row::Delete, .label = text("opt_remove_game"), .hint = text("opt_remove_game_hint"), .values = {text("remove_game_go")}, .act = [](int) {
                sure("remove_game_title", text("remove_game_text"), "remove_game_go", [] {
                    restart_for("remove_game", "remove_game_title");
                });
            }};
}

void dropped(const std::vector<std::string>& files) {
    if (!g_job.valid() && !g_view.asking()) look_at(files);
}

void work(const char* status, std::function<std::function<void()>()> job, bool can_stop) {
    if (g_job.valid()) return;
    g_stop = g_looks = false;
    if (can_stop) ask(nullptr, text(status), {{text("opt_cancel"), ui::Button::Cancel}}, [](int) { g_stop = true; });
    else ask(nullptr, text(status), {}, nullptr);
    g_job = std::async(std::launch::async, std::move(job));
}

void look(std::function<std::function<void()>()> job) {
    if (g_job.valid()) return;
    g_stop = false;
    g_looks = true;
    g_job = on_thread(std::move(job));
    if (g_job.wait_for(std::chrono::milliseconds(150)) == std::future_status::ready) {
        if (const auto then = g_job.get()) then();
        return;
    }
    ask(nullptr, text("pick_late"), {{text("opt_cancel"), ui::Button::Cancel}}, [](int) { g_job = {}; });
}

void tick() {
    chooser::tick();
    if (!g_job.valid() || g_job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    const auto then = g_job.get();
    if (g_stop) return;
    g_view.dismiss();
    if (then) then();
}

void reset() {
    chooser::forget();
    g_stop = true;
    if (g_job.valid() && !g_looks) g_job.wait();
    g_job = {};
}

}  // namespace desktop::files_menu
