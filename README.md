# gPSP64: Game Boy Advance games on the Nintendo 64 - By BlindAmbition

gPSP64 is a Game Boy Advance emulator for the Nintendo 64. Put `gPSP64.z64` and your `.gba` files on the SD card of your flash cartridge, start it like any N64 game, and pick a game from the list.

It is built on [gpSP](https://github.com/libretro/gpsp), the emulator that Exophase wrote for the PSP. The game's code is translated into code for the Nintendo 64's own processor while it runs, and the console's two graphics processors draw the picture.

**There is no game in this repository, and no BIOS from Nintendo.** You need your own games. A free replacement for the BIOS is built in.

![The list of games](docs/list.png)

## How to use it

1. Download `gPSP64.z64` from the [releases](../../releases/latest) and copy it to the SD card of your flash cartridge. Anywhere is fine.
2. Copy your `.gba` files to the card. A folder named `GBA` is opened by itself the first time.
3. Start `gPSP64.z64` from your cartridge's menu and choose a game.

Save files (`.sav`) are kept next to the games, the same kind that other emulators use. To bring one along, put it there under the game's name.

## What you need

* A Nintendo 64 with the **Expansion Pak**, or an Analogue 3D with its Virtual Expansion Pak switched on.
* An **EverDrive 64** X5, X7, V2.5 or V3, a **SummerCart64** or a **64drive**. The save type is **FlashRAM**, and the cartridge should set that by itself.
* Games as `.gba` files, up to 32 MB. ROM hacks work, too: patch the game first. Zip files, and Game Boy and Game Boy Color games, do not.

## Controls

| Nintendo 64 | Game Boy Advance |
|---|---|
| D-pad or stick | D-pad |
| A, B, Start | A, B, Start |
| L or Z | L |
| R | R |
| C down (or C left) | Select |
| **C up** | turbo on and off |
| **C right** | pause, and the settings |
| **L + R + Start**, for half a second | back to the list of games |
| **L + R + Z** | the debug row on and off |

## Settings

C right opens them in a game, which stands still meanwhile, and in the list.

![The settings](docs/settings.png)

| | |
|---|---|
| **Turbo speed**, **Turbo sound** | unlimited, 150%, 200% or 300%; with or without sound |
| **Sound** | Clear, or Soft: less hiss |
| **Picture** | Full width, or Sharp: smaller, with dots of even size |
| **Colours** | **Natural** and **GBA screen** tone the loud colours down that games had for the GBA's dark screen. **Bright** leaves them as they are, which is good for dark games |
| **Screen** | Clean, Scanlines or CRT. On an Analogue 3D, set the console's own display mode to Clean with these |
| **Debug row** | see below |

## Saving

When you save in a game, the save goes to the save chip in your flash cartridge. It gets to the SD card the next time the list comes up: when you leave the game with L + R + Start, or the next time you start gPSP64. So you can switch off after saving, as with a real cartridge. Two things to know:

* While **SAVING** is in the lower left corner, the chip is still being written. Wait for it before you switch off.
* **Keep the name `gPSP64.z64`**, also for newer versions. Cartridges like the EverDrive keep the chip's content under the name of the file. Start the old version once more before you replace it, so that the last save is on the card.

The previous save file is kept with the ending `.sav.bak`. Games with a clock use the clock of the cartridge.

### Save states

Every game has three slots. Press C right, choose **Save state** or **Load state**, pick a slot with left and right, and press A. The states are on the SD card, in `gPSP64/states`, so they are still there after you switch off.

* A state holds the game as it is at that moment, but **not the game's own save**. That stays as it is in the cartridge when you load a state. Save in the game as well now and then.
* If you load an old state and then save in the game, some games still prefer the newer save that they find at the next start. Pokémon games do that if you have saved twice or more since the state.
* A new version of a ROM hack may not get along with the states of the old one. You are asked before such a state is loaded.

## How well does it run?

Games keep their full speed first. When a scene is too much for the console, pictures are left out instead, and only when that is not enough, the game gets slower.

It has been played on an Analogue 3D with an EverDrive 64 X7. **It has not been tried on an original Nintendo 64 yet**, and with a SummerCart64 only in an emulator. Tried on the console so far:

* *Pokémon* games, *Pokémon Crystal Advance Redux* (a FireRed hack of 32 MB) and *Pokémon Mystery Dungeon: Red Rescue Team* among them, run at full speed.
* *Mario Kart: Super Circuit* was at full speed with version 1.0, but dropped to about 25 FPS at times in races at the console's original clocks. Overclocked ("Unleashed"), a race was at 60 FPS.

Newer versions are faster, but so far only measured in a test emulator at the speed of an original console. (The real one can be a little slower.) Races in *Mario Kart* have 56 to 60 FPS there, *F-Zero: Maximum Velocity* 41 to 60, the levels of *Yoshi's Island: Super Mario Advance 3* and *Pokémon Pinball: Ruby & Sapphire* 60, all at full speed.

Known so far:

* Games that draw with bitmaps (video modes 3 to 5) are slower: the processor draws those.
* There are no cheats and no link cable, and nothing for games with special sensors.
* See-through colours can be one step off, and single dots at the edge of something rotated.

The **debug row** shows, once a second: the speed of the game in percent, pictures shown a second, the longest time from one to the next, how busy the processor (CPU) and the graphics chip (GPU) were, and how often the sound had a gap. X1.33 at the end means that the console is overclocked.

If something goes wrong, please open an [issue](../../issues). Say which console, cartridge and game, and what you did last; a photo of the debug row helps, and if the emulator stops, one of the report on the screen. Please do not attach ROMs.

## For programmers

* [Building from the source](docs/building.md): clang and Python, no N64 toolchain
* [How it works](docs/how-it-works.md): recompiler, memory, picture, sound and saves, and what the Analogue 3D does differently from most emulators
* [What changed from version to version](CHANGELOG.md)

## Credits

* **BlindAmbition**: gPSP64
* **[gpSP](https://github.com/libretro/gpsp)** by Exophase, with its later authors notaz, David Guillen Fandos (davidgfnet) and the libretro contributors: the emulator that this one is built on
* **Normmatt** and the VBA-M team: the free GBA BIOS
* **[libdragon](https://github.com/DragonMinded/libdragon)** by DragonMinded and its contributors: the boot code. In it, **[libcart](https://github.com/devwizard64/libcart)** by devwizard64: access to the flash cartridges
* **[FatFs](http://elm-chan.org/fsw/ff/)** by ChaN: the file system of the SD card
* **[Inter](https://rsms.me/inter/)** by The Inter Project Authors: the letters of the menus

gPSP64 is free software under the [GNU General Public License](COPYING), version 2 or later, like gpSP. If you pass it on, pass on the source, too, or say where it is. The work of others and its licences are listed in [THIRD-PARTY.md](THIRD-PARTY.md).

Game Boy Advance and Nintendo 64 are trademarks of Nintendo, and the games named here belong to their owners. This is a free fan project that is not affiliated with any of them. Please do not ask for ROMs, and do not upload any.
