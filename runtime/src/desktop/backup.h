#pragma once
#include <functional>
#include <string>
#include <vector>

#include "../cemu_save.h"

namespace desktop::backup {

struct Parts {
    bool save = false, states = false, settings = false;
    bool any() const { return save || states || settings; }
};

struct Found {
    Parts parts;
    std::vector<int> slots;
    std::string error, about;
    std::vector<cemu_save::Save> saves;  // more than one: the player chooses, take() brings it in
    bool cut_short = false;
};

struct Kept {
    std::string folder, when, about;  // about: play time and shuffled cards
    int64_t saved = 0;
    bool imported = false;  // set aside before a file was brought in, not by the game's own saving
};

void use(const std::string& data);
Parts there();
int states_megabytes();
std::string name(const Parts& parts);
std::string write(const std::string& file, const Parts& parts);

using Stop = std::function<bool()>;
Found read(const std::vector<std::string>& files, const Stop& stop);
Found read_kept(const std::string& folder);
Found read_cemu(const std::string& folder, const Stop& stop);
Found take(const cemu_save::Save& save);
std::string day(const cemu_save::Save& save);
std::string whose(const cemu_save::Save& save);
std::string restore(const Parts& parts, std::vector<int>& refused, bool from_kept = false);
bool unfinished();  // a restore neither ended nor taken back: no play before finish() has done it, what is saved then would be lost with it
void forget();
std::vector<Kept> kept();
bool room_to_keep();

bool finish();  // false: not yet, call it again
bool delete_save();
bool remove_game(const std::vector<std::string>& made);

}  // namespace desktop::backup
