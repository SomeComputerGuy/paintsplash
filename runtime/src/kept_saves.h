#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <vector>

#include "folders.h"

// Game saves the game has replaced, kMost of them from just now to long ago: folders save-kept-DATE in the folder of the program's own files.
// save-latest there is a copy of the save as it is now, made after each saving. The game's next saving therefore never
// waits: what it replaces is already on the disk and only gets a new name.
// save-before-import-DATE: what a new game, a save brought back or brought in, or a save state of another game has replaced, and any save with over an hour more play than the one after it. Only the player deletes those.
namespace kept_saves {

constexpr int kMost = 5;

struct Kept {
    std::filesystem::path folder;
    int64_t saved;
};
// What the save itself says: played for so long, and the number of its shuffled cards. -1: not known, not shuffled
struct About {
    int minutes = -1, number = -1;
};
About about(const std::filesystem::path& save);
std::vector<Kept> list(const std::filesystem::path& home);
std::vector<std::filesystem::path> all(const std::filesystem::path& home);
bool is_earlier(const std::filesystem::path& folder);  // one of the above, wherever it lies: to be copied from, never the save folder itself

bool settle(const std::filesystem::path& save, const std::filesystem::path& home, const std::function<bool()>& unchanged = nullptr);
// The present save goes to those that always stay, and its place is empty. false: it could not be put away and is still there
bool start_anew(folders::Places& places, const std::filesystem::path& home);
bool put_away(const std::filesystem::path& save, const std::filesystem::path& home);  // a copy goes to those that always stay
// Before a save state is loaded (the game stands still): of = playing() when it was made. When it is not of the present game, a
// copy of the present save goes to those that always stay. false: it could not be put away, the state must not be loaded.
bool make_way(uint64_t of);
bool make_way(uint64_t of, const std::filesystem::path& save, const std::filesystem::path& home);
void reads_save();  // the game reads its save (title, also after Game Over): from here on it plays that one, no longer a loaded state
uint64_t playing(const std::filesystem::path& save);  // key of the save the running game belongs to, 0: it was never saved
bool same(const std::filesystem::path& a, const std::filesystem::path& b);  // what the game wrote; empty folders and mlc, which the program makes itself, do not count
bool room(const std::filesystem::path& save, const std::filesystem::path& home);

void start(const std::filesystem::path& home);
void written();

}  // namespace kept_saves
