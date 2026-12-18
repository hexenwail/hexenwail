#!/usr/bin/env python3
"""Check standalone picture and console font conversion (#1011): test_lmp2pcx.py LMP2PCX."""

from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def picture(width, height, pixels=b''):
    return struct.pack('<ii', width, height) + pixels


def convert(tool, root, good, bad=()):
    result = subprocess.run([tool, '-lmp'], cwd=root, capture_output=True, text=True)
    log = result.stdout + result.stderr
    assert result.returncode == 0, log
    for name in bad:
        assert f'Skipping "{name}.lmp"' in log, log
    out = root / 'outfiles'
    expected = {f'{name}.{ext}' for name in good for ext in ('pcx', 'tga')}
    assert {p.name for p in out.iterdir()} == expected, log
    return out


def images(out, name, width, height):
    pcx = (out / f'{name}.pcx').read_bytes()
    tga = (out / f'{name}.tga').read_bytes()
    assert struct.unpack_from('<4H', pcx, 4) == (0, 0, width - 1, height - 1)
    assert struct.unpack_from('<2H', tga, 12) == (width, height)
    assert pcx[-769] == 12
    return pcx, tga


def check(tool):
    font = bytes(range(128)) * 256
    with tempfile.TemporaryDirectory() as work:
        root = Path(work)
        (root / 'first.lmp').write_bytes(picture(2, 1, b'\x02\x03'))
        bad = {
            'empty': b'',
            'short': picture(1, 1)[:7],
            'truncated': picture(3, 2, b'abcde'),
            'zero': picture(1, 0),
            'negative': picture(-1, 1),
            'other': b'not a picture',
            'oversize': picture(65536, 65536),
            'conchars': font[:-1],
        }
        for name, data in bad.items():
            (root / f'{name}.lmp').write_bytes(data)
        # Every row needs both a PCX escape and an alignment byte.
        (root / 'last.lmp').write_bytes(picture(1, 128, b'\xc0' * 128))
        out = convert(tool, root, ('first', 'last'), bad)
        pcx, tga = images(out, 'first', 2, 1)
        assert pcx[128:-769] == b'\x02\x03'
        assert tga[18:] == b'\x01\x08\x08\x08\x10\x10\x10'
        pcx, _ = images(out, 'last', 1, 128)
        assert pcx[128:-769] == b'\xc1\xc0\x00' * 128

    with tempfile.TemporaryDirectory() as work:
        root = Path(work)
        # Even a palette that looks like a small picture is not converted.
        palette = picture(1, 1) + (bytes(range(256)) * 3)[8:]
        (root / 'palette.lmp').write_bytes(palette)
        (root / 'conchars.lmp').write_bytes(font)
        (root / 'icon.lmp').write_bytes(picture(1, 1, b'\x04'))
        out = convert(tool, root, ('conchars', 'icon'))
        pcx, _ = images(out, 'conchars', 256, 128)
        assert pcx[128:-769] == font
        assert pcx[-768:] == palette
        _, tga = images(out, 'icon', 1, 1)
        assert tga[18:] == b'\x00\x0e\x0d\x0c'
    print('PASS: lmp2pcx standalone pictures, console font and palettes')


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    check(Path(sys.argv[1]).resolve())
