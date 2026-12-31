#pragma once
#include <functional>
#include <string>
#include <vector>

namespace desktop::backup {

struct Parts {
    bool save = false, states = false, settings = false;
    bool any() const { return save || states || settings; }
};

struct Found {
    Parts parts;
    std::vector<int> slots;
    std::string error;
};

struct Kept {
    std::string folder, when;
    bool imported = false;  // set aside before a file was brought in, not by the game's own saving
};

void use(const std::string& data);
Parts there();
int states_megabytes();
std::string name(const Parts& parts);
std::string write(const std::string& file, const Parts& parts);

Found read(const std::vector<std::string>& files);
Found read_kept(const std::string& folder);
Found read_cemu(const std::string& folder);
std::string restore(const Parts& parts, std::vector<int>& refused, bool from_kept = false);
void forget();
std::vector<Kept> kept();

bool finish();
bool delete_save();
bool remove_game(const std::vector<std::string>& made);

}  // namespace desktop::backup
