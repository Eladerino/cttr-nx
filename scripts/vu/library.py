#!/usr/bin/env python3
"""Puts folders of recorded vector programs together and makes the game library's vector part from all of them.

    python3 scripts/vu/library.py <vurecomp> <generated folder> --vu1 <folder> [<folder> ...] --vu0 <folder> [<folder> ...] [--log stderr.log ...]

A program the library lacks runs in the interpreter, which is many times slower. Which programs a game uses depends on the place,
so a library made from the menus alone is slow in the open. The runner records what it lacks while the game is played (on Android
always, into games/<name>/vu1 and vu0 of the app's folder; elsewhere when those folders are there), and this takes any number of
such folders: the PC's, the phone's, the Switch's. (INFO > Share recordings on a phone hands them out as a zip
of these two folders, no cable needed.) Files that are not recordings are left out and named.

With --log, the "[timer]   not in the game library" lines of a log are held against what the folders hold: every program named there
has to be covered, or the next run is slow in the same place.

Recordings, the generated folder and logs come from your own disc. They never go into the repository."""
import argparse
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

NAME = re.compile(r'^([0-9A-Fa-f]{16})_([0-9A-Fa-f]{4})\.bin$')
LOGGED = re.compile(r'\b([0-9A-F]{16}_[0-9A-F]{4}) [\d.]+ times')
SIZE = {1: 16384, 0: 4096}


def gather(folders, unit, out):
    """Copies every recording of the folders into `out` once; returns what each folder brought."""
    seen, rows = {}, []
    for folder in folders:
        folder = pathlib.Path(folder)
        if not folder.is_dir():
            sys.exit(f'no such folder: {folder}')
        new = found = bad = 0
        for f in sorted(folder.iterdir()):
            m = NAME.match(f.name)
            if not f.is_file() or f.suffix != '.bin':
                continue
            if not m or f.stat().st_size != SIZE[unit]:
                print(f'  left out, not a VU{unit} recording: {f.name} ({f.stat().st_size} bytes)')
                bad += 1
                continue
            found += 1
            name = f'{m[1].upper()}_{m[2].upper()}'
            if name not in seen:
                seen[name] = f
                shutil.copyfile(f, out / f'{name}.bin')
                new += 1
        rows.append((folder, found, new, bad))
    return seen, rows


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('vurecomp')
    ap.add_argument('generated')
    ap.add_argument('--vu1', nargs='+', required=True, metavar='FOLDER')
    ap.add_argument('--vu0', nargs='+', required=True, metavar='FOLDER')
    ap.add_argument('--log', nargs='*', default=[], metavar='LOG')
    a = ap.parse_args()
    generated = pathlib.Path(a.generated)
    if not generated.is_dir():
        sys.exit(f'no such folder: {generated}')
    with tempfile.TemporaryDirectory(prefix='vu-library-') as tmp:
        tmp = pathlib.Path(tmp)
        names = {}
        for unit, folders in ((1, a.vu1), (0, a.vu0)):
            (tmp / f'vu{unit}').mkdir()
            names[unit], rows = gather(folders, unit, tmp / f'vu{unit}')
            for folder, found, new, bad in rows:
                print(f'VU{unit}: {found} recordings in {folder}, {new} of them new')
            print(f'VU{unit}: {len(names[unit])} different programs')
        if not names[1]:
            sys.exit('no VU1 recordings: nothing was changed')
        r = subprocess.run([a.vurecomp, str(tmp / 'vu1'), str(generated), '--vu0-dir', str(tmp / 'vu0')], capture_output=True, text=True)
        print(r.stdout + r.stderr, end='')
        if r.returncode:
            return r.returncode
    table = (generated / 'vu1_table.cpp').read_text()
    made = {m.upper() for m in re.findall(r'\{0x([0-9A-Fa-f]{16})ull', table)}
    left = sorted(n for n in names[1] if n[:16] not in made)
    print(f'{len(made)} programs in the library; {len(names[1]) - len(left)} of the {len(names[1])} VU1 recordings are in it')
    for n in left:
        print(f'  still interpreted: {n}')
    logged = set()
    for log in a.log:
        logged |= set(LOGGED.findall(pathlib.Path(log).read_text(encoding='utf8', errors='replace')))
    if a.log:
        missing = sorted(n for n in logged if n[:16] not in made)
        print(f'logs: {len(logged)} programs named as not in the library, {len(logged) - len(missing)} of them in it now')
        for n in missing:
            print(f'  still not in it: {n}')
        if missing:
            return 2
    return 0


if __name__ == '__main__':
    sys.exit(main())
