#pragma once
#include <SDL3/SDL.h>

#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>

#include "../ui/dialog.h"
#include "../ui/setup_page.h"
#include "browse.h"
#include "desktop.h"
#include "sdl_painter.h"

namespace desktop {

class Stage {
public:
    static constexpr int kNothing = -1, kClosed = -2, kDropped = -3, kBack = -4;

    explicit Stage(std::string art, bool windowless = false);
    ~Stage() { close(); }
    bool open(const windows::Options& options);
    bool windowless() const { return windowless_; }
    bool is_open() const { return window_ != nullptr; }
    void close();
    int ask(const ui::SetupPage& page, const std::function<bool()>& goes_on = nullptr);  // kNothing: goes_on ended it
    int line() const;  // of the list on the page, the one chosen now
    int ask(ui::Dialog dialog, const std::function<bool(ui::Dialog&)>& goes_on = nullptr);
    int choose(const ui::SetupPage& page, const std::string& title, browse::Walk& walk, std::string& path);  // 0: path is chosen
    // Goes on drawing until done(): what is done by then reads from a drive that can be slow or switched off. A page comes only when it takes long.
    // 0: done. kBack: the player did not wait for it, or limit (ms) was over
    int wait(const std::function<bool()>& done, const std::function<std::string()>& words, Uint64 limit = 0, const windows::Options* options = nullptr);
    const std::string& dropped() const { return dropped_; }

    enum class Work { Done, Cancelled, Closed };
    struct Job {
        std::string info, stop_title, stop_text;
        std::function<float()> progress;
        std::function<void()> work, cancel;
        std::string stop;
        std::function<std::string()> detail;
        std::function<bool()> fixed;
    };
    Work work(ui::SetupPage page, const Job& job);
    bool pass(const SDL_Event& e);
    void again() { draw(); }
    void show(const ui::SetupPage& page);
    void hand_over(const ui::SetupPage& page);
    windows::Options place(windows::Options options) const;

    void use_look(const std::string& game);
    void drop_look();
    void keep_look(const std::string& game);

private:
    int frame(const ui::SetupPage& page, int wait);
    int event(const SDL_Event& e);
    bool has_music() const;
    std::string song_keys() const;
    int icon(ui::SetupView::Icon icon);
    void toggle_fullscreen();
    void tell(ui::Dialog dialog);
    void draw();
    int settle();
    std::string list_hint() const;
    int look_for(const std::string& title, browse::Walk& walk, std::string& path);
    void turn_to(const ui::SetupPage& page);
    void wait_for_look();
    void take_look(std::shared_ptr<const ui::SetupLook> look);
    float seconds() const;

    SDL_Window* window_ = nullptr;
    windows::Frame frame_;
    SDL_Renderer* renderer_ = nullptr;
    std::unique_ptr<SdlPainter> painter_;
    ui::Canvas canvas_;
    ui::SetupView view_;
    ui::DialogView over_;
    ui::SetupPage page_;
    std::optional<ui::Dialog> dialog_;
    std::string shown_, dropped_, game_;
    const std::string art_;
    const bool windowless_;
    std::shared_ptr<const ui::SetupLook> look_;
    std::future<std::shared_ptr<const ui::SetupLook>> loading_;
    SDL_JoystickID pad_ = 0;  // used last
    Uint64 fades_ = 0, repeat_at_ = 0;
    long long started_ = 0;
    int axis_ = -1, held_x_ = 0, held_y_ = 0;
    float drag_ = 0;
    bool dragged_ = false;
    bool visible_ = false, told_ = false, quiet_ = false, fresh_ = false, carried_ = false, triggers_[2] = {}, keys_ = false;
};

void use_texts(const std::string& offered, const std::string& wanted);

}  // namespace desktop
