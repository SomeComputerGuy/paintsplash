# Paint Splash

![Paint Splash](docs/banner.jpg)

[<img src="https://img.shields.io/badge/Obtainium-Add%20to%20Obtainium-blueviolet?style=for-the-badge&logo=android" alt="Add to Obtainium" height="32">](https://apps.obtainium.imranr.dev/redirect?r=obtainium://add/https://github.com/SomeComputerGuy/paintsplash)
[<img src="https://img.shields.io/github/v/release/SomeComputerGuy/paintsplash?style=for-the-badge&label=Latest%20release" alt="Latest release" height="32">](https://github.com/SomeComputerGuy/paintsplash/releases/latest)
[<img src="https://img.shields.io/github/downloads/SomeComputerGuy/paintsplash/total?style=for-the-badge&label=Downloads" alt="Total downloads" height="32">](https://github.com/SomeComputerGuy/paintsplash/releases)

Paint Splash is a native port of Paper Mario: Color Splash (Wii U) for Android, Windows, Linux and Mac.
It is a static recompilation: the game's PowerPC code is recompiled to ARM code or x86-64 code, the
Wii U system libraries the game uses are reimplemented, and the graphics run on Vulkan. It plays with
two displays, as on the Wii U, or with one.

**Beta.** v0.5.0 is the current release, on the
[releases page](https://github.com/SomeComputerGuy/paintsplash/releases). New in it: more cheats,
less work for Interpolated 60 and 120, timing fixes for Native 60, and on Android the sound comes back
after every pause.
[What works](#what-works) says what was checked and what was not. Expect bugs.

**No game files are included.** You need your own decrypted copy of the game. Nothing here helps you
get one.

## Legal

Paint Splash is an unofficial fan project. It is not affiliated with, endorsed by or sponsored by
Nintendo or Intelligent Systems. "Paper Mario", "Color Splash", "Wii U" and related names are
trademarks of their owners and are used here only to say which game this software works with.

This repository contains no game code and no game assets: no executables, no recompiled or
disassembled game code, no textures, models, audio or text from the game, and no console keys. It
contains only the tools and the runtime that run the game from files you supply.

Paint Splash is only for playing a copy of the game that you own and dumped yourself from your own
disc or console. We do not condone piracy and will not help anyone obtain the game.

All artwork in this repository, including the app icon, was made for this project and uses no
third-party characters or artwork.

## Install

You need your own copy of the game as a decrypted Cemu archive (`.wua`), see [Game files](#game-files),
and one of these devices. Download the file for yours from the
[releases page](https://github.com/SomeComputerGuy/paintsplash/releases); `VERSION` stands for the
version, for example `v0.5.0`.

| Your device | File |
| --- | --- |
| Android 11 or newer with a 64-bit ARM processor: almost every phone, handheld and TV box | `paintsplash-arm64-v8a-VERSION.apk` |
| Android 11 or newer with an Intel or AMD processor | `paintsplash-x86_64-VERSION.apk` |
| Windows 10 or 11 PC with an Intel or AMD processor | `paintsplash-windows-x86_64-VERSION.zip` |
| Windows 11 PC with an ARM processor | `paintsplash-windows-aarch64-VERSION.zip` |
| Linux PC with an Intel or AMD processor | `paintsplash-linux-x86_64-VERSION.AppImage` or `.tar.gz` |
| Linux on a 64-bit ARM processor | `paintsplash-linux-aarch64-VERSION.AppImage` or `.tar.gz` |
| Mac with Apple silicon (M1 or newer), macOS 13.3 or newer | `paintsplash-macos-arm64-VERSION.zip` |

A computer needs a graphics driver with Vulkan. Linux means Ubuntu 22.04 or another system of that
age or newer.

1. Install or unpack it.
   - Android phone or handheld: install the APK.
   - Android TV: install the same APK the way your box installs apps from files, for example with
     `adb install`. The app appears on the TV's home page. You play with a game controller (Bluetooth
     or USB); the remote works in the menus.
   - Windows: unpack the whole folder and start `PaintSplash.exe`. If Windows shows a blue warning,
     choose More info, then Run anyway.
   - Linux: make the AppImage executable and start it, or unpack the `.tar.gz` and start `paintsplash`.
   - Mac: unpack it and open `PaintSplash`. The app is not notarized by Apple, so macOS refuses the
     first time: choose Done, then Open Anyway in System Settings, Privacy & Security.
2. Start it and choose your `.wua` file. On a TV, put the file on a USB drive, or copy it into the
   folder the app names; the app has its own file list there. On a computer you can also drop the file
   on the window.
3. Wait while the game is extracted and its code is compiled for your device. This happens once. It
   takes several minutes, on a slow device up to half an hour.
4. Play. See [Displays](#displays) and [Controls](#controls).

### Updating

- First back up your game save: Settings > Saves > Back up. Android does not let you go back to an
  older version without uninstalling the app, and uninstalling can delete your game save.
- Android: install the new APK over the old one. On a computer: unpack or download the new version
  and start it. If you use a `portable` folder, move it beside the new program.
- Your game save, your settings and the extracted game stay. You do not need the `.wua` again.
- After an update, only the parts of the game code that changed are compiled again.
- Save states from earlier versions may not load, so save inside the game before you update.

### Displays

- Two displays (AYN Thor and similar handhelds): the game is on top and the GamePad picture below.
  Settings > Graphics sets the shape of the bottom picture: Fit, Stretch or Extend. Extend fills the
  rest with game art, and Level map shows a map of the level there while you play. Show everything on
  the map also shows areas and items you have not found yet.
- One display (phones, TV boxes): the whole game is in one picture, like the game's Off-TV Play. You
  play with touch buttons or a controller.
- Computer: the game starts in one window, with the whole game in one picture. F10 (fn+F10 on a Mac)
  opens a second window for the GamePad picture; the level map can be shown there. F11 or Alt+Enter
  (Option+Return on a Mac) switches full screen.
- A phone or handheld connected to a TV: "This device with a TV" under Settings > Graphics chooses
  what the device does (GamePad, Play here, Put down). This has not been tried on a real TV.

### Controls

- Controller: Start (+ on Nintendo controllers) opens the settings. Select (−) is the Wii U's +: it
  leaves a finished level. In a level, D-pad down opens the Game Menu and D-pad up closes it; on the
  world map, where the D-pad moves Mario, Select opens and closes it. With Settings > Controls >
  "Easy buttons" off, a short press of Start is the Wii U's +, holding it opens the settings, and
  Select opens the Game Menu. The first time a controller is used, the app offers to set it up.
- Battles can be played with a controller alone on one display: every battle button shows the
  controller button that presses it, and the D-pad or the left stick reaches all of them. Battle Spin
  starts when you hold L or R; the button fills up while you hold it.
- Touch: the Menu button on the picture or Android's Back gesture opens the settings.
- Keyboard on a computer: these are the keys at first, and you can change them. The mouse is the touch
  pen.

| Keys | Wii U | Keys | Wii U |
| --- | --- | --- | --- |
| W A S D | Left stick | Arrow keys | Right stick |
| K or Space, J, L, I | A, B, X, Y | 1, 2, 3, 4 | D-pad up, down, left, right |
| Q, E | L, R | Left Shift, C | ZL, ZR |
| Enter | + (held: settings) | Tab | Game Menu |
| X, V | Stick clicks | Esc | Settings |

Settings > Controls changes the controller buttons and the keys.

### Frame rate

Settings > Graphics > Frame rate. The list only offers what your display can show.

- Native 30: the game draws 30 pictures a second, as on the Wii U.
- Native 60: the game itself draws 60 pictures a second. It is new, off at first, and needs a fast
  device. It stays on until you change it: if the game does not run smoothly, choose Native 30.
- Interpolated 60 and Interpolated 120: Paint Splash calculates pictures in between. "(2x 30)" in the
  name means two pictures shown for each of the game's 30, "(2x 60)" two for each of Native 60's.
- Lossless 60, 90 and 120: the pictures in between come from Lossless Scaling. This needs
  `Lossless.dll` from your own copy of Lossless Scaling. Choose the file under Lossless Scaling on the
  same page; the Lossless rates are in the list after that. It was developed and tested with the DLL
  from version 3.2.2 (7,521,280 bytes); the app warns about other versions.

### Resolution and shadows

Settings > Graphics > Resolution has one group for the TV picture and one for the GamePad picture; with
two displays they are called Top screen and Bottom screen.

- Rendering resolution: the size the game is drawn at. Automatic fits the display or window. Higher
  is sharper and more demanding.
- Dynamic resolution: lowers the rendering resolution, down to 540p, when the game cannot keep its
  frame rate, and raises it again when it can.
- Output resolution (Android): the size of the finished picture; the display enlarges it. Lower is
  less work and softer. It is never below the rendering resolution.

Settings > Graphics > Picture quality > Shadows: All, Near only (none far from the camera) or Off.
Near only and Off are less work for weaker devices.

### Known problems

- Devices with 3 GB of memory, such as the NVIDIA Shield TV Pro: Android can end the game shortly
  after you press Home. Save in the game first, or turn on "Continue where I left off" under
  Settings > Saves.
- On such devices, loading a save state after playing for a while can also end the game. Save in the
  game first.
- Native 60 is new: not every place in the game has been checked with it.
- Interpolated 60 and 120: when the device cannot keep up, shadows, dust and water move less smoothly for a while.
- Interpolated 60 and 120: on devices with less than 4.5 GB of memory, such as the Shield TV Pro, dust, water, fog
  and see-through things move at the game's own rate; the camera, characters and shadows are smooth.
- Interpolated 60 and 120: when Mario turns around, single pictures can show a thin strip beside him, or he is
  missing for one picture.
- Foldables: after unfolding, the lower picture can stay covered until Mario can walk again. If you
  unfold during a battle, one picture stays until the battle ends. The title shows a dark patch at
  the left edge of the lower picture.
- Windows on ARM and Mac: the game has not been played there yet. PCs with AMD graphics have not been
  tested.

### Help

Report a problem on the [issues page](https://github.com/SomeComputerGuy/paintsplash/issues), with
your device, the version and what you did. On Android, "Share game logs" under About and licenses in
the settings gives you the log; after a crash, the app offers to report it. On a computer, the crash
page names the log file. Please do not attach game files.

### Recommended settings (AYN Thor)

Settings > Graphics > Profile > AYN Thor sets these. It is the default for a new installation on a
Thor.

- Rendering resolution, Top screen: 1080p
- Rendering resolution, Bottom screen: Automatic
- Dynamic resolution: Off
- Edge smoothing: Off
- Shadows: All
- Frame rate: Interpolated 60 (2x 30)
- Bottom screen shape: Extend, with Level map on
- Cutouts on the top display: On

### Recommended settings (Shield TV Pro)

Settings > Graphics > Profile > Shield TV Pro sets these. It is the default for a new installation on
a Shield TV Pro (2019).

- Rendering resolution, TV picture: 720p
- Output resolution: 720p
- Rendering resolution, GamePad picture: Automatic
- Dynamic resolution: Off
- Edge smoothing: Off
- Depth of field and sharper textures: On
- Bloom strength: 100%
- Shadows: All
- Frame rate: Interpolated 60 (2x 30)

## Game files

Setup accepts a decrypted Cemu archive (`.wua`) of your own copy. On a computer it also accepts a
folder of the decrypted game with the folders `code`, `content` and `meta`; that one is played from
where it is.

| Release | Title ID | Version | SHA-256 of `code/main.rpx` | Status |
| --- | --- | --- | --- | --- |
| USA | `00050000-1F600A00` | 16 | `0b6993a5b83e9e0a844c0fea549503ebf728399f64406cae17fd4cff27e219dc` | Tested |
| Japan | `00050000-1F600900` | 16 | same as USA | Tested |
| Europe | `00050000-1F600B00` | 0 | `6c6369eaf984994ac64cde79b4244a4622bab5dc153e0e07a4fe5f5d60d7f7b2` | Tested |

Archives made by different tools differ byte for byte, so compare the executable, not the archive.
Setup refuses other versions of the game.

### Where files are kept

| | Android | Linux | Windows | Mac |
| --- | --- | --- | --- | --- |
| Game files | `Android/data/io.github.somecomputerguy.paintsplash/files/game` | `~/.local/share/paintsplash/game` | `%LOCALAPPDATA%\PaintSplash\data\game` | `~/Library/Application Support/PaintSplash/game` |
| Game save | `.../files/save` | `.../save` | `...\data\save` | `.../save` |
| Save states | `.../files/states` | `.../states` | `...\data\states` | `.../states` |
| Settings | inside the app | `.../settings` (a file) | `...\data\settings` (a file) | `.../settings` (a file) |

Each of the four can be moved to a folder of your own: Settings > Game > Folders. The files are copied and
compared first; the old ones stay until you delete them there. On Linux, `XDG_DATA_HOME` is followed if it is set.

On a computer, a folder named `portable` beside the program (the .AppImage, `PaintSplash.exe`,
`PaintSplash.app`) holds everything instead: game, save, save states, settings, mod packs and caches. Make it
yourself, empty, to keep Paint Splash on a USB drive; nothing is moved into it for you. If a Mac
does not use it, move `PaintSplash.app` by itself to another folder in Finder, put `portable` beside it there
and start it again.

On Android, uninstalling the app deletes the standard folders, including your game save, unless you tell Android
to keep the data. A folder of your own stays: after installing again, choose it under Settings > Game > Folders.

## What works

Played on real devices:

- AYN Thor (Android 13, two displays), the device Paint Splash is developed on: the game from first
  setup into gameplay with all three releases, in all their languages; shops and cutouts; 1080p and
  1440p; Interpolated 60 and 120, and Lossless frame generation; one display instead of two; save
  states, backups and restores; the Qualcomm system driver, the bundled Turnip driver and a Turnip
  driver installed by the user; the Thor's own controls, the controller setup and the performance
  overlay. Test versions of v0.5.0 were played there too.
- NVIDIA Shield TV Pro (2019, 3 GB of memory) with a controller: setup, play and battles on a TV at
  720p with Interpolated 60. It did not hold Native 60.
- Google Pixel phones (Pixel 10 and 11, PowerVR graphics) with the USA release and v0.3.0: the game
  plays on one display. They have not been tried with later versions.
- A Windows PC with Intel graphics, with keyboard and mouse: an early test version of v0.4.0 started
  and played at 1440p and 30 pictures a second. Battles, cutouts and a controller were not checked
  there.

Checked by our own test runs, not by a player:

- Linux: `x86_64` with Intel and NVIDIA graphics, `aarch64` with NVIDIA graphics.
- Mac: GitHub's machines build the app and test it on macOS 26 without the game.
- Windows on ARM: GitHub's machine builds the program and checks that it starts.
- The `x86_64` APK, in the Android emulator on a PC.

Not tested yet:

- The game on a Mac and on a Windows PC with an ARM processor.
- AMD graphics on any computer.
- Lossless frame generation on Windows and on a Mac.
- Native 60 in every place of the game.
- Any real Android device other than the ones above, including the AYANEO Pocket DS, phones with a
  Mali or Xclipse graphics chip and TV boxes other than the Shield TV Pro.
- The fixes in the bundled Turnip driver for coloured lines or stripes on newer Snapdragon phones,
  such as the Galaxy S25+ and S23. Nobody has confirmed them on such a phone yet.
- Both pictures at once on a real Samsung foldable or tablet.
- A phone connected to a real TV over USB-C. This has only run with simulated displays.
- The `x86_64` APK on a real device. It runs on the system's GPU driver: it has no Turnip driver and
  cannot use driver packages.
- The fallback to the system GPU driver on a real device.
- Two controllers connected at once, and sound over Bluetooth.
- Dynamic resolution, changing single controller buttons, "Face down = pause" and graphic packs.
  These are in the app but have not been checked on a real device.

## Features

A ticked box means the feature is done. See [What works](#what-works) for what has been tested.

### Game

- [x] Plays the recompiled game
- [x] Compiles the game code on the device at first setup; after an update only the parts that changed
- [x] USA release
- [x] Japanese and European releases, with German, Italian, Dutch, Russian and Portuguese from the European release
- [x] Android, Windows and Linux
- [x] Android TV with a controller; the remote works in the menus
- [ ] Windows on ARM and Mac (the game has not been played there)
- [ ] `x86_64` APK for Intel and AMD processors (untested on a real device)

### Graphics

- [x] Vulkan renderer
- [x] Rendering resolution for each of the two pictures, from 0.5x up to what suits the display (at most 4x)
- [x] Output resolution on Android
- [x] Edge smoothing, depth of field and bloom can be changed; shadows: All, Near only or Off
- [x] Graphics profiles for the AYN Thor and the Shield TV Pro
- [ ] Dynamic resolution (in the app, untested)
- [ ] Extend: the bottom display filled with game art around the GamePad picture, with a map of the level (preliminary)
- [ ] One display: the whole game in one picture (preliminary)
- [x] Computer: a second window for the GamePad picture or the level map, and full screen
- [ ] Both pictures at once on an unfolded foldable: the game above, the GamePad picture below (preliminary)
- [x] Cutouts on the top display, large and sharp
- [ ] TV over USB-C, with the device as the GamePad or put down (in the app, untested on a real TV)
- [ ] FXAA and other post-processing

### Frame rate

- [x] Native 30
- [ ] Native 60, off by default: the game itself draws 60 pictures a second (new, not checked everywhere)
- [x] Interpolated 60 or 120: the camera, Mario, other characters, shadows, dust, water and see-through things move smoothly (dust, water and see-through things only with 4.5 GB of memory or more)
- [x] Lossless frame generation with your own `Lossless.dll`

### GPU drivers (Android)

- [x] Bundled Turnip driver for Adreno GPUs
- [x] Install your own driver packages (AdrenoTools format)
- [x] Automatic fallback to the system driver

### Mods

- [x] Built-in performance fix ("CPU wait fix"), on by default
- [ ] Keep unused cards, on by default: battle cards you chose but did not get to use come back to your deck with their paint (tested on a computer only)
- [ ] Card upgrades, on by default: with a full deck, a better version of a basic card replaces the weaker one, and the card shop takes the weaker one in trade (tested on a computer only)
- [ ] Cemu graphic packs (in the app, untested)
- [ ] Native code mods (mod SDK)
- [x] Cheats, off by default, can be switched while you play: first strikes that win at once against many normal enemies, perfect attacks, perfect blocks, no chance visits by Kamek, unlimited HP, hearts and Mushroom cards that heal fully, painted cards, never lose cards, free card shop, 9999 coins, unlimited paint, Hammer Scraps that count 2, 5 or 10 times

### Menu

- [x] In-app menu that pauses the game, styled with art built from your game files, with the title music and the game's menu sounds
- [x] The menu works with touch, a controller, a TV remote, or mouse and keyboard
- [x] Title music while the game is set up, with a Sound button to turn it off

### Saves and settings

- [x] Back up, restore and delete the game save; a restore keeps the save it replaces
- [x] Save states
- [x] Back up and Restore also take the save states and the settings
- [x] Your own folders for the game files, the game save, the save states and the settings, also on a memory card
- [x] Portable mode on a computer: everything in one folder beside the program
- [x] Continue where I left off: saves your place when you leave the app and starts there next time
- [x] Safe mode: starts the plain game once, without frame generation and mods; the app offers it after a crash, and offers to reset the picture settings

### Controls

- [x] The handheld's built-in controls
- [x] Controller setup, offered the first time a controller is used: it asks whether the face buttons work by letter or by position, where that differs, then lets you try them
- [ ] Changing single controller buttons (in the app, untested)
- [x] Easy buttons: Start for the settings, Select for the Wii U's +, D-pad down and up for the Game Menu
- [x] Touch controls
- [x] Layout editor for the touch controls
- [x] Keyboard and mouse on a computer; the keys can be changed
- [x] The Game Menu, the card shop, the squeezing shop and cutting out with the D-pad and the sticks
- [x] Battles with a controller alone on one display: marks on the battle buttons, D-pad to every button, Battle Spin by holding L or R
- [x] The world map with the D-pad
- [ ] The whole game with a controller alone on one display (preliminary)
- [ ] Face down = pause: the game pauses and the display turns off while the device lies face down (in the app, untested)

### Audio and overlay

- [x] GamePad speaker sounds through the device or computer speakers
- [x] Performance overlay: frame rate, frame time, CPU and GPU load, temperatures, current settings
- [ ] Master, music and effects volumes

## Build

Releases are built by GitHub Actions: `release.yml` builds the two APKs and, through `linux.yml` and
`windows.yml`, the Linux and Windows packages; `macos.yml` adds the Mac package. `android.yml` builds
the two APKs for every push. The workflow files list the packages each system needs. No build
contains game code.

### Android, on Linux

You need JDK 25 and the Android SDK with platform 37.2, build tools 37.0.0, CMake 4.1.2 and NDK
30.0.16248370.

```sh
# LLVM 20.1.8 for the on-device recompiler, into build/llvm/install
bash tools/android/build-llvm.sh

# the bundled Turnip driver, into ~/.cache/paintsplash-turnip/out
bash tools/android/build-turnip.sh

# the APK
cd android
./gradlew -PpaintsplashPublicRelease=true :app:assembleRelease
```

Both scripts look for the NDK in `~/Android/Sdk/ndk/`; set `ANDROID_NDK` to point them elsewhere.
Signing needs a key: set `PAINTSPLASH_KEYSTORE`, `PAINTSPLASH_KEYSTORE_PASSWORD` and
`PAINTSPLASH_KEY_ALIAS`, or write `android/keystore.properties`. The APK is written to
`android/app/build/outputs/apk/release/`.

For a device with an x86_64 processor, run `ANDROID_ABI=x86_64 bash tools/android/build-llvm.sh`
and add `-PpaintsplashAbi=x86_64` to the Gradle command. That APK has no Turnip driver.

### Linux

On Ubuntu 22.04 or newer, on the processor you build for. You need clang and clang++ (the releases
use clang 20 on ARM and the NDK's clang on x86_64), CMake, Ninja, NASM, pkg-config, `glslc` (the
Android NDK has one for x86_64; `tools/linux/build-glslc.sh` builds it into `build/glslc-linux`) and
the development packages listed in `linux.yml`.

```sh
export CC=clang CXX=clang++
bash tools/linux/build-llvm.sh        # LLVM 20.1.8, into build/llvm-linux/install
cmake -S . -B build/linux -G Ninja -DCMAKE_BUILD_TYPE=Release -DPAINTSPLASH_DESKTOP=ON \
  -DCMAKE_EXE_LINKER_FLAGS=-static-libstdc++ -DGLSLC=/path/to/glslc
ninja -C build/linux paintsplash
tools/linux/package.sh build/linux out VERSION
```

The program is `build/linux/paintsplash`; `package.sh` makes the AppImage and the `.tar.gz` in `out`.

### Windows

In an MSYS2 shell on Windows, with CMake, Ninja, NASM, Python, ImageMagick and `glslc`. The compiler
is llvm-mingw; `get-tools.sh` downloads it.

```sh
bash tools/windows/get-tools.sh build/llvm-mingw
ROOT=$(cygpath -m "$PWD")
export LLVM_MINGW=$ROOT/build/llvm-mingw PATH=$PWD/build/llvm-mingw/bin:$PATH
bash tools/windows/build-llvm.sh      # into build/llvm-windows/install
cmake -S . -B build/windows -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=$ROOT/cmake/mingw.cmake -DGLSLC=C:/path/to/glslc.exe
ninja -C build/windows paintsplash
bash tools/windows/package.sh build/windows out VERSION
```

For an ARM processor, set `WINDOWS_ARCH=aarch64` first and build on a Windows PC with an ARM
processor; `tools/windows/build-glslc.sh` builds `glslc` there.

### Mac

On a Mac with Apple silicon, with Xcode's compiler, CMake, Ninja, `glslc` and clang 20 from Homebrew
(`llvm@20`).

```sh
export MACOSX_DEPLOYMENT_TARGET=13.3
LLVM_BUILD_DIR=$PWD/build/llvm-macos bash tools/linux/build-llvm.sh
cmake -S . -B build/macos -G Ninja -DCMAKE_BUILD_TYPE=Release -DPAINTSPLASH_DESKTOP=ON \
  -DGLSLC=/path/to/glslc
ninja -C build/macos paintsplash
tools/macos/package.sh build/macos out VERSION
```

## Credits

Paint Splash is licensed under the Mozilla Public License 2.0 (see `LICENSE`). It builds on:

- [ZeldaWWHDRecomp](https://github.com/ZeldaWWHDRecomp/ZeldaWWHDRecomp) (MPL-2.0): the recompiler, the runtime and the renderer started from this project.
- [GreenNaugahyde/ZeldaWWHDRecompAndroid](https://github.com/GreenNaugahyde/ZeldaWWHDRecompAndroid) (MPL-2.0): the Android port this app started from.
- [Nycolazs/WindWakerHD-Android-Plus](https://github.com/Nycolazs/WindWakerHD-Android-Plus) (MPL-2.0): the interpolation started from this project, and several renderer and GPU driver fixes.
- [Cemu](https://github.com/cemu-project/Cemu) (MPL-2.0, `runtime/third_party/cemu/LICENSE.txt`): the GPU address library and the shader decompiler are vendored; `runtime/src/espresso_fp.c` and parts of the OS layer follow Cemu.
- [Mesa](https://www.mesa3d.org/) (MIT): the bundled Turnip driver, built from commit 8b3940659b by `tools/android/build-turnip.sh` with the three patches in `tools/android/turnip/patches` (all MIT): two tell it how newer Qualcomm chips store the picture, one stops an error the graphics chip reports for every picture on Adreno 7xx. Its notices are in `runtime/third_party/mesa-turnip/LICENSE`.
- The Color Splash "Improve Performance" Cemu graphic pack (CC0-1.0, `licenses/LICENSE-CC0.txt`): the built-in performance fix.
- Libraries: [{fmt}](https://github.com/fmtlib/fmt) (MIT), [Zstandard](https://github.com/facebook/zstd) (BSD-3-Clause) and LZMA SDK (public domain) in `runtime/third_party/`; glslang, Vulkan Memory Allocator, volk, libadrenotools, libarchive, XZ Utils and LLVM are downloaded by the build, for computers also SDL (Zlib), FFmpeg (LGPL-2.1-or-later), stb_truetype and, for the Mac, MoltenVK (Apache-2.0).

The app shows the full license texts under About and licenses.

Lossless frame generation (`runtime/src/vk/lsfg.cpp`) is our own code. The LSFG shaders it runs
are not part of this project: the app reads them from your own `Lossless.dll`.
