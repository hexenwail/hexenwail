#!/usr/bin/env python3
"""Behaviour checks for jsHexen2-progs changes ported into h2 and portals.

Each case runs a compiled function from the images given, in the
interpreter tools/test_hcc_two_calls.py uses (pr_exec.c's opcodes), with
the builtins it reaches stubbed, and checks what it wrote.  Running the
code rather than matching statement patterns means any correct way of
writing the change passes.  A function an image does not have (h2's
progs.dat has no rider.hc; only portals has the Tempest Staff or a thrown
torch) is skipped for that image.

Sync of 2026-12-13 (jsHexen2-progs 9b682a6..fbbfb36):

  Torch light (0245829, 7caf329).  DropTorchBlaze is the one place the
  torch gives up its light, from DimTorch, KillTorch and throw_torch.  It
  acts only while the player has a torch (AFL_TORCH or EF_TORCHLIGHT), so
  another effect's EF_BRIGHTLIGHT on a player without one is left alone.
  It drops a BRIGHT the torch left without its EF_TORCHLIGHT bit (a save
  from before 660f17b, where EF_TORCHLIGHT was 6), even in a save made
  after the torch dimmed and in throw_torch, which used to clear AFL_TORCH
  first.  It leaves BRIGHT on while an invincible Paladin's glow, the
  firing Sunstaff or a lit Tempest Staff charge shares it; the charge then
  owns the light (lefty cleared) and turns it off on release.
  sunstaff_deselect drops the Sunstaff's BRIGHT when a weapon switch cuts
  the firing loop short, unless a blazing torch owns it.

  Snake (8a79edd).  wake_effect does nothing for a snake with no health
  left, and no longer spawns an entity it never uses or removes.

  Rider exit (01294a9).  In single player, rider_eol leaves a dead player
  on the death screen instead of starting the intermission to the next
  hub.  Coop, deathmatch and a Rider with no destination map (the endings)
  go on as before.

Usage:
  test_jsp_sync_fixes.py PROGS.DAT...

Pass the three single-player images: data1/progs.dat, data1/progs2.dat
and portals/progs.dat.  Not hw/hwprogs.dat or siege/hwprogs.dat:
HexenWorld game code is frozen for server compatibility (#767).
"""

from pathlib import Path
import re
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from qcdis import Progs  # noqa: E402
import test_hcc_two_calls as two_calls  # noqa: E402

OFS_RETURN = two_calls.OFS_RETURN
OFS_PARM0 = two_calls.OFS_PARM0
WORLD, SELF, OTHER = 0, 1, 2


def constants():
    """Values from constant.hc, by name: portals is built with -on, which
    drops the names from the image.  h2 and portals agree on every one
    used here; the test refuses to run if they do not."""
    want = ("EF_BRIGHTLIGHT EF_DIMLIGHT EF_TORCHLIGHT AFL_TORCH "
            "ART_INVINCIBILITY ART_INVISIBILITY CLASS_PALADIN DEAD_DEAD "
            "DAMAGE_YES FL_ALIVE CLASS_CRUSADER IT_WEAPON3 ACT_ATTACK "
            "MOVETYPE_TOSS SOLID_BBOX SOLID_TRIGGER SOLID_NOT").split()
    got = {}
    for tree in ("h2", "portals"):
        text = (ROOT / "gamecode/hc" / tree / "constant.hc").read_text(errors="replace")
        vals = {}
        for name in want:
            m = re.search(r"^\s*float\s+%s\s*=\s*([0-9.]+)\s*;" % name, text, re.M)
            if not m:
                raise SystemExit("%s/constant.hc: no %s" % (tree, name))
            vals[name] = float(m.group(1))
        if got and got != vals:
            raise SystemExit("h2 and portals constant.hc disagree: %s, %s" % (got, vals))
        got = vals
    return got


def frames(path):
    """$frame name -> index, in declaration order, as hcc numbers them."""
    names = []
    for line in path.read_text(errors="replace").splitlines():
        if line.startswith("$frame"):
            names += line.split()[1:]
    return {n: i for i, n in enumerate(names)}


C = constants()
LW = frames(ROOT / "gamecode/hc/portals/lightwp.hc")
EF_BRIGHT, EF_DIM, EF_TORCH = C["EF_BRIGHTLIGHT"], C["EF_DIMLIGHT"], C["EF_TORCHLIGHT"]

# QC functions run as stubs: they only record that they were called.
STUB_FUNCS = ("CreateGreySmoke", "snake_wake", "snake_sleep",
              "FreezeAllEntities", "W_SetCurrentAmmo")


def bits(x):
    return struct.unpack("<i", struct.pack("<f", x))[0]


def flt(i):
    return struct.unpack("<f", struct.pack("<i", i))[0]


class SyncVM(two_calls.VM):
    def __init__(self, img):
        super().__init__(img.p)
        self.img = img
        self.world_is_readonly = True
        self.builtins = {-fn[0]: img.p.string(fn[4])
                         for fn in img.p.functions if fn[0] < 0}
        self.stubs = {img.p.funcbyname[n]: n for n in STUB_FUNCS
                      if n in img.p.funcbyname}
        self.called = []
        self.cvars = {}
        self.next_ent = 10
        self.real_vectors = False   # makevectors sets v_forward/right/up
        self.origins = []           # setorigin calls: (entity, vector)
        self.linked_solid = {}      # solidity at the last engine relink
        self.trace_fractions = []   # trace_fraction of each trace, then 1.0

    def vec(self, ofs):
        return [self.f(ofs + i) for i in range(3)]

    def setvec(self, ofs, v):
        for i in range(3):
            self.setf(ofs + i, v[i])

    def makevectors(self, ang):
        """mathlib.c AngleVectors, into the v_* globals."""
        import math
        p, y, r = (math.radians(a) for a in ang)
        sp, cp, sy, cy, sr, cr = (math.sin(p), math.cos(p), math.sin(y),
                                  math.cos(y), math.sin(r), math.cos(r))
        self.setvec(self.img.glob["v_forward"], [cp * cy, cp * sy, -sp])
        self.setvec(self.img.glob["v_right"], [-sr * sp * cy + cr * sy,
                                               -sr * sp * sy - cr * cy, -sr * cp])
        self.setvec(self.img.glob["v_up"], [cr * sp * cy + sr * sy,
                                            cr * sp * sy - sr * cy, cr * cp])

    def call(self, fnum, depth=0):
        if fnum in self.stubs:
            self.called.append(self.stubs[fnum])
            return
        super().call(fnum, depth)

    def builtin(self, num):
        name = self.builtins.get(num)
        self.called.append(name)
        if name in ("setmodel", "setsize", "setorigin"):
            ent = self.g[OFS_PARM0]
            self.linked_solid[ent] = self.img.getf(self, ent, "solid")
        if name == "spawn":
            self.next_ent += 1
            self.g[OFS_RETURN] = self.next_ent
        elif name == "find":
            start, fld = self.g[OFS_PARM0], self.g[OFS_PARM0 + 3]
            match = self.p.string(self.g[OFS_PARM0 + 6])
            ents = sorted({e for e, _ in self.ents if e > start})
            self.g[OFS_RETURN] = next(
                (e for e in ents
                 if self.p.string(self.ents.get((e, fld), 0)) == match), WORLD)
        elif name == "cvar":
            self.setf(OFS_RETURN, self.cvars.get(self.s(OFS_PARM0), 0.0))
        elif name in ("advanceweaponframe", "AdvanceFrame"):
            self.setf(OFS_RETURN, 0.0)      # WF_NORMAL_ADVANCE
        elif name == "makevectors" and self.real_vectors:
            self.makevectors(self.vec(OFS_PARM0))
        elif name == "setorigin":
            self.origins.append((self.g[OFS_PARM0], self.vec(OFS_PARM0 + 3)))
        elif name in ("traceline", "tracearea"):
            self.setf(self.img.glob["trace_fraction"], self.trace_fractions.pop(0)
                      if self.trace_fractions else 1.0)
            for g in ("trace_allsolid", "trace_startsolid"):
                self.setf(self.img.glob[g], 0.0)
        elif name == "vlen":
            self.setf(OFS_RETURN, sum(c * c for c in self.vec(OFS_PARM0)) ** 0.5)
        elif name == "normalize":
            v = self.vec(OFS_PARM0)
            n = sum(c * c for c in v) ** 0.5
            self.setvec(OFS_RETURN, [c / n for c in v] if n else [0.0] * 3)
        elif name in ("sound", "stopSound", "makevectors", "WriteByte", "dprint",
                      "remove", "dprintf", "setmodel", "setsize", "vectoangles"):
            pass
        else:
            raise two_calls.VMError("builtin %r (#%d) is not stubbed" % (name, num))


class Image:
    def __init__(self, path):
        self.path = path
        self.p = p = Progs(path)
        self.glob = {}
        for _t, ofs, s in p.globaldefs:
            self.glob.setdefault(p.string(s), ofs)
        self.fld = {}
        for _t, ofs, s in p.fielddefs:
            self.fld.setdefault(p.string(s), ofs)
        self.strings = p.buf[p.ofs_str:p.ofs_str + p.n_str]

    def string_ofs(self, text):
        i = self.strings.find(b"\0" + text.encode() + b"\0")
        if i < 0:
            raise SystemExit("%s: no string %r" % (self.path, text))
        return i + 1

    def has(self, *names):
        return all(n in self.p.funcbyname for n in names)

    def vm(self):
        vm = SyncVM(self)
        vm.g[self.glob["self"]] = SELF
        vm.g[self.glob["world"]] = WORLD
        vm.setf(self.glob["time"], 10.0)
        return vm

    def setf(self, vm, e, name, x):
        vm.ents[(e, self.fld[name])] = bits(x)

    def getf(self, vm, e, name):
        return flt(vm.ents.get((e, self.fld[name]), 0))

    def sets(self, vm, e, name, text):
        vm.ents[(e, self.fld[name])] = self.string_ofs(text) if text else 0

    def setv(self, vm, e, name, v):
        for i in range(3):
            vm.ents[(e, self.fld[name] + i)] = bits(v[i])

    def setent(self, vm, e, name, target):
        vm.ents[(e, self.fld[name])] = target

    def setfn(self, vm, e, name, func):
        vm.ents[(e, self.fld[name])] = self.p.funcbyname[func]

    def run(self, vm, func, parm0=None):
        if parm0 is not None:
            vm.g[OFS_PARM0] = parm0
        vm.call(self.p.funcbyname[func])


def expect(bad, label, got, want):
    if got != want:
        bad.append("%s %g, want %g" % (label, got, want))


# ---- torch ----------------------------------------------------------------

def torch_cases(img):
    """Yield (name, failure or None)."""

    def case(name, func, player, want_effects, extra=None, parm0=None):
        if not img.has(func):
            return None
        vm = img.vm()
        img.sets(vm, SELF, "classname", "player")
        img.setf(vm, SELF, "effects", player.get("effects", 0.0))
        img.setf(vm, SELF, "artifact_flags", player.get("flags", 0.0))
        img.setf(vm, SELF, "artifact_active", player.get("active", 0.0))
        img.setf(vm, SELF, "playerclass", player.get("class", 2.0))
        img.setf(vm, SELF, "weaponframe", player.get("frame", 0.0))
        img.setf(vm, SELF, "lefty", player.get("lefty", 0.0))
        if "weapon" in player:
            img.setfn(vm, SELF, "th_weapon", player["weapon"])
        try:
            img.run(vm, func, parm0)
        except two_calls.VMError as e:
            return name, "VM error: %s" % e
        bad = []
        expect(bad, "effects", img.getf(vm, SELF, "effects"), want_effects)
        if extra:
            extra(vm, bad)
        return name, "; ".join(bad) or None

    def no_torch_flag(vm, bad):
        expect(bad, "artifact_flags", img.getf(vm, SELF, "artifact_flags"), 0.0)

    def lefty_cleared(vm, bad):
        expect(bad, "lefty", img.getf(vm, SELF, "lefty"), 0.0)

    torch = C["AFL_TORCH"]
    blaze = EF_DIM + EF_BRIGHT + EF_TORCH
    legacy = EF_DIM + EF_BRIGHT              # BRIGHT, no EF_TORCHLIGHT
    paladin = {"class": C["CLASS_PALADIN"], "active": C["ART_INVINCIBILITY"]}
    cases = [
        case("DimTorch, blazing torch", "DimTorch",
             {"effects": blaze, "flags": torch}, EF_DIM),
        case("DimTorch, old save's BRIGHT", "DimTorch",
             {"effects": legacy, "flags": torch}, EF_DIM),
        case("KillTorch, old save's BRIGHT after the dim", "KillTorch",
             {"effects": legacy, "flags": torch}, 0.0, no_torch_flag),
        case("KillTorch, no torch: another effect's BRIGHT stays", "KillTorch",
             {"effects": EF_BRIGHT}, EF_BRIGHT),
        case("DimTorch, invincible Paladin keeps the glow", "DimTorch",
             dict(paladin, effects=blaze, flags=torch), EF_DIM + EF_BRIGHT),
        case("DimTorch, firing Sunstaff keeps its light", "DimTorch",
             {"effects": blaze, "flags": torch, "weapon": "sunstaff_fire_loop"},
             EF_DIM + EF_BRIGHT),
    ]
    if img.has("lightning_fire_normal"):
        cases += [
            case("DimTorch, lit Tempest charge takes the light", "DimTorch",
                 {"effects": blaze, "flags": torch, "lefty": 1.0,
                  "weapon": "lightning_fire_normal", "frame": LW["normal5"]},
                 EF_DIM + EF_BRIGHT, lefty_cleared),
            case("DimTorch, Tempest held between balls takes the light", "DimTorch",
                 {"effects": blaze, "flags": torch, "lefty": 1.0,
                  "weapon": "lightning_fire_normal", "frame": LW["fidle3"]},
                 EF_DIM + EF_BRIGHT, lefty_cleared),
            case("DimTorch, dark Tempest loop", "DimTorch",
                 {"effects": blaze, "flags": torch,
                  "weapon": "lightning_fire_normal", "frame": LW["normal16"]},
                 EF_DIM),
        ]
    if img.has("throw_torch"):
        cases += [
            case("throw_torch, old save's BRIGHT", "throw_torch",
                 {"effects": legacy, "flags": torch}, 0.0, no_torch_flag,
                 parm0=OTHER),
            case("throw_torch, blazing torch", "throw_torch",
                 {"effects": blaze, "flags": torch}, 0.0, no_torch_flag,
                 parm0=OTHER),
        ]
    if img.has("sunstaff_deselect", "sunstaff_fire_loop"):
        cases += [
            case("sunstaff_deselect mid-fire drops the staff's light",
                 "sunstaff_deselect",
                 {"effects": EF_BRIGHT, "weapon": "sunstaff_fire_loop"}, 0.0),
            case("sunstaff_deselect mid-fire, blazing torch keeps it",
                 "sunstaff_deselect",
                 {"effects": EF_BRIGHT + EF_TORCH + EF_DIM, "flags": torch,
                  "weapon": "sunstaff_fire_loop"}, EF_BRIGHT + EF_TORCH + EF_DIM),
            case("sunstaff_deselect at rest leaves BRIGHT",
                 "sunstaff_deselect",
                 {"effects": EF_BRIGHT, "weapon": "sunstaff_select"}, EF_BRIGHT),
        ]
    for c in cases:
        if c is not None:
            yield c


# ---- snake ----------------------------------------------------------------

def snake_cases(img):
    if not img.has("wake_effect"):
        return

    def case(name, health, colormap, check):
        vm = img.vm()
        img.setf(vm, SELF, "health", health)
        img.setf(vm, SELF, "colormap", colormap)
        img.setfn(vm, SELF, "use", "wake_effect")
        try:
            img.run(vm, "wake_effect")
        except two_calls.VMError as e:
            return name, "VM error: %s" % e
        bad = []
        if "spawn" in vm.called:
            bad.append("spawned an entity")
        check(vm, bad)
        return name, "; ".join(bad) or None

    def c_dead(vm, bad):
        if vm.called:
            bad.append("called %s" % ", ".join(vm.called))
        expect(bad, "colormap", img.getf(vm, SELF, "colormap"), 3.0)

    def c_wakes(vm, bad):
        if "snake_wake" not in vm.called:
            bad.append("snake_wake not called")
        expect(bad, "colormap", img.getf(vm, SELF, "colormap"), 0.0)
        expect(bad, "takedamage", img.getf(vm, SELF, "takedamage"), C["DAMAGE_YES"])

    def c_sleeps(vm, bad):
        if "snake_sleep" not in vm.called:
            bad.append("snake_sleep not called")
        expect(bad, "colormap", img.getf(vm, SELF, "colormap"), 3.0)

    yield case("wake_effect, no health left", 0.0, 3.0, c_dead)
    yield case("wake_effect, negative health", -40.0, 3.0, c_dead)
    yield case("wake_effect, asleep: wakes", 1200.0, 3.0, c_wakes)
    yield case("wake_effect, awake: sleeps", 1200.0, 0.0, c_sleeps)


# ---- rider exit -----------------------------------------------------------

def rider_cases(img):
    if not img.has("rider_eol"):
        return

    def case(name, deadflag, coop, has_map, want_intermission):
        vm = img.vm()
        img.setf(vm, SELF, "count", 1.0)
        img.sets(vm, SELF, "classname", "rider_death")
        # Any non-empty string will do for a destination map.
        img.sets(vm, SELF, "map", "player" if has_map else "")
        img.sets(vm, OTHER, "classname", "player")
        img.setf(vm, OTHER, "deadflag", deadflag)
        vm.setf(img.glob["coop"], coop)
        vm.cvars["registered"] = 1.0
        try:
            img.run(vm, "rider_eol")
        except two_calls.VMError as e:
            return name, "VM error: %s" % e
        bad = []
        expect(bad, "intermission_running",
               vm.f(img.glob["intermission_running"]), want_intermission)
        return name, "; ".join(bad) or None

    dead = C["DEAD_DEAD"]
    yield case("rider_eol, single player, dead: stays on the death screen",
               dead, 0.0, True, 0.0)
    yield case("rider_eol, single player, alive: intermission", 0.0, 0.0, True, 1.0)
    yield case("rider_eol, coop, dead: intermission", dead, 1.0, True, 1.0)
    yield case("rider_eol, no destination map, dead: intermission",
               dead, 0.0, False, 1.0)


# ---- golem ground (7d6e538) -------------------------------------------------

def golem_cases(img):
    """GolemCheckSolidGround counts the four probes that find ground.  Its
    counter was declared "float numSolid = 4", which hcc initialises once,
    at load.  That was benign (GitHub #793): pr_exec.c saves a function's
    locals on entry and restores them on return, so every call still
    started at 4.  Upstream now assigns it in the body (7d6e538).  This
    holds the behaviour either way: consecutive calls do not share a count."""
    if not img.has("GolemCheckSolidGround"):
        return
    vm = img.vm()
    img.setv(vm, SELF, "size", (48.0, 48.0, 100.0))
    results = []
    try:
        for fractions in ([1.0] * 4, [0.5] * 4, [0.5] * 4):
            vm.trace_fractions = list(fractions)
            img.run(vm, "GolemCheckSolidGround")
            results.append(vm.f(OFS_RETURN))
    except two_calls.VMError as e:
        yield "GolemCheckSolidGround", "VM error: %s" % e
        return
    yield ("GolemCheckSolidGround, over a gap: no ground",
           None if results[0] == 0.0 else "returned %g, want 0" % results[0])
    yield ("GolemCheckSolidGround, then on ground: ground (counter reset)",
           None if results[1] == 1.0 else "returned %g, want 1" % results[1])
    yield ("GolemCheckSolidGround, on ground again: ground",
           None if results[2] == 1.0 else "returned %g, want 1" % results[2])


# ---- Eidolon's rider paths (e02759c, 51d62a3) --------------------------------

def riderpath_cases(img):
    """riderpath_findbest picks the linked path nearest Eidolon's enemy.  A
    path with no exits, or an exit naming a path that does not exist, used
    to remove(self): Eidolon vanished.  Now he stays, guarding the arena,
    and a broken link is skipped in favour of a good one."""
    if not img.has("riderpath_findbest"):
        return
    PATH_A, PATH_B, PATH_C, ENEMY = 3, 4, 5, 6

    def case(name, links, want, ids=None):
        vm = img.vm()
        img.setv(vm, SELF, "origin", (0.0, 0.0, 0.0))
        img.setv(vm, SELF, "mins", (-16.0, -16.0, 0.0))
        img.setv(vm, SELF, "maxs", (16.0, 16.0, 56.0))
        img.setv(vm, SELF, "size", (32.0, 32.0, 56.0))
        img.setent(vm, SELF, "goalentity", ENEMY)
        img.setv(vm, ENEMY, "origin", (1000.0, 0.0, 0.0))
        ids = ids or {PATH_A: 1.0, PATH_B: 2.0, PATH_C: 3.0}
        where = {PATH_A: (0.0, 0.0, 0.0), PATH_B: (500.0, 0.0, 0.0),
                 PATH_C: (900.0, 0.0, 0.0)}
        for e, pid in ids.items():
            img.sets(vm, e, "classname", "rider_path")
            img.setf(vm, e, "path_id", pid)
            img.setv(vm, e, "origin", where[e])
        for i, nxt in enumerate(links, 1):
            img.setf(vm, PATH_A, "next_path_%d" % i, nxt)
        try:
            img.run(vm, "riderpath_findbest", PATH_A)
        except two_calls.VMError as e:
            return name, "VM error: %s" % e
        bad = []
        if "remove" in vm.called:
            bad.append("removed Eidolon")
        got = vm.g[OFS_RETURN]
        if got != want:
            bad.append("chose entity %d, want %d" % (got, want))
        return name, "; ".join(bad) or None

    yield case("riderpath_findbest, dead end: Eidolon stays", [], WORLD)
    yield case("riderpath_findbest, broken link only: Eidolon stays", [9.0], WORLD)
    yield case("riderpath_findbest, broken link then a good one: takes it",
               [9.0, 2.0], PATH_B)
    yield case("riderpath_findbest, two exits: the one nearer the enemy",
               [2.0, 3.0], PATH_C)


# ---- Medusa's snakes (ac72b7e) -------------------------------------------------

def medusa_cases(img):
    """MedusaAttacks fires three snakes, offset up, right and left of her
    eyes.  The first offset, v_up*12, was evaluated before anything had
    called makevectors for her, so it used the last entity's v_up."""
    if not img.has("MedusaAttacks", "FireSnakeArrow"):
        return
    vm = img.vm()
    vm.real_vectors = True
    TARGET = 3
    img.setf(vm, SELF, "monster_stage", 3.0)            # MEDUSA_SNAKES
    img.setv(vm, SELF, "angles", (0.0, 90.0, 0.0))      # facing +y
    img.setv(vm, SELF, "origin", (0.0, 0.0, 0.0))
    img.setv(vm, SELF, "view_ofs", (0.0, 0.0, 53.0))
    img.setent(vm, SELF, "goalentity", TARGET)
    img.setent(vm, SELF, "enemy", TARGET)
    img.setv(vm, TARGET, "origin", (0.0, 500.0, 0.0))
    vm.setvec(img.glob["v_up"], [1.0, 0.0, 0.0])        # another entity's
    try:
        img.run(vm, "MedusaAttacks")
    except two_calls.VMError as e:
        yield "MedusaAttacks, snakes", "VM error: %s" % e
        return
    shots = [v for e, v in vm.origins if e != SELF]
    if len(shots) != 3:
        yield "MedusaAttacks, three snakes", "%d setorigin calls" % len(shots)
        return
    # eyes (0 0 53) + v_forward*8 (0 8 0) + offset; v_right facing +y is +x
    want = [(0.0, 8.0, 65.0), (12.0, 8.0, 53.0), (-12.0, 8.0, 53.0)]
    for label, got, w in zip(("up", "right", "left"), shots, want):
        off = max(abs(a - b) for a, b in zip(got, w))
        yield ("MedusaAttacks, %s snake starts at her own %s" % (label, label),
               None if off < 0.01 else "at %s, want %s" % (
                   tuple(round(c, 2) for c in got), w))


def tornado_cases(img):
    for fraction in (0.25, 1.0):
        vm = img.vm()
        vm.trace_fractions = [fraction]
        img.setv(vm, OTHER, "absmax", [32, 0, 56])
        img.run(vm, "storm_reaches", OTHER)
        got = vm.f(OFS_RETURN)
        yield ("storm contact, fraction %g" % fraction,
               None if got == (fraction == 1) else "reachable %g" % got)

    for kind, alive, movement, priority in (
            ("fixed scenery", 0, 0, 0),
            ("loose object", 0, C["MOVETYPE_TOSS"], 1),
            ("living target", C["FL_ALIVE"], C["MOVETYPE_TOSS"], 2)):
        vm = img.vm()
        img.setent(vm, SELF, "owner", 3)
        img.setf(vm, SELF, "scale", 1)
        img.setf(vm, OTHER, "takedamage", C["DAMAGE_YES"])
        img.setf(vm, OTHER, "health", 10)
        img.setf(vm, OTHER, "solid", C["SOLID_BBOX"])
        img.setf(vm, OTHER, "flags2", alive)
        img.setf(vm, OTHER, "movetype", movement)
        vm.g[OFS_PARM0 + 3] = OTHER
        img.run(vm, "tornado_priority", SELF)
        got = vm.f(OFS_RETURN)
        yield ("tornado priority: " + kind,
               None if got == priority else "priority %g, want %g" % (got, priority))

    for point, hull in ((0.5, 1.0), (1.0, 0.5), (1.0, 1.0)):
        vm = img.vm()
        vm.trace_fractions = [point, hull]
        dest = [8.0, 0.0, 72.0]
        vm.setvec(OFS_PARM0 + 3, dest)
        img.run(vm, "tornado_place", OTHER)
        want = [(OTHER, dest)] if point == hull == 1 else []
        yield ("tornado passenger, point %g hull %g" % (point, hull),
               None if vm.origins == want else "setorigin calls %s" % vm.origins)


def restore_weapon_cases(img):
    for state in (0, C["ACT_ATTACK"]):
        vm = img.vm()
        vm.stubs[img.p.funcbyname["ClassChangeWeapon"]] = "ClassChangeWeapon"
        img.setf(vm, SELF, "health", 100)
        img.setf(vm, SELF, "playerclass", C["CLASS_CRUSADER"])
        img.setf(vm, SELF, "weapon", C["IT_WEAPON3"])
        img.setf(vm, SELF, "oldweapon", C["IT_WEAPON3"])
        img.setf(vm, SELF, "act_state", state)
        img.setf(vm, SELF, "button0", 1)
        img.setf(vm, SELF, "attack_finished", 11)
        img.sets(vm, SELF, "model", "models/crusader.mdl")
        img.sets(vm, SELF, "weaponmodel", "models/meteor.mdl")
        img.setfn(vm, SELF, "th_weapon", "meteor_ready_loop")
        img.run(vm, "JSH2_RestoreWeapon")
        redraw = "ClassChangeWeapon" in vm.called
        if state == C["ACT_ATTACK"]:
            yield "interrupted attack redraws", None if redraw else "did not redraw"
        else:
            ready = (not redraw and not img.getf(vm, SELF, "button0")
                     and img.getf(vm, SELF, "attack_finished") == 11)
            yield "idle Meteor keeps recovery", None if ready else "redrew or lost saved input state"


def trigger_cases(img):
    vm = img.vm()
    vm.g[img.glob["other"]] = OTHER
    vm.stubs[img.p.funcbyname["T_Damage"]] = "T_Damage"
    img.setf(vm, OTHER, "takedamage", C["DAMAGE_YES"])
    img.setf(vm, OTHER, "health", 100)
    img.setf(vm, SELF, "wait", 1)
    for func, expected in (("InitTrigger", "SOLID_TRIGGER"), ("hurt_touch", "SOLID_NOT"),
                           ("hurt_on", "SOLID_TRIGGER")):
        img.run(vm, func)
        linked = vm.linked_solid.get(SELF)
        yield (func + " links as " + expected,
               None if linked == C[expected] else "linked solid: %r" % linked)


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    failed = ran = 0
    for path in argv[1:]:
        img = Image(path)
        for gen in (torch_cases, snake_cases, rider_cases, golem_cases,
                    riderpath_cases, medusa_cases, tornado_cases, restore_weapon_cases,
                    trigger_cases):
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
