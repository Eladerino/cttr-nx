# NOTICE - third-party components in cttr-nx

This file records the components cttr-nx is built from and their licences.
It follows the pattern of the maintainer's other port repositories: the
port's own code carries the repository's `LICENSE`; everything bundled or
built upon keeps its own licence and copyright.

## Upstream projects (code in this tree)

- **ps2-native-recomp** by exoteric33 -
  https://github.com/exoteric33/ps2-native-recomp
  MIT License, Copyright (c) 2026 Samir Nuri and Copyright (c) 2026
  exoteric33. Full text: `LICENSES/ps2-native-recomp-MIT.txt` (this is the
  tree's original root `LICENSE`, preserved verbatim).
  This tree is NyxBorn's fork of the engine at commit 5d1ebbc.
- **ps2-web-recomp** by Samir Nuri -
  https://github.com/snuri00/ps2-web-recomp
  MIT License. The engine above is built on it; its licence is the same
  MIT text as above.
- **Crash Tag Team Racing PC port** by NyxBorn (Miguel0827) -
  https://github.com/Miguel0827/Crash-Tag-Team-Racing-PC
  MIT License. Present in this tree as the v1.4.1 game fixes:
  `cttr-fixes.patch` and the host changes it describes.
- **IPU code** in `runtime/src/ipu/` - from Play!, Copyright (c) 2006-2026
  Jean-Philip Desjardins. Its own notice ships in the tree at
  `runtime/src/ipu/NOTICE` and stays there.
- **PCSX2 patch file (pnach)** bundled in
  `extractor/src/install_files.hpp` - from the PCSX2 project's patch
  collection, https://github.com/PCSX2/pcsx2_patches. Authors: Arapapa,
  nemesis2000 and PeterDelta (widescreen), asasega (60 FPS), and CRASHARKI
  (PSP unlock). The authors are also credited in `install_files.hpp`
  itself, where the patch is bundled so setup needs no network.
- **stb_truetype** by Sean Barrett - https://github.com/nothings/stb
  Version 1.28, in `host/third_party/stb_truetype.h`. The quick menu uses it
  to draw text with the console's own system font. Public domain or MIT, at
  your choice. Full text: `LICENSES/stb-truetype.txt`.

- **On-screen controls of the Android app**, GPL-3.0, in
  `android/java/org/cttrnx/test/` (PadModel, TouchPadView, TouchLayout,
  TouchStick, StickArea, TouchSettings, TiltSense, LogShare) and
  `tests/android/TouchPadTest.java`. The design is Dan's (dguillot-gh),
  from Phantom Tracks' `DsPad.java`,
  https://github.com/dguillot-gh/phantom-tracks, used with permission; the
  mechanics come by way of JSRF Encore NX and Super Paper Mario NX. Full
  text: `LICENSES/GPL-3.0.txt`. The rest of the tree is MIT, which the
  GPL accepts, so an Android build as a whole is under GPL-3.0. The Switch
  build contains none of these files.

## Build-time dependencies (not vendored in this tree)

- **deko3d** and **uam** by devkitPro and contributors, zlib licence -
  the GPU API and shader compiler for the Switch renderer.
- **libnx** by the Switch homebrew community, ISC licence.
- **SDL2**, zlib licence - the host/windowing layer the engine builds on
  (downloaded at build time by the engine's fetch scripts, never
  committed; see `.gitignore`).
- **libcurl** (curl licence) and **zlib / MiniZip** (zlib licence), from
  the devkitPro portlibs - the in-app updater's HTTPS client and zip
  reader. Their notices ship in the release under
  `licenses/updater-third-party.txt`.
- **cacert.pem**, the Mozilla CA bundle as published by the curl project,
  MPL-2.0 - fetched by `release/package.sh` and shipped unmodified next to
  the NRO so the updater can check github.com's certificate.

## Bundled art

- **Input Prompts** by Kenney (www.kenney.nl), Creative Commons Zero (CC0
  1.0). The Nintendo Switch button pictures in `assets/prompts/prompts.bin`
  are made from it (fitted and re-encoded by `scripts/prompts/build_swap.py`).
  Licence text: `LICENSES/kenney-input-prompts-CC0.txt`. The file holds no
  game data: only the new pictures and hashes that identify the tiles they
  replace.

## Not covered by any licence here

Crash Tag Team Racing, its code, data, artwork and music are (c)
Activision / Radical Entertainment. No licence in this repository grants
any right in them. The repository contains none of them.
