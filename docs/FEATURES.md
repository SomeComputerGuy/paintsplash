[Back to Paint Splash](../README.md)

# Features

## Game

- [x] Plays the recompiled game
- [x] Compiles the game code on the device at first setup; after an update only the parts that changed
- [x] USA release
- [x] Japanese and European releases, with German, Italian, Dutch, Russian and Portuguese from the European release
- [x] Android, Windows and Linux
- [x] Android TV with a controller; the remote works in the menus
- [x] Windows on ARM and Mac
- [x] `x86_64` APK for Intel and AMD processors

## Graphics

- [x] Vulkan renderer
- [x] Rendering resolution for each of the two pictures, from 0.5x up to what suits the display (at most 4x)
- [x] Output resolution on Android
- [x] Edge smoothing (FXAA), depth of field and bloom can be changed; shadows: All, Near only or Off
- [x] Graphics profiles for the AYN Thor and the Shield TV Pro
- [x] Dynamic resolution
- [x] Extend: the bottom display filled with game art around the GamePad picture, with a map of the level
- [x] One display: the whole game in one picture
- [x] Computer: a second window for the GamePad picture or the level map, and full screen
- [x] Both pictures at once on an unfolded foldable: the game above, the GamePad picture below
- [x] Cutouts on the top display, large and sharp
- [x] TV over USB-C, with the device as the GamePad or put down

## Frame rate

- [x] Native 30
- [x] Native 60, off by default: the game itself draws 60 pictures a second
- [x] Interpolated 60 or 120: the camera, Mario, other characters, shadows, dust, water and see-through things move smoothly (dust, water and see-through things only with 4.5 GB of memory or more)
- [x] Lossless frame generation with your own `Lossless.dll`

## GPU drivers (Android)

- [x] Bundled Turnip driver for Adreno GPUs
- [x] Install your own driver packages (AdrenoTools format)
- [x] Automatic fallback to the system driver

## Mods

- [x] Built-in performance fix ("CPU wait fix"), on by default
- [x] Keep unused cards, on by default: battle cards you chose but did not get to use come back to your deck with their paint
- [x] Card upgrades, on by default: with a full deck, a better version of a basic card replaces the weaker one, and the card shop takes the weaker one in trade
- [x] Intro Skip, off by default: skips the opening video when you start a new game
- [x] Mod packs: Cemu graphic packs, also ones that change the game's code, and mods that replace game files
- [x] Cheats, off by default, can be switched while you play:
  - [x] First strike always wins
  - [x] Perfect attacks
  - [x] Perfect blocks
  - [x] Disable Kamek
  - [x] Free Battle Spin
  - [x] Unlimited HP
  - [x] Hearts heal fully
  - [x] Mushrooms heal fully
  - [x] Painted cards
  - [x] Never lose cards
  - [x] Free shops
  - [x] 9999 coins
  - [x] Unlimited paint
  - [x] Hammer Scraps count 2, 5 or 10 times

## Menu

- [x] In-app menu that pauses the game, styled with art built from your game files, with the title music and the game's menu sounds
- [x] The menu works with touch, a controller, a TV remote, or mouse and keyboard
- [x] Music while the game is set up: arrangements of the main theme from your game files, one after the other, with a Sound button to turn it off

## Saves and settings

- [x] Back up, restore and delete the game save; a restore keeps the save it replaces
- [x] Save states
- [x] Back up and Restore also take the save states and the settings
- [x] Your own folders for the game files, the game save, the save states and the settings, also on a memory card
- [x] Portable mode on a computer: everything in one folder beside the program
- [x] Continue where I left off: saves your place when you leave the app and starts there next time
- [x] Safe mode: starts the plain game once, without frame generation and mods; the app offers it after a crash, and offers to reset the picture settings

## Controls

- [x] The handheld's built-in controls
- [x] Controller setup, offered the first time a controller is used: it asks whether the face buttons work by letter or by position, where that differs, then lets you try them
- [x] Changing single controller buttons
- [x] Easy buttons: Start for the settings, Select for the Wii U's +, D-pad down and up for the Game Menu
- [x] Touch controls
- [x] Layout editor for the touch controls
- [x] Keyboard and mouse on a computer; the keys can be changed
- [x] The Game Menu, the card shop, the squeezing shop and cutting out with the D-pad and the sticks
- [x] Battles with a controller alone on one display: marks on the battle buttons, D-pad to every button, Battle Spin by holding L or R
- [x] The world map with the D-pad
- [x] The whole game with a controller alone on one display
- [x] Face down = pause: the game pauses and the display turns off while the device lies face down

## Audio and overlay

- [x] GamePad speaker sounds through the device or computer speakers
- [x] Performance overlay: frame rate, frame time, CPU and GPU load, temperatures, current settings
- [x] Music and effects volumes
