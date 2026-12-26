#!/usr/bin/env python3
"""Live listen-server callback cancellation and CSQC reentry (#1658).

Use ENGINE and BASEDIR as in test_h2_signon.py. Needs only the free demo.
"""
import os
from pathlib import Path
import struct
import subprocess
import tempfile

from test_h2_signon import BASEDIR, ENGINE, VIDEO, ports


def hud():
    # v7 HUD prints once on init and once on shutdown. Neither the print
    # binding (#1) nor the string offsets belong to the server program.
    strings = b'\0CSQC_Init\0CSQC_DrawHud\0CSQC_Shutdown\0print\0HUD entered\n\0HUD left\n\0'
    strings += bytes(-len(strings) % 4)
    functions = bytes(36)
    for name, pc in [(b'CSQC_Init', 1), (b'CSQC_DrawHud', 2),
                     (b'CSQC_Shutdown', 3), (b'print', -1)]:
        functions += struct.pack('<7i8x', pc, 28, 0, 0, strings.index(name), 0, 0)
    words = [0] * 36
    words[28:31] = 4, strings.index(b'HUD entered'), strings.index(b'HUD left')
    done = bytes(16)
    call = lambda arg: struct.pack('<HHiii', 0, 52, 28, arg, 0)  # OP_CALL1
    code = done + call(29) + done + call(30) + done
    fn = 60 + len(code)
    pool = fn + len(functions)
    header = struct.pack('<15i', 7, 0, 60, 5, fn, 0, fn, 0, fn, 5,
                         pool, len(strings), pool + len(strings), len(words), 0)
    return header + code + functions + strings + struct.pack('<36i', *words)


def main():
    with tempfile.TemporaryDirectory() as tmp:
        user = Path(tmp)
        data = user / 'data1'
        (data / 'maps').mkdir(parents=True)
        # No start spot forces the actual PutClientInServer error builtin
        # through the client-command reader. The next map has a normal start.
        (data / 'maps/demo1.ent').write_text('{\n"classname" "worldspawn"\n"message" "105"\n}\n')
        (data / 'csprogs.dat').write_bytes(hud())
        # CL_ClearState shuts the old HUD down at the next signon.
        (data / 'recover.cfg').write_text('map demo1\n' + 'wait\n' * 200 +
            ('map demo2\n' + 'wait\n' * 300) * 2 + 'disconnect\nquit\n')
        env = dict(os.environ, HOME=tmp, SDL_VIDEODRIVER='offscreen', SDL_AUDIODRIVER='dummy')
        env.pop('LD_LIBRARY_PATH', None)
        port, hwport, *_ = ports()
        result = subprocess.run([ENGINE, '-basedir', BASEDIR, '-userdir', user, '-condebug',
            '-ip', '127.0.0.1', '-port', port, '-hwport', hwport, *VIDEO,
            '+developer', '1', '+exec', 'recover.cfg'], env=env, cwd=tmp,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
        log = (user / 'qconsole.log').read_text(errors='replace')
        if result.returncode or log.count('Host_Error:') != 1:
            raise AssertionError(log[-3000:] + result.stdout[-500:].decode(errors='replace'))
        for marker in ('PutClientInServer: no info_player_start', 'Host_Error: Program error',
                       'CL_SignonReply: 4', 'HUD entered', 'HUD left',
                       'CL_SignonReply: 4', 'HUD entered'):
            before, found, log = log.partition(marker)
            assert found, (marker, before[-1500:])
        print('PASS: client command failed, next map signed on, HUD entered and shut down')


if __name__ == '__main__':
    main()
