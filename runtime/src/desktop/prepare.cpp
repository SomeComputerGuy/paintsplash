#include <SDL3/SDL.h>

#include <atomic>
#include <thread>
#include <vector>

#include "../gameid.h"
#include "../packs.h"
#include "../recomp/build_code.h"
#include "../recomp/loader.h"
#include "../runtime.h"
#include "desktop.h"

namespace desktop {
namespace {

constexpr int kWidth = 480, kHeight = 96, kMargin = 32;

SDL_Window* g_window = nullptr;
SDL_Renderer* g_renderer = nullptr;

void draw(float done) {
    if (!g_renderer) return;
    const SDL_FRect whole{kMargin, kHeight / 2 - 8, kWidth - 2 * kMargin, 16}, part{whole.x, whole.y, whole.w * done, whole.h};
    SDL_SetRenderDrawColor(g_renderer, 24, 26, 32, 255);
    SDL_RenderClear(g_renderer);
    SDL_SetRenderDrawColor(g_renderer, 58, 62, 74, 255);
    SDL_RenderFillRect(g_renderer, &whole);
    SDL_SetRenderDrawColor(g_renderer, 255, 196, 0, 255);
    SDL_RenderFillRect(g_renderer, &part);
    SDL_RenderPresent(g_renderer);
}

bool closed() {
    SDL_Event e;
    bool stop = false;
    while (SDL_PollEvent(&e)) stop |= e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED;
    return stop;
}

}  // namespace

Prepared prepare(const std::string& game_dir, const std::string& code_dir, std::string& error) {
    packs::init(game_dir);
    const std::string key = recomp::code_cache_key(gameid::game_rpx_path(game_dir));
    if (key.empty()) {
        error = "cannot read the game executable";
        return Prepared::Failed;
    }
    if (recomp::code_cache_ready(code_dir, key)) return Prepared::Ready;
    if (SDL_CreateWindowAndRenderer("Paint Splash", kWidth, kHeight, SDL_WINDOW_HIGH_PIXEL_DENSITY, &g_window, &g_renderer))
        SDL_SetRenderLogicalPresentation(g_renderer, kWidth, kHeight, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    recomp::begin_code_cache(code_dir);
    std::vector<std::string> objects;
    std::atomic<bool> finished{false};
    std::thread compile([&] {
        error = recomp::compile_code(game_dir, code_dir, objects);
        finished = true;
    });
    bool stopped = false;
    while (!finished) {
        if (!stopped && closed()) {
            stopped = true;
            recomp::g_compile_cancel = true;
        }
        draw(recomp::g_compile_total ? recomp::g_compile_progress / 10000.0f : 0);
        SDL_Delay(50);
    }
    compile.join();
    if (stopped) return Prepared::Stopped;
    if (error.empty() && recomp::finish_code_cache(code_dir, key, objects, error)) {
        draw(1);
        return Prepared::Ready;
    }
    return Prepared::Failed;
}

void close_prepare() {
    if (g_renderer) SDL_DestroyRenderer(g_renderer);
    if (g_window) SDL_DestroyWindow(g_window);
    g_renderer = nullptr;
    g_window = nullptr;
}

}  // namespace desktop
