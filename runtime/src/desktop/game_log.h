#pragma once
#include <filesystem>
#include <functional>
#include <string>

#include "../ui/dialog.h"
#include "../ui/settings_view.h"

// "Share game logs": one file with everything a report needs and nothing about the player, where a browser looks for files
namespace desktop::game_log {

std::function<std::filesystem::path()> collect();  // on the main thread. What it returns takes longer and may run on another one: writes the file, empty if it could not
ui::Dialog show(const std::filesystem::path& file);  // opens its folder. The last button is for new_issue
void new_issue(const std::string& title = "");

ui::Row row();

}  // namespace desktop::game_log
