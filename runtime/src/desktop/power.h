#pragma once

namespace desktop::power {

struct Battery {
    int percent = -1;  // -1: none, or not known
    float watts = -1;  // what the whole device draws from it now; -1 when not known
};
Battery battery();    // a few seconds old: some computers take long to answer
bool has_battery();
void playing(bool on);  // whether the game runs and is seen: macOS then counts it as work that must not wait

}  // namespace desktop::power
