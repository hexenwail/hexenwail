#!/usr/bin/env python3
"""fish_follow writes only through leaders that are still fish (#759),
and fish_friends walks only chains of fish, in h2 and portals.

A school fish follows self.goalentity and, now and then, that leader's own
leader.  Raven's fish_follow took the hop and wrote fish_leader_count on
both entities before it checked that either was still a fish.  A freed
leader's slot is reused by any entity half a second later (ED_Alloc),
and fish_leader_count shares its .union slot with the player's
camera_time (entity.hc), so the "+= 1" and "-= 1" landed on whatever
owned the slot.  The bored branch wrote the same way.

Since the jsHexen2-progs 2b2a1c9 sync (2026-12-13), a fish whose leader
is no longer a fish leaves the school before the bored roll, so it goes
back to the move stage and looks for a new leader, bored roll or not.
That sync also stops a fish from following itself: a leader that is the
fish itself is dropped, and a hop to the leader's leader is not taken
when that is the fish itself (two fish following each other).

fish_friends picks a leader near the fish, but not one whose chain of
leaders leads back to the fish itself.  Raven's walk up that chain went
through any entity's goalentity, so two monsters fighting each other
(each one's goalentity is the other) looped it until the runaway limit,
a Host_Error.  It now stops at the first entity that is not a live fish,
and gives up on a chain of fish longer than 64 (a cycle).  The cases run
the compiled fish_friends with findradius stubbed to return a fixed list.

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

Pass the three single-player images: data1/progs.dat, data1/progs2.dat
and portals/progs.dat.  Not hw/hwprogs.dat or siege/hwprogs.dat: HexenWorld
game code is frozen for server compatibility (#767) and keeps Raven's
fish_follow and fish_friends, which fail these cases by design.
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
        self.radius = []        # what findradius returns, in order
        self.chain = None       # the .chain field offset, set by Image.vm

    def builtin(self, num):
        name = self.builtins.get(num)
        if name == "findradius":
            # As pr_cmds.c: link the list through .chain, world-terminated.
            nxt = WORLD
            for e in reversed(self.radius):
                self.ents[(e, self.chain)] = nxt
                nxt = e
            self.g[OFS_RETURN] = nxt
        elif name == "AdvanceFrame":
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
        self.str_spider = string_ofs("monster_spider")

    def vm(self):
        vm = FishVM(self.p)
        vm.chain = self.fld["chain"]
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

    def monster(self, vm, e, goal):
        # A monster that is not a fish, fighting another: goal is its enemy.
        vm.ents[(e, self.fld["classname"])] = self.str_spider
        self.setf(vm, e, "modelindex", 1.0)
        self.sete(vm, e, "goalentity", goal)

    def run(self, vm, rand):
        two_calls.RANDOM = rand
        vm.call(self.p.funcbyname["fish_follow"])

    def friends(self, vm, near):
        """Run fish_friends with findradius returning `near`; its result."""
        vm.radius = near
        vm.call(self.p.funcbyname["fish_friends"])
        return vm.f(OFS_RETURN)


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
    # code subtracts 1 from the player's camera_time.  The fish leaves the
    # school before the bored roll (jsHexen2-progs 2b2a1c9), so it goes back
    # to the move stage, not the bored one.
    def s_leader_reused(vm):
        follower(vm, OTHER)
        img.player(vm, OTHER)

    def c_leader_reused_bored(vm):
        bad = []
        if img.getf(vm, OTHER, "camera_time") != CAMERA_TIME:
            bad.append("player camera_time %g" % img.getf(vm, OTHER, "camera_time"))
        if img.gete(vm, SELF, "goalentity") != WORLD:
            bad.append("goalentity not cleared")
        if img.getf(vm, SELF, "monster_stage") != FISH_STAGE_MOVE:
            bad.append("stage %g, want move" % img.getf(vm, SELF, "monster_stage"))
        return "; ".join(bad) or None

    # The fish follows itself (a reused slot can make one).  Old code hops
    # to its own goalentity, itself, and keeps swimming at its own origin.
    def s_self_leader(vm):
        follower(vm, SELF)
        img.setf(vm, SELF, "fish_leader_count", 1.0)

    def c_self_leader(vm):
        bad = []
        if img.gete(vm, SELF, "goalentity") != WORLD:
            bad.append("goalentity %d, want world" % img.gete(vm, SELF, "goalentity"))
        if img.getf(vm, SELF, "monster_stage") != FISH_STAGE_MOVE:
            bad.append("stage %g, want move" % img.getf(vm, SELF, "monster_stage"))
        if img.getf(vm, SELF, "fish_leader_count") != 1.0:
            bad.append("own count %g" % img.getf(vm, SELF, "fish_leader_count"))
        return "; ".join(bad) or None

    # Two fish following each other: the leader's leader is the fish
    # itself.  Old code hops to itself and then follows itself.
    def s_grand_is_self(vm):
        follower(vm, LEADER)
        img.fish(vm, LEADER, leader=SELF, count=1.0)

    def c_grand_is_self(vm):
        bad = []
        if img.gete(vm, SELF, "goalentity") != LEADER:
            bad.append("goalentity %d, want the leader" % img.gete(vm, SELF, "goalentity"))
        if img.getf(vm, LEADER, "fish_leader_count") != 1.0:
            bad.append("leader count %g" % img.getf(vm, LEADER, "fish_leader_count"))
        if img.getf(vm, SELF, "fish_leader_count") != 0.0:
            bad.append("own count %g" % img.getf(vm, SELF, "fish_leader_count"))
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
        if img.getf(vm, SELF, "monster_stage") != FISH_STAGE_BORED:
            bad.append("stage %g, want bored" % img.getf(vm, SELF, "monster_stage"))
        return "; ".join(bad) or None

    yield case("leader's leader is a reused slot", FOLLOW, s_grand_reused, c_grand_reused)
    yield case("leader is a reused slot, bored", BORED, s_leader_reused, c_leader_reused_bored)
    yield case("leader is a reused slot with a goal", FOLLOW, s_leader_reused_goal, c_leader_reused_goal)
    yield case("leader's leader is a fish: hop", FOLLOW, s_hop, c_hop)
    yield case("leader's leader is a freed fish", FOLLOW, s_grand_freed, c_grand_freed)
    yield case("leader is a freed fish", FOLLOW, s_leader_freed, c_leader_freed)
    yield case("live leader, bored", BORED, s_bored, c_bored)
    yield case("leader is the fish itself", FOLLOW, s_self_leader, c_self_leader)
    yield case("leader's leader is the fish itself", FOLLOW, s_grand_is_self, c_grand_is_self)


# fish_friends entities, past fish_follow's.  ITEM is the fish findradius
# finds; LONE a fish with no leader; SCHOOL the first of a run of fish.
ITEM, LONE, M1, M2, F1, F2, SCHOOL = 5, 6, 7, 8, 9, 10, 20
LONG_SCHOOL = 40        # a real school is a few fish; 40 is far past it
FISH_WALK_CAP = 64      # the step cap in fish_friends (fish.hc, every tree)


def friends_scenarios(img):
    """Yield (name, failure or None) for each fish_friends case."""

    def case(name, near, setup, want_leader, counts):
        """Run fish_friends from SELF, a fish with no leader, with
        findradius returning `near`.  Want it to take `want_leader` (WORLD
        for none) and leave the fish_leader_count of each entity in
        `counts` at the value given."""
        vm = img.vm()
        img.fish(vm, SELF)
        setup(vm)
        try:
            got = img.friends(vm, near)
        except two_calls.VMError as e:
            return name, "VM error: %s" % e
        bad = []
        if got != float(want_leader != WORLD):
            bad.append("returned %g" % got)
        if img.gete(vm, SELF, "goalentity") != want_leader:
            bad.append("goalentity %d, want %d"
                       % (img.gete(vm, SELF, "goalentity"), want_leader))
        for e, want in counts.items():
            if img.getf(vm, e, "fish_leader_count") != want:
                bad.append("entity %d count %g, want %g"
                           % (e, img.getf(vm, e, "fish_leader_count"), want))
        return name, "; ".join(bad) or None

    # ITEM follows a monster fighting another monster, each the other's
    # goalentity.  Old code walked M1, M2, M1, ... to the runaway limit.
    def s_monsters(vm):
        img.fish(vm, ITEM, leader=M1)
        img.monster(vm, M1, M2)
        img.monster(vm, M2, M1)

    # ITEM and F1 are fish following each other, a cycle a reused slot can
    # make.  The step cap refuses ITEM; LONE, next in the list, is taken.
    def s_fish_cycle(vm):
        img.fish(vm, ITEM, leader=F1)
        img.fish(vm, F1, leader=ITEM, count=1.0)
        img.fish(vm, LONE)

    # A school: ITEM -> F1 -> F2.  SELF joins it at ITEM.
    def s_school(vm):
        img.fish(vm, ITEM, leader=F1)
        img.fish(vm, F1, leader=F2, count=1.0)
        img.fish(vm, F2, count=1.0)

    # ITEM's school is led by SELF: following ITEM would make a cycle.
    def s_led_by_self(vm):
        img.fish(vm, ITEM, leader=F1)
        img.fish(vm, F1, leader=SELF, count=1.0)

    # ITEM follows a removed fish: ED_Free zeroes modelindex but leaves
    # classname and goalentity, here SELF.  The stale goalentity says
    # nothing about ITEM's school, so the walk stops there and SELF joins
    # ITEM (which drops its dead leader on its next fish_follow).
    def s_freed_in_chain(vm):
        img.fish(vm, ITEM, leader=F1)
        img.fish(vm, F1, leader=SELF, modelindex=0.0, count=1.0)

    # A long school of live fish: ITEM's leader chain is n fish long and
    # ends at world.  Joined below the step cap, refused at it.
    def long_school(n):
        def setup(vm):
            img.fish(vm, ITEM, leader=SCHOOL)
            for e in range(SCHOOL, SCHOOL + n):
                last = e == SCHOOL + n - 1
                img.fish(vm, e, leader=WORLD if last else e + 1, count=1.0)
        return setup

    yield case("fish_friends, leader's chain is two monsters fighting",
               [ITEM], s_monsters, ITEM, {ITEM: 1.0})
    yield case("fish_friends, leader's chain is a cycle of fish",
               [ITEM, LONE], s_fish_cycle, LONE,
               {ITEM: 0.0, F1: 1.0, LONE: 1.0})
    yield case("fish_friends, a school", [ITEM], s_school, ITEM,
               {ITEM: 1.0, F1: 1.0, F2: 1.0})
    yield case("fish_friends, a school led by self", [ITEM], s_led_by_self,
               WORLD, {ITEM: 0.0, F1: 1.0, SELF: 0.0})
    yield case("fish_friends, leader's chain runs into a removed fish",
               [ITEM], s_freed_in_chain, ITEM, {ITEM: 1.0, F1: 1.0})
    yield case("fish_friends, a school of %d" % LONG_SCHOOL, [ITEM],
               long_school(LONG_SCHOOL), ITEM,
               {ITEM: 1.0, SCHOOL: 1.0, SCHOOL + LONG_SCHOOL - 1: 1.0})
    # The cap exactly: fish_friends stops after FISH_WALK_CAP steps, so a
    # chain one short of it is still joined and one at it is refused.
    yield case("fish_friends, a chain of %d fish (cap - 1)" % (FISH_WALK_CAP - 1),
               [ITEM], long_school(FISH_WALK_CAP - 1), ITEM,
               {ITEM: 1.0, SCHOOL: 1.0})
    yield case("fish_friends, a chain of %d fish (the cap)" % FISH_WALK_CAP,
               [ITEM], long_school(FISH_WALK_CAP), WORLD,
               {ITEM: 0.0, SCHOOL: 1.0})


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
        for name, why in friends_scenarios(img):
            if why:
                failed += 1
                print("FAIL %s: %s: %s" % (path, name, why))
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
