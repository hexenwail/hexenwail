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
        constant (check_axis_move in MG_AI.hc), and a new entity field;
        each failure must name what changed
  pair  two builds whose starteffect origin argument differs only in y
        and z must differ from each other (starteffect is a varargs
        builtin, so nothing types that argument); and two builds whose
        string pools are padded to hold an empty string at a nonzero
        offset, one with a literal replaced by the denormal equal to that
        offset (barrel.hc, assgren.hc, archer.hc's ai_run argument,
        allplay.hc's vector), must differ in a function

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
are that release's sources, the code deployed servers run.  The two
binaries are pinned by sha256, so a different tarball fails by name.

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


def string_pool(dat):
    raw = dat.read_bytes()
    ofs_str, n_str = struct.unpack("<2i", raw[40:48])
    return raw[ofs_str:ofs_str + n_str]


def empty_string_offset(pool):
    """The first nonzero offset where an empty string starts: a NUL whose
    previous byte is also NUL.  None if there is none."""
    return next((i for i in range(1, len(pool))
                 if pool[i] == 0 and pool[i - 1] == 0), None)


def pad_pool(hcc, tree):
    """Make the image's string pool hold an empty string at a nonzero
    offset, and return that offset.

    hcc's only nonzero empty strings are the NULs that pad the pool to four
    bytes (hcc.c, strofs + 3 & ~3), so whether one exists depends on the
    pool's length: #772's trees had one, uHexen2 1.29b's (#773) have none.
    One uninitialised global, whose name -on keeps in the pool, after
    end_sys_globals (so the progdefs CRC holds), is lengthened a character
    at a time until the padding leaves two or more NULs.  Both builds of a
    denormal pair carry it, so it never shows in their diff."""
    ident = tree / "ident.hc"
    base = ident.read_text(encoding="latin-1")
    for n in range(1, 5):
        ident.write_text(base + "\nfloat i773pad%s;\n" % ("x" * n),
                         encoding="latin-1")
        dat = compile_tree(hcc, tree)
        k = empty_string_offset(string_pool(dat))
        dat.unlink()
        if k is not None:
            return k
    raise SystemExit("FAIL: %s: no global name length leaves an empty string "
                     "at a nonzero offset in the string pool" % tree)


def denormal_literal(k):
    """The decimal literal hcc compiles to the float whose bits are k."""
    import decimal
    return format(decimal.Decimal(k) / (decimal.Decimal(2) ** 149), "f")


def denormal_case(fname, lineno, old, template):
    """Two builds, both padded so the pool has an empty string at offset k:
    one as it is, one with a literal replaced by the denormal whose bits
    are k.  hcc reads string indexes and denormals alike, so hw_freeze must
    not read that word as 0 (which an empty string at any offset reads as
    under --loose-empty-strings only)."""
    def fn(hcc, work, t):
        dats, ks = [], []
        for i in (0, 1):
            tree = work / ("denormal-%s-%d" % (t, i))
            shutil.copytree(ROOT / "gamecode/hc" / t, tree)
            for p in tree.rglob("*"):
                p.chmod(0o644 if p.is_file() else 0o755)
            k = pad_pool(hcc, tree)
            if i:
                edit_line(tree / fname, lineno, old,
                          template % denormal_literal(ks[0]))
            dat = compile_tree(hcc, tree)
            pool = string_pool(dat)
            if not (pool[k - 1] == 0 and pool[k] == 0) or (i and k != ks[0]):
                raise SystemExit("FAIL: %s: the mutant moved the empty string "
                                 "at %d; the case would test nothing" % (tree, ks[0]))
            ks.append(k)
            dats.append(dat)
        return dats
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
    ("a new entity field", TREES, new_field, ["field "]),
]


# A denormal literal equal to an empty string's offset: each pair must
# differ, naming a function.
DENORMALS = [
    ("a denormal equal to an empty string's index (barrel.hc takedamage)",
     ("hw",), denormal_case("barrel.hc", 134, "DAMAGE_NO", "%s")),
    ("a denormal equal to an empty string's index (assgren.hc takedamage)",
     ("siege",), denormal_case("assgren.hc", 109, "DAMAGE_NO", "%s")),
    ("a denormal argument (archer.hc ai_run)", ("hw",),
     denormal_case("archer.hc", 646, "ai_run(0)", "ai_run(%s)")),
    ("a denormal vector word (allplay.hc bubble velocity)", ("hw",),
     denormal_case("allplay.hc", 165, "'0 0 17'", "'%s 0 17'")),
]


def run_denormals(hcc, work):
    failures = []
    for name, trees, fn in DENORMALS:
        for t in trees:
            dats = fn(hcc, work, t)
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                rc = hw_freeze.main(["diff", "--brief", str(dats[0]), str(dats[1])])
            text = out.getvalue()
            ok = rc == 1 and "func " in text
            print("%s  %-6s %s" % ("ok  " if ok else "FAIL", t, name))
            if not ok:
                failures.append("%s (%s): expected the denormal to differ, got "
                                "%d:\n%s" % (name, t, rc, text[:2000]))
            for i in (0, 1):
                shutil.rmtree(work / ("denormal-%s-%d" % (t, i)))
    return failures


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
            if fn:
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


# #774: StandardPain's palpain1 call, the only one under this else-if.
PAIN_CALL = ('\telse if (random() > 0.5)\n'
             '\t\tsound (self, CHAN_VOICE, "player/palpain1.wav", 1, ATTN_NORM);\n')


def renumber(tree):
    """An unused function before SUB_Null: every later function index moves
    up by one, and nothing else changes."""
    edit(tree / "subs.hc", "void SUB_Null() {}\n",
         "void Freeze774Probe() {}\nvoid SUB_Null() {}\n")


def call_arg(which):
    """StandardPain's sound() call with its first (self -> other) or second
    (CHAN_VOICE -> CHAN_BODY) argument changed: hcc passes both in the
    CALL statement's b and c operands, not through OFS_PARM0/1 (#774)."""
    def fn(tree):
        new = PAIN_CALL.replace("sound (self, CHAN_VOICE",
                                "sound (other, CHAN_VOICE" if which == 1
                                else "sound (self, CHAN_BODY")
        edit(tree / "allplay.hc", PAIN_CALL, new)
    return fn


def build_pair(hcc, work, t, tag, fb):
    dats = []
    for i, fn in enumerate((None, fb)):
        tree = work / ("%s-%s-%d" % (tag, t, i))
        shutil.copytree(ROOT / "gamecode/hc" / t, tree)
        for p in tree.rglob("*"):
            p.chmod(0o644 if p.is_file() else 0o755)
        if fn:
            fn(tree)
        dats.append(compile_tree(hcc, tree))
    return dats


def run_774(hcc, work):
    """GitHub #774: hw_freeze diff --untyped-by-name sees through a
    renumbered function table and still catches real changes, and
    progs_audit (through qcdis --pseudo) sees a call's first two arguments."""
    import progs_audit
    failures = []

    def report(ok, t, what, text):
        print("%s  %-6s %s" % ("ok  " if ok else "FAIL", t, what))
        if not ok:
            failures.append("%s (%s):\n%s" % (what, t, text[:3000]))

    for t in TREES:
        dats = build_pair(hcc, work, t, "renum", renumber)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = hw_freeze.main(["diff", "--brief", "--untyped-by-name",
                                 str(dats[0]), str(dats[1])])
        text = out.getvalue()
        heads = [ln for ln in text.splitlines()
                 if ln and not ln.startswith(" ") and not ln.endswith("differ")]
        report(rc == 1 and heads == ["func Freeze774Probe"]
               and text.rstrip().endswith("1 records differ"), t,
               "renumbered functions: --untyped-by-name reports only the new one",
               text)

        for which in (1, 2):
            dats = build_pair(hcc, work, t, "arg%d" % which, call_arg(which))
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                rc = progs_audit.main(["--allow-own-build", str(dats[0]), str(dats[1])])
            text = out.getvalue()
            report(rc == 1 and "differs: StandardPain" in text
                   and "differing 1" in text, t,
                   "call argument %d changed: progs_audit names StandardPain" % which,
                   text)
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                rc = hw_freeze.main(["diff", "--brief", "--untyped-by-name",
                                     str(dats[0]), str(dats[1])])
            text = out.getvalue()
            report(rc == 1 and "func StandardPain" in text, t,
                   "call argument %d changed: --untyped-by-name still differs" % which,
                   text)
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


# sha256 of hw/hwprogs.dat and siege/hwprogs.dat in uHexen2's
# gamedata-all-1.29b.tgz (itself sha256 a1ac5f4d...63ff6), so a wrong or
# different tarball fails by name instead of as a pile of records.
RELEASE_129B_SHA256 = {
    "hw": "54d4a42db7593f55c06aebc1dca71bfde0f9c40f8820aa7456a204b3d9c432b4",
    "siege": "368a3381af508196cc370b61eb8e8037450605be71dc095fa40e8b0fc180a1f3",
}


def release_control(hcc, work, gamedata):
    """Our trees without ident.hc against uHexen2's released 1.29b binaries
    (#773): hw and siege are that release's sources, so the only allowed
    difference is the marker, and removing it leaves none."""
    failures = []
    import hashlib
    for t in TREES:
        rel = gamedata / t / "hwprogs.dat"
        got = hashlib.sha256(rel.read_bytes()).hexdigest()
        if got != RELEASE_129B_SHA256[t]:
            print("FAIL  %-6s %s is not uHexen2 1.29b's (sha256 %s)" % (t, rel, got))
            failures.append("1.29b control %s: %s has sha256 %s, want %s"
                            % (t, rel, got, RELEASE_129B_SHA256[t]))
            continue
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
        failures += run_denormals(hcc, work)
        failures += run_774(hcc, work)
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
