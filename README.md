<p align="center"><img src="docs/images/logo.webp" width="480" alt="Diablo 3DS"></p>

# Diablo3DS

**Tristram fits in your pocket.** Diablo3DS brings Diablo and Hellfire to the Nintendo 3DS with both screens doing real work: the action on top, and your map, belt and spells at your fingertips below.

This is the official home of the project. I'm Myke950911, and I started it because I wanted to play Diablo on my New 3DS XL and have it feel like it belonged there. It is a modified version of [Devil-3Ds](https://github.com/Karolynaz/devil-3ds) by Karolynaz, which is built on [DevilutionX](https://github.com/diasurgical/devilutionX). Without those two projects, this one would not exist.

## Download

| Scan with FBI | Or download it |
| --- | --- |
| <img src="docs/images/qr.png" width="220" alt="QR code for Diablo3DS.cia"> | **[Diablo3DS.cia](https://github.com/MichelRodriguez95/Diablo3DS/releases/latest/download/Diablo3DS.cia)** (HOME Menu)<br>**[Diablo3DS.3dsx](https://github.com/MichelRodriguez95/Diablo3DS/releases/latest/download/Diablo3DS.3dsx)** (Homebrew Launcher)<br>[All releases](https://github.com/MichelRodriguez95/Diablo3DS/releases) |

In FBI, choose **Remote Install → Scan QR Code**. The code always points to the latest version.

> **You need your own copy of Diablo.** The game data is not included, and we can't help you find it. Copy it from a game you own, such as the GOG release.

## What you get

**On the top screen**
- Drawn at the full 800-pixel width of the 3DS, so it looks sharp instead of stretched.
- No more ripple running across the picture while you walk.
- Your hero crosses the screen at a similar speed in every direction. Only local network games, which a PC can join, keep the original timing.
- Loading pictures are shown whole, with the progress bar below.

**On the bottom screen**
- A map that is always there. Tap it to switch between near, far and the whole level.
- Touch that lands where you tap, right up to the edges.
- A belt you can trust: tap a potion to see what it does, then press Down to drink it.

**To explore**
- Two quests from Hellspawn: the Butcher's Lair, and the Forest Lights, where Andariel is waiting.
- An **Extras** menu with the cinematics, the soundtrack and a bestiary, all unlocked.
- An illustrated guide with the story of Sanctuary and how to play, under **Extras**. Its pictures come from your own copy of the game.
- Hellfire support, and everything in English and Spanish.

**With friends**
- Copy a single player hero to multiplayer, with its level, items and spells. The original stays as it was.
- Nearby consoles over local wireless, or a local network game.
- **Online**, with public rooms, private rooms and a saved world of your own, on a server run by you or by the community. [See below](#playing-online).

## Installing

You need a 3DS that can run homebrew. It is tested on a New 3DS XL; the original 3DS and 2DS are slower, and I have not tested them.

1. Create the folder `/3ds/devilutionx/` on your SD card.
2. Copy `DIABDAT.MPQ` from your copy of Diablo into it.
3. For **Hellfire**, also copy `hellfire.mpq`, `hfmonk.mpq`, `hfmusic.mpq` and `hfvoice.mpq`.
4. Install `Diablo3DS.cia` with FBI, or put `Diablo3DS.3dsx` in `/3ds/devilutionx/` and open it from the Homebrew Launcher.

Saves (`.sv`, `.hsv`) and settings (`diablo.ini`) live in that same folder, which DevilutionX and Hellspawn also use. **Back up your saves before switching between apps.** Diablo3DS installs alongside Devil-3Ds and does not replace it.

## Playing online

Online games go through **[HellsGate](https://github.com/MichelRodriguez95/HellsGate)**, our open source server. **There is no official server: you set up your own**, on a PC at home or on a small VPS. It only needs Python. We hope the community will run its own servers and share them.

1. Set up [HellsGate](https://github.com/MichelRodriguez95/HellsGate), or find someone who runs one.
2. Create an account on its website, and wait for its administrator to approve it.
3. On the console, go to **Multi Player → Online → Add server**, and enter the IP and the token from your account.
4. Create a room, search for one, or open **My world**, whose dungeon and quests are kept for another day.

Your hero is always saved on your console. If the server uses encryption, the console notices by itself. It accepts any certificate, so only join servers that you trust.

Online is still young: it has been tried between one console and a PC, not yet with full rooms of four. Everyone should use the same version of Diablo3DS.

## Controls

### Playing

| Action | Button |
| --- | --- |
| Move | Circle Pad |
| Attack, talk, pick up | A |
| Cancel or go back | B |
| Assigned spells and skills | X, Y, L, R |
| Select a belt item and see what it does | Tap it |
| **Use the selected item** | **D-Pad Down** |
| Move or swap belt items | Drag them |
| Cast a spell | Tap its icon |
| Change the map zoom | Tap the map |
| Open the panels | SELECT |
| Game menu | START |

When you use up an item, the next one of the same kind is selected for you. If nothing is selected, the first press only selects, so you never waste a potion by accident.

### In the panels

| Action | Button |
| --- | --- |
| Move the cursor | Circle Pad |
| **Switch panel** | **D-Pad Left / Right** |
| Pick up or place an item | A |
| Use an item | Hold A |
| Drop an item | Y |
| Move an item between inventory and stash | Hold Y |
| Change page in the stash or shop | D-Pad Left / Right, or L / R |
| Close | B |

The panels go in this order: Quests, Character, Inventory and Spells.

## Building

This repository only contains what the 3DS version needs. You will need [devkitPro](https://devkitpro.org/) with devkitARM and these packages: `3ds-sdl`, `3ds-libpng`, `3ds-zlib` and `3ds-bzip2`. You also need CMake, Ninja, gettext, ffmpeg, `bannertool` and `makerom`.

```sh
git clone https://github.com/MichelRodriguez95/Diablo3DS
cd Diablo3DS
cmake -S . -B build-3ds -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=/opt/devkitpro/cmake/3DS.cmake
cmake --build build-3ds
```

The remaining libraries are downloaded while configuring. You will find `diablo3ds.cia` and `diablo3ds.3dsx` in `build-3ds`. The game files are not needed to build.

The 3DS checks are the scripts in `tools/tests`.

## Found a problem?

[Open an issue](https://github.com/MichelRodriguez95/Diablo3DS/issues) and tell me your console model, the version, and what you were doing when it happened. A photo of the screen helps a lot. Please don't report Diablo3DS problems to Devil-3Ds, DevilutionX or Hellspawn: they may come from changes made here.

## Thank you

- **[Devil-3Ds](https://github.com/Karolynaz/devil-3ds)**, by Karolynaz: the foundation of this project. The two-screen interface, the panels and much of the 3DS optimization are theirs.
- **[DevilutionX](https://github.com/diasurgical/devilutionX)** and [its contributors](https://github.com/diasurgical/devilutionX/graphs/contributors): the engine.
- **[Devilution](https://github.com/diasurgical/devilution#credits)**: the original reconstruction of the code.
- **[Hellspawn-Diablo-3DS](https://github.com/VanarTechlab/Hellspawn-Diablo-3DS)**, by VanarTechlab: the forest and Butcher quests, the icon, and the ideas behind the 800-pixel picture and the Extras menu.
- **[Mbed TLS](https://github.com/Mbed-TLS/mbedtls)**: the encryption of online games.
- **Blizzard North**, **Blizzard Entertainment**, **Synergistic Software** and **Sierra**: for Diablo and Hellfire.

## License

The code is released under the [Sustainable Use License](LICENSE.md) of the projects it comes from: free of charge, for personal or non-commercial use. **This software has been modified** from Devil-3Ds and DevilutionX. Third-party notices are kept in the repository.

Diablo and Hellfire, including their logos and artwork, belong to their owners and are not covered by the code license. Diablo3DS is a fan project. It is not affiliated with or endorsed by Blizzard Entertainment, Sierra or GOG.com.
