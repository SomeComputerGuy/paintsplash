#include "pointer.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../game_state.h"
#include "../input.h"
#include "../menu_pad.h"
#include "../runtime.h"
#include "../vk/vk.h"
#include "desktop.h"
#include "menu.h"
#include "overlay.h"
#include "quads.h"
#include "stick_pointer.h"

namespace desktop::pointer {
namespace {

using gfx::R;

constexpr uint32_t kDirections = input::kUp | input::kDown | input::kLeft | input::kRight;
constexpr ui::Color kOrange = 0xFF005AFF, kOrangeLinear = 0xFF001AFF;
constexpr int kMark = 128;
constexpr float kMarkRadius = kMark * 0.375f;

struct Shown {
    std::optional<menu_pad::Box> choice;
    float held = 0;
    std::optional<StickPointer::Point> at;
    bool down = false;
};

struct {
    std::mutex mutex;
    Shown shown;
} g_marks;

ui::ImagePtr mark(bool down) {
    std::vector<uint8_t> px(kMark * kMark * 4);
    for (int i = 0; i < kMark * kMark; i++) {
        const float away = std::hypot(i % kMark + 0.5f - kMark / 2.0f, i / kMark + 0.5f - kMark / 2.0f) - kMarkRadius;
        const auto inside = [](float edge) { return std::clamp(edge + 0.5f, 0.0f, 1.0f); };
        const float fill = inside(-away) * (down ? 1 : 0.376f), black = inside(kMarkRadius * 0.25f - std::fabs(away)), white = inside(kMarkRadius * 0.125f - std::fabs(away));
        const float alpha = 1 - (1 - fill) * (1 - black), light = fill * (1 - black) * (1 - white) + white;
        px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = (uint8_t)std::lround(255 * light);
        px[i * 4 + 3] = (uint8_t)std::lround(255 * std::max(alpha, white));
    }
    return std::make_shared<ui::Image>(kMark, kMark, std::move(px));
}

void corners(ui::Canvas& c, const menu_pad::Box& box, ui::Color orange) {
    const float w = c.width(), h = c.height(), out = h * 0.012f, arm = h * 0.045f;
    const float l = std::max(box.x0 * w - out, out), t = std::max(box.y0 * h - out, out), r = std::min(box.x1 * w + out, w - out), b = std::min(box.y1 * h + out, h - out);
    for (const auto& [wide, colour] : {std::pair(h * 0.022f, ui::kWhite), std::pair(h * 0.012f, orange)})
        for (int i = 0; i < 4; i++) {
            const bool right = i % 2, low = i > 1;
            const float x = right ? r : l, y = low ? b : t, half = wide / 2;
            c.fill({(right ? x - arm : x) - half, y - half, arm + wide, wide}, colour);
            c.fill({x - half, low ? y - arm - half : y + half, wide, arm}, colour);
        }
}

void meter(ui::Canvas& c, const menu_pad::Box& box, float held) {
    const float w = c.width(), h = c.height(), left = box.x0 * w, top = box.y0 * h, wide = (box.x1 - box.x0) * w, tall = (box.y1 - box.y0) * h;
    c.push_clip({left, top, wide * held, tall});
    c.round({left, top, wide, tall}, tall / 2, 0x80FFFFFF);
    c.pop_clip();
}

class Marks : public gfx::DrcMarks, Quads {
public:
    void draw(gfx::Image& picture, bool linear, float across, float page) override {
        Shown now;
        {
            std::lock_guard lock(g_marks.mutex);
            now = g_marks.shown;
        }
        if (!now.choice && !now.at) return;
        const auto to_picture = [page](float y) { return (y - 0.5f) * page + 0.5f; };
        if (now.choice) now.choice->y0 = to_picture(now.choice->y0), now.choice->y1 = to_picture(now.choice->y1);
        if (now.at) (*now.at)[1] = to_picture((*now.at)[1]);
        const auto to_side = [across](float x) { return (x - 0.5f) * across + 0.5f; };
        if (now.choice) now.choice->x0 = to_side(now.choice->x0), now.choice->x1 = to_side(now.choice->x1);
        if (now.at) (*now.at)[0] = to_side((*now.at)[0]);
        static const ui::ImagePtr kPictures[] = {mark(false), mark(true)};
        ui::Canvas c;
        c.begin((float)picture.width, (float)picture.height);
        if (now.choice && now.held > 0) meter(c, *now.choice, now.held);
        else if (!now.at) corners(c, *now.choice, linear ? kOrangeLinear : kOrange);
        if (now.at) {
            const float size = c.height() * (now.down ? 0.018f : 0.026f) * kMark / kMarkRadius;
            c.image(kPictures[now.down], {(*now.at)[0] * c.width() - size / 2, (*now.at)[1] * c.height() - size / 2, size, size});
        }
        objects();
        for (const ui::Batch& b : c.batches()) texture(b.image);
        const VkFormat format = picture.format;
        const VkExtent2D size{picture.width, picture.height};
        VkRenderPass& on = passes_[(int)format];
        if (!on) on = pass(format, false);
        const VkImageView view = gfx::make_view(picture, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
        VkFramebuffer frame;
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = on;
        fi.attachmentCount = 1;
        fi.pAttachments = &view;
        fi.width = size.width;
        fi.height = size.height;
        fi.layers = 1;
        VK_CHECK(vkCreateFramebuffer(R.device, &fi, nullptr, &frame));
        gfx::prepare(picture, gfx::Use::COLOR);
        gfx::end_pass();
        VkCommandBuffer cmd = gfx::command_buffer();
        VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        bi.renderPass = on;
        bi.framebuffer = frame;
        bi.renderArea = {{0, 0}, size};
        vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
        bind(cmd, on, format, size);
        paint(cmd, c, size);
        vkCmdEndRenderPass(cmd);
        gfx::on_complete([view, frame] {
            vkDestroyFramebuffer(R.device, frame, nullptr);
            vkDestroyImageView(R.device, view, nullptr);
        });
    }

private:
    std::unordered_map<int, VkRenderPass> passes_;
} g_painter;

StickPointer g_pointer;
float g_x = 0, g_y = 0;
bool g_a = false, g_walks = false, g_runs = false, g_possible = false, g_finger = false;

bool allowed() { return g_possible && !menu::is_open() && !overlay::listening(); }

std::optional<StickPointer::Point> start() {
    StickPointer::Point p;
    return game_state::cut_start(p[0], p[1]) ? std::optional(p) : std::nullopt;
}

void chosen(const menu_pad::Shown& s) {
    std::lock_guard lock(g_marks.mutex);
    g_marks.shown.choice = s.on ? std::optional(s.box) : std::nullopt;
    g_marks.shown.held = s.held;
}

}  // namespace

void open() {
    menu_pad::set_listener(chosen);
    gfx::set_drc_marks(&g_painter);
}

void close() {
    menu_pad::set_listener(nullptr);
    gfx::set_drc_marks(nullptr);
}

void place(uint32_t state, bool possible) {
    g_possible = possible;
    const bool line = state & game_state::kCutLine;
    if (line == g_pointer.line) return;
    g_pointer.shows_start = line && pad::last().id;
    g_pointer.set_line(line, g_pointer.shows_start ? start() : std::nullopt);
    g_runs = true;
    pad::refresh();
}

void steer(uint32_t& buttons, float& left_x, float& left_y, float right_x, float right_y) {
    const uint32_t directions = buttons & kDirections;
    g_x = right_x;
    g_y = right_y;
    g_a = buttons & input::kA;
    g_walks = StickPointer::moves(left_x, left_y) || directions;
    g_pointer.pad = g_pointer.line && directions;
    if (g_pointer.pad) {
        g_x = (float)((directions & input::kRight) != 0) - (float)((directions & input::kLeft) != 0);
        g_y = (float)((directions & input::kUp) != 0) - (float)((directions & input::kDown) != 0);
    } else if (g_pointer.line && std::hypot(left_x, left_y) > std::hypot(g_x, g_y)) {
        g_x = left_x;
        g_y = left_y;
    }
    if ((StickPointer::moves(g_x, g_y) || (g_pointer.line && g_a)) && allowed()) g_runs = true;
    if (g_pointer.steers(g_walks)) {
        buttons &= ~kDirections;
        left_x = left_y = 0;
    }
    buttons = g_pointer.buttons(buttons);
}

void finger(bool down) { g_finger = down; }

void tick() {
    if (!g_runs) return;
    const bool visible = g_pointer.visible, down = g_pointer.down;
    const StickPointer::Point was = g_pointer.at;
    if (g_pointer.line) g_pointer.home(g_finger ? std::nullopt : start(), game_state::cut_line(false), game_state::cut_line(true));
    if (allowed()) g_pointer.step(SDL_GetTicks(), g_x, g_y, g_a, g_walks);
    else g_pointer.hide();
    const StickPointer::Point& to = g_pointer.down ? g_pointer.at : was;
    if (g_pointer.down || down) input::set_touch(g_pointer.down, to[0], to[1]);
    {
        std::lock_guard lock(g_marks.mutex);
        g_marks.shown.at = g_pointer.visible && !g_finger ? std::optional(g_pointer.at) : std::nullopt;
        g_marks.shown.down = g_pointer.down;
    }
    g_runs = g_pointer.runs();
    if (g_pointer.visible != visible || g_pointer.down != down) pad::refresh();
}

bool runs() { return g_runs; }

}  // namespace desktop::pointer
