#include "sdl_painter.h"

#include <vector>

namespace desktop {
namespace {

constexpr uint64_t kKeptFrames = 120;

SDL_FColor premultiplied(ui::Color c) {
    const float a = (c >> 24) / 255.0f;
    return {(c >> 16 & 0xFF) / 255.0f * a, (c >> 8 & 0xFF) / 255.0f * a, (c & 0xFF) / 255.0f * a, a};
}

}  // namespace

SdlPainter::~SdlPainter() {
    SDL_DestroyTexture(kept_);
    for (auto& [id, t] : textures_) SDL_DestroyTexture(t.sdl);
}

SDL_Texture* SdlPainter::texture(const ui::ImagePtr& image) {
    if (!image) return nullptr;
    auto [it, added] = textures_.try_emplace(image->id, Texture{});
    if (added) {
        SDL_Texture* t = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, image->w, image->h);
        if (t) {
            SDL_UpdateTexture(t, nullptr, image->pixels.data(), image->w * 4);
            SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
            SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
        }
        it->second.sdl = t;
    }
    it->second.used = frame_;
    return it->second.sdl;
}

void SdlPainter::draw(const ui::Canvas& canvas) {
    frame_++;
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, see_through_ ? 0 : 255);
    SDL_SetRenderClipRect(renderer_, nullptr);
    SDL_RenderClear(renderer_);
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
    std::vector<SDL_Vertex> vertices;
    for (const ui::Batch& b : canvas.batches()) {
        SDL_Texture* t = texture(b.image);
        if (b.image && !t) continue;
        const SDL_Rect clip{(int)b.clip.x, (int)b.clip.y, (int)(b.clip.right() + 0.99f) - (int)b.clip.x, (int)(b.clip.bottom() + 0.99f) - (int)b.clip.y};
        SDL_SetRenderClipRect(renderer_, &clip);
        vertices.clear();
        for (const ui::Vertex& v : b.vertices) vertices.push_back({{v.x, v.y}, premultiplied(v.color), {v.u, v.v}});
        SDL_RenderGeometry(renderer_, t, vertices.data(), (int)vertices.size(), nullptr, 0);
    }
}

void SdlPainter::keep(const ui::Canvas& canvas) {
    SDL_DestroyTexture(kept_);
    kept_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, (int)canvas.width(), (int)canvas.height());
    if (!kept_ || !SDL_SetRenderTarget(renderer_, kept_)) return;
    draw(canvas);
    SDL_SetRenderTarget(renderer_, nullptr);
    SDL_SetTextureBlendMode(kept_, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
    cover_ = 1;
}

void SdlPainter::cover(float share) {
    cover_ = share;
    if (share > 0) return;
    SDL_DestroyTexture(kept_);
    kept_ = nullptr;
}

void SdlPainter::paint(const ui::Canvas& canvas) {
    draw(canvas);
    if (kept_ && cover_ > 0) {
        SDL_SetRenderClipRect(renderer_, nullptr);
        SDL_SetTextureColorModFloat(kept_, cover_, cover_, cover_);
        SDL_SetTextureAlphaModFloat(kept_, cover_);
        SDL_RenderTexture(renderer_, kept_, nullptr, nullptr);
    }
    SDL_RenderPresent(renderer_);
    for (auto it = textures_.begin(); it != textures_.end();) {
        if (frame_ - it->second.used <= kKeptFrames) {
            ++it;
            continue;
        }
        SDL_DestroyTexture(it->second.sdl);
        it = textures_.erase(it);
    }
}

}  // namespace desktop
