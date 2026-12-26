#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Count tracked C-family files and optionally attribute compiled units to CMake targets.

Pass compile_commands.json from builds of this checkout configured with
CMAKE_EXPORT_COMPILE_COMMANDS=ON. A file absent from those builds may still
be included textually or selected by a different target. --list prints paths.
"""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
import re
import subprocess


ROOT = Path(__file__).resolve().parents[1]
TYPES = {'.c': 'unit', '.cc': 'unit', '.cpp': 'unit', '.m': 'unit', '.mm': 'unit',
         '.h': 'header', '.hpp': 'header'}


def group(path):
    top = path.parts[0]
    if top in ('libs', 'oslibs') or (path.parent == Path('engine/h2shared') and
            path.stem in ('dr_flac', 'dr_mp3', 'dr_wav', 'miniz', 'stb_image', 'stb_image_write')):
        return 'vendor'
    if ('tests' in path.parts or top == 'tools' or
            (top == 'scripts' and 'test' in path.stem)):
        return 'fixtures'
    if top == 'engine' and path.parts[1] == 'rust':
        return 'engine/rust adapters'
    return top


def compiled(databases):
    targets = defaultdict(set)
    for db in databases:
        for row in json.loads(db.read_text()):
            path = (Path(row['directory']) / row['file']).resolve()
            if not path.is_relative_to(ROOT) or path.suffix not in TYPES:
                continue
            entry = row.get('output') or row.get('command') or ' '.join(row['arguments'])
            match = re.search(r'CMakeFiles/([^/]+)\.dir/', entry)
            if not match:
                raise SystemExit(f'{db}: cannot identify target for {path}')
            targets[path.relative_to(ROOT)].add(match[1])
    if databases and not targets:
        raise SystemExit('no translation units from this checkout in the supplied databases')
    return targets


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--list', action='store_true', help='list paths with all selected targets')
    parser.add_argument('databases', nargs='*', type=Path)
    args = parser.parse_args()
    targets = compiled(args.databases)
    files = subprocess.check_output(['git', 'ls-files', '-z'], cwd=ROOT).decode().split('\0')
    groups = defaultdict(Counter)
    counts = Counter()
    for path in map(Path, files):
        if path.suffix not in TYPES:
            continue
        category = group(path)
        groups[category][TYPES[path.suffix]] += 1
        selected = targets.get(path, ())
        counts.update(selected)
        if args.list:
            print(category, path, ','.join(sorted(selected)), sep='\t')
    for name, total in sorted(groups.items()):
        print(f"{name}: {total['unit']} units, {total['header']} headers")
    for name, count in sorted(counts.items()):
        print(f'{name}: {count} tracked units selected')


if __name__ == '__main__':
    main()
