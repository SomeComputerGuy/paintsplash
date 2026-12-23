#pragma once
#include <string>

#include "../ui/setup_page.h"
#include "../ui/settings_view.h"

namespace desktop::menu_audio {

void prepare(const std::string& game);
void play(ui::Sound sound);
void set_boost(int db);
void music(bool on);
void end();
bool has_music(const std::string& game);
ui::Button setup_button();
void setup_music(const std::string& game);
void toggle_setup_music(const std::string& game);

}  // namespace desktop::menu_audio
