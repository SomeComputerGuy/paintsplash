#pragma once

namespace desktop::power {

struct Battery {
    int percent = -1;  // -1: none, or not known
    float watts = -1;  // what the whole device draws from it now; -1 when not known
};
Battery battery();    // a few seconds old: some computers take long to answer
bool has_battery();
bool holds_back();    // the system slows the computer to save the battery or against heat, or that cannot be told

}  // namespace desktop::power
