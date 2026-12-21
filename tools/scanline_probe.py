#!/usr/bin/env python3
"""
scanline_probe.py -- look for the faint horizontal line seen on SoT Arena's
tile floor during forward motion (GitHub #113), on a real GPU, and run the
issue's discriminators against it.

  scanline_probe.py <outdir> [--scene synth|arena] [--engine BIN]
                    [--basedir DIR] [--utils DIR] [--width W --height H]

Runs the engine offscreen (SDL_VIDEODRIVER=offscreen: the real GPU on this
box, no X), steps the camera forward 4.44 units a frame (320 units/s at
72 Hz) for FRAMES frames with a screenshot each, and repeats the same path
for each variant:

  clean       the Clean display preset's texture and lightmap settings
              (GL_NEAREST_MIPMAP_LINEAR, anisotropy 1, bicubic off, scale 1)
  fullbright  clean + r_fullbright 1: no lightmap at all
  lightmap    clean + r_lightmap 1: the lightmap alone, no texture
  aniso16     clean + gl_texture_anisotropy 16
  linear      clean + gl_texturemode GL_LINEAR_MIPMAP_LINEAR
  bicubic     clean + r_lightmap_bicubic 1
  control     clean + gl_texturemode GL_NEAREST_MIPMAP_NEAREST: the positive
              control.  Its mip switches are abrupt, and on a flat floor
              each one sits at a fixed distance, so on a fixed screen row;
              its "seam" score must be positive and at least 1.5x clean's, or the probe
              cannot see what it is looking for

Scenes:

  synth   (default) a 4096 x 1024 room built here, floored with Arena's own
          tile_shienar_02 (its miptex copied out of Arena.bsp), lit by two
          staggered rows of lights, nothing else in view; compiled with .#utils' qbsp
          and light into real lightmaps.  The camera walks its centre line.
          A flat empty floor is what makes the numbers mean anything: in the
          real map every ledge, pillar and shadow edge is a line too.
  arena   Arena itself: the tile_shienar_02 floor of the second
          info_player_start's room, east along y 120.  Cluttered; read it
          by eye, not by the numbers.

What separates the two theories in #113:

  screen-fixed  a line that stays on one screen row while the floor slides
                past: a mip or filter transition at a fixed distance (a flat
                floor at a fixed eye height and pitch puts every distance on
                one row).  The moving tile pattern blurs out of the frames'
                per-pixel mean and std, and a fixed row stays in them.  Two
                scores, each the sharpest row-to-row step in the floor
                region's row profile (trend removed) over the median step:
                "fixed" in the mean, a line of different brightness, and
                "seam" in the std, a line where the floor changes sharpness.
                A mip switch keeps the average brightness, so it shows only
                in the seam score; the control proves the probe sees one.
  world-fixed   a seam carried by the geometry, which an atlas bleed is.  It
                moves with the floor, so it is in single frames, not in the
                mean.  The lightmap variant shows the lightmap alone; look at
                its shots.  (An atlas gutter guard already runs in CI:
                engine/tests/lightmap_gutter_test.c, #484.)

Tearing cannot show here: a screenshot is the rendered frame, and a tear
happens when it is presented.  That one is vid_vsync 1 on the machine that
shows the line.

Scores near the median mean no row stands out; compare each variant with
clean and with the control rather than with a fixed number.  On the synth
scene the run fails if the control's seam is not 1.5x clean's, since then it
could not have seen one; the arena scene is too cluttered for that check.

Needs the engine (default ./result/bin/hexenwail), retail data with sot/
under --basedir (default ~/hexen2), and numpy + Pillow; the synth scene
also needs .#utils (built on demand when --utils is not given):
  nix shell --impure --expr 'with import <nixpkgs> {}; python3.withPackages (p: [p.numpy p.pillow])' \\
    --command python3 tools/scanline_probe.py /tmp/sl
LD_LIBRARY_PATH is dropped for the engine run.  The PNGs stay in
<outdir>/shots, and <outdir>/mean-<variant>.png holds each variant's mean.
"""
import argparse
import importlib.util
import os
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TILE = 'tile_shienar_02'
STEP = 320.0 / 72.0
FRAMES = 64
# map, game, x0, y0, origin z, pitch, yaw (forward is +x for both)
SCENES = {
    'synth': ('scanline', None, -1900, 0, 34, 12, 0),
    'arena': ('Arena', 'sot', -2780, 120, 226, 12, 0),
}
CLEAN = ('r_scale 1', 'r_softemu 0', 'r_dither 0', 'gl_fxaa 0',
         'gl_texturemode GL_NEAREST_MIPMAP_LINEAR', 'gl_texture_anisotropy 1',
         'r_lightmap_bicubic 0', 'r_fullbright 0', 'r_lightmap 0', 'r_motionblur 0')
VARIANTS = (
    ('clean', ()),
    ('fullbright', ('r_fullbright 1',)),
    ('lightmap', ('r_lightmap 1',)),
    ('aniso16', ('gl_texture_anisotropy 16',)),
    ('linear', ('gl_texturemode GL_LINEAR_MIPMAP_LINEAR',)),
    ('bicubic', ('r_lightmap_bicubic 1',)),
    ('control', ('gl_texturemode GL_NEAREST_MIPMAP_NEAREST',)),
)


def bsp_miptex(path, name):
    """One texture's miptex lump (header and four mips) out of a BSP29/BSP2."""
    d = open(path, 'rb').read()
    ofs, _ = struct.unpack_from('<ii', d, 4 + 8 * 2)
    n = struct.unpack_from('<i', d, ofs)[0]
    for o in struct.unpack_from('<%di' % n, d, ofs + 4):
        if o < 0:
            continue
        nm, w, h = struct.unpack_from('<16sII', d, ofs + o)
        if nm.split(b'\0')[0].decode('latin1').lower() == name:
            size = 40 + w * h + (w * h >> 2) + (w * h >> 4) + (w * h >> 6)
            return d[ofs + o:ofs + o + size]
    sys.exit('scanline_probe: no %s in %s' % (name, path))


def build_synth(out, basedir, utils):
    """A long flat room floored with Arena's tile, in an overlay basedir."""
    spec = importlib.util.spec_from_file_location('mk', ROOT / 'tools/mk-synth-testgame.py')
    mk = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mk)
    work = out / 'map'
    work.mkdir(parents=True)
    tile = bsp_miptex(basedir / 'sot/maps/Arena.bsp', TILE)
    (work / 's.wad').write_bytes(mk.wad2([(TILE, 'D', tile), ('wall', 'D', mk.miptex('wall', 40))]))
    L, W, Z, T = 2048, 512, 256, 16
    b = mk.brush
    world = ['{', '"classname" "worldspawn"', '"wad" "s.wad"',
             b((-L - T, -W - T, -T), (L + T, W + T, 0), TILE),
             b((-L - T, -W - T, 0), (-L, W + T, Z), 'wall'),
             b((L, -W - T, 0), (L + T, W + T, Z), 'wall'),
             b((-L, -W - T, 0), (L, -W, Z), 'wall'),
             b((-L, W, 0), (L, W + T, Z), 'wall'),
             b((-L - T, -W - T, Z), (L + T, W + T, Z + T), 'wall'), '}']
    ents = mk.ent('info_player_start', origin='-1900 0 34', angle='0')
    # two staggered rows of lights: the whole floor lit, with gradients
    for x in range(-1984, 2048, 256):
        ents += mk.ent('light', origin='%d %d 160' % (x, 128 if (x // 256) % 2 else -128), light='350')
    (work / 'scanline.map').write_text('\n'.join(world + ents) + '\n')
    for tool in ('qbsp', 'light'):
        subprocess.run([str(utils / tool), 'scanline'], cwd=work, check=True, capture_output=True)
    base = out / 'base'
    (base / 'data1/maps').mkdir(parents=True)
    (work / 'scanline.bsp').replace(base / 'data1/maps/scanline.bsp')
    # Everything retail data1 holds, loose files too: hexen.rc (which runs
    # the command line's +map through stuffcmds), progs, strings.  Not the
    # player's own config, autoexec or saves, so a run does not depend on them.
    for name in os.listdir(basedir / 'data1'):
        if name.lower() not in ('maps', 'config.cfg', 'autoexec.cfg', 'autosave'):
            (base / 'data1' / name).symlink_to((basedir / 'data1' / name).resolve())
    return base


def write_cfgs(cfgdir, scene):
    _m, _g, x0, y0, z, pitch, yaw = SCENES[scene]
    # Cbuf overflows past about 8 KB, so one cfg per variant, chained.
    with open(os.path.join(cfgdir, 'sl.cfg'), 'w') as f:
        f.write('alias w10 "wait;wait;wait;wait;wait;wait;wait;wait;wait;wait"\n'
                'alias w100 "w10;w10;w10;w10;w10;w10;w10;w10;w10;w10"\n'
                'w100;w100;w100\n')   # the map is still loading at first
        # viewsize 120: no status bar, whose top edge would be a fixed line
        for c in ('con_notifytime 0', 'r_drawviewmodel 0', 'crosshair 0', 'hide_hud 1',
                  'viewsize 120', 'r_drawentities 0', 'god', 'noclip'):
            f.write(c + '\n')
        f.write('exec sl0.cfg\n')
    for k, (name, extra) in enumerate(VARIANTS):
        with open(os.path.join(cfgdir, 'sl%d.cfg' % k), 'w') as f:
            for c in CLEAN + extra:
                f.write(c + '\n')
            f.write('echo SLVAR %s\n' % name)
            f.write('setpos %d %d %d %d %d 0\nw100\n' % (x0, y0, z, pitch, yaw))
            for i in range(FRAMES):
                f.write('setpos %.2f %.2f %d %d %d 0\nwait;wait\nscreenshot\n'
                        % (x0 + STEP * i, y0, z, pitch, yaw))
            f.write('exec sl%d.cfg\n' % (k + 1) if k + 1 < len(VARIANTS) else 'w10\nquit\n')


def step_score(img, y0, y1, x0, x1):
    """The sharpest row-to-row step in the box's row profile, over the median
    step, with the profile's smooth trend (light pools, distance) taken out
    by a 15-row running median.  8 rows at each end are left out, where that
    median is padded.  A 0.02 floor under the median keeps a flat 8-bit
    region from dividing by zero."""
    import numpy as np
    prof = img[y0:y1, x0:x1].mean(axis=1)
    pad = np.pad(prof, 7, mode='edge')
    trend = np.array([np.median(pad[i:i + 15]) for i in range(len(prof))])
    st = np.abs(np.diff(prof - trend))[8:-8]
    j = int(st.argmax())
    return float(st[j]) / max(float(np.median(st)), 0.02), y0 + 8 + j


def measure(out, shots):
    import numpy as np
    from PIL import Image

    files = [f for _, f in sorted((os.path.getmtime(os.path.join(shots, f)), f)
                                  for f in os.listdir(shots) if f.endswith('.png'))]
    if len(files) != FRAMES * len(VARIANTS):
        sys.exit('scanline_probe: %d screenshots, expected %d; see the qconsole.log'
                 % (len(files), FRAMES * len(VARIANTS)))

    def lum(a):
        return 0.2126 * a[..., 0] + 0.7152 * a[..., 1] + 0.0722 * a[..., 2]

    def save(img, path):
        top = float(img.max()) or 1.0
        Image.fromarray(np.clip(img * 255.0 / top, 0, 255).astype(np.uint8)).save(path)

    rows = []
    for k, (name, _extra) in enumerate(VARIANTS):
        # Welford's per-pixel mean and sum of squared deviations: keep only
        # image-sized arrays, not all 64 float64 luminance frames.
        for n, f in enumerate(files[FRAMES * k:FRAMES * (k + 1)], 1):
            with Image.open(os.path.join(shots, f)) as image:
                frame = lum(np.asarray(image.convert('RGB')))
            if n == 1:
                mean = frame
                m2 = np.zeros_like(mean)
                continue
            if frame.shape != mean.shape:
                sys.exit('scanline_probe: inconsistent screenshot dimensions: %s' % f)
            delta = frame - mean
            mean += delta / n
            frame -= mean
            m2 += np.multiply(delta, frame, out=delta)
        h, w = mean.shape
        # The floor from below the horizon's churn (the vanishing point is
        # about 37% down at pitch 12; far-distance aliasing and the light
        # pools sweeping past dominate the next few rows in every variant)
        # to short of the bottom 10%, where a status bar would be, away from
        # the side walls.  It has to reach well up: the near floor is
        # magnified, mip 0, and every mip switch is farther out.
        y0, y1, x0, x1 = int(h * 0.45), int(h * 0.90), int(w * 0.35), int(w * 0.65)
        m2 /= FRAMES
        std = np.sqrt(m2, out=m2)
        fixed, frow = step_score(mean, y0, y1, x0, x1)
        seam, srow = step_score(std, y0, y1, x0, x1)
        save(mean, os.path.join(out, 'mean-%s.png' % name))
        save(std, os.path.join(out, 'std-%s.png' % name))
        rows.append((name, fixed, frow, seam, srow, float(mean[y0:y1, x0:x1].mean())))
    return rows


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('outdir', help='new directory for this run; must not already exist')
    ap.add_argument('--scene', choices=sorted(SCENES), default='synth')
    ap.add_argument('--engine', default='./result/bin/hexenwail')
    ap.add_argument('--basedir', default=os.path.expanduser('~/hexen2'))
    ap.add_argument('--utils', help='directory holding qbsp and light (default: nix build .#utils)')
    ap.add_argument('--width', type=int, default=1280)
    ap.add_argument('--height', type=int, default=720)
    a = ap.parse_args()

    engine = os.path.realpath(a.engine)
    basedir = Path(a.basedir).resolve()
    if not (basedir / 'sot/maps/Arena.bsp').is_file():
        sys.exit('scanline_probe: no sot/maps/Arena.bsp under %s' % basedir)
    out = Path(a.outdir).absolute()
    try:
        out.mkdir(parents=True)
    except FileExistsError:
        ap.error('output path already exists: %s; choose a new directory for this run' % out)
    mapname, game = SCENES[a.scene][:2]
    if a.scene == 'synth':
        utils = Path(a.utils).resolve() if a.utils else Path(subprocess.run(
            ['nix', 'build', '%s#utils' % ROOT, '--no-link', '--print-out-paths'],
            capture_output=True, text=True, check=True).stdout.split()[0]) / 'bin'
        engine_base = build_synth(out, basedir, utils)
    else:
        engine_base = basedir
    cfgdir = out / 'userdir' / (game or 'data1')
    cfgdir.mkdir(parents=True)
    write_cfgs(str(cfgdir), a.scene)

    env = dict(os.environ, SDL_VIDEODRIVER='offscreen', SDL_AUDIODRIVER='dummy')
    env.pop('LD_LIBRARY_PATH', None)
    cmd = ['timeout', '-k', '5', '900', engine, '-basedir', str(engine_base),
           '-userdir', str(out / 'userdir'), '-width', str(a.width), '-height', str(a.height),
           # -force: the offscreen driver lists no display modes, so a size
           # past the 640x480 fallback is otherwise "invalid" and ignored
           '-window', '-force'] + (['-game', game] if game else []) + ['+map', mapname, '+exec', 'sl.cfg']
    with open(out / 'engine.stdout', 'w') as log:
        rc = subprocess.call(cmd, cwd=out, env=env, stdout=log, stderr=subprocess.STDOUT)
    if rc != 0:
        sys.exit('scanline_probe: engine exited %d; see %s/engine.stdout' % (rc, out))
    (cfgdir / 'shots').rename(out / 'shots')
    rows = measure(str(out), str(out / 'shots'))

    print('scene %s, %d frames per variant, %dx%d' % (a.scene, FRAMES, a.width, a.height))
    print('%-11s %7s %5s %7s %5s %7s' % ('variant', 'fixed', 'row', 'seam', 'row', 'lum'))
    for name, fixed, frow, seam, srow, lum in rows:
        print('%-11s %7.2f %5d %7.2f %5d %7.1f' % (name, fixed, frow, seam, srow, lum))
    print("fixed: a brightness line that stays on one screen row (in the frames' "
          "per-pixel mean); seam: a sharpness step that does (in their per-pixel "
          "std), each as the sharpest row step over the median.  mean-*.png and "
          "std-*.png in %s are the images they are read from." % out)
    by = {r[0]: r for r in rows}
    if a.scene == 'synth' and not (by['control'][3] > 0 and by['control'][3] >= 1.5 * by['clean'][3]):
        sys.exit('scanline_probe: the control (GL_NEAREST_MIPMAP_NEAREST) seam %.2f is not '
                 'clearly above clean\'s %.2f, so this run could not have seen a seam; '
                 'check the shots' % (by['control'][3], by['clean'][3]))


if __name__ == '__main__':
    main()
