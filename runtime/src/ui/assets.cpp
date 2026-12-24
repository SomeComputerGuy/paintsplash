#include "assets.h"

#include <SDL3/SDL.h>

extern "C" {
#include <libavcodec/avcodec.h>
}

#include <algorithm>
#include <cstring>
#include <map>

extern "C" {
struct UiAsset {
    const char *name, *data, *end;
};
extern const UiAsset ui_assets[];
}

namespace ui {
namespace {

ImagePtr png(std::string_view file, Rect* content, Rect* stretch) {
    SDL_Surface* loaded = SDL_LoadPNG_IO(SDL_IOFromConstMem(file.data(), file.size()), true);
    SDL_Surface* s = loaded ? SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32) : nullptr;
    SDL_DestroySurface(loaded);
    if (!s) return nullptr;
    const int cut = content ? 1 : 0, w = s->w - 2 * cut, h = s->h - 2 * cut;
    const auto* px = (const uint8_t*)s->pixels;
    std::vector<uint8_t> rgba((size_t)w * h * 4);
    for (int y = 0; y < h; y++) memcpy(&rgba[(size_t)y * w * 4], px + (size_t)(y + cut) * s->pitch + cut * 4, (size_t)w * 4);
    if (content) {
        const auto marked = [&](int x, int y) {
            const uint8_t* p = px + (size_t)y * s->pitch + x * 4;
            return p[3] > 127 && p[0] < 64;
        };
        const auto span = [&](int n, auto at) {
            int first = 0, last = n;
            while (first < n && !at(first)) first++;
            while (last > first && !at(last - 1)) last--;
            return first < last ? std::pair<float, float>(first, last) : std::pair<float, float>(0, n);
        };
        const auto box = [&](int row, int column) {
            const auto x = span(w, [&](int i) { return marked(i + 1, row); }), y = span(h, [&](int i) { return marked(column, i + 1); });
            return Rect{x.first, y.first, x.second - x.first, y.second - y.first};
        };
        *stretch = box(0, 0);
        *content = box(s->h - 1, s->w - 1);
    }
    SDL_DestroySurface(s);
    return Image::straight(w, h, std::move(rgba));
}

ImagePtr webp(std::string_view file) {
    const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_WEBP);
    AVCodecContext* c = codec ? avcodec_alloc_context3(codec) : nullptr;
    AVPacket* packet = av_packet_alloc();
    AVFrame* f = av_frame_alloc();
    ImagePtr out;
    if (c && packet && f && avcodec_open2(c, codec, nullptr) >= 0 && av_new_packet(packet, (int)file.size()) >= 0) {
        memcpy(packet->data, file.data(), file.size());
        if (avcodec_send_packet(c, packet) >= 0 && avcodec_receive_frame(c, f) >= 0 && f->format == AV_PIX_FMT_YUV420P) {
            std::vector<uint8_t> rgba((size_t)f->width * f->height * 4);
            const auto byte = [](int v) { return (uint8_t)std::clamp(v >> 16, 0, 255); };
            for (int y = 0; y < f->height; y++)
                for (int x = 0; x < f->width; x++) {
                    const int l = (f->data[0][y * f->linesize[0] + x] - 16) * 76309 + 32768;
                    const int u = f->data[1][y / 2 * f->linesize[1] + x / 2] - 128, v = f->data[2][y / 2 * f->linesize[2] + x / 2] - 128;
                    uint8_t* p = &rgba[((size_t)y * f->width + x) * 4];
                    p[0] = byte(l + 104597 * v);
                    p[1] = byte(l - 25675 * u - 53279 * v);
                    p[2] = byte(l + 132201 * u);
                    p[3] = 255;
                }
            out = std::make_shared<Image>(f->width, f->height, std::move(rgba));
        }
    }
    av_frame_free(&f);
    av_packet_free(&packet);
    avcodec_free_context(&c);
    return out;
}

}  // namespace

std::string_view asset(const std::string& name) {
    for (const UiAsset* a = ui_assets; a->name; a++)
        if (name == a->name) return {a->data, (size_t)(a->end - a->data)};
    return {};
}

ImagePtr picture(const std::string& name) {
    static std::map<std::string, ImagePtr> kept;
    const auto it = kept.find(name);
    if (it != kept.end()) return it->second;
    const std::string_view file = asset(name);
    return kept[name] = file.empty() ? nullptr : name.ends_with(".webp") ? webp(file) : png(file, nullptr, nullptr);
}

NinePatch nine_patch(const std::string& name) {
    static std::map<std::string, NinePatch> kept;
    const auto it = kept.find(name);
    if (it != kept.end()) return it->second;
    NinePatch& p = kept[name];
    const std::string_view file = asset(name);
    Rect stretch;
    if (file.empty() || !(p.image = png(file, &p.content, &stretch))) return p;
    p.left = stretch.x;
    p.top = stretch.y;
    p.right = p.image->w - stretch.right();
    p.bottom = p.image->h - stretch.bottom();
    return p;
}

ImagePtr picture_file(const std::string& path, int width) {
    size_t size = 0;
    void* data = SDL_LoadFile(path.c_str(), &size);
    ImagePtr p = data ? png({(const char*)data, size}, nullptr, nullptr) : nullptr;
    SDL_free(data);
    while (p && p->w >= 2 * width && p->h > 1) p = std::make_shared<Image>(*p->smaller());
    return p;
}

}  // namespace ui
