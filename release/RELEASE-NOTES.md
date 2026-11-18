# cttr-nx v<FILL IN: version>

First public build of the Switch port of Crash Tag Team Racing (PS2). The game boots and plays on the Switch. It is slow, and this release is an early proof of the port rather than a finished way to play.

## Install / update

Fresh install: see the README in this zip. You need the US version of the game (SLUS-21191) and the game files from your own PC port install; no game data is included.

Updating: there is no earlier public release. For later releases, updating is replacing `cttr-nx.nro` and copying over any shader files the notes name, unless the notes say otherwise.

## What's in this build

- The full game, recompiled from the PC port's code and running natively on the Switch: boot, legal screen, intro films, menus, and the park hub.
- The deko3d GPU renderer draws the picture. The engine's software renderer is still in the build as a fallback (add `PS2_GS=off` to `config.txt`); it is much slower and is there as a diagnostic.
- Sound, controllers and memory card saves work the same way as on the PC port.
- Widescreen and fullscreen on, matching the PC launcher's settings.
- Settings live in `config.txt` next to the NRO (internal resolution scale and logging).

## Performance

Park hub, stock clocks (1020/384/1331 MHz): about 10 frames per second, where the PS2 original runs at 30. The park hub is the heaviest area measured so far; lighter areas run faster and heavier moments slower. Performance is the port's main open problem, and closing this gap is the active work.

## Known issues

- Slow everywhere; this is the headline limitation, not a bug list item. Playable, not yet enjoyable as a full playthrough.
- A full race from start to finish has not been verified end to end yet; expect bugs past the park hub.
- US version (SLUS-21191) only. The Europe/Australia version the PC port supports is not wired up yet.
- Launch it as a full application (title takeover or forwarder). Applet mode does not have enough memory and will fail.

## Tested

On hardware, at stock clocks, on the build listed under Files:

- Launch to the legal screen and through the intro film, repeatedly.
- Menus and the park hub, played on hardware.

Not yet verified on this build, and not claimed:

- A full race, from start to finish.
- Save and load on the Switch build.

## Files

| File | Size | SHA-256 |
| --- | --- | --- |
| `cttr-nx.nro` | <FILL IN: size in bytes> | <FILL IN: SHA-256 of the final release candidate> |
| `config.txt` | 30 bytes (PS2_SCALE=1, PS2_NO_LOG_COPY=1) | |
| `README.md` | | |
| Shader files (`.dksh`) | <FILL IN: count and total size> | |

Credits: PC port by NyxBorn (Miguel0827); engine ps2-native-recomp by exoteric33, built on ps2-web-recomp by Samir Nuri (MIT). Crash Tag Team Racing (c) Activision / Radical Entertainment. Unofficial fan project, not affiliated with or endorsed by them.
