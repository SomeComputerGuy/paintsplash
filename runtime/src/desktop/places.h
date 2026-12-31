#pragma once
#include <string>
#include <vector>

#include "../folders.h"
#include "stage.h"

namespace desktop::places {

folders::Places& all();
bool by_launcher();
const std::filesystem::path& portable();
bool from_hidden_copy();
std::filesystem::path app_image();
bool in_flatpak();
bool no_gamescope_layer();  // in the Steam Deck's Game Mode, a Flatpak without the part of Flathub that HDR needs there
bool out_of_reach(const std::filesystem::path& file);  // a file dropped on the window of a Flatpak can be one it may not see
std::string shown(const std::filesystem::path& path);
std::string label(folders::Kind kind);
std::string day(int64_t time);

void load(const std::filesystem::path& data, const std::vector<std::filesystem::path>& closed);
bool lock();
bool reachable(Stage& stage, const windows::Options& options);
bool change(Stage& stage, const windows::Options& options);

bool later(const std::string& task);  // false: not written down, a restart would not do it
std::string task();

}  // namespace desktop::places
