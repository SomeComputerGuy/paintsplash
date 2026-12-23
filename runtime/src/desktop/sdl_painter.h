#pragma once
#include <SDL3/SDL.h>

#include <unordered_map>

#include "../ui/canvas.h"

namespace desktop {

class SdlPainter final : public ui::Painter {
public:
    explicit SdlPainter(SDL_Renderer* renderer, bool see_through = false) : renderer_(renderer), see_through_(see_through) {}
    ~SdlPainter() override;
    void paint(const ui::Canvas& canvas) override;
    void keep(const ui::Canvas& canvas);
    void cover(float share);

private:
    struct Texture {
        SDL_Texture* sdl;
        uint64_t used;
    };
    SDL_Texture* texture(const ui::ImagePtr& image);
    void draw(const ui::Canvas& canvas);

    SDL_Renderer* renderer_;
    const bool see_through_;
    std::unordered_map<uint64_t, Texture> textures_;
    uint64_t frame_ = 0;
    SDL_Texture* kept_ = nullptr;
    float cover_ = 0;
};

}  // namespace desktop
