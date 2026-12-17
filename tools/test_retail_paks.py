#!/usr/bin/env python3
"""Local integration check: test_retail_paks.py BUNDLED_CLIENT RETAIL_DATA1."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def check(client, source, level, program):
    with tempfile.TemporaryDirectory() as tmp:
        base = Path(tmp) / 'game'
        user = Path(tmp) / 'user'
        (base / 'data1').mkdir(parents=True)
        (user / 'data1').mkdir(parents=True)
        for pak in ('pak0.pak', 'pak1.pak'):
            (base / 'data1' / pak).symlink_to((source / pak).resolve(strict=True))
        # Keep the command file out of the install. Wait for local signon,
        # not just the server's first frame or a successful process exit.
        (user / 'data1' / 'retail.cfg').write_text(
            f'developer 1\nmap {level}\n' + 'wait\n' * 60 + 'quit\n')
        result = subprocess.run(
            [client, '-basedir', base, '-userdir', user, '-window', '-width', '320',
             '-height', '240', '-nosound', '-nolan', '+exec', 'retail.cfg'],
            cwd=tmp, env=dict(os.environ, SDL_VIDEODRIVER='offscreen', SDL_AUDIODRIVER='dummy'),
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
        log = result.stdout.decode(errors='replace')
        if result.returncode or not all(marker in log for marker in (
                f'Gamecode: {program} from ', 'Read in 409 string lines', 'player entered the game')):
            raise SystemExit(f'FAIL: {level} ({result.returncode})\n{log}')
        print(f'PASS: retail PAKs only: {level}, {program}, local signon')


if __name__ == '__main__':
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    for level, program in [('demo1', 'progs.dat'), ('meso9', 'progs2.dat')]:
        check(Path(sys.argv[1]).absolute(), Path(sys.argv[2]), level, program)
