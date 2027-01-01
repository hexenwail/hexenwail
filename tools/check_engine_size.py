#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check an engine executable against its release size baseline."""
import argparse
from pathlib import Path


# Use the actual stripped binaries, not launchers, game data, symbols or DLLs.
# Servers: #1741. Win64: #1789 (Rust std and Symphonia).
# Linux: #1973 after linker section GC. Retaining the larger pre-GC
# baseline would let all the discarded code creep back past the 5% gate.
BASELINES = {
    # CI measured this after the #185/#200/#1304 renderer features (PR #3941).
    'nixos': ('bin/hexenwail', 8736632),
    # CI measured this after the shared area-walker refactor (HEAD at the time).
    'gles': ('bin/hexenwail', 6208432),
    'h2ded': ('bin/h2ded', 1462784),
    'hwsv': ('bin/hwsv', 1289424),
    'win64': ('bin/hexenwail.exe', 17007081),
    'h2ded-win64': ('bin/h2ded.exe', 1430085),
    # Pages PWA measured this after the Phase 11 CSQC driver stack (#1975).
    'wasm': ('hexenwail.wasm', 3893711),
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
