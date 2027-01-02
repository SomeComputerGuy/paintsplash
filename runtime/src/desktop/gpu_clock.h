#pragma once

namespace desktop::gpu_clock {

void playing(bool on);  // Macs with Apple silicon: writes the GPU's clock into the log while the game runs and at each change

}  // namespace desktop::gpu_clock
