#include "best_menu.h"

#include "../best_settings.h"
#include "desktop.h"
#include "rows.h"

namespace desktop::best_menu {
namespace {

using namespace menu;
using best_settings::State;
using ui::Button;

struct Named {
    const char *option, *label;
    int usual;
    std::vector<const char*> values;  // none: a resolution
};
const std::vector<Named> kNamed = {{"res_scale", "res_group_tv", 0, {}}, {"res_scale_drc", "res_group_pad", 0, {}}, {"shadows", "opt_shadows", 2, {"opt_off", "opt_shadows_near", "opt_shadows_all"}},
                                   {"depth_of_field", "opt_depth_of_field", 1, {"opt_off", "opt_on"}}, {"edge_smoothing", "opt_edge_smoothing", 1, {"opt_off", "opt_on"}},
                                   {"aniso", "opt_aniso", 0, {"opt_off", "opt_on"}}, {"sharp_shadows", "opt_sharp_shadows", 0, {"opt_off", "opt_on"}}};

std::string (*g_scale_name)(int, int) = nullptr;
bool g_running = false;

std::string value_name(const Named& n, int value) {
    if (n.values.empty()) return g_scale_name(value, n.option == std::string("res_scale") ? 720 : 480);
    return text(n.values[(size_t)std::clamp(value, 0, (int)n.values.size() - 1)]);
}

ui::Dialog running(const best_settings::Report& r) {
    ui::Dialog q;
    q.title = text("opt_best");
    q.text = text("best_running", {std::to_string(r.percent), std::to_string(r.left)});
    q.buttons = {{text("work_stop"), Button::Red}};
    return q;
}

void start() {
    best_settings::Values now;
    for (const Named& n : kNamed) now[n.option] = options::number(n.option, n.usual);
    if (!best_settings::start(now, windows::count() == 2)) return tell_now(text("best_failed"), "opt_best");
    g_running = true;
    g_view.ask(running(best_settings::report()), [](int) { reset(); });
}

void show(const best_settings::Report& r) {
    const std::string fps = std::to_string(r.fps);
    switch (r.state) {
    case State::Same: return tell_now(text("best_same", {fps}), "opt_best");
    case State::Processor: return tell_now(text("best_processor", {fps}), "opt_best");
    case State::Later: return tell_now(text("best_later"), "opt_best");
    case State::Idle: return;
    case State::Lightest:
        if (r.values.empty()) return tell_now(text("best_lightest_same", {fps}), "opt_best");
        break;
    case State::Found: break;
    default: return tell_now(text("best_failed"), "opt_best");
    }
    std::string words = text(r.state == State::Found ? "best_found" : "best_lightest", {fps}) + "\n";
    for (const Named& n : kNamed)
        if (const auto it = r.values.find(n.option); it != r.values.end())
            words += "\n" + text("best_line", {text(n.label), value_name(n, it->second), value_name(n, options::number(n.option, n.usual))});
    ask("opt_best", words, {{text("best_keep"), Button::Cancel}, {text("best_use"), Button::Main}}, [r](int i) {
        if (i != 1) return;
        for (const auto& [name, value] : r.values) options::set(name, value);
        g_view.refill();
    });
}

}  // namespace

ui::Row row(std::string (*scale_name)(int percent, int lines)) {
    g_scale_name = scale_name;
    return {.kind = Row::Open, .label = text("opt_best"), .hint = text("opt_best_hint"), .act = [](int) {
                ask("opt_best", text("best_ask", {std::to_string(best_settings::report().fps)}), {{text("opt_cancel"), Button::Cancel}, {text("best_go"), Button::Main}}, [](int i) {
                    if (i == 1) start();
                });
            }};
}

void tick() {
    if (!g_running) return;
    const best_settings::Report r = best_settings::report();
    if (r.state == State::Running) {
        if (g_view.asking()) g_view.say(running(r));
        return;
    }
    reset();
    g_view.dismiss();
    show(r);
}

void reset() {
    if (std::exchange(g_running, false)) best_settings::stop();
}

}  // namespace desktop::best_menu
