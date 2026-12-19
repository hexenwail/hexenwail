#!/usr/bin/env python3
"""tools/crouch_survey.py finds what only Hexen II's crouch reaches (#1203).

The survey reads a map's own clip hulls, so this builds small Hexen II
BSPs (version 29, eight-hull models) from boxes, with clip hulls 1 and 3
made the way qbsp makes them (every solid brush grown by the hull's box)
and a
hull 0 with water, and checks what the survey says about each:

  - a 48-unit tunnel to a room with a level exit and a puzzle piece: that
    room is gated ("check"), and the entry is at the tunnel;
  - the same tunnel 64 units high: nothing is gated;
  - a 40-unit alcove with an item: a crawl space holding it, its
    crouched feet on the floor;
  - a door that opens upward leaving a 40-unit gap: the room behind is
    gated; the same door opening fully: nothing;
  - a ledge 70 units up: out of reach, then a climb area once a barrel
    stands below it, from the obj_barrel size in the gamecode, and an exit
    up there is marked reached climbing;
  - a start at the bottom of a pool whose edge is 16 units above the
    water: the swim and the water jump reach the room above, whose exit is
    not reported unreachable;
  - a teleporter into an otherwise sealed room: reached.

Then mutants of crouch_survey.py's model (the hulls, the jump, the water
jump, door travel, teleports, platforms) must each break a case.

  python3 tools/test_crouch_survey.py
  python3 tools/test_crouch_survey.py --no-mutants
"""
from pathlib import Path
import argparse
import importlib.util
import struct
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "tools" / "crouch_survey.py"

# clip box of each hull (sv_model.c), and its offset from the entity box
HULLS = {1: ((-16, -16, -24), (16, 16, 32)), 3: ((-16, -16, -12), (16, 16, 16))}
BIG = 4096.0


class Builder:
    """Axial BSP trees over boxes, written as a Hexen II BSP."""

    def __init__(self):
        self.planes, self.pidx = [], {}
        self.clipnodes, self.nodes, self.leafs = [], [], [(-2,)]   # leaf 0 solid

    def plane(self, axis, dist):
        k = (axis, dist)
        if k not in self.pidx:
            n = [0.0, 0.0, 0.0]
            n[axis] = 1.0
            self.pidx[k] = len(self.planes)
            self.planes.append((n, dist, axis))
        return self.pidx[k]

    def tree(self, boxes, default, region, clip):
        """boxes: (mins, maxs, contents), later ones win; returns a child
        number: clipnode index or contents for clip, node index or
        -(leaf+1) for hull 0."""
        live = [b for b in boxes if all(b[0][i] < region[1][i] and b[1][i] > region[0][i] for i in range(3))]
        for mn, mx, _ in live:
            for ax in range(3):
                for d in (mn[ax], mx[ax]):
                    if region[0][ax] < d < region[1][ax]:
                        hi = (tuple(d if i == ax else region[0][i] for i in range(3)), region[1])
                        lo = (region[0], tuple(d if i == ax else region[1][i] for i in range(3)))
                        p = self.plane(ax, d)
                        if clip:
                            idx = len(self.clipnodes)
                            self.clipnodes.append(None)
                            self.clipnodes[idx] = (p, self.tree(live, default, hi, clip),
                                                   self.tree(live, default, lo, clip))
                        else:
                            idx = len(self.nodes)
                            self.nodes.append(None)
                            self.nodes[idx] = (p, self.tree(live, default, hi, clip),
                                               self.tree(live, default, lo, clip))
                        return idx
        c = default
        mid = tuple((region[0][i] + region[1][i]) / 2 for i in range(3))
        for mn, mx, cont in live:
            if all(mn[i] <= mid[i] <= mx[i] for i in range(3)):
                c = cont
        if clip:
            return c
        self.leafs.append((c,))
        return -len(self.leafs)

    def write(self, models, entities):
        out = bytearray(4 + 15 * 8)
        lumps = [b""] * 15
        lumps[0] = entities.encode() + b"\0"
        lumps[1] = b"".join(struct.pack("<4fi", n[0], n[1], n[2], d, ax) for n, d, ax in self.planes)
        lumps[5] = b"".join(struct.pack("<ihh6h2H", p, a, b, 0, 0, 0, 0, 0, 0, 0, 0)
                            for p, a, b in self.nodes)
        lumps[9] = b"".join(struct.pack("<ihh", p, a, b) for p, a, b in self.clipnodes)
        lumps[10] = b"".join(struct.pack("<ii6h2H4B", c, -1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)
                             for (c,) in self.leafs)
        lumps[14] = b"".join(struct.pack("<9f8i3i", *mn, *mx, 0, 0, 0, *heads, 0, 0, 0)
                             for mn, mx, heads in models)
        struct.pack_into("<i", out, 0, 29)
        for i, data in enumerate(lumps):
            struct.pack_into("<ii", out, 4 + 8 * i, len(out), len(data))
            out += data
        return bytes(out)


def shrink(box, hull):
    cmn, cmx = HULLS[hull]
    return (tuple(box[0][i] - cmn[i] for i in range(3)), tuple(box[1][i] - cmx[i] for i in range(3)))


def grow(box, hull):
    cmn, cmx = HULLS[hull]
    return (tuple(box[0][i] - cmx[i] for i in range(3)), tuple(box[1][i] - cmn[i] for i in range(3)))


def solid_boxes(rooms, region):
    """region less the rooms, as boxes (a kd split on the rooms' faces)."""
    live = [r for r in rooms if all(r[0][i] < region[1][i] and r[1][i] > region[0][i] for i in range(3))]
    for mn, mx in live:
        for ax in range(3):
            for d in (mn[ax], mx[ax]):
                if region[0][ax] < d < region[1][ax]:
                    hi = (tuple(d if i == ax else region[0][i] for i in range(3)), region[1])
                    lo = (region[0], tuple(d if i == ax else region[1][i] for i in range(3)))
                    return solid_boxes(live, hi) + solid_boxes(live, lo)
    mid = tuple((region[0][i] + region[1][i]) / 2 for i in range(3))
    if any(all(mn[i] <= mid[i] <= mx[i] for i in range(3)) for mn, mx in live):
        return []
    return [region]


def make_map(rooms, water=(), entities=(), brushes=()):
    """rooms: open boxes; water: boxes of water; brushes: (classname,
    box, keys) brush entities, each its own model (solid inside)."""
    b = Builder()
    whole = ((-BIG,) * 3, (BIG,) * 3)
    heads = [0] * 8
    heads[0] = b.tree([(r[0], r[1], -1) for r in rooms] + [(w[0], w[1], -3) for w in water],
                      -2, whole, False)
    # qbsp's clip hulls: the open space a box of the hull's size fits in,
    # that is the world's bounds shrunk by it less every solid brush grown
    lo = tuple(min(r[0][i] for r in rooms) for i in range(3))
    hi = tuple(max(r[1][i] for r in rooms) for i in range(3))
    solids = solid_boxes(rooms, (lo, hi))
    for h in (1, 3):
        heads[h] = b.tree([shrink((lo, hi), h) + (-1,)] + [grow(sb, h) + (-2,) for sb in solids],
                          -2, whole, True)
    for h in (2, 4, 5, 6, 7):
        heads[h] = heads[1]
    models = [(lo, hi, heads)]
    ents = ['{\n"classname" "worldspawn"\n}']
    for cls, box, keys in brushes:
        mh = [0] * 8
        mh[0] = b.tree([(box[0], box[1], -2)], -1, whole, False)
        for h in (1, 3):
            mh[h] = b.tree([grow(box, h) + (-2,)], -1, whole, True)
        for h in (2, 4, 5, 6, 7):
            mh[h] = mh[1]
        models.append((box[0], box[1], mh))
        kv = dict(keys, classname=cls, model="*%d" % (len(models) - 1))
        ents.append("{\n" + "".join('"%s" "%s"\n' % kv_ for kv_ in kv.items()) + "}")
    for cls, origin, keys in entities:
        kv = dict(keys, classname=cls, origin="%g %g %g" % origin)
        ents.append("{\n" + "".join('"%s" "%s"\n' % kv_ for kv_ in kv.items()) + "}")
    return b.write(models, "\n".join(ents) + "\n")


START = ("info_player_start", (256, 256, 24), {})
ROOM_A = ((0, 0, 0), (512, 512, 128))


def tunnel_map(height):
    return make_map(
        [ROOM_A, ((512, 224, 0), (640, 288, height)), ((640, 0, 0), (1024, 512, 128))],
        entities=[START, ("puzzle_piece", (800, 256, 24), {"puzzle_id": "key"})],
        brushes=[("trigger_changelevel", ((900, 200, 0), (1000, 300, 128)), {"map": "next"})])


def alcove_map():
    return make_map([ROOM_A, ((200, 512, 0), (264, 640, 40))],
                    entities=[START, ("item_health", (232, 600, 8), {})])


def door_map(lip):
    # the doorway is open in the world; the door fills it and lifts by
    # its height less lip
    return make_map(
        [ROOM_A, ((512, 224, 0), (576, 288, 128)), ((576, 0, 0), (1024, 512, 128))],
        entities=[START, ("puzzle_piece", (800, 256, 24), {"puzzle_id": "key"})],
        brushes=[("func_door", ((512, 224, 0), (576, 288, 128)), {"angle": "-1", "lip": str(lip)})])


def ledge_map(barrel, exit_=False):
    ents = [START, ("wp_weapon2", (640, 256, 94), {})]
    if barrel:
        ents.append(("obj_barrel", (490, 256, 0), {}))
    brushes = [("trigger_changelevel", ((650, 200, 70), (750, 300, 200)), {"map": "next"})] if exit_ else []
    return make_map([((0, 0, 0), (512, 512, 256)), ((512, 0, 70), (768, 512, 256))],
                    entities=ents, brushes=brushes)


def pool_map():
    # start at the bottom of a pool; the room's floor is 16 over the water
    return make_map(
        [((0, 0, -128), (256, 512, 256)), ((256, 0, 0), (768, 512, 256))],
        water=[((0, 0, -128), (256, 512, -16))],
        entities=[("info_player_start", (128, 256, -104), {})],
        brushes=[("trigger_changelevel", ((600, 200, 0), (700, 300, 128)), {"map": "next"})])


def teleport_map():
    return make_map(
        [ROOM_A, ((1024, 0, 0), (1536, 512, 128))],
        entities=[START, ("info_teleport_destination", (1280, 256, 24), {"targetname": "t1"})],
        brushes=[("trigger_teleport", ((100, 100, 0), (200, 200, 64)), {"target": "t1"}),
                 ("trigger_changelevel", ((1400, 200, 0), (1500, 300, 128)), {"map": "next"})])


def load(path):
    spec = importlib.util.spec_from_file_location("crouch_survey_under_test", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def run_cases(cs):
    errs = []
    sizes = cs.object_sizes(cs.default_gamecode())
    if sizes.get("obj_barrel") != ((-13.0, -13.0, 0.0), (13.0, 13.0, 36.0)):
        errs.append("obj_barrel size from the gamecode is %r" % (sizes.get("obj_barrel"),))

    def survey(data, objs=None):
        return cs.survey_bsp("t", data, 8, objs)

    def areas(r, kind):
        return [a for a in r["areas"] if a["kind"] == kind]

    r = survey(tunnel_map(48))
    g = areas(r, "gated")
    if len(g) != 1 or g[0]["class"] != "check":
        errs.append("48-unit tunnel: want one gated 'check' area, got %r" % [(a['kind'], a['class']) for a in r['areas']])
    else:
        ents = " ".join(g[0]["entities"])
        if "trigger_changelevel" not in ents or "puzzle_piece" not in ents:
            errs.append("48-unit tunnel: the gated room should hold the exit and the piece: %s" % ents)
        e = g[0]["entry"]
        if not e or not (512 <= e[0] <= 640 + 16 and 224 <= e[1] <= 288):
            errs.append("48-unit tunnel: entry %r is not at the tunnel" % (e,))
    if r["unreached_exits"] != ["next (crouching)"]:
        errs.append("48-unit tunnel: the exit should be unreached standing: %r" % r["unreached_exits"])

    r = survey(tunnel_map(64))
    if areas(r, "gated") or areas(r, "crawl") or r["unreached_exits"]:
        errs.append("64-unit tunnel: nothing should be gated: %r" % r["areas"])

    r = survey(alcove_map())
    c = [a for a in areas(r, "crawl") if any(e.startswith("item_health") for e in a["entities"])]
    if len(c) != 1:
        errs.append("40-unit alcove: want one crawl space holding the item: %r" % r["areas"])
    elif c[0]["entry"] is None or c[0]["entry"][2] != 0 or c[0]["mins"][2] != 0:
        errs.append("40-unit alcove: the crouched feet should be on the floor: %r" % c[0])

    r = survey(door_map(88))
    if len(areas(r, "gated")) != 1:
        errs.append("door leaving a 40-unit gap: want the room behind gated: %r" % r["areas"])
    r = survey(door_map(8))
    if areas(r, "gated"):
        errs.append("door opening fully: nothing should be gated: %r" % r["areas"])

    r = survey(ledge_map(False), sizes)
    if areas(r, "climb") or areas(r, "gated"):
        errs.append("bare 70-unit ledge: nothing to climb on: %r" % r["areas"])
    r = survey(ledge_map(True, True), sizes)
    if r["unreached_exits"] != ["next (climbing)"]:
        errs.append("barrel under a 70-unit ledge: the exit up there is reached climbing: %r" % r["unreached_exits"])
    r = survey(ledge_map(True), sizes)
    cl = areas(r, "climb")
    if len(cl) != 1 or not any(e.startswith("wp_weapon2") for e in cl[0]["entities"]):
        errs.append("barrel under a 70-unit ledge: want one climb area with the weapon: %r" % r["areas"])

    r = survey(pool_map())
    if r["unreached_exits"] or r["areas"]:
        errs.append("pool: the swim and water jump should reach the exit: %r %r" % (r["unreached_exits"], r["areas"]))

    r = survey(teleport_map())
    if r["unreached_exits"] or r["areas"]:
        errs.append("teleporter: the sealed room should be reached: %r %r" % (r["unreached_exits"], r["areas"]))

    # the table and markdown writers take every result
    r = survey(tunnel_map(48))
    cs.fmt_table([dict(r, source="t")], 16)
    if "| t | check | gated |" not in cs.fmt_md([dict(r, source="t")], 16):
        errs.append("markdown table lacks the gated row")
    return errs


MUTANTS = [
    ("HULL_MINS_Z = {STAND_HULL: -24.0, CROUCH_HULL: -12.0}",
     "HULL_MINS_Z = {STAND_HULL: -24.0, CROUCH_HULL: -24.0}", "crouch feet read 12 units low"),
    ("STAND_HULL, CROUCH_HULL = 1, 3", "STAND_HULL, CROUCH_HULL = 1, 1", "the crouch walk uses hull 1"),
    ("JUMP, STEP, GAP = 45.0, 18.0, 128.0", "JUMP, STEP, GAP = 75.0, 18.0, 128.0", "a jump that clears 70 units"),
    ("            top = max(top, wt - WAIST + EYE)", "            pass", "no water jump"),
    ("        d = abs(sum(movedir[i] * size[i] for i in range(3))) - lip",
     "        d = abs(sum(movedir[i] * size[i] for i in range(3)))", "doors ignore lip"),
    ("            if e.get('classname') != 'trigger_teleport' or not e.get('target'):",
     "            if True:", "teleporters lead nowhere"),
    ("                        if a < top <= b:", "                        if False:", "no platforms"),
    ("        if j is not None and j in c_seen:\n            gated_ids.append(i)",
     "        if j is not None and j in c_seen and False:\n            gated_ids.append(i)", "nothing is ever gated"),
]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--no-mutants", action="store_true")
    a = ap.parse_args()
    errs = run_cases(load(SRC))
    if errs:
        print("FAIL:\n  " + "\n  ".join(errs))
        return 1
    print("ok: crouch_survey.py on the synthetic maps")
    if a.no_mutants:
        return 0
    src = SRC.read_text()
    bad = 0
    with tempfile.TemporaryDirectory() as tmp:
        for i, (old, new, why) in enumerate(MUTANTS):
            if src.count(old) != 1:
                print("MUTANT %d does not apply (%s)" % (i, why))
                bad += 1
                continue
            p = Path(tmp) / ("m%d" % i) / "tools" / "crouch_survey.py"
            p.parent.mkdir(parents=True)
            p.write_text(src.replace(old, new))
            mod = load(p)
            mod.default_gamecode = lambda: [str(ROOT / "gamecode/hc/h2")]
            try:
                caught = bool(run_cases(mod))
            except Exception:
                caught = True
            if not caught:
                print("MUTANT %d survived: %s" % (i, why))
                bad += 1
    if bad:
        return 1
    print("ok: all %d mutants caught" % len(MUTANTS))
    return 0


if __name__ == "__main__":
    sys.exit(main())
