#pragma once
#include <cstdint>

struct Cpu;

// The level map's pause: the game holds the level exactly as for its card menu, without the cards. Knows nothing about the page.
namespace map_hold {
extern const char* const kPatch;
uint32_t called();  // function of the game whose only call the patch replaces: the recompiler must keep it

void enable(bool on);  // setting "Level map"; off: open() does nothing, an open hold ends
bool open();           // any thread; waits up to a second until Mario stands, as the card menu does; false: the setting is off
void close();          // any thread
bool is_open();
// on the game's thread: true as the hold begins, false as it ends, by close() or by itself (a loaded state, the setting)
void set_listener(void (*changed)(bool open));

uint32_t pressed();  // for the page: what was pressed since the last call, L left out

void press(uint32_t buttons);  // for menu_pad, while it is open
bool asks();                  // for game_menu: the press that opens the card menu is wanted now
void forget();                // the card menu itself is wanted
void update(Cpu* c);          // once a picture
}
