#include "speaker_menu.h"

#include <utility>

#include "../speaker_test.h"
#include "menu_audio.h"
#include "rows.h"

namespace desktop::speaker_menu {
namespace {

using namespace menu;

bool g_running = false;

ui::Dialog dialog() {
    const char* const names[] = {"", "speaker_front_left", "speaker_centre", "speaker_front_right", "speaker_back_right", "speaker_back_left", "speaker_bass", "speaker_left", "speaker_right"};
    const int now = std::max(speaker_test::playing(), 0);
    ui::Dialog q;
    q.title = text("opt_speaker_test");
    q.text = now ? text(names[now]) : "";
    q.buttons = {{text("work_stop"), ui::Button::Red}};
    return q;
}

void start() {
    g_running = true;
    menu_audio::music(false);
    speaker_test::start();
    g_view.ask(dialog(), [](int) {
        reset();
        menu_audio::music(true);
    });
}

}  // namespace

ui::Row row() {
    return {.kind = Row::Open, .label = text("opt_speaker_test"), .hint = text("opt_speaker_test_hint"), .act = [](int) { start(); }};
}

void tick() {
    if (!g_running) return;
    if (speaker_test::playing() != speaker_test::kOver) {
        if (g_view.asking()) g_view.say(dialog());
        return;
    }
    reset();
    g_view.dismiss();
    menu_audio::music(true);
}

void reset() {
    if (std::exchange(g_running, false)) speaker_test::stop();
}

}  // namespace desktop::speaker_menu
