#pragma once
#include <cstdint>

namespace drc_screen {
constexpr float kCards = -2;
struct Cover {
    bool field, coverIn, menuClosed, menuCamera, otherCamera;
    float button;
    bool battleCamera = false;
    uint32_t menu = 0;
    bool cards = false;
};
float kind(const Cover& c);
void on_swap();
float next();
bool battle(const Cover& c);
bool battle_now();
bool cards_now();
bool other_now();
}
