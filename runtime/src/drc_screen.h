#pragma once
namespace drc_screen {
struct Cover {
    bool field, coverIn, menuClosed, menuCamera, otherCamera;
    float button;
};
float kind(const Cover& c);
void on_swap();
float now();
}
