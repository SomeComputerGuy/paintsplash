# Paint Splash

![Paint Splash](docs/banner.jpg)

[<img src="https://img.shields.io/badge/Obtainium-Add%20to%20Obtainium-blueviolet?style=for-the-badge&logo=android" alt="Add to Obtainium" height="32">](https://apps.obtainium.imranr.dev/redirect?r=obtainium://add/https://github.com/SomeComputerGuy/paintsplash)
[<img src="https://img.shields.io/github/v/release/SomeComputerGuy/paintsplash?style=for-the-badge&label=Latest%20APK" alt="Latest release" height="32">](https://github.com/SomeComputerGuy/paintsplash/releases/latest)
[<img src="https://img.shields.io/github/downloads/SomeComputerGuy/paintsplash/total?style=for-the-badge&label=Downloads" alt="Total downloads" height="32">](https://github.com/SomeComputerGuy/paintsplash/releases)

Paint Splash is a native Android port of Paper Mario: Color Splash (Wii U) for dual-screen
handhelds. It is a static recompilation: the game's PowerPC code is recompiled to ARM code, the
Wii U system libraries the game uses are reimplemented, and the graphics run on Vulkan.

The recompiled game works now. The decompilation of the game into C++ is a work in progress in
its own repository, [Paint Splash Decompilation](https://github.com/SomeComputerGuy/paintsplash-decomp);
you do not need it to play.

**Beta.** v0.0.1 is the first release; v0.1.0-rc2 is a test release of the next one. It is playable on the AYN Thor, the only device it has
been tested on. Expect bugs.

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

- An Android 11 or newer device with a 64-bit ARM processor. Only the AYN Thor (Adreno 740) has
  been tested.
- Your own dump of the game as a decrypted Cemu archive (`.wua`). See [Game files](#game-files).

Steps:

1. Download the APK from the [releases page](https://github.com/SomeComputerGuy/paintsplash/releases)
   and install it.
2. Start the app and choose your `.wua` file, or the folder it is in.
3. Wait while the app extracts the game and compiles its code on the device. This happens once,
   and again after an app update that changes the recompiler.

### Known problems in v0.0.1

- Save states do not work.
- While the game code compiles, Android may close other apps, including the launcher and the
  keyboard.
- If you stop the compile, resuming it can fail with an out-of-memory error.

v0.1.0-rc1 and v0.1.0-rc2, test releases, fix all three.

### Known problems in v0.1.0-rc2

- Save states may have issues: after loading one, some textures can look wrong (for example, Mario grey).
- The game cannot be paused while the options menu is open.

### Recommended settings (AYN Thor)

In the menu under Graphics:

- Rendering resolution: 1080p
- GamePad rendering resolution: Automatic
- Upscaling: Sharp
- Dynamic resolution: Off
- Display resolution: Full
- Frame rate: 60 fps built-in, or Lossless
- With Lossless, under Frame generation: Mode Performance, Motion detail 75%

Lossless frame generation needs `Lossless.dll` from your own copy of Lossless Scaling. It was
developed and tested with the DLL from version 3.2.2 (7,521,280 bytes); the app warns about other
versions.

## Game files

Setup accepts one format: a decrypted Cemu archive (`.wua`) of your own dump.

| Release | Title ID | Version | SHA-256 of `code/main.rpx` | Status |
| --- | --- | --- | --- | --- |
| USA | `00050000-1F600A00` | 16 | `0b6993a5b83e9e0a844c0fea549503ebf728399f64406cae17fd4cff27e219dc` | Tested |
| Japan | `00050000-1F600900` | 16 | same as USA | Tested (v0.1.0-rc1) |
| Europe | `00050000-1F600B00` | 0 | `6c6369eaf984994ac64cde79b4244a4622bab5dc153e0e07a4fe5f5d60d7f7b2` | Tested (v0.1.0-rc1) |

Archives made by different tools differ byte for byte, so compare the executable, not the archive.
Setup refuses other versions of the game.

## What works

Checked on the AYN Thor with the USA release:

- The game plays, from first setup into gameplay.
- Rendering at 1080p and 1440p (1440p is slower).
- 60 fps with the built-in generated frames, and with Lossless frame generation.
- GPU drivers: the Qualcomm system driver, the bundled Turnip driver and a Turnip driver installed
  by the user.
- The Thor's own controls, the controller setup and the performance overlay.
- GamePad-only sounds play through the device speakers.
- Backing up, restoring and deleting the game save.
- The European and Japanese releases (v0.1.0-rc1). A save from one release loads in the others.

Not tested yet:

- Any device other than the AYN Thor, including the AYANEO Pocket DS.
- The fallback to the system GPU driver on a real device (tested only on a PC with fake drivers).
- Dynamic resolution, touch controls, gyro, changing single controller buttons, graphic packs,
  and backing up and restoring settings. These are in the app but have not been checked with
  this game.

## Features

A ticked box means the feature is done. See [What works](#what-works) for what has been tested.

### Game

- [x] Plays the recompiled game
- [x] Compiles the game code on the device at first setup and after updates
- [x] USA release
- [x] Japanese and European releases, with German, Italian, Dutch, Russian and Portuguese from the European release
- [ ] Decompiled build: functions from [Paint Splash Decompilation](https://github.com/SomeComputerGuy/paintsplash-decomp) replace recompiled ones as that project progresses

### Graphics

- [x] Vulkan renderer
- [x] Rendering resolution per screen, from 0.5x to 4x
- [ ] Dynamic resolution (in the app, untested)
- [ ] Bottom-screen menus that fill the screen's shape
- [ ] FXAA and other post-processing

### Frame rate

- [x] Built-in 60 fps (generated frames)
- [x] LSFG frame generation with your own `Lossless.dll`
- [ ] Frame interpolation

### GPU drivers

- [x] Bundled Turnip driver for Adreno GPUs
- [x] Install your own driver packages (AdrenoTools format)
- [x] Automatic fallback to the system driver

### Mods

- [x] Built-in performance fix, on by default
- [ ] Cemu graphic packs (in the app, untested)
- [ ] Native code mods (mod SDK)
- [ ] Cheats

### Saves and settings

- [x] Back up, restore and delete the game save
- [x] Save states (v0.1.0-rc1; may have issues, see Known problems)
- [ ] Back up and restore settings (in the app, untested)

### Controls

- [x] The handheld's built-in controls
- [x] Controller setup, offered the first time a controller is used: it asks which letters are on the face buttons and whether they work by letter or by position, then lets you try the result
- [ ] Changing single controller buttons (in the app, untested)
- [ ] Touch controls with a layout editor (in the app, untested)
- [ ] Gyro from the device or a controller (in the app, untested)

### Audio and overlay

- [x] GamePad speaker sounds through the device speakers
- [x] Performance overlay: frame rate, frame time, CPU and GPU load, temperatures, current settings
- [ ] Master, music and effects volumes

## Build

Releases are built by GitHub Actions (`.github/workflows/release.yml`); `android.yml` builds the
same APK for every push. To build it yourself on Linux you need JDK 25 and the Android SDK with
NDK 30.0.16248370.

```sh
# LLVM 20.1.8 for the on-device recompiler, into build/llvm/install
bash tools/android/build-llvm.sh

# the bundled Turnip driver, into ~/.cache/paintsplash-turnip/out
bash tools/android/build-turnip.sh

# the APK; contains no game code
cd android
./gradlew -PpaintsplashDeviceRecomp -PpaintsplashPublicRelease=true :app:assembleRelease
```

Both scripts look for the NDK in `~/Android/Sdk/ndk/`; set `ANDROID_NDK` to point them elsewhere.
Signing needs a key: set `PAINTSPLASH_KEYSTORE`, `PAINTSPLASH_KEYSTORE_PASSWORD` and
`PAINTSPLASH_KEY_ALIAS`, or write `android/keystore.properties`. The APK is written to
`android/app/build/outputs/apk/release/`.

### Decompiled build

A build can link in the functions already verified in
[paintsplash-decomp](https://github.com/SomeComputerGuy/paintsplash-decomp); everything else stays
recompiled. This needs the game code recompiled on your computer: run `tools/decomp_build/gen.py`
and `tools/recomp/recomp.py --decomp-hooks`, then configure with `cmake -DPAINTSPLASH_DECOMP=ON`.
Setup then asks which version to play. Both share saves and settings.
`PAINTSPLASH_DECOMP=all|none|<unit>,...` selects units for debugging. Release APKs compile the
game on the device and always play the recompiled version.

How the recompilation works: [docs/how-it-works.md](docs/how-it-works.md). It describes the
desktop build first; the Android differences are at the end.

## Credits

Paint Splash is licensed under the Mozilla Public License 2.0 (see `LICENSE`). It builds on:

- [ZeldaWWHDRecomp](https://github.com/ZeldaWWHDRecomp/ZeldaWWHDRecomp) (MPL-2.0): the recompiler, the runtime and the renderer started from this project.
- [GreenNaugahyde/ZeldaWWHDRecompAndroid](https://github.com/GreenNaugahyde/ZeldaWWHDRecompAndroid) (MPL-2.0): the Android port this app started from.
- [Nycolazs/WindWakerHD-Android-Plus](https://github.com/Nycolazs/WindWakerHD-Android-Plus) (MPL-2.0): the built-in 60 fps frame generation and several renderer and GPU driver fixes.
- [Cemu](https://github.com/cemu-project/Cemu) (MPL-2.0, `runtime/third_party/cemu/LICENSE.txt`): the GPU address library and the shader decompiler are vendored; `runtime/src/espresso_fp.c` and parts of the OS layer follow Cemu.
- [Mesa](https://www.mesa3d.org/) (MIT): the bundled Turnip driver, built without changes from commit 16542c5a33 by `tools/android/build-turnip.sh`. Its notices are in `runtime/third_party/mesa-turnip/LICENSE`.
- The Color Splash "Improve Performance" Cemu graphic pack (CC0-1.0, `licenses/LICENSE-CC0.txt`): the built-in performance fix.
- Libraries: [{fmt}](https://github.com/fmtlib/fmt) (MIT), [Zstandard](https://github.com/facebook/zstd) (BSD-3-Clause), LZMA SDK (public domain) and [metal-cpp](https://developer.apple.com/metal/cpp/) (Apache-2.0) in `runtime/third_party/`; glslang, Vulkan Memory Allocator, volk, libadrenotools, libarchive, XZ Utils and LLVM are downloaded by the build.

The app shows the full license texts under About and licenses.

Lossless frame generation (`runtime/src/vk/lsfg.cpp`) is our own code. The LSFG shaders it runs
are not part of this project: the app reads them from your own `Lossless.dll`.
