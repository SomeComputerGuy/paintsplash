#pragma once
#include <string>
#include <vector>

namespace ui {

void use_language(const std::string& language, const std::string& region = "");
const std::string& language();
std::string text(const std::string& name, const std::vector<std::string>& values = {});
std::string count_text(const std::string& name, int n, const std::vector<std::string>& values = {});
std::vector<std::string> text_list(const std::string& name);

}  // namespace ui
