#pragma once
#include <string>
#include <vector>

namespace desktop::profiles {

std::vector<std::string> names();
int chosen();
int device();
int standard(const std::string& name, int usual);  // what the option is without the player: the profile's value first
void choose(int profile);
void first_start();
void changed(const std::string& name, int value);
void reset_picture();

}  // namespace desktop::profiles
