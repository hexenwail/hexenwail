#!/usr/bin/env python3
"""The HexenWorld freeze gate catches a change and lets a comment through
(GitHub #767).

gamecode/hc/hw and gamecode/hc/siege are frozen for server compatibility,
and the gamecode build checks each image against gamecode/fieldsets/
<tree>.frozen with tools/hw_freeze.py.  This compiles copies of the two
trees with the given hcc (the build's hcc-hw), edits them, and checks the
gate's verdict on each edit:

  pass  the trees as they are, comments added inside and between
        functions, whitespace, and a restamped ident.hc
  fail  a changed literal (fish_follow), #691's rings_active line put back
        (Use_RingFlight), #751's rename of imp_find_target's r2, which
        turned a global into a local, a vector literal changed to one that
        -oi stores in VEC_ORIGIN's global (head.hc, medusa.hc), a changed
        local initializer (world.hc), the y or z of a returned vector
        constant (check_axis_move in MG_AI.hc), a denormal literal whose
        bits equal an empty string's index (barrel.hc, assgren.hc,
        archer.hc's ai_run argument, allplay.hc's vector), and a new
        entity field;
        each failure must name what changed
  pair  two builds whose starteffect origin argument differs only in y
        and z must differ from each other (starteffect is a varargs
        builtin, so nothing types that argument)

With HCODE_ARCHIVE set to a checkout of sezero's uhexen2-hcode_archive, it
also compiles Raven's hw-0.15 and siege-0.15 sources and checks that
hw_freeze (with --loose-empty-strings, since Raven's "" is not at offset
0) finds no difference from Raven's shipped hwprogs.dat: the
normalization sees through a recompile, and this hcc compiles as Raven's
did.

With UHEXEN2_GAMEDATA set to an unpacked gamedata-all-1.29b.tgz
(sourceforge.net/projects/uhexen2, "Hexen2 GameData/gamedata-1.29b"), it
compiles our two trees without ident.hc and checks that they match
uHexen2's released hw/hwprogs.dat and siege/hwprogs.dat (#773): the trees
are that release's sources, the code deployed servers run.

Usage:
  test_hw_freeze.py HCC
"""
import contextlib
import io
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import hw_freeze  # noqa: E402

TREES = ("hw", "siege")


def compile_tree(hcc, src):
    subprocess.run([hcc, "-quiet", "-src", str(src), "-os", "-oi", "-on"],
                   check=True, stdout=subprocess.DEVNULL)
    return src / "hwprogs.dat"


def check(dat, baseline):
    """(exit status, stderr text) of hw_freeze check."""
    err = io.StringIO()
    with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(err):
        rc = hw_freeze.main(["check", str(dat), str(baseline)])
    return rc, err.getvalue()


def edit(path, old, new):
    text = path.read_text(encoding="latin-1")
    if text.count(old) != 1:
        raise SystemExit("FAIL: %s: expected one %r to edit" % (path, old))
    path.write_text(text.replace(old, new, 1), encoding="latin-1")


def comment_edits(tree):
    """Comments inside and between functions, and whitespace."""
    fish = tree / "fish.hc"
    edit(fish, "void fish_follow(void)\n{\n",
         "// #767 test: a comment between functions\n"
         "void fish_follow(void)\n{\n\t/* a block comment\n\t   inside one */\n")
    edit(fish, "\tif (random() > 0.1)\n",
         "\t// and a line comment before a statement\n\n\tif (random() > 0.1)   \n")


def restamp(tree):
    ident = tree / "ident.hc"
    text = ident.read_text(encoding="latin-1")
    start = text.index("HexenwailGamecode_") + len("HexenwailGamecode_")
    ident.write_text(text[:start] + "19991231" + text[start + 8:],
                     encoding="latin-1")


def literal(tree):
    edit(tree / "fish.hc", "\tif (random() > 0.1)\n", "\tif (random() > 0.2)\n")


def ring_icon(tree):
    inv = tree / "invntory.hc"
    text = inv.read_text(encoding="latin-1")
    ind = "\t\t" if "\t\tplayer_fly();\n" in text else "\t"
    old = "%splayer_fly();\n%sself.rings_low (-) RING_FLIGHT;\n" % (ind, ind)
    edit(inv, old, old + "%sself.rings_active (+) RING_FLIGHT;\n" % ind)


def local_r2(tree):
    imp = tree / "imp.hc"
    edit(imp, "enemy_dist, r1, r2;", "enemy_dist, r1, roll2;")
    edit(imp, "\t\t\tr2=random();\n", "\t\t\troll2=random();\n")
    edit(imp, "r1<0.1&&r2<0.5", "r1<0.1&&roll2<0.5")


def vec_literal_head(tree):
    # Under -oi '0 0 0' shares VEC_ORIGIN's global, which -on names LCL+.
    edit(tree / "head.hc", "setsize (self, '-3 -3 -3', '3 3 3');",
         "setsize (self, '-3 -3 -3', '0 0 0');")


def vec_literal_medusa(tree):
    edit(tree / "medusa.hc", "setsize (newmis, '-3 -3 -3', '3 3 3');",
         "setsize (newmis, '-3 -3 -3', '0 0 0');")


def local_init(tree):
    # hcc stores a local's initializer only as the global's initial value.
    edit(tree / "world.hc", "local float\tolddmmode = 0;",
         "local float\tolddmmode = 5;")


def returned_vector(yz):
    # OP_RETURN copies three words; check_axis_move ends "return '0 0 0';"
    # (hw MG_AI.hc:711, siege :722), so a change in y or z must show.
    def fn(tree):
        mg = tree / "MG_AI.hc"
        text = mg.read_text(encoding="latin-1")
        old = "\t\treturn checkdir;\n\t}\n\treturn '0 0 0';\n}"
        if text.count(old) != 1:
            raise SystemExit("FAIL: %s: expected one check_axis_move tail" % mg)
        mg.write_text(text.replace(old, old.replace("'0 0 0'", "'%s'" % yz)),
                      encoding="latin-1")
    return fn


def starteffect_origin(yz):
    # starteffect is "(...) : 88", so the call's c operand (the origin) has
    # no parameter size to type it: all three words must still count.
    def fn(tree):
        edit(tree / "bldrain.hc",
             "\n\tstarteffect(CE_BLDRN_EXPL, self.origin-self.movedir*6,'0 0 0', HX_FRAME_TIME);",
             "\n\tstarteffect(CE_BLDRN_EXPL, '%s','0 0 0', HX_FRAME_TIME);" % yz)
    return fn


def edit_line(path, lineno, old, new):
    lines = path.read_text(encoding="latin-1").split("\n")
    if old not in lines[lineno - 1]:
        raise SystemExit("FAIL: %s:%d: no %r to edit" % (path, lineno, old))
    lines[lineno - 1] = lines[lineno - 1].replace(old, new, 1)
    path.write_text("\n".join(lines), encoding="latin-1")


def empty_string_denormal(hcc, tree):
    """A decimal literal hcc compiles to the float whose bits are the
    offset of an empty string in this tree's image (not offset 0).  hcc
    reads string indexes and denormals alike, so this must not read as 0.

    The only nonzero empty strings hcc writes are the NULs that pad the
    pool to four bytes, so whether one exists depends on the pool's length:
    the #772 trees had two, uHexen2 1.29b's (#773) end on a single NUL.
    Without one the case falls back to that last NUL, which the engine also
    reads as "", so the mutant is still a denormal that must not read as 0."""
    import decimal
    dat = compile_tree(hcc, tree)
    raw = dat.read_bytes()
    ofs_str, n_str = struct.unpack("<2i", raw[40:48])
    pool = raw[ofs_str:ofs_str + n_str]
    k = next((i for i in range(1, n_str) if pool[i] == 0 and pool[i - 1] == 0),
             n_str - 1)
    dat.unlink()
    x = decimal.Decimal(k) / (decimal.Decimal(2) ** 149)
    return format(x, "f")


def denormal_case(fname, lineno, old, template):
    def fn(tree, hcc):
        lit = empty_string_denormal(hcc, tree)
        edit_line(tree / fname, lineno, old, template % lit)
    fn.needs_hcc = True
    return fn


def new_field(tree):
    # entity.hc declares the fields; one more changes the field set.
    edit(tree / "entity.hc", ".float init_exp_val;\n",
         ".float init_exp_val;\n.float i767_probe;\n")


# (name, trees, edit, expected record names in the failure; None = passes)
CASES = [
    ("unchanged", TREES, None, None),
    ("comments and whitespace", TREES, comment_edits, None),
    ("restamped ident.hc", TREES, restamp, None),
    ("literal in fish_follow", TREES, literal, ["func fish_follow"]),
    ("#691 rings_active in Use_RingFlight", TREES, ring_icon,
     ["func Use_RingFlight"]),
    ("#751 r2 made a local", TREES, local_r2, ["func imp_find_target"]),
    ("a vector literal that shares VEC_ORIGIN (head.hc)", TREES,
     vec_literal_head, ["func ThrowSolidHead"]),
    ("a vector literal that shares VEC_ORIGIN (medusa.hc)", ("hw",),
     vec_literal_medusa, ["func MedusaThrowHead"]),
    ("a local's initializer (world.hc)", ("hw",), local_init, ["func "]),
    ("a returned vector constant's z (check_axis_move)", TREES,
     returned_vector("0 0 5"), ["func check_axis_move"]),
    ("a returned vector constant's y and z (check_axis_move)", TREES,
     returned_vector("0 7 5"), ["func check_axis_move"]),
    ("a denormal equal to an empty string's index (barrel.hc takedamage)",
     ("hw",), denormal_case("barrel.hc", 134, "DAMAGE_NO", "%s"),
     ["func "]),
    ("a denormal equal to an empty string's index (assgren.hc takedamage)",
     ("siege",), denormal_case("assgren.hc", 109, "DAMAGE_NO", "%s"),
     ["func "]),
    ("a denormal argument (archer.hc ai_run)", ("hw",),
     denormal_case("archer.hc", 646, "ai_run(0)", "ai_run(%s)"),
     ["func "]),
    ("a denormal vector word (allplay.hc bubble velocity)", ("hw",),
     denormal_case("allplay.hc", 165, "'0 0 17'", "'%s 0 17'"),
     ["func "]),
    ("a new entity field", TREES, new_field, ["field "]),
]


def run_cases(hcc, work):
    failures = []
    for name, trees, fn, want in CASES:
        for t in trees:
            tree = work / ("%s-%s" % (t, len(failures)))
            if tree.exists():
                shutil.rmtree(tree)
            shutil.copytree(ROOT / "gamecode/hc" / t, tree)
            for p in tree.rglob("*"):
                p.chmod(0o644 if p.is_file() else 0o755)
            if fn and getattr(fn, "needs_hcc", False):
                fn(tree, hcc)
            elif fn:
                fn(tree)
            dat = compile_tree(hcc, tree)
            rc, err = check(dat, ROOT / "gamecode/fieldsets" / ("%s.frozen" % t))
            if want is None:
                ok = rc == 0
                why = "expected a pass, got %d:\n%s" % (rc, err)
            else:
                ok = rc == 1 and all(w in err for w in want)
                why = "expected a failure naming %s, got %d:\n%s" % (want, rc, err)
            print("%s  %-6s %s" % ("ok  " if ok else "FAIL", t, name))
            if not ok:
                failures.append("%s (%s): %s" % (name, t, why))
            shutil.rmtree(tree)
    return failures


# Two edits that must compile to different records from each other (not
# from the baseline, which both already differ from).
PAIRS = [
    ("a varargs builtin's vector argument, y and z only (starteffect)",
     TREES, starteffect_origin("1 2 3"), starteffect_origin("1 9 9"),
     "func BloodMissileTouch"),
]


def run_pairs(hcc, work):
    failures = []
    for name, trees, fa, fb, want in PAIRS:
        for t in trees:
            dats = []
            for i, fn in enumerate((fa, fb)):
                tree = work / ("pair-%s-%d" % (t, i))
                shutil.copytree(ROOT / "gamecode/hc" / t, tree)
                for p in tree.rglob("*"):
                    p.chmod(0o644 if p.is_file() else 0o755)
                fn(tree)
                dats.append(compile_tree(hcc, tree))
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                rc = hw_freeze.main(["diff", "--brief", str(dats[0]), str(dats[1])])
            text = out.getvalue()
            ok = rc == 1 and want in text
            print("%s  %-6s %s" % ("ok  " if ok else "FAIL", t, name))
            if not ok:
                failures.append("%s (%s): expected %s to differ, got %d:\n%s"
                                % (name, t, want, rc, text[:2000]))
            for i in (0, 1):
                shutil.rmtree(work / ("pair-%s-%d" % (t, i)))
    return failures


def raven_control(hcc, work, archive):
    failures = []
    for t in TREES:
        src = archive / ("%s-0.15" % t)
        tree = work / ("raven-%s" % t)
        shutil.copytree(src, tree, ignore=shutil.ignore_patterns("bin"))
        for p in tree.rglob("*"):
            p.chmod(0o644 if p.is_file() else 0o755)
        dat = compile_tree(hcc, tree)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            # Raven's "" sits at a nonzero offset, hcc-hw's at 0.
            rc = hw_freeze.main(["diff", "--brief", "--loose-empty-strings",
                                 str(src / "bin/hwprogs.dat"), str(dat)])
        ok = rc == 0
        print("%s  %-6s Raven's %s-0.15 source compiles to its shipped binary"
              % ("ok  " if ok else "FAIL", t, t))
        if not ok:
            failures.append("Raven control %s:\n%s" % (t, out.getvalue()[:4000]))
    return failures


def release_control(hcc, work, gamedata):
    """Our trees without ident.hc against uHexen2's released 1.29b binaries
    (#773): hw and siege are that release's sources, so the only allowed
    difference is the marker, and removing it leaves none."""
    failures = []
    for t in TREES:
        tree = work / ("release-%s" % t)
        shutil.copytree(ROOT / "gamecode/hc" / t, tree)
        for p in tree.rglob("*"):
            p.chmod(0o644 if p.is_file() else 0o755)
        (tree / "ident.hc").unlink()
        edit(tree / "progs.src", "\nident.hc\n", "\n")
        dat = compile_tree(hcc, tree)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = hw_freeze.main(["diff", "--brief", "--loose-empty-strings",
                                 str(gamedata / t / "hwprogs.dat"), str(dat)])
        ok = rc == 0
        print("%s  %-6s gamecode/hc/%s without ident.hc compiles to uHexen2 "
              "1.29b's binary" % ("ok  " if ok else "FAIL", t, t))
        if not ok:
            failures.append("1.29b control %s:\n%s" % (t, out.getvalue()[:4000]))
    return failures


def main(argv):
    if len(argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    hcc = argv[1]
    with tempfile.TemporaryDirectory() as d:
        work = Path(d)
        failures = run_cases(hcc, work)
        failures += run_pairs(hcc, work)
        archive = os.environ.get("HCODE_ARCHIVE")
        if archive:
            failures += raven_control(hcc, work, Path(archive))
        else:
            print("skip  Raven control (set HCODE_ARCHIVE to a uhexen2-hcode_archive checkout)")
        gamedata = os.environ.get("UHEXEN2_GAMEDATA")
        if gamedata:
            failures += release_control(hcc, work, Path(gamedata))
        else:
            print("skip  1.29b control (set UHEXEN2_GAMEDATA to an unpacked "
                  "gamedata-all-1.29b.tgz)")
    if failures:
        print("\n".join(failures), file=sys.stderr)
        return 1
    print("PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
