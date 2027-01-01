#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace one_picture {
// Only our own setting decides whether the game draws one picture (its Off-TV Play) or two. Its buttons for that do nothing, its sign for them at the title stays hidden, and
// what the player chose on a console stays in the save file as it is.
extern const char* const kPatch;

void want(bool on);
void on_swap();
void after_read(const std::string& path, uint8_t* data, size_t size);
std::vector<uint8_t> for_file(const std::string& path, const uint8_t* data, size_t size);
}
