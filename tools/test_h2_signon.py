#!/usr/bin/env python3
"""Join a listen server and h2ded over UDP on every H2 protocol (#1567).

nix build .#default -o result
nix build .#h2ded-bundled -o result-h2ded
nix build .#demodata -o result-demodata
python3 tools/test_h2_signon.py

Override ENGINE, H2DED or BASEDIR to test other builds with the free demo.
Only the server gets the synthetic demo1.ent. The client must reconstruct
its statics and baselines from the signon messages, not a local map edit.
"""

from contextlib import contextmanager, ExitStack
import os
from pathlib import Path
import re
import socket
import subprocess
import tempfile
import time


ENGINE = Path(os.getenv('ENGINE', 'result/bin/hexenwail')).absolute()
H2DED = Path(os.getenv('H2DED', 'result-h2ded/bin/h2ded')).absolute()
BASEDIR = Path(os.getenv('BASEDIR', 'result-demodata/share/hexenwail')).resolve()
# Avoid blocking the listen server's UDP handshake on its first world draw
# (notably with llvmpipe). Both clients still load the map and parse updates.
VIDEO = ['-nosound', '-window', '-width', '320', '-height', '240', '-force',
         '+r_norefresh', '1']

# Reuse demo1's first brush model. Each func_illusionary becomes a static;
# each func_wall stays a live edict and contributes a baseline.
STARTS = '''{
"classname" "worldspawn"
"message" "105"
}
{
"classname" "info_player_start"
"origin" "-918 -2034 24"
}
{
"classname" "info_player_coop"
"origin" "-920 -1944 24"
}
'''
STATIC = '{\n"classname" "func_illusionary"\n"model" "*1"\n}\n'
WALL = '{\n"classname" "func_wall"\n"model" "*1"\n}\n'


def ports():
    # Both GL processes also bind a HexenWorld socket.
    with ExitStack() as stack:
        sockets = [stack.enter_context(socket.socket(socket.AF_INET, socket.SOCK_DGRAM))
                   for _ in range(4)]
        for sock in sockets:
            sock.bind(('127.0.0.1', 0))
        return [str(sock.getsockname()[1]) for sock in sockets]


@contextmanager
def run(binary, directory, port, hwport, args, ready):
    directory.mkdir(exist_ok=True)
    env = dict(os.environ, HOME=str(directory), SDL_VIDEODRIVER='offscreen',
               SDL_AUDIODRIVER='dummy')
    env.pop('LD_LIBRARY_PATH', None)
    cmd = [binary, '-basedir', BASEDIR, '-userdir', directory, '-condebug',
           '-ip', '127.0.0.1', '-port', port, '-hwport', hwport, '+developer', '1', *args]
    console = directory / 'qconsole.log'
    with (directory / 'output').open('w+b') as output, subprocess.Popen(
            cmd, cwd=directory, env=env, stdin=subprocess.DEVNULL,
            stdout=output, stderr=subprocess.STDOUT) as proc:
        try:
            # A scripted peer runs through disconnect and quit. Don't kill it
            # on signon or race the last console write with the log reader.
            if ready is None:
                try:
                    status = proc.wait(timeout=45)
                except subprocess.TimeoutExpired:
                    status = 'timeout'
                if status == 0:
                    yield console.read_text(errors='replace')
                    return
                if console.exists():
                    log = console.read_text(errors='replace')
                else:
                    output.seek(0)
                    log = output.read().decode(errors='replace')
                raise RuntimeError(f'{binary.name}: exit {status}\n{log[-1500:]}')
            deadline = time.monotonic() + 45
            log = ''
            while time.monotonic() < deadline and proc.poll() is None:
                if console.exists():
                    log = console.read_text(errors='replace')
                    if ready in log:
                        yield log
                        return
                    if 'Host_Error:' in log or 'FATAL ERROR:' in log:
                        break
                time.sleep(0.05)
            if not log:
                output.seek(0)
                log = output.read().decode(errors='replace')
            raise RuntimeError(f'{binary.name}: missing {ready}, exit {proc.poll()}\n{log[-1500:]}')
        finally:
            proc.kill()


def join(dedicated, protocol, walls, buffers):
    js = protocol == '19js'
    dialect = ['-jsprotocol19'] if js else []
    name = 'h2ded' if dedicated else 'listen'
    print(f'{name} {protocol}, {buffers} buffer(s): ', end='', flush=True)
    with tempfile.TemporaryDirectory() as tmp:
        server, client = Path(tmp) / 'server', Path(tmp) / 'client'
        maps = server / 'data1/maps'
        maps.mkdir(parents=True)
        (maps / 'demo1.ent').write_text(STARTS + STATIC * 220 + WALL * walls)
        port, hwport, cport, chwport = ports()
        args = ['-dedicated'] if dedicated else [*VIDEO, '-listen']
        args += ['2', '-protocol', '19' if js else protocol, *dialect,
                 '+coop', '1', '+deathmatch', '0', '+map', 'demo1']
        ready = 'Server spawned.' if dedicated else 'CL_SignonReply: 4'
        with run(H2DED if dedicated else ENGINE, server, port, hwport, args, ready) as sv:
            clargs = [*VIDEO, *dialect, '+cl_shownet', '2', '+connect', '127.0.0.1:' + port]
            with run(ENGINE, client, cport, chwport, clargs, 'CL_SignonReply: 4') as cl:
                check(sv, cl, protocol, walls, buffers)


def check(sv, cl, protocol, walls, buffers):
    js = protocol == '19js'
    version = '19 (jsHexen2)' if js else protocol
    assert f'Server protocol: {version}\n' in cl, 'wrong client dialect'
    baselines = walls + 3  # world and both client slots
    size = 220 * (27 if js else 18) + baselines * (29 if js else 20)
    assert f'Signon: {size} bytes in {buffers}/' in sv, 'fixture did not span expected buffers'
    assert re.findall(r'CL_SignonReply: (\d+)', cl) == ['1', '2', '3', '4'], 'bad stage order'
    records = re.findall(r':svc_(spawnstatic|spawnbaseline|signonnum)\n', cl)
    statics = records.count('spawnstatic')
    received = records.count('spawnbaseline')
    print(f'{statics} statics, {received} baselines, {size} bytes built')
    assert records == (['signonnum'] + ['spawnstatic'] * 220 + ['spawnbaseline'] * baselines
                       + ['signonnum', 'signonnum']), 'missing or misplaced signon records'
    assert 'Signon received: 220 static entities' in cl, 'client did not install statics'
    messages = cl.split(':END OF MESSAGE')
    assert sum(':svc_spawnbaseline' in msg for msg in messages) == buffers, 'wrong message count'


if __name__ == '__main__':
    # One buffer as a control, then three so a lost middle buffer also fails.
    # jsHexen2 limits edicts to 600 and statics to 256; float angles let a
    # legal map reach two buffers even under those limits.
    for dedicated in (False, True):
        join(dedicated, '19', 5, 1)
        for protocol in ('18', '19', '20', '21', '100'):
            join(dedicated, protocol, 1500, 3)
        join(dedicated, '19js', 420, 2)
