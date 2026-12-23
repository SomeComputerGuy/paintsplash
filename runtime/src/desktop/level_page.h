#pragma once
#include <memory>
#include <string>

#include "../ui/game_art.h"

namespace desktop::level_page {

bool wanted();
void start(const std::string& game, const std::string& folder, const std::string& language, std::shared_ptr<const ui::GameArt> art);
void tick();
bool shown();
bool touch(float x, float y, int down);
void stop();

}  // namespace desktop::level_page
