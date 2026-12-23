#include "stage.h"

#include <atomic>
#include <cstdlib>
#include <mutex>
#include <thread>

#include "../platform.h"
#include "../ui/texts.h"
#include "menu_audio.h"

namespace desktop {
namespace {

constexpr int kCovers = 4, kFrame = 16, kStick = 20000, kRest = 8000;

}  // namespace

bool Stage::open(const windows::Options& o) {
    if (window_) return true;
    window_ = SDL_CreateWindow("Paint Splash", o.width, o.height, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
    renderer_ = window_ ? SDL_CreateRenderer(window_, nullptr) : nullptr;
    if (!renderer_) {
        close();
        return false;
    }
    if (o.x != SDL_WINDOWPOS_CENTERED) SDL_SetWindowPosition(window_, o.x, o.y);
    if (o.fullscreen) SDL_SetWindowFullscreen(window_, true);
    painter_ = std::make_unique<SdlPainter>(renderer_);
    return true;
}

void Stage::close() {
    painter_.reset();
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);
    renderer_ = nullptr;
    window_ = nullptr;
    visible_ = false;
}

void Stage::draw(const ui::SetupPage& page) {
    if (!window_) return;
    int w = 0, h = 0;
    SDL_GetRenderOutputSize(renderer_, &w, &h);
    if (w <= 0 || h <= 0) return;
    canvas_.begin((float)w, (float)h);
    view_.draw(canvas_, page);
    painter_->paint(canvas_);
    if (&page != &last_) last_ = page;
    if (visible_) return;
    visible_ = true;
    SDL_ShowWindow(window_);
    for (int i = 0; i < kCovers; i++) {
        SDL_Delay(kFrame);
        painter_->paint(canvas_);
    }
    platform::shown_again();
}

int Stage::event(const SDL_Event& e, size_t buttons) {
    const auto point = [&](float x, float y) {
        const float density = SDL_GetWindowPixelDensity(window_);
        return view_.at(x * density, y * density);
    };
    const auto move = [&](int dx, int dy) { view_.focus = view_.neighbour(view_.focus, dx, dy); };
    const auto press = [&] { return view_.focus >= 0 && view_.focus < (int)buttons ? view_.focus : kNothing; };
    switch (e.type) {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED: return kClosed;
    case SDL_EVENT_MOUSE_MOTION:
        if (const int i = point(e.motion.x, e.motion.y); i >= 0 && view_.pressed < 0) view_.focus = i;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (e.button.button == SDL_BUTTON_LEFT && (view_.pressed = point(e.button.x, e.button.y)) >= 0) view_.focus = view_.pressed;
        break;
    case SDL_EVENT_MOUSE_BUTTON_UP: {
        const int was = view_.pressed;
        if (e.button.button == SDL_BUTTON_LEFT) view_.pressed = -1;
        if (e.button.button == SDL_BUTTON_LEFT && was >= 0 && point(e.button.x, e.button.y) == was) return was;
        break;
    }
    case SDL_EVENT_KEY_DOWN:
        switch (e.key.key) {
        case SDLK_LEFT: move(-1, 0); break;
        case SDLK_RIGHT: move(1, 0); break;
        case SDLK_UP: move(0, -1); break;
        case SDLK_DOWN: move(0, 1); break;
        case SDLK_TAB:
            if (buttons) view_.focus = (view_.focus + (e.key.mod & SDL_KMOD_SHIFT ? (int)buttons - 1 : 1)) % (int)buttons;
            break;
        case SDLK_F11: SDL_SetWindowFullscreen(window_, !(SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN)); break;
        case SDLK_RETURN:
            if (e.key.mod & SDL_KMOD_ALT) {
                SDL_SetWindowFullscreen(window_, !(SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN));
                break;
            }
            [[fallthrough]];
        case SDLK_KP_ENTER:
        case SDLK_SPACE:
            if (!e.key.repeat) return press();
            break;
        default: break;
        }
        break;
    case SDL_EVENT_GAMEPAD_ADDED: SDL_OpenGamepad(e.gdevice.which); break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (e.gaxis.axis != SDL_GAMEPAD_AXIS_LEFTX && e.gaxis.axis != SDL_GAMEPAD_AXIS_LEFTY) break;
        if (abs(e.gaxis.value) < kRest) axis_ = false;
        else if (abs(e.gaxis.value) > kStick && !axis_) {
            const int way = e.gaxis.value > 0 ? 1 : -1;
            axis_ = true;
            e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX ? move(way, 0) : move(0, way);
        }
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        switch (e.gbutton.button) {
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: move(-1, 0); break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: move(1, 0); break;
        case SDL_GAMEPAD_BUTTON_DPAD_UP: move(0, -1); break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: move(0, 1); break;
        case SDL_GAMEPAD_BUTTON_START: return press();
        default:
            if (controls::selects(controls::buttons(controls::describe(SDL_GetGamepadFromID(e.gbutton.which))), e.gbutton.button)) return press();
            break;
        }
        break;
    case SDL_EVENT_DROP_FILE:
        dropped_ = e.drop.data ? e.drop.data : "";
        return kDropped;
    default: break;
    }
    return kNothing;
}

void Stage::focus(const ui::SetupPage& page) {
    std::string now = page.title + page.text + page.problem;
    for (const ui::Button& b : page.buttons) now += "\n" + b.text;
    if (now == shown_) return;
    shown_ = now;
    view_.focus = page.buttons.empty() || page.buttons[0].look == ui::Button::Red ? -1 : 0;
    view_.pressed = -1;
}

int Stage::frame(const ui::SetupPage& page) {
    focus(page);
    int result = kNothing;
    SDL_Event e;
    while (result == kNothing && SDL_PollEvent(&e)) result = event(e, page.buttons.size());
    draw(page);
    if (!(SDL_GetWindowFlags(window_) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED | SDL_WINDOW_HIDDEN))) SDL_WaitEventTimeout(nullptr, kFrame);
    else SDL_Delay(100);
    return result;
}

int Stage::ask(const ui::SetupPage& page) {
    focus(page);
    draw(page);
    for (;;) {
        SDL_Event e;
        if (!SDL_WaitEvent(&e)) continue;
        int result = event(e, page.buttons.size());
        while (result == kNothing && SDL_PollEvent(&e)) result = event(e, page.buttons.size());
        if (result != kNothing) return result;
        draw(page);
    }
}

std::string Stage::choose(const ui::SetupPage& page, bool folder, bool& failed) {
    struct Choice {
        std::mutex mutex;
        bool done = false, failed = false;
        std::string path;
    };
    auto* shared = new std::shared_ptr<Choice>(std::make_shared<Choice>());
    const std::shared_ptr<Choice> choice = *shared;
    const auto chosen = [](void* data, const char* const* files, int) {
        auto* held = static_cast<std::shared_ptr<Choice>*>(data);
        {
            std::lock_guard lock((*held)->mutex);
            (*held)->failed = !files;
            if (files && files[0]) (*held)->path = files[0];
            (*held)->done = true;
        }
        delete held;
    };
    static const SDL_DialogFileFilter kinds[] = {{"Cemu .wua", "wua"}, {"*", "*"}};
    if (folder) SDL_ShowOpenFolderDialog(chosen, shared, window_, SDL_GetUserFolder(SDL_FOLDER_DOWNLOADS), false);
    else SDL_ShowOpenFileDialog(chosen, shared, window_, kinds, 2, SDL_GetUserFolder(SDL_FOLDER_DOWNLOADS), false);
    ui::SetupPage still = page;
    for (;;) {
        const int result = frame(still);
        std::lock_guard lock(choice->mutex);
        if (result == kClosed || choice->done) {
            failed = choice->failed;
            return choice->path;
        }
    }
}

Stage::Work Stage::work(ui::SetupPage page, const Job& job) {
    using ui::Button;
    std::atomic<bool> finished{false};
    std::thread thread([&] {
        job.work();
        finished = true;
    });
    const Uint64 start = SDL_GetTicks();
    const bool sounds = menu_audio::has_music(job.music);
    if (sounds) menu_audio::setup_music(job.music);
    Work result = Work::Done;
    bool asking = false;
    page.text = job.info;
    while (!finished) {
        const float done = job.progress();
        const int seconds = (int)((SDL_GetTicks() - start) / 1000);
        page.done = done;
        page.detail = ui::text("work_detail", {std::to_string((int)(done * 100)), std::to_string(seconds / 60), std::to_string(seconds % 60)});
        page.buttons = result == Work::Done ? std::vector<Button>{{ui::text("opt_cancel"), Button::Red}} : std::vector<Button>{};
        if (sounds && result == Work::Done) page.buttons.push_back(menu_audio::setup_button());
        ui::SetupPage question;
        question.title = job.stop_title;
        question.text = job.stop_text;
        question.buttons = {{ui::text("work_keep_going"), Button::Main}, {ui::text("work_stop"), Button::Red}};
        const int pressed = frame(asking ? question : page);
        if (result != Work::Done) continue;
        if (pressed == kClosed || (asking && pressed == 1)) {
            result = pressed == kClosed ? Work::Closed : Work::Cancelled;
            page.status = ui::text("compile_stopping");
            asking = false;
            job.cancel();
        } else if (pressed == 0) asking = !asking;
        else if (pressed == 1) menu_audio::toggle_setup_music(job.music);
    }
    thread.join();
    menu_audio::setup_music("");
    return result;
}

void Stage::hand_over(ui::SetupPage page) {
    if (!window_) return;
    view_.focus = -1;
    draw(page);
    SDL_SetWindowAlwaysOnTop(window_, true);
}

bool Stage::pass(const SDL_Event& e) { return !window_ || event(e, 0) != kClosed; }

windows::Options Stage::place(windows::Options o) const {
    if (!window_) return o;
    o.fullscreen = SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN;
    if (o.fullscreen) return o;
    SDL_GetWindowSize(window_, &o.width, &o.height);
    SDL_GetWindowPosition(window_, &o.x, &o.y);
    return o;
}

}  // namespace desktop
