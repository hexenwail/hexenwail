#!/usr/bin/env python3
"""
waterwarp_compare.py -- measure r_water_pixel_warp against the per-vertex
warp on a real GPU, for the visual sign-off in GitHub #27.

  waterwarp_compare.py <outdir> [--engine BIN] [--basedir DIR] [--amount A]

Runs the engine offscreen (SDL_VIDEODRIVER=offscreen, which gets the real GPU
on this box; no X, no window) on Storm over Thyrion's Arena, the map both
earlier reverts were reported on.  The camera holds still over the big
*lava01 pool (z -128, x 768..3840, y -1320..2049, read off the BSP2 file) at
two vantages -- 72 units up at 6 degrees, grazing, and 300 units up at 15
degrees -- and screenshots 40 consecutive frames for each of: no warp
(gl_waterwarp_amount 0, the control), the per-vertex warp and the per-pixel
warp, both at the given amount (default 1.0, vanilla's throw).

A still camera is the point: with it moving, parallax swamps the warp and
no-warp measures the same as either warp (tried).  Held still, frame-to-frame
change comes from the warp's animation alone, and the control shows ~0.

Reported, per vantage and mode, over the lava region:
  mean      mean luminance of the region: the reverts' "too dark / flat"
  temporal  RMS frame-to-frame change in the distant band just below the
            horizon (grazing, where aliasing appears first) and in the near
            band at the bottom of the frame
  share     the fraction of that change's spatial power above half the
            Nyquist frequency: the signature of banding/aliasing shimmer.  A
            per-pixel warp that aliases raises it over the per-vertex one.

Run to run (two runs on an RTX 3060): the grazing rows repeat to the
third decimal of the ratio; the "above" far band also holds something
animated that is not the lava (the control reads ~3 there, not ~0), and its
share moves by about 0.05 between runs, so read that row as noise-limited.

What the numbers cannot see is how strongly the surface is distorted in a
single frame.  At gl_waterwarp_amount 1.0 the per-pixel warp turns the lava
into long streaks where the per-vertex warp keeps its cells, and both rows
still read alike here.  That is the true sine against the subdivision's
smoothed copy of it (same phase and throw: TurbUV against EmitWaterPolys),
not a bug, but it is the biggest visible difference: look at the shots.

These are proxies for what a person sees, not a substitute: banding that is
coherent at low frequency, or a look that is "wrong" without being darker
or noisier, does not show here.  The sign-off itself still needs eyes; this
is the evidence to bring to it.  The PNGs stay in <outdir>/shots.

Needs the engine (default ./result/bin/hexenwail), retail data with sot/
under --basedir (default ~/hexen2), and numpy + Pillow:
  nix shell --impure --expr 'with import <nixpkgs> {}; python3.withPackages (p: [p.numpy p.pillow])' \\
    --command python3 tools/waterwarp_compare.py /tmp/ww
Takes about two minutes.  LD_LIBRARY_PATH is dropped for the engine run.
"""
import argparse
import os
import shutil
import subprocess
import sys

VANTAGES = (('grazing', -56, 6), ('above', 172, 15))   # name, eye z, pitch
X, Y, YAW = 2304, -1100, 90
FRAMES = 40
MAP, GAME = 'Arena', 'sot'


def write_cfgs(gamedir, amount):
    modes = (('none', 0.0, 0), ('vertex', amount, 0), ('pixel', amount, 1))
    segs = [(v, z, pitch, m, amt, pw) for (m, amt, pw) in modes for (v, z, pitch) in VANTAGES]
    # Cbuf overflows past about 8 KB, so one cfg per segment, chained.
    with open(os.path.join(gamedir, 'ww.cfg'), 'w') as f:
        f.write('alias w10 "wait;wait;wait;wait;wait;wait;wait;wait;wait;wait"\n'
                'alias w100 "w10;w10;w10;w10;w10;w10;w10;w10;w10;w10"\n'
                'w100;w100;w100\n')   # the map is still loading at first
        for c in ('con_notifytime 0', 'r_drawviewmodel 0', 'crosshair 0', 'hide_hud 1',
                  'r_drawentities 0', 'god', 'noclip'):
            f.write(c + '\n')
        f.write('exec ww0.cfg\n')
    for k, (v, z, pitch, m, amt, pw) in enumerate(segs):
        with open(os.path.join(gamedir, 'ww%d.cfg' % k), 'w') as f:
            f.write('gl_waterwarp_amount %g\nr_water_pixel_warp %d\n' % (amt, pw))
            f.write('echo WWSEG %s %s\n' % (v, m))
            f.write('setpos %d %d %d %d %d 0\nw100\n' % (X, Y, z, pitch, YAW))
            f.write('wait;wait;wait;wait\nscreenshot\n' * FRAMES)
            f.write('exec ww%d.cfg\n' % (k + 1) if k + 1 < len(segs) else 'w10\nquit\n')
    return segs


def measure(shots, segs):
    import numpy as np
    from PIL import Image

    files = [f for _, f in sorted((os.path.getmtime(os.path.join(shots, f)), f)
                                  for f in os.listdir(shots) if f.endswith('.png'))]
    if len(files) != FRAMES * len(segs):
        sys.exit('waterwarp_compare: %d screenshots, expected %d; see the qconsole.log'
                 % (len(files), FRAMES * len(segs)))

    def lum(a):
        return 0.2126 * a[..., 0] + 0.7152 * a[..., 1] + 0.0722 * a[..., 2]

    def shimmer(x):
        dt = np.diff(x, axis=0)
        p = np.abs(np.fft.rfft2(dt)) ** 2
        fy = np.abs(np.fft.fftfreq(dt.shape[1]))[:, None]
        fx = np.fft.rfftfreq(dt.shape[2])[None, :]
        tot = p.sum()
        rms = float(np.sqrt((dt ** 2).mean()))
        return rms, float((p * (np.maximum(fy, fx) > 0.25)).sum() / tot) if tot > 0 else 0.0

    rows = {}
    for k, (v, _z, _p, m, _a, _w) in enumerate(segs):
        fr = np.stack([lum(np.asarray(Image.open(os.path.join(shots, f)).convert('RGB'),
                                      dtype=np.float64))
                       for f in files[FRAMES * k:FRAMES * (k + 1)]])
        h = fr.shape[1]
        top, mid = (int(h * 0.52), int(h * 0.64)) if v == 'grazing' else (int(h * 0.47), int(h * 0.60))
        rows[(v, m)] = (fr[:, top:].mean(),) + shimmer(fr[:, top:mid]) + shimmer(fr[:, int(h * 0.80):])
    return rows


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('outdir')
    ap.add_argument('--engine', default='./result/bin/hexenwail')
    ap.add_argument('--basedir', default=os.path.expanduser('~/hexen2'))
    ap.add_argument('--amount', type=float, default=1.0)
    a = ap.parse_args()

    engine = os.path.realpath(a.engine)
    if not os.path.isfile(os.path.join(a.basedir, GAME, 'maps', MAP + '.bsp')):
        sys.exit('waterwarp_compare: no %s/maps/%s.bsp under %s' % (GAME, MAP, a.basedir))
    out = os.path.abspath(a.outdir)
    shutil.rmtree(out, ignore_errors=True)
    gamedir = os.path.join(out, 'userdir', GAME)
    os.makedirs(gamedir)
    segs = write_cfgs(gamedir, a.amount)

    env = dict(os.environ, SDL_VIDEODRIVER='offscreen', SDL_AUDIODRIVER='dummy')
    env.pop('LD_LIBRARY_PATH', None)
    with open(os.path.join(out, 'engine.stdout'), 'w') as log:
        rc = subprocess.call(['timeout', '-k', '5', '600', engine, '-basedir', a.basedir,
                              '-game', GAME, '-userdir', os.path.join(out, 'userdir'),
                              '-window', '-width', '960', '-height', '540', '-condebug',
                              '+map', MAP, '+exec', 'ww.cfg'],
                             cwd=out, env=env, stdout=log, stderr=subprocess.STDOUT)
    if rc != 0:
        sys.exit('waterwarp_compare: engine exited %d; see %s/engine.stdout' % (rc, out))
    rows = measure(os.path.join(gamedir, 'shots'), segs)

    print('gl_waterwarp_amount %g (none = 0, the control)' % a.amount)
    print('%-8s %-6s %7s | %-24s | %-24s' % ('vantage', 'mode', 'mean', 'far: temporal  share', 'near: temporal  share'))
    for (v, _z, _p) in VANTAGES:
        for m in ('none', 'vertex', 'pixel'):
            mean, ft, fs, nt, ns = rows[(v, m)]
            print('%-8s %-6s %7.2f | %8.3f        %.3f    | %8.3f        %.3f' % (v, m, mean, ft, fs, nt, ns))
        pv, vv = rows[(v, 'pixel')], rows[(v, 'vertex')]
        print('%-8s pixel/vertex: mean %.3f, far temporal %.2f, far share %.3f vs %.3f'
              % (v, pv[0] / vv[0], pv[1] / vv[1], pv[2], vv[2]))
    print('shots in %s' % os.path.join(gamedir, 'shots'))


if __name__ == '__main__':
    main()
