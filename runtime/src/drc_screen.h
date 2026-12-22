#pragma once
namespace drc_screen {
constexpr float kCards = -2;
struct Cover {
    bool field, coverIn, menuClosed, menuCamera, otherCamera;
    float button;
};
float kind(const Cover& c);
void on_swap();
float now();
}
