#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare candidate compilers with .#gamecode and optionally .#gamecode-jshexen2.

Pass the share/hexenwail directory, then the single-player and HW compiler
paths. Use the same path twice to evaluate a single replacement. Exit 1 on
byte differences, even if hw_freeze normalizes them away. Never update pins.
For the variant, pass --jshexen2 with the pinned source root and installed
variant package root. It uses the single-player compiler without -oi or -on.
"""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
from tempfile import TemporaryDirectory

from hw_freeze import Image, compare

ROOT = Path(__file__).resolve().parents[1]


def compile_image(command, cwd):
    result = subprocess.run(command, cwd=cwd, stdout=subprocess.PIPE)
    if result.returncode:
        raise SystemExit(f'{command[0]} failed in {cwd}:\n{result.stdout.decode(errors="replace")}')


def check(reference, candidate, label=None):
    label = label or f'{reference.parent.name}/{reference.name}'
    if reference.read_bytes() == candidate.read_bytes():
        print(f'{label}: identical')
        return True
    before, after = Image(str(reference)), Image(str(candidate))
    old, _ = before.records()
    new, _ = after.records()
    changes = compare(old, new)
    print(f'{label}: bytes differ, '
          f'{len(changes)} normalized records differ')
    if before.ops == after.ops:
        print('  identical opcode sequence; operands and layout may differ')
    for key, _, _ in changes[:3]:
        print(f'  {key}')
    return False


def check_variant(compiler, source, package, tmp):
    # Progs.src writes ../portals/progs.dat. Keep the directory name and
    # supply the exact spelling of each source on case-sensitive hosts.
    work = Path(tmp) / 'variant' / 'portals'
    work.mkdir(parents=True)
    portals = source / 'portals'
    names = {p.name.lower(): p for p in portals.iterdir() if p.is_file()}
    manifest = (portals / 'Progs.src').read_bytes()
    (work / 'Progs.src').write_bytes(manifest)
    for token in re.findall(rb'^[A-Za-z0-9_]+\.hc', manifest, re.MULTILINE):
        name = token.decode('ascii')
        original = portals / name
        shutil.copyfile(original if original.exists() else names[name.lower()], work / name)
    compile_image([compiler.resolve(), '-name', 'Progs.src'], work)
    ref = package / 'share/hexenwail/variants/jshexen2/portals/progs.dat'
    return check(ref, work / 'progs.dat', 'jshexen2/portals/progs.dat')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('release', type=Path)
    parser.add_argument('single_player', type=Path)
    parser.add_argument('hexenworld', type=Path)
    parser.add_argument('--jshexen2', nargs=2, type=Path, metavar=('SOURCE', 'PACKAGE'))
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
        if args.jshexen2:
            passed &= check_variant(args.single_player, *args.jshexen2, tmp)
    return 0 if passed else 1


if __name__ == '__main__':
    raise SystemExit(main())
