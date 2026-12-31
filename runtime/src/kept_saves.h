#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <vector>

#include "folders.h"

// The last game saves the game has replaced: folders save-kept-DATE in the folder of the program's own files.
// save-latest there is a copy of the save as it is now, made after each saving. The game's next saving therefore never
// waits: what it replaces is already on the disk and only gets a new name.
namespace kept_saves {

constexpr int kMost = 5;

struct Kept {
    std::filesystem::path folder;
    int64_t saved;
};
std::vector<Kept> list(const std::filesystem::path& home);
std::vector<std::filesystem::path> all(const std::filesystem::path& home);

bool settle(const std::filesystem::path& save, const std::filesystem::path& home, const std::function<bool()>& unchanged = nullptr);
// The present save goes to those that always stay, and its place is empty. false: it could not be put away and is still there
bool start_anew(folders::Places& places, const std::filesystem::path& home);
bool put_aside(const std::filesystem::path& save, const std::filesystem::path& home);
bool same(const std::filesystem::path& a, const std::filesystem::path& b);  // what the game wrote; empty folders and mlc, which the program makes itself, do not count
bool room(const std::filesystem::path& save, const std::filesystem::path& home);
bool latest_is(const std::filesystem::path& home, const std::filesystem::path& save);

void start(const std::filesystem::path& home);
void written();

}  // namespace kept_saves
