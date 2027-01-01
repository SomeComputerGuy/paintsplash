[Back to Paint Splash](../README.md)

# Features

## Platforms

- Android phones, handhelds and foldables
- Android TV
- Windows
- Windows on ARM
- Linux (x86-64 and 64-bit ARM), as an AppImage, a Flatpak or a `.tar.gz`
- Mac

## Game versions

- USA
- Europe
- Japan

## Screens

- Two screens: the game on top, the GamePad below
- One screen
- What enemies say while you choose cards, also with one screen
- Foldables: both pictures at once
- TV over USB-C
- A second window on a computer
- Computers: the display can switch to the game's resolution in full screen (off by default, on in the Orange Pi 5 profile)
- Level map
- Face down to pause

## Graphics

- Resolution from 0.5x to 4x, separate for each screen
- Dynamic resolution
- Aspect ratio: Original, Expand, Stretch or Crop; Expand shows more of the scene instead of the black bars on screens that are not 16:9, such as the Steam Deck, many tablets and most phones
- Enlarging, when the picture is smaller than the display: the usual way, or FSR 1 (AMD) for sharper edges
- Edge smoothing: the game's own, SMAA (the picture stays crisper) or none
- Shadows: All, Near only or Off
- Sharper sun shadows (off by default)
- HDR for a TV, monitor, handheld or phone that has it: the sky, lamps and effects shine brighter, with a setting for the brightness of white (off by default)
- Asks a TV to switch to its game mode by itself (ALLM; Android, if TV and device support it)
- Depth of field on or off
- Bloom strength
- Colors and sharpness: sharpening, saturation, brightness, contrast and gamma of the 3D picture; counters, text and menus stay as they are (nothing changed by default)
- Performance overlay: frame rate, load, temperatures; optionally battery charge and power use in watts
- Profiles for the AYN Thor, Shield TV Pro, Pixel 10/11, Pixel 10/11 Pro and Orange Pi 5
- Android with an Adreno graphics chip: the built-in Turnip driver, or your own driver package
- CPU wait fix: the game wastes no processor time while it waits

## Frame rate

- Native 30
- Native 60
- Native 90, for displays with 90, 180 or 360 Hz
- Native 120
- Native 180, for displays with 180 or 360 Hz
- Native 240
- Interpolated 60 (2x 30)
- Interpolated 90 (3x 30), for displays with 90, 180 or 360 Hz
- Interpolated 120 (4x 30)
- Interpolated 120 (2x 60)
- Interpolated 240 (2x 120)
- Lossless 60 (2x 30) \*
- Lossless 90 (3x 30), for displays with 90, 180 or 360 Hz \*
- Lossless 120 (4x 30) \*
- Lossless 120 (2x 60) \*
- Lossless 240 (2x 120) \*

\* Needs `Lossless.dll` from your own copy of Lossless Scaling.

## Controls

- Touch
- Controller
- Keyboard and mouse
- TV remote in the menus
- Easy buttons: Start opens the settings, Select leaves a finished level
- Button pictures of your own controller in the game: Wii U, Xbox, PlayStation, Nintendo, keyboard
- Fast-forward cutscenes, also speech in battles
- Change any button, also with a keyboard on Android
- Mouse buttons and wheel for any button or action
- Stick directions on buttons
- L and R page through the battle cards, both together start Battle Spin
- In the battle card menu, down on the left stick no longer goes back and wipes the paint (B and the D-pad do); with one display, it goes to the buttons below the cards
- Shortcuts for saving and loading a state, mute, fast-forward and more
- Dead zone and range of the sticks, with a live picture
- Rumble strength, buzz for the touch buttons
- Set up controllers that are not recognized (computers)
- A switch for the Wii Remote and the Wii U Pro Controller by Bluetooth (Windows and Mac; off by default, not yet tried with a real one)
- Layout editor for the touch controls

## Game changes

- Battle speed (2 or 3 times)
- Skip battle card flick
- Faster battle card menu
- Show enemy HP bars
- Show enemy damage numbers
- Show card stats and enemy max HP
- Equal battle cards on one pile that shows how many there are
- Card upgrades: with a full deck, a better card replaces its weaker version
- Cards won in the red bonus room land side by side (always on)
- Instant text
- Hold A to keep speech going
- Skip the opening fade
- Intro Skip: a new game starts without the opening video
- A skips the title animation (always on)
- Skip the Port Prisma opening
- Shuffled cards: for a new game, the battle cards in the levels change places by a number; the same number puts them in the same places
- Show everything on the map
- Cutouts on the top screen

## Challenges

- Stronger enemies
- More enemy HP
- Bosses use Roy's paint effects
- Harder enemy groups
- Faster enemies
- Feints
- Unblockable attacks (announced by a red "!")
- Ambushes
- Mario slowly loses HP
- Defeat costs coins
- Unpainted cards
- Things cost paint
- Sleep Hammer
- Kamek hides cards
- Kamek uses purple paint
- Fewer 1-Up Mushrooms
- No Roshambo coins

## Cheats

- First strike always wins
- One-hit kills
- Perfect attacks
- Level-up damage boost
- Perfect blocks
- No boss one-shots
- Partners in boss battles
- Stronger partners
- Disable Kamek
- Fleeing always works
- More battle cards per turn (2, 3 or 4)
- Free Battle Spin
- Unlimited HP
- Hearts heal fully
- Mushrooms heal fully
- Keep unused cards
- Never lose cards
- Painted cards (with an option for real Thing cards too)
- Replicas count as real
- No limit on Things
- Real Things in Battle Spin
- Boss Things in Battle Spin
- Free shops (including snack bars and sneaking into Roshambo)
- Card shop sells everything
- 9999 coins
- Unlimited paint
- Hammer Scraps x2, x5 or x10
- More paint on level up
- Fast Mario
- Leave a level at any time

## Mods by others (deprecated)

- Cemu graphic packs
- Mods that replace game files

## Saves

- Save states, each can be deleted (Saves, Save states)
- Continue where I left off
- Five earlier game saves are kept automatically: each time you save in the game, the save before it is kept. The five are spread out, from the save just before to much older ones. Besides these five, a save with over an hour more play time than the one that replaced it always stays. Bring one back under Settings > Saves > Earlier saves; your current save then goes into the list
- Start a new game at any time (Saves): your save goes to the earlier saves and always stays there
- Backup and restore
- A game save from the Cemu emulator: choose Cemu's folder under Settings > Saves > Restore. With several accounts you choose which one. A save from another region works too, but the app asks first; a damaged one is refused
- Your own folders
- Portable mode on a computer
- In the settings, a dot marks each option that is not at its default; Reset this page puts the options of one page back. With a profile, its values count as the default. The profile itself stays
- Restart button in the settings (Game, If something goes wrong)
- Safe mode: starts the game once with the original resolution, 30 fps and no mods or cheats

## Sound

- Volume of the music, the effects, the background (wind, water, birds, crowds) and the GamePad speaker (menus, cards, cutouts), each on its own
- Music while the game is being prepared: R skips to the next song, L goes back to the start of the song or to the one before (your own buttons and keys for L and R)
- Volume boost
- Surround sound (5.1), off by default, with a speaker test (on Linux with PipeWire or PulseAudio; with ALSA alone the sound stays stereo)
