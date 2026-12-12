#!/usr/bin/env python3
"""fish_follow writes only through leaders that are still fish (#759).

A school fish follows self.goalentity and, now and then, that leader's own
leader.  Raven's fish_follow took the hop and wrote fish_leader_count on
both entities before it checked that either was still a fish.  A freed
leader's slot is reused by any entity after 2 s, and fish_leader_count
shares its .union slot with the player's camera_time (entity.hc), so the
"+= 1" and "-= 1" landed on whatever owned the slot.  The bored branch
wrote the same way.

This test runs the compiled fish_follow from each image given, in the
interpreter tools/test_hcc_two_calls.py uses (pr_exec.c's opcodes, and
"assignment to world entity" as pr_exec.c raises it), against a small set
of entities, and checks what it wrote.  random() returns one value per
run, 0.07 for the follow path (past the 0.1 gate, not bored) and 0.01 for
the bored path.  Running the code rather than matching statement patterns
means any correct way of writing the fix passes.

It also checks mezzo_reflect_trig_touch, which #759 suspected of a
precedence slip: "!self.owner.flags2&FL_ALIVE" reads like C's
"(!flags2) & FL_ALIVE", but hcc parses the operand of "!" at
NOT_PRIORITY (4), which takes in "&" (2), as id's qcc did, so it is
"!(flags2 & FL_ALIVE)", which is what Raven meant.  The check pins that
compiled shape: a NOT_F of a BITAND of flags2, never a BITAND of a NOT_F.
The source is not changed, and would compile the same with the
parentheses.

Usage:
  test_fish_follow_leader.py PROGS.DAT...

Pass the h2 and portals images (data1/progs.dat, data1/progs2.dat,
portals/progs.dat).  hw and siege carry Raven's fish_follow without the
#758 leader test at all, and are not checked here.
"""

from pathlib import Path
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from qcdis import OPS, Progs  # noqa: E402
import test_hcc_two_calls as two_calls  # noqa: E402

OFS_RETURN = two_calls.OFS_RETURN
OFS_PARM0 = two_calls.OFS_PARM0
FISH_STAGE_MOVE = 1.0
FISH_STAGE_BORED = 3.0
FOLLOW, BORED = 0.07, 0.01
# Entity numbers.  0 is world.
WORLD, SELF, LEADER, GRAND, OTHER = 0, 1, 2, 3, 4
CAMERA_TIME = 100.0
# constant.hc.  By value: portals is built with -on, which drops its name.
FL_ALIVE = 8.0


def bits(x):
    return struct.unpack("<i", struct.pack("<f", x))[0]


def flt(i):
    return struct.unpack("<f", struct.pack("<i", i))[0]


class FishVM(two_calls.VM):
    def __init__(self, progs):
        super().__init__(progs)
        self.world_is_readonly = True
        self.builtins = {-fn[0]: progs.string(fn[4])
                         for fn in progs.functions if fn[0] < 0}

    def builtin(self, num):
        name = self.builtins.get(num)
        if name == "AdvanceFrame":
            self.setf(OFS_RETURN, 0.0)
        elif name == "vhlen":
            x, y, _ = self.v(OFS_PARM0)
            self.setf(OFS_RETURN, two_calls.f32((x * x + y * y) ** 0.5))
        else:
            raise two_calls.VMError("builtin %r (#%d) is not stubbed"
                                    % (name, num))


class Image:
    def __init__(self, path):
        self.p = p = Progs(path)
        self.glob = {}
        for _t, ofs, s in p.globaldefs:
            self.glob.setdefault(p.string(s), ofs)
        self.fld = {}
        for _t, ofs, s in p.fielddefs:
            self.fld.setdefault(p.string(s), ofs)
        strings = p.buf[p.ofs_str:p.ofs_str + p.n_str]

        def string_ofs(text):
            i = strings.find(b"\0" + text.encode() + b"\0")
            if i < 0:
                raise SystemExit("%s: no string %r" % (path, text))
            return i + 1

        self.str_fish = string_ofs("monster_fish")
        self.str_player = string_ofs("player")

    def vm(self):
        vm = FishVM(self.p)
        vm.g[self.glob["self"]] = SELF
        vm.g[self.glob["world"]] = WORLD
        vm.setf(self.glob["time"], 10.0)
        return vm

    def setf(self, vm, e, name, x):
        vm.ents[(e, self.fld[name])] = bits(x)

    def getf(self, vm, e, name):
        return flt(vm.ents.get((e, self.fld[name]), 0))

    def sete(self, vm, e, name, x):
        vm.ents[(e, self.fld[name])] = x

    def gete(self, vm, e, name):
        return vm.ents.get((e, self.fld[name]), 0)

    def fish(self, vm, e, leader=WORLD, modelindex=1.0, count=0.0):
        vm.ents[(e, self.fld["classname"])] = self.str_fish
        self.setf(vm, e, "modelindex", modelindex)
        self.sete(vm, e, "goalentity", leader)
        self.setf(vm, e, "fish_leader_count", count)
        for i, x in enumerate((float(e) * 10, 0.0, 0.0)):
            vm.ents[(e, self.fld["origin"] + i)] = bits(x)

    def player(self, vm, e, goal=WORLD):
        # A reused slot: not a fish, with a goalentity and a camera_time.
        vm.ents[(e, self.fld["classname"])] = self.str_player
        self.setf(vm, e, "modelindex", 1.0)
        self.sete(vm, e, "goalentity", goal)
        self.setf(vm, e, "camera_time", CAMERA_TIME)

    def run(self, vm, rand):
        two_calls.RANDOM = rand
        vm.call(self.p.funcbyname["fish_follow"])


def scenarios(img):
    """Yield (name, failure or None) for each fish_follow case."""

    def case(name, rand, setup, check):
        vm = img.vm()
        setup(vm)
        try:
            img.run(vm, rand)
        except two_calls.VMError as e:
            return name, "VM error: %s" % e
        return name, check(vm)

    def follower(vm, leader):
        img.fish(vm, SELF, leader=leader)
        img.setf(vm, SELF, "monster_stage", 2.0)

    # Leader is a fish; its leader's slot now holds a player.  Old code hops
    # to the player and adds 1 to its camera_time.
    def s_grand_reused(vm):
        follower(vm, LEADER)
        img.fish(vm, LEADER, leader=OTHER, count=1.0)
        img.player(vm, OTHER)

    def c_grand_reused(vm):
        bad = []
        if img.getf(vm, OTHER, "camera_time") != CAMERA_TIME:
            bad.append("player camera_time %g" % img.getf(vm, OTHER, "camera_time"))
        if img.gete(vm, SELF, "goalentity") != LEADER:
            bad.append("goalentity %d, want the leader" % img.gete(vm, SELF, "goalentity"))
        if img.getf(vm, LEADER, "fish_leader_count") != 1.0:
            bad.append("leader count %g" % img.getf(vm, LEADER, "fish_leader_count"))
        return "; ".join(bad) or None

    # The leader's slot now holds a player, and the fish gets bored.  Old
    # code subtracts 1 from the player's camera_time.
    def s_leader_reused(vm):
        follower(vm, OTHER)
        img.player(vm, OTHER)

    def c_leader_reused_bored(vm):
        bad = []
        if img.getf(vm, OTHER, "camera_time") != CAMERA_TIME:
            bad.append("player camera_time %g" % img.getf(vm, OTHER, "camera_time"))
        if img.gete(vm, SELF, "goalentity") != WORLD:
            bad.append("goalentity not cleared")
        if img.getf(vm, SELF, "monster_stage") != FISH_STAGE_BORED:
            bad.append("stage %g" % img.getf(vm, SELF, "monster_stage"))
        return "; ".join(bad) or None

    # The leader's slot holds a player chasing a fish.  Old code subtracts
    # 1 from the player and follows the player's goal.
    def s_leader_reused_goal(vm):
        follower(vm, OTHER)
        img.player(vm, OTHER, goal=GRAND)
        img.fish(vm, GRAND, count=0.0)

    def c_leader_reused_goal(vm):
        bad = []
        if img.getf(vm, OTHER, "camera_time") != CAMERA_TIME:
            bad.append("player camera_time %g" % img.getf(vm, OTHER, "camera_time"))
        if img.getf(vm, GRAND, "fish_leader_count") != 0.0:
            bad.append("player's goal count %g" % img.getf(vm, GRAND, "fish_leader_count"))
        if img.gete(vm, SELF, "goalentity") != WORLD:
            bad.append("goalentity %d, want world" % img.gete(vm, SELF, "goalentity"))
        if img.getf(vm, SELF, "monster_stage") != FISH_STAGE_MOVE:
            bad.append("stage %g, want move" % img.getf(vm, SELF, "monster_stage"))
        return "; ".join(bad) or None

    # Both are fish: the hop happens and both counts move.
    def s_hop(vm):
        follower(vm, LEADER)
        img.fish(vm, LEADER, leader=GRAND, count=1.0)
        img.fish(vm, GRAND, count=1.0)

    def c_hop(vm):
        bad = []
        if img.gete(vm, SELF, "goalentity") != GRAND:
            bad.append("goalentity %d, want the leader's leader" % img.gete(vm, SELF, "goalentity"))
        if img.getf(vm, LEADER, "fish_leader_count") != 0.0:
            bad.append("leader count %g, want 0" % img.getf(vm, LEADER, "fish_leader_count"))
        if img.getf(vm, GRAND, "fish_leader_count") != 2.0:
            bad.append("new leader count %g, want 2" % img.getf(vm, GRAND, "fish_leader_count"))
        seen = [flt(vm.ents.get((SELF, img.fld["monster_last_seen"] + i), 0)) for i in range(3)]
        if seen != [GRAND * 10.0, 0.0, 0.0]:
            bad.append("monster_last_seen %s" % seen)
        return "; ".join(bad) or None

    # The leader's leader is a freed fish (modelindex 0): no hop.
    def s_grand_freed(vm):
        follower(vm, LEADER)
        img.fish(vm, LEADER, leader=GRAND, count=1.0)
        img.fish(vm, GRAND, modelindex=0.0, count=5.0)

    def c_grand_freed(vm):
        bad = []
        if img.gete(vm, SELF, "goalentity") != LEADER:
            bad.append("goalentity %d, want the leader" % img.gete(vm, SELF, "goalentity"))
        if img.getf(vm, LEADER, "fish_leader_count") != 1.0:
            bad.append("leader count %g" % img.getf(vm, LEADER, "fish_leader_count"))
        if img.getf(vm, GRAND, "fish_leader_count") != 5.0:
            bad.append("freed fish count %g" % img.getf(vm, GRAND, "fish_leader_count"))
        return "; ".join(bad) or None

    # The leader is a freed fish: modelindex 0, classname still set.  The
    # follower lets it go.  Catches a leader test that drops the modelindex
    # half, as "ok = a == b && c" does in hcc ("=" binds with "&&").
    def s_leader_freed(vm):
        follower(vm, LEADER)
        img.fish(vm, LEADER, modelindex=0.0, count=1.0)

    def c_leader_freed(vm):
        bad = []
        if img.gete(vm, SELF, "goalentity") != WORLD:
            bad.append("goalentity %d, want world" % img.gete(vm, SELF, "goalentity"))
        if img.getf(vm, SELF, "monster_stage") != FISH_STAGE_MOVE:
            bad.append("stage %g, want move" % img.getf(vm, SELF, "monster_stage"))
        if img.getf(vm, LEADER, "fish_leader_count") != 1.0:
            bad.append("freed leader count %g" % img.getf(vm, LEADER, "fish_leader_count"))
        return "; ".join(bad) or None

    # A live leader, bored: its count drops by one.
    def s_bored(vm):
        follower(vm, LEADER)
        img.fish(vm, LEADER, count=1.0)

    def c_bored(vm):
        bad = []
        if img.getf(vm, LEADER, "fish_leader_count") != 0.0:
            bad.append("leader count %g, want 0" % img.getf(vm, LEADER, "fish_leader_count"))
        if img.gete(vm, SELF, "goalentity") != WORLD:
            bad.append("goalentity not cleared")
        return "; ".join(bad) or None

    yield case("leader's leader is a reused slot", FOLLOW, s_grand_reused, c_grand_reused)
    yield case("leader is a reused slot, bored", BORED, s_leader_reused, c_leader_reused_bored)
    yield case("leader is a reused slot with a goal", FOLLOW, s_leader_reused_goal, c_leader_reused_goal)
    yield case("leader's leader is a fish: hop", FOLLOW, s_hop, c_hop)
    yield case("leader's leader is a freed fish", FOLLOW, s_grand_freed, c_grand_freed)
    yield case("leader is a freed fish", FOLLOW, s_leader_freed, c_leader_freed)
    yield case("live leader, bored", BORED, s_bored, c_bored)


def mezzo_shape(img):
    """None if mezzo_reflect_trig_touch tests NOT_F(BITAND(flags2,
    FL_ALIVE)) and never BITAND(NOT_F(...), FL_ALIVE); else the reason.
    An image without the function (progs2.dat) passes."""
    p = img.p
    fn = p.funcbyname.get("mezzo_reflect_trig_touch")
    if fn is None:
        return None
    first = p.functions[fn][0]
    flags2 = img.fld["flags2"]
    op = {name: i for i, name in enumerate(OPS)}
    loaded = set()       # temporaries holding some entity's flags2
    masked = set()       # temporaries holding flags2 & FL_ALIVE
    nots = set()         # temporaries holding !x
    good = 0
    pc = first
    while True:
        o, a, b, c = p.statements[pc]
        if o == op["DONE"]:
            break
        add = None
        if o == op["LOAD_F"] and p.gint(b) == flags2:
            add = loaded
        elif o == op["BITAND"] and p.gfloat(b) == FL_ALIVE:
            if a in nots:
                return "statement %d masks a NOT_F with FL_ALIVE" % pc
            if a in loaded:
                add = masked
        elif o == op["NOT_F"]:
            good += a in masked
            add = nots
        # hcc reuses temporaries, so whatever c held before is gone.
        for s in (loaded, masked, nots):
            s.discard(c)
        if add is not None:
            add.add(c)
        pc += 1
    return None if good else "no NOT_F of (flags2 & FL_ALIVE)"


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    failed = 0
    for path in argv[1:]:
        img = Image(path)
        for name, why in scenarios(img):
            if why:
                failed += 1
                print("FAIL %s: fish_follow, %s: %s" % (path, name, why))
        why = mezzo_shape(img)
        if why:
            failed += 1
            print("FAIL %s: mezzo_reflect_trig_touch: %s" % (path, why))
    if failed:
        print("%d failure(s)" % failed)
        return 1
    print("PASS (%d images)" % (len(argv) - 1))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
