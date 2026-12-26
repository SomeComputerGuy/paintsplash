#pragma once
#include <cstdint>
#include <vector>
namespace game_state {
enum : uint32_t {
    kTitle = 1, kPlaying = 2, kMenu = 4, kMenuOpen = 8, kBattle = 16, kChoosing = 32, kCutout = 64, kOffTv = 128, kCanLeave = 256, kReady = 512, kSettings = 1024, kFading = 2048, kWorldMap = 4096, kLooking = 8192, kOffTvOurs = 16384, kCutLine = 32768, kCardsLeaving = 65536, kCutTop = 131072, kFastScene = 262144, kFastHint = 524288, kFilm = 1048576,
};
uint32_t read();
void on_swap();
void set_listener(void (*changed)(uint32_t state));
uint32_t now();
bool cut_start(float& x, float& y);
std::vector<float> cut_line(bool back);
uint64_t frames();
}
