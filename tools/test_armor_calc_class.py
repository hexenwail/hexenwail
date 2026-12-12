#!/usr/bin/env python3
"""armor_calc in HexenWorld (hw, siege) reads each class's own four armor
values (#731, jsHexen2-progs 27e0dda and 9662622).

ClassArmorProtection holds four values per class (amulet, bracer,
breastplate, helmet).  Raven's armor_calc indexed it
[playerclass - 1 + piece], so every class but the Paladin read a mix of
other classes' values.  The fix indexes [(playerclass - 1) * 4 + piece].

The tables do not line up with the class numbers one to one:
  hw     16 values: Paladin, Crusader, Necromancer, Assassin.  The Demoness
         (class 5) has no block and reads the Assassin's, as portals'
         table (its Succubus block is the Assassin's values) and the
         status bar (sbar.c, the same AC as the Assassin) give her.
  siege  20 values: the same four, then the Dwarf (class 6).  The
         Demoness (class 5) reads the Assassin's, as in hw.
Any other class reads the Paladin's block: an array index out of range is
a progs error, which ends the game.

This test runs the compiled armor_calc from each image, in the interpreter
tools/test_hcc_two_calls.py uses (its array reads check the bounds as
pr_exec.c does), for each class wearing each piece alone, then all four,
and checks the damage the armor takes: protection * damage.  It also
checks the image's table holds the values below, so a test that passes is
about the indexing and not a changed table.

Usage:
  test_armor_calc_class.py PROGS.DAT...

Pass hw/hwprogs.dat and siege/hwprogs.dat; the tree is taken from the
image's directory name.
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
TARG = 1
DAMAGE = 100.0
ARMOR = 100.0       # each piece's points: more than any hit here takes
PIECES = ("armor_amulet", "armor_bracer", "armor_breastplate", "armor_helmet")

PALADIN = (0.05, 0.10, 0.25, 0.15)
CRUSADER = (0.15, 0.05, 0.10, 0.25)
NECROMANCER = (0.25, 0.15, 0.05, 0.10)
ASSASSIN = (0.10, 0.15, 0.25, 0.05)
DWARF = (0.00, 0.10, 0.50, 0.25)

# Per tree: the table in damage.hc, and class number -> the four values that
# class should get.  Classes 0 and one past the last are out of range.
TREES = {
    "hw": {
        "table": PALADIN + CRUSADER + NECROMANCER + ASSASSIN,
        "classes": {
            0: PALADIN, 1: PALADIN, 2: CRUSADER, 3: NECROMANCER,
            4: ASSASSIN, 5: ASSASSIN, 6: PALADIN, -1: PALADIN,
        },
    },
    "siege": {
        "table": PALADIN + CRUSADER + NECROMANCER + ASSASSIN + DWARF,
        "classes": {
            0: PALADIN, 1: PALADIN, 2: CRUSADER, 3: NECROMANCER,
            4: ASSASSIN, 5: ASSASSIN, 6: DWARF, 7: PALADIN, -1: PALADIN,
        },
    },
}
NAMES = {0: "class 0", 1: "Paladin", 2: "Crusader", 3: "Necromancer",
         4: "Assassin", 5: "Demoness", 6: "Dwarf", 7: "class 7",
         -1: "class -1"}


def bits(x):
    return struct.unpack("<i", struct.pack("<f", x))[0]


def f32(x):
    return two_calls.f32(x)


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

    def table(self):
        """ClassArmorProtection as the image holds it: the array
        armor_calc's first FETCH_GBL_F reads (the images are built with
        -on, which drops the global's name).  The word before an hcc array
        is its last index."""
        p = self.p
        fetch = OPS.index("FETCH_GBL_F")
        pc = p.functions[p.funcbyname["armor_calc"]][0]
        while p.statements[pc][0] != fetch:
            if p.statements[pc][0] == OPS.index("DONE"):
                raise SystemExit("%s: armor_calc reads no array" % self.path)
            pc += 1
        a = p.statements[pc][1]
        vm = two_calls.VM(p)
        n = vm.g[a - 1] + 1
        return [vm.f(a + i) for i in range(n)]

    def armor_calc(self, playerclass, worn):
        """armor_calc(targ, DAMAGE) for a level-0 player of `playerclass`
        wearing the pieces in `worn`; its result."""
        vm = two_calls.VM(self.p)
        vm.world_is_readonly = True
        vm.g[self.glob["world"]] = 0
        vm.ents[(TARG, self.fld["playerclass"])] = bits(float(playerclass))
        vm.ents[(TARG, self.fld["level"])] = bits(0.0)
        for piece in worn:
            vm.ents[(TARG, self.fld[piece])] = bits(ARMOR)
        vm.g[OFS_PARM0] = TARG
        vm.setf(OFS_PARM0 + 3, DAMAGE)
        vm.call(self.p.funcbyname["armor_calc"])
        return vm.f(OFS_RETURN)


def want(values, worn):
    """The damage the armor takes, summed in the order armor_calc adds,
    in float as the VM does."""
    total = 0.0
    for piece, x in zip(PIECES, values):
        if piece in worn:
            total = f32(total + f32(x))
    return f32(total * DAMAGE)


def check(img, tree):
    """Yield a failure string for each case that goes wrong."""
    spec = TREES[tree]
    got = img.table()
    exp = [f32(x) for x in spec["table"]]
    if got != exp:
        yield "ClassArmorProtection is %s, want %s" % (got, exp)
        return
    for cls, values in spec["classes"].items():
        cases = [(p,) for p in PIECES] + [PIECES]
        for worn in cases:
            label = "%s, %s" % (NAMES[cls],
                                "all four" if len(worn) == 4 else worn[0])
            try:
                res = img.armor_calc(cls, worn)
            except two_calls.VMError as e:
                yield "%s: VM error: %s" % (label, e)
                continue
            w = want(values, worn)
            if abs(res - w) > 1e-4:
                yield "%s: armor takes %g of %g, want %g" % (
                    label, res, DAMAGE, w)


def tree_of(path):
    tree = Path(path).parent.name
    if tree not in TREES:
        raise SystemExit("%s: tree %r is not one of %s"
                         % (path, tree, ", ".join(TREES)))
    return tree


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    failed = 0
    for path in argv[1:]:
        img = Image(path)
        for why in check(img, tree_of(path)):
            failed += 1
            print("FAIL %s: armor_calc, %s" % (path, why))
    if failed:
        print("%d failure(s)" % failed)
        return 1
    print("PASS (%d images)" % (len(argv) - 1))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
