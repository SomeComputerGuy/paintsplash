#pragma once
#include <string>
#include <vector>

#include "../folders.h"
#include "stage.h"

namespace desktop::places {

constexpr const char* kCopiedFrom = "game-copy";  // in the data folder: the folder on a network drive, or the archive of a launcher, that the game there was made from

folders::Places& all();
bool by_launcher();
const std::filesystem::path& portable();
bool from_hidden_copy();
std::filesystem::path app_image();
bool in_flatpak();
bool out_of_reach(const std::filesystem::path& file);  // a file dropped on the window of a Flatpak can be one it may not see
std::string shown(const std::filesystem::path& path);
bool to_copy(const std::filesystem::path& game);  // a game folder on a network drive, which is not to be needed at every start. Asks the drive
std::string label(folders::Kind kind);
std::string day(int64_t time);

void load(const std::filesystem::path& data, const std::vector<std::filesystem::path>& closed);  // touches none of the player's folders
bool wait(Stage& stage, const windows::Options& options, const std::string& also = "");         // for the drives they are on, a while. false: the window was closed
bool lock();
bool reachable(Stage& stage, const windows::Options& options);
bool change(Stage& stage, const windows::Options& options);

bool later(const std::string& task);  // false: not written down, a restart would not do it
std::string task();

}  // namespace desktop::places
