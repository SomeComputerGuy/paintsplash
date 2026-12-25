#pragma once
#include <string>
#include <vector>

#include "../ui/settings_view.h"

namespace desktop::lossless {

constexpr int kRate = 100, kNative = 1000;

void use(const std::string& data);
bool there();
bool generated();
void apply();
ui::Row row();
bool dropped(const std::vector<std::string>& files);

}  // namespace desktop::lossless
