#pragma once
#include <SDL3/SDL.h>

#include <functional>
#include <memory>
#include <string>

#include "../ui/setup_page.h"
#include "desktop.h"
#include "sdl_painter.h"

namespace desktop {

class Stage {
public:
    static constexpr int kNothing = -1, kClosed = -2, kDropped = -3;

    ~Stage() { close(); }
    bool open(const windows::Options& options);
    bool is_open() const { return window_ != nullptr; }
    void close();
    int frame(const ui::SetupPage& page);
    int ask(const ui::SetupPage& page);
    std::string choose(const ui::SetupPage& page, bool folder, bool& failed);
    const std::string& dropped() const { return dropped_; }

    enum class Work { Done, Cancelled, Closed };
    struct Job {
        std::string info, stop_title, stop_text;
        std::function<float()> progress;
        std::function<void()> work, cancel;
        std::string music;
    };
    Work work(ui::SetupPage page, const Job& job);
    bool pass(const SDL_Event& e);
    void again() { draw(last_); }
    void hand_over(ui::SetupPage page);
    windows::Options place(windows::Options options) const;

private:
    int event(const SDL_Event& e, size_t buttons);
    void draw(const ui::SetupPage& page);
    void focus(const ui::SetupPage& page);

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    std::unique_ptr<SdlPainter> painter_;
    ui::Canvas canvas_;
    ui::SetupView view_;
    ui::SetupPage last_;
    std::string shown_, dropped_;
    bool visible_ = false, axis_ = false;
};

void use_texts(const std::string& offered, const std::string& wanted);

}  // namespace desktop
