#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare candidate compilers with all five installed .#gamecode images.

Pass the share/hexenwail directory, then the single-player and HW compiler
paths. Use the same path twice to evaluate a single replacement. Exit 1 on
byte differences, even if hw_freeze normalizes them away. Never update pins.
"""
import argparse
from pathlib import Path
import shutil
import subprocess
from tempfile import TemporaryDirectory

from hw_freeze import Image, compare

ROOT = Path(__file__).resolve().parents[1]


def compile_image(command, cwd):
    result = subprocess.run(command, cwd=cwd, stdout=subprocess.PIPE)
    if result.returncode:
        raise SystemExit(f'{command[0]} failed in {cwd}:\n{result.stdout.decode(errors="replace")}')


def check(reference, candidate):
    if reference.read_bytes() == candidate.read_bytes():
        print(f'{reference.parent.name}/{reference.name}: identical')
        return True
    old, _ = Image(str(reference)).records()
    new, _ = Image(str(candidate)).records()
    changes = compare(old, new)
    print(f'{reference.parent.name}/{reference.name}: bytes differ, '
          f'{len(changes)} normalized records differ')
    for key, _, _ in changes[:3]:
        print(f'  {key}')
    return False


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('release', type=Path)
    parser.add_argument('single_player', type=Path)
    parser.add_argument('hexenworld', type=Path)
    args = parser.parse_args()
    passed = True
    with TemporaryDirectory() as tmp:
        # Mirror flake.nix gamecode.buildPhase. -src changes the single-player
        # string table, and only Portals enables -oi and -on for those images.
        for tree in ('h2', 'portals', 'hw', 'siege'):
            rel = Path('gamecode/hc') / tree
            work = Path(tmp) / rel
            shutil.copytree(ROOT / rel, work, ignore=shutil.ignore_patterns('*.dat'))
            if tree in ('hw', 'siege'):
                compile_image([args.hexenworld.resolve(), '-src', rel, '-os', '-oi', '-on'], tmp)
                passed &= check(args.release / tree / 'hwprogs.dat', work / 'hwprogs.dat')
            else:
                dest = args.release / ('data1' if tree == 'h2' else tree)
                if tree == 'h2':
                    images = [('progs.dat', []), ('progs2.dat', ['-name', 'progs2.src'])]
                else:
                    images = [('progs.dat', ['-oi', '-on'])]
                for image, flags in images:
                    (work / image).unlink(missing_ok=True)
                    compile_image([args.single_player.resolve(), '-quiet', *flags], work)
                    passed &= check(dest / image, work / image)
    return 0 if passed else 1


if __name__ == '__main__':
    raise SystemExit(main())
