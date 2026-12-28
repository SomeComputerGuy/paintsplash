#include "update_menu.h"

#include <algorithm>
#include <ctime>
#include <memory>

#include "../build_info.h"
#include "places.h"
#include "rows.h"
#include "updater.h"
#include "web.h"

namespace desktop::update_menu {
namespace {

using namespace menu;
using ui::Button;
using update::Found;

std::unique_ptr<updater::Search> g_search;

void offer(const update::Release& r) {
    const bool installs = updater::can_install();
    ui::Dialog q;
    q.title = updater::title(r);
    q.text = updater::about(r);
    q.buttons = {{text("update_notes")}, {text("cs_offer_later"), Button::Cancel}, {text(installs ? "update_go" : "pc_update_open"), Button::Main}};
    q.cancel = 1;
    g_view.ask(std::move(q), [r, installs](int i) {
        if (i == 0) {
            ui::Dialog notes;
            notes.title = text("update_notes");
            notes.text = r.notes;
            notes.buttons = {{text("opt_ok"), Button::Close}};
            notes.reader = true;
            g_view.ask(std::move(notes), [r](int) { offer(r); });
        } else if (i == 2 && !installs) SDL_OpenURL(updater::kPage);
        else if (i == 2) ask("update_saved_title", text("update_saved_text"), {{text("opt_back"), Button::Cancel}, {text("update_go"), Button::Main}}, [r](int go) {
            if (go != 1) return;
            updater::install_at_restart(r);
            want(Wish::Restart);
        });
    });
}

void check() {
    if (!web::available()) return tell_now(text("pc_update_curl", {updater::kPage}), "opt_check_updates");
    g_search = std::make_unique<updater::Search>(options::number(updater::kPre, 0) != 0);
    ask("opt_check_updates", text("update_looking"), {{text("opt_cancel"), Button::Cancel}}, [](int) { g_search.reset(); });
}

}  // namespace

std::vector<Row> rows() {
    if (places::by_launcher()) return {heading("opt_group_updates"), {.kind = Row::Note, .label = text("update_launcher")}};
    if (!updater::offered()) return {};
    return {heading("opt_group_updates"), toggle("opt_auto_update", "opt_auto_update_hint", updater::kAuto, false),
            {.kind = Row::Open, .label = text("opt_check_updates"), .hint = text("opt_check_updates_hint", {build::version()}), .act = [](int) { check(); }},
            toggle("opt_update_pre", "opt_update_pre_hint", updater::kPre, false)};
}

void tick() {
    if (!g_search || !g_search->finished()) return;
    const update_load::Check found = g_search->result();
    g_search.reset();
    g_view.dismiss();
    switch (found.seen) {
    case Found::Newer: return offer(found.release);
    case Found::Nothing: return tell_now(text("update_newest", {build::version()}), "opt_check_updates");
    case Found::NoFile: return tell_now(text("update_no_file", {found.release.version}), "opt_check_updates");
    case Found::Limited: return tell_now(text("update_limited", {std::to_string(std::max<int64_t>(1, (found.again - time(nullptr) + 59) / 60))}), "opt_check_updates");
    case Found::Unreadable: return tell_now(text("update_offline"), "opt_check_updates");
    }
}

void reset() { g_search.reset(); }

}  // namespace desktop::update_menu
