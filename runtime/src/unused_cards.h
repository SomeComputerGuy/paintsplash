#pragma once
#include <string>

namespace unused_cards {
inline constexpr bool kOnByDefault = true;

std::string patch();
void enable(bool on);
}
