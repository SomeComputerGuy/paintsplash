#pragma once
#include <string>
#include <string_view>

#include "canvas.h"

namespace ui {

std::string_view asset(const std::string& name);
ImagePtr picture(const std::string& name);
NinePatch nine_patch(const std::string& name);
ImagePtr picture_file(const std::string& path, int width);

}  // namespace ui
