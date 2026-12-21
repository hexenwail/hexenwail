#!/usr/bin/env python3
"""crouch_survey.py -- where a Hexen II map needs the crouch hull (#1203).

The reverse crossover mode (-quakeplayer, #1174) puts Quake's player on
Hexen II's maps.  He stands in clip hull 1, 32x32x56, the same box as a
standing Hexen II class, but Quake's progs has no crouch, so he never gets
hull 3, the 32x32x28 box Hexen II's crouch switches to.  This finds every
place on a map that only hull 3 can get into, offline, from the BSP's own
clip hulls:

  1. For each column of a grid over the world (--step units apart), the
     free intervals of hull 1 and of hull 3 are found exactly, by splitting
     the vertical segment through the clipnode tree.  Doors are put where
     they open to (pos2 in doors.hc) and func_wall stays where it is, so a
     gate that lifts only part way leaves its gap; every other brush entity
     is left out, i.e. passable.
  2. Intervals join where a player can move between them: within a column
     by a jump (JUMP) or, in liquid, by swimming up and the water jump;
     to a neighbouring column by a step (STEP), a jump or a fall; and
     straight across a drop by a running jump (GAP).  This is
     gravity-aware: a standing space whose floor is out of jump reach is
     not reached by flying up to it.
  3. From every info_player_start* the standing graph (hull 1) and the
     crouching graph (hull 3) are walked, through trigger_teleport too.
     Standing space reached crouching but not standing is a crouch-gated
     area; crouch-only space with no standing room at all is a crawl space.
     Level exits never reached standing are listed per map, marked
     "(crouching)" or "(climbing)" where those walks reach them.

Each area found is listed with the entities in it.  An area holding a level
exit, a puzzle piece, a button or a player start is classed "check"
(progression may need it); anything else is "optional".  The class is the
starting point for a reading of the map, not the verdict.

Climbing: Hexen II's PlayerTouch (client.hc) lets a class land on, and so
jump off, a resting object or monster; the engine gives FL_ONGROUND only on
SOLID_BSP, and Quake's player has no such touch.  So the standing walk is
run again with a platform on top of every obj_* entity (its size from the
gamecode's QUAKED comments, --gamecode), and space reached only that way is
a climb area.  Every brush_pushable is listed too.  Monsters are not
modelled as platforms: no map is built around standing on one.

Climbing out of water: Quake's CheckWaterJump traces at feet + 32 (waist)
and feet + 56 (eye), Hexen II's at feet + 36 and feet + 50, both with 225
up.  Quake's fires at every ledge Hexen II's does except one with an
overhang 50 to 56 above the water line, where no class could stand anyway.

Not modelled: lifts, trains, func_plat and breakable brushes as platforms,
so a space reached only by riding one shows up as an area to read.

Usage:
  tools/crouch_survey.py PAK_OR_BSP [...] [--map NAME,...] [--step 8]
                         [--jobs N] [--format table|json|md]
  e.g. tools/crouch_survey.py ~/hexen2/data1/pak0.pak ~/hexen2/data1/pak1.pak \\
           ~/hexen2/portals/pak3.pak --format md

No game data is in the repository; tools/test_crouch_survey.py runs this on
synthetic maps.
"""
import argparse
import json
import math
import struct
import sys
from concurrent.futures import ProcessPoolExecutor

sys.setrecursionlimit(20000)

BSPVERSION = 29
LUMP_ENTITIES, LUMP_PLANES, LUMP_NODES, LUMP_CLIPNODES, LUMP_LEAFS, LUMP_MODELS = 0, 1, 5, 9, 10, 14
H2_MODEL_SIZE = 80          # dmodel_t: 9 floats, headnode[8], 3 ints
CONTENTS_SOLID = -2
LIQUIDS = (-3, -4, -5)       # water, slime, lava

# clip_mins z of each hull in sv_model.c (Mod_MakeHull0 / Mod_LoadClipnodes);
# feet = hull point + clip_mins z, as the player's mins z is 0 in Hexen II.
STAND_HULL, CROUCH_HULL = 1, 3
HULL_MINS_Z = {STAND_HULL: -24.0, CROUCH_HULL: -12.0}

MIN_INTERVAL = 0.25         # thinner free slivers are plane-split noise

# Movement, in feet heights.  JUMP: client.hc PlayerJump's 270 up against
# sv_gravity 800 is 270^2/1600 = 45.6; Quake's jump is the same 270.
# Swimming lifts the feet until the waist (WAIST) breaks the surface, and
# CheckWaterJump then climbs any ledge below eye level: client.hc traces at
# feet + proj_ofs 44 + 6 = EYE.  The jump itself (225 up, no gravity until
# the feet leave the water) clears that.  STEP: sv_phys STEPSIZE.
# GAP: how far a running jump is let carry; the real arc at Quake's 320
# run speed covers over 200 units, so this is cautious.
JUMP, STEP, GAP = 45.0, 18.0, 128.0
WAIST, EYE = 28.0, 50.0     # waterlevel 2 is the box's middle, feet + 28


# ----------------------------------------------------------------- input

def pak_maps(path, only):
    with open(path, 'rb') as f:
        if f.read(4) != b'PACK':
            raise ValueError('%s: not a PAK' % path)
        header = f.read(8)
        if len(header) != 8:
            raise ValueError('%s: incomplete PAK header' % path)
        dirofs, dirlen = struct.unpack('<ii', header)
        end = f.seek(0, 2)
        if dirofs < 0 or (dirlen and dirofs < 12) or dirlen < 0 or dirlen % 64 or dirofs + dirlen > end:
            raise ValueError('%s: invalid PAK directory' % path)
        f.seek(dirofs)
        directory = f.read(dirlen)
        for raw, pos, size in struct.iter_unpack('<56sii', directory):
            name = raw.partition(b'\0')[0].lower().decode('latin-1')
            if not (name.startswith('maps/') and name.endswith('.bsp')):
                continue
            name = name[5:-4]
            if not only or name in only:
                if pos < 0 or size < 0 or pos + size > end:
                    raise ValueError('%s: invalid map entry %s' % (path, name))
                f.seek(pos)
                yield name, f.read(size)


def collect_maps(paths, only=None):
    """Later archives win, as in the engine's search path."""
    maps = {}
    for p in paths:
        if p.lower().endswith('.bsp'):
            name = p.replace('\\', '/').rsplit('/', 1)[-1][:-4].lower()
            if only and name not in only:
                continue
            with open(p, 'rb') as f:
                maps[name] = (p, f.read())
            continue
        for name, data in pak_maps(p, only):
            maps[name] = (p, data)
    return maps


def parse_entities(text):
    ents, cur, key = [], None, None
    i = 0
    n = text.find('\0')  # The engine reads the entity lump as a C string.
    if n < 0:
        n = len(text)
    while i < n:
        c = text[i]
        if c == '/' and text.startswith('//', i):
            newline = text.find('\n', i + 2, n)
            if newline < 0:
                break
            i = newline + 1
            continue
        if c == '/' and text.startswith('/*', i):
            end = text.find('*/', i + 2, n)
            if end < 0:
                break
            i = end + 2
            continue
        if c == '{':
            if cur is not None:
                raise ValueError('unexpected opening brace inside entity')
            cur, key = {}, None
            i += 1
            continue
        elif c == '}':
            if cur is None:
                raise ValueError('unexpected closing brace outside entity')
            if key is not None:
                raise ValueError(f'missing value for entity key {key!r}')
            ents.append(cur)
            cur = None
            i += 1
            continue
        elif c == '"':
            j = text.find('"', i + 1, n)
            if j < 0:
                raise ValueError('unterminated quoted entity token')
            tok = text[i + 1:j]
            i = j + 1
        elif c <= ' ':
            i += 1
            continue
        else:
            start = i
            while i < n and text[i] > ' ':
                i += 1
            tok = text[start:i]
        if cur is None:
            raise ValueError('expected opening brace before entity data')
        if key is None:
            key = tok.rstrip(' ')  # ED_ParseEdict trims spaces on keys, not values.
        else:
            cur[key] = tok
            key = None
    if cur is not None:
        raise ValueError('missing closing brace for entity')
    return ents


def vec(s, default=(0.0, 0.0, 0.0)):
    try:
        v = [float(x) for x in s.split()]
        return tuple(v) if len(v) == 3 else default
    except (AttributeError, ValueError):
        return default


class Bsp:
    def __init__(self, data):
        version, = struct.unpack_from('<i', data, 0)
        if version != BSPVERSION:
            raise ValueError('BSP version %d, want %d' % (version, BSPVERSION))
        lumps = [struct.unpack_from('<ii', data, 4 + 8 * i) for i in range(15)]

        def lump(i, record_size=1):
            ofs, ln = lumps[i]
            if ofs < 0 or ln < 0 or ofs + ln > len(data) or (ln and ofs < 124):
                raise ValueError(f'BSP lump {i} lies outside the payload')
            if ln % record_size:
                raise ValueError(f'incomplete record in BSP lump {i}')
            return data[ofs:ofs + ln]

        pl = lump(LUMP_PLANES, 20)
        self.planes = [struct.unpack_from('<4fi', pl, o) for o in range(0, len(pl), 20)]
        cn = lump(LUMP_CLIPNODES, 8)
        self.clipnodes = [struct.unpack_from('<ihh', cn, o) for o in range(0, len(cn), 8)]
        nd = lump(LUMP_NODES, 24)
        self.nodes = [struct.unpack_from('<ihh', nd, o) for o in range(0, len(nd), 24)]
        lf = lump(LUMP_LEAFS, 28)
        self.leaf_contents = [struct.unpack_from('<i', lf, o)[0] for o in range(0, len(lf), 28)]
        md = lump(LUMP_MODELS, H2_MODEL_SIZE)
        if not md:
            raise ValueError('BSP has no world model')
        self.models = []
        for o in range(0, len(md), H2_MODEL_SIZE):
            f = struct.unpack_from('<9f8i3i', md, o)
            self.models.append({'mins': f[0:3], 'maxs': f[3:6], 'headnode': f[9:17]})
        self.entities = parse_entities(lump(LUMP_ENTITIES).decode('latin-1'))

    # The free (non-solid) z intervals of hull `hull` of model `m` along the
    # vertical line at (x, y), z0..z1: the clipnode tree splits the segment
    # exactly, with SV_HullPointContents' rule (d < 0 takes child 1).
    def column(self, m, hull, x, y, z0, z1):
        out = []
        planes, nodes = self.planes, self.clipnodes

        def walk(num, a, b):
            while num >= 0:
                planenum, c0, c1 = nodes[num]
                nx, ny, nz, dist, _ = planes[planenum]
                base = nx * x + ny * y - dist
                if nz == 0.0:
                    num = c0 if base >= 0 else c1
                    continue
                da, db = base + nz * a, base + nz * b
                if da >= 0 and db >= 0:
                    num = c0
                elif da < 0 and db < 0:
                    num = c1
                else:
                    zc = -base / nz
                    lo_child, hi_child = (c1, c0) if nz > 0 else (c0, c1)
                    walk(lo_child, a, zc)
                    a, num = zc, hi_child
            if num != CONTENTS_SOLID and b > a:
                out.append((a, b))

        walk(self.models[m]['headnode'][hull], z0, z1)
        return merge(out)


    def _hull0(self, x, y, z0, z1):
        """Hull 0 of the world along the line, as (lo, hi, contents)."""
        out = []
        planes, nodes, leafs = self.planes, self.nodes, self.leaf_contents

        def walk(num, a, b):
            while num >= 0:
                planenum, c0, c1 = nodes[num]
                nx, ny, nz, dist, _ = planes[planenum]
                base = nx * x + ny * y - dist
                if nz == 0.0:
                    num = c0 if base >= 0 else c1
                    continue
                da, db = base + nz * a, base + nz * b
                if da >= 0 and db >= 0:
                    num = c0
                elif da < 0 and db < 0:
                    num = c1
                else:
                    zc = -base / nz
                    lo_child, hi_child = (c1, c0) if nz > 0 else (c0, c1)
                    walk(lo_child, a, zc)
                    a, num = zc, hi_child
            if b > a:
                out.append((a, b, leafs[-1 - num]))

        walk(self.models[0]['headnode'][0], z0, z1)
        return out

    def water(self, x, y, z0, z1):
        """Liquid intervals of the world along the vertical line at x, y."""
        return merge([(a, b) for a, b, c in self._hull0(x, y, z0, z1) if c in LIQUIDS])


def merge(iv):
    iv.sort()
    out = []
    for a, b in iv:
        if out and a <= out[-1][1] + 1e-6:
            if b > out[-1][1]:
                out[-1] = (out[-1][0], b)
        else:
            out.append((a, b))
    return out


def subtract(free, solid):
    out = []
    for a, b in free:
        segs = [(a, b)]
        for s0, s1 in solid:
            nxt = []
            for c, d in segs:
                if s1 <= c or s0 >= d:
                    nxt.append((c, d))
                    continue
                if s0 > c:
                    nxt.append((c, s0))
                if s1 < d:
                    nxt.append((s1, d))
            segs = nxt
        out.extend(segs)
    return out


# ------------------------------------------------------- brush obstacles

def door_offset(e, bsp, mi):
    """pos2 - pos1 of doors.hc func_door, or None for a door that turns."""
    if any(abs(v) > 0 for v in vec(e.get('v_angle', ''))):
        return None
    if 'angles' in e:
        ang = vec(e['angles'])
    else:
        ang = (0.0, float(e.get('angle', 0) or 0), 0.0)
    if ang == (0.0, -1.0, 0.0):
        movedir = (0.0, 0.0, 1.0)
    elif ang == (0.0, -2.0, 0.0):
        movedir = (0.0, 0.0, -1.0)
    else:
        p, yw = math.radians(ang[0]), math.radians(ang[1])
        movedir = (math.cos(p) * math.cos(yw), math.cos(p) * math.sin(yw), -math.sin(p))
    if int(float(e.get('spawnflags', 0) or 0)) & 2:          # REVERSE
        movedir = tuple(-c for c in movedir)
    lip = float(e.get('lip', 0) or 0) or 8.0
    level = float(e.get('level', 0) or 0)
    if level:
        d = level - lip
    else:
        mod = bsp.models[mi]
        size = [mod['maxs'][i] - mod['mins'][i] for i in range(3)]
        d = abs(sum(movedir[i] * size[i] for i in range(3))) - lip
    return tuple(c * d for c in movedir)


def obstacles(bsp):
    """(model index, offset) of every brush entity kept solid."""
    out = []
    for e in bsp.entities:
        cls, model = e.get('classname', ''), e.get('model', '')
        if not model.startswith('*'):
            continue
        mi = int(model[1:])
        if mi <= 0 or mi >= len(bsp.models):
            continue
        org = vec(e.get('origin', ''))
        if cls == 'func_wall':
            out.append((mi, org))
        elif cls == 'func_door':
            off = door_offset(e, bsp, mi)
            if off is not None:
                out.append((mi, tuple(org[i] + off[i] for i in range(3))))
    return out


# --------------------------------------------------------------- survey

class UF:
    def __init__(self, n):
        self.p = list(range(n))

    def find(self, a):
        p = self.p
        while p[a] != a:
            p[a] = p[p[a]]
            a = p[a]
        return a

    def union(self, a, b):
        a, b = self.find(a), self.find(b)
        if a != b:
            self.p[b] = a


class Grid:
    """Free feet-height intervals of one hull over the world's columns."""

    def __init__(self, bsp, hull, step, obst):
        w = bsp.models[0]
        self.step = step
        self.x0 = math.floor(w['mins'][0] / step) * step
        self.y0 = math.floor(w['mins'][1] / step) * step
        self.nx = int((w['maxs'][0] - self.x0) // step) + 1
        self.ny = int((w['maxs'][1] - self.y0) // step) + 1
        z0, z1 = w['mins'][2] - 64, w['maxs'][2] + 64
        lift = HULL_MINS_Z[hull]
        self.cols = {}
        self.iv = []        # (ix, iy, feet_lo, feet_hi, water_top or None)
        for ix in range(self.nx):
            x = self.x0 + ix * step
            for iy in range(self.ny):
                y = self.y0 + iy * step
                free = bsp.column(0, hull, x, y, z0, z1)
                if not free:
                    continue
                for mi, o in obst:
                    m = bsp.models[mi]
                    if not (m['mins'][0] - 17 + o[0] <= x <= m['maxs'][0] + 17 + o[0]
                            and m['mins'][1] - 17 + o[1] <= y <= m['maxs'][1] + 17 + o[1]):
                        continue
                    sub = bsp.column(mi, hull, x - o[0], y - o[1], z0 - o[2], z1 - o[2])
                    solid = subtract([(z0 - o[2], z1 - o[2])], sub)
                    free = subtract(free, [(a + o[2], b + o[2]) for a, b in solid])
                free = [(a, b) for a, b in free if b - a >= MIN_INTERVAL]
                if not free:
                    continue
                water = bsp.water(x, y, z0, z1)
                ids = []
                for a, b in free:
                    fa, fb = a + lift, b + lift
                    # swimming: the waist (feet + WAIST) under water
                    wt = None
                    for w0, w1 in water:
                        if w0 <= fa + WAIST < w1:
                            wt = w1
                    ids.append(len(self.iv))
                    self.iv.append((ix, iy, fa, fb, wt))
                self.cols[(ix, iy)] = ids

    def xy(self, i):
        ix, iy = self.iv[i][0], self.iv[i][1]
        return self.x0 + ix * self.step, self.y0 + iy * self.step

    def at(self, x, y, z, slack=40.0, reach=1):
        """Interval nearest a point within `reach` columns and `slack` of z."""
        cx = int(round((x - self.x0) / self.step))
        cy = int(round((y - self.y0) / self.step))
        best = None
        for dx in range(-reach, reach + 1):
            for dy in range(-reach, reach + 1):
                for i in self.cols.get((cx + dx, cy + dy), ()):
                    a, b = self.iv[i][2], self.iv[i][3]
                    dz = 0.0 if a <= z <= b else min(abs(z - a), abs(z - b))
                    if dz > slack:
                        continue
                    key = (dz, abs(dx) + abs(dy))
                    if best is None or key < best[0]:
                        best = (key, i)
        return None if best is None else best[1]

    def in_box(self, mins, maxs):
        """Intervals whose player box (32 wide, 28 tall at least) would
        touch the box mins..maxs."""
        out = []
        ix0 = int(math.floor((mins[0] - 16 - self.x0) / self.step))
        ix1 = int(math.ceil((maxs[0] + 16 - self.x0) / self.step))
        iy0 = int(math.floor((mins[1] - 16 - self.y0) / self.step))
        iy1 = int(math.ceil((maxs[1] + 16 - self.y0) / self.step))
        for ix in range(ix0, ix1 + 1):
            x = self.x0 + ix * self.step
            if not mins[0] - 16 <= x <= maxs[0] + 16:
                continue
            for iy in range(iy0, iy1 + 1):
                y = self.y0 + iy * self.step
                if not mins[1] - 16 <= y <= maxs[1] + 16:
                    continue
                for i in self.cols.get((ix, iy), ()):
                    a, b = self.iv[i][2], self.iv[i][3]
                    if a <= maxs[2] and b + 28 >= mins[2]:
                        out.append(i)
        return out

    def band(self, i):
        """Feet heights a player standing on interval i's floor can reach
        in its column: a jump, or swimming to the surface and the water
        jump out."""
        _, _, a, b, wt = self.iv[i]
        top = a + JUMP
        if wt is not None:
            top = max(top, wt - WAIST + EYE)
        return a, min(b, top)

    def pick(self, col, lo, hi):
        """The interval of column col overlapping heights lo..hi most."""
        best, bo = None, 0.0
        for j in self.cols.get(col, ()):
            o = min(hi, self.iv[j][3]) - max(lo, self.iv[j][2])
            if o > bo or (best is None and o >= 0):
                best, bo = j, o
        return best

    def reach(self, seeds, teleports):
        """Every interval a player gets to from seeds: walk, step, jump,
        fall, swim, a running jump over a gap of up to GAP units, and
        teleports (interval -> list of destination intervals)."""
        seen = set(seeds)
        todo = list(seeds)
        dirs = ((1, 0), (-1, 0), (0, 1), (0, -1), (1, 1), (1, -1), (-1, 1), (-1, -1))
        far = max(2, int(GAP // self.step))
        iv, cols = self.iv, self.cols
        while todo:
            i = todo.pop()
            ix, iy, a, b, _ = iv[i]
            lo, hi = self.band(i)
            nxt = list(teleports.get(i, ()))
            # another floor in the same column: an object's top (platform)
            # or the floor below it
            for j in cols.get((ix, iy), ()):
                if j != i and min(hi, iv[j][3]) >= max(lo, iv[j][2]):
                    nxt.append(j)
            for dx, dy in dirs:
                col = (ix + dx, iy + dy)
                for j in cols.get(col, ()):
                    if min(hi, iv[j][3]) >= max(lo, iv[j][2]):
                        nxt.append(j)
                if dx and dy:
                    continue
                # a running jump goes on only over a drop: a floor within a
                # step is walked to, and the walk carries on from it
                blo, bhi = lo, hi
                for k in range(1, far + 1):
                    j = self.pick((ix + dx * k, iy + dy * k), blo, bhi)
                    if j is None:
                        break
                    c, d = iv[j][2], iv[j][3]
                    if min(bhi, d) < max(blo, c):
                        break
                    nxt.append(j)
                    if c >= a - STEP:
                        break
                    blo, bhi = max(blo, c), min(bhi, d)
            for j in nxt:
                if j not in seen:
                    seen.add(j)
                    todo.append(j)
        return seen

    def add_platforms(self, objects):
        """Make each object's top a floor: (origin, mins, maxs).  Returns
        the new intervals' ids, appended after the real ones."""
        new = []
        for o, mn, mx in objects:
            i = self.at(o[0], o[1], o[2], slack=40, reach=0)
            if i is None:
                continue
            top = self.iv[i][2] + (mx[2] - mn[2])
            ix0 = int(math.ceil((o[0] + mn[0] - 15 - self.x0) / self.step))
            ix1 = int(math.floor((o[0] + mx[0] + 15 - self.x0) / self.step))
            iy0 = int(math.ceil((o[1] + mn[1] - 15 - self.y0) / self.step))
            iy1 = int(math.floor((o[1] + mx[1] + 15 - self.y0) / self.step))
            for ix in range(ix0, ix1 + 1):
                for iy in range(iy0, iy1 + 1):
                    for j in list(self.cols.get((ix, iy), ())):
                        _, _, a, b, wt = self.iv[j]
                        if a < top <= b:
                            new.append(len(self.iv))
                            self.cols[(ix, iy)].append(len(self.iv))
                            self.iv.append((ix, iy, top, b, wt))
                            break
        return new


def components(g, ids):
    """Group intervals ids by overlap with each other in neighbouring columns."""
    pos = {j: k for k, j in enumerate(ids)}
    uf = UF(len(ids))
    for k, j in enumerate(ids):
        ix, iy, a, b, _ = g.iv[j]
        for nb in ((ix + 1, iy), (ix, iy + 1)):
            for j2 in g.cols.get(nb, ()):
                if j2 in pos:
                    c, d = g.iv[j2][2], g.iv[j2][3]
                    if min(b, d) - max(a, c) > 0:
                        uf.union(k, pos[j2])
    groups = {}
    of = {}
    for k, j in enumerate(ids):
        r = uf.find(k)
        groups.setdefault(r, []).append(j)
        of[j] = r
    return groups, of


PROGRESSION = ('trigger_changelevel', 'puzzle_', 'func_button', 'info_player_start')


def classify(classnames):
    for c in classnames:
        if c.startswith(PROGRESSION):
            return 'check'
    return 'optional'


def ent_label(e):
    s = e.get('classname', '?')
    for k in ('targetname', 'target', 'map', 'netname', 'puzzle_id'):
        if e.get(k):
            s += ' %s=%s' % (k, e[k])
    return s


def object_sizes(paths):
    """obj_* sizes from the gamecode's QUAKED comments:
    /*QUAKED obj_barrel (0.3 0.1 0.6) (-13 -13 0) (13 13 36) ..."""
    import glob
    import os
    import re
    rx = re.compile(r'/\*QUAKED\s+(obj_\w+)\s+\([^)]*\)\s+\(([^)]*)\)\s+\(([^)]*)\)')
    out = {}
    for d in paths:
        for f in sorted(glob.glob(os.path.join(d, '*.hc'))):
            with open(f, encoding='latin-1') as fh:
                for m in rx.finditer(fh.read()):
                    mn, mx = vec(m.group(2), None), vec(m.group(3), None)
                    if mn and mx:
                        out[m.group(1)] = (mn, mx)
    return out


def default_gamecode():
    import os
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    return [os.path.join(root, 'gamecode', 'hc', 'h2'),
            os.path.join(root, 'gamecode', 'hc', 'portals')]


def survey_bsp(name, data, step=8, objsizes=None):
    bsp = Bsp(data)
    obst = obstacles(bsp)
    stand = Grid(bsp, STAND_HULL, step, obst)
    crouch = Grid(bsp, CROUCH_HULL, step, obst)

    point_ents, brush_ents = [], []
    for e in bsp.entities:
        m = e.get('model', '')
        if m.startswith('*'):
            mi = int(m[1:])
            if 0 < mi < len(bsp.models):
                o = vec(e.get('origin', ''))
                mod = bsp.models[mi]
                brush_ents.append((e, tuple(mod['mins'][i] + o[i] for i in range(3)),
                                   tuple(mod['maxs'][i] + o[i] for i in range(3))))
        elif 'origin' in e:
            point_ents.append((e, vec(e['origin'])))

    by_tname = {}
    for e, o in point_ents:
        if e.get('targetname'):
            by_tname.setdefault(e['targetname'], []).append(o)

    def walk(g):
        tele = {}
        for e, mn, mx in brush_ents:
            if e.get('classname') != 'trigger_teleport' or not e.get('target'):
                continue
            dst = [g.at(o[0], o[1], o[2], slack=48) for o in by_tname.get(e['target'], ())]
            dst = [d for d in dst if d is not None]
            for i in g.in_box(mn, mx):
                tele.setdefault(i, []).extend(dst)
        seeds = []
        for e, o in point_ents:
            if e.get('classname', '').startswith('info_player_start'):
                i = g.at(o[0], o[1], o[2], slack=48)
                if i is not None:
                    seeds.append(i)
        return g.reach(seeds, tele), seeds, tele

    s_seen, s_seeds, s_tele = walk(stand)
    c_seen, _, _ = walk(crouch)
    nseeds = len(s_seeds)

    # Standing room the crouching player gets to and the standing one does
    # not: gated.  Crouch room with no standing room in it: crawl.
    gated_ids = []
    for i in range(len(stand.iv)):
        if i in s_seen:
            continue
        x, y = stand.xy(i)
        j = crouch.at(x, y, stand.iv[i][2], slack=1.0, reach=0)
        if j is not None and j in c_seen:
            gated_ids.append(i)
    crawl_ids = []
    for j in sorted(c_seen):
        ix, iy, a, b, _ = crouch.iv[j]
        if any(min(b, stand.iv[i][3]) - max(a, stand.iv[i][2]) > 0
               for i in stand.cols.get((ix, iy), ())):
            continue
        crawl_ids.append(j)
    gated, gated_of = components(stand, gated_ids)
    crawl, crawl_of = components(crouch, crawl_ids)

    # An entity belongs to an area only when no standing player reaches it
    # from outside: a trigger is a box, and a big one can lie half in a
    # crawl under a lintel and half in the room it guards.
    def where(o):
        near = stand.in_box(tuple(c - 8 for c in o), tuple(c + 8 for c in o))
        if any(i in s_seen for i in near):
            return None
        j = crouch.at(o[0], o[1], o[2], slack=24, reach=0)
        if j in crawl_of:
            return ('crawl', crawl_of[j])
        i = stand.at(*o)
        if i in gated_of:
            return ('gated', gated_of[i])
        return None

    ent_home = [(e, where(o)) for e, o in point_ents]
    brush_home = []
    for e, mn, mx in brush_ents:
        if e.get('classname', '').startswith(('trigger_', 'func_button')):
            touched = stand.in_box(mn, mx)
            if any(i in s_seen for i in touched):
                continue
            homes = set(('gated', gated_of[i]) for i in touched if i in gated_of)
            homes |= set(('crawl', crawl_of[j]) for j in crouch.in_box(mn, mx) if j in crawl_of)
            brush_home.append((e, homes))

    areas = []

    def area(kind, g, ids, key):
        xs = [g.xy(i)[0] for i in ids]
        ys = [g.xy(i)[1] for i in ids]
        zs = [g.iv[i][2] for i in ids]
        inside = [ent_label(e) for e, h in ent_home if h == key]
        inside += [ent_label(e) for e, hs in brush_home if key in hs]
        # where to look: for a gated area, a crawl cell beside it
        entry = None
        if kind == 'gated':
            for i in ids:
                ix, iy, a, b, _ = g.iv[i]
                for nb in ((ix + 1, iy), (ix - 1, iy), (ix, iy + 1), (ix, iy - 1)):
                    for j in crouch.cols.get(nb, ()):
                        if j in crawl_of and min(b, crouch.iv[j][3]) - max(a - STEP, crouch.iv[j][2]) >= 0:
                            jx, jy = crouch.xy(j)
                            entry = (jx, jy, round(crouch.iv[j][2], 1))
                            break
                    if entry:
                        break
                if entry:
                    break
        else:
            i = min(ids, key=lambda k: g.iv[k][2])
            entry = (g.xy(i)[0], g.xy(i)[1], round(g.iv[i][2], 1))
        areas.append({
            'kind': kind,
            'cells': len(ids),
            'mins': [min(xs), min(ys), round(min(zs), 1)],
            'maxs': [max(xs), max(ys), round(max(zs), 1)],
            'entry': entry,
            'entities': sorted(set(inside)),
            'class': classify(inside),
        })

    for k, ids in gated.items():
        area('gated', stand, ids, ('gated', k))
    for k, ids in crawl.items():
        area('crawl', crouch, ids, ('crawl', k))

    # Climbing: Hexen II's PlayerTouch lets a class jump off anything it
    # lands on that has health or rests on the ground; the engine gives
    # FL_ONGROUND only on SOLID_BSP, and Quake's player has no such touch.
    # Every obj_* is made a platform (generous: webs and plants too), and
    # standing room that only those platforms reach is listed.
    climb_ids = []
    if objsizes:
        objs = [(o, objsizes[e['classname']][0], objsizes[e['classname']][1])
                for e, o in point_ents if e.get('classname') in objsizes]
        nreal = len(stand.iv)
        virt = stand.add_platforms(objs)
        if virt:
            seeds = [i for i in s_seeds]
            with_objs = stand.reach(seeds, s_tele)
            climb_ids = [i for i in with_objs if i < nreal and i not in s_seen]
        del stand.iv[nreal:]
        for k in list(stand.cols):
            stand.cols[k] = [i for i in stand.cols[k] if i < nreal]
    climb, climb_of = components(stand, climb_ids)
    for k, ids in climb.items():
        key = ('climb', k)
        homes = []
        for e, o in point_ents:
            i = stand.at(*o)
            if i in climb_of and climb_of[i] == k:
                homes.append(ent_label(e))
        for e, mn, mx in brush_ents:
            if e.get('classname', '').startswith(('trigger_', 'func_button')):
                touched = stand.in_box(mn, mx)
                if not any(i in s_seen for i in touched) and any(climb_of.get(i) == k for i in touched):
                    homes.append(ent_label(e))
        xs = [stand.xy(i)[0] for i in ids]
        ys = [stand.xy(i)[1] for i in ids]
        zs = [stand.iv[i][2] for i in ids]
        low = min(ids, key=lambda i: stand.iv[i][2])
        areas.append({'kind': 'climb', 'cells': len(ids),
                      'mins': [min(xs), min(ys), round(min(zs), 1)],
                      'maxs': [max(xs), max(ys), round(max(zs), 1)],
                      'entry': (stand.xy(low)[0], stand.xy(low)[1], round(stand.iv[low][2], 1)), 'entities': sorted(set(homes)), 'class': classify(homes)})
    areas.sort(key=lambda a: (a['class'] != 'check', a['kind'], -a['cells']))

    pushables = []
    for e, mn, mx in brush_ents:
        if e.get('classname') == 'brush_pushable':
            pushables.append({'mins': [round(v) for v in mn], 'maxs': [round(v) for v in mx],
                              'height': round(mx[2] - mn[2]), 'label': ent_label(e)})

    # Level exits a standing player never gets to, marked with the walks
    # that do get there.
    unreached = []
    for e, mn, mx in brush_ents:
        if e.get('classname') == 'trigger_changelevel':
            if not any(i in s_seen for i in stand.in_box(mn, mx)):
                how = []
                if any(i in c_seen for i in crouch.in_box(mn, mx)):
                    how.append('crouching')
                if any(i in climb_of for i in stand.in_box(mn, mx)):
                    how.append('climbing')
                unreached.append(e.get('map', '?') + (' (%s)' % ', '.join(how) if how else ''))

    return {
        'map': name,
        'unreached_exits': sorted(unreached),
        'seeds': nseeds,
        'stand_intervals': len(stand.iv),
        'crouch_intervals': len(crouch.iv),
        'stand_reached': len(s_seen),
        'crouch_reached': len(c_seen),
        'areas': areas,
        'pushables': pushables,
    }


def _job(args):
    name, src, data, step, objsizes = args
    try:
        r = survey_bsp(name, data, step, objsizes)
    except (struct.error, ValueError) as exc:
        raise ValueError(f'{src}: {name}: {exc}') from exc
    r['source'] = src
    return r


# --------------------------------------------------------------- output

def fmt_table(results, min_cells):
    lines = []
    for r in results:
        shown = [a for a in r['areas'] if a['entities'] or a['cells'] >= min_cells]
        lines.append('%s  (%s)  seeds=%d  areas: %d shown of %d  pushables: %d'
                     % (r['map'], r['source'], r['seeds'], len(shown), len(r['areas']),
                        len(r['pushables'])))
        if r['unreached_exits']:
            lines.append('  exits not reached standing: ' + ', '.join(r['unreached_exits']))
        for a in shown:
            lines.append('  %-8s %-5s cells=%-5d entry=%s box=%s..%s'
                         % (a['class'], a['kind'], a['cells'], a['entry'], a['mins'], a['maxs']))
            for l in a['entities']:
                lines.append('      ' + l)
        for p in r['pushables']:
            lines.append('  pushable %s h=%d %s..%s' % (p['label'], p['height'], p['mins'], p['maxs']))
    return '\n'.join(lines)


def fmt_md(results, min_cells):
    lines = ['| map | class | kind | cells | entry (x y feet-z) | entities |',
             '|---|---|---|---|---|---|']
    for r in results:
        shown = [a for a in r['areas'] if a['entities'] or a['cells'] >= min_cells]
        if not shown:
            lines.append('| %s | none | | | | |' % r['map'])
        for a in shown:
            e = a['entry']
            lines.append('| %s | %s | %s | %d | %s | %s |' % (
                r['map'], a['class'], a['kind'], a['cells'],
                '%g %g %g' % tuple(e) if e else '', '<br>'.join(a['entities']) or ''))
        for x in r['unreached_exits']:
            lines.append('| %s | %s | exit not reached standing | | | trigger_changelevel %s |'
                         % (r['map'], 'check' if x.endswith(')') else 'model', x))
    return '\n'.join(lines)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('inputs', nargs='+', help='PAK archives or .bsp files, later ones win')
    ap.add_argument('--map', help='comma list of map names')
    ap.add_argument('--step', type=int, default=8, help='column spacing (default 8)')
    ap.add_argument('--jobs', type=int, default=1)
    ap.add_argument('--gamecode', help='comma list of .hc directories for obj_* sizes '
                    '(default: gamecode/hc/h2 and portals in this tree)')
    ap.add_argument('--min-cells', type=int, default=16,
                    help='hide entity-free areas smaller than this (default 16)')
    ap.add_argument('--format', choices=('table', 'json', 'md'), default='table')
    a = ap.parse_args(argv)
    if a.step < 1:
        ap.error('--step must be positive')
    if a.jobs < 1:
        ap.error('--jobs must be positive')
    if a.min_cells < 0:
        ap.error('--min-cells must be nonnegative')
    only = None if a.map is None else {name.strip().lower() for name in a.map.split(',')}
    if only and '' in only:
        ap.error('--map requires nonempty map names')
    try:
        maps = collect_maps(a.inputs, only)
    except (OSError, ValueError) as exc:
        ap.error(str(exc))
    if only and (missing := only.difference(maps)):
        ap.error('map not found: ' + ', '.join(sorted(missing)))
    objsizes = object_sizes(a.gamecode.split(',') if a.gamecode else default_gamecode())
    jobs = [(n, s, d, a.step, objsizes) for n, (s, d) in sorted(maps.items())]
    try:
        if a.jobs > 1:
            with ProcessPoolExecutor(a.jobs) as ex:
                results = list(ex.map(_job, jobs))
        else:
            results = [_job(j) for j in jobs]
    except ValueError as exc:
        ap.error(str(exc))
    if a.format == 'json':
        print(json.dumps(results, indent=1))
    elif a.format == 'md':
        print(fmt_md(results, a.min_cells))
    else:
        print(fmt_table(results, a.min_cells))
    return 0


if __name__ == '__main__':
    sys.exit(main())
