#pragma once
#include <string>

namespace menu_bg {
constexpr int W = 1920, H = 1080, MAX_W = 3840, MAX_H = 2160;
bool build(const std::string& gameDir, const std::string& outDir, int w, int h);
}
