#pragma once
#include <SDL3/SDL.h>

#include <unordered_map>

#include "../ui/canvas.h"

namespace desktop {

class SdlPainter final : public ui::Painter {
public:
    explicit SdlPainter(SDL_Renderer* renderer) : renderer_(renderer) {}
    ~SdlPainter() override;
    void paint(const ui::Canvas& canvas) override;

private:
    struct Texture {
        SDL_Texture* sdl;
        uint64_t used;
    };
    SDL_Texture* texture(const ui::ImagePtr& image);

    SDL_Renderer* renderer_;
    std::unordered_map<uint64_t, Texture> textures_;
    uint64_t frame_ = 0;
};

}  // namespace desktop
