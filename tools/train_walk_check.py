#!/usr/bin/env python3
"""train_walk_check.py -- does a patrolling monster board a moving train? (#116)

A field report (#116) says patrolling monsters will not walk onto a moving
func_train and circle in front of it instead.  This builds one small map per
deck shape, runs it on h2ded with retail data and our gamecode, samples the
monster's origin once a second and counts how often it crossed the deck, with
sv_debugmovestep naming every refused step.

Map: a 1024x1024 room.  A monster patrols between two path_corners at
y = -320 and y = +320 (x = 0).  A 384x128 deck lies across that path; as a
train it slides along x between two path_corners, and its overlap keeps
x = -64..64 covered the whole time, so the crossing is always there.

Variants:
  flush     train sunk in a floor trench, top flush with the floor
  raisedN   train sitting on the floor, top at z = N
  wallN     the same deck as a static func_wall (the control for raisedN)

Output per variant: samples of the monster's origin, how many of them were
standing on the deck (x -48..48, y -48..48, a region the deck covers at every
moment), patrol crossings from one side to the other (by any route, including
around the end of a raised deck), and the commonest refusal reasons.

Measured 2026-12-11 (monster_archer, our gamecode, 40 s):
  variant    samples  on-deck  crosses  refusals
  flush      40       8        3        none
  raised16   40       8        3        none      (16 < STEPSIZE 18: steps up)
  raised24   40       0        2        90 x step-down trace allsolid touched=train
  wall24     40       0        1        161 x step-down trace allsolid touched=solid wall
raised24's two crossings go round the end of the deck: the monster walks
along it, refused at every step toward it, until it clears the end.
So a moving train is treated exactly like a static brush.  A deck whose top is
more than 18 units above the floor is refused, as in vanilla Hexen II and
Quake.  #116 needs the reporter's deck height before anything else.

Usage:
  tools/train_walk_check.py <outdir> [variant...] [--monster CLASS]
      [--basedir ~/hexen2] [--seconds 40]

Needs: the retail data1 (pak0, pak1, Strings.txt) in --basedir, nix (for
.#utils and .#h2ded-bundled), and tools/serve.sh.  Runs without bwrap,
because the overlay basedir symlinks into --basedir.
"""
import argparse
import importlib.util
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("mk", ROOT / "tools/mk-synth-testgame.py")
mk = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mk)
brush, ent = mk.brush, mk.ent

H, Z, T = 512, 256, 16          # room half-size, height, wall thickness
TX, TY, TD = 384, 64, 80        # trench half-length, half-width, depth
PATROL_Y = 320
CROSS = 200                     # |y| a crossing must reach on each side


def map_text(variant, monster):
    if variant == "flush":
        top, sunk, static = 0, True, False
    else:
        m = re.fullmatch(r"(raised|wall)(\d+)", variant)
        if not m:
            sys.exit("train_walk_check: unknown variant %r" % variant)
        top, sunk, static = int(m.group(2)), False, m.group(1) == "wall"
    if sunk:
        w = [brush((-H-T, -H-T, -T), (H+T, -TY, 0), "floor"),
             brush((-H-T, TY, -T), (H+T, H+T, 0), "floor"),
             brush((-H-T, -TY, -T), (-TX, TY, 0), "floor"),
             brush((TX, -TY, -T), (H+T, TY, 0), "floor"),
             brush((-TX, -TY, -TD-T), (TX, TY, -TD), "floor"),
             brush((-TX-T, -TY, -TD-T), (-TX, TY, -T), "wall"),
             brush((TX, -TY, -TD-T), (TX+T, TY, -T), "wall"),
             brush((-TX, -TY-T, -TD-T), (TX, -TY, -T), "wall"),
             brush((-TX, TY, -TD-T), (TX, TY+T, -T), "wall")]
        deck, pz = brush((-64, -TY, -64), (320, TY, 0), "trim"), -64
    else:
        w = [brush((-H-T, -H-T, -T), (H+T, H+T, 0), "floor")]
        deck, pz = brush((-64, -TY, 0), (320, TY, top), "trim"), 0
    w += [brush((-H-T, -H-T, 0), (-H, H+T, Z), "wall"),
          brush((H, -H-T, 0), (H+T, H+T, Z), "wall"),
          brush((-H, -H-T, 0), (H, -H, Z), "wall"),
          brush((-H, H, 0), (H, H+T, Z), "wall"),
          brush((-H-T, -H-T, Z), (H+T, H+T, Z+T), "ceil")]
    out = ['{', '"classname" "worldspawn"', '"wad" "t.wad"'] + w + ['}']
    if static:
        out += ['{', '"classname" "func_wall"', deck, '}']
    else:
        # a train puts its mins at each path_corner: x -320..64, then -64..320
        out += ['{', '"classname" "func_train"', '"target" "ta"', '"speed" "48"', deck, '}']
        out += ent("path_corner", targetname="ta", target="tb", origin="-320 -64 %d" % pz, wait="0.5")
        out += ent("path_corner", targetname="tb", target="ta", origin="-64 -64 %d" % pz, wait="0.5")
    # the monster first, so it is the first entity after the train's corners
    out += ent(monster, origin="0 -300 40", target="pa", angle="90")
    out += ent("path_corner", targetname="pa", target="pb", origin="0 -%d 24" % PATROL_Y)
    out += ent("path_corner", targetname="pb", target="pa", origin="0 %d 24" % PATROL_Y)
    out += ent("info_player_start", origin="-400 -400 40")
    out += ent("light", origin="0 0 200", light="300")
    return "\n".join(out) + "\n"


def nix_out(attr):
    r = subprocess.run(["nix", "build", "%s#%s" % (ROOT, attr), "--no-link", "--print-out-paths"],
                       capture_output=True, text=True, check=True)
    return Path(r.stdout.split()[0])


def run_variant(out, variant, monster, basedir, utils, h2ded, seconds):
    work = out / variant
    (work / "base/data1/maps").mkdir(parents=True, exist_ok=True)
    (work / "t.wad").write_bytes(mk.wad2([(n, "D", mk.miptex(n, c)) for n, c in sorted(mk.TEXTURES.items())]))
    (work / "trainwalk.map").write_text(map_text(variant, monster))
    for tool in ("qbsp", "light"):
        subprocess.run([str(utils / tool), "trainwalk"], cwd=work, check=True, capture_output=True)
    (work / "trainwalk.bsp").replace(work / "base/data1/maps/trainwalk.bsp")
    d1 = work / "base/data1"
    for name, src in (("pak0.pak", "pak0.pak"), ("pak1.pak", "pak1.pak"), ("strings.txt", "Strings.txt")):
        link = d1 / name
        if not link.exists():
            link.symlink_to((basedir / "data1" / src).resolve())
    for p in (h2ded / "share/hexenwail/data1").glob("progs*.dat"):
        (d1 / p.name).write_bytes(p.read_bytes())

    cmds = ["deathmatch 0", "coop 0", "skill 1", "sv_debugmovestep 5000", "map trainwalk",
            "wait 1", "edicts"]
    for i in range(seconds):
        cmds += ["wait 1", "echo SAMPLE %d" % i, "edicts"]
    env = dict(os.environ, NO_BWRAP="1", TIMEOUT=str(seconds + 60), ENGINE=str(h2ded / "bin/h2ded"))
    env.pop("LD_LIBRARY_PATH", None)
    subprocess.run([str(ROOT / "tools/serve.sh"), str(work / "run"), str(work / "base")],
                   input="\n".join(cmds) + "\n", text=True, env=env, cwd=ROOT,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    log = (work / "run/qconsole.log").read_text(errors="replace")

    # the monster's origin per sample, from each full edict dump
    ys, sample, cur = [], None, None
    for line in log.splitlines():
        if line.startswith("SAMPLE "):
            sample = int(line.split()[1])
        elif line.startswith("EDICT "):
            cur = {}
        elif cur is not None and line.startswith("origin"):
            cur["origin"] = line
        elif cur is not None and line.startswith("classname"):
            if line.split()[1] == monster and sample is not None and "origin" in cur:
                ys.append([float(c) for c in cur["origin"].split("'")[1].split()])
            cur = None
    # x -64..64 is under the deck at every moment, so standing there (inset
    # by the monster's 16-unit half-width) means standing on the deck; going
    # round the end of a raised deck never lands there.
    on_deck = sum(1 for x, y, z in ys if abs(x) < 48 and abs(y) < TY - 16)
    side, crossings = None, 0
    for x, y, z in ys:
        s = 1 if y > CROSS else -1 if y < -CROSS else None
        if s is not None:
            if side is not None and s != side:
                crossings += 1
            side = s
    refusals = {}
    for line in log.splitlines():
        if line.startswith("sv_debugmovestep:") and " mover " not in line:
            key = re.sub(r"\(move=[^)]*\)|foot=\S+ \S+ \S+|\[[^]]*\]|-?\d+\.\d+", "", line).split(":", 1)[1].strip()
            refusals[key] = refusals.get(key, 0) + 1
    return ys, crossings, on_deck, refusals


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("outdir", type=Path)
    ap.add_argument("variants", nargs="*", default=["flush", "raised16", "raised24", "wall24"])
    ap.add_argument("--monster", default="monster_archer")
    ap.add_argument("--basedir", type=Path, default=Path.home() / "hexen2")
    ap.add_argument("--seconds", type=int, default=40)
    a = ap.parse_args()
    if not (a.basedir / "data1/pak1.pak").exists():
        sys.exit("train_walk_check: %s has no retail data1/pak1.pak" % a.basedir)
    utils, h2ded = nix_out("utils") / "bin", nix_out("h2ded-bundled")
    a.outdir.mkdir(parents=True, exist_ok=True)
    print("%-10s %-8s %-8s %-8s %s" % ("variant", "samples", "on-deck", "crosses", "refusals"))
    for v in a.variants:
        ys, crossings, on_deck, refusals = run_variant(a.outdir.resolve(), v, a.monster, a.basedir,
                                              utils, h2ded, a.seconds)
        top = "; ".join("%d x %s" % (n, k) for k, n in sorted(refusals.items(), key=lambda kv: -kv[1])[:2])
        print("%-10s %-8d %-8d %-8d %s" % (v, len(ys), on_deck, crossings, top or "none"))
        if not ys:
            print("  no samples: read %s" % (a.outdir / v / "run/qconsole.log"))


if __name__ == "__main__":
    main()
