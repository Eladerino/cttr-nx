# deko3d for the Switch build

`scripts/build-deko3d.sh` builds `build-deko3d/lib/libdeko3d.a`, which `deko-build.sh` links in place of devkitPro's
`libdeko3dd.a`:

- the source is devkitPro's deko3d 0.5.0 (https://github.com/devkitPro/deko3d, tag `v0.5.0`, zlib licence: `LICENSE`), the same
  version as devkitPro's prebuilt library; the script fetches it and checks a sha256 of its files;
- `fixes.patch` holds two local fixes, neither of them upstream (devkitPro's `libdeko3d.a` 0.5.0 has neither);
- it is the release variant (`-DNDEBUG`, no per-call checks) built with `-mtp=soft`, so nothing in it reads the thread pointer
  register directly, like the rest of the NRO;
- `generated/` holds the headers upstream's Makefile writes with devkitPro's dekotools (https://github.com/devkitPro/dekotools)
  from `source/maxwell/*.def` and `*.mme`; devkitA64 does not ship dekotools.

The fixes:

1. **Control memory chunks lost on clear** (`source/dk_cmdbuf.cpp`, `CmdBuf::clear`). A command buffer's control memory comes in
   1 KiB chunks kept in a used list, newest first. `clear()` linked only the newest chunk to the free list and overwrote its link
   to the older ones, so every clear after a recording that needed more than one chunk leaked the rest.
2. **Separate alpha destination blend factor** (`source/maxwell/gpu_3d_state.cpp`, `dkCmdBufBindBlendStates`). Upstream writes
   the color destination factor into the alpha destination field, so a blend state with its own alpha factors blended alpha with
   the color's destination factor.
