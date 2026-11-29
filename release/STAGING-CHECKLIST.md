# cttr-nx release staging checklist

Run every step, in order, for every release. Source: RELEASE-STANDARD-AUDIT.md
(ship checklist items 3-5) and the SPM verify-release-staging discipline.
A failed step stops the release; fix the staging, not the checklist.

## The one rule that matters most

Never zip from a build output folder. `build-switch-deko/stage/` is a test
bench (40 shader files and no config.txt, as of Nov 17, 2026), and
`build-switch-full3/` is a link directory. A release is assembled fresh,
file by file, from the lists below, and the assembled set is diffed
against this document before zipping.

## Expected set - CPU build (release 1 candidate)

Folder `switch/cttr-ps2/` in the zip contains exactly:

- `cttr-nx.nro`
- `config.txt`
- `prompts.bin` (from `assets/prompts/`; Switch button prompts, Kenney art, CC0)
- `README.md` (from this `release/` folder)

Nothing else. No `shaders/` folder at all.

`config.txt` is exactly 2 lines, 30 bytes:

```
PS2_SCALE=1
PS2_NO_LOG_COPY=1
```

## Expected set - combined build (contains the deko GPU renderer)

Same folder, exactly:

- `cttr-nx.nro`
- `config.txt`
- `prompts.bin`
- `README.md`
- `shaders/` with exactly these 10 production files:
  - `copy_read.dksh`
  - `copy_write.dksh`
  - `decode.dksh`
  - `display.dksh`
  - `load_clut.dksh`
  - `raster.dksh`
  - `raster_mip.dksh`
  - `resolve.dksh`
  - `snapshot.dksh`
  - `upload.dksh`

`config.txt` gains a third line until D2 passes its gates (store
corruption cured + first-frame/parity gates green):

```
PS2_GS=off
```

A combined build must never ship with `PS2_GS` unset: unset means the
GPU backend is tried first, and current D2 init succeeds and then
faults on real traffic.

## Never in a release stage

Any diagnostic shader. As of Nov 17, 2026 the test-bench stage carries
these 30 non-production files; none of them may appear in a release:

`copy_write_patched.dksh`, `copy_write_plain.dksh`,
`copy_write_xor.dksh`, `copywrite_expand.dksh`,
`copywrite_gather.dksh`, `copywrite_gs.dksh`, `echo.dksh`,
`echo1.dksh`, `echo_edge.dksh`, `echoas.dksh`, `echoav.dksh`,
`echop.dksh`, `echov.dksh`, `snapshot_atomic.dksh`,
`texel_fetch.dksh`, `texel_locate.dksh`, `texel_store.dksh`,
`upload_control.dksh`, `upload_expand.dksh`, `upload_flat.dksh`,
`upload_gather.dksh`, `upload_gs.dksh`, `upload_patched.dksh`,
`upload_plain.dksh`, `upload_scatter.dksh`, `upload_vaddr.dksh`,
`upload_vfresh.dksh`, `upload_vsplit.dksh`, `upload_wild.dksh`,
`upload_xor.dksh`.

Also never: log files (`stderr.log` and friends), `UserData/` content,
saves, memory card files, or anything from a `games/` folder. The
release contains code and documents only, no game data.

## Procedure

`release/package.sh` does steps 4, 5, 7 and 8 for you: it assembles the
stage from the repository (only the NRO comes from the build), checks it
against a fixed list, checks the NRO's author and version strings, adds
`cacert.pem` for the in-app updater, and writes
`dist/cttr-nx-<version>.zip` plus its `.sha256`. The version lives in the
`VERSION` file at the repo root; `deko-build.sh` stamps it into the NACP
and the updater. Tag the GitHub release `v<version>` and attach the zip
as it is: the updater looks for an asset named `cttr-nx-*.zip` and
verifies it against the size and SHA-256 GitHub reports. The zip also
carries `cacert.pem` and `licenses/` on top of the sets below.

1. Decide the renderer for this release (audit item 1): CPU build, or a
   combined build once D2 has passed. Everything below follows that
   choice.
2. Stamp the version BEFORE building: the NACP version in the link
   script (`full-link3.sh` / `deko-build.sh`) must equal the version in
   RELEASE-NOTES.md. The version number is Brandon's call (the audit
   recommends v0.1.0 for the first public release; both scripts still
   say 1.0.0). Combined builds: link the release libdeko3d, not the
   debug library (libdeko3dd).
3. Build, then verify the finished NRO's strings show the author
   exactly: `strings cttr-nx.nro | grep 'Nyxborn and Elad'` must hit.
   (full-link3.sh's post-build check greps for this as of Nov 17, 2026;
   deko-build.sh's check greps only `nd Elad`, so run the full-string
   grep by hand for deko builds.)
4. Create a fresh, empty release stage folder. Copy in only the
   expected set for the build type, plus the `config.txt` written to
   the exact contents above.
5. List the stage recursively (`find`) and diff it against the expected
   list in this document. Any extra or missing file stops the release.
6. Confirm no diagnostic knob is active in the shipping binary's
   default path (PS2_RASTER_SKIP and friends default unset/off; the
   shipped config.txt from step 4 is the whole config surface).
7. Delete any previous release zip first, then zip the fresh stage.
   (`zip -r` over an existing archive never removes entries that were
   deleted from disk.)
8. Print the final NRO's SHA-256 into RELEASE-NOTES.md (Files section)
   and confirm the byte size there matches the staged NRO.
9. Verification boot of the exact staged candidate before publishing:
   stock clocks, legal screen, title, into a race, Switch save and
   load proven on this build. (Audit item 2; until this has been run,
   the notes' Tested section keeps its honesty line.)
10. Brandon publishes the release himself (standing GitHub boundary:
    no connector writes to his repos; he gets the zip, the README and
    the notes text).
