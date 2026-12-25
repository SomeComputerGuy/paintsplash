<p align="center"><img src="docs/banner.jpg" alt="Paint Splash" width="760"></p>

<h1 align="center">Paint Splash</h1>

<p align="center">
Paper Mario: Color Splash, from your own copy,<br>
on Android, Windows, Linux and Mac.
</p>

<div align="center">

[<img src="https://img.shields.io/badge/Obtainium-Add%20to%20Obtainium-blueviolet?style=for-the-badge&logo=android" alt="Add to Obtainium" height="28">](https://apps.obtainium.imranr.dev/redirect?r=obtainium://add/https://github.com/SomeComputerGuy/paintsplash) [<img src="https://img.shields.io/github/v/release/SomeComputerGuy/paintsplash?style=for-the-badge&label=Latest%20release" alt="Latest release" height="28">](https://github.com/SomeComputerGuy/paintsplash/releases/latest) [<img src="https://img.shields.io/github/downloads/SomeComputerGuy/paintsplash/total?style=for-the-badge&label=Downloads" alt="Total downloads" height="28">](https://github.com/SomeComputerGuy/paintsplash/releases)

</div>

Paint Splash brings the Wii U game to phones, handhelds, TVs and computers. It is a native port: the game's own code, translated for your device. On an AYN Thor you get both Wii U pictures, one on each display. Everywhere else, one display is enough.

> [!NOTE]
> It's a beta, so expect bugs. And bring your own decrypted copy of the game: there are no game files in here, and nothing here helps you get one.

## Legal

Paint Splash is an unofficial fan project. It is not affiliated with, endorsed by or sponsored by Nintendo or Intelligent Systems. "Paper Mario", "Color Splash", "Wii U" and related names are trademarks of their owners and are used here only to say which game this software works with.

This repository contains no game code and no game assets: no executables, no recompiled or disassembled game code, no textures, models, audio or text from the game, and no console keys. It contains only the tools and the runtime that run the game from files you supply.

Paint Splash is only for playing a copy of the game that you own and dumped yourself from your own disc or console. We do not condone piracy and will not help anyone obtain the game.

All artwork in this repository, including the app icon, was made for this project and uses no third-party characters or artwork.

## Installation

### 1. Prepare your game files

You need your own copy of the game as a decrypted Cemu archive (`.wua`). The USA, European and Japanese releases all work. On a computer, a decrypted folder with `code`, `content` and `meta` is fine too, and is played from where it is. On a TV, put the file on a USB drive.

<details>
<summary>Check your copy</summary>

Setup refuses versions it can't play. If you want to compare yours, this is the SHA-256 of `code/main.rpx`:

- **USA** (`00050000-1F600A00`, version 16) and **Japan** (`00050000-1F600900`, version 16): `0b6993a5b83e9e0a844c0fea549503ebf728399f64406cae17fd4cff27e219dc`
- **Europe** (`00050000-1F600B00`, version 0): `6c6369eaf984994ac64cde79b4244a4622bab5dc153e0e07a4fe5f5d60d7f7b2`

Don't compare the archives themselves: every tool makes them a little differently.

</details>

### 2. Get the app for your device

Download it from the [releases page](https://github.com/SomeComputerGuy/paintsplash/releases/latest). The end of the file name tells you which one is yours.

| Your device | Look for |
| --- | --- |
| Android phone, handheld or TV box | `arm64-v8a` .apk |
| Windows PC | `windows-x86_64` .zip |
| Linux PC | `linux-x86_64` .AppImage |
| Mac with Apple silicon | `macos-arm64` .zip |

<details>
<summary>Other processors, and what your system needs</summary>

- **Android** 11 or newer. For an Intel or AMD processor, take the `x86_64` .apk. It has no Turnip driver and can't use other driver packages.
- **Windows** 10 or 11. For Windows 11 on an ARM processor, take `windows-aarch64`.
- **Linux**: Ubuntu 22.04, or another system of that age or newer. For a 64-bit ARM processor, take `linux-aarch64`. Both also come as .tar.gz: unpack it and start `paintsplash`.
- **Mac**: M1 or newer, with macOS 13.3 or newer.
- Every computer needs a graphics driver with Vulkan.

</details>

### 3. Start it

- **Android:** install the APK and open it. On a TV, install it the way your box takes apps from files, for example with `adb install`. You play with a controller there; the remote works in the menus.
- **Windows:** unpack the whole folder and start `PaintSplash.exe`. If a blue warning pops up, choose More info, then Run anyway.
- **Linux:** make the AppImage executable and start it.
- **Mac:** unpack it and open `PaintSplash`. macOS says no the first time, because the app is not notarized by Apple. Choose Done, then Open Anyway in System Settings, Privacy & Security.

### 4. Pick your game and play

Choose your `.wua` file. On a computer you can also drop it on the window; on a TV you can also copy it into the folder the app shows you. The first time, the app prepares the game for your device. That takes several minutes, on a slow device up to half an hour.

**Careful on Android:** uninstalling the app deletes your save too, unless you tell Android to keep the data. You can keep your files in a folder of your own instead, under Settings > Game > Folders. That one stays: after installing again, just choose it there.

<details>
<summary>Where your files are, and playing from a USB drive</summary>

Look for `game`, `save`, `states` and `settings` in here:

- **Android:** `Android/data/io.github.somecomputerguy.paintsplash/files` (the settings stay inside the app)
- **Windows:** `%LOCALAPPDATA%\PaintSplash\data`
- **Linux:** `~/.local/share/paintsplash`, or under `XDG_DATA_HOME` if you set it
- **Mac:** `~/Library/Application Support/PaintSplash`

If you choose folders of your own, everything is copied and checked first. The old files stay until you delete them there.

To take it all with you on a USB drive, make an empty folder called `portable` next to the program. Everything is kept in there from then on, but what you already have isn't moved for you. When you update, move the folder next to the new program. If a Mac ignores it, move `PaintSplash.app` on its own to another folder in Finder, put `portable` next to it and start it again.

</details>

<details>
<summary>Updating later</summary>

Save inside the game, then back up under Settings > Saves > Back up. Install the new version over the old one, or on a computer just start the new one. Your game, your save and your settings are still there. The first start can take a little longer, because the parts of the game code that changed are prepared again.

Save states from an older version may not load. And Android won't let you go back to an older version without uninstalling, which can delete your save. That's what the backup is for.

</details>

## Displays

**Two displays**, like on the AYN Thor: the game is on top and the GamePad picture is below. The bottom can keep its shape, stretch, or fill up with game art and a map of the level. The map hides what you haven't found yet, unless you'd rather see everything.

**One display**, like on a phone or a TV: you get the whole game in one picture, like Off-TV Play on the Wii U.

**On a computer** it starts in one window. Press F10 for a second one with the GamePad picture or the map, and F11 for full screen.

You can also connect a phone or handheld to a TV. "This device with a TV" then appears under Settings > Graphics, where you choose which of the two shows what.

## Features

- Play by touch, with a controller, or with keyboard and mouse
- Every language of your release; the European one also has German, Italian, Dutch, Russian and Portuguese
- Sharper than on the Wii U: up to four times the resolution, depending on your display
- Smoother if your device can keep up: 60 or even 120 fps
- Big, sharp cutouts on the top display
- Save states, and picking up right where you left off
- Backups of your save and settings in one file, and a safe mode if something goes wrong
- Menus with the game's own art, music and sounds
- Two small card helpers, and cheats such as unlimited paint
- On Adreno chips, the Turnip graphics driver is built in, and you can add your own
- A performance overlay

The [full list](docs/FEATURES.md) shows every feature.

### Good to know

<details>
<summary><b>Controls</b></summary>

**Controller.** Start (+ on a Nintendo controller) opens the settings. Select is the Wii U's +, which leaves a finished level. In a level, D-pad down opens the Game Menu and D-pad up closes it; on the world map, Select does both. In battle, every button on the display shows which controller button presses it, and the D-pad or the left stick reaches them all. Hold L or R for a Battle Spin. The first time you use a controller, the app helps you set it up.

If you'd rather have Start as the +, turn off "Easy buttons" under Settings > Controls. A short press is then the +, holding Start opens the settings, and Select opens the Game Menu.

**Touch.** The Menu button or Android's Back gesture opens the settings. You can move the touch buttons where you want them.

**Keyboard and mouse.** The mouse is the touch pen. You can change the keys; these are the ones you start with:

| Key | Does | Key | Does |
| --- | --- | --- | --- |
| W A S D | Left stick | Arrows | Right stick |
| K or Space | A | J | B |
| L | X | I | Y |
| Q, E | L, R | Shift, C | ZL, ZR |
| 1 2 3 4 | D-pad up, down, left, right | X, V | Stick clicks |
| Enter | + (hold: settings) | Tab | Game Menu |
| Esc | Settings | F10 | Second window |
| F11 or Alt+Enter | Full screen | | |

Shift is the left one. On a Mac, use fn+F10 and Option+Return.

</details>

<details>
<summary><b>Frame rate and picture</b></summary>

Have an AYN Thor or a Shield TV Pro (2019)? A new installation starts with the settings we recommend. You can get them back under Settings > Graphics > Profile:

- **AYN Thor:** 1080p on top, Automatic below, Interpolated 60 (2x 30), the bottom on Extend with the level map, and cutouts on the top display
- **Shield TV Pro:** 720p for the TV picture and the output, Automatic for the GamePad picture, Interpolated 60 (2x 30)
- **Both:** shadows on All, depth of field and sharper textures on, bloom at 100%, edge smoothing and dynamic resolution off

On anything else, the frame rate is the setting to try first:

- **Native 30** is how the Wii U plays it.
- **Native 60** really draws 60 fps. It is new and needs a fast device. If it isn't smooth, go back to Native 30.
- **Interpolated 60 or 120** adds frames in between.
- **Lossless 60, 90 or 120** does that with Lossless Scaling. Choose `Lossless.dll` from your own copy under Settings > Graphics > Lossless Scaling, and these rates appear in the list. We tested the one from version 3.2.2.

You only see rates your display can show.

Too slow? Lower the rendering resolution, or set the shadows to Near only or Off. On Android, a lower output resolution helps too, but looks softer. Dynamic resolution lowers the rendering resolution for you, down to 540p, and only when it has to.

**Known problems:**

- **Interpolated 60 and 120:** shadows, dust and water can get less smooth when your device can't keep up. With less than 4.5 GB of memory, dust, water, fog and see-through things always move at the game's own rate. When Mario turns around, you may see a thin strip beside him, or miss him for a single frame.

</details>

<details>
<summary><b>Mods and cheats</b></summary>

**Mods** (Settings > Mods, on from the start)

- **Keep unused cards:** cards you chose in battle but didn't use come back, with their paint
- **Card upgrades:** with a full deck, a better card replaces its weaker version
- **Cutouts on the top display:** with two displays, draw your cutout on the big picture
- **Skip the opening fade:** the title picture appears at once

**Your own mods** (Settings > Mods > Mod packs)

- Cemu graphic packs, also ones that change the game's code
- Mods that replace game files

**Cheats** (Settings > Mods > Enable cheats, off from the start)

Switch them on and off while you play. Back up your save first.

- **First strike always wins:** jump on a normal enemy or hit it with the hammer, and it is beaten without a battle
- **Perfect attacks:** every attack is Excellent
- **Perfect blocks:** every attack that can be blocked is blocked
- **Disable Kamek:** he no longer bursts into battles to play tricks with your cards
- **Unlimited HP**
- **Hearts heal fully**
- **Mushrooms heal fully**
- **Painted cards:** all your cards are fully painted
- **Never lose cards:** cards you use come back to your deck
- **Free card shop**
- **9999 coins**
- **Unlimited paint**
- **Hammer Scraps:** each one counts 2, 5 or 10 times

</details>

## Known problems

- **With 3 GB of memory**, like the Shield TV Pro, Android may close the game soon after you press Home. Save in the game first, or turn on "Continue where I left off" under Settings > Saves. Loading a save state after playing for a while can end the game too.
- **Foldables:** after unfolding, the lower picture can stay covered until Mario can walk again. Unfold during a battle, and one picture stays until the battle ends. The title has a dark patch at the left edge of the lower picture.

<details>
<summary><b>Devices it has been played on</b></summary>

- **AYN Thor**, the device we develop on
- **NVIDIA Shield TV Pro** (2019)
- **Google Pixel 10 and 11**
- **A Windows PC** with Intel graphics

We run it on Linux ourselves, with Intel and NVIDIA graphics. Nobody has told us yet how it plays on a Mac, on Windows with an ARM processor or on AMD graphics. Have one of these, or another Android device? Tell us how it went!

</details>

## Help

Stuck, or found a bug? [Open an issue](https://github.com/SomeComputerGuy/paintsplash/issues) and tell us your device, the version and what you did. A log helps a lot. On Android, use "Share game logs" under About and licenses in the settings; after a crash, the app offers to report it. On a computer, the crash page tells you where the log is. Please don't attach game files.

## Thanks

Paint Splash builds on ZeldaWWHDRecomp, its Android port, WindWakerHD-Android-Plus, Cemu and Mesa. Thank you!

<details>
<summary>Everything it builds on</summary>

- [ZeldaWWHDRecomp](https://github.com/ZeldaWWHDRecomp/ZeldaWWHDRecomp) (MPL-2.0): the recompiler, the runtime and the renderer started from this project.
- [GreenNaugahyde/ZeldaWWHDRecompAndroid](https://github.com/GreenNaugahyde/ZeldaWWHDRecompAndroid) (MPL-2.0): the Android port this app started from.
- [Nycolazs/WindWakerHD-Android-Plus](https://github.com/Nycolazs/WindWakerHD-Android-Plus) (MPL-2.0): the interpolation started from this project, and several renderer and GPU driver fixes.
- [Cemu](https://github.com/cemu-project/Cemu) (MPL-2.0, `runtime/third_party/cemu/LICENSE.txt`): the GPU address library and the shader decompiler are vendored; `runtime/src/espresso_fp.c` and parts of the OS layer follow Cemu.
- [Mesa](https://www.mesa3d.org/) (MIT): the bundled Turnip driver, built from commit 8b3940659b by `tools/android/build-turnip.sh` with the three patches in `tools/android/turnip/patches` (all MIT): two tell it how newer Qualcomm chips store the picture, one stops an error the graphics chip reports for every picture on Adreno 7xx. Its notices are in `runtime/third_party/mesa-turnip/LICENSE`.
- The Color Splash "Improve Performance" Cemu graphic pack (CC0-1.0, `licenses/LICENSE-CC0.txt`): the built-in performance fix.
- Libraries: [{fmt}](https://github.com/fmtlib/fmt) (MIT), [Zstandard](https://github.com/facebook/zstd) (BSD-3-Clause) and LZMA SDK (public domain) in `runtime/third_party/`; glslang, Vulkan Memory Allocator, volk, libadrenotools, libarchive, XZ Utils and LLVM are downloaded by the build, for computers also SDL (Zlib), FFmpeg (LGPL-2.1-or-later), stb_truetype and, for the Mac, MoltenVK (Apache-2.0).

The app shows the full license texts under About and licenses. Lossless frame generation (`runtime/src/vk/lsfg.cpp`) is our own code. The LSFG shaders it runs are not part of this project: the app reads them from your own `Lossless.dll`.

</details>

Paint Splash is licensed under the [Mozilla Public License 2.0](LICENSE). Want to build it yourself? [Here is how](docs/BUILD.md).
