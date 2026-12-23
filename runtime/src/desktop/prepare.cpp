#include "../gameid.h"
#include "../packs.h"
#include "../recomp/build_code.h"
#include "../recomp/loader.h"
#include "../runtime.h"
#include "../ui/texts.h"
#include "menu_audio.h"
#include "stage.h"

namespace desktop {

bool prepared(const std::string& game_dir, const std::string& code_dir) {
    packs::init(game_dir);
    const std::string key = recomp::code_cache_key(gameid::game_rpx_path(game_dir));
    return !key.empty() && recomp::code_cache_ready(code_dir, key);
}

ui::SetupPage preparing(const std::string& game_dir) {
    ui::SetupPage page;
    page.text = ui::text("compile_info");
    page.status = ui::text("compile_running");
    page.detail = ui::text("work_detail", {"0", "0", "0"});
    page.done = 0;
    page.buttons = {{ui::text("opt_cancel"), ui::Button::Red}};
    if (menu_audio::has_music(game_dir)) page.buttons.push_back(menu_audio::setup_button());
    return page;
}

Prepared prepare(Stage& stage, const windows::Options& options, const std::string& game_dir, const std::string& code_dir, std::string& error) {
    packs::init(game_dir);
    const std::string key = recomp::code_cache_key(gameid::game_rpx_path(game_dir));
    if (key.empty()) {
        error = ui::text("pc_no_code");
        return Prepared::Failed;
    }
    if (recomp::code_cache_ready(code_dir, key)) return Prepared::Ready;
    if (!stage.open(options)) {
        error = SDL_GetError();
        return Prepared::Failed;
    }
    recomp::begin_code_cache(code_dir);
    std::vector<std::string> objects;
    bool finished = false;
    ui::SetupPage page;
    page.status = ui::text("compile_running");
    const Stage::Work result = stage.work(page, {ui::text("compile_info"), ui::text("compile_stop_title"), ui::text("compile_stop_text"),
        [] { return recomp::g_compile_total ? recomp::g_compile_progress / 10000.0f : 0; },
        [&] {
            error = recomp::compile_code(game_dir, code_dir, objects);
            finished = error.empty() && recomp::finish_code_cache(code_dir, key, objects, error);
        }, [] { recomp::g_compile_cancel = true; }, game_dir});
    if (result != Stage::Work::Done) return Prepared::Stopped;
    return finished ? Prepared::Ready : Prepared::Failed;
}

}  // namespace desktop
