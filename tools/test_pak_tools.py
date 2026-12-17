#!/usr/bin/env python3
"""Check PAK listing and extraction (#1010): test_pak_tools.py PAKLIST PAKX."""

from binascii import crc_hqx
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


HEADER = struct.Struct('<4sii')
ENTRY = struct.Struct('<56sii')


def run(work, tool, *args, error=None):
    r = subprocess.run([tool, *args], cwd=work, capture_output=True, text=True)
    log = r.stdout + r.stderr
    if error is None:
        if r.returncode == 0:
            return r.stdout
    elif r.returncode == 1 and error in log.lower():
        return log
    raise AssertionError(f'{r.args}: expected {error or "success"}, exit {r.returncode}\n{log}')


def check(work, paklist, pakx):
    archive = work / 'sample.pak'
    for tool in (paklist, pakx):
        run(work, tool, archive.name, error=archive.name)

    # Padding after a NUL counts for the CRC; a full-width name needs no NUL.
    name = 'maps/' + 'a' * 47 + '.bsp'
    data = b'\x00\xffmap\n'
    body = b'skip' + data
    offset = HEADER.size + len(body)
    first = ENTRY.pack(b'other.bin\0padding', HEADER.size, 4)
    directory = first + ENTRY.pack(name.encode(), HEADER.size + 4, len(data))
    header = HEADER.pack(b'PACK', offset, len(directory))
    valid = header + body + directory

    # The first entry is valid even when the second is incomplete. Neither
    # tool should process it before checking the rest of the directory.
    cases = [
        ('header', header[:-1]),
        ('not a packfile', b'JUNK' + valid[4:]),
        ('directory', HEADER.pack(b'PACK', -1, len(directory)) + body + directory),
        ('directory', HEADER.pack(b'PACK', offset, -1) + body + directory),
        ('directory', HEADER.pack(b'PACK', offset, len(directory) - 1) + body + directory[:-1]),
        ('directory', valid[:-1]),
        ('directory', HEADER.pack(b'PACK', len(valid) + 1, ENTRY.size)),
    ]
    for pos, size in ((-1, 1), (offset, -1), (len(valid), 1)):
        cases.append(('directory entry', header + body + first + ENTRY.pack(b'bad', pos, size)))
    for error, image in cases:
        archive.write_bytes(image)
        for tool in (paklist, pakx):
            log = run(work, tool, archive.name, error=error)
            assert archive.name in log and 'other.bin' not in log and '-->' not in log, log
            assert list(work.iterdir()) == [archive], log

    archive.write_bytes(valid)
    listing = run(work, paklist, archive.name)
    assert f'{len(valid)} bytes, 2 files, header crc {crc_hqx(directory, 0xffff)}.' in listing, listing
    assert [line.split() for line in listing.splitlines()[-2:]] == [
        ['other.bin', '4', str(HEADER.size)],
        [name, str(len(data)), str(HEADER.size + 4)],
    ], listing
    run(work, pakx, '-outdir', 'out', archive.name, name)
    assert (work / 'out' / name).read_bytes() == data
    assert not (work / 'out' / 'other.bin').exists()
    run(work, pakx, '-outdir', 'x' * 4096, archive.name, name, error='too long')


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    with tempfile.TemporaryDirectory() as tmp:
        check(Path(tmp), Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve())
    print('PASS: paklist and pakx directory validation, CRC and selective extraction')
