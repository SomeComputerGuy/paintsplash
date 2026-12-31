#pragma once
#include <cstdint>
#include "native_rate.h"

namespace drc_start {
constexpr uint32_t kBlack = 0xFF000000;

class Start {
public:
    uint32_t step(char scene, uint32_t veil, bool only_picture = false) {
        if (scene != 'C' && scene != 'D') {
            waiting_ = scene != 'E' && scene != 'G';
            dark_ = false;
            frames_ = 0;
        } else if (waiting_) {
            const bool dark = veil >> 24 == 255;
            dark_ |= dark;
            waiting_ = dark_ ? dark : ++frames_ < native_rate::pictures(kPatience);
        }
        return waiting_ && !only_picture ? kBlack : veil;
    }

private:
    static constexpr int kPatience = 15;
    bool waiting_ = true, dark_ = false;
    int frames_ = 0;
};
}
