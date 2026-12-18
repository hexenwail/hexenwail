#!/usr/bin/env python3
"""Write a Hexen II install with no Raven content in it, for the engine's
-testdata mode and the synth configs of tools/gpu-validation-check.sh.

CI may not fetch or publish Raven's game data (uhexen2-3vmk), so a CI job
that wants to run the renderer needs content of its own.  Everything here is
generated: the palette, the colormap, every 2D picture, the WAD, two maps, an
alias model, a sprite and the gamecode.  Nothing binary is committed; this
script writes it all each run, deterministically (the same utils produce the
same bytes, and --self-test checks the parts it writes itself).

  <basedir>/data1/hexenwail-testdata.txt  the marker -testdata asks for
  <basedir>/data1/progs.dat              compiled here with hcc (see SYNTH_HC)
  <basedir>/data1/gfx.wad, gfx/...       palette, colormap, 2D art, fonts
  <basedir>/data1/models/synth.mdl       an animated two-frame alias model
  <basedir>/data1/models/synth.spr       a two-frame sprite
  <basedir>/data1/maps/synth1.bsp        a lit room with a translucent pool,
                                         a sky hole, a translucent brush
                                         wall, animated light styles, alias
                                         models (opaque, translucent, glowing)
                                         and a sprite
  <basedir>/data1/maps/synth2.bsp        a second room with an opaque warp
                                         liquid and a fog volume

The gamecode is a purpose-written handful of functions, not .#gamecode's
progs.dat.  That one precaches 338 models and ~386 sounds and reads
strings.txt, puzzle and class data, so running it would mean stubbing
hundreds of files and tracking every gamecode change; a render gate gains
nothing from game logic.  SYNTH_HC compiles against the h2 tree's own
global.hc/entity.hc/constant.hc/builtin.hc, so the progdefs CRC is v1.11's
and the engine loads it as it loads ours.

The maps are .map text written here and compiled with the qbsp, vis and
light from .#utils (as tools/test_jsh2colour_threads.py does), so they are
real BSP29 files with real lightmaps and PVS.

Usage:
  mk-synth-testgame.py BASEDIR --utils UTILS_BIN [--gamecode-src DIR]
  mk-synth-testgame.py --self-test

UTILS_BIN holds qbsp, vis, light and hcc, e.g.
"$(nix build .#utils --no-link --print-out-paths)/bin".  --gamecode-src
defaults to gamecode/hc/h2 in this checkout.  Then run the engine with
-basedir BASEDIR -testdata.
"""
import argparse
import hashlib
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

# The engine's FS_TestDataOptIn compares the marker's first line with this,
# byte for byte (engine/h2shared/quakefs.c, engine/rust/src/quakefs.rs).
MAGIC = b"HEXENWAIL SYNTHETIC TEST DATA 1\n"
MARKER = "hexenwail-testdata.txt"

TRANSPARENT = 255

# ---------------------------------------------------------------------------
# palette and colormap

# 15 hue ramps of 16 shades, plus a grey ramp; index 255 is Hexen II's
# transparent colour, so it is left an unused magenta.
RAMPS = [(1.0, 1.0, 1.0), (1.0, 0.25, 0.2), (1.0, 0.6, 0.2), (1.0, 0.9, 0.3),
         (0.4, 1.0, 0.3), (0.2, 0.9, 0.8), (0.3, 0.5, 1.0), (0.7, 0.35, 1.0),
         (0.7, 0.5, 0.3), (0.5, 0.6, 0.4), (0.9, 0.5, 0.7), (0.4, 0.7, 0.9),
         (0.85, 0.75, 0.6), (0.6, 0.6, 0.75), (0.95, 0.95, 0.7), (1.0, 0.45, 0.1)]


def palette():
    pal = []
    for ramp in RAMPS:
        for shade in range(16):
            level = (16 - shade) / 16.0   # shade 0 brightest
            pal.append(tuple(min(255, int(c * 255 * level)) for c in ramp))
    pal[TRANSPARENT] = (255, 0, 255)
    return pal


def colormap(pal):
    """64 light levels x 256: row 32 is identity-ish, 0 brightest, 63 dark.

    Each colour moves along its own ramp, which is what the engine's lighting
    tables expect of a Quake-family colormap."""
    out = bytearray()
    for row in range(64):
        scale = (64 - row) / 32.0
        for c in range(256):
            if c == TRANSPARENT:
                out.append(c)
                continue
            ramp, shade = divmod(c, 16)
            want = sum(pal[c]) * scale
            best = min(range(16), key=lambda s: abs(sum(pal[ramp * 16 + s]) - want)
                       if ramp * 16 + s != TRANSPARENT else 1e9)
            out.append(ramp * 16 + best)
    out.append(0)     # Quake's colormap.lmp carries one trailing byte
    return bytes(out)


# ---------------------------------------------------------------------------
# pictures

def pattern(w, h, colour, border=None):
    """A flat picture with a one-texel border and a diagonal, so a mapping
    that flips or offsets it would be visible in a frame."""
    px = bytearray([colour]) * (w * h)
    edge = colour + 4 if border is None else border
    for x in range(w):
        px[x] = px[(h - 1) * w + x] = edge
    for y in range(h):
        px[y * w] = px[y * w + w - 1] = edge
        d = y * w // max(h, 1)
        if d < w:
            px[y * w + d] = edge
    return bytes(px)


def qpic(w, h, colour, border=None):
    return struct.pack("<ii", w, h) + pattern(w, h, colour, border)


def font(w, h, cell, colour):
    """Raw (headerless) character sheet: one block glyph per cell, index 0
    (transparent for fonts) between them, so every glyph has an edge."""
    px = bytearray(w * h)
    for y in range(h):
        for x in range(w):
            cx, cy = x % cell, y % cell
            if 1 <= cx < cell - 1 and 1 <= cy < cell - 1:
                px[y * w + x] = colour
    return bytes(px)


# The 2D pictures the status bar, the console, the menu box and the loading
# and pause plaques name (Draw_CachePic in sbar.c, menu.c, gl_screen.c,
# gl_draw.c).  The sizes are plausible, not Raven's: the layout draws each at
# a fixed offset and only needs it to exist.
GFX_LMPS = {
    "gfx/menu/backtile.lmp": (64, 64), "gfx/menu/conback.lmp": (320, 200),
    "gfx/menu/loading.lmp": (160, 32), "gfx/menu/paused.lmp": (160, 32),
    "gfx/menu/title8.lmp": (160, 24),
    "gfx/topbar1.lmp": (160, 46), "gfx/topbar2.lmp": (160, 46),
    "gfx/topbumpl.lmp": (32, 23), "gfx/topbumpm.lmp": (44, 8),
    "gfx/topbumpr.lmp": (51, 23),
    "gfx/btmbar1.lmp": (160, 98), "gfx/btmbar2.lmp": (160, 98),
    "gfx/bmana.lmp": (3, 18), "gfx/bmanacov.lmp": (3, 19),
    "gfx/gmana.lmp": (3, 18), "gfx/gmanacov.lmp": (3, 19),
    "gfx/bmmana.lmp": (3, 18), "gfx/gmmana.lmp": (3, 18),
    "gfx/hpchain.lmp": (222, 6), "gfx/hpgem.lmp": (13, 11),
    "gfx/chnlcov.lmp": (39, 9), "gfx/chnrcov.lmp": (39, 9),
    "gfx/artisel.lmp": (29, 30),
    "gfx/box_tl.lmp": (8, 8), "gfx/box_ml.lmp": (8, 8), "gfx/box_bl.lmp": (8, 8),
    "gfx/box_tm.lmp": (16, 8), "gfx/box_mm.lmp": (16, 8), "gfx/box_mm2.lmp": (16, 8),
    "gfx/box_bm.lmp": (16, 8), "gfx/box_tr.lmp": (8, 8), "gfx/box_mr.lmp": (8, 8),
    "gfx/box_br.lmp": (8, 8),
}
GFX_LMPS.update({"gfx/artinum%d.lmp" % i: (5, 7) for i in range(10)})

WAD_PICS = {"num_%d" % i: (24, 24) for i in range(10)}
WAD_PICS.update({"num_minus": (24, 24), "num_colon": (16, 24), "num_slash": (16, 24),
                 "ram": (32, 32), "net": (32, 32), "turtle": (32, 32)})


def wad2(lumps):
    """lumps: [(name, type char, bytes)] -> a WAD2 file."""
    data, info, ofs = b"", b"", 12
    for name, typ, lump in lumps:
        info += struct.pack("<iiibbbb16s", ofs, len(lump), len(lump),
                            ord(typ), 0, 0, 0, name.encode())
        data += lump
        ofs += len(lump)
    return struct.pack("<4sii", b"WAD2", len(lumps), ofs) + data + info


def gfx_wad():
    lumps = [("tinyfont", "D", font(128, 32, 8, 0x0e))]
    for i, (name, (w, h)) in enumerate(sorted(WAD_PICS.items())):
        lumps.append((name, "B", qpic(w, h, 0x30 + (i % 8) * 16 + 2)))
    return wad2(lumps)


# ---------------------------------------------------------------------------
# alias model and sprite

def mdl():
    """A four-sided pyramid on a square base, two frames (the apex sways),
    one 32x32 skin, in the Quake v6 layout Hexen II loads.  Frame 1 differs,
    so r_lerpmodels has something to interpolate."""
    SKIN = 32
    corners = [(0, 0, 0), (255, 0, 0), (255, 255, 0), (0, 255, 0)]
    apex = [(128, 128, 255), (170, 100, 240)]
    # 5 vertices; the skin is one texture across the whole model
    st = [(0, 0), (SKIN - 1, 0), (SKIN - 1, SKIN - 1), (0, SKIN - 1), (SKIN // 2, SKIN // 2)]
    tris = [(0, 1, 4), (1, 2, 4), (2, 3, 4), (3, 0, 4), (0, 2, 1), (0, 3, 2)]
    half = 16.0
    out = struct.pack("<4si3f3ff3f", b"IDPO", 6, *([half * 2 / 255] * 3),
                      *([-half] * 3), half * 1.8, 0.0, 0.0, 0.0)
    out += struct.pack("<iiiiiiiif", 1, SKIN, SKIN, len(st), len(tris), 2, 0, 0, 1.0)
    out += struct.pack("<i", 0) + pattern(SKIN, SKIN, 0x42, 0x6a)   # ALIAS_SKIN_SINGLE
    out += b"".join(struct.pack("<iii", 0, s, t) for s, t in st)
    out += b"".join(struct.pack("<iiii", 1, *t) for t in tris)
    for f in range(2):
        verts = corners + [apex[f]]
        lo = [min(v[i] for v in verts) for i in range(3)]
        hi = [max(v[i] for v in verts) for i in range(3)]
        out += struct.pack("<i", 0)                                   # ALIAS_SINGLE
        out += bytes(lo + [0]) + bytes(hi + [0]) + ("frame%d" % f).encode().ljust(16, b"\0")
        out += b"".join(bytes(v) + bytes([5]) for v in verts)
    return out


def spr():
    """Two 32x32 frames, SPR_VP_PARALLEL, sprite version 1."""
    W = H = 32
    out = struct.pack("<4siifiiiii", b"IDSP", 1, 2, 22.6, W, H, 2, 0, 0)
    for f in range(2):
        out += struct.pack("<iiiii", 0, -W // 2, H // 2, W, H)       # SPR_SINGLE
        out += pattern(W, H, 0x34 + f * 32, TRANSPARENT if f else None)
    return out


# ---------------------------------------------------------------------------
# maps

TEXTURES = {"floor": 0x82, "wall": 0x22, "ceil": 0xc4, "trim": 0x62,
            "*rtex078": 0x5a, "*lava1": 0x14, "sky1": 0x66}


def miptex(name, colour):
    w, h = (256, 128) if name.startswith("sky") else (64, 64)
    header = struct.pack("<16sII", name.encode(), w, h)
    offsets, pixels, ofs = [], b"", 40
    for level in range(4):
        lw, lh = w >> level, h >> level
        offsets.append(ofs)
        pixels += pattern(lw, lh, colour)
        ofs += lw * lh
    return header + struct.pack("<4I", *offsets) + pixels


def brush(mins, maxs, tex, faces_tex=None):
    """An axial box as six .map planes (faces_tex overrides per side:
    -x +x -y +y -z +z)."""
    (x0, y0, z0), (x1, y1, z1) = mins, maxs
    planes = [((x0, y0, z0), (x0, y1, z0), (x0, y0, z1)),
              ((x1, y0, z0), (x1, y0, z1), (x1, y1, z0)),
              ((x0, y0, z0), (x0, y0, z1), (x1, y0, z0)),
              ((x0, y1, z0), (x1, y1, z0), (x0, y1, z1)),
              ((x0, y0, z0), (x1, y0, z0), (x0, y1, z0)),
              ((x0, y0, z1), (x0, y1, z1), (x1, y0, z1))]
    lines = ["{"]
    for i, (a, b, c) in enumerate(planes):
        t = faces_tex[i] if faces_tex else tex
        lines.append("%s %s 0 0 0 1 1 0" % (" ".join("( %d %d %d )" % p for p in (a, b, c)), t))
    lines.append("}")
    return "\n".join(lines)


def ent(classname, **keys):
    out = ['{', '"classname" "%s"' % classname]
    out += ['"%s" "%s"' % (k, v) for k, v in keys.items()]
    return out + ['}']


def room(h, z, t=16, ceiling="ceil", hole=None):
    """Six slabs enclosing -h..h x -h..h x 0..z.  hole=(x0, y0, x1, y1) cuts
    the ceiling into a frame around a sky brush."""
    out = [brush((-h - t, -h - t, -t), (h + t, h + t, 0), "floor"),
           brush((-h - t, -h - t, 0), (-h, h + t, z), "wall"),
           brush((h, -h - t, 0), (h + t, h + t, z), "wall"),
           brush((-h, -h - t, 0), (h, -h, z), "wall"),
           brush((-h, h, 0), (h, h + t, z), "wall")]
    if hole is None:
        out.append(brush((-h - t, -h - t, z), (h + t, h + t, z + t), ceiling))
    else:
        x0, y0, x1, y1 = hole
        c = (z, z + t)
        out += [brush((-h - t, -h - t, c[0]), (x0, h + t, c[1]), ceiling),
                brush((x1, -h - t, c[0]), (h + t, h + t, c[1]), ceiling),
                brush((x0, -h - t, c[0]), (x1, y0, c[1]), ceiling),
                brush((x0, y1, c[0]), (x1, h + t, c[1]), ceiling),
                # sky box above the hole, sealed
                brush((x0 - t, y0 - t, c[1]), (x1 + t, y1 + t, c[1] + 128 + t), "sky1")]
    return out


def map1(wad):
    H, Z = 512, 320
    world = ['{', '"classname" "worldspawn"', '"wad" "%s"' % wad,
             '"message" "synthetic test room 1"']
    world += room(H, Z, hole=(-128, -128, 128, 128))
    # a sunken pool: floor raised around a pit, translucent *rtex078 in it
    world += [brush((-H, -H, 0), (H, 64, 32), "floor"),
              brush((-H, 64, 0), (-64, 256, 32), "floor"),
              brush((64, 64, 0), (H, 256, 32), "floor"),
              brush((-H, 256, 0), (H, H, 32), "floor"),
              brush((-64, 64, 0), (64, 256, 24), "*rtex078")]
    # a pillar and some trim so there are shadows and more faces
    world += [brush((-320, -320, 32), (-256, -256, 256), "trim"),
              brush((256, -320, 32), (320, -256, 256), "trim")]
    world.append('}')
    out = list(world)
    # translucent brush entity (DRF_TRANSLUCENT 128) for the OIT paths
    out += ['{', '"classname" "func_wall"', '"drawflags" "128"', '"abslight" "0.6"',
            brush((-200, 120, 32), (-180, 280, 200), "trim"), '}']
    out += ent("light", origin="0 0 280", light=400)
    out += ent("light", origin="-300 -300 280", light=300)
    out += ent("light", origin="300 300 200", light=250, style=1)
    out += ent("light", origin="300 -300 200", light=250, style=2)
    out += ent("light", origin="-300 300 120", light=200, _color="1 0.4 0.2")
    out += ent("info_player_start", origin="0 -400 60", angle=90)
    out += ent("misc_synthmodel", origin="-120 -120 64")
    out += ent("misc_synthmodel", origin="120 -120 64", drawflags=128, abslight="0.8")
    out += ent("misc_synthmodel", origin="0 160 80", effects=8)             # EF_DIMLIGHT
    out += ent("misc_synthsprite", origin="0 -200 120")
    out += ent("misc_synthsprite", origin="200 0 120", drawflags=128)
    return "\n".join(out) + "\n"


def map2(wad):
    H, Z = 384, 256
    world = ['{', '"classname" "worldspawn"', '"wad" "%s"' % wad,
             '"message" "synthetic test room 2"']
    world += room(H, Z)
    world += [brush((-H, -H, 0), (H, 0, 32), "floor"),
              brush((-H, 192, 0), (H, H, 32), "floor"),
              brush((-H, 0, 0), (-128, 192, 32), "floor"),
              brush((128, 0, 0), (H, 192, 32), "floor"),
              brush((-128, 0, 0), (128, 192, 16), "*lava1")]
    world.append('}')
    out = list(world)
    out += ent("light", origin="0 -200 220", light=350)
    out += ent("light", origin="0 300 200", light=300, style=1)
    out += ent("info_player_start", origin="0 -300 60", angle=90)
    out += ent("misc_synthmodel", origin="-100 -100 64")
    out += ent("misc_synthsprite", origin="100 -100 100")
    # Off the spawn path, above the player's feet. Use a regular solid
    # texture so qbsp keeps the draw hull; the engine never draws the brush.
    out += ['{', '"classname" "trigger_fog"', '"_fog" "0.75 1 0 0"',
            brush((128, -224, 64), (192, -160, 128), "wall"), '}']
    return "\n".join(out) + "\n"


# ---------------------------------------------------------------------------
# gamecode

# Entry points the engine calls (global.hc's REQUIRED FUNCTIONS) and spawn
# functions for game entities (the renderer owns trigger_fog), plus wall hits.
SYNTH_HC = r"""
// tools/mk-synth-testgame.py: the least gamecode that loads, spawns and
// walks a player through the synthetic maps.

void() main = {};
void() StartFrame = {};
void() PlayerPreThink = {};
void() PlayerPostThink =
{
	if (self.impulse != 200)
		return;
	self.impulse = 0;
	// Three hits along synth1's south wall, including a melee strike
	// delivered four units into the solid.
	WriteByte (MSG_BROADCAST, SVC_TEMPENTITY);
	WriteByte (MSG_BROADCAST, TE_GUNSHOT);
	WriteCoord (MSG_BROADCAST, 48);
	WriteCoord (MSG_BROADCAST, -516);
	WriteCoord (MSG_BROADCAST, 82);
	particle4 ('0 -510 82', 16, 388, PARTICLETYPE_FASTGRAV, 40);
	WriteByte (MSG_BROADCAST, SVC_TEMPENTITY);
	WriteByte (MSG_BROADCAST, TE_EXPLOSION);
	WriteCoord (MSG_BROADCAST, -48);
	WriteCoord (MSG_BROADCAST, -510);
	WriteCoord (MSG_BROADCAST, 82);
};
void() ClientKill = {};
void() ClientConnect = {};
void() ClientDisconnect = {};
void() ClassChangeWeapon = {};

void() PutClientInServer =
{
	local entity spot;

	spot = find (world, classname, "info_player_start");
	self.classname = "player";
	self.health = 100;
	self.max_health = 100;
	self.takedamage = DAMAGE_NO;
	self.solid = SOLID_SLIDEBOX;
	self.movetype = MOVETYPE_WALK;
	self.flags = FL_CLIENT;
	self.angles = spot.angles;
	self.fixangle = TRUE;
	setmodel (self, "models/synth.mdl");
	setsize (self, '-16 -16 0', '16 16 56');
	setorigin (self, spot.origin + '0 0 1');
	self.view_ofs = '0 0 50';
	self.weaponmodel = "models/synth.mdl";
};

void(float TimeDiff) ClientReEnter =
{
	PutClientInServer ();
};

void() worldspawn =
{
	precache_model ("models/synth.mdl");
	precache_model ("models/synth.spr");
	lightstyle (0, "m");
	lightstyle (1, "mmnmmommommnonmmonqnmmo");
	lightstyle (2, "abcdefghijklmnopqrstuvwxyzyxwvutsrqponmlkjihgfedcba");
};

void() info_player_start = {};

void() light =
{
	remove (self);
};

void() func_wall =
{
	self.solid = SOLID_BSP;
	self.movetype = MOVETYPE_PUSH;
	setmodel (self, self.model);
};

void() synth_animate =
{
	self.frame = 1 - self.frame;
	self.nextthink = time + 0.1;
};

void() misc_synthmodel =
{
	self.solid = SOLID_NOT;
	self.movetype = MOVETYPE_NOCLIP;
	self.avelocity = '0 90 0';
	setmodel (self, "models/synth.mdl");
	self.think = synth_animate;
	self.nextthink = time + 0.1;
};

void() misc_synthsprite =
{
	self.solid = SOLID_NOT;
	setmodel (self, "models/synth.spr");
	self.think = synth_animate;
	self.nextthink = time + 0.1;
};
"""

GAMECODE_DEFS = ("global.hc", "entity.hc", "constant.hc", "builtin.hc")


# ---------------------------------------------------------------------------

def run(cmd, cwd):
    r = subprocess.run([str(c) for c in cmd], cwd=cwd, stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT, text=True, errors="replace")
    if r.returncode != 0:
        sys.exit("mk-synth-testgame: %s exited %d\n%s"
                 % (" ".join(map(str, cmd)), r.returncode, r.stdout[-3000:]))
    return r.stdout


def write_static(data1):
    """Everything this script writes itself (no external tools)."""
    pal = palette()
    files = {
        MARKER: MAGIC + b"Generated by tools/mk-synth-testgame.py.  Not Hexen II game data.\n",
        # Run +map through stuffcmds without opening the retail main menu.
        "hexen.rc": b"exec default.cfg\nexec config.cfg\nexec autoexec.cfg\nstuffcmds\n",
        "default.cfg": b"// tools/mk-synth-testgame.py\nbind ESCAPE togglemenu\nbind ` toggleconsole\n",
        "strings.txt": b"Synthetic test room\nGenerated by tools/mk-synth-testgame.py\n",
        "gfx/palette.lmp": bytes(c for rgb in pal for c in rgb),
        "gfx/colormap.lmp": colormap(pal),
        "gfx/player.lmp": bytes(3 * 16 * 256),
        "gfx/menu/conchars.lmp": font(256, 128, 8, 0x0f),
        "gfx/menu/bigfont2.lmp": struct.pack("<ii", 160, 80) + font(160, 80, 20, 0x2f),
        "gfx.wad": gfx_wad(),
        "models/synth.mdl": mdl(),
        "models/synth.spr": spr(),
    }
    for i, (name, (w, h)) in enumerate(sorted(GFX_LMPS.items())):
        files[name] = qpic(w, h, 0x10 + (i % 14) * 16 + 3)
    for name, data in files.items():
        p = data1 / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)
    return files


def build(basedir, utils, gamecode_src):
    data1 = basedir / "data1"
    data1.mkdir(parents=True, exist_ok=True)
    write_static(data1)
    with tempfile.TemporaryDirectory(prefix="synth-testgame.") as d:
        tmp = Path(d)
        wad = tmp / "synth.wad"
        wad.write_bytes(wad2([(n, "D", miptex(n, c)) for n, c in sorted(TEXTURES.items())]))
        (data1 / "maps").mkdir(exist_ok=True)
        # relative: qbsp runs in tmp, and its token limit refuses a long path
        for name, text in (("synth1", map1(wad.name)), ("synth2", map2(wad.name))):
            (tmp / (name + ".map")).write_text(text)
            run([utils / "qbsp", name + ".map"], tmp)
            pts = tmp / (name + ".pts")      # qbsp writes it empty when sealed
            if pts.exists() and pts.stat().st_size:
                sys.exit("mk-synth-testgame: %s leaks (qbsp wrote a pointfile)" % name)
            run([utils / "vis", name], tmp)
            run([utils / "light", name], tmp)
            shutil.copyfile(tmp / (name + ".bsp"), data1 / "maps" / (name + ".bsp"))
        src = tmp / "hc"
        src.mkdir()
        for f in GAMECODE_DEFS:
            shutil.copyfile(gamecode_src / f, src / f)
        (src / "synth.hc").write_text(SYNTH_HC)
        (src / "progs.src").write_text("progs.dat\n\n" + "\n".join(GAMECODE_DEFS + ("synth.hc",)) + "\n")
        run([utils / "hcc", "-src", src], tmp)
        shutil.copyfile(src / "progs.dat", data1 / "progs.dat")


def self_test():
    fails = []
    pal = palette()
    if len(pal) != 256 or len(set(pal)) < 200:
        fails.append("palette is not 256 mostly distinct colours")
    cm = colormap(pal)
    if len(cm) != 64 * 256 + 1:
        fails.append("colormap is %d bytes" % len(cm))
    if any(cm[32 * 256 + c] // 16 != c // 16 for c in range(255)):
        fails.append("colormap row 32 leaves a colour's ramp")
    m = mdl()
    ident, version = struct.unpack_from("<4si", m)
    numskins, sw, sh, nv, nt, nf = struct.unpack_from("<6i", m, 48)
    want = 84 + 4 + sw * sh + nv * 12 + nt * 16 + nf * (4 + 24 + nv * 4)
    if (ident, version, numskins, nf) != (b"IDPO", 6, 1, 2) or len(m) != want:
        fails.append("mdl header/size wrong: %d bytes, want %d" % (len(m), want))
    s = spr()
    if s[:4] != b"IDSP" or len(s) != 36 + 2 * (20 + 32 * 32):
        fails.append("spr size wrong: %d" % len(s))
    w = gfx_wad()
    magic, n, ofs = struct.unpack_from("<4sii", w)
    if magic != b"WAD2" or n != 1 + len(WAD_PICS) or ofs + n * 32 != len(w):
        fails.append("gfx.wad directory wrong")
    with tempfile.TemporaryDirectory() as a, tempfile.TemporaryDirectory() as b:
        da, db = write_static(Path(a)), write_static(Path(b))
        digest = lambda root: hashlib.sha256(b"".join(
            p.read_bytes() for p in sorted(Path(root).rglob("*")) if p.is_file())).hexdigest()
        if digest(a) != digest(b) or set(da) != set(db):
            fails.append("two runs wrote different bytes")
        if not (Path(a) / MARKER).read_bytes().startswith(MAGIC):
            fails.append("marker does not start with the magic line")
    for name, text in (("synth1", map1("x.wad")), ("synth2", map2("x.wad"))):
        if text.count("{") != text.count("}") or "info_player_start" not in text:
            fails.append("%s.map is malformed" % name)
    classes = {l.split('"')[3] for t in (map1("x"), map2("x")) for l in t.splitlines()
               if l.startswith('"classname"')}
    for c in classes - {"trigger_fog"}:
        if "void() %s =" % c not in SYNTH_HC:
            fails.append("map classname %s has no spawn function in SYNTH_HC" % c)
    if fails:
        print("FAIL:\n  " + "\n  ".join(fails))
        return 1
    print("ok: mk-synth-testgame.py writes a deterministic palette, colormap, wad, "
          "mdl, spr and marker, and both maps' game entities have spawn functions")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("basedir", nargs="?", type=Path)
    ap.add_argument("--utils", type=Path, help="directory holding qbsp, vis, light, hcc")
    ap.add_argument("--gamecode-src", type=Path, default=ROOT / "gamecode" / "hc" / "h2")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        return self_test()
    if a.basedir is None or a.utils is None:
        ap.error("BASEDIR and --utils are required (or --self-test)")
    for t in ("qbsp", "vis", "light", "hcc"):
        if not (a.utils / t).is_file():
            ap.error("no %s in %s" % (t, a.utils))
    build(a.basedir.resolve(), a.utils.resolve(), a.gamecode_src.resolve())
    print("mk-synth-testgame: wrote %s/data1 (run the engine with -basedir %s -testdata)"
          % (a.basedir, a.basedir))
    return 0


if __name__ == "__main__":
    sys.exit(main())
