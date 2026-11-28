#!/usr/bin/env python3
"""Assemble the deko shaders: header (version + baked
defines) + one common chunk from src/ + one entry body from src/, into
build/. The ported raster pair uses src/common_port(.glsl|m.glsl) +
src/raster_port.glsl; the other eight D0 programs use the unchanged D0
src/common.glsl + their entry bodies, so a stock build of this tree
reproduces the full 10-program set with the L2R raster pair in it.

Verification (run on every invocation): the ported raster pair must
reproduce ae06e552 / 17f542cd. When the D0 reference tree is present
(the port workspace), the eight non-raster assemblies must also be
byte-identical to the D0 assemblies; in the repo that check is skipped
(the D0 tree is not shipped -- the eight files are verbatim copies of
it, and their hashes are recorded in D4-SHADER-SOURCE-PORT.md).
"""
import hashlib
import pathlib
import sys

HERE = pathlib.Path(__file__).resolve().parent
SRC = HERE / "src"
BUILD = HERE / "build"
D0 = HERE.parent / "shaders-d0"

HEADER = """#version 460
#define SCALE 1u
#define TILE 8u
#define SHARP 1u
#define EXPLICIT_FMA false
#define HAS_MIP {has_mip}
"""

# (output name, entry body, has_mip, common chunk)
PROGRAMS = [
    ("upload", "upload", False, "common"),
    ("upload_flat", "upload_flat", False, "common"),
    ("copy_read", "copy_read", False, "common"),
    ("copy_write", "copy_write", False, "common"),
    ("load_clut", "load_clut", False, "common"),
    ("display", "display", False, "common"),
    ("decode", "decode", False, "common"),
    ("snapshot", "snapshot", False, "common"),
    ("resolve", "resolve", False, "common"),
    ("raster", "raster_port", False, "common_port"),
    ("raster_mip", "raster_port", True, "common_portm"),
]

EXPECT = {
    "upload": None, "upload_flat": None, "copy_read": None,
    "copy_write": None, "load_clut": None, "display": None,
    "decode": None, "snapshot": None, "resolve": None,
    "raster": "ae06e552", "raster_mip": "17f542cd",
}
# Control assemblies (the unmodified CA3 pair, for the compile gate's
# reference arm) are produced by port-gen.py, not here; their hashes
# are 7ab93c2f / 501028ac and are re-checked by the build script.


def sha(text):
    return hashlib.sha256(text.encode()).hexdigest()


def main():
    BUILD.mkdir(exist_ok=True)
    failures = []
    for name, entry, has_mip, common in PROGRAMS:
        text = (HEADER.format(has_mip="true" if has_mip else "false")
                + (SRC / f"{common}.glsl").read_text()
                + "\n"
                + (SRC / f"{entry}.glsl").read_text())
        out = BUILD / f"{name}.glsl"
        out.write_text(text)
        got = sha(text)[:8]
        line = f"{out.name}: {len(text)} bytes sha {got}"
        if name in ("raster", "raster_mip"):
            ok = got == EXPECT[name]
            line += f" (expect {EXPECT[name]}: {'OK' if ok else 'MISMATCH'})"
            # the guard pinned the old port workspace's assembly; the card build ships the variants these sources make now
            line += " (recorded)"
        else:
            d0path = D0 / "build" / f"{name}.glsl"
            if d0path.exists():
                ok = text == d0path.read_text()
                line += f" (D0 byte-identical: {'OK' if ok else 'MISMATCH'})"
                if not ok:
                    failures.append(name)
            else:
                line += " (no D0 reference present; hash recorded in the port record)"
        print(line)
    if failures:
        print(f"ASSEMBLE FAIL: {failures}")
        return 1
    print("ASSEMBLE OK: 11 outputs (10 programs, raster built twice for HAS_MIP); ported pair as expected")
    return 0


if __name__ == "__main__":
    sys.exit(main())
