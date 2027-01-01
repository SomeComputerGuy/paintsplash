#include "stage.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <utility>

#include "../build_info.h"
#include "../deep_thread.h"
#include "../platform.h"
#include "../runtime.h"
#include "../ui/texts.h"
#include "browse.h"
#include "menu_audio.h"
#include "options.h"

extern "C" const char paintsplash_licenses[], paintsplash_licenses_end[];

namespace desktop {
namespace {

constexpr int kCovers = 4, kFrame = 16, kIdle = 500, kStick = 20000, kRest = 8000, kTrigger = 16384, kFade = 400, kWheel = 3, kDrag = 10;
constexpr Uint64 kUnseen = 1000, kSeen = 1000;  // ms: a wait shorter than the first shows no page, and one that came stays for the second
constexpr Uint64 kRepeatAfter = 400, kRepeatEvery = 80;
constexpr int kL = 4, kR = 5;  // their places among controls::kBits
constexpr ui::Color kDim = 0x99203448;
constexpr const char *kStarted = "PAINTSPLASH_SETUP_START", *kMusic = "PAINTSPLASH_SETUP_MUSIC";

long long now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

long long taken(const char* name) {
    const char* v = getenv(name);
    const long long n = v ? atoll(v) : 0;
    unsetenv(name);
    return n;
}

bool of_page(SDL_Keycode key) {
    constexpr SDL_Keycode kOwn[] = {SDLK_LEFT, SDLK_RIGHT, SDLK_UP, SDLK_DOWN, SDLK_TAB, SDLK_ESCAPE, SDLK_F11, SDLK_RETURN, SDLK_KP_ENTER, SDLK_SPACE};
    return std::find(std::begin(kOwn), std::end(kOwn), key) != std::end(kOwn);
}

void turn_music(const controls::ButtonMap& map, int code) {
    if (code == map.code[kL] || code == map.code[kR]) menu_audio::setup_music_step(code == map.code[kR]);
}

void say(std::string words) {
    std::replace(words.begin(), words.end(), '\n', ' ');
    printf("%s\n", words.c_str());
    fflush(stdout);
}

}  // namespace

ui::Dialog about() {
    ui::Dialog d;
    d.title = ui::text("menu_about");
    d.text = "Paint Splash " + std::string(build::version()) + " (" + build::commit() + ")\n\n" + std::string(paintsplash_licenses, (size_t)(paintsplash_licenses_end - paintsplash_licenses));
    d.buttons = {{ui::text("opt_ok"), ui::Button::Close}};
    d.small = true;
    return d;
}

Stage::Stage(std::string art, bool windowless) : art_(std::move(art)), windowless_(windowless), started_(taken(kStarted)) {
    if (const char* at = getenv(kMusic)) menu_audio::setup_music_from(at);
    unsetenv(kMusic);
    if (started_ <= 0 || started_ > now()) started_ = now();
}

float Stage::seconds() const { return (float)(now() - started_) / 1000; }

bool Stage::open(const windows::Options& o) {
    if (window_ || windowless_) return true;
    window_ = o.game.open("Paint Splash", SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
    renderer_ = window_ ? SDL_CreateRenderer(window_, nullptr) : nullptr;
    if (!renderer_) {
        close();
        return false;
    }
    frame_ = o.game;
    frame_.apply(window_);
    painter_ = std::make_unique<SdlPainter>(renderer_);
    return true;
}

void Stage::toggle_fullscreen() {
    const bool on = !(SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN);
    SDL_SetWindowFullscreen(window_, on);
    options::set("fullscreen", on);
}

void Stage::close() {
    if (loading_.valid()) loading_.wait();
    painter_.reset();
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);
    renderer_ = nullptr;
    window_ = nullptr;
    visible_ = false;
}

void Stage::take_look(std::shared_ptr<const ui::SetupLook> look) {
    if (!look) return;
    look_ = std::move(look);
    ui::use_game_fonts(art_);
    if (!visible_ || canvas_.width() <= 0) return;
    painter_->keep(canvas_);
    fades_ = SDL_GetTicks();
}

void Stage::use_look(const std::string& game) {
    wait_for_look();
    if (look_ || windowless_) return;
    game_ = game;
    if (ui::has_setup_look(game, art_)) return take_look(ui::load_setup_look(game, art_));
    loading_ = std::async(std::launch::async, [game, folder = art_] {
        platform::set_thread_name("setup art");
        platform::set_background_priority(platform::thread_id(), true);
        return ui::load_setup_look(game, folder);
    });
}

void Stage::wait_for_look() {
    if (loading_.valid()) take_look(loading_.get());
}

void Stage::drop_look() {
    if (loading_.valid()) loading_.get();
    menu_audio::setup_music("");
    game_.clear();
    if (!look_) return;
    painter_->keep(canvas_);
    fades_ = SDL_GetTicks();
    look_.reset();
    view_ = {};
    shown_.clear();
}

void Stage::keep_look(const std::string& game) {
    wait_for_look();
    if (!game_.empty()) ui::keep_setup_look(game_, game, art_);
    game_ = game;
}

void Stage::draw() {
    if (!window_) return;
    frame_.follow(window_);
    int w = 0, h = 0;
    SDL_GetRenderOutputSize(renderer_, &w, &h);
    if (w <= 0 || h <= 0) return;
    if (!dialog_ && loading_.valid() && loading_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) take_look(loading_.get());
    if (has_music()) {
        page_.music = game_;
        page_.music_on = menu_audio::setup_music_on();
        if (page_.music_on && !quiet_) menu_audio::setup_music(game_);
    }
    const float t = seconds();
    canvas_.begin((float)w, (float)h);
    view_.draw(canvas_, page_, look_.get(), t);
    if (dialog_) {
        canvas_.fill({0, 0, (float)w, (float)h}, kDim);
        over_.draw(canvas_, *dialog_, look_ ? look_->art.get() : nullptr, std::min((float)w / 832, (float)h / 468), t, 1, view_.dialog_box());
    }
    if (fades_) {
        const float left = 1 - (float)(SDL_GetTicks() - fades_) / kFade;
        painter_->cover(std::max(0.0f, left));
        if (left <= 0) fades_ = 0;
    }
    painter_->paint(canvas_);
    if (visible_) return;
    visible_ = true;
    SDL_ShowWindow(window_);
    for (int i = 0; i < kCovers; i++) {
        SDL_Delay(kFrame);
        painter_->paint(canvas_);
    }
    platform::shown_again();
}

int Stage::event(const SDL_Event& e) {
    ui::Targets& on = dialog_ ? static_cast<ui::Targets&>(over_) : view_;
    const auto point = [&](float x, float y) {
        const float density = SDL_GetWindowPixelDensity(window_);
        const int i = on.at(x * density, y * density);
        return !dialog_ && i >= 0 && !view_.shows(x * density, y * density, i) ? -1 : i;
    };
    const auto move = [&](int dx, int dy) {
        const int was = std::exchange(on.focus, on.neighbour(on.focus, dx, dy));
        if (dialog_ && dy && on.focus == was) over_.scroll(kWheel * (float)dy);
        view_.reveal();
    };
    const auto hold = [&](int dx, int dy) {
        move(dx, dy);
        held_x_ = dx;
        held_y_ = dy;
        repeat_at_ = page_.list ? SDL_GetTicks() + kRepeatAfter : 0;
    };
    const auto press = [&] { return on.focus >= 0 ? on.focus : kNothing; };
    switch (e.type) {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED: return kClosed;
    case SDL_EVENT_MOUSE_MOTION:
        if (!dialog_ && page_.list && on.pressed >= 0) {
            const float moved = drag_ - e.motion.y;
            if (!dragged_ && std::abs(moved) < kDrag) break;
            dragged_ = true;
            drag_ = e.motion.y;
            view_.drag(moved * SDL_GetWindowPixelDensity(window_));
            break;
        }
        if (const int i = point(e.motion.x, e.motion.y); i >= 0 && on.pressed < 0) on.focus = i;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        drag_ = e.button.y;
        dragged_ = false;
        if (e.button.button == SDL_BUTTON_LEFT && (on.pressed = point(e.button.x, e.button.y)) >= 0) on.focus = on.pressed;
        break;
    case SDL_EVENT_MOUSE_BUTTON_UP: {
        const int was = on.pressed;
        if (e.button.button == SDL_BUTTON_LEFT) on.pressed = -1;
        if (e.button.button == SDL_BUTTON_LEFT && was >= 0 && !dragged_ && point(e.button.x, e.button.y) == was) return was;
        break;
    }
    case SDL_EVENT_MOUSE_WHEEL:
        if (dialog_) over_.scroll(-kWheel * e.wheel.y);
        else view_.scroll(-e.wheel.y);
        break;
    case SDL_EVENT_KEY_DOWN:
        if (!e.key.repeat) carried_ = false;
        if (carried_) break;
        keys_ = true;
        switch (e.key.key) {
        case SDLK_LEFT: move(-1, 0); break;
        case SDLK_RIGHT: move(1, 0); break;
        case SDLK_UP: move(0, -1); break;
        case SDLK_DOWN: move(0, 1); break;
        case SDLK_TAB:
            on.focus = on.next(on.focus, e.key.mod & SDL_KMOD_SHIFT ? -1 : 1);
            view_.reveal();
            break;
        case SDLK_ESCAPE:
            if (!e.key.repeat) return kBack;
            break;
        case SDLK_F11: toggle_fullscreen(); break;
        case SDLK_RETURN:
            if (e.key.mod & SDL_KMOD_ALT) {
                toggle_fullscreen();
                break;
            }
            [[fallthrough]];
        case SDLK_KP_ENTER:
        case SDLK_SPACE:
            if (!e.key.repeat) return press();
            break;
        default:
            if (!e.key.repeat) turn_music(controls::keys(), e.key.scancode);
            break;
        }
        break;
    case SDL_EVENT_GAMEPAD_ADDED: SDL_OpenGamepad(e.gdevice.which); break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || e.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) {
            const bool right = e.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, down = e.gaxis.value > kTrigger;
            if (!std::exchange(triggers_[right], down) && down)
                turn_music(controls::buttons(controls::describe(SDL_GetGamepadFromID(e.gaxis.which))), right ? controls::kRightTrigger : controls::kLeftTrigger);
            break;
        }
        if (e.gaxis.axis != SDL_GAMEPAD_AXIS_LEFTX && e.gaxis.axis != SDL_GAMEPAD_AXIS_LEFTY) break;
        if (abs(e.gaxis.value) < kRest) {
            if (axis_ == e.gaxis.axis) axis_ = -1, repeat_at_ = 0;
        }
        else if (abs(e.gaxis.value) > kStick && axis_ < 0) {
            const int way = e.gaxis.value > 0 ? 1 : -1;
            axis_ = e.gaxis.axis;
            axis_ == SDL_GAMEPAD_AXIS_LEFTX ? hold(way, 0) : hold(0, way);
        }
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        keys_ = false;
        pad_ = e.gbutton.which;
        switch (e.gbutton.button) {
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: hold(-1, 0); break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: hold(1, 0); break;
        case SDL_GAMEPAD_BUTTON_DPAD_UP: hold(0, -1); break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: hold(0, 1); break;
        case SDL_GAMEPAD_BUTTON_START: return press();
        default: {
            const controls::ButtonMap map = controls::buttons(controls::describe(SDL_GetGamepadFromID(e.gbutton.which)));
            if (controls::selects(map, e.gbutton.button)) return press();
            if (controls::goes_back(map, e.gbutton.button)) return kBack;
            turn_music(map, e.gbutton.button);
            break;
        }
        }
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
    case SDL_EVENT_GAMEPAD_REMOVED: repeat_at_ = 0; break;
    case SDL_EVENT_DROP_FILE:
        dropped_ = e.drop.data ? e.drop.data : "";
        return kDropped;
    default: break;
    }
    return kNothing;
}

void Stage::turn_to(const ui::SetupPage& page) {
    page_ = page;
    std::string now = page.words;
    for (const ui::Button& b : page.buttons) now += "\n" + b.text;
    for (const ui::SetupPage::Line& l : page.lines) now += "\n" + l.text + l.place;
    if (now == shown_) return;
    shown_ = now;
    fresh_ = true;
    view_.pressed = -1;
    view_.focus = page.buttons.empty() || page.buttons[0].look == ui::Button::Red ? -1 : 0;
    for (size_t i = 0; i < page.buttons.size(); i++)
        if (page.buttons[i].look == ui::Button::Main) view_.focus = (int)i;
    if (!page.list) return;
    repeat_at_ = 0;
    if (!page.lines.empty()) view_.focus = (int)page.buttons.size() + std::clamp(page.line, 0, (int)page.lines.size() - 1);
    view_.top();
    view_.reveal();
}

void Stage::tell(ui::Dialog dialog) {
    dialog.within = true;
    over_.open(dialog);
    dialog_ = std::move(dialog);
    told_ = true;
    fresh_ = true;
}

bool Stage::has_music() const { return page_.done >= 0 && !page_.info.empty() && look_ && menu_audio::has_music(game_); }

std::string Stage::song_keys() const {
    std::string all;
    const controls::KeyMap map = controls::keys();
    for (const int button : {kR, kL}) {
        std::string name = button == kR ? "R" : "L";
        if (keys_ || !SDL_HasGamepad()) {
            const int key = map.code[button];
            if (key <= SDL_SCANCODE_UNKNOWN || key >= SDL_SCANCODE_COUNT || of_page(SDL_GetKeyFromScancode((SDL_Scancode)key, SDL_KMOD_NONE, true))) continue;
            name = ui::text("song_key", {name, controls::key_name(key)});
        }
        all += (all.empty() ? "\n\n" : "\n") + ui::text(button == kR ? "song_next" : "song_back", {name});
    }
    return all;
}

int Stage::icon(ui::SetupView::Icon icon) {
    ui::Dialog d;
    switch (icon) {
    case ui::SetupView::Music: menu_audio::toggle_setup_music(game_); break;
    case ui::SetupView::Info:
        d.text = page_.info + (has_music() ? song_keys() : "");
        d.buttons = {{ui::text("opt_ok"), ui::Button::Close}};
        d.reader = true;
        tell(std::move(d));
        break;
    case ui::SetupView::About: tell(about()); break;
    default: break;
    }
    return kNothing;
}

// a press made before the page is on the screen was meant for the page before it
int Stage::settle() {
    fresh_ = false;
    draw();
    ui::Targets& on = dialog_ ? static_cast<ui::Targets&>(over_) : view_;
    const int focus = on.focus;
    int result = kNothing;
    SDL_Event e;
    SDL_PumpEvents();
    while (SDL_PeepEvents(&e, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) > 0)
        if (const int r = event(e); r == kClosed || (r == kDropped && result != kClosed)) result = r;
    on.focus = focus;
    on.pressed = -1;
    carried_ = true;
    if (result == kDropped && told_) dialog_.reset(), told_ = false;
    return result;
}

int Stage::frame(const ui::SetupPage& page, int wait) {
    turn_to(page);
    int result = fresh_ ? settle() : kNothing;
    if (result != kNothing) return result;
    if (const Uint64 at = SDL_GetTicks(); repeat_at_ && at >= repeat_at_) {
        ui::Targets& on = dialog_ ? static_cast<ui::Targets&>(over_) : view_;
        on.focus = on.neighbour(on.focus, held_x_, held_y_);
        view_.reveal();
        repeat_at_ = at + kRepeatEvery;
    }
    SDL_Event e;
    while (result == kNothing && !fresh_ && SDL_PollEvent(&e)) {
        result = event(e);
        if (dialog_) {
            if (result == kBack) result = dialog_->cancel;
            if (result == kNothing || !told_) continue;
            dialog_.reset();
            told_ = false;
            fresh_ = true;
            if (result >= 0) result = kNothing;
        } else if (result == kBack) result = page.back >= 0 ? page.back : kNothing;
        else if (result >= (int)(page.buttons.size() + page.lines.size())) result = icon(view_.icon(result));
    }
    if (result == kNothing && fresh_) return settle();
    draw();
    if (result != kNothing) return result;
    if (!(SDL_GetWindowFlags(window_) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED | SDL_WINDOW_HIDDEN))) SDL_WaitEventTimeout(nullptr, look_ || fades_ || repeat_at_ ? kFrame : wait);
    else SDL_Delay(100);
    return kNothing;
}

int Stage::ask(const ui::SetupPage& page, const std::function<bool()>& goes_on) {
    if (windowless_) return say(page.words), kClosed;
    menu_audio::setup_music("");
    fresh_ = true;
    int result = kNothing;
    while (result == kNothing && (!goes_on || goes_on())) result = frame(page, kIdle);
    return result;
}

int Stage::ask(ui::Dialog dialog, const std::function<bool(ui::Dialog&)>& goes_on) {
    if (windowless_) return say(dialog.title + ": " + dialog.text), kClosed;
    dialog.within = true;
    over_.open(dialog);
    dialog_ = std::move(dialog);
    told_ = false;
    fresh_ = true;
    int result = kNothing;
    while ((result == kNothing || result == kDropped) && (!goes_on || goes_on(*dialog_))) result = frame(page_, kIdle);
    dialog_.reset();
    return result;
}

int Stage::wait(const std::function<bool()>& done, const std::function<std::string()>& words, Uint64 limit, const windows::Options* options) {
    const Uint64 start = SDL_GetTicks();
    const auto over = [&] { return limit && SDL_GetTicks() - start >= limit; };
    while (!done() && !over() && (windowless_ || SDL_GetTicks() - start < kUnseen)) {
        if (!visible_) SDL_Delay(1);
        else if (frame(page_, kFrame) == kClosed) return kClosed;
    }
    if (done() || windowless_) return done() ? 0 : kBack;
    if (!window_ && (!options || !open(*options))) return kClosed;
    ui::SetupPage page;
    page.back = 0;
    page.buttons = {{ui::text("opt_back"), ui::Button::Cancel}};
    for (const Uint64 shown = SDL_GetTicks();;) {
        page.words = words();
        const auto ended = [&] { return done() ? SDL_GetTicks() - shown >= kSeen : over(); };
        const int result = ask(page, [&] { return !ended() && words() == page.words; });
        if (result == kClosed) return result;
        if (result == 0) return kBack;
        if (ended()) return done() ? 0 : kBack;
    }
}

int Stage::choose(const ui::SetupPage& page, const std::string& title, browse::Walk& walk, std::string& path) {
    if (browse::only_ours()) return look_for(title, walk, path);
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
    const Uint64 start = SDL_GetTicks();
    if (walk.question().want == browse::Want::Folder) SDL_ShowOpenFolderDialog(chosen, shared, window_, SDL_GetUserFolder(SDL_FOLDER_DOWNLOADS), false);
    else SDL_ShowOpenFileDialog(chosen, shared, window_, kinds, 2, SDL_GetUserFolder(SDL_FOLDER_DOWNLOADS), false);
    ui::SetupPage waiting;
    waiting.words = ui::text(browse::kInstead ? "pick_waiting" : "pick_waiting_only");
    waiting.buttons = {{ui::text("opt_cancel"), ui::Button::Cancel}};
    if (browse::kInstead) waiting.buttons.push_back({ui::text("pick_here")});
    waiting.back = 0;
    for (;;) {
        const bool late = SDL_GetTicks() - start >= browse::kLate;
        const int result = frame(late ? waiting : page, kFrame);
        if (result == kClosed || result == kDropped || (late && result == 0)) return path = result == kDropped ? dropped_ : "", result == 0 ? kNothing : result;
        if (late && result == 1) return look_for(title, walk, path);
        std::lock_guard lock(choice->mutex);
        if (!choice->done) continue;
        path = choice->path;
        if (browse::kInstead && (choice->failed || (path.empty() && SDL_GetTicks() - start < browse::kNobody))) break;
        return path.empty() ? kNothing : 0;
    }
    return look_for(title, walk, path);
}

int Stage::line() const { return view_.focus - (int)page_.buttons.size(); }

std::string Stage::list_hint() const {
    SDL_Gamepad* pad = SDL_GetGamepadFromID(pad_);
    int count = 0;
    SDL_JoystickID* all = pad ? nullptr : SDL_GetGamepads(&count);
    if (count > 0) pad = SDL_GetGamepadFromID(all[0]);
    SDL_free(all);
    return controls::list_hint(controls::describe(pad));
}

int Stage::look_for(const std::string& title, browse::Walk& walk, std::string& path) {
    for (;;) {
        const browse::Page found = walk.page();
        const std::string hint = list_hint();
        ui::SetupPage page;
        page.list = true;
        page.words = title;
        for (const std::string& more : {found.where, found.note, hint})
            if (!more.empty()) page.words += "\n" + more;
        page.back = 0;
        page.line = walk.line(found);
        page.buttons = {{ui::text("opt_back"), ui::Button::Cancel}};
        for (const browse::Entry& e : found.entries) page.lines.push_back({e.name, found.where.empty() ? e.path.string() : "", e.folder});
        const int result = ask(page, [&, next = SDL_GetTicks() + browse::kAgain]() mutable {
            if (found.late && walk.changed(found)) return false;
            if (SDL_GetTicks() < next) return true;
            next = SDL_GetTicks() + browse::kAgain;
            return !walk.changed(found) && list_hint() == hint;
        });
        if (result == kClosed) return result;
        if (result == kDropped) return path = dropped_, result;
        if (result == kNothing) {
            if (const int i = line(); i >= 0 && i < (int)found.entries.size()) walk.stay_at(found.entries[(size_t)i]);
            continue;
        }
        if (result == 0) {
            if (!walk.up()) return kNothing;
            continue;
        }
        const browse::Entry& e = found.entries[(size_t)result - 1];
        if (walk.choose(result - 1, e)) return path = browse::chosen(e.path).string(), 0;
    }
}

Stage::Work Stage::work(ui::SetupPage page, const Job& job) {
    using ui::Button;
    std::atomic<bool> finished{false};
    const pthread_t thread = platform::deep_thread([&] {
        job.work();
        finished = true;
    });
    const Uint64 start = SDL_GetTicks();
    Work result = Work::Done;
    page.info = job.info;
    quiet_ = false;
    page.buttons = {{job.stop.empty() ? ui::text("opt_cancel") : job.stop, Button::Red}};
    if (job.stop_title.empty()) page.back = 0;
    int told = -1;
    while (!finished) {
        const int seconds = (int)((SDL_GetTicks() - start) / 1000);
        page.done = job.progress();
        if (windowless_) {
            if (const int now = std::min((int)(page.done * 100), 99); now != told) say("progress " + std::to_string((told = now) / 100.0f) + " " + page.status);
            SDL_Delay(kFrame);
            continue;
        }
        page.detail = job.detail ? job.detail() : ui::text("work_detail", {std::to_string((int)(page.done * 100)), std::to_string(seconds / 60), std::to_string(seconds % 60)});
        if (job.fixed) page.stopping = result != Work::Done || job.fixed();
        const bool asking = dialog_ && !told_;
        const int pressed = frame(page, kFrame);
        if (result != Work::Done || pressed == kNothing || pressed == kDropped) continue;
        if (asking) {
            dialog_.reset();
            fresh_ = true;
        }
        const bool at_once = pressed == 0 && job.stop_title.empty() && !page.stopping;
        if (pressed == kClosed || (asking && pressed == 1) || at_once) {
            result = pressed == kClosed ? Work::Closed : Work::Cancelled;
            dialog_.reset();
            told_ = false;
            page.buttons[0].text = ui::text("compile_stopping");
            page.stopping = true;
            job.cancel();
        } else if (!asking && pressed == 0) {
            ui::Dialog question;
            question.title = job.stop_title;
            question.text = job.stop_text;
            question.buttons = {{ui::text("work_keep_going"), Button::Main}, {ui::text("work_stop"), Button::Red}};
            question.within = true;
            over_.open(question);
            dialog_ = std::move(question);
            fresh_ = true;
        }
    }
    pthread_join(thread, nullptr);
    dialog_.reset();
    told_ = false;
    return result;
}

void Stage::show(const ui::SetupPage& page) {
    turn_to(page);
    draw();
}

void Stage::hand_over(const ui::SetupPage& page) {
    if (!window_) return;
    wait_for_look();
    setenv(kStarted, std::to_string(started_).c_str(), 1);
    setenv(kMusic, menu_audio::setup_music_at().c_str(), 1);
    turn_to(page);
    view_.focus = -1;
    draw();
    quiet_ = true;
    menu_audio::setup_music("");
    SDL_SetWindowAlwaysOnTop(window_, true);
}

bool Stage::pass(const SDL_Event& e) { return !window_ || event(e) != kClosed; }

windows::Options Stage::place(windows::Options o) const {
    if (window_) o.game = frame_.of(window_);
    return o;
}

}  // namespace desktop
