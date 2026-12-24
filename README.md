# Paint Splash

![Paint Splash](docs/banner.jpg)

[<img src="https://img.shields.io/badge/Obtainium-Add%20to%20Obtainium-blueviolet?style=for-the-badge&logo=android" alt="Add to Obtainium" height="32">](https://apps.obtainium.imranr.dev/redirect?r=obtainium://add/https://github.com/SomeComputerGuy/paintsplash)
[<img src="https://img.shields.io/github/v/release/SomeComputerGuy/paintsplash?style=for-the-badge&label=Latest%20APK" alt="Latest release" height="32">](https://github.com/SomeComputerGuy/paintsplash/releases/latest)
[<img src="https://img.shields.io/github/downloads/SomeComputerGuy/paintsplash/total?style=for-the-badge&label=Downloads" alt="Total downloads" height="32">](https://github.com/SomeComputerGuy/paintsplash/releases)

Paint Splash is a native Android port of Paper Mario: Color Splash (Wii U) for handhelds and
phones with two displays or one. It is a static recompilation: the game's PowerPC code is recompiled
to ARM code (x86-64 code on Intel and AMD devices), the Wii U system libraries the game uses are
reimplemented, and the graphics run on Vulkan.

**Beta.** v0.3.2 is the current release. It is playable on the AYN Thor, the device it is developed
on, and has been played on Google Pixel phones (Pixel 10 and 11). Expect bugs.

**No game files are included.** You need your own dump of the game. Nothing here helps you get one.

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

You need:

- An Android 11 or newer device with a 64-bit ARM processor. The AYN Thor (Adreno 740) and
  Google Pixel phones (PowerVR graphics) have been used so far.
- Or one with a 64-bit Intel or AMD processor. It has its own APK, which has only run in the Android
  emulator on a PC so far.
- Your own dump of the game as a decrypted Cemu archive (`.wua`). See [Game files](#game-files).

Steps:

1. Download the APK from the [releases page](https://github.com/SomeComputerGuy/paintsplash/releases)
   and install it: `arm64-v8a` for almost every device, `x86_64` only for Intel and AMD processors.
2. Start the app and choose your `.wua` file, or the folder it is in.
3. Wait while the app extracts the game and compiles its code on the device. This happens once,
   and again after some app updates. An update from v0.2.0 is one of them; it does not need
   the `.wua` again.
4. Play. A device with two displays shows the game on top and the GamePad picture below. A device
   with one display plays the whole game in one picture (Single-screen mode), with touch buttons
   or a controller.

Windows: `paintsplash-windows-x86_64` is for PCs with an Intel or AMD processor,
`paintsplash-windows-aarch64` for Windows 11 PCs with an ARM processor; the ARM one has not been
tested on a real device yet.

Linux (Ubuntu 22.04 or another system of that age or newer): `paintsplash-linux-x86_64` is for PCs
with an Intel or AMD processor, `paintsplash-linux-aarch64` for computers with a 64-bit ARM
processor. Both were tested with NVIDIA graphics, the first one with Intel graphics as well.

Mac: `paintsplash-macos-arm64` is only for Macs with Apple silicon (M1 or newer) and needs macOS 13.3
or newer. Unpack it and open `PaintSplash`; the app is not notarized by Apple, so macOS refuses the
first time: choose Done, then Open Anyway in System Settings, Privacy & Security. GitHub's machines
built and tested the app on macOS 26 without the game; the game itself has not been played on a Mac yet.

### Known problems

- Save states from v0.2.0 are not supported. Save inside the game before you update;
  your game save stays.
- Foldables: after unfolding, the lower picture can stay covered until Mario can walk again. If you
  unfold during a battle, one picture stays until the battle ends. The title shows a dark patch at
  the left edge of the lower picture.
- Interpolated 60 and 120: when Mario turns around, single pictures can show a thin strip beside
  him, or he is missing for one picture.

### Recommended settings (AYN Thor)

Graphics > Profile > AYN Thor sets these. It is the default for a new installation on a Thor.

- Rendering resolution, TV picture: 1080p
- Rendering resolution, GamePad picture: Automatic
- Dynamic resolution: Off
- Frame rate: Interpolated 60 (2x 30)
- Bottom screen shape: Extend, with Level map on
- Cutouts on the top display: On

### Recommended settings (Shield TV Pro)

Graphics > Profile > Shield TV Pro sets these. It is the default for a new installation on a
Shield TV Pro (2019).

- Rendering resolution, TV picture: 720p
- Output resolution: 720p
- Rendering resolution, GamePad picture: Automatic
- Dynamic resolution: Off
- Edge smoothing, depth of field and sharper textures: On
- Bloom strength: 100%
- Shadows: Off
- Frame rate: Interpolated 60 (2x 30)

For Lossless, choose a Lossless frame rate, then under Lossless Scaling: Mode Performance, Motion
detail 100%.

Lossless frame generation needs `Lossless.dll` from your own copy of Lossless Scaling. It was
developed and tested with the DLL from version 3.2.2 (7,521,280 bytes); the app warns about other
versions.

## Game files

Setup accepts one format: a decrypted Cemu archive (`.wua`) of your own dump.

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
yourself, empty, to keep Paint Splash on a USB drive; nothing is moved into it for you.

On Android, uninstalling the app deletes the standard folders, including your game save, unless you tell Android
to keep the data. A folder of your own stays: after installing again, choose it under Settings > Game > Folders.

## What works

Checked on the AYN Thor:

- The game plays, from first setup into gameplay.
- Rendering at 1080p and 1440p.
- 60 and 120 pictures a second with our own interpolation, and with Lossless frame generation.
- Single-screen mode, cutouts on the top display and the shops.
- Save states made by this version.
- GPU drivers: the Qualcomm system driver, the bundled Turnip driver and a Turnip driver installed
  by the user.
- The Thor's own controls, the controller setup and the performance overlay.
- GamePad-only sounds play through the device speakers.
- Backing up, restoring and deleting the game save; backing up and restoring the settings.
- All three releases, in all their languages. A save from one release loads in the others.

Checked on Google Pixel phones (Pixel 10 and 11, PowerVR graphics) with the USA release and the
release candidates of v0.3.0:

- The game plays, also in Single-screen mode.
- Mario is no longer torn when he swings the hammer, the pictures in the Game Menu are in place, and
  the game runs much more smoothly than in the first release candidate.

Not tested yet:

- Any real device other than the AYN Thor and Google Pixel phones, including the AYANEO Pocket DS and
  phones with a Mali or Xclipse graphics chip.
- The v0.3.1 fixes in the bundled Turnip driver for coloured lines or stripes on newer Snapdragon
  phones, such as the Galaxy S25+ and S23. Nobody has confirmed them on such a phone yet.
- Interpolated 60 and 120 with one display on a real phone.
- Both pictures at once on a real Samsung foldable or tablet.
- A real TV. TV over USB-C has only run with simulated displays.
- The `x86_64` APK on a real device. It runs on the system's GPU driver: it has no Turnip driver and
  cannot use driver packages.
- The fallback to the system GPU driver on a real device (tested only on a PC with fake drivers).
- Two controllers connected at once, and sound over Bluetooth.
- Dynamic resolution, changing single controller buttons, and graphic packs. These are in the app but
  have not been checked on a real device.

## Features

A ticked box means the feature is done. See [What works](#what-works) for what has been tested.

### Game

- [x] Plays the recompiled game
- [x] Compiles the game code on the device at first setup and after updates that need it
- [x] USA release
- [x] Japanese and European releases, with German, Italian, Dutch, Russian and Portuguese from the European release
- [ ] `x86_64` APK for Intel and AMD processors (untested on a real device)

### Graphics

- [x] Vulkan renderer
- [x] Rendering resolution per screen, from 0.5x up to what suits the display (at most 4x)
- [x] Edge smoothing, depth of field, bloom and shadows can be changed
- [ ] Dynamic resolution (in the app, untested)
- [ ] Extend: the bottom screen filled with game art around the GamePad picture, with a map of the level (preliminary)
- [ ] Single-screen mode: the whole game in one picture (preliminary)
- [ ] Both screens at once on an unfolded foldable: the game above, the GamePad picture below (preliminary)
- [x] Cutouts on the top display, large and sharp
- [ ] TV over USB-C, with the device as the GamePad or put down (in the app, untested on a real TV)
- [ ] FXAA and other post-processing

### Frame rate

- [ ] 60 native, off by default: the game itself draws 60 pictures a second. It needs a fast device; when 60 is not held, the game goes on at 30 for a while
- [x] Interpolated 60 or 120 pictures a second: the camera and Mario move smoothly, other characters at 30
- [x] LSFG frame generation with your own `Lossless.dll`
- [ ] Smooth motion for the other characters too

### GPU drivers

- [x] Bundled Turnip driver for Adreno GPUs
- [x] Install your own driver packages (AdrenoTools format)
- [x] Automatic fallback to the system driver

### Mods

- [x] Built-in performance fix, on by default
- [ ] Cemu graphic packs (in the app, untested). Before v0.3.0, packs that change game code could be compiled wrongly
- [ ] Native code mods (mod SDK)
- [ ] Cheats

### Menu

- [x] In-app menu that pauses the game, styled with art built from your game files, with the title music and the game's menu sounds (v0.2.0)
- [x] Controller navigation of the menu (v0.2.0)
- [x] Title music while the game is set up, with a Sound button to turn it off

### Saves and settings

- [x] Back up, restore and delete the game save; a restore keeps the save it replaces
- [x] Save states (v0.1.0; see Known problems)
- [x] Back up and Restore also take the save states and the settings
- [x] Your own folders for the game files, the game save, the save states and the settings, also on a memory card
- [x] Continue where I left off: saves your place when you leave the app and starts there next time
- [x] Safe mode: starts the plain game once, without frame generation and mods; the app offers it after a crash

### Controls

- [x] The handheld's built-in controls
- [x] Controller setup, offered the first time a controller is used: it asks whether the face buttons work by letter or by position, where that differs, then lets you try them
- [ ] Changing single controller buttons (in the app, untested)
- [x] Touch controls
- [x] Layout editor for the touch controls
- [x] The Game Menu, the card shop, the squeezing shop and cutting out with the D-pad and the sticks
- [ ] The whole game with a controller alone on one display (preliminary)

### Audio and overlay

- [x] GamePad speaker sounds through the device speakers
- [x] Performance overlay: frame rate, frame time, CPU and GPU load, temperatures, current settings
- [ ] Master, music and effects volumes

## Build

Releases are built by GitHub Actions (`.github/workflows/release.yml`); `android.yml` builds the
same two APKs for every push. To build it yourself on Linux you need JDK 25 and the Android SDK with
NDK 30.0.16248370.

```sh
# LLVM 20.1.8 for the on-device recompiler, into build/llvm/install
bash tools/android/build-llvm.sh

# the bundled Turnip driver, into ~/.cache/paintsplash-turnip/out
bash tools/android/build-turnip.sh

# the APK; contains no game code
cd android
./gradlew -PpaintsplashPublicRelease=true :app:assembleRelease
```

Both scripts look for the NDK in `~/Android/Sdk/ndk/`; set `ANDROID_NDK` to point them elsewhere.
Signing needs a key: set `PAINTSPLASH_KEYSTORE`, `PAINTSPLASH_KEYSTORE_PASSWORD` and
`PAINTSPLASH_KEY_ALIAS`, or write `android/keystore.properties`. The APK is written to
`android/app/build/outputs/apk/release/`.

For a device with an x86_64 processor, run `ANDROID_ABI=x86_64 bash tools/android/build-llvm.sh`
and add `-PpaintsplashAbi=x86_64` to the Gradle command. That APK has no Turnip driver.

## Credits

Paint Splash is licensed under the Mozilla Public License 2.0 (see `LICENSE`). It builds on:

- [ZeldaWWHDRecomp](https://github.com/ZeldaWWHDRecomp/ZeldaWWHDRecomp) (MPL-2.0): the recompiler, the runtime and the renderer started from this project.
- [GreenNaugahyde/ZeldaWWHDRecompAndroid](https://github.com/GreenNaugahyde/ZeldaWWHDRecompAndroid) (MPL-2.0): the Android port this app started from.
- [Nycolazs/WindWakerHD-Android-Plus](https://github.com/Nycolazs/WindWakerHD-Android-Plus) (MPL-2.0): the interpolation started from this project, and several renderer and GPU driver fixes.
- [Cemu](https://github.com/cemu-project/Cemu) (MPL-2.0, `runtime/third_party/cemu/LICENSE.txt`): the GPU address library and the shader decompiler are vendored; `runtime/src/espresso_fp.c` and parts of the OS layer follow Cemu.
- [Mesa](https://www.mesa3d.org/) (MIT): the bundled Turnip driver, built from commit 7f2a03c1b5 by `tools/android/build-turnip.sh` with the three patches in `tools/android/turnip/patches` (all MIT): two tell it how newer Qualcomm chips store the picture, one stops an error the graphics chip reports for every picture on Adreno 7xx. Its notices are in `runtime/third_party/mesa-turnip/LICENSE`.
- The Color Splash "Improve Performance" Cemu graphic pack (CC0-1.0, `licenses/LICENSE-CC0.txt`): the built-in performance fix.
- Libraries: [{fmt}](https://github.com/fmtlib/fmt) (MIT), [Zstandard](https://github.com/facebook/zstd) (BSD-3-Clause) and LZMA SDK (public domain) in `runtime/third_party/`; glslang, Vulkan Memory Allocator, volk, libadrenotools, libarchive, XZ Utils and LLVM are downloaded by the build.

The app shows the full license texts under About and licenses.

Lossless frame generation (`runtime/src/vk/lsfg.cpp`) is our own code. The LSFG shaders it runs
are not part of this project: the app reads them from your own `Lossless.dll`.
