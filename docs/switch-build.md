# Switch build (deko3d card path)

`deko-build.sh` builds the Switch NRO on top of a full CMake build. It recompiles the translation units this port
changes, swaps them into a copy of the Release runtime archive and the host objects, links
`build-switch-deko/cttr-nx.nro` and stages a ready SD-card folder in `build-switch-deko/stage/switch/cttr-ps2/`:

```
cttr-nx.nro
config.txt      (release/config.txt)
prompts.bin     (assets/prompts/prompts.bin: the Switch button prompts)
shaders/        (13 DKSH files: the card path and the raster set)
```

```
LLVM_MINGW_ROOT=<llvm-mingw root> ./deko-build.sh
```

Inputs from the full build (override with `REL_LIB`, `HOST_OBJ`, `GAME_LIB`): `build-switch-rel/libps2runtime.a`,
`build-switch-host/obj/`, and `build-switch-game/libps2game.a`, the game library recompiled from your own disc. Nothing of
the game is in this repository.

It also links the release deko3d library from `scripts/build-deko3d.sh` (`build-deko3d/lib/libdeko3d.a`, override with
`DEKO3D_LIB`): deko3d 0.5.0 with two local fixes, built with `-mtp=soft` (`switch/deko3d/README.md`).

## What it compiles

- **Renderer**: `gs.cpp`, `gpu.cpp`, `tiles.cpp`, `hwstat.cpp` and the card path `hwdraw_deko.cpp` (draws on the GPU with
  deko3d; `HWSRC=gpu_hw_stubs` builds without it).
- **VU thread and data path**: `system.cpp`, `queue.cpp`, `gif.cpp`, `vu_micro.cpp` (compiled VU0 microprograms when the game
  library has them, local VU1 dispatch), `vif.cpp` (fast masked unpack), `disc.cpp` (the button prompt swap), `os.cpp`,
  `iop/sio2.cpp`.
- **Host**: the quick menu, window, keys and cheats; `switch_entry.cpp` (config bridges, clock hold) and the crash report.

## config.txt

`release/config.txt` is the shipping set: `PS2_SCALE=1`, `PS2_NO_LOG_COPY=1`, `PS2_DEKO_PRESENT=1` (present through deko3d's
swapchain), `PS2_GPU_HW=1` (the card path), `PS2_GPU_HW_SWITCH_MIN=0`, `PS2_GPU_HW_Z32=1`, `PS2_GPU_HW_DEC=0`.

## Texture upload switches

Image transfers (the game's texture uploads) are about a third of the window thread's walk in the heavy scenes. These switches go
in `config.txt`, are off by default, and are meant to be tried one at a time against a boot without them:

- `PS2_GPU_IMAGE_STATS=1` logs an `[image-stats]` line every 300 presents: transfers, uploads and their sizes, 8-byte (HWREG)
  writes, content cache hits, misses and inserts, forced submits, pixels through the palette record's per-pixel loop, and the
  cache guard's full GPU waits. Counters only, nothing changes.
- `PS2_GPU_IMAGE_COALESCE=<bytes>` (16384 is a good start) gathers upload chunks smaller than that into one upload, the way the
  24-bit formats are already deferred. Same bytes, same order, fewer uploads.
- `PS2_GPU_HW_PAL_FAST=1` works out the palette record's addresses a row at a time instead of dividing for every pixel. `=2` does
  that and also checks every address against the old way, logging `[pal-fast]` lines with any mismatch.
- `PS2_GPU_SEEN_TABLE=1` keeps the content cache's "seen once" record in a fixed table instead of a hash map that allocates per
  new texture and is cleared all at once when it fills.

## Shaders

`runtime/src/gs/gpu/card_shaders/` holds the sources (`card/` the hardware-draw pipeline, `na/`, `lite/`, `tc/` the raster
variants) and `prebuilt/`, the 13 DKSH files the build stages by default (`SHA256SUMS` lists them).
`CARD_SHADERS=source ./deko-build.sh` builds them from source instead (`build-all.sh`, uam 1.1.0). The nine card shaders and
`raster` / `raster_mip` rebuild byte-identical; `raster_lite` and `raster_tc` were compiled from earlier states of the `lite`
and `tc` sources, so the prebuilt files stay the reference for those two until their sources are pinned again.

## Build options

With `switch-toolchain.cmake` two CMake options are on by default:

- `PS2_NO_STORE_WATCH` compiles out the `PS2_WATCH` store watch (`ps2/memory.hpp`): `g_watch_on` becomes a constant false and the
  check in every guest store folds away. `deko-build.sh` compiles its runtime units with the same define, so the Release runtime
  archive and the game library must be built with the option on as well.
- `PS2_GAME_DIRECT_FLAGS` compiles the game library with `-mllvm -disable-constant-hoisting -fdirect-access-external-data`.

## Profile-guided game library

Optional, in two steps, with a profile made from your own game (it never goes into the repository):

1. Build the game library with the CMake option `PS2_PGO_GENERATE=ON`, the profile library with `scripts/build-profile-rt.sh`
   (compiler-rt's profile sources of the same LLVM release as the clang in use, fetched and checked by sha256), and the NRO with
   `PS2_PGO_GEN=1 ./deko-build.sh`. It links `host/pgo_dump.cpp`, which writes the counters to
   `sdmc:/switch/cttr-ps2/pgo-<n>.profraw` every 60 seconds (the newest file holds the whole run).
2. Play the parts of the game to optimise, then `llvm-profdata merge -o game.profdata pgo-<n>.profraw` and build the game library
   again with `PS2_PGO_USE=<path to game.profdata>` and the normal `./deko-build.sh`.

## The game library's VU code

The game library is generated from your disc and is never committed, but the steps are:

1. Record the VU1 and VU0 microprograms the game runs (`PS2_VU_RECORD` / `PS2_VU0_RECORD` on a play session).
2. `vurecomp <vu1 recordings> <out> --vu0-dir <vu0 recordings>` (`recomp/vurecomp_gen.cpp`) turns them into C++.
3. `python3 scripts/vu/localdisp.py <out> <out-ld>` lets generated VU1 code jump to its own labels directly instead of going
   back through the interpreter.
4. Compile the result into the game library with `runtime/include/ps2/vu_ops.hpp` (its AArch64 path sets FPCR.FZ for the VU's
   denormals-are-zero behaviour).

### Regenerating the resting VU1 table

The resting game library's VU1 table was not made by the generator line in `recomp/`. It is reproduced only by a
pinned generator build and a fixed compile recipe, recorded here because the inputs and outputs are game-derived
and never enter this repository:

1. Take the recorded VU1 microprogram images of the resting capture set (recorded with `PS2_VU_RECORD`).
2. Run the pinned generator `vurecomp-v13` (sha256 `d26575c405730218768fe18f6f55d452ad031245120b69d39ce1d75497c57845`)
   over the recordings and keep its plain output: 11 `vu1_*.cpp` sources and a `vu1_table.cpp` of 167 programs.
   Do not run the localdisp pass of step 3 above on it. With the compile recipe of step 3, the pinned build
   reproduces the previous resting objects 11 of 11 byte-identical; the current `recomp/vurecomp_gen.cpp` line,
   the v14 build, and any localdisp variant manage 1 of 11 or fewer, so none of them can regenerate the resting
   table.
3. Compile the generated sources with clang 23.1.5 (the llvm-mingw build used for the game library):
   `--target=aarch64-none-elf`, the devkitA64 sysroot, `-O3 -std=gnu++20 -fPIE -DPS2_NO_LIVE=1 -DPS2_CONFIG_FILE=1`,
   and an include overlay ahead of `runtime/include` whose copy of `ps2/vu_ops.hpp` carries the `PS2_VU_DAZ` gate
   (the vudaz overlay). This produces 12 objects: the 11 program objects and the table object.
4. Swap them into the profile-guided game library: delete its 11 `rvu1` members and add the 12 regenerated
   objects. Every other member stays byte-identical and in the same order, and the swapped library's table
   still holds 167 programs.
