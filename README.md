# Paint Splash

![Paint Splash](docs/banner.jpg)

[<img src="https://img.shields.io/badge/Obtainium-Add%20to%20Obtainium-blueviolet?style=for-the-badge&logo=android" alt="Add to Obtainium" height="32">](https://apps.obtainium.imranr.dev/redirect?r=obtainium://add/https://github.com/SomeComputerGuy/paintsplash)
[<img src="https://img.shields.io/github/v/release/SomeComputerGuy/paintsplash?style=for-the-badge&label=Latest%20APK" alt="Latest release" height="32">](https://github.com/SomeComputerGuy/paintsplash/releases/latest)
[<img src="https://img.shields.io/github/downloads/SomeComputerGuy/paintsplash/total?style=for-the-badge&label=Downloads" alt="Total downloads" height="32">](https://github.com/SomeComputerGuy/paintsplash/releases)

A native Android port of Paper Mario: Color Splash (Wii U) for dual-screen
handhelds such as the AYN Thor and the AYANEO Pocket DS, made by static recompilation: the game's
PowerPC code is recompiled to native ARM code, the Wii U system libraries it uses are reimplemented,
and its graphics run on Vulkan.

The app plays the recompiled game, and that works now. The decompilation of the game into C++
is a work in progress in its own repository,
[Paint Splash Decompilation](https://github.com/SomeComputerGuy/paintsplash-decomp); you do not
need it to play.

**Beta: v0.0.1 is the initial release, playable on the AYN Thor. Bugs are expected.**

**This project contains no game files.** You need your own legally dumped and decrypted copy of
the game. Nothing here helps you obtain one.

## Legal

Paint Splash is an unofficial fan project. It is not affiliated with, endorsed or sponsored by
Nintendo or Intelligent Systems. "Paper Mario", "Color Splash", "Wii U" and related names are
trademarks of their respective owners and are used here only to say which game this software
works with.

This repository contains no game code or game assets: no executables, no recompiled or
disassembled game code, no textures, models, audio, text or other material from the game, and no
console keys. It contains only the tools and runtime that run the game from files you supply.

Paint Splash is meant only for playing a copy of the game that you own, dumped by you from your
own disc or console. We do not condone piracy, and we will not help anyone obtain the game.

All artwork in this repository, including the app icon, is original work made for this project
and does not use third-party characters or artwork.

## Install

Download the APK from the [GitHub releases](https://github.com/SomeComputerGuy/paintsplash/releases)
and install it. At first start, pick your own decrypted copy of the game (see "Game files you
need"); the app then compiles the game code on the device.

## Recommended settings (AYN Thor)

In the menu under Graphics:

- Rendering resolution: top screen 1080p, bottom screen Automatic
- Upscaling: Sharp
- Dynamic resolution: Off
- Display resolution: Full
- Frame rate: 60 fps, built-in or Lossless
- With Lossless, under Frame generation: Mode Performance, Motion detail 75%

## Game files you need

You supply your own copy of Paper Mario: Color Splash, dumped from your own Wii U disc or console.
Setup accepts one format: a decrypted Cemu archive (`.wua`).

Supported releases:

| Release | Title ID | Version | SHA-256 of `code/main.rpx` |
| --- | --- | --- | --- |
| USA | `00050000-1F600A00` | 16 | `0b6993a5b83e9e0a844c0fea549503ebf728399f64406cae17fd4cff27e219dc` |
| Japan | `00050000-1F600900` | 16 | `0b6993a5b83e9e0a844c0fea549503ebf728399f64406cae17fd4cff27e219dc` |
| Europe | `00050000-1F600B00` | 0 | `6c6369eaf984994ac64cde79b4244a4622bab5dc153e0e07a4fe5f5d60d7f7b2` |

The USA and Japanese releases share the same executable. Archives made by different tools differ
byte for byte, so check the executable rather than the archive: setup computes the SHA-256 of
`code/main.rpx` and refuses a game that matches none of the rows above.

## Project status

Beta (v0.0.1, initial release), playable on the AYN Thor; bugs are expected. Not there yet: save states, the Japanese and
European releases, and several features in the list below.

For dual-screen handhelds (AYN Thor first, AYANEO Pocket DS): TV picture on the top screen, GamePad
picture with touch on the bottom screen. Single-screen devices are not targeted for now.

## Testing

Verified on the AYN Thor (Adreno 740) with the USA release:

- The game plays, from the first setup to gameplay.
- On-device recompilation at first setup: completes, Stop works, and the game file import does not
  get apps killed for lack of memory.
- GPU drivers: the Qualcomm system driver, the bundled Turnip driver and a user-installed Turnip driver.
- LSFG frame generation (about 60 fps presented).
- Restoring a backup of the game save.

Not yet tested:

- The Japanese and European releases.
- The AYANEO Pocket DS.
- The fallback to the system driver on real Adreno hardware (checked only with host tests against fake drivers).
- Restoring a backup of the settings.

## Planned features

### Playthrough, setup and versions

- [x] Recompiled playthrough (default)
- [ ] Decompiled playthrough, with decompiled functions replacing recompiled ones as the decompilation progresses
- [x] On-device recompilation at first setup and after updates, memory-safe on handhelds
- [ ] USA, Japanese and European versions, with German, Italian, Dutch, Russian and Portuguese from the European release
- [x] Your own decrypted game dump

#### Decompiled version

Setup asks recompiled (default) or decompiled: functions already verified in the separate
paintsplash-decomp repository run in place of the recompiled code, everything else stays
recompiled (plain mode only; both versions share saves and settings, and full save states
carry over because the decomp state is cleared when saving). Build with
`tools/decomp_build/gen.py`, `tools/recomp/recomp.py --decomp-hooks` and
`cmake -DPAINTSPLASH_DECOMP=ON`; that links the decompiled functions into the build. Builds that
recompile the game on the device itself carry only the decomp runtime and always play
recompiled. Debugging switches: `PAINTSPLASH_DECOMP=all|none|<unit>,...`.

### Graphics

- [x] Vulkan renderer
- [x] Internal resolution scaling per screen: Auto (native 1080p-class on both screens), up to 4x for future high-resolution dual screens
- [ ] Adaptive resolution
- [ ] Bottom-screen menus that fill the bottom screen's shape, with a matching background fill as fallback
- [ ] FXAA and other post-processing from the base projects

### Frame rate

- [x] Generated 60 fps
- [x] LSFG frame generation with the user's own Lossless Scaling DLL
- [ ] Frame interpolation (later)

### GPU drivers

- [x] Install custom Adreno drivers (Turnip, AdrenoTools packages)
- [x] Bundled high-performance Turnip driver
- [x] Automatic fallback to the system driver

### Mods and tweaks

- [ ] Cemu graphic packs (imported by the user)
- [x] Built-in performance fix, on by default
- [ ] Native code mods (mod SDK) in both playthroughs
- [ ] Tweaks and cheats list adapted to Color Splash where equivalents exist

### Saves and settings

- [ ] Save states: full snapshots first, portable states later
- [ ] Settings export and import between devices

### Controls

- [x] The handhelds' built-in controls
- [ ] Controller remapping with a first-run setup
- [ ] Touch controls with editor, blind mode and slide between buttons
- [ ] Gyro input from the device sensor and from controllers

### Audio and performance overlay

- [ ] Master, music and effects volumes
- [ ] GamePad speaker sound routed to the device speakers
- [ ] Performance overlay (SoC, temperature, driver info)

Paint Splash is based on [ZeldaWWHDRecomp](https://github.com/ZeldaWWHDRecomp/ZeldaWWHDRecomp)
and [GreenNaugahyde/ZeldaWWHDRecompAndroid](https://github.com/GreenNaugahyde/ZeldaWWHDRecompAndroid),
and is licensed under the Mozilla Public License 2.0 (see `LICENSE`). Third-party components keep
their own licences in `runtime/third_party/`.

GPU address library, shader decompiler and a few reference structures are vendored from
[Cemu](https://github.com/cemu-project/Cemu) (MPL-2.0, see `runtime/third_party/cemu/LICENSE.txt`);
`runtime/src/espresso_fp.c` and parts of the OS layer are ported from or
follow Cemu as noted in those files. Also vendored: [metal-cpp](https://developer.apple.com/metal/cpp/)
(Apache-2.0, `runtime/third_party/metal-cpp/LICENSE.txt`) and [{fmt}](https://github.com/fmtlib/fmt)
(MIT, `runtime/third_party/fmt/LICENSE`).

The Android app bundles a Turnip Vulkan driver for Adreno GPUs, built without changes from Mesa
commit 16542c5a33 by `tools/android/build-turnip.sh` (NDK 30.0.16248370; the build checks the
result against `android/app/gpu_driver/pin.json`). Mesa is MIT-licensed; the driver's notices,
including xxHash (BSD-2-Clause) and Berkeley SoftFloat (BSD-3-Clause), are in
`runtime/third_party/mesa-turnip/LICENSE`, inside the driver package and in the app's About and licenses.

Frame generation (`runtime/src/vk/lsfg.h`, `lsfg.cpp`) drives the LSFG 3 network of Lossless Scaling. Its compute
shaders are not part of this project: they are read at run time from the user's own copy of Lossless.dll
(`PAINTSPLASH_LSFG_DLL`). lsfg.h and lsfg.cpp are an independent implementation that only drives those shaders.

Fixes and features taken from the upstream projects ("ZeldaWWHDRecomp" is the original project):

- The Wii U calendar clock (OSGetTime, `runtime/src/hle/os_time.h`, `threads.cpp`): ZeldaWWHDRecomp devel 2dd617a3 + 04e1618c (upstream #322).
- OSRendezvous with one arrival flag per core (`threads.cpp`): upstream aaa5fcde.
- Equivalent continuations when save states compare call chains (`thread_chain.h`): upstream #565.
- The render queue lock is never destroyed, so exit() cannot pull it from the render thread (`gx2_core.cpp`): upstream 363af55e.
- The scheduler cores are never destroyed, so exit() cannot pull them from running threads (`threads.cpp`): upstream 917ceeec.
- Sounds the game plays on the GamePad alone are mixed into the main output (`ax.cpp`): upstream 0f6c3752 (#218).
- GX2CopySurface finishes before it returns, which fixed an intermittent boot crash (`gx2_core.cpp`): ZeldaWWHDRecomp 5070881.
- MUL/MULADD give 0 for 0 times anything, as Cemu does (`vk_draw.cpp`): ZeldaWWHDRecomp 0dfd3c3.
- Uniform blocks are compared instead of reused by write tracking (`vk_draw.cpp`): a pull request's commit 4832d83.
- Vertex buffers are not reused on their address alone (`vk_draw.cpp`): a pull request's commit 65f0189.
- HUD coverage for the generated 60 fps frames (`vk_draw.cpp`): WindWakerHD-Android-Plus fc5ddee.
- Textures made ready before a render pass instead of ending it (`vk_draw.cpp`): WindWakerHD-Android-Plus fc5ddee.
- A draw that binds only some of the pass's colour targets stays in the pass (`vk_draw.cpp`): WindWakerHD-Android-Plus 4595260.
- The "Distant shadows" setting, which leaves out the far shadow cascade (`vk_draw.cpp`): WindWakerHD-Android-Plus.
- Unused textures from guest memory are freed (`vk_surfaces.cpp`): WindWakerHD-Android-Plus e8d20b8.
- Surfaces drawn through views of different formats take over each other's newer texels (`vk_surfaces.cpp`): upstream's fix for its issue #53.
- A 90/120 Hz panel may drop to 60 Hz (`vk_device.cpp`): pull request #8 by SSunnKing, 62a723b.
- Turnip always renders in tiles (GMEM), except on Adreno 6xx (`MainActivity.java`): pull request #8 by SSunnKing.
- Turnip without UBWC compression on Adreno 6xx (`MainActivity.java`): WindWakerHD-Android-Plus d2ef429, b3db777.
- The generated 60 fps in-between frames (`reproj.cpp`): WindWakerHD-Android-Plus 84b0ff2 by Nycolazs.
- Upload chunks beyond a few are given back after an area load (`vk_device.cpp`): WindWakerHD-Android-Plus e8d20b8.
- Huawei GPUs use the CPU texture decoder (`bc_decoder_choice.h`, GreenNaugahyde/ZeldaWWHDRecompAndroid issue #53): Nycolazs/WindWakerHD-Android-Plus 74f24f4 via GreenNaugahyde/ZeldaWWHDRecompAndroid db65d60 (v0.9.9), MPL-2.0.
- The BC texture decoder shader written for fragile mobile shader compilers (`bc_decode.comp`): ZeldaWWHDRecomp d17240e7 via WindWakerHD-Android-Plus 74f24f4.
- Pixel colour outputs never carry NaN or infinity (`LatteDecompiler.h`): WindWakerHD-Android-Plus 5135aa9.
- PowerVR D-Series byte swap done through floats (`LatteDecompilerEmitGLSLAttrDecoder.cpp`): ZeldaWWHDRecomp issue #207.

How the recompilation works: [docs/how-it-works.md](docs/how-it-works.md).
