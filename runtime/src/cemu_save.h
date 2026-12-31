#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// The game save in a folder of the Cemu emulator (mlc01/usr/save/00050000/TITLE/user/ACCOUNT), found from any folder
// above or inside it. Android has the same rules in CemuSave.java, for the folders its chooser gives.
namespace cemu_save {

enum class Seen { Nothing, Save, OtherRegion, Damaged };
struct Found {
    Seen seen = Seen::Nothing;
    uint64_t title = 0;  // 0: not known
    std::vector<std::filesystem::path> user, common;
};
Found look(const std::filesystem::path& chosen, uint64_t title);

bool save_name(const std::string& name);
bool whole(const std::string& name, const std::string& bytes);

}  // namespace cemu_save
