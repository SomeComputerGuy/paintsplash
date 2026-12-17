#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace ui_icons {
bool unpack_lz(const std::vector<uint8_t>& in, std::vector<uint8_t>& out);
struct Request {
    std::string file;
    std::string texture;
};
int extract(const std::string& gameDir, const std::string& outDir, const std::vector<Request>& requests);
bool extract_font(const std::string& gameDir, const std::string& outDir, const std::string& font);
}
