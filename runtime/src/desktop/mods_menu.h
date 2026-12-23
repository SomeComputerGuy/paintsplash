#pragma once
#include <functional>
#include <string>
#include <vector>

#include "../ui/settings_view.h"

namespace desktop::mods_menu {

std::vector<ui::Row> rows();
bool dropped(const std::vector<std::string>& files);
bool ask_restart(std::function<void()> later);

}  // namespace desktop::mods_menu
