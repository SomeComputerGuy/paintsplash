// Graphics: SMAA and Colours and sharpness, over the 3D picture, before the game draws its counters and texts on it; FSR 1, for the whole picture
#pragma once
#include "vk.h"

namespace gfx::looks {

struct Colours {
    float sharp = 0, saturation = 1, brightness = 1, contrast = 1, gamma = 1;
    bool recolours() const { return saturation != 1 || brightness != 1 || contrast != 1 || gamma != 1; }
    bool operator==(const Colours&) const = default;
    bool any() const { return sharp > 0 || recolours(); }
};
Colours colours();

using Frame = VkFramebuffer (*)(VkRenderPass, const VkImageView*, uint32_t, uint32_t, uint32_t);
// `to`, as large as `from`, gets the picture anew; `seen`: the view to sample `from` by (attachment_view() is only for drawing into); `linear`: it is linear light, else display encoded
void smooth(Image& from, VkImageView seen, Image& to, bool linear, Frame frame);  // SMAA
void colour(Image& from, VkImageView seen, Image& to, bool linear, Frame frame);

bool enlarges();  // FSR 1 is chosen
struct Source {
    VkImageView view;  // ready to be sampled
    uint32_t width, height;
    bool linear;        // light, else display encoded
    bool kept = false;  // times hdr::kKept already
};
struct Enlarged {
    const Image* img = nullptr;
    VkImageView view = VK_NULL_HANDLE;
};
// The picture as large as it is drawn, display encoded, with `bright` times hdr::kKept. `place`: one for each picture that is
// drawn in the same frame; `between`: a calculated one of the picture at that place
constexpr int kPlaces = 3;
bool can_enlarge(uint32_t width, uint32_t height, bool bright, int place, bool between);
Enlarged enlarge(const Source& from, uint32_t width, uint32_t height, bool bright, int place, bool between = false);

uint64_t scaled_bytes();  // of the pictures that follow the resolution
void next_frame();        // gives back what is not used any more

}  // namespace gfx::looks
