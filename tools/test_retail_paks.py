#!/usr/bin/env python3
"""Local integration: test_retail_paks.py BUNDLED_CLIENT RETAIL_DATA1 [PORTALS_PAK3]."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def check(client, source, level, program, pak3=None):
    with tempfile.TemporaryDirectory() as tmp:
        base = Path(tmp) / 'game'
        user = Path(tmp) / 'user'
        (base / 'data1').mkdir(parents=True)
        (user / 'data1').mkdir(parents=True)
        for pak in ('pak0.pak', 'pak1.pak'):
            (base / 'data1' / pak).symlink_to((source / pak).resolve(strict=True))
        if pak3:
            (base / 'portals').mkdir()
            (base / 'portals' / 'pak3.pak').symlink_to(pak3.resolve(strict=True))
        # Keep the command file out of the install. Wait for local signon,
        # not just the server's first frame or a successful process exit.
        (user / 'data1' / 'retail.cfg').write_text(
            f'developer 1\nmap {level}\n' + 'wait\n' * 60 + 'quit\n')
        result = subprocess.run(
            [client, '-basedir', base, '-userdir', user, '-window', '-width', '320',
             '-height', '240', '-nosound', '-nolan', *(['-portals'] if pak3 else []),
             '+exec', 'retail.cfg'],
            cwd=tmp, env=dict(os.environ, SDL_VIDEODRIVER='offscreen', SDL_AUDIODRIVER='dummy'),
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
        log = result.stdout.decode(errors='replace')
        markers = [f'Gamecode: Hexenwail ({program})', 'player entered the game']
        if pak3:
            markers += ['/portals/progs.dat', 'Read in 562 string lines',
                        'Read in 65 objectives', 'Read in 78 puzzle piece names']
        else:
            markers.append('Read in 409 string lines')
        if result.returncode or not all(marker in log for marker in markers):
            raise SystemExit(f'FAIL: {level} ({result.returncode})\n{log}')
        print(f'PASS: retail PAKs only: {level}, {program}, local signon')


if __name__ == '__main__':
    if len(sys.argv) not in (3, 4):
        raise SystemExit(__doc__)
    for level, program in [('demo1', 'progs.dat'), ('meso9', 'progs2.dat')]:
        check(Path(sys.argv[1]).absolute(), Path(sys.argv[2]), level, program)
    if len(sys.argv) == 4:
        # meso9 normally selects progs2.dat via the inherited data1 maplist.
        for level in ('keep1', 'meso9'):
            check(Path(sys.argv[1]).absolute(), Path(sys.argv[2]), level, 'progs.dat', Path(sys.argv[3]))
