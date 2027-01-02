#pragma once
#include <memory>
#include <string>
#include <vector>

#include "../ui/game_art.h"
#include "../ui/level_hud.h"

namespace desktop::level_page {

bool wanted();
void start(const std::string& game, const std::string& folder, const std::string& language, std::shared_ptr<const ui::GameArt> art);
void tick();
bool shown();  // now, in the second window or over the game
bool over();   // over the game
// in shares of the page; down: 1 pressed, 0 let go, -1 moved
bool touch(float x, float y, int down);
bool held();
void fingers(const std::vector<ui::LevelHud::Point>& all);
void wheel(float x, float y, float notches);
void stop();

}  // namespace desktop::level_page
