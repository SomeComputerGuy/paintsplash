#pragma once
namespace input { struct PadState; }

namespace talk_on {
extern const char* const kPatch;
void enable(bool on);
void read(const input::PadState& pad);
}
