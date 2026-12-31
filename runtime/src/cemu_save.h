#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

// The game saves in a folder of the Cemu emulator (mlc01/usr/save/00050000/TITLE/user/ACCOUNT), found from any folder
// above or inside it. Android has the same rules in CemuSave.java, for the folders its chooser gives.
namespace cemu_save {

struct Save {
    std::filesystem::path folder;
    uint64_t title = 0;  // 0: not known
    std::string account;
    int64_t saved = 0;
    bool whole = false;
    bool ours = false;  // lies as this program keeps a save, not as Cemu does
    std::vector<std::filesystem::path> user, common;
};
struct Found {
    std::vector<Save> saves;  // those of the title first, then the newest first
    bool cut_short = false;   // there were more folders than it looks into
    bool present = false;     // the save in use was there; it is never one of the saves
};
Found look(const std::filesystem::path& chosen, uint64_t title, const std::filesystem::path& present, const std::function<bool()>& stop = nullptr);

bool save_name(const std::string& name);
bool whole(const std::string& name, const std::string& bytes);

}  // namespace cemu_save
