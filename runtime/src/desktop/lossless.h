#pragma once
#include <string>
#include <vector>

#include "../ui/settings_view.h"

namespace desktop::lossless {

constexpr int kRate = 100, kNative = 1000, kNative120 = 2000, kNative90 = 3000, kNative180 = 4000, kNative240 = 5000;
constexpr float kSlowDisplay = 45;

void use(const std::string& data);
bool there();
bool generated();
int chosen();
int chosen(float hz);  // on a display with this rate
int shown();  // for the menu: the display may switch for the chosen rate in a moment
int native_fps(int rate);
int pictures(int rate);  // shown in a second
void apply();
ui::Row row();
bool dropped(const std::vector<std::string>& files);

}  // namespace desktop::lossless
