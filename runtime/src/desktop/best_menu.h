#pragma once
#include <string>

#include "../ui/settings_view.h"

namespace desktop::best_menu {

void use_names(std::string (*scale_name)(int percent, int lines), std::string (*rate_name)());
ui::Row row();
ui::Row hint_row();
bool first_offer();  // true once for every choice of settings
void offer();        // the question, over the game
void tick();
void reset();

}  // namespace desktop::best_menu
