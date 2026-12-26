#!/usr/bin/env python3
"""Cross-play protocol 19 demos and saves using the free demo1 map (#1735).

Use C_CLIENT, RUST_CLIENT and BASEDIR from scripts/check-rust-h2-peer.sh.
Generate both recordings locally: neither game data nor timestamped saves
belong in the repository. Each reader runs in a fresh process and userdir.
"""
import os
from pathlib import Path
import re
import shutil
import struct
import tempfile

from test_h2_signon import VIDEO, ports, run

WAIT = 'exec page.cfg\n'
QUIT = 'disconnect\nwait\nquit\n'


def session(binary, user, commands):
    data = user / 'data1'
    data.mkdir(parents=True, exist_ok=True)
    for name in ('autoexec.cfg', 'config.cfg'):
        (data / name).write_text('')
    (data / 'page.cfg').write_text('wait\n' * 80)
    (data / 'run.cfg').write_text('cl_confirmquit 0\n' + commands)
    args = ['-nolan', '-protocol', '19', *VIDEO, '+host_maxfps', '144',
            '+vid_vsync', '0', '+skill', '0', '+exec', 'run.cfg']
    with run(binary, user, *ports()[:2], args, None) as log:
        if re.search('Host_Error|FATAL ERROR|Illegible|Bad server message|load timeout', log):
            raise RuntimeError(log[-1500:])
        return log


def player(slot):
    assert (slot / 'info.dat').read_bytes().splitlines()[0] == b'5'
    for block in (slot / 'demo1.gip').read_bytes().split(b'}'):
        if b'"classname" "player"' in block:
            return tuple(map(float, re.search(rb'"origin" "([^"]+)"', block)[1].split()))
    raise AssertionError(f'no saved player in {slot}')


def exchange(root, writer, reader):
    source = root / 'record' / 'data1'
    log = session(writer, source.parent, 'record capture demo1\n' + WAIT * 6 +
                  'viewpos\n+forward\n' + WAIT + '-forward\n' + WAIT * 2 +
                  'viewpos\nstop\nsave original\n' + WAIT * 2 + QUIT)
    positions = re.findall(r'Viewpos: .*', log)
    assert len(positions) == 2 and positions[0] != positions[1], log[-1200:]
    demo = source / 'capture.dem'
    # Independent framing check: length and three view angles before each payload.
    data = demo.read_bytes()
    assert data.startswith(b'-1\n')
    offset, records = 3, 0
    while offset < len(data):
        size, = struct.unpack_from('<i', data, offset)
        assert 0 <= size <= len(data) - offset - 16
        offset += 16 + size
        records += 1
    play = root / 'play' / 'data1'
    play.mkdir(parents=True)
    shutil.copyfile(demo, play / 'other.dem')
    (play / 'otherend.cfg').write_text('echo PLAYED_ALL\nquit\n')
    log = session(reader, play.parent, 'timedemo other\n')
    frames = re.search(r'(\d+) frames +[0-9.]+ seconds', log)
    # Signon and disconnect records do not each produce a displayed frame.
    assert frames and int(frames[1]) >= records - 10 > 40 and 'PLAYED_ALL' in log, log[-1200:]
    load = root / 'load' / 'data1'
    shutil.copytree(source / 'original', load / 'peer')
    before = player(load / 'peer')
    log = session(reader, load.parent, 'load peer\n' + WAIT * 6 + 'save result\n' + WAIT * 2 + QUIT)
    after = player(load / 'result')
    assert 'Loading game' in log and after == before, (before, after, log[-1200:])
    print(f'{writer.name} -> {reader.name}: {records} records, {frames[1]} frames, restored {after}')


if __name__ == '__main__':
    c, rust = (Path(os.environ[key]).absolute() for key in ('C_CLIENT', 'RUST_CLIENT'))
    with tempfile.TemporaryDirectory(prefix='h2-session-') as tmp:
        exchange(Path(tmp) / 'c', c, rust)
        exchange(Path(tmp) / 'rust', rust, c)
