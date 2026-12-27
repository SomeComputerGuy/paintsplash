#include "file_check.h"

#include "../platform.h"
#include "../ui/texts.h"

namespace desktop {

using ui::Button;
using ui::text;

FileCheck::FileCheck(const std::string& game) : thread_([this, game] {
    platform::set_thread_name("check");
    found_ = game_check::check(game, true, [this](uint64_t done, uint64_t total) {
        done_ = done;
        total_ = total;
        return !stop_;
    });
    finished_ = true;
}) {}

FileCheck::~FileCheck() {
    stop();
    thread_.join();
}

ui::Dialog FileCheck::running() const {
    ui::Dialog q;
    q.title = text("opt_check_files");
    q.text = text("check_running");
    if (const uint64_t total = total_) q.text += "\n\n" + text("extract_detail_short", {std::to_string(done_ >> 20), std::to_string(total >> 20)});
    q.buttons = {{text("work_stop"), Button::Red}};
    return q;
}

ui::Dialog FileCheck::result() const {
    const bool whole = found_.complete(), same = whole && (found_.known ? found_.same : !found_.changed);
    ui::Dialog q;
    q.title = text(whole ? "opt_check_files" : "check_incomplete");
    q.text = whole ? text(same ? "check_ok" : "check_changed", {std::to_string(found_.listed)}) : faults(found_) + "\n\n" + text("check_repair");
    q.buttons = {{text("opt_ok"), Button::Close}};
    if (!same) q.buttons.push_back({text("check_import"), whole ? Button::Normal : Button::Main});
    if (whole) q.first = 0;
    return q;
}

std::string faults(const game_check::Result& r) {
    if (!r.list) return text("check_no_list");
    std::string words = r.missing ? text("check_missing", {std::to_string(r.missing), std::to_string(r.listed)}) : "";
    if (r.damaged) words += (words.empty() ? "" : "\n") + text("check_damaged", {std::to_string(r.damaged)});
    return words;
}

}  // namespace desktop
