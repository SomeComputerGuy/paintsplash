#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace one_picture {
constexpr uint8_t kOurs = 2;

void want(bool on);
void on_swap();
void after_read(const std::string& path, uint8_t* data, size_t size);
std::vector<uint8_t> for_file(const std::string& path, const uint8_t* data, size_t size);
}
