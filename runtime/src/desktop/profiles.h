#pragma once
#include <string>
#include <vector>

namespace desktop::profiles {

std::vector<std::string> names();
int chosen();
void choose(int profile);
void first_start();
void changed(const std::string& name, int value);
void reset_picture();

}  // namespace desktop::profiles
