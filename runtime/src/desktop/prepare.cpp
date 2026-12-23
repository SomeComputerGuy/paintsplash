#include <cstdio>

#include "../gameid.h"
#include "../packs.h"
#include "../recomp/build_code.h"
#include "../recomp/loader.h"
#include "../runtime.h"
#include "../ui/texts.h"
#include "stage.h"

namespace desktop {

bool prepared(const std::string& game_dir, const std::string& code_dir) {
    packs::init(game_dir);
    const std::string key = recomp::code_cache_key(gameid::game_rpx_path(game_dir));
    return !key.empty() && recomp::code_cache_ready(code_dir, key);
}

ui::SetupPage preparing() {
    ui::SetupPage page;
    page.info = ui::text("compile_info");
    page.status = ui::text("compile_running");
    page.detail = ui::text("work_detail", {"0", "0", "00"});
    page.done = 0;
    page.buttons = {{ui::text("opt_cancel"), ui::Button::Red}};
    return page;
}

namespace {

Prepared stopped(Stage& stage, const std::string& why) {
    using ui::Button;
    ui::SetupPage page;
    page.words = why;
    page.info = ui::text("compile_info");
    page.buttons = {{ui::text("opt_remove_game"), Button::Red}, {ui::text("opt_quit"), Button::Cancel}, {ui::text("compile_continue"), Button::Main}};
    ui::Dialog sure;
    sure.title = ui::text("remove_game_title");
    sure.text = ui::text("remove_game_text");
    sure.buttons = {{ui::text("opt_cancel"), Button::Cancel}, {ui::text("remove_game_go"), Button::Red}};
    for (;;) {
        const int pressed = stage.ask(page);
        if (pressed == Stage::kClosed || pressed == 1) return Prepared::Quit;
        if (pressed == 2) return Prepared::Ready;
        if (pressed != 0) continue;
        const int answer = stage.ask(sure);
        if (answer == Stage::kClosed) return Prepared::Quit;
        if (answer == 1) return Prepared::Remove;
    }
}

}  // namespace

Prepared prepare(Stage& stage, const windows::Options& options, const std::string& game_dir, const std::string& code_dir) {
    packs::init(game_dir);
    const std::string key = recomp::code_cache_key(gameid::game_rpx_path(game_dir));
    if (!key.empty() && recomp::code_cache_ready(code_dir, key)) return Prepared::Ready;
    stage.use_look(game_dir);
    if (!stage.open(options)) {
        fprintf(stderr, "paintsplash: %s\n", SDL_GetError());
        return Prepared::Quit;
    }
    for (;;) {
        std::string error = key.empty() ? ui::text("pc_no_code") : "";
        Stage::Work result = Stage::Work::Done;
        if (!key.empty()) {
            recomp::begin_code_cache(code_dir);
            recomp::g_compile_cancel = false;
            std::vector<std::string> objects;
            bool finished = false;
            ui::SetupPage page;
            page.status = ui::text("compile_running");
            result = stage.work(page, {ui::text("compile_info"), ui::text("compile_stop_title"), ui::text("compile_stop_text"),
                [] { return recomp::g_compile_total ? recomp::g_compile_progress / 10000.0f : 0; },
                [&] {
                    error = recomp::compile_code(game_dir, code_dir, objects);
                    finished = error.empty() && recomp::finish_code_cache(code_dir, key, objects, error);
                }, [] { recomp::g_compile_cancel = true; }});
            if (finished && result == Stage::Work::Done) return Prepared::Ready;
        }
        if (result == Stage::Work::Closed) return Prepared::Quit;
        if (!error.empty()) LOG("[setup] %s", error.c_str());
        if (const Prepared next = stopped(stage, ui::text(result == Stage::Work::Cancelled ? "compile_cancelled" : "compile_failed", {error})); next != Prepared::Ready) return next;
    }
}

}  // namespace desktop
