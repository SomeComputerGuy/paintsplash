#pragma once
#include <string>
#include <vector>

#include "../ui/settings_view.h"

namespace desktop::lossless {

constexpr int kRate = 100, kNative = 1000, kNative120 = 2000;
constexpr float kSlowDisplay = 45;

void use(const std::string& data);
bool there();
bool generated();
int chosen();
void apply();
ui::Row row();
bool dropped(const std::vector<std::string>& files);

}  // namespace desktop::lossless
