"""Exercise envmap on an asymmetric synthetic room, without game assets.

python3 tools/test_envmap.py <engine> <utils-bin>   (nix build .#utils)
"""
import argparse
import os
from pathlib import Path
import re
import runpy
import shutil
import subprocess
import tempfile


# +X red, +Y green, -X blue, -Y yellow, ceiling purple, floor cyan.
COLOURS = (0x12, 0x42, 0x62, 0x32, 0x72, 0x52)


def fixture(base, utils):
    s = runpy.run_path(str(Path(__file__).with_name('mk-synth-testgame.py')))
    s['build'](base, utils, s['ROOT'] / 'gamecode/hc/h2')
    names = ['side%d' % i for i in range(6)]
    (base / 'cube.wad').write_bytes(s['wad2']([
        (name, 'D', s['miptex'](name, c)) for name, c in zip(names, COLOURS)]))
    walls = s['room'](128, 100)
    world = ['{', '"classname" "worldspawn"', '"wad" "cube.wad"']
    for wall, side in zip(walls, (5, 2, 0, 3, 1, 4)):
        world.append(re.sub(r'\b(floor|wall|ceil)\b', names[side], wall))
    # Red stripe at +X below the ceiling and above the floor. On the up
    # face +X is down in the image, on the down face it's up.
    for z in (0, 96):
        world.append(s['brush']((20, -24, z), (40, 24, z + 4), names[0]))
    world += ['}'] + s['ent']('info_player_start', origin='0 0 4', angle=90)
    (base / 'cube.map').write_text('\n'.join(world) + '\n')
    s['run']([utils / 'qbsp', 'cube.map'], base)
    shutil.move(base / 'cube.bsp', base / 'data1/maps/cube.bsp')
    return [s['palette']()[c] for c in COLOURS]


def capture(engine, base, fail):
    user = base / ('failure' if fail else 'success')
    game = user / 'data1'
    game.mkdir(parents=True)
    if fail:
        (game / 'env2.rgb').mkdir()
    cfg = ('host_framerate 0.013888889\nvid_vsync 0\ncon_notifytime 0\nr_fullbright 1\n'
           'showpause 0\nr_scale 0.75\nviewsize 90\nfov 105\n' + 'wait\n' * 70 +
           'pause\n' + 'wait\n' * 25 + 'screenhash\nenvmap\nwait\nwait\nscreenhash\nquit\n')
    (game / 'cube.cfg').write_text(cfg)
    env = dict(os.environ, SDL_VIDEODRIVER='offscreen', SDL_AUDIODRIVER='dummy')
    env.pop('LD_LIBRARY_PATH', None)
    cmd = [engine, '-testdata', '-basedir', base, '-userdir', user, '-nosound',
           '-window', '-width', '640', '-height', '480', '-condebug', '+map',
           'cube', '+exec', 'cube.cfg']
    result = subprocess.run(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            timeout=60, errors='replace')
    log = (user / 'qconsole.log').read_text(errors='replace')
    assert result.returncode == 0, result.stdout[-1500:]
    errors = [line for line in log.splitlines() if re.search(r'GL error(?! polling enabled)', line)]
    assert not errors, errors
    msg = 'could not capture env2.rgb' if fail else 'wrote env0.rgb through env5.rgb'
    assert 'envmap: ' + msg in log, log[-1500:]
    hashes = re.findall(r'screenhash: (\w+)  \(640x480\)', log)
    assert len(hashes) == 2 and hashes[0] == hashes[1], log[-1500:]
    files = sorted(p for p in user.rglob('env*.rgb') if p.is_file())
    assert files == [game / ('env%d.rgb' % n) for n in range(2 if fail else 6)], files
    return [p.read_bytes() for p in files]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('engine', type=Path)
    parser.add_argument('utils', type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        base = Path(tmp)
        colours = fixture(base, args.utils.resolve())
        for fail in (False, True):
            for n, face in enumerate(capture(args.engine.resolve(), base, fail)):
                assert len(face) == 256 * 256 * 4

                def check(row, side):
                    start = 4 * (row * 256 + 128)
                    rgb = tuple(face[start:start + 3])
                    # Ignore intensity (lighting and the miptex's diagonal).
                    def distance(c):
                        return sum((a / max(c) - b / max(1, max(rgb))) ** 2
                                   for a, b in zip(c, rgb))
                    assert min(colours, key=distance) == colours[side], (n, row, rgb, side)

                check(128, n)
                if n < 4:
                    check(20, 5)
                    check(235, 4)
                else:
                    check(48 if n == 4 else 208, 0)
                    check(208 if n == 4 else 48, n)
    print('envmap: six RGBA faces, order, orientation, write failure and view restoration passed')


if __name__ == '__main__':
    main()
