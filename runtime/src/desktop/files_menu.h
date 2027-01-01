#pragma once
#include <functional>
#include <string>
#include <vector>

#include "../ui/settings_view.h"

namespace desktop::files_menu {

ui::Row back_up();
ui::Row restore();
ui::Row kept_saves();
ui::Row new_game();
ui::Row delete_save();
ui::Row remove_game();
void dropped(const std::vector<std::string>& files);
void work(const char* status, std::function<std::function<void()>()> job, bool can_stop = false);
void look(std::function<std::function<void()>()> job);  // one that changes nothing: the player need not wait for its drive
void tick();
void reset();

}  // namespace desktop::files_menu
