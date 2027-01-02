// Host input: keyboard and game controllers, read as a Wii U GamePad.
#pragma once
#include <cstdint>

namespace input {

// VPAD button bits (as returned in VPADStatus.hold)
enum : uint32_t {
    kA = 0x8000, kB = 0x4000, kX = 0x2000, kY = 0x1000,
    kL = 0x0020, kR = 0x0010, kZL = 0x0080, kZR = 0x0040,
    kPlus = 0x0008, kMinus = 0x0004, kHome = 0x0002,
    kUp = 0x0200, kDown = 0x0100, kLeft = 0x0800, kRight = 0x0400,
    kStickR = 0x00020000, kStickL = 0x00040000, kEasy = 0x00100000,
    kFast = 0x00200000,  // fast-forward by a button of its own; the game never sees it
};

struct PadState {
    uint32_t buttons = 0;
    float lx = 0, ly = 0, rx = 0, ry = 0;  // -1..1, +y = up
    bool touch = false;
    float tx = 0, ty = 0;                  // touch position on the GamePad screen, 0..1 from top left
};

void set_touch(bool down, float x, float y);
void set_pad(uint32_t buttons, float lx, float ly, float rx, float ry);

// GamePad rumble: a VPADControlMotor pattern (bit i = motor on during the i-th 1/120 s, least
// significant bit first; bits == 0 stops)
void rumble(const uint8_t* pattern, int bits);

PadState read();   // any thread
PadState now();    // as it is held, without taking the presses read() still has to report
bool held(uint32_t bits);  // the same

}  // namespace input
