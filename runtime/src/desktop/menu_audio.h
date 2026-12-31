#pragma once
#include <string>

#include "../ui/settings_view.h"

namespace desktop::menu_audio {

void prepare(const std::string& game);
void play(ui::Sound sound);
void set_boost(int db);
void set_muted(bool on);
void set_music_volume(float gain);
void set_effects_volume(float gain);
void music(bool on);
bool menu_music_on();
void toggle_menu_music();
void end();
void let_go();  // closes the output for a moment: the next sound opens it again
bool has_music(const std::string& game);
bool setup_music_on();
std::string setup_music_at();
void setup_music_from(const std::string& at);
void setup_music(const std::string& game);
void setup_music_step(bool forward);
void toggle_setup_music(const std::string& game);

}  // namespace desktop::menu_audio
