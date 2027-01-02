<p align="center"><img src="docs/banner.jpg" alt="Paint Splash" width="760"></p>

<h1 align="center">Paint Splash</h1>

<p align="center">
Paper Mario: Color Splash, from your own copy,<br>
on Android, Windows, Linux and Mac.
</p>

<div align="center">

[<img src="https://img.shields.io/github/v/release/SomeComputerGuy/paintsplash?style=for-the-badge&label=Latest%20release" alt="Latest release" height="28">](https://github.com/SomeComputerGuy/paintsplash/releases/latest) [<img src="https://img.shields.io/github/downloads/SomeComputerGuy/paintsplash/total?style=for-the-badge&label=Downloads" alt="Total downloads" height="28">](https://github.com/SomeComputerGuy/paintsplash/releases) [<img src="https://img.shields.io/badge/Obtainium-Add%20to%20Obtainium-blueviolet?style=for-the-badge&logo=android" alt="Add to Obtainium" height="28">](https://apps.obtainium.imranr.dev/redirect?r=obtainium://add/https://github.com/SomeComputerGuy/paintsplash) [<img src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" alt="Get it on RecompLauncher" height="28">](https://recomplauncher.com/game/paintsplash) [<img src="https://img.shields.io/badge/Sponsor-EA4AAA?style=for-the-badge&logo=githubsponsors&logoColor=white" alt="Sponsor on GitHub" height="28">](https://github.com/sponsors/SomeComputerGuy) [<img src="https://img.shields.io/badge/Ko--fi-FF6433?style=for-the-badge&logo=kofi&logoColor=white" alt="Support on Ko-fi" height="28">](https://ko-fi.com/somecomputerguy)

</div>

- **Native port:** runs the game's own code, translated for phones, handhelds, TVs and computers.
- **Runs on many devices:** ARM and x86-64, with one screen or two.

> [!NOTE]
> It's a beta, so expect bugs.

## Legal

Paint Splash is an unofficial fan project. It is not affiliated with, endorsed by or sponsored by Nintendo or Intelligent Systems. "Paper Mario", "Color Splash", "Wii U" and related names are trademarks of their owners and are used here only to say which game this software works with.

This repository contains no game code and no game assets: no executables, no recompiled or disassembled game code, no textures, models, audio or text from the game, and no console keys. It contains only the tools and the runtime that run the game from files you supply.

Paint Splash is only for playing a copy of the game that you own and dumped yourself from your own disc or console. We do not condone piracy and will not help anyone obtain the game.

All artwork in this repository, including the app icon, was made for this project and uses no third-party characters or artwork.

## Installation

<details>
<summary><b>1. Prepare your game files</b></summary>

- **Format:** your own copy of the game as a decrypted Cemu archive (`.wua`).
- **Supported releases:** USA, European and Japanese all work.
- **On a computer:** a decrypted folder with `code`, `content` and `meta` is fine too. It is played from where it is, or copied once if it's on a network drive (see step 4).
- **On a TV:** put the file on a USB drive.

<details>
<summary>Check your copy</summary>

Setup refuses versions it can't play. These are the ones it plays:

| Release | ID | Version |
| --- | --- | --- |
| USA | `00050000-1F600A00` | 16 |
| Japan | `00050000-1F600900` | 16 |
| Europe | `00050000-1F600B00` | 0 |

If you have a decrypted folder and want to compare yours, check the SHA-256 of `code/main.rpx`:

- **USA and Japan:** `0b6993a5b83e9e0a844c0fea549503ebf728399f64406cae17fd4cff27e219dc`
- **Europe:** `6c6369eaf984994ac64cde79b4244a4622bab5dc153e0e07a4fe5f5d60d7f7b2`

Don't compare the archives themselves, because every tool makes them a little differently.

</details>

</details>

<details>
<summary><b>2. Get the app for your device</b></summary>

Download it from the [releases page](https://github.com/SomeComputerGuy/paintsplash/releases/latest). The file name tells you which one is yours:

| Your device | Look for |
| --- | --- |
| Android phone, handheld or TV box | `arm64-v8a` .apk |
| Windows PC | `windows-x86_64` .zip |
| Linux PC | `linux-x86_64` .AppImage or .flatpak |
| Steam Deck | `linux-x86_64` .flatpak |
| Mac with Apple silicon | `macos-arm64` .zip |
| Mac with Intel processor | `macos-x86_64` .zip |

Use Obtainium? The **Add to Obtainium** button at the top of this page adds Paint Splash to it.

<details>
<summary>What your system needs, and other processors</summary>

| System | Needs |
| --- | --- |
| **Android** | Android 11 or newer |
| **Windows** | Windows 10 or 11 |
| **Linux** | Ubuntu 22.04, or another system of that age or newer |
| **Mac** | Apple silicon (M1 or newer) or Intel (64-bit), macOS 13.3 or newer |

Windows and Linux also need a graphics driver with Vulkan.

**Other processors:**
- **Android on Intel or AMD:** `x86_64` .apk (always uses the device's own graphics driver)
- **Windows 11 on ARM:** `windows-aarch64`
- **Linux on 64-bit ARM:** `linux-aarch64`

**Linux:** both builds (`linux-x86_64` and `linux-aarch64`) come as `.AppImage`, `.flatpak` and `.tar.gz`. For the `.tar.gz`, unpack it and start `paintsplash`.

</details>

<details>
<summary>Devices it has been played on</summary>

**Played on:**
- **AYN Thor** (the device we develop on)
- **NVIDIA Shield TV Pro** (2019)
- **Orange Pi 5** with Linux
- **Google Pixel 10 and 11**
- **Steam Deck OLED**
- **A Windows PC** with Intel graphics
- **Linux** with Intel and NVIDIA graphics (run by us)

**No reports yet:**
- Mac
- Windows with an ARM processor
- PCs with AMD graphics

Have one of these, or another Android device? Tell us how it went!

</details>

</details>

<details>
<summary><b>3. Start it</b></summary>

- **Android:** install the APK and open it.
  - **On a TV:** open the APK from a USB drive with a file manager app, or install it from a computer with `adb install`.
  - **TV controls:** you need a controller to play. The remote only works in the menus.
- **Windows:** unpack the whole folder and start `PaintSplash.exe`.
  - If a blue warning pops up, choose **More info**, then **Run anyway**.
- **Linux:** make the AppImage executable (in the file's properties, or with `chmod +x`) and start it.
  - **Flatpak:** open the .flatpak file with your software center and install it, or run `flatpak install --user` with the file name. Then start Paint Splash from the app menu. The first installation also downloads the runtime it needs from Flathub.
  - The Flatpak can read your home folder and everything under `/run/media`, `/media` and `/mnt`, where cards, USB drives and network drives usually are. The only one of these folders it can write to is `Documents/PaintSplash` in your home folder. For a game anywhere else, use **Choose your game .wua** or **Choose your game folder** instead of dropping it on the window.
- **Steam Deck:** tried on a Steam Deck OLED, in Game Mode.
  - Switch to **Desktop Mode** and download the .flatpak file.
  - Double-click it and choose **Install** in Discover.
  - Right-click Paint Splash in the app menu and choose **Add to Steam**.
  - Go back to **Game Mode**. You find it in your library under **Non-Steam**.
  - Start it there. It looks for your game by itself, or you pick it with the controller, from the internal storage or a microSD card that the Steam Deck has formatted. Then let it get ready.
- **Mac:** unpack it, move `PaintSplash` to another folder, such as Applications, and open it.
  - macOS blocks it the first time, because Apple has not checked the app. Close the message, but don't move the app to the Trash.
  - Then open **System Settings > Privacy & Security** and click **Open Anyway**.

</details>

<details>
<summary><b>4. Pick your game and play</b></summary>

- **Pick the file:** choose your `.wua` file, or on a computer your decrypted game folder.
  - **Network drive:** on a computer, a game that you choose or drop during setup is copied to the computer once. After that, the drive isn't needed. A game folder is not copied, so you still need the drive, if you set it under **Settings > Game > Folders**, if a shortcut or launcher starts Paint Splash with it, or if the Flatpak can't see the drive (see step 3).
  - **Computer:** you can also drop it on the window.
  - **TV:** you can also copy it into the folder the app shows you.
- **First-time setup:** the app prepares the game for your device.
  - This takes several minutes, or up to half an hour on a slow device.

</details>

<details>
<summary><b>Where your files are, and playing from a USB drive</b></summary>

**Default folders** (look for `game`, `save`, `states` and `settings` inside):

- **Android:** `Android/data/io.github.somecomputerguy.paintsplash/files` (the settings stay inside the app). If your file manager can't open it, look for **Paint Splash** in the side menu of Android's own Files app.
- **Windows:** `%LOCALAPPDATA%\PaintSplash\data`
- **Linux:** `~/.local/share/paintsplash`, or under `XDG_DATA_HOME` if you set it
  - **Flatpak:** `~/.var/app/io.github.somecomputerguy.paintsplash/data/paintsplash`. It does not share saves with the AppImage: use **Settings > Saves > Back up** in one and **Restore** in the other.
- **Mac:** `~/Library/Application Support/PaintSplash`

**Using your own folders**, for example on another drive:
- Go to **Settings > Game > Folders** and choose a folder for **Game files**, **Game save**, **Save states** or **Settings**.
- Everything is copied and checked first.
- The old files stay until you delete them there.

**Keeping everything in one place** (Windows, Linux, Mac), for example on another drive or a USB drive:
- Make an empty folder called `portable` next to the program, ideally before starting it for the first time.
- Everything is kept in there from then on (what you already have isn't moved for you).
- When you update by hand, move the folder next to the new program.
- Not possible with the Flatpak.
- **Mac tip:** if macOS ignores the `portable` folder, move `PaintSplash.app` on its own to another folder in Finder, put `portable` next to it and start it again.

</details>

<details>
<summary><b>Updating later</b></summary>

**Automatic updates**

The first time you open Paint Splash, it asks whether to check for updates each time it starts. If you say yes, it checks GitHub for the latest Paint Splash release before the game launches and asks before installing it: **Update**, **Later** (it asks again at the next start) or **Skip this version** (it asks again when there is a newer one). You can change this under **Settings > Game > Updates**. There you can also check for updates yourself, which finds a skipped version too, or turn on **Include pre-releases** to get test versions.

- **Internet use:** The app only connects to the internet for updates. It does not send any information about you or your game. Like any visit to a website, GitHub sees your IP address.
- **Android:** You need to give Paint Splash permission to install apps once. When it asks for this, choose **Open settings** and turn on the switch for Paint Splash.
  - On Android 11, Android also asks you to confirm each update.
- **Windows, Linux, and macOS:** Paint Splash replaces its own files and restarts. Your game, saves and settings stay where they are.
  - **Flatpak:** it tells you about a new version and opens the download page. Install the new file like the first one. Your game, saves and settings stay.
  - The folder, app, or AppImage keeps its original name, so an old version number in the name may not match the version inside. **Settings > Game > Updates** shows the version you have.
  - If Paint Splash can't change files in its own folder, it tells you and offers to open the download page instead.
  - On a Mac, move the app to another folder (such as Applications) at least once, or it won't be able to update itself.
  - On Linux, updates require the libcurl library, which is already installed on almost all systems.

**Updating by hand**

1. Save inside the game, then back up under **Settings > Saves > Back up**.
2. Install the APK or the Flatpak over the old version. With the other computer files, unpack or start the new one like the first time. If you use a `portable` folder, move it next to the new program.

**After updating:**
- Your game, your save and your settings are still there.
- If the new version changes the game code, the first start prepares the changed parts of the game again. This can take up to as long as the first time.
- Save states from an older version may not load.
- Android won't let you go back to an older version without uninstalling, so keep the backup.

</details>

> [!WARNING]
> **Careful on Android:** uninstalling the app deletes your save too, unless you tell Android to keep the data.
>
> To keep your files safe, store them in a folder of your own under **Settings > Game > Folders**. That folder stays: after installing again, just choose it there.

## Displays

<details>
<summary><b>Two screens, like on the AYN Thor</b></summary>

- The game is on the top screen and the GamePad screen is below.
- The bottom can keep its shape, stretch, or fill up with game art and a map of the level.
- The map hides what you haven't found yet, unless you'd rather see everything.

</details>

<details>
<summary><b>One screen, like on a phone or a TV</b></summary>

- The whole game fits on one screen, like Off-TV Play on the Wii U.

</details>

<details>
<summary><b>Computer</b></summary>

- The game starts in one window.
- Press **F10** for a second window with the GamePad screen or the map.
- Press **F11** for full screen.
- Slow graphics chip and a large display: turn on **Settings > Graphics > Match display resolution to game** and set a rendering resolution other than Automatic.

</details>

<details>
<summary><b>Phone or handheld connected to a TV</b></summary>

- Open **Settings > Graphics > "This device with a TV"**.
- Select what each screen shows.

</details>

## Features

- **Controls:** play by touch, with a controller, or with keyboard and mouse
- **Languages:** those of your release. USA: English, French and Spanish. Europe: also German, Italian, Dutch, Russian and Portuguese. Japan: Japanese
- **Resolution:** sharper than on the Wii U, up to four times the resolution, depending on your display
- **Colors and sharpness:** sharpening, saturation, brightness, contrast and gamma to your taste; at first exactly the game's own
- **Edge smoothing and enlarging:** SMAA smooths edges and keeps the picture crisper than the game's own way; FSR 1 makes edges sharper when the picture is smaller than your display. Both are off from the start
- **HDR:** the sky, lamps and effects shine brighter on a TV, monitor, handheld or phone with HDR, off from the start
- **TV game mode (ALLM):** on Android, the app asks the TV to switch to its game mode, so your button presses show up sooner. This works if your TV and your device support it
- **Frame rate:** smoother if your device can keep up, up to 240 fps
- **Cutouts on the top screen**
- **Saves:** save states, picking up right where you left off, five earlier game saves to go back to, from minutes to days old, and a new game at any time with your current save kept
- **Backups and safety:** backups of your save and settings in one file, a game save brought in from the Cemu emulator, a restart button, and a safe mode if something goes wrong
- **Volumes:** music, effects, background sounds and the GamePad speaker, each on its own
- **Menus:** the game's own art, music and sounds
- **Mods, challenges, and cheats:** game changes (including card upgrades and battle helpers), optional challenge modifiers, and cheats such as unlimited paint
- **Surround sound:** 5.1 on computers and Android TV boxes with a receiver, off from the start
- **Adreno drivers:** on Android devices with an Adreno graphics chip, the Turnip driver is built in, and you can add your own
- **Performance overlay**

See the [full list](docs/FEATURES.md) for every feature.

## Good to know

<details>
<summary><b>Controls</b></summary>

**Controller**

| Button | Does |
| --- | --- |
| Start | Settings |
| Select | + on the Wii U: leaves a finished level |
| Select on the world map | Game Menu |
| D-pad down / up in a level | Opens / closes the Game Menu |
| L in a level | Opens / closes the level map; the game pauses |
| L / R while choosing battle cards | A page of cards to the left / right |
| L + R while choosing battle cards | Battle Spin |

- These are the usual names. The game shows the buttons of your own controller, also after you change them.
- In battle, the screen shows which button does what.
- On the map of the whole level: D-pad left / right picks a room, Y picks Mario's, A opens it, or tap a room.
- On the map of a room: left stick moves, right stick or ZL / ZR zooms, D-pad left / right goes from door to door, Y goes to Mario, A goes back to the whole level. By touch or mouse: drag, pinch or wheel, tap a sign to see what it is, the arrow goes back.
- On both: D-pad up / down picks what is shown, X explains the signs, B closes.
- With two screens, the map is on the bottom one all the time, and **L** gives it the buttons. Without a controller, open it with the **L** on the screen.
- Want **Start** to be **+**? Turn off **"Easy buttons"** under **Settings > Controls**. Then hold **Start** for the settings, and press **Select** for the Game Menu.

**Keyboard**

| Key | Does |
| --- | --- |
| W A S D | Left stick |
| Arrows | Right stick |
| K or Space | A |
| J | B |
| L | X |
| I | Y |
| Q / E | L / R |
| Left Shift / C | ZL / ZR |
| 1 2 3 4 | D-pad up, down, left, right |
| X / V | Stick clicks |
| Enter | + (hold for the settings) |
| Tab | Game Menu |
| Esc | Settings |
| F10 (Mac: fn+F10) | Second window |
| F11 or Alt+Enter (Mac: Option+Return) | Full screen |

- Android uses the same keys. The last two rows are for computers.
- You can change the keys, and give any button or action to the right, middle and side mouse buttons or the wheel.
- The left mouse button is the touch pen.

**Your own controls** (**Settings > Controls**)

- **Buttons:** change any button, or put a stick direction on a button.
- **Shortcuts:** save and load a save state, mute, fast-forward and more. They have no button until you choose one. The moment before a load is kept in the list of save states.
- **Sticks:** dead zone and range. A live picture shows what the game gets.
- **Rumble:** weak, normal or strong. Touch buttons can buzz too.

**Controllers on computers**

- Your controller is not recognized? Choose **"Controller that is not recognized"** under **Settings > Controls** and press its buttons one after another.
- Wii Remote and Wii U Pro Controller: not yet tried with a real one. Linux makes them game controllers by itself. On Windows and Mac, turn on **Settings > Controls > Set up buttons > Wii Remote and Wii U Pro Controller** once your system has paired them. The DolphinBar is not supported. They have no motion or pointer controls here.
- A Wii Remote has no stick: put the stick directions on its D-pad. On Windows and Mac you can also plug in a Nunchuk; on Linux its stick does not reach Paint Splash.

**Touch**

- The Menu button or Android's Back gesture opens the settings
- You can move the touch buttons where you want them

</details>

<details>
<summary><b>Frame rate and graphics</b></summary>

**Frame rates** (**Settings > Graphics**; you only see the ones your display can show)

| Option | How it works |
| --- | --- |
| **Native 30** | As on the Wii U |
| **Native 60** | The game itself draws 60 fps; needs a fast device |
| **Native 90** | The game itself draws 90 fps; needs a very fast device and a display with 90, 180 or 360 Hz |
| **Native 120** | The game itself draws 120 fps; needs a very fast device and a 120 Hz display |
| **Native 180** | The game itself draws 180 fps; needs a very fast device and a display with 180 or 360 Hz |
| **Native 240** | The game itself draws 240 fps; needs an extremely fast device and a 240 Hz display |
| **Interpolated 60, 90, 120 or 240** | Adds extra frames in between; 240 is made from Native 120 |
| **Lossless 60, 90, 120 or 240** | The same with Lossless Scaling. Needs `Lossless.dll` from your own copy of that program (tested with 3.2.2): choose it under **Settings > Graphics > Frame generation (Lossless Scaling)** |

**Too slow?**

- Go back to **Native 30**
- Lower the rendering resolution
- Set the shadows to **Near only** or **Off**
- Turn on **Dynamic resolution**

**Already set up for you** (**Settings > Graphics > Profile** brings it back)

| Device | Preset |
| --- | --- |
| **AYN Thor** | 1080p, Interpolated 60, level map on the bottom screen, faster shaders on |
| **Shield TV Pro (2019)** | 720p, Interpolated 60 |
| **Pixel 10/11** | 1080p, Interpolated 120, faster shaders on |
| **Pixel 10/11 Pro** (including XL and Fold) | 1440p, Interpolated 60, faster shaders on |
| **Orange Pi 5** (Linux) | 720p, Native 30, shadows, depth of field and edge smoothing off, faster shaders on, full screen switches the display to the game's resolution |

**Known problems with Interpolated 60, 90, 120 and 240**

- With less than 4.5 GB of memory, dust, water, fog and other transparent effects get no extra frames
- When Mario turns around, you may see a thin strip beside him, or he may disappear for a single frame

</details>

<details>
<summary><b>Mods and cheats</b></summary>

**Game changes** (**Settings > Mods**)

*Battles and cards*

- **Battle speed** (off from the start): animations and waiting in battles run 2 or 3 times as fast; choosing cards, timed attacks, blocks and speech keep their normal speed
- **Skip battle card flick** (off from the start): confirms your painted battle cards automatically without needing to flick them upward
- **Faster battle card menu** (off from the start): the panels and cards move in and out faster; choosing and painting keep their normal speed
- **Show enemy HP bars** (off from the start): in battle a small bar under each enemy shows how much HP it has left
- **Show enemy damage numbers** (off from the start): shows floating damage numbers when enemies take damage in battle
- **Show card stats and enemy max HP** (off from the start): adds card attack power and paint cost to card descriptions, and max HP to enemy names (labels are in English)
- **Equal battle cards on one pile** (on from the start): in battle, cards that are the same lie on one pile that shows how many there are, so a big deck is quick to look through
- **Card upgrades** (on from the start): with a full deck, a better card replaces its weaker version

*Speech*

- **Instant text** (off from the start): speech bubbles show all their text at once
- **Hold A to keep speech going** (off from the start): hold A, or a finger on the GamePad picture, and speech goes on by itself until a question comes

*Starting the game*

- **Skip the opening fade** (on from the start): the title screen appears right away
- **Intro Skip** (off from the start): skips the opening video when you start a new game
- **Skip the Port Prisma opening** (off from the start): a new game starts on the world map, right after the first Paint Star, with the hammer, the 21 cards and the coins you have by then. The lessons for the hammer and battles are left out
- **Shuffled cards** (off from the start): for a new game, the 518 battle cards that lie in white spots and blocks of the levels change places, by a number from 0000 to 9999 that you get or choose. The same number gives the same game on every device and with every copy of the game; the number is kept in the save, and the menu shows it. Things and their cards, shops, the big prizes for a painted level, enemy cards and cards from battles stay as they are, so nothing the story needs moves

*Screens*

- **Show everything on the map** (off from the start): the level map also shows areas and items you haven't found yet
- **Cutouts on the top screen** (on from the start): with two screens, draw your cutout on the top one

**Challenges** (**Settings > Mods > Challenges**, off from the start)

- **Stronger enemies:** enemies deal double damage in battle
- **More enemy HP:** enemies have higher HP in battle
- **Bosses use Roy's paint effects:** adds colored paint status effects to Petey Piranha, Wendy, and Iggy attacks
- **Harder enemy groups:** encounters use tougher enemy formations
- **Faster enemies:** enemies attack faster, so you have less time to block
- **Feints:** now and then an enemy starts its attack, waits a moment and then strikes
- **Unblockable attacks:** announced by a red "!" over the enemy; they never take your last HP
- **Ambushes:** an enemy that touches you in a level sometimes strikes first
- **Mario slowly loses HP:** in levels and in each turn of a battle, down to 1 HP
- **Defeat costs coins:** a quarter of your coins for each lost battle
- **Unpainted cards:** cards you find or buy start unpainted
- **Things cost paint:** Thing cards require paint to use in battle
- **Sleep Hammer:** changes Tiny Hammer x3 into a 1-hit hammer that puts enemies to sleep
- **Kamek hides cards:** Kamek flips your battle cards face down
- **Kamek uses purple paint:** in the Kamek boss fight, Mario is covered in purple paint instead of losing cards down to 6
- **Fewer 1-Up Mushrooms:** removes 1-Up Mushrooms from Battle Spin
- **No Roshambo coins:** Roshambo Temples no longer award coins

**Cheats** (**Settings > Mods > Cheats**, off from the start)

Switch them on and off while you play. Back up your save first.

- **First strike always wins:** defeats any enemy that your first hit damages. Bosses and story battles still play out normally.
- **One-hit kills:** every hit by Mario that does damage beats the enemy; bosses still go through their phases
- **Perfect attacks:** every attack is Excellent
- **Level-up damage boost:** increases Mario's card attack damage by 10% per Hammer Scrap level, including first strikes
- **Perfect blocks:** every attack that can be blocked is blocked
- **No boss one-shots:** weakens lethal Koopaling attacks so you can survive without the Thing you need for them. Their HP no longer stops at 1 without it. Dangers outside of battles still KO you.
- **Partners in boss battles:** allows enemy cards to be used during boss battles
- **Stronger partners:** enemy cards deal more damage in battle
- **More battle cards per turn:** play 2, 3 or 4 cards in each turn from the start; only the first lesson keeps the game's own number
- **Disable Kamek:** he no longer bursts into battles to play tricks with your cards
- **Fleeing always works:** except in the final fight against Black Bowser; a boss battle you flee from starts again from the beginning
- **Free Battle Spin:** including turning the cards around or slowing them down
- **Unlimited HP**
- **Hearts heal fully**
- **Mushrooms heal fully**
- **Keep unused cards:** cards you chose in battle but didn't use come back, with their paint
- **Never lose cards:** cards you use come back to your deck
- **Painted cards:** all your cards are fully painted (with an option for real Thing cards too)
- **Replicas count as real:** replica Thing cards are as strong as the real ones in battle and also work at cutouts
- **No limit on Things:** get the same Thing or replica again and again, from the Wringer, the seller in the Tangerino Grill, Battle Spin and its place in the level
- **Real Things in Battle Spin:** the real Thing instead of its replica
- **Boss Things in Battle Spin:** replaces Battle Spin replica slots with the real Thing card needed for the current boss fight
- **Free shops:** everything in every shop costs 0 coins, including snack bars and sneaking into Roshambo
- **Card shop sells everything:** all the cards it has at the end of the game, at their normal prices (warning: permanently affects your save file — buying a card unlocks it in the shop even after turning this off)
- **9999 coins**
- **Unlimited paint**
- **Hammer Scraps:** each one counts 2, 5 or 10 times
- **More paint on level up:** adds 30 extra max paint for each Hammer Scrap level
- **Fast Mario:** Mario moves faster when walking and running
- **Leave a level at any time:** go back to the world map from a level you haven't finished, except in Black Bowser's Castle and where the story keeps you

</details>

## Known problems

- **With 3 GB of memory (like the Shield TV Pro):**
  - Android may close the game soon after you press **Home**.
  - Save in the game first, or turn on **"Continue where I left off"** under **Settings > Saves**.
  - Loading a save state after playing for a while can make Android close the game too.
- **Foldables:**
  - After unfolding, the bottom screen can stay covered until Mario can walk again.
  - If you unfold during a battle, the game stays on one screen until the battle ends.
  - The title screen has a dark patch at the left edge of the bottom screen.

## Help

Stuck, or found a bug? [Open an issue](https://github.com/SomeComputerGuy/paintsplash/issues) and include:

- **Your device**, the **version** and **what you did**
- **A log** (it helps a lot):
  - **Android:** use **"Share game logs"** under **About and licenses** in the settings (after a crash, the app offers to report it)
  - **Computer:** use **"Share game logs"** under **Game > If something goes wrong** in the settings. It saves one text file in your Downloads folder (Flatpak: Documents/PaintSplash) and opens that folder; drag the file into your issue. After a crash, the page at the next start offers the same with its GitHub button
  - **If the game is slow:** first turn on **Detailed log** under **Graphics > Advanced**, play the slow part, then share the log

> [!IMPORTANT]
> Please don't attach game files.

## Thanks

Paint Splash builds on ZeldaWWHDRecomp, its Android port, WindWakerHD-Android-Plus, Cemu, Mesa, Recolored and Color-Splash-Reshuffled. Thank you!

<details>
<summary>Everything it builds on</summary>

- [ZeldaWWHDRecomp](https://github.com/ZeldaWWHDRecomp/ZeldaWWHDRecomp) (MPL-2.0): the recompiler, the runtime and the renderer started from this project.
- [GreenNaugahyde/ZeldaWWHDRecompAndroid](https://github.com/GreenNaugahyde/ZeldaWWHDRecompAndroid) (MPL-2.0): the Android port this app started from.
- [Nycolazs/WindWakerHD-Android-Plus](https://github.com/Nycolazs/WindWakerHD-Android-Plus) (MPL-2.0): the interpolation started from this project, and several renderer and GPU driver fixes.
- [Cemu](https://github.com/cemu-project/Cemu) (MPL-2.0, `runtime/third_party/cemu/LICENSE.txt`): the GPU address library and the shader decompiler are vendored; `runtime/src/espresso_fp.c` and parts of the OS layer follow Cemu.
- [Mesa](https://www.mesa3d.org/) (MIT): the bundled Turnip driver (notices in `runtime/third_party/mesa-turnip/LICENSE`), built from commit `161cb54657` by `tools/android/build-turnip.sh` with the three patches in `tools/android/turnip/patches` (all MIT):
  - Two tell it how newer Qualcomm chips store images: one by Hugo223, with a part by [Benau](https://github.com/Benau/mesa), and one of our own, with an idea of JunHao Yin
  - One by mleo2003 stops an error the graphics chip reports for every frame on Adreno 7xx
- [Color-Splash-Reshuffled](https://github.com/L5050/Color-Splash-Reshuffled) (GPL-3.0; `cs-headers` MIT): inspiration and reference for the built-in challenge, quality-of-life and cheat options.
- [Recolored](https://github.com/Flunnk/Recolored) (MPL-2.0): the drawing of the controller buttons in `runtime/src/button_art.cpp`, and how Windows is asked about HDR in `runtime/src/desktop/windows_hdr.cpp`. Also how to find the shadows that **Sharper sun shadows** sharpens, and ideas for the title screen and the battle card menu.
- [Color-Splash-NX](https://github.com/BlackDes1/Color-Splash-NX) (MPL-2.0): ideas for the battle card menu.
- [Project-Lumen-Etherion](https://github.com/Kaito-Shirakumo/Project-Lumen-Etherion) (MPL-2.0): where several won cards are placed.
- [Color_Splash_AP](https://github.com/SgtKalamari/Color_Splash_AP) (MIT), the Archipelago randomizer: where the game's code decides whether you can leave a level.
- The Color Splash "Improve Performance" Cemu graphic pack (CC0-1.0, `licenses/LICENSE-CC0.txt`): the built-in performance fix.

**Libraries:**
- **In `runtime/third_party/`:** [{fmt}](https://github.com/fmtlib/fmt) (MIT), [Zstandard](https://github.com/facebook/zstd) (BSD-3-Clause), [SMAA](https://github.com/iryoku/smaa) (MIT), [FidelityFX Super Resolution 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR) (MIT) and LZMA SDK (public domain)
- **Downloaded by the build:** glslang, Vulkan Memory Allocator, volk, libadrenotools and LLVM
- **Also for computers:** SDL (Zlib), FFmpeg (LGPL-2.1-or-later), libarchive (BSD-2-Clause), stb_truetype, zlib (Windows) and the [AppImage runtime](https://github.com/AppImage/type2-runtime) (MIT, Linux)
- **Also in the Flatpak:** the Vulkan layer of [gamescope](https://github.com/ValveSoftware/gamescope) (BSD-2-Clause), for HDR in the Steam Deck's Game Mode; its license texts are in the Flatpak's `licenses.txt`
- **Also for the Mac:** MoltenVK (Apache-2.0)

**Licenses and LSFG:**
- The app shows the full license texts under **About and licenses**.
- Lossless frame generation (`runtime/src/vk/lsfg.cpp`) is our own code.
- The LSFG shaders it runs are not part of this project: the app reads them from your own `Lossless.dll`.

</details>

- **License:** [Mozilla Public License 2.0](LICENSE)
- **Build it yourself:** [Here is how](docs/BUILD.md)
