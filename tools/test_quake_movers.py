#!/usr/bin/env python3
"""Quake's movers keep Quake's meaning under Hexen II's spawn functions (#1193).

Both crossover modes (-quakecross, and -quakemaps with Hexen II gamecode)
run Hexen II's func_door, func_door_secret, func_plat, func_button and
func_train on Quake's maps.  The two games give the same spawnflag bits
different meanings, and Hexen II's door without DOOR_NORMAL glides with a
step that overshoots at Quake's door speeds, which is the #1193 bug.
engine/h2shared/quakemap_spawn.h's qm_mover_flags says what each Quake bit
becomes; ED_QuakeMover in pr_edict.c applies it.  This pins, with no game
data:

  - every bit Quake's doors.qc / plats.qc gives a meaning has a row, no
    row names a bit Quake does not use, and each lands on the Hexen II
    constant of the same meaning, by name, in both the h2 and portals
    gamecode (doors.hc, plats.hc);
  - every Quake func_door gets DOOR_NORMAL, and DOOR_NORMAL still means
    Hexen II's door_go_up moves at one speed (SUB_CalcMove), as Quake's;
  - a path_corner loses its angle: Quake's trains never read it, Hexen
    II's turn the train by it;
  - a Quake button with health gets the bit that keeps Hexen II's
    button_touch off (FIREONLY), since Quake's is shot, never pressed;
  - ED_QuakeMover, compiled from pr_edict.c with the real table, turns
    sample Quake spawnflags into the expected Hexen II ones, keeps the
    moved skill bits, and leaves classes it does not list alone;
  - both crossover branches of ED_TranslateQuakeSpawn call it, and
    -quakecross gives the start map's boss and episode gates the Quake maps
    mode's rows (Hexen II has neither; the boss gate was missing).

Every check also runs against mutants of the sources, each of which must
be caught.
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HEADER = ROOT / "engine/h2shared/quakemap_spawn.h"
PR_EDICT = ROOT / "engine/h2shared/pr_edict.c"
TREES = ("h2", "portals")

# Quake 1.06 doors.qc and plats.qc: the bits each mover reads.  buttons.qc
# and func_train read none.
QUAKE_FLAGS = {
    "func_door": {"START_OPEN": 1, "DONT_LINK": 4, "GOLD_KEY": 8,
                  "SILVER_KEY": 16, "TOGGLE": 32},
    "func_door_secret": {"OPEN_ONCE": 1, "1ST_LEFT": 2, "1ST_DOWN": 4,
                         "NO_SHOOT": 8, "ALWAYS_SHOOT": 16},
    "func_plat": {"LOW_TRIGGER": 1},
    "func_button": {},
    "func_train": {},
}
# What each Quake bit means in Hexen II, by Hexen II constant name.  The key
# bits become "take the puzzle piece away", the key itself is the piece
# ED_CrossDoor sets.  ALWAYS is a bit every Quake mover of the class gets.
EXPECT = {
    "func_door": {"START_OPEN": "DOOR_START_OPEN", "DONT_LINK": "DOOR_DONT_LINK",
                  "GOLD_KEY": "DOOR_REMOVE_PP", "SILVER_KEY": "DOOR_REMOVE_PP",
                  "TOGGLE": "DOOR_TOGGLE", "ALWAYS": "DOOR_NORMAL"},
    "func_door_secret": {"OPEN_ONCE": "SECRET_OPEN_ONCE", "1ST_LEFT": "SECRET_1ST_LEFT",
                         "1ST_DOWN": "SECRET_1ST_DOWN", "NO_SHOOT": "SECRET_NO_SHOOT",
                         "ALWAYS_SHOOT": "SECRET_YES_SHOOT"},
    "func_plat": {"LOW_TRIGGER": "PLAT_LOW_TRIGGER"},
    "func_button": {},
    "func_train": {},
}
# (class, Quake spawnflags, Hexen II spawnflags[, health]).  4096 is Quake's 256
# (not in easy) after ED_TranslateQuakeSpawn moved it up.
CASES = [
    ("func_door", 0, 32),
    ("func_door", 1, 1 | 32),
    ("func_door", 4, 4 | 32),
    ("func_door", 8, 64 | 32),
    ("func_door", 16, 64 | 32),
    ("func_door", 32, 8 | 32),
    ("func_door", 2 | 64 | 128, 32),
    ("func_door", 4096 | 32 | 1, 4096 | 8 | 32 | 1),
    ("func_door_secret", 1 | 2 | 4 | 8 | 16, 31),
    ("func_door_secret", 64, 0),
    ("func_plat", 1, 1),
    ("func_plat", 2, 0),
    ("func_button", 1 | 2 | 4, 0),
    ("func_button", 8192, 8192),
    ("func_button", 0, 2, 1),		# shootable: FIREONLY
    ("func_button", 1, 2, 10),
    ("func_train", 1 | 2 | 4 | 8, 0),
    ("func_wall", 255, 255),
    ("trigger_once", 1, 1),
    ("path_corner", 0, 0),		# its angle is cleared: Quake's trains never turn
]


def hc_constants(tree):
    consts = {}
    for name in ("doors.hc", "plats.hc", "buttons.hc"):
        text = (ROOT / "gamecode/hc" / tree / name).read_text(errors="replace")
        for m in re.finditer(r"^\s*float\s+(\w+)\s*=\s*(\d+)\s*;", text, re.M):
            consts.setdefault(m.group(1), int(m.group(2)))
    return consts


def table(header):
    m = re.search(r"qm_mover_flags\[\]\s*=\s*\{(.*?)\n\};", header, re.S)
    if not m:
        raise AssertionError("quakemap_spawn.h: no qm_mover_flags table")
    return [(c, int(q), int(h)) for c, q, h in
            re.findall(r'\{\s*"(\w+)",\s*(\d+),\s*(\d+)\s*\}', m.group(1))]


def check_table(header, trees):
    errors = []
    rows = table(header)
    classes = {c for c, _, _ in rows}
    if classes != set(QUAKE_FLAGS):
        errors.append("qm_mover_flags lists %s, want %s" % (sorted(classes), sorted(QUAKE_FLAGS)))
    for tree, consts in trees.items():
        for cls, flags in QUAKE_FLAGS.items():
            got = [(q, h) for c, q, h in rows if c == cls]
            want = []
            for qname, h2name in EXPECT[cls].items():
                if h2name not in consts:
                    errors.append("%s: no Hexen II constant %s" % (tree, h2name))
                    continue
                want.append((0 if qname == "ALWAYS" else flags[qname], consts[h2name]))
            if not want:
                want = [(0, 0)]
            if sorted(got) != sorted(want):
                errors.append("%s %s: rows %s, want %s" % (tree, cls, sorted(got), sorted(want)))
            for q, _ in got:
                if q and q not in flags.values():
                    errors.append("%s: Quake bit %d means nothing to Quake" % (cls, q))
    return errors


def check_door_normal(texts):
    """DOOR_NORMAL picks SUB_CalcMove to pos2 in door_go_up, both trees."""
    errors = []
    for tree, text in texts.items():
        m = re.search(r"void\s+door_go_up\s*\(\s*\)\s*\{(.*?)\n\}", text, re.S)
        body = m.group(1) if m else ""
        normal = re.search(r"if\s*\(\s*self\.spawnflags\s*&\s*DOOR_NORMAL\s*\)(.*?)\n\t\telse\n\t\t\tdoor_slide",
                           body, re.S)
        if not normal or not re.search(r"SUB_CalcMove\s*\(\s*self\.pos2\s*,\s*self\.speed", normal.group(1)):
            errors.append("%s doors.hc: door_go_up no longer moves a DOOR_NORMAL door with SUB_CalcMove" % tree)
    return errors


def check_fireonly(header, texts):
    """QM_BUTTON_FIREONLY is the bit that keeps Hexen II's button_touch off."""
    errors = []
    m = re.search(r"#define\s+QM_BUTTON_FIREONLY\s+(\d+)", header)
    if not m:
        return ["quakemap_spawn.h: no QM_BUTTON_FIREONLY"]
    for tree, text in texts.items():
        if not re.search(r"if \(!self\.spawnflags & %s\)\s*\{[^}]*self\.touch = button_touch;" % m.group(1), text):
            errors.append("%s buttons.hc: bit %s no longer keeps a button from being pressed" % (tree, m.group(1)))
    return errors


def mover_function(src):
    m = re.search(r"\nstatic void ED_QuakeMover \(edict_t \*ent, const char \*name\)\n\{.*?\n\}\n", src, re.S)
    if not m:
        raise AssertionError("pr_edict.c: no ED_QuakeMover")
    return m.group(0)


def check_callers(src):
    errors = []
    m = re.search(r"static qboolean ED_TranslateQuakeSpawn \(edict_t \*ent\)\n\{(.*?)\n\}\n", src, re.S)
    body = m.group(1) if m else ""
    cross = re.search(r"if \(progs == pr_cross_image\)\n\t\{(.*?)\n\t\}", body, re.S)
    if not cross or "ED_QuakeMover (ent, name);" not in cross.group(1):
        errors.append("ED_TranslateQuakeSpawn: -quakecross does not call ED_QuakeMover")
    for gate in ("func_bossgate", "func_episodegate"):
        if not cross or not re.search(r'"%s"[^;]*\(row = ED_QuakeRow \(qm_world, name, flags\)\) != NULL\)\n\t\t\treturn ED_ApplyQuakeRow \(ent, row\);' % gate,
                                      cross.group(1)):
            errors.append("ED_TranslateQuakeSpawn: -quakecross does not give %s its qm_world row" % gate)
    maps = re.search(r"if \(ed_qkeys\.active\)\n\t\{(.*?)\n\t\}", body, re.S)
    if not maps or "ED_QuakeMover (ent, name);" not in maps.group(1):
        errors.append("ED_TranslateQuakeSpawn: the Quake maps mode does not call ED_QuakeMover")
    door = re.search(r"static void ED_CrossDoor \(edict_t \*ent, int flags\)\n\{(.*?)\n\}", src, re.S)
    if not door or "spawnflags" in door.group(1):
        errors.append("ED_CrossDoor rewrites spawnflags behind qm_mover_flags' back")
    return errors


def check_compiled(header, src, cc):
    """Compile ED_QuakeMover with the real table and run CASES through it."""
    prog = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int qboolean;
enum { false, true };
typedef float vec3_t[3];
#define VectorClear(v) ((v)[0] = (v)[1] = (v)[2] = 0)
typedef struct { struct { float spawnflags, health; vec3_t angles; } v; } edict_t;
static void ED_CrossDoor (edict_t *ent, int flags) { (void)ent; (void)flags; }
static void ED_QuakeKeyMessage (edict_t *ent, int flags) { (void)ent; (void)flags; }
#include "quakemap_spawn.h"
%s
int main (int argc, char **argv)
{
	int i;
	for (i = 1; i + 2 < argc; i += 3)
	{
		edict_t e;
		e.v.spawnflags = atoi (argv[i + 1]);
		e.v.health = atoi (argv[i + 2]);
		e.v.angles[0] = e.v.angles[2] = 0;
		e.v.angles[1] = 90;
		ED_QuakeMover (&e, argv[i]);
		printf ("%%d %%d\n", (int)e.v.spawnflags, (int)e.v.angles[1]);
	}
	return 0;
}
''' % mover_function(src)
    with tempfile.TemporaryDirectory() as tmp:
        (Path(tmp) / "quakemap_spawn.h").write_text(header)
        (Path(tmp) / "t.c").write_text(prog)
        exe = Path(tmp) / "t"
        r = subprocess.run([cc, "-std=c99", "-Wall", "-Werror", "-Wno-unused-variable", "-Wno-comment",
                            "-o", str(exe), str(Path(tmp) / "t.c")],
                           capture_output=True, text=True)
        if r.returncode:
            return ["ED_QuakeMover does not compile:\n" + r.stderr[-1500:]]
        args = [str(exe)]
        for case in CASES:
            args += [case[0], str(case[1]), str(case[3] if len(case) > 3 else 0)]
        out = subprocess.run(args, capture_output=True, text=True, check=True).stdout.splitlines()
    errors = []
    for case, line in zip(CASES, out):
        cls, q, want = case[:3]
        got, angle = line.split()
        want_angle = 0 if cls == "path_corner" else 90
        if int(angle) != want_angle:
            errors.append("ED_QuakeMover %s: angle 90 -> %s, want %d" % (cls, angle, want_angle))
        if int(got) != want:
            errors.append("ED_QuakeMover %s %d (health %d) -> %s, want %d"
                          % (cls, q, case[3] if len(case) > 3 else 0, got, want))
    return errors


# Caught only by running the compiled function.
COMPILED_ONLY = ("code: low bits kept", "code: always-bits ignored", "code: unlisted classes zeroed",
                 "code: shootable buttons pressable", "code: path_corner turns trains")


def run_checks(header, src, hc, cc):
    trees = {t: c for t, (c, _) in hc.items()}
    errors = check_table(header, trees)
    errors += check_door_normal({t: d for t, (_, d) in hc.items()})
    errors += check_callers(src)
    errors += check_fireonly(header, {t: (ROOT / "gamecode/hc" / t / "buttons.hc").read_text(errors="replace")
                                      for t in TREES})
    if cc:
        errors += check_compiled(header, src, cc)
    return errors


def main():
    header = HEADER.read_text()
    src = PR_EDICT.read_text()
    hc = {t: (hc_constants(t), (ROOT / "gamecode/hc" / t / "doors.hc").read_text(errors="replace"))
          for t in TREES}
    cc = shutil.which("cc") or shutil.which("gcc")
    if not cc:
        print("note: no C compiler, ED_QuakeMover is not compiled", file=sys.stderr)
    errors = run_checks(header, src, hc, cc)
    if errors:
        print("\n".join("FAIL: " + e for e in errors))
        return 1

    mutants = [
        ("table: toggle kept as Quake's 32", lambda h, s, d: (h.replace("{ \"func_door\",\t\t32,\t8 }", "{ \"func_door\",\t\t32,\t32 }"), s, d)),
        ("table: no DOOR_NORMAL", lambda h, s, d: (h.replace("{ \"func_door\",\t\t0,\t32 },", ""), s, d)),
        ("table: secret 1ST_LEFT dropped", lambda h, s, d: (h.replace("{ \"func_door_secret\",\t2,\t2 },", ""), s, d)),
        ("table: buttons unlisted", lambda h, s, d: (h.replace("{ \"func_button\",\t0,\t0 },", ""), s, d)),
        ("table: plat bit 2 invented", lambda h, s, d: (h.replace("{ \"func_plat\",\t\t1,\t1 },", "{ \"func_plat\",\t\t1,\t1 },\n\t{ \"func_plat\",\t\t2,\t2 },"), s, d)),
        ("code: low bits kept", lambda h, s, d: (h, s.replace("(flags & ~255) | h2", "flags | h2"), d)),
        ("code: always-bits ignored", lambda h, s, d: (h, s.replace("if (!qm_mover_flags[i].quake || (flags & qm_mover_flags[i].quake))", "if (flags & qm_mover_flags[i].quake)"), d)),
        ("code: unlisted classes zeroed", lambda h, s, d: (h, s.replace("\tif (listed)\n\t\tent->v.spawnflags", "\tent->v.spawnflags"), d)),
        ("code: cross mode skips it", lambda h, s, d: (h, s.replace("\t\tED_QuakeMover (ent, name);\n\t\t/* Hexen II has no start-map", "\t\t/* Hexen II has no start-map"), d)),
        ("code: maps mode skips it", lambda h, s, d: (h, s.replace("\t\tED_QuakeMover (ent, name);\n\t\treturn true;", "\t\treturn true;"), d)),
        ("code: cross mode drops the boss gate", lambda h, s, d: (h, s.replace('if ((!strcmp (name, "func_bossgate") || ', 'if (('), d)),
        ("gamecode: NORMAL glides", lambda h, s, d: (h, s, {t: (c, x.replace("SUB_CalcMove(self.pos2, self.speed, door_hit_top);", "door_slide(self.pos2);")) for t, (c, x) in d.items()})),
        ("table: FIREONLY is 4", lambda h, s, d: (h.replace("#define QM_BUTTON_FIREONLY\t2", "#define QM_BUTTON_FIREONLY\t4"), s, d)),
        ("code: shootable buttons pressable", lambda h, s, d: (h, s.replace("ent->v.spawnflags = (int)ent->v.spawnflags | QM_BUTTON_FIREONLY;", ";"), d)),
        ("code: path_corner turns trains", lambda h, s, d: (h, s.replace("\t\tVectorClear (ent->v.angles);", "\t\t;"), d)),
        ("gamecode: TOGGLE renumbered", lambda h, s, d: (h, s, {t: (dict(c, DOOR_TOGGLE=16), x) for t, (c, x) in d.items()})),
    ]
    missed = []
    for name, mutate in mutants:
        if not cc and name in COMPILED_ONLY:
            continue
        h, s, d = mutate(header, src, hc)
        if (h, s) == (header, src) and d is hc:
            missed.append(name + " (mutation did not apply)")
            continue
        if not run_checks(h, s, d, cc):
            missed.append(name)
    if missed:
        print("\n".join("FAIL: mutant not caught: " + m for m in missed))
        return 1
    print("ok: %d mover rows, %d compiled cases%s, %d mutants caught"
          % (len(table(header)), len(CASES) if cc else 0, "" if cc else " (skipped)", len(mutants) - (0 if cc else len(COMPILED_ONLY))))
    return 0


if __name__ == "__main__":
    sys.exit(main())
