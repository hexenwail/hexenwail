#!/usr/bin/env python3
"""The Medusa's thrown head must fly clear of walls and always come to rest.

Bug (Discord, 2026-12-15): the head of a decapitated or gibbed Medusa could
stay stuck in a wall or on a slope, spinning forever.

Cause, in h2's MedusaThrowHead (gamecode/hc/h2/medusa.hc): the head had a
+-3 box.  That is 6 units wide, past the 3-unit point-hull cutoff, so the
engine moved it with hull 3, the 32x32x28 half-player hull, laid from its
mins corner (SV_HullForEntity, engine/rust/src/world_hull.rs).  It was spawned
at absmax, the corner of the Medusa's 56-wide box.  So it often started
inside a nearby wall that pointcontents(origin) could not see, never moved,
and spun.  Portal of Praevus already fixes this: the head flies as a point
(zero size, hull HULL_POINT) from her centre line, inside her own box
(shortened by 18 for the lost head), and takes its +-3 hit box
once it rests.  h2 now does the same.

Both trees: toss physics stops a MOVETYPE_BOUNCE entity only on a floor
(plane normal z above 0.7).  A head bouncing in a crease of two steep faces
never lands, so MedusaHeadDying looped its frames with the head spinning.
Stop it after two frame cycles (6 s) within four units of one spot, not
while it is still travelling on a long low-gravity throw.

Each case runs the compiled function in the interpreter
tools/test_jsp_sync_fixes.py uses, with OP_CSTATE added.

Usage:
  test_medusa_head.py PROGS.DAT...

Pass data1/progs.dat, data1/progs2.dat and portals/progs.dat.  Not hw or
siege, which are frozen for server compatibility (#767).
"""

from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import test_hcc_two_calls as two_calls  # noqa: E402
from test_jsp_sync_fixes import (Image, SyncVM, OFS_RETURN, OFS_PARM0,  # noqa: E402
                                 SELF, bits, flt)

HX_FRAME_TIME = 0.05        # quakedef.h
HULL_POINT = 1.0
SOLID_NOT, SOLID_BBOX = 0.0, 2.0
CONTENT_EMPTY, CONTENT_SOLID = -1.0, -2.0
FL_ONGROUND = 512
HEAD = 20


class HeadVM(SyncVM):
    def __init__(self, img):
        super().__init__(img)
        self.contents = CONTENT_EMPTY
        self.sizes = []                 # setsize calls: (entity, mins, maxs)
        self.fstack = []
        for n in ("chunk_death",):
            if n in img.p.funcbyname:
                self.stubs[img.p.funcbyname[n]] = n

    def call(self, fnum, depth=0):
        self.fstack.append(fnum)
        try:
            super().call(fnum, depth)
        finally:
            self.fstack.pop()

    def fld(self, e, name, i=0):
        return (e, self.img.fld[name] + i)

    def cstate(self, start, end):
        """pr_exec.c OP_CSTATE, increment case only (start <= end here)."""
        img = self.img
        e = self.g[img.glob["self"]]
        self.ents[self.fld(e, "nextthink")] = bits(
            self.f(img.glob["time"]) + HX_FRAME_TIME)
        self.ents[self.fld(e, "think")] = self.fstack[-1]
        wrapped = 0.0
        frame = flt(self.ents.get(self.fld(e, "frame"), 0))
        if frame < start or frame > end:
            frame = start
        else:
            frame += 1
            if frame > end:
                wrapped, frame = 1.0, start
        self.ents[self.fld(e, "frame")] = bits(frame)
        self.setf(img.glob["cycle_wrapped"], wrapped)

    def builtin(self, num):
        name = self.builtins.get(num)
        if name == "pointcontents":
            self.called.append(name)
            self.setf(OFS_RETURN, self.contents)
        elif name == "setsize":
            self.called.append(name)
            e = self.g[OFS_PARM0]
            mins, maxs = self.vec(OFS_PARM0 + 3), self.vec(OFS_PARM0 + 6)
            self.sizes.append((e, mins, maxs))
            for i in range(3):
                self.ents[self.fld(e, "mins", i)] = bits(mins[i])
                self.ents[self.fld(e, "maxs", i)] = bits(maxs[i])
                self.ents[self.fld(e, "size", i)] = bits(maxs[i] - mins[i])
        elif name == "setorigin":
            super().builtin(num)
            e, v = self.origins[-1]
            for i in range(3):
                self.ents[self.fld(e, "origin", i)] = bits(v[i])
        else:
            super().builtin(num)


def getv(img, vm, e, name):
    return tuple(flt(vm.ents.get((e, img.fld[name] + i), 0)) for i in range(3))


def head_vm(img):
    vm = HeadVM(img)
    img.setv(vm, HEAD, "velocity", (40.0, 0.0, -5.0))
    img.setv(vm, HEAD, "avelocity", (100.0, 200.0, 300.0))
    vm.g[img.glob["self"]] = HEAD
    vm.g[img.glob["world"]] = 0
    vm.setf(img.glob["time"], 10.0)
    return vm


def think_of(img, vm, e):
    return vm.ents.get((e, img.fld["think"]), 0)


def throw_cases(img):
    if not img.has("MedusaThrowHead"):
        return
    for contents, want_solid in ((CONTENT_EMPTY, SOLID_BBOX), (CONTENT_SOLID, SOLID_NOT)):
        vm = HeadVM(img)
        vm.g[img.glob["self"]] = SELF
        vm.setf(img.glob["time"], 10.0)
        vm.contents = contents
        img.setv(vm, SELF, "origin", (100.0, 200.0, 0.0))
        img.setv(vm, SELF, "mins", (-28.0, -28.0, 0.0))
        img.setv(vm, SELF, "maxs", (28.0, 28.0, 56.0))
        img.setv(vm, SELF, "absmin", (72.0, 172.0, 0.0))
        img.setv(vm, SELF, "absmax", (128.0, 228.0, 56.0))
        try:
            img.run(vm, "MedusaThrowHead")
        except two_calls.VMError as e:
            yield "MedusaThrowHead", "VM error: %s" % e
            return
        head = vm.g[img.glob["newmis"]]
        tag = "contents %g" % contents
        hull = img.getf(vm, head, "hull")
        yield ("MedusaThrowHead (%s): head flies with the point hull" % tag,
               None if hull == HULL_POINT else "hull %g, want %g (size picks hull 3)" % (hull, HULL_POINT))
        size = getv(img, vm, head, "size")
        yield ("MedusaThrowHead (%s): head flies with zero size" % tag,
               None if size == (0.0, 0.0, 0.0) else "size %s" % (size,))
        org = getv(img, vm, head, "origin")
        yield ("MedusaThrowHead (%s): head starts on her centre line, inside her own box" % tag,
               None if org == (100.0, 200.0, 23.0) else "origin %s, want (100, 200, 23)" % (org,))
        solid = img.getf(vm, head, "solid")
        yield ("MedusaThrowHead (%s): head solid" % tag,
               None if solid == want_solid else "solid %g, want %g" % (solid, want_solid))


def dying_cases(img):
    if not img.has("MedusaHeadDying", "MedusaHeadDead"):
        return
    dying, dead = img.p.funcbyname["MedusaHeadDying"], img.p.funcbyname["MedusaHeadDead"]

    def run(vm, frame):
        img.setf(vm, HEAD, "frame", frame)
        img.run(vm, "MedusaHeadDying")

    # A long throw resets the timeout, even if it passes through the
    # same spot at the end of each frame cycle.
    vm = head_vm(img)
    for tick in range(181):
        img.setv(vm, HEAD, "origin", (0.0, 0.0, float(tick % 60)))
        run(vm, 46 + tick % 60)
    yield ("MedusaHeadDying: long throw stays airborne",
           None if getv(img, vm, HEAD, "velocity") == (40.0, 0.0, -5.0)
           and not vm.sizes else "stopped a moving head")

    # A bouncing head that never gets farther than four units does stop.
    for aflag in (0.0, 1.0):
        vm = head_vm(img)
        img.setf(vm, HEAD, "aflag", aflag)
        tag = "aflag %g" % aflag
        try:
            for tick in range(121):
                img.setv(vm, HEAD, "origin", (float(tick % 5), 0.0, 0.0))
                run(vm, 46 + tick % 60)
                if tick == 30:
                    mid = getv(img, vm, HEAD, "velocity")
                elif tick == 119:
                    before = getv(img, vm, HEAD, "velocity")
        except two_calls.VMError as e:
            yield "MedusaHeadDying (%s)" % tag, "VM error: %s" % e
            continue
        yield ("MedusaHeadDying (%s): still moving mid-cycle is left alone" % tag,
               None if mid == (40.0, 0.0, -5.0) else "velocity %s" % (mid,))
        yield ("MedusaHeadDying (%s): not stopped before two full cycles" % tag,
               None if before == (40.0, 0.0, -5.0) else "velocity %s" % (before,))
        vel = getv(img, vm, HEAD, "velocity")
        avel = getv(img, vm, HEAD, "avelocity")
        flags = int(img.getf(vm, HEAD, "flags"))
        yield ("MedusaHeadDying (%s): still moving after two cycles stops" % tag,
               None if vel == (0.0, 0.0, 0.0) and avel == (0.0, 0.0, 0.0)
               and flags & FL_ONGROUND else
               "velocity %s, avelocity %s, flags %d" % (vel, avel, flags))
        size = getv(img, vm, HEAD, "size")
        yield ("MedusaHeadDying (%s): stopped head gets its 6x6x6 hit box" % tag,
               None if size == (6.0, 6.0, 6.0) else "size %s" % (size,))
        if not aflag:
            yield ("MedusaHeadDying: stopped head opens its eyes (MedusaHeadDead)",
                   None if think_of(img, vm, HEAD) == dead else "think is still %d" % think_of(img, vm, HEAD))

    # Coming to rest by itself resets the count and lands as before.
    vm = head_vm(img)
    try:
        run(vm, 105.0)
        img.setv(vm, HEAD, "velocity", (0.0, 0.0, 0.0))
        run(vm, 60.0)
    except two_calls.VMError as e:
        yield "MedusaHeadDying, landing", "VM error: %s" % e
        return
    cnt = img.getf(vm, HEAD, "cnt")
    yield ("MedusaHeadDying: a head at rest lands normally",
           None if think_of(img, vm, HEAD) == dead and img.getf(vm, HEAD, "solid") == SOLID_BBOX
           else "think %d, solid %g" % (think_of(img, vm, HEAD), img.getf(vm, HEAD, "solid")))
    yield ("MedusaHeadDying: a head at rest clears the count",
           None if cnt == 0.0 else "cnt %g" % cnt)

    # Inside a wall it still bursts.
    vm = head_vm(img)
    vm.contents = CONTENT_SOLID
    try:
        run(vm, 60.0)
    except two_calls.VMError as e:
        yield "MedusaHeadDying, in solid", "VM error: %s" % e
        return
    yield ("MedusaHeadDying: a head inside a wall bursts",
           None if "chunk_death" in vm.called else "chunk_death not called")


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    failed = ran = 0
    for path in argv[1:]:
        img = Image(path)
        for gen in (throw_cases, dying_cases):
            for name, why in gen(img):
                ran += 1
                if why:
                    failed += 1
                    print("FAIL %s: %s: %s" % (path, name, why))
    if failed:
        print("%d failure(s) of %d cases" % (failed, ran))
        return 1
    if not ran:
        print("FAIL: no case ran")
        return 1
    print("PASS (%d cases, %d images)" % (ran, len(argv) - 1))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
