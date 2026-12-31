// "Find the best settings": which graphics settings hold the chosen frame rate on this device, measured with the picture the game
// stands still at (vk/still_picture.h). Only suggests; the menus save what the player accepts.
#pragma once
#include <map>
#include <string>
#include <vector>

namespace best_settings {

using Values = std::map<std::string, int>;  // by the option's name: resolutions in percent (0: the display's), the others as in the settings file

enum class State {
    Idle,
    Running,
    Found,      // `values` are better than the player's
    Same,       // the player's are the best ones already
    Lightest,   // nothing holds; `values` come closest, none when the player has them already
    Processor,  // the processor is the limit: other graphics settings do not help
    Later,      // no numbers from play with the settings of now: play first
    Failed,     // no picture to measure with, or parts of it are still missing
    Memory,     // too little memory to measure at all
    Other,      // play misses the frame rate though the graphics of now are fast enough for it
};

struct Report {
    State state = State::Idle;
    int percent = 0, left = 0;  // seconds, about
    bool memory = false;        // larger pictures or sharper shadows were left out: too little memory
    Values values;              // only those that differ from the player's
};

const std::vector<std::string>& options();  // the settings it looks at, in the order they are shown
bool start(const Values& now, bool two_displays);  // the game stands still; `now` has every option
void cancel();                              // returns at once: Running until everything is as before, then Idle
void stop();                                // the same, but waits for that
Report report();

}  // namespace best_settings
