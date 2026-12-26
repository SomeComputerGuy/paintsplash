#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "game_art.h"

namespace ui {

struct Lineup {
    struct Clip {
        int frames = 1;
        bool loop = false;
        std::vector<int> at, images;
        int image(float frame) const;
    };
    struct Figure {
        int index = 0, row = 0, lift = 0;
        std::string who;
        std::vector<ImagePtr> images;
        Clip walk, pose;
        float wide = 0, tall = 0;
        ImagePtr shown(float frame, bool posing) const;
    };
    ImagePtr logo, glow;
    float glow_pad = 0, logo_half = 0.5f;
    std::vector<Figure> top, bottom;
};

struct SetupLook {
    std::shared_ptr<const GameArt> art;
    Lineup lineup;
};

bool setup_file(const std::string& path);
bool has_setup_look(const std::string& game, const std::string& folder);
std::shared_ptr<const SetupLook> load_setup_look(const std::string& game, const std::string& folder);
void keep_setup_look(const std::string& from, const std::string& game, const std::string& folder);
std::vector<std::string> setup_look_folders(const std::string& folder);

class SetupScene {
public:
    void place(float w, float h, Rect icon_left, Rect icon_right, const SetupLook& look, float card_tall, float card_wide);
    float card_top() const { return card_top_; }
    void draw(Canvas& c, const SetupLook& look, float seconds);

private:
    struct Path {
        std::vector<std::pair<float, float>> points;
        std::vector<float> along;
    };
    struct Spot {
        float mid = 0, wide = 0, tall = 0;
    };
    Path path(float size, float low, const std::vector<Rect>& taken) const;
    Spot spot(Rect card, float row_top, const std::vector<Rect>& taken) const;
    float peek_scale(const Spot& s, const Lineup::Figure& f) const;
    void star(Canvas& c, const SetupLook& look, int side, int i, float along, float seconds) const;
    void peek(Canvas& c, const SetupLook& look, float seconds) const;

    float w_ = 0, h_ = 0, k_ = 1, card_top_ = 0, logo_mid_ = 0, logo_wide_ = 0, row_scale_ = 0, reach_ = 0, star_size_ = 0, star_gap_ = 1;
    std::vector<float> placed_, slots_;
    Path path_[2];
    Spot spot_[2];
};

void draw_meter(Canvas& c, const GameArt& art, Rect to, float level);
constexpr float kMeterWide = 362, kMeterTall = 44;

}  // namespace ui
