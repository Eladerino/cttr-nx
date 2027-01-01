# cttr-nx: Crash Tag Team Racing for Nintendo Switch

**This is the Nintendo Switch port of Crash Tag Team Racing (PlayStation 2), built on NyxBorn's PC port and the ps2-native-recomp engine. The original projects live at https://github.com/Miguel0827/Crash-Tag-Team-Racing-PC and https://github.com/exoteric33/ps2-native-recomp. This repository is the Switch port of them, and everything here builds on their work.**

cttr-nx runs the recompiled game as a homebrew NRO on a modded Nintendo Switch (Horizon), rendered by a deko3d GPU renderer, and it boots and plays on real hardware. It needs the files from your own copy of the game, the US version (SLUS-21191), prepared on a PC with the upstream PC port (see [Nintendo Switch port](#nintendo-switch-port) below). No game data is included in this repository or in the release downloads.

**It boots and plays.** The legal screen, the intro, the menus and the park hub all run on real hardware. It is slow: the park hub, the heaviest area measured so far, runs at about 10 frames per second at stock clocks where the PS2 original runs at 30, and closing that gap is the port's main open problem. A full race from start to finish has not been verified end to end yet, so expect bugs past the hub.

Like the upstream projects, this is an unofficial fan project: it is not affiliated with or endorsed by Activision, Radical Entertainment or Nintendo, *Crash Tag Team Racing* is (c) Activision and Radical Entertainment, and the licences in this repository cover the code only. No game data is included or distributed; see [Legal notice](#legal-notice).

Full credits are in the [Credits](#credits) section below.

## At a glance

| | |
| --- | --- |
| Renderer | deko3d GPU renderer (software renderer as a fallback) |
| Performance | About 10 fps in the park hub at stock clocks (1020/384/1331); the PS2 original runs at 30 |
| Proven on hardware | Legal screen, intro, menus, park hub |
| Not yet proven | A full race, end to end |
| Game version | US version only (SLUS-21191) |
| Game data | None included; bring your own disc |

## Nintendo Switch port

The easy path is the release: download it, copy it to the SD card (merging into the existing folder, never deleting and replacing it: your saves live in it), add the game files prepared from your own disc, and launch.

One thing to know up front: **the Switch build does not unpack a disc image.** There is no first-launch extraction on the console. The game files are prepared on a PC first, with the upstream PC port's installer, and copied to the card ready to run.

### What you need

- A modded Switch with Atmosphere and a way to launch homebrew as a full application (a forwarder or a title takeover). Applet mode does not have enough memory.
- Your own copy of Crash Tag Team Racing for PS2, **US version (SLUS-21191)**. Only the US version is wired up in this build.
- A computer with the PC port installed (see Credits), to prepare the game files from your disc. Nothing of the game is included in this download, and there is nowhere to download it from. If you do not have the disc, this port cannot help you, by design.

### Preparing the game files (on your PC)

Install the PC port on your computer and import your ISO with it. That produces an `engine/games/cttr_us/` folder in the PC install: those are the files the Switch build runs.

### Install

1. On your SD card, create `switch/cttr-ps2/` and copy `cttr-nx.nro`, `config.txt`, `prompts.bin` and the shader files from the release into it.
2. Copy the prepared game files from the PC install's `engine/games/cttr_us/` into `switch/cttr-ps2/games/cttr_us/`, keeping the folder layout shown below.
3. Launch `cttr-nx` as a full application.

Done right, that corner of the card looks like this:

```
sdmc:/switch/cttr-ps2/
    cttr-nx.nro
    config.txt
    prompts.bin
    (the release's shader files)
    games/
        cttr_us/
            disc.iso
            patched/
                SLUS_211.91
            patches.txt
            patches_run.txt
            region.json
            keys.ini
            entries.txt
            memcard.ps2
```

- `disc.iso` is the image of your own disc.
- `entries.txt` can be empty.
- `memcard.ps2` is your memory card file; your saves live in this file.
- The run's log is written to `switch/cttr-ps2/stderr.log` if you need it for a bug report.

### Updating

Replace `cttr-nx.nro` with the new one, and copy over any shader files the release notes name. That is the whole update unless a release's notes say other files changed, in which case the notes name them. Your saves are in `games/cttr_us/memcard.ps2`; an update never touches that folder, and you should never need to replace it.

### Settings

`config.txt` next to the NRO holds the port's options, one `KEY=VALUE` per line. The shipped file sets:

- `PS2_SCALE=1` - internal resolution scale. The deko3d renderer is built for 1x only, so leave it at 1; the quick menu's Resolution row shows it as fixed on Switch.
- `PS2_NO_LOG_COPY=1` - keeps the engine from trying to copy its log through a pipe, which the Switch build does not use.
- `PS2_DEKO_PRESENT=1` - pictures go out through deko3d's own swapchain.
- `PS2_GPU_HW=1`, `PS2_GPU_HW_SWITCH_MIN=0`, `PS2_GPU_HW_Z32=1`, `PS2_GPU_HW_DEC=0` - the card path: the game's draws run on the Switch GPU.

Building it yourself: see [`docs/switch-build.md`](docs/switch-build.md).

Current builds draw with the deko3d GPU renderer. Setting `PS2_GS=off` in `config.txt` falls back to the engine's software renderer, which is much slower; it is there as a diagnostic, not a way to play.

Controls follow the PC port's `keys.ini` in the game folder.

### Button prompts and layout

With `prompts.bin` next to the NRO, the game's PlayStation button prompts show Nintendo Switch buttons instead (art: Kenney's
*Input Prompts*, CC0). They are swapped as the game reads them from your disc image; the image itself is never changed. Without
the file the original prompts stay. `PS2_TEXSWAP=0` in `config.txt` turns the swap off.

Quick menu (Minus + Plus) → **Controller** → **Button layout** picks how the face buttons map, and the prompts follow at once:

- **Switch labels** (default): A = Cross, B = Circle, X = Square, Y = Triangle. The game's own Back is Triangle, so menus say "BACK (Y)".
- **PlayStation positions**: the buttons in the PS2 places: B (bottom) = Cross, A (right) = Circle, Y (left) = Square, X (top) = Triangle.

The choice is kept in `keys.ini` as `button_layout = labels` or `positions`. `scripts/prompts/` rebuilds `prompts.bin` from the
art and your own `FRONTEND.RCF`.

### Menu look

Quick menu → **Display** → **Menu look** switches the quick menu between **Classic** (default) and **Signboard**, a wooden
pit sign: tabs hang from a rail, the current row gets a painted swoosh, values sit on cream pills, and the help is on a note
pinned to the right, with a chequered strip and a tyre along the bottom. It changes at once and is kept in `config.txt` as
`PS2_MENU_STYLE=classic` or `cartoon` (the stored name is still `cartoon`, from the earlier look, so old configs keep working).
Both looks are drawn by the port itself; the only game art in either is the wumpa marker, read from your own disc, with a
drawn fruit in its place when it is not there. The mouse picks the row under the pointer in both looks.

### Known state

- Performance is the main known limitation: about 10 fps in the park hub at stock clocks, less in heavier moments, more in lighter areas. Closing that gap is the port's active work.
- A full race has not been verified end to end yet; the menus and the park hub are the proven ground so far.
- US version only for now.
- Sound plays and is slowed with the game when it runs below full speed, the same behaviour as the PC port.

## Android

The same game runs as an app on a 64-bit Android phone (Android 8 or newer, with a Vulkan driver). It is in testing: there is no download, and it is built from source with your own disc (`scripts/build-android.sh`, then `scripts/build-apk.sh`).

- **Setup is on the phone.** One upright page of three steps; after that the app opens straight into the game. It asks for your own disc image (US version), checks it, and copies it in. That needs about as much free space as the disc image, and can be cancelled.
- **Controls.** An on-screen PlayStation pad, or any controller Android knows; the pad steps aside while one is connected. There are two sets of on-screen buttons, one for going on foot and one with large pedals for racing, and a small button beside Start turns from one to the other. Each button can carry a word for what it does in the game. The menu opens at the side of the screen and is made for fingers. Its TOUCH tab has the buttons' look, size, opacity and sides, a gas pedal that can stay down by itself, the left stick (floating or fixed, how far it travels, its dead zone and response), how a finger turns the camera (swipe anywhere that is no button and not the stick's area, or a right stick), Tilt to steer and Shake to clash. Edit layout moves, sizes and hides each button. The PAD tab chooses which button of a controller does what. With no controller, the phone itself vibrates.
- **Picture and speed.** The VIDEO tab has the resolution, up to what the phone's graphics chip can hold, and how the picture fills a long screen. Show frame rate shows the pictures the game draws in a second and its speed: 30 pictures at 100% is the game as it was made. The 60 setting asks for twice the work.
- **Your save.** INFO in the menu copies the memory card out to a file, or brings one in. It is the same `memcard.ps2` the Switch and PC versions use.
- **When something goes wrong.** Share logs, on the same page, packs the logs of the last three runs. Log the speed, beside it, adds where the time of each refresh went, and every twenty seconds or so what each step of the drawing cost the graphics chip (a short hitch each time). While it is on, Share recordings packs the vector programs this build still lacks, for your own next build: they are pieces of your game, so they are never in the logs and are for your own computer only. Every line of `config.txt` in the app's files folder reaches the game; `PS2_MENU_TESTING=1` there brings the testing rows into the menu.

`scripts/test-android-touch.sh` tests the on-screen pad on a computer, with no phone or game.

## Upstream projects

cttr-nx stands on two upstream projects: NyxBorn's PC port of the game, and the ps2-native-recomp engine it runs on. The folded sections below describe them, for reference. The Switch port itself is covered above.

<details>
<summary>Upstream PC port: what it is</summary>

The PC port of Crash Tag Team Racing recompiles the game's own code into a native program for PC. cttr-nx takes that same recompiled game and runs it on the Switch: the game's code is compiled for the Switch ahead of time, and the rest of the PS2 (graphics chip, sound, controllers, memory card) is handled by the engine's runtime.

The PC port's installer is also how the game files are prepared: it imports your own disc image and produces the `engine/games/cttr_us/` folder the Switch build copies to the card. Its `keys.ini` sets the controls, and the Switch build reads the same file.

The PC port lives at [Miguel0827/Crash-Tag-Team-Racing-PC](https://github.com/Miguel0827/Crash-Tag-Team-Racing-PC). The v1.4.1 game fixes are NyxBorn's, carried in this tree as `cttr-fixes.patch` and applied to it.

</details>

<details>
<summary>Upstream engine: ps2-native-recomp</summary>

ps2-native-recomp, by exoteric33 and built on ps2-web-recomp by Samir Nuri, is the engine: a static recompiler that turns the PS2 game's code into C++, plus the runtime that stands in for the rest of the console. This port builds NyxBorn's fork of the engine (at commit 5d1ebbc) with the PC port's fixes applied, and adds the Switch layer in `switch/` and the deko3d GPU renderer in `runtime/src/gs/gpu/`.

The engine's own readme is kept verbatim in this tree at [`docs/ps2-native-recomp-README.md`](docs/ps2-native-recomp-README.md); it describes the engine upstream, not this port.

One signpost for readers browsing the tree: `docs/ps2-native-recomp-README.md` is the engine's own readme, not this port's. This page is the cttr-nx documentation.

</details>

<details>
<summary>Building from source</summary>

The tree is NyxBorn's fork of the ps2-native-recomp engine (at commit 5d1ebbc) with the PC port's v1.4.1 game fixes (`cttr-fixes.patch`) and this port's Switch layer on top. The Switch build is driven by `deko-build.sh` and the scripts beside it, using devkitPro's devkitA64 toolchain.

If you build from source, the recompiler runs on your own PC against your own disc image, and only its generated C++ is compiled here. That generated code is derived from the game's executable: it is never committed to this repository (see `.gitignore`), and neither is any built NRO. None of it should be added.

</details>

## Credits

- **PC port:** NyxBorn (Miguel0827), creator of the Crash Tag Team Racing PC port, the project this repository ports to the Switch. The PC port lives at [Miguel0827/Crash-Tag-Team-Racing-PC](https://github.com/Miguel0827/Crash-Tag-Team-Racing-PC); this repository is the Switch port of it. The v1.4.1 game fixes are his, carried here as `cttr-fixes.patch` and applied in the tree. MIT licence.
- **Engine:** [ps2-native-recomp](https://github.com/exoteric33/ps2-native-recomp) by exoteric33, built on [ps2-web-recomp](https://github.com/snuri00/ps2-web-recomp) by Samir Nuri. ps2-native-recomp (c) Samir Nuri and exoteric33, MIT licence. This port builds NyxBorn's fork of the engine with the PC port's fixes applied.
- **Switch port (cttr-nx):** Nyxborn and Elad.
- **Dan (dguillot-gh)**, [Phantom Tracks](https://github.com/dguillot-gh/phantom-tracks): the design of the Android app's on-screen controls, from its `DsPad.java`. That covers the layout editor, the floating stick with its size, follow, hide and area, and the pad's opacity, size, sides and vibration settings. Used with Dan's permission. The code here follows [JSRF Encore](https://github.com/Eladerino/jsrf-encore-nx)'s and [Super Paper Mario](https://github.com/Eladerino/spm-nx)'s versions of it.
- **[deko3d](https://github.com/devkitPro/deko3d) and [uam](https://github.com/devkitPro/uam)** by devkitPro and contributors, zlib licence: the GPU API and the GLSL to DKSH shader compiler the Switch GPU renderer is built on.
- **libnx** by the Switch homebrew community, ISC licence: the homebrew library the Switch build is made with.
- **Button prompt art:** [Input Prompts](https://kenney.nl/assets/input-prompts) by Kenney ([www.kenney.nl](https://www.kenney.nl)), CC0 1.0: the Nintendo Switch buttons in `assets/prompts/prompts.bin`. Licence text in [`LICENSES/kenney-input-prompts-CC0.txt`](LICENSES/kenney-input-prompts-CC0.txt).
- The IPU code in `runtime/src/ipu/` carries its own notice in `runtime/src/ipu/NOTICE` (Play!, (c) Jean-Philip Desjardins and contributors).
- **Game:** Crash Tag Team Racing (c) Activision / Radical Entertainment, who made the game.

## License

MIT for this port's own code, see [`LICENSE`](LICENSE), except the Android app's on-screen controls and log sharing, which are GPL-3.0 (the files say so at the top; text in [`LICENSES/GPL-3.0.txt`](LICENSES/GPL-3.0.txt)). An Android build that includes them is distributed under GPL-3.0 as a whole. Upstream and bundled components keep their own licences: the ps2-native-recomp and ps2-web-recomp code is MIT (texts in [`LICENSES/`](LICENSES/)), and the other components are as credited above.

## Legal notice

This is an unofficial, non-commercial fan project. It is not affiliated with, endorsed by, or sponsored by Activision, Radical Entertainment or Nintendo.

Crash Tag Team Racing, Crash Bandicoot and PlayStation are trademarks of their respective owners. The game, its assets, its characters, its music, and its artwork are copyrighted material belonging to Activision, Radical Entertainment and their respective owners. All rights reserved.

The MIT licence in this repository applies to the project's own code only. It grants no rights in the game's material.

This project distributes no game data. This repository holds no game code at all; the game's code is generated on your own machine from your own disc, and the game files the port runs are read from your own copy of the game. A legally obtained copy of the game is required. If you represent a rights holder and have a concern, please open an issue.

## AI assistance

This project is developed with help from AI coding tools. All code is reviewed and tested by the maintainer before it is committed.
