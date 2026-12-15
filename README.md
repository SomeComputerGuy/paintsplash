# Paint Splash

![Paint Splash](docs/banner.jpg)

Work in progress: a native Android port of Paper Mario: Color Splash (Wii U) for dual-screen
handhelds such as the AYN Thor and the AYANEO Pocket DS, made by static recompilation: the game's
PowerPC code is recompiled to native ARM code, the Wii U system libraries it uses are reimplemented,
and its graphics run on Vulkan.

The decompilation of the game into C++ lives in its own repository,
[Paint Splash Decompilation](https://github.com/SomeComputerGuy/paintsplash-decomp).

**Not playable yet.** The tree still contains much of the Wind Waker port it started from.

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

Not playable yet. For dual-screen handhelds (AYN Thor first, AYANEO Pocket DS): TV picture on the
top screen, GamePad picture with touch on the bottom screen. Single-screen devices are not
targeted for now.

## Planned features

### Playthrough, setup and versions

- [ ] Recompiled playthrough (default)
- [ ] Decompiled playthrough, with decompiled functions replacing recompiled ones as the decompilation progresses
- [ ] On-device recompilation at first setup and after updates, memory-safe on handhelds
- [ ] USA, Japanese and European versions, with German, Italian, Dutch, Russian and Portuguese from the European release
- [x] Your own decrypted game dump

#### Decompiled version

Setup asks recompiled (default) or decompiled: functions already verified in the separate
paintsplash-decomp repository run in place of the recompiled code, everything else stays
recompiled (plain mode only; both versions share saves and settings, and full save states
carry over because the decomp state is cleared when saving). Build with
`tools/decomp_build/gen.py`, `tools/recomp/recomp.py --decomp-hooks` and
`cmake -DWWHD_DECOMP=ON`; that links the decompiled functions into the build. Builds that
recompile the game on the device itself carry only the decomp runtime and always play
recompiled. Debugging switches: `WWHD_DECOMP=all|none|<unit>,...`.

### Graphics

- [ ] Vulkan renderer
- [x] Internal resolution scaling per screen: Auto (native 1080p-class on both screens), up to 4x for future high-resolution dual screens
- [x] Adaptive resolution
- [ ] Bottom-screen menus that fill the bottom screen's shape, with a matching background fill as fallback
- [ ] FXAA and other post-processing from the base projects

### Frame rate

- [ ] Generated 60 fps
- [x] LSFG frame generation with the user's own Lossless Scaling DLL
- [ ] Frame interpolation (later)

### GPU drivers

- [x] Install custom Adreno drivers (Turnip, AdrenoTools packages)
- [ ] Bundled high-performance Turnip driver with automatic fallback to the system driver

### Mods and tweaks

- [x] Cemu graphic packs, with setup offering to download the community graphic packs for Color Splash
- [x] Built-in performance fix, on by default
- [ ] Native code mods (mod SDK) in both playthroughs
- [ ] Tweaks and cheats list adapted to Color Splash where equivalents exist

### Saves and settings

- [ ] Save states: full snapshots first, portable states later
- [ ] Settings export and import between devices

### Controls

- [ ] The handhelds' built-in controls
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

The previous project's documentation is in [docs/original-readme.md](docs/original-readme.md) and
[docs/how-it-works.md](docs/how-it-works.md).
