#pragma once
namespace drc_screen {
constexpr float kCards = -2;
struct Cover {
    bool field, coverIn, menuClosed, menuCamera, otherCamera;
    float button;
    bool battleCamera = false;
};
float kind(const Cover& c);
void on_swap();
float now();
bool battle(const Cover& c);
bool battle_now();
}
