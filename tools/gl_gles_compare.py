#!/usr/bin/env python3
"""
gl_gles_compare.py -- the GLES build draws what the desktop GL build draws.

  gl_gles_compare.py <gl-hexenwail> <gles-hexenwail> <outdir>

Backlog uhexen2-ibnq.6.  CI builds .#gles, the desktop USE_GLES=ON build that
takes the browser's GL ES 3 code paths, but nothing compared what it draws
with the desktop GL renderer, so an ES-only rendering bug passed as long as
it compiled.  This renders the same views with both builds, offscreen through
Mesa's llvmpipe (desktop GL 4.6 for one, OpenGL ES 3.2 for the other), on
tools/mk-synth-testgame.py's install, and fails when a view differs by more
than llvmpipe's own rounding.

What makes the two runs comparable:
  host_framerate 1/72   game time advances a fixed step per frame, so the
                        same number of frames reaches the same time and
                        alias-model and sprite frames agree
  r_flatlightstyles 1   no lightstyle flicker
  r_dynamic 0           no dynamic lights
  gl_waterwarp_speed 0, r_skyspeed_back/front 0
                        the liquid warp and the sky scroll run on realtime,
                        which host_framerate does not fix; frozen, their
                        shaders still run
  viewsize 120          no status bar
  the same setpos and the same `wait` count before each screenshot

Views (VIEWS below): synth1 from inside the room, facing the translucent
pool, the translucent brush wall, the alias models and sprite, with the sky
hole in the ceiling; synth2 from its spawn point, its opaque warp liquid in
front.  Measured on llvmpipe: 52 dB PSNR between the two builds with every
entity drawn, and 18.7 dB when the frame time was not fixed (the models were
on different frames).  PSNR alone misses a local bug: turning the warp off
on the GLES liquid only took synth2 from 52 to 41 dB, but moved its count of
pixels off by more than OFF_BY from 0 to 572 (and synth1's from 0 to 127).  A view passes when PSNR
is at least MIN_PSNR and at most MAX_OFF_PIXELS pixels are off.

The alias-range view checks that the translucent brush does not send
out-of-range models back through the deferred pass.
The lava-edge view checks both sides of the synth2 pool for exposed white
background before and after vid_restart, even if both renderers agree.
The optional particle atlas must survive a map purge and render the same
as a fresh upload after vid_restart, not merely agree across backends.
The wall-hit view checks that each of the three decals changes its own
part of the wall and that disabling decals clears all three.
The light-probe view checks that a lit ceiling brightens a model over a
dark floor, but not one out of reach, and that disabling restores the view.
The brush-fog view moves just the camera into a red volume and back out,
checking that disabling volumes or leaving restores the blue console fog.
The ORM view checks occlusion on a wall and a model, metal and roughness
on the wall, and live material toggles with a competing gloss map present.
The streaming view admits world and entity draws separately, checking the
first replacement reads and the rendered colours before and after vid_restart.

The comparison decodes the engine's PNGs with the standard library (8-bit
RGB or RGBA, every filter type), so it needs no ImageMagick or Pillow.
Both screenshots and a per-view report stay in <outdir>.

Environment: SYNTH_BASE (reuse an existing synthetic install), otherwise
UTILS_BIN (default: nix build .#utils); MESA (default: nix build --inputs-from
. nixpkgs#mesa). LD_LIBRARY_PATH is dropped for the
engine runs.  Exit 1 when a view is under MIN_PSNR or a run fails.
"""
import math
import os
import shutil
import struct
import subprocess
import sys
import zlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MIN_PSNR = 40.0
# Pixels allowed to differ by more than OFF_BY levels in any channel.  An
# honest run differs in a handful (llvmpipe rounding at polygon edges);
# a local bug, such as the GLES liquid losing its warp, moves a few hundred
# while barely denting PSNR (52 -> 41 dB), so the count is the sharper test.
OFF_BY = 5
MAX_OFF_PIXELS = 50
FRAMETIME = '0.0138889'
# name, map, setpos ("" keeps the spawn point)
VIEWS = (
    ('synth1-room', 'synth1', '0 -300 80 10 90 0'),
    ('alias-range', 'synth1', ''),
    ('synth2-spawn', 'synth2', ''),
    ('lava-edges', 'synth2', '0 -150 32 0 90 0'),
    ('particle-atlas', 'synth2', ''),
    ('wall-hits', 'synth1', '0 -400 32 0 270 0'),
    ('light-probes', 'synth1', '-240 -144 32 0 270 0'),
    ('brush-fog', 'synth2', '120 -192 32 0 0 0'),
    ('orm', 'synth2', '0 -224 32 0 270 0'),
    ('streaming', 'synth2', '0 -224 32 0 270 0'),
)
SETUP = ('r_flatlightstyles 1', 'r_dynamic 0', 'crosshair 0', 'r_drawviewmodel 0',
         'viewsize 120', 'con_notifytime 0',
         # the liquid warp and the sky scroll run on realtime, which
         # host_framerate does not fix; at speed 0 their shaders still run
         'gl_waterwarp_speed 0', 'r_skyspeed_back 0', 'r_skyspeed_front 0')
W10 = ';'.join(['wait'] * 10)


def nix_out(args):
    r = subprocess.run(['nix', 'build'] + args + ['--no-link', '--print-out-paths'],
                       capture_output=True, text=True, cwd=ROOT, check=True)
    return Path(r.stdout.split()[0])


def png_pixels(path):
    """(width, height, bytes per pixel, rows) of an 8-bit RGB/RGBA PNG."""
    data = Path(path).read_bytes()
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError('%s: not a PNG' % path)
    pos, idat, w = 8, b'', None
    while pos < len(data):
        n, kind = struct.unpack('>I4s', data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        if kind == b'IHDR':
            w, h, depth, ctype = struct.unpack('>IIBB', body[:10])
            if depth != 8 or ctype not in (2, 6):
                raise ValueError('%s: want 8-bit RGB/RGBA, got depth %d type %d'
                                 % (path, depth, ctype))
            bpp = 3 if ctype == 2 else 4
        elif kind == b'IDAT':
            idat += body
        pos += 12 + n
    raw = zlib.decompress(idat)
    stride = w * bpp
    zeros = bytes(stride)
    rows, prev, i = [], zeros, 0
    for _ in range(h):
        f = raw[i]
        line = raw[i + 1:i + 1 + stride]
        i += 1 + stride
        # Up and None need no per-byte lookback. In flat regions an
        # all-zero Up scanline repeats the previous row verbatim.
        if f == 2:
            line = prev if line == zeros else bytes((a + b) & 255 for a, b in zip(line, prev))
        elif f == 1:
            line = bytearray(line)
            for x in range(bpp, stride):
                line[x] = (line[x] + line[x - bpp]) & 255
        elif f in (3, 4):
            line = bytearray(line)
            for x in range(stride):
                a = line[x - bpp] if x >= bpp else 0
                b = prev[x]
                if f == 3:
                    line[x] = (line[x] + ((a + b) >> 1)) & 255
                else:
                    c = prev[x - bpp] if x >= bpp else 0
                    p = a + b - c
                    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                    line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        elif f != 0:
            raise ValueError('%s: invalid PNG filter %d' % (path, f))
        prev = bytes(line)
        rows.append(prev)
    return w, h, bpp, rows


def psnr(a, b, diff_path=None):
    wa, ha, bpa, ra = png_pixels(a)
    wb, hb, bpb, rb = png_pixels(b)
    if (wa, ha) != (wb, hb):
        raise ValueError('sizes differ: %dx%d against %dx%d' % (wa, ha, wb, hb))
    se, differ = 0, 0
    # Optional 8-bit heatmap: one unfiltered scanline per row, with a
    # zero filter byte before its pixels. Amplify small differences.
    diff = bytearray((wa + 1) * ha) if diff_path else None
    for y, (la, lb) in enumerate(zip(ra, rb)):
        if la == lb:
            continue
        for x in range(wa):
            i, j = x * bpa, x * bpb
            dr = la[i] - lb[j]
            dg = la[i + 1] - lb[j + 1]
            db = la[i + 2] - lb[j + 2]
            se += dr * dr + dg * dg + db * db
            peak = max(abs(dr), abs(dg), abs(db))
            differ += peak > OFF_BY
            if diff is not None:
                diff[y * (wa + 1) + 1 + x] = min(255, peak * 8)
    if diff is not None:
        def chunk(kind, body):
            return (struct.pack('>I', len(body)) + kind + body
                    + struct.pack('>I', zlib.crc32(body, zlib.crc32(kind))))
        header = struct.pack('>IIBBBBB', wa, ha, 8, 0, 0, 0, 0)
        diff_path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header)
                              + chunk(b'IDAT', zlib.compress(diff)) + chunk(b'IEND', b''))
    mse = se / (3 * wa * ha)
    return (float('inf') if mse == 0 else 10 * math.log10(255 * 255 / mse)), differ


def check_alias_range(unlimited, limited, restored):
    original = png_pixels(unlimited)
    if png_pixels(restored) != original:
        return 'r_entdist 0 did not restore the room'
    _, _, bpp, before = original
    _, _, _, after = png_pixels(limited)
    # Looking north from (0,-400), the two nearest pyramids at x=±120
    # are 280 units ahead. The translucent brush is queued before them.
    for kind, cx in (('opaque', 183), ('translucent', 457)):
        changed = sum(abs(before[y][x*bpp+1] - after[y][x*bpp+1]) > OFF_BY
                      for y in range(218, 268) for x in range(cx-28, cx+28))
        if changed < 100:
            return f'r_entdist: {kind} model changed only {changed} pixels'
    return None


def check_lava_edges(first, rebuilt):
    # At eye z=82 the two sides of synth2's lava (x=+/-128, z=16)
    # project 128/66 pixels sideways per pixel below the horizon.
    # The far end is at y=302 and the near floor hides y>=347. Straddle
    # each diagonal with room for the ripple, not a mask of one frame.
    for stage, shot in (('first', first), ('rebuilt', rebuilt)):
        w, h, bpp, rows = png_pixels(shot)
        if (w, h) != (640, 480):
            return f'{stage}: expected 640x480, got {w}x{h}'
        for side, sign in (('left', -1), ('right', 1)):
            lava = 0
            for y in range(300, 349):
                edge = 320 + sign * round((y + 0.5 - 240) * 128 / 66)
                row = rows[y]
                for x in range(edge - 24, edge + 24):
                    i = x * bpp
                    r, g, b = row[i], row[i+1], row[i+2]
                    if min(r, g, b) >= 200:
                        return f'{stage} {side}: white gap at ({x}, {y})'
                    # *lava1 uses the red ramp; the surrounding floor is brown.
                    lava += r >= 96 and r > 2 * max(g, b)
            if lava < 600:
                return f'{stage} {side}: only {lava} lava pixels (need 600)'
    return None


def check_wall_hits(bare, marked, cleared):
    if psnr(bare, cleared)[1]:
        return 'marks survived r_decals 0'
    # At 90 degrees horizontal FOV, the shots at x=48,0,-48 project
    # 137 pixels apart on the wall 112 units from the camera. Count
    # darkened pixels rather than accepting three equally blank images.
    _, _, bpp, before = png_pixels(bare)
    _, _, mpp, after = png_pixels(marked)
    for kind, cx, minimum in (('impact', 183, 100), ('blood', 320, 500), ('scorch', 457, 3000)):
        dark = sum(before[y][x*bpp+1] - after[y][x*mpp+1] > 10
                   for y in range(192, 288) for x in range(cx-48, cx+48))
        if dark < minimum:
            return f'{kind}: only {dark} darkened pixels (need {minimum})'
    return None


def check_light_probes(default, enabled, disabled):
    original = png_pixels(default)
    if png_pixels(disabled) != original:
        return 'r_lightprobes 0 did not restore the default view'
    _, _, bpp, before = original
    _, _, epp, after = png_pixels(enabled)
    # The green pyramid is centred 96 units ahead. At 90 degrees FOV
    # its base spans x=256..384 at y=304 and its tip is at y=187.
    # Require a visible lift across the face, not just changed edges.
    bright = sum(after[y][x*epp+1] - before[y][x*bpp+1] > OFF_BY
                 for y in range(232, 296) for x in range(288, 352))
    if bright < 2000:
        return f'light probes: only {bright} brightened pixels (need 2000)'
    # The lower model at screen left rules out a blanket ambient lift.
    if any(before[y][128*bpp:192*bpp] != after[y][128*epp:192*epp] for y in range(320, 384)):
        return 'light probes changed a model beyond probe range'
    return None


def check_brush_fog(outside, inside, disabled, enabled, left):
    before, entered = png_pixels(outside), png_pixels(inside)
    if png_pixels(enabled) != entered:
        return 'r_vfog 1 did not restore the volume'
    if png_pixels(left) != before:
        return 'leaving the volume did not restore the outside view'
    # The east wall is over 250 units away: EXP2 should be almost
    # opaque in both colours. Don't accept three equally blank views.
    blue, red = (0, 0, 255), (255, 0, 0)
    for stage, image, colour in (('outside', before, blue), ('inside', entered, red),
                                 ('r_vfog 0', png_pixels(disabled), blue)):
        _, _, bpp, rows = image
        matches = sum(all(abs(row[x+i] - c) < 32 for i, c in enumerate(colour))
                      for row in rows[208:272] for x in range(256*bpp, 384*bpp, bpp))
        if matches < 7500:
            return f'{stage}: only {matches}/8192 wall pixels near {colour}'
    return None


def write_bands(path, colours, size=64):
    # Vertical bands in uncompressed 24-bit TGA (BGR).
    row = b''.join(bytes(rgb[::-1]) * (size // len(colours)) for rgb in colours)
    path.write_bytes(struct.pack('<2xB9xHHBx', 2, size, size, 24) + row * size)


def write_orm_maps(data1):
    # Keep the generated wall and skin as albedo; uniform _gloss must lose to _orm.
    smooth, plain, occluded, rough = (255, 64, 255), (255, 64, 0), (0, 64, 0), (255, 255, 255)
    for name, colours in (('textures/wall', (smooth, plain, occluded, rough)),
                          ('models/synth_0', (occluded,))):
        (data1 / name).parent.mkdir()
        write_bands(data1 / (name + '_orm.tga'), colours)
        write_bands(data1 / (name + '_gloss.tga'), [(255, 255, 255)])


def check_orm(no_spec, enabled, disabled, restored):
    on = png_pixels(enabled)
    if png_pixels(restored) != on:
        return 'r_materialmaps 1 did not restore ORM shading'
    off, matte = png_pixels(disabled), png_pixels(no_spec)

    def green(image, x, y):
        _, _, bpp, rows = image
        return sum(rows[j][i*bpp+1] for j in range(y-16, y+16)
                   for i in range(x-4, x+4)) / 256

    # Facing south, 160 units to the wall gives two pixels per texel,
    # S increasing to the left. From x=480: occluded, plain, smooth metal,
    # rough metal, each 32 pixels wide. Compare away from the highlight.
    plain = green(on, 528, 240)
    for channel, x in (('occlusion', 496), ('metallic', 560)):
        drop = min(plain, green(off, x, 240)) - green(on, x, 240)
        if drop <= OFF_BY:
            return f'wall ORM {channel}: only {drop:.1f} levels darker than controls'
    # Straddle the smooth/rough metal seam near the reflected light at
    # (449,111). Subtract the same pixels without specular to isolate G.
    smooth, rough = (green(on, x, 64) - green(matte, x, 64) for x in (441, 457))
    if abs(smooth - rough) <= OFF_BY:
        return f'wall ORM roughness: similar highlights ({smooth:.1f} vs {rough:.1f})'
    # Inside the static pyramid, over a plain (not occluded) wall band.
    if green(off, 272, 256) - green(on, 272, 256) <= OFF_BY:
        return 'model ORM occlusion did not darken the skin'
    return None


# The MDL skin and sprite frame 0 share the basename synth_0. Give the
# static test pyramid its own file so every read is attributable to one draw.
STREAM_MAPS = (('textures/wall', (0, 255, 0), 320),
               ('models/pyramid_0', (255, 0, 0), 240),
               ('models/synth_1', (0, 0, 255), 400))


def check_streaming(text, first, rebuilt):
    for stage, shot in (('first', first), ('rebuilt', rebuilt)):
        hidden, _, text = text.partition('STREAM-WORLD')
        world, _, text = text.partition('STREAM-ENTITIES')
        entities, _, text = text.partition('STREAM-REPEAT')
        repeat, _, text = text.partition('STREAM-RESTART')
        _, _, bpp, rows = png_pixels(shot)
        # At 96 units, x=+24 and -24 project 80 pixels either side of
        # centre. Sample inside the pyramid and sprite, and between them.
        for name, colour, cx in STREAM_MAPS:
            hit = f'replaced by {name}.tga (128x128)'
            reads = tuple(part.count(hit) for part in (hidden, world, entities, repeat))
            expected = (0, 1, 0, 0) if name == 'textures/wall' else (0, 0, 1, 0)
            if reads != expected:
                return f'{stage} {name}: hidden/world/entities/repeat reads {reads}, expected {expected}'
            k = colour.index(255)
            matches = sum(row[x+k] > max(row[x+(k+1)%3], row[x+(k+2)%3]) + 64
                          for row in rows[248:264] for x in range((cx-8)*bpp, (cx+8)*bpp, bpp))
            if matches < 240:
                return f'{stage} {name}: only {matches}/256 pixels dominated by {colour}'
    return None


def render(engine, base, out, view, mesa, *, engine_args=(), after_capture=(), profile=None,
           lp_threads=None):
    """Return the selected screenshot and console text, or None and a failure message."""
    name, mapname, pos = view
    u = out / name / 'userdir'
    shutil.rmtree(out / name, ignore_errors=True)
    (u / 'data1').mkdir(parents=True)
    cfg = [W10, *SETUP]
    startup = []
    if name == 'lava-edges':
        cfg.append('r_drawentities 0')
    if pos:
        cfg.append('setpos ' + pos)
    atlas = name == 'particle-atlas'
    check = None
    if atlas:
        # Switch after the startup texture cutoff, then purge map slots.
        # Let the player land; face a static wall rather than the pool.
        cfg += ['r_drawentities 0', 'r_particle_jsatlas 1', 'changelevel synth1', W10,
                'setpos 0 -300 32 0 270 0', W10, W10]
        for stage in ('01-purged', '02-rebuilt', '03-native'):
            if stage == '02-rebuilt':
                cfg += ['r_softparticles 1', 'r_softparticles_scale 13',
                        'vid_unlock', 'vid_restart', W10, 'r_softparticles', 'r_softparticles_scale',
                        'r_softparticles 0', 'r_softparticles_scale 8', W10]
            if stage == '03-native':
                cfg.append('r_particle_jsatlas 0')
            cfg += ['testparticles 80', 'wait;wait', 'cl_screenshotname shots/' + stage,
                    'screenshot', 'wait;wait']
    elif name == 'alias-range':
        check = check_alias_range
        # Freeze the animated models so that only their visibility changes.
        cfg += ['r_fullbright 1', 'showpause 0', W10, W10, W10, 'pause', W10]
        for stage, limit in (('01-all', 0), ('02-limited', 1), ('03-restored', 0)):
            cfg += [f'r_entdist {limit}', 'wait;wait', 'cl_screenshotname shots/' + stage,
                    'screenshot', 'wait;wait']
    elif name == 'lava-edges':
        check = check_lava_edges
        cfg += [W10, W10, 'cl_screenshotname shots/01-first', 'screenshot', 'wait;wait',
                'vid_unlock', 'vid_restart', W10,
                'cl_screenshotname shots/02-rebuilt', 'screenshot', 'wait;wait']
    elif name == 'wall-hits':
        check = check_wall_hits
        # The south wall is unlit. Isolate the marks from transient
        # particle and model effects produced by the same events.
        cfg += ['r_fullbright 1', 'r_drawentities 0', 'r_drawparticles 0', W10, W10,
                'cl_screenshotname shots/01-bare', 'screenshot', 'wait;wait',
                'r_decals 1', 'impulse 200', W10,
                'cl_screenshotname shots/02-marked', 'screenshot', 'wait;wait',
                'r_decals 0', 'r_decals 1', W10,
                'cl_screenshotname shots/03-cleared', 'screenshot', 'wait;wait']
    elif name == 'light-probes':
        check = check_light_probes
        # The southwest pillar shadows the floor from the light above
        # it. Both models' horizontal rays miss the pillar and walls;
        # the lit ceiling at z=320 is 238 and 268 units away respectively.
        # Face south, away from the animated entities. Leave the first
        # shot at the engine default and let the camera settle.
        cfg += ['r_drawparticles 0', 'testentity models/synth.mdl -240 -240 82 0 0 0 0',
                'testentity models/synth.mdl -192 -240 52 0 0 0 0', W10, W10, W10,
                'cl_screenshotname shots/01-default', 'screenshot', 'wait;wait',
                'r_lightprobes 1', W10,
                'cl_screenshotname shots/02-enabled', 'screenshot', 'wait;wait',
                'r_lightprobes 0', W10,
                'cl_screenshotname shots/03-disabled', 'screenshot', 'wait;wait']
    elif name == 'brush-fog':
        check = check_brush_fog
        # Let the eye settle at z=82, facing east. The player stays at
        # x=120 while the eye crosses the x=128 plane. Enter at default.
        cfg += ['r_drawentities 0', 'fog 0.5 0 0 1', W10, W10]
        for stage, command in (('01-outside', 'scr_ofsx 0'), ('02-inside', 'scr_ofsx 12'),
                               ('03-disabled', 'r_vfog 0'), ('04-enabled', 'r_vfog 1'),
                               ('05-left', 'scr_ofsx 0')):
            cfg += [command, W10, 'cl_screenshotname shots/' + stage, 'screenshot', 'wait;wait']
    elif name == 'streaming':
        startup = ['+developer', '1', '+r_texture_streaming', '1', '+r_norefresh', '1']
        for path, colour, _ in STREAM_MAPS:
            image = u / 'data1' / (path + '.tga')
            image.parent.mkdir(exist_ok=True)
            write_bands(image, [colour], 128)
        shutil.copyfile(base / 'data1/models/synth.mdl', u / 'data1/models/pyramid.mdl')
        cfg += ['r_fullbright 1', 'testentity models/pyramid.mdl 24 -320 82',
                'testentity models/synth.spr -24 -320 82 0 0 0 1', W10]
        for stage in ('01-first', '02-rebuilt'):
            if stage == '02-rebuilt':
                cfg += ['echo STREAM-RESTART', 'r_norefresh 1', 'vid_unlock', 'vid_restart', W10]
            cfg += ['r_drawentities 0', 'echo STREAM-WORLD', 'r_norefresh 0', W10,
                    'echo STREAM-ENTITIES', 'r_drawentities 1', 'wait', 'echo STREAM-REPEAT', W10,
                    'cl_screenshotname shots/' + stage, 'screenshot', 'wait;wait']
    elif name == 'orm':
        check = check_orm
        write_orm_maps(u / 'data1')
        # Use the baked light: r_fullbright bypasses wall ORM. The
        # animated entities are behind us; the test pyramid is fixed.
        cfg += ['gl_overbright 0',
                'testentity models/synth.mdl 14 -320 82 0 0 0 0', W10, W10]
        for stage, command in (('01-no-spec', 'r_gloss_intensity 0'),
                               ('02-enabled', 'r_gloss_intensity 1'),
                               ('03-disabled', 'r_materialmaps 0'),
                               ('04-restored', 'r_materialmaps 1')):
            cfg += [command, W10, 'cl_screenshotname shots/' + stage, 'screenshot', 'wait;wait']
    else:
        cfg += [W10, 'screenshot', 'wait;wait']
    cfg += [*after_capture, 'echo GLESCMP-DONE', 'quit']
    (u / 'data1' / 'x.cfg').write_text('\n'.join(cfg) + '\n')
    env = dict(os.environ, SDL_VIDEODRIVER='offscreen', SDL_AUDIODRIVER='dummy')
    if mesa is not None:
        env.update(LIBGL_ALWAYS_SOFTWARE='1',
                   __EGL_VENDOR_LIBRARY_FILENAMES=str(mesa / 'share/glvnd/egl_vendor.d/50_mesa.json'))
        if lp_threads is not None:
            env.setdefault('LP_NUM_THREADS', str(lp_threads))
    env.pop('LD_LIBRARY_PATH', None)
    with open(out / name / 'engine.stdout', 'w') as log:
        args = [str(engine), '-testdata', '-basedir', str(base), '-userdir', str(u),
                '-nosound', '-window', '-width', '640', '-height', '480', *engine_args,
                '+host_framerate', FRAMETIME, *startup, '+map', mapname, '+exec', 'x.cfg']
        if profile:
            rc = profile(args, env, log, u)
        else:
            rc = subprocess.call(['timeout', '-k', '5', '120', *args],
                                 env=env, stdout=log, stderr=subprocess.STDOUT)
    shots = sorted((u / 'data1' / 'shots').glob('*.png')) if (u / 'data1' / 'shots').is_dir() else []
    qlog = next((p for p in (u / 'qconsole.log', u / 'data1' / 'qconsole.log') if p.exists()), None)
    text = qlog.read_text(errors='replace') if qlog else ''
    if rc != 0 or 'GLESCMP-DONE' not in text or len(shots) != cfg.count('screenshot'):
        return None, 'run failed (rc %d, %d screenshots); see %s' % (rc, len(shots), out / name)
    if 'vid_restart' in cfg and sum(ln.startswith('Video: ') for ln in text.splitlines()) < 2:
        return None, 'vid_restart did not run; see %s' % qlog
    if atlas:
        if 'static textures, gl_texlevel is' in text:
            return None, 'static texture count changed; see %s' % qlog
        if ("Can't register variable r_softparticles" in text or
                '"r_softparticles" is "1"' not in text or '"r_softparticles_scale" is "13"' not in text):
            return None, 'soft particle controls re-registered or lost on vid_restart; see %s' % qlog
        _, drift = psnr(shots[0], shots[1])
        _, changed = psnr(shots[1], shots[2])
        if drift > MAX_OFF_PIXELS or changed <= MAX_OFF_PIXELS:
            return None, 'atlas: %d pixels changed on restart, %d on disable; see %s' % (
                drift, changed, out / name)
    if name == 'streaming':
        error = check_streaming(text, *shots)
        if error:
            return None, f'{error}; see {out / name}'
    if check:
        error = check(*shots)
        if error:
            return None, f'{error}; see {out / name}'
        return shots[1], text
    return shots[0], text


def gl_version(text):
    # renderer_compare also passes the parent commit's log.
    for line in text.splitlines():
        if line.startswith(('OpenGL:', 'GL_VERSION:')):
            return line.partition(':')[2].strip()
    return 'unknown'


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__.split('\n\n')[1])
    gl, gles, out = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(sys.argv[3]).resolve()
    mesa = Path(os.environ['MESA']) if os.environ.get('MESA') else \
        nix_out(['--inputs-from', '.', 'nixpkgs#mesa'])
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    if os.environ.get('SYNTH_BASE'):
        base = Path(os.environ['SYNTH_BASE']).resolve()
    else:
        base = out / 'synth-base'
        utils = Path(os.environ['UTILS_BIN']) if os.environ.get('UTILS_BIN') else nix_out(['.#utils']) / 'bin'
        r = subprocess.run([sys.executable, str(ROOT / 'tools/mk-synth-testgame.py'), str(base),
                            '--utils', str(utils)], capture_output=True, text=True)
        if r.returncode:
            (out / 'synth-build.log').write_text(r.stdout + r.stderr)
            sys.exit('gl_gles_compare: mk-synth-testgame.py failed; see %s' % (out / 'synth-build.log'))

    # Each capture has its own userdir and only reads the shared install.
    # Queue both backends together, limiting llvmpipe to one worker each
    # by default. Keep renderer_compare's timed runs out of this pool.
    failed = False
    workers = int(os.environ.get('CAPTURE_WORKERS', min(4, os.cpu_count() or 1)))
    with ThreadPoolExecutor(max_workers=workers) as pool:
        pairs = [(pool.submit(render, gl, base, out / 'gl', view, mesa, lp_threads=1),
                  pool.submit(render, gles, base, out / 'gles', view, mesa, lp_threads=1))
                 for view in VIEWS]
        for view, (desktop, es) in zip(VIEWS, pairs):
            a, ra = desktop.result()
            b, rb = es.result()
            if a is None or b is None:
                print('FAIL %-14s %s' % (view[0], ra if a is None else rb))
                failed = True
                continue
            p, off = psnr(a, b)
            ok = p >= MIN_PSNR and off <= MAX_OFF_PIXELS
            failed |= not ok
            print('%s %-14s PSNR %5.1f dB (min %.0f), %d pixels off by more than %d (max %d)'
                  % ('PASS' if ok else 'FAIL', view[0], p, MIN_PSNR, off, OFF_BY, MAX_OFF_PIXELS))
            print('     gl:   %s  %s\n     gles: %s  %s' % (gl_version(ra), a, gl_version(rb), b))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
