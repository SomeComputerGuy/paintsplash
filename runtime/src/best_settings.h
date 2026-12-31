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
    Lightest,   // clearly lighter ones do not hold; `values` come closest, none when they are hardly faster than the player's
    Processor,  // nothing holds: the game's own thread is too slow for the frame rate, and the graphics chip is not slower
    Later,      // no whole second of play here with the settings of now: play first
    Failed,     // no picture to measure with, or parts of it are still missing
    Memory,     // too little memory to measure at all
    Other,      // some pictures of play came late, but the paused one is fast enough
    Edge,       // the player's are as much as the device holds
    Heavier,    // the paused picture is too heavy, play before it was not
    Step,       // `values` are one resolution step lower and still too slow for the paused picture; lower ones were not tried
};

struct Report {
    State state = State::Idle;
    int percent = 0, left = 0;  // seconds, about; 0: not known yet
    bool memory = false;        // larger pictures or sharper shadows were left out: too little memory
    Values values;              // only those that differ from the player's
};

const std::vector<std::string>& options();  // the settings it looks at, in the order they are shown
bool start(const Values& now, bool two_displays);  // false: the game does not stand still (yet); `now` has every option
void cancel();                              // returns at once: Running until everything is as before, then Idle
void stop();                                // the same, but waits for that
Report report();
// a result that says all there is to say about the settings it leaves in use
inline bool settled(State s) { return s == State::Found || s == State::Same || s == State::Lightest || s == State::Processor || s == State::Other || s == State::Edge || s == State::Heavier; }

}  // namespace best_settings
