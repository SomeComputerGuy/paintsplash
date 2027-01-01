// Callbacks from the runtime into the active host UI (desktop or Android).
#pragma once
#include <cstdint>
#include <string>

namespace host {

// VPADControlMotor vibration pattern: `bits` steps of 1/120 s (0 stops).
void rumble(const uint8_t* pattern, int bits);

// Opens the game's electronic manual at `link` (e.g. ":manual:OEBPS/index.html").
void open_manual(const std::string& link);

// Signals whether the game is listening to the GamePad microphone.
void mic_listening(bool on);

}  // namespace host
