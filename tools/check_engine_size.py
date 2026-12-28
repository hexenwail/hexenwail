#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check stripped release binaries against their reviewed per-target baselines."""
import argparse
from pathlib import Path


# Use the actual stripped binaries, not launchers, game data, symbols or DLLs.
# Keep #1741 for dedicated servers. Clients moved to the #1789 release
# builds when audio began linking Rust std and Symphonia into the executable
# (WASM: CI emsdk, not nixpkgs). Keep the same 5% gate for subsequent growth.
BASELINES = {
    'nixos': ('bin/hexenwail', 9900904),
    'gles': ('bin/hexenwail', 7521464),
    'h2ded': ('bin/h2ded', 1462784),
    'hwsv': ('bin/hwsv', 1289424),
    'win64': ('bin/hexenwail.exe', 17007081),
    'h2ded-win64': ('bin/h2ded.exe', 1430085),
    'wasm': ('hexenwail.wasm', 3862419),
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('target', choices=BASELINES)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    name, baseline = BASELINES[args.target]
    binary = args.output / name
    with binary.open('rb') as f:
        magic = b'MZ' if name.endswith('.exe') else b'\0asm' if name.endswith('.wasm') else b'\x7fELF'
        if f.read(len(magic)) != magic:
            parser.error(f'{binary} is not the expected executable (wrapper?)')
    actual = binary.stat().st_size
    limit = baseline * 105 // 100
    print(f'{args.target}: {actual} bytes ({actual / baseline - 1:+.2%}), limit {limit}')
    if actual > limit:
        raise SystemExit(f'{binary} exceeds the release budget by {actual - limit} bytes')


if __name__ == '__main__':
    main()
