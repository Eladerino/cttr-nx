# cttr-nx

A Nintendo Switch port of Crash Tag Team Racing (PlayStation 2), built on NyxBorn's PC port and the ps2-native-recomp engine.

**Unofficial fan project.** Not affiliated with or endorsed by Activision, Radical Entertainment, or Nintendo. Crash Tag Team Racing belongs to its owners. This project is code only: it contains no game data, and it cannot run without files from a disc you own.

## What it is

The PC port of Crash Tag Team Racing recompiles the game's own code into a native program. cttr-nx takes that same recompiled game and runs it on a modded Switch: the game's code is compiled for the Switch ahead of time, and the rest of the PS2 (graphics chip, sound, controllers, memory card) is handled by the engine's runtime, drawing with a deko3d GPU renderer.

Current state, stated plainly: the game boots and plays on real hardware, through the legal screen, the intro and the menus, and into the park hub. It is slow. The park hub, the heaviest area measured so far, runs at about 10 frames per second at stock clocks, where the PS2 original runs at 30. A full race from start to finish has not been verified end to end yet. Treat this release as an early, playable proof of the port, not a finished way to play the game.

## What you need

- A modded Switch with Atmosphere and a way to launch homebrew as a full application (a title takeover or a forwarder). Applet mode does not have enough memory.
- Your own copy of Crash Tag Team Racing for PS2, **US version (SLUS-21191)**. Only the US version is wired up in this build.
- A disc image (`.iso`) you made from that disc. Nothing of the game is included in this download, and there is nowhere to download it from. If you do not have the disc, this port cannot help you, by design.

## Install

1. Unzip the release zip and copy its `switch` folder to the root of your SD card, merging it with the `switch` folder already there. You end up with `switch/cttr-ps2/` holding `cttr-nx.nro`, `config.txt`, `prompts.bin`, `cacert.pem`, the `shaders` folder and a `licenses` folder.
2. Copy your `.iso` to the root of the SD card.
3. Launch `cttr-nx` as a full application. The first time, it shows a setup screen: it finds your ISO, checks that it is the US disc this build was made from, moves it into `switch/cttr-ps2/games/cttr_us/disc.iso` and writes the few small files the game needs next to it. That takes a minute or so, then the game starts. Later launches skip straight to the game.

If setup says the ISO cannot be used, it tells you why (wrong region, a different game, a bad dump) and nothing is changed. Already have a `games/cttr_us/` folder from the PC port? Copy it into `switch/cttr-ps2/games/` and setup is skipped. If you bring a `memcard.ps2` from the PC port, your saves come with it; otherwise the game makes a new one.

The run's log is written to `switch/cttr-ps2/stderr.log` if you need it for a bug report.

## Updating

From the game: open the quick menu (Minus + Plus), go to INFO and pick Check for updates. If a newer version is out, the row offers to download it; once it is downloaded, Restart to update writes your memory card, installs the new version and starts it again. Later keeps the download and asks again next time you start the game. The Switch needs an internet connection for this, and nothing is checked unless you press the row.

The updater only replaces the port's own files. It never touches `games/` (your disc image, memory card and keys) and keeps your `config.txt`, so your settings stay as they were.

By hand: download the new zip and copy its `switch` folder onto the SD card again, merging and overwriting. Skip `config.txt` if you want to keep your settings. Never delete the `cttr-ps2` folder first, since your game files and saves live in it.

## Settings

`config.txt` next to the NRO holds the port's options, one `KEY=VALUE` per line. The shipped file sets:

- `PS2_SCALE=1` - internal resolution scale. Higher is slower. Leave it at 1.
- `PS2_NO_LOG_COPY=1` - keeps the engine from trying to copy its log through a pipe, which the Switch build does not use.

This build draws with the deko3d GPU renderer. Adding `PS2_GS=off` to `config.txt` falls back to the engine's software renderer, which is much slower; it is there as a diagnostic, not a way to play.

Controls follow the PC port's `keys.ini` in the game folder.

`prompts.bin` turns the game's PlayStation button prompts into Nintendo Switch ones (art by Kenney, CC0). Quick menu (Minus + Plus) → Controller → Button layout switches between PlayStation positions (B = Cross, A = Circle, Y = Square, X = Triangle, the default) and Switch labels (A = Cross), and the prompts change with it.

## Known state

- Slow: about 10 fps in the park hub at stock clocks, less in heavier moments, more in lighter areas. This is the main known limitation, and closing the gap is the port's active work.
- A full race has not been verified end to end yet; the menus and the park hub are the proven ground so far.
- US version only for now.
- Sound plays and is slowed with the game when it runs below full speed, the same behaviour as the PC port.

## Credits

- Switch port: Nyxborn and Elad.
- PC port: **NyxBorn** (Miguel0827) - https://github.com/Miguel0827/Crash-Tag-Team-Racing-PC - launcher, installer and game fixes, MIT licence.
- Engine: **ps2-native-recomp** by exoteric33, built on **ps2-web-recomp** by Samir Nuri. ps2-native-recomp (c) Samir Nuri and exoteric33, MIT licence. This port builds NyxBorn's fork of the engine with the PC port's fixes applied.
- Game: Crash Tag Team Racing (c) Activision / Radical Entertainment.

## Licence

The port's own code stands on MIT-licensed upstream code (see above) and is shared on the same terms. The game itself, its data and anything converted from your disc belong to the game's owners: keep them on your own machines and do not share them.
