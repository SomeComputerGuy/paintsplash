#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace menu_bg {
constexpr int W = 1920, H = 1080, MAX_W = 3840, MAX_H = 2160;
bool build(const std::string& gameDir, const std::string& outDir, int w, int h);
bool build_space(const std::string& gameDir, const std::string& outDir);
bool build_art(const std::string& gameDir, const std::string& outDir);
constexpr uint64_t LINEUP_PIXELS = 16u << 20;
bool setup_file(const std::string& path);
bool build_lineup(const std::string& gameDir, const std::string& outDir, uint64_t budget = LINEUP_PIXELS);
constexpr uint64_t DRC_PIXELS = 8u << 20;
bool build_drc_art(const std::string& gameDir, const std::string& outDir, uint64_t budget = DRC_PIXELS);
bool read(const std::string& file, int w, int h, uint8_t* rgba, size_t stride, int box[4]);
}
