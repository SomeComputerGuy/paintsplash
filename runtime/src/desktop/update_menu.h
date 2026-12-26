#pragma once
#include <vector>

#include "../ui/settings_view.h"

namespace desktop::update_menu {

std::vector<ui::Row> rows();
void tick();
void reset();

}  // namespace desktop::update_menu
