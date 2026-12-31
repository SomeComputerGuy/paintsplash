#pragma once
#include <string>

#include "../ui/settings_view.h"

namespace desktop::best_menu {

ui::Row row(std::string (*scale_name)(int percent, int lines), std::string (*rate_name)());
void tick();
void reset();

}  // namespace desktop::best_menu
