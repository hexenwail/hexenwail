#!/usr/bin/env python3
"""The Quake player crouches into Hexen II's crouch hull (#1203).

In the reverse crossover mode (-quakeplayer, #1174) Quake's progs runs the
player on Hexen II's maps, and Quake has no crouch.  tools/crouch_survey.py
found the passages only Hexen II's crouch fits; one, village2's fireplace,
is on the only way to the Lens of Seeing, which Blackmarsh needs.  So the
engine gives the Quake player Hexen II's crouch: qplayer_route.h decides,
pr_qplayer.h applies it before Quake's PlayerPreThink.  This checks, with no
game data:

  - engine/tests/qplayer_route_test.c passes against Hexen II's gamecode,
    which pins the decision (button held, room to stand, dead players left
    alone) and the numbers to allplay.hc and client.hc: the 28 and 56 unit
    boxes, the eye at 24 and 50, the 0.6 crouched speed;
  - the 28-unit box is one SV_HullForEntity clips with hull 3, and hull 3 is
    sv_model.c's 32x32x28 crouch box;
  - the button reaches the edict: sv_input_h2.rs sets FL2_CROUCHED from the
    move's bit 4, which cl_buttons.rs sends for +crouch, and server.h's
    FL2_CROUCHED is qplayer_route.h's;
  - pr_qplayer.h runs the crouch on the PlayerPreThink route only, keeps
    the feet (mins) where they are, stands him up only where SV_Move finds
    room, moves the eye by the drop, relinks, and sets .hasted.

Every run also applies mutations in memory and requires each to be caught.

  python3 tools/test_quake_player_crouch.py
  python3 tools/test_quake_player_crouch.py --no-mutants
"""
from pathlib import Path
import argparse
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FILES = [
    "engine/h2shared/qplayer_route.h",
    "engine/h2shared/pr_qplayer.h",
    "engine/h2shared/sv_model.c",
    "engine/rust/src/lib.rs",
    "engine/rust/src/world_hull.rs",
    "engine/rust/src/sv_input_h2.rs",
    "engine/rust/src/sv_buttons.rs",
    "engine/h2shared/server_defs.h",
    "engine/rust/src/cl_buttons.rs",
    "engine/tests/qplayer_route_test.c",
]


def body(text, start, name):
    i = text.find(start)
    if i < 0:
        return None
    j = text.find("\n}\n", i)
    return text[i:j + 3] if j >= 0 else None


def static_checks(tree):
    errs = []
    rd = lambda p: (tree / p).read_text(encoding="latin-1")

    model = rd("engine/h2shared/sv_model.c")
    m = re.search(r"//crouch\s*\n\s*hull = &loadmodel->hulls\[3\];(.*?)\n\s*\n", model, re.S)
    if not m:
        errs.append("sv_model.c: no //crouch block building hulls[3]")
    else:
        vals = dict(re.findall(r"hull->(clip_m(?:in|ax)s\[\d\]) = (-?\d+);", m.group(1)))
        h = int(vals.get("clip_maxs[2]", 0)) - int(vals.get("clip_mins[2]", 0))
        w = int(vals.get("clip_maxs[0]", 0)) - int(vals.get("clip_mins[0]", 0))
        if (w, h) != (32, 28):
            errs.append("sv_model.c: hull 3 is %dx%d, not Hexen II's 32x28 crouch box" % (w, h))

    hull = rd("engine/rust/src/world_hull.rs")
    if not re.search(r"size\[0\] <= 32\.0 && size\[2\] <= 28\.0 \{\s*hulls\(3\)", hull):
        errs.append("world_hull.rs: a 32x28 box no longer takes hull 3")

    route = rd("engine/h2shared/qplayer_route.h")
    consts = dict(re.findall(r"#define\s+(QP_\w+)\s+(-?[\d.]+)f?", route))
    if consts.get("QP_CROUCH_HEIGHT") and float(consts["QP_CROUCH_HEIGHT"]) > 28:
        errs.append("qplayer_route.h: QP_CROUCH_HEIGHT %s is taller than hull 3 takes" % consts["QP_CROUCH_HEIGHT"])
    server = rd("engine/h2shared/server_defs.h")
    m = re.search(r"#define\s+FL2_CROUCHED\s+(\d+)", server)
    if not m or m.group(1) != consts.get("QP_FL2_CROUCHED"):
        errs.append("server.h FL2_CROUCHED is not qplayer_route.h's QP_FL2_CROUCHED")

    sin = rd("engine/rust/src/sv_input_h2.rs")
    buttons = rd("engine/rust/src/sv_buttons.rs")
    lib = rd("engine/rust/src/lib.rs")
    world_consts = body(lib, "pub(crate) mod world_consts {", "world_consts") or ""
    button_bits = body(lib, "pub(crate) mod button_bits {", "button_bits") or ""
    if "pub const BUTTON_CROUCH: i32 = 4;" not in button_bits:
        errs.append("the move command's crouch mask is no longer 4")
    fl2_val = consts.get("QP_FL2_CROUCHED")
    has_fl2 = (
        f"const FL2_CROUCHED: c_int = {fl2_val};" in sin
        or (
            bool(re.search(r"use crate::world_consts::(?:\{[^}]*\bFL2_CROUCHED\b[^}]*\}|FL2_CROUCHED);", sin))
            and bool(fl2_val and re.search(rf"\bpub const FL2_CROUCHED:\s*(?:c_int|i32)\s*=\s*{re.escape(fl2_val)};", world_consts))
        )
    )
    if (not has_fl2
            or "Buttons(MSG_ReadByte())" not in sin or "buttons.flags2((*player).v.flags2 as c_int, FL2_CROUCHED, false)" not in sin
            or "self.0 & BUTTON_CROUCH != 0 || force_crouch" not in buttons
            or "if crouch { old | mask } else { old & !mask }" not in buttons):
        errs.append("the H2 input path no longer sets FL2_CROUCHED from the move's bit 4")
    cin = rd("engine/rust/src/cl_buttons.rs")
    if "if crouch & DOWN != 0 { bits |= BUTTON_CROUCH; }" not in cin or not re.search(r"policy::sample\([^\n]*, CROUCH\.state\)", cin):
        errs.append("cl_buttons.rs no longer sends +crouch as bit 4")

    qp = rd("engine/h2shared/pr_qplayer.h")
    entry = body(qp, "func_t PR_QuakePlayerEntry (func_t fnum)", "entry") or ""
    calls = re.findall(r"if \(fnum == qp_routes\.q_entry\[(\w+)\]\)\s*PR_QuakePlayerCrouch \(self\);", entry)
    if calls != ["QP_PLAYERPRETHINK"]:
        errs.append("pr_qplayer.h: PR_QuakePlayerEntry must crouch on the PlayerPreThink route, once (found %s)" % calls)
    elif entry.find("PR_QuakePlayerCrouch") < entry.find("PR_QuakePlayerFields (self)"):
        errs.append("pr_qplayer.h: the crouch must run after PR_QuakePlayerFields")
    crouch = body(qp, "static void PR_QuakePlayerCrouch (edict_t *ent)", "crouch") or ""
    if not crouch:
        errs.append("pr_qplayer.h: no PR_QuakePlayerCrouch")
    need = [
        ("QP_IsCrouched (ent->v.maxs[2] - ent->v.mins[2])", "crouched is read from the box"),
        ("maxs[2] = ent->v.mins[2] + QP_STAND_HEIGHT;", "the room test uses the standing box"),
        ("SV_Move (ent->v.origin, ent->v.mins, maxs, ent->v.origin, MOVE_NORMAL, ent)", "the room test is an SV_Move in place, monsters included"),
        ("room = !tr.startsolid && !tr.allsolid;", "no room when the standing box starts in solid"),
        ("QP_WantCrouch (crouched, (int)ent->v.flags2, alive, room)", "the decision is qplayer_route.h's"),
        ("ent->v.hasted = want ? QP_CROUCH_HASTED : 0;", "crouched speed through .hasted"),
        ("maxs[2] = ent->v.mins[2] + (want ? QP_CROUCH_HEIGHT : QP_STAND_HEIGHT);", "feet stay put: maxs from mins"),
        ("VectorSubtract (ent->v.maxs, ent->v.mins, ent->v.size);", ".size follows the box"),
        ("ent->v.view_ofs[2] += want ? -QP_CROUCH_EYE_DROP : QP_CROUCH_EYE_DROP;", "the eye drops crouching and rises standing"),
        ("SV_LinkEdict (ent, false);", "relinked after the resize"),
    ]
    for text, why in need:
        if text not in crouch:
            errs.append("pr_qplayer.h PR_QuakePlayerCrouch: %s (%r)" % (why, text))
    if "if (alive)\n\t\tent->v.hasted" not in crouch:
        errs.append("pr_qplayer.h: .hasted must be left alone on a dead player")
    if "ent->v.mins[" in crouch.replace("ent->v.mins[2] +", "").replace("ent->v.maxs[2] - ent->v.mins[2]", ""):
        errs.append("pr_qplayer.h: the crouch must not move the feet (mins)")
    return errs


def c_test(tree, cc, work):
    exe = work / "qplayer_route_test"
    r = subprocess.run([cc, "-Wall", "-Wextra", "-Werror", "-I", str(tree / "engine/h2shared"),
                        "-o", str(exe), str(tree / "engine/tests/qplayer_route_test.c")],
                       capture_output=True, text=True)
    if r.returncode:
        return ["qplayer_route_test.c does not compile:\n" + r.stderr[-2000:]]
    hc = sorted(str(p) for p in (ROOT / "gamecode/hc/h2").glob("*.hc"))
    r = subprocess.run([str(exe)] + hc, capture_output=True, text=True)
    if r.returncode:
        return ["qplayer_route_test failed:\n" + (r.stderr or r.stdout)[-2000:]]
    return []


def check(tree, cc, work):
    return static_checks(tree) + c_test(tree, cc, work)


MUTANTS = [
    ("engine/h2shared/qplayer_route.h", "\treturn crouched && !room_to_stand;", "\treturn 0;",
     "letting go stands him up inside the ceiling"),
    ("engine/h2shared/qplayer_route.h", "\tif (!alive)\n\t\treturn crouched;\n", "",
     "a dead player crouches and stands"),
    ("engine/h2shared/qplayer_route.h", "\tif (flags2 & QP_FL2_CROUCHED)\n\t\treturn 1;\n", "",
     "+crouch is ignored"),
    ("engine/h2shared/qplayer_route.h", "#define QP_CROUCH_HEIGHT\t28.0f", "#define QP_CROUCH_HEIGHT\t32.0f",
     "a 32-unit box, which hull 3 does not take"),
    ("engine/h2shared/qplayer_route.h", "#define QP_CROUCH_EYE_DROP\t26.0f", "#define QP_CROUCH_EYE_DROP\t22.0f",
     "the eye drops less than Hexen II's"),
    ("engine/h2shared/qplayer_route.h", "#define QP_CROUCH_HASTED\t0.6f", "#define QP_CROUCH_HASTED\t1.0f",
     "full speed crouched"),
    ("engine/h2shared/qplayer_route.h", "#define QP_FL2_CROUCHED\t\t4096", "#define QP_FL2_CROUCHED\t\t8192",
     "reads Hexen II's crouch toggle bit instead of the button"),
    ("engine/h2shared/qplayer_route.h", "return height < (QP_STAND_HEIGHT + QP_CROUCH_HEIGHT) / 2;",
     "return height <= QP_STAND_HEIGHT;", "a standing box counts as crouched"),
    ("engine/h2shared/pr_qplayer.h", "\tif (fnum == qp_routes.q_entry[QP_PLAYERPRETHINK])\n\t\tPR_QuakePlayerCrouch (self);\n", "",
     "the crouch is never run"),
    ("engine/h2shared/pr_qplayer.h", "q_entry[QP_PLAYERPRETHINK])\n\t\tPR_QuakePlayerCrouch",
     "q_entry[QP_PLAYERPOSTTHINK])\n\t\tPR_QuakePlayerCrouch", "the crouch runs after Quake's movement"),
    ("engine/h2shared/pr_qplayer.h", "\t\troom = !tr.startsolid && !tr.allsolid;\n", "",
     "stands up with no room check"),
    ("engine/h2shared/pr_qplayer.h", "MOVE_NORMAL, ent);", "MOVE_NOMONSTERS, ent);",
     "stands up into a monster"),
    ("engine/h2shared/pr_qplayer.h", "+= want ? -QP_CROUCH_EYE_DROP : QP_CROUCH_EYE_DROP;",
     "+= want ? QP_CROUCH_EYE_DROP : -QP_CROUCH_EYE_DROP;", "the eye rises when crouching"),
    ("engine/h2shared/pr_qplayer.h", "\tSV_LinkEdict (ent, false);\n}", "}",
     "the resized box is not relinked"),
    ("engine/h2shared/pr_qplayer.h", "\tif (alive)\n\t\tent->v.hasted", "\tent->v.hasted",
     "a dead player's speed is overwritten"),
    ("engine/h2shared/pr_qplayer.h", "\tVectorCopy (maxs, ent->v.maxs);\n",
     "\tVectorCopy (maxs, ent->v.maxs);\n\tent->v.mins[2] = ent->v.maxs[2] - 28;\n", "the crouch moves his feet"),
    ("engine/h2shared/sv_model.c", "\thull->clip_maxs[2] = 16;", "\thull->clip_maxs[2] = 20;",
     "hull 3 grows past Hexen II's crouch box"),
    ("engine/h2shared/server_defs.h", "#define\tFL2_CROUCHED\t\t4096", "#define\tFL2_CROUCHED\t\t2048",
     "the engine's bit moves away from the route's"),
    ("engine/rust/src/lib.rs", "pub const FL2_CROUCHED: i32 = 4096;", "pub const FL2_CROUCHED: i32 = 2048;",
     "the Rust world_consts FL2_CROUCHED bit moves away from the route's"),
]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--no-mutants", action="store_true")
    a = ap.parse_args()
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        print("test_quake_player_crouch: no C compiler")
        return 1
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        errs = check(ROOT, cc, tmp)
        if errs:
            print("FAIL:\n  " + "\n  ".join(errs))
            return 1
        print("ok: the Quake player's crouch is Hexen II's")
        if a.no_mutants:
            return 0
        bad = 0
        for i, (path, old, new, why) in enumerate(MUTANTS):
            tree = tmp / ("m%d" % i)
            for f in FILES:
                (tree / f).parent.mkdir(parents=True, exist_ok=True)
                shutil.copy(ROOT / f, tree / f)
            text = (tree / path).read_text(encoding="latin-1")
            if text.count(old) != 1:
                print("MUTANT %d does not apply (%s): %r" % (i, why, old))
                bad += 1
                continue
            (tree / path).write_text(text.replace(old, new), encoding="latin-1")
            if not check(tree, cc, tree):
                print("MUTANT %d survived: %s" % (i, why))
                bad += 1
        if bad:
            return 1
        print("ok: all %d mutants caught" % len(MUTANTS))
    return 0


if __name__ == "__main__":
    sys.exit(main())
