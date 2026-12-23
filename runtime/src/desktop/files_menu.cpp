#include "files_menu.h"

#include <chrono>
#include <filesystem>
#include <future>

#include "backup.h"
#include "chooser.h"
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

Row part(const char* name, bool Parts::*which, std::string label = "") {
    return {.kind = Row::Toggle, .label = label.empty() ? text(name) : label, .values = on_off(), .at = g_has.*which && g_parts.*which, .act = [which](int on) { g_parts.*which = on; },
            .enabled = g_has.*which};
}

void write(const std::string& file) {
    work("backup_exporting", [file, parts = g_parts]() -> std::function<void()> {
        const std::string error = backup::write(file, parts);
        return [error, file] {
            g_view.start(g_view.tab());
            tell_now(error.empty() ? text("backup_exported", {file}) : text("backup_failed", {error}));
        };
    });
}

std::vector<Row> back_up_page() {
    return {title("opt_export"), part("backup_save", &Parts::save), part("backup_states", &Parts::states, text("backup_states", {std::to_string(backup::states_megabytes())})),
            part("backup_import_settings", &Parts::settings),
            {.kind = Row::Open, .label = text("backup_save_file"), .act = [](int) {
                 const std::string name = backup::name(g_parts);
                 chooser::save(window(), kZip, name, [name](bool opened, const std::vector<std::string>& files) {
                     namespace fs = std::filesystem;
                     if (opened && files.empty()) return;
                     fs::path to = opened ? fs::path(files[0]) : fs::path(SDL_GetUserFolder(SDL_FOLDER_HOME)) / name;
                     if (to.extension() != ".zip") to += ".zip";
                     write(to.string());
                 });
             }, .enabled = g_parts.any()}};
}

void put_back() {
    work("backup_importing", [parts = g_parts]() -> std::function<void()> {
        std::vector<int> refused;
        const std::string error = backup::restore(parts, refused);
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
            g_view.start(g_view.tab());
            if (!error.empty() || !(parts.save || parts.settings)) return tell_now(said);
            ask("opt_import", said + "\n\n" + text("backup_restarts"), {{text("opt_ok"), ui::Button::Main}}, [](int) { want(Wish::Restart); });
        };
    });
}

std::vector<Row> found_page() {
    std::string slots;
    for (int n : g_found.slots) slots += (slots.empty() ? "" : ", ") + std::to_string(n);
    std::vector<Row> rows = {title("backup_import_title")};
    if (g_has.save) rows.push_back(part("backup_import_save", &Parts::save));
    if (g_has.states) rows.push_back(part("", &Parts::states, text("backup_import_states", {slots})));
    if (g_has.settings) rows.push_back(part("backup_import_settings", &Parts::settings));
    rows.push_back({.kind = Row::Note, .label = text("backup_import_note")});
    rows.push_back({.kind = Row::Open, .label = text("backup_import_go"), .act = [](int) { put_back(); }, .enabled = g_parts.any()});
    return rows;
}

void show_found(const Found& found) {
    if (!found.error.empty()) return tell_now(found.error);
    g_found = found;
    g_has = g_parts = found.parts;
    g_parts.save = found.parts.save && (!backup::there().save || !(found.parts.states || found.parts.settings));
    g_view.open(found_page);
}

void look_at(const std::vector<std::string>& files) {
    work("backup_scanning", [files]() -> std::function<void()> {
        const Found found = backup::read(files);
        return [found] { show_found(found); };
    });
}

std::vector<Row> restore_page() {
    std::vector<Row> rows = {title("opt_import"), {.kind = Row::Note, .label = text("backup_import_how")},
                             {.kind = Row::Open, .label = text("backup_choose_files"), .act = [](int) {
                                  chooser::open(window(), kBackup, true, [](bool opened, const std::vector<std::string>& files) {
                                      if (!opened) tell_now(text("pc_drop_file"));
                                      else if (!files.empty()) look_at(files);
                                  });
                              }}};
    const auto kept = backup::kept();
    if (!kept.empty()) rows.push_back(heading("opt_import_aside"));
    for (const auto& k : kept)
        rows.push_back({.kind = Row::Open, .label = k.when.empty() ? text("backup_name_save") : k.when, .act = [folder = k.folder](int) {
                            work("backup_scanning", [folder]() -> std::function<void()> {
                                const Found found = backup::read_kept(folder);
                                return [found] {
                                    show_found(found);
                                    g_parts.save = true;
                                    g_view.refill();
                                };
                            });
                        }});
    return rows;
}

}  // namespace

ui::Row back_up() {
    return {.kind = Row::Open, .label = text("opt_export"), .hint = text("opt_export_hint"), .act = [](int) {
                g_has = g_parts = backup::there();
                g_view.open(back_up_page);
            }};
}

ui::Row restore() { return page("opt_import", text("opt_import_hint"), restore_page); }

ui::Row delete_save() {
    return {.kind = Row::Delete, .label = text("opt_delete_save"), .hint = text("opt_delete_save_hint"), .values = {text("delete_save_go")}, .act = [](int) {
                sure("delete_save_title", text("delete_save_text"), "delete_save_go", [] {
                    options::set("at_start", "delete_save");
                    want(Wish::Restart);
                });
            }, .enabled = backup::there().save || !backup::kept().empty()};
}

ui::Row remove_game() {
    return {.kind = Row::Delete, .label = text("opt_remove_game"), .hint = text("opt_remove_game_hint"), .values = {text("remove_game_go")}, .act = [](int) {
                sure("remove_game_title", text("remove_game_text"), "remove_game_go", [] {
                    options::set("at_start", "remove_game");
                    want(Wish::Restart);
                });
            }};
}

void dropped(const std::vector<std::string>& files) {
    if (!g_job.valid() && !g_view.asking()) look_at(files);
}

void work(const char* status, std::function<std::function<void()>()> job) {
    if (g_job.valid()) return;
    ask(nullptr, text(status), {}, nullptr);
    g_job = std::async(std::launch::async, std::move(job));
}

void tick() {
    chooser::tick();
    if (!g_job.valid() || g_job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    g_view.dismiss();
    g_job.get()();
}

void reset() {
    chooser::forget();
    if (g_job.valid()) g_job.wait();
    g_job = {};
}

}  // namespace desktop::files_menu
