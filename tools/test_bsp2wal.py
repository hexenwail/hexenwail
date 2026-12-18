#!/usr/bin/env python3
"""Check BSP texture boundaries and both export formats: test_bsp2wal.py BSP2WAL."""

from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def bsp(lump, version=29):
    header = bytearray(4 + 15 * 8)
    struct.pack_into('<I', header, 0, version)
    struct.pack_into('<ii', header, 4 + 2 * 8, len(header), len(lump))
    return header + lump


def texture(name, levels, padding=0):
    data = bytearray(40)
    offsets = []
    for level in levels:
        data.extend(b'!' * padding)
        offsets.append(len(data))
        data.extend(level)
    struct.pack_into('<16s6I', data, 0, name, 16, 16, *offsets)
    return data


def check(tool, root, miponly):
    # The truncated mip would fit if the following texture's header counted.
    levels = [bytes([i + 1]) * (256 >> (2 * i)) for i in range(4)]
    records = [struct.pack('<16s6I', b'external', 16, 16, 0, 0, 0, 0),
               texture(b'short', levels)[:-4], texture(b'*pool', levels, 4),
               texture(b'abcdefghijklmnop', levels), b'short header']
    lump = bytearray(4 + 8 * 4)
    offsets = []
    for record in records:
        offsets.append(len(lump))
        lump.extend(record)
    a, b, c, d, e = offsets
    struct.pack_into('<9i', lump, 0, 8, c, -1, e, b, a, d, c, len(lump) + 4)
    root.mkdir()
    (root / 'mixed.bsp').write_bytes(bsp(lump))
    (root / 'empty.bsp').write_bytes(bsp(b'', int.from_bytes(b'BSP2', 'little')))
    args = ['-miponly'] if miponly else []
    result = subprocess.run([tool, *args, 'mixed.bsp', 'empty.bsp'], cwd=root,
                            capture_output=True, text=True, check=True)
    directory = root / 'textures'
    suffix = '.mip' if miponly else '.wal'
    names = {'_pool': b'*pool', 'abcdefghijklmnop': b'abcdefghijklmnop'}
    assert {f.name for f in directory.iterdir()} == {n + suffix for n in names}, result
    assert 'external' in result.stdout + result.stderr, result
    for stem, name in names.items():
        raw = (directory / (stem + suffix)).read_bytes()
        if miponly:
            assert raw == texture(name, levels)
        else:
            assert raw[:64] == struct.pack('<4sI32s6I', b'HWAL', 1, name, 16, 16,
                                           64, 320, 384, 400)
            assert raw[64:] == b''.join(levels)


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    tool = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as work:
        root = Path(work)
        check(tool, root / 'wal', False)
        check(tool, root / 'mip', True)
        for data in (bsp(b'')[:4], bsp(b'1234')[:-1], bsp(struct.pack('<i', 2))):
            (root / 'bad.bsp').write_bytes(data)
            r = subprocess.run([tool, 'bad.bsp'], cwd=root, capture_output=True)
            assert r.returncode > 0 and not (root / 'textures').exists(), r
    print('PASS: embedded textures, external references, truncated entries, MIP and HWAL')
