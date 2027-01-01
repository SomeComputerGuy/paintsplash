#pragma once
#include <array>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "canvas.h"

namespace ui {

struct GameArt {
    struct Figure {
        ImagePtr image;
        Rect seen;
    };
    struct Star {
        int frames = 1;
        std::vector<std::array<float, 6>> colours;
    };
    std::unordered_map<std::string, ImagePtr> pictures;
    ImagePtr space, space_mask;
    float scroll_x = 0, scroll_y = 0;
    int step = 1;
    std::vector<Star> stars;
    std::vector<std::vector<Figure>> cast;

    ImagePtr get(const std::string& name) const;
    void draw_space(Canvas& canvas, float seconds) const;
};

struct Peeker {
    int frames = 1;
    std::vector<std::pair<int, int>> keys;
    std::vector<ImagePtr> images;
    float wide = 0, tall = 0;
    const ImagePtr& at(float frame) const;
};

ImagePtr load_rgba(const std::string& file);
ImagePtr load_packed(const std::string& file, int box[4]);
std::vector<std::string> game_art_files();
bool has_game_art(const std::string& game, const std::string& folder);
void keep_game_art(const std::string& from, const std::string& game, const std::string& folder);
std::vector<Peeker> load_peekers(const std::string& game, const std::string& folder);
std::shared_ptr<const GameArt> load_game_space(const std::string& game, const std::string& folder);  // only space and space_mask
std::shared_ptr<const GameArt> load_game_art(const std::string& game, const std::string& folder, bool cast);

}  // namespace ui
