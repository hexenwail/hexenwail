#!/usr/bin/env python3
"""steps2cfg.py <steps> <out.cfg> <names.txt> -- a headless-drive.sh step file
as a console script, for an engine driven without X: the win64 build under
Wine (tools/wine-drive.sh), where xdotool has no window to type into.

  cmd X        X
  sleep N      N*10 frames of `wait` (the sweeps hold game time with
               host_framerate, so the frames only settle the picture)
  shot NAME    15 frames, `screenshot png`, 20 frames; NAME goes to
               names.txt in shot order, so the shots can be renamed after

Stops at the first `console` (the sweeps' map change: a second map would need
its own +map), and ends with `quit`.  Any other verb is refused.
"""
import sys


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__.strip().splitlines()[0])
    steps, out, names_out = sys.argv[1:4]
    cfg, names = [], []
    for line in open(steps):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        verb, _, arg = line.partition(" ")
        if verb == "console":
            break
        if verb == "cmd":
            cfg.append(arg)
        elif verb == "sleep":
            cfg += ["wait"] * int(float(arg) * 10)
        elif verb == "shot":
            cfg += ["wait"] * 15
            cfg.append("screenshot png")
            cfg += ["wait"] * 20
            names.append(arg)
        else:
            sys.exit("steps2cfg: unhandled verb %r in %s" % (verb, steps))
    cfg.append("quit")
    with open(out, "w") as f:
        f.write("\n".join(cfg) + "\n")
    with open(names_out, "w") as f:
        f.write("\n".join(names) + "\n")
    print("steps2cfg: %d lines, %d shots" % (len(cfg), len(names)))


if __name__ == "__main__":
    main()
