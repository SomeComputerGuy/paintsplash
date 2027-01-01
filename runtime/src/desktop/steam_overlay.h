#pragma once

namespace desktop::steam_overlay {
void start();
bool open();
bool game_mode();  // gamescope alone shows our window, so nobody would see a window of the system
}
