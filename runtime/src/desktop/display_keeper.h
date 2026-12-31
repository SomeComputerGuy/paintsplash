#pragma once

namespace desktop::display_keeper {

// An X server keeps a switched display when the program that switched it dies. A small second process waits for the end of this one and then puts the display back
#ifdef __linux__
void start(int width, int height);  // before the switch to this size: it notes how the displays are
void stop();                        // the display is back
int run(int argc, char** argv);     // the second process; -1: this is not it
#else
inline void start(int, int) {}
inline void stop() {}
inline int run(int, char**) { return -1; }
#endif

}  // namespace desktop::display_keeper
