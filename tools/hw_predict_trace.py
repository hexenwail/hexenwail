#!/usr/bin/env python3
"""Summarise a HexenWorld prediction trace (GitHub #650).

    hw_predict_trace.py <qconsole.log> [--check] [--face x:-1702]

The client prints one "hwpred" line per rendered frame and one "hwpredack"
line per local-player record while hw_predict_trace is 1 (cl_hw.c).
tools/hw-predict-check.sh runs a walk on a local hwsv with it set and points
this at <outdir>/client/qconsole.log.

A frame is part of the walk when it lies between two moves of the server's
record for the player at most a quarter second apart: the player is moving
on the server's side throughout, so a frame that draws nothing new is a
hitch.  The pauses between key holds, and the moment the client has already
stopped while the server catches up, mostly fall outside it.  Over the walk
this reports:

  frames      walk frames, and how many drew the player in a new place (one
              that did not is a visible hitch while moving)
  speed cv    the drawn speed per frame (move / frame time), as standard
              deviation over mean: 0 is perfectly even.  The old single-step
              model alternates still frames with double steps and scores
              high; acceleration and stops keep any real walk above 0
  err         |prediction - server| for the same acknowledged command, from
              the hwpredack lines: count, mean, p95, max, and how many acks
              could not be measured
  path        frames drawn by the replay vs the single-step fallback, and
              the most doors/plats/players the replay collided against
  held        over frames where neither the drawn origin nor the server's
              record moves (the latter for STILL seconds: the player has
              stopped, or is pushing into a door or wall), the largest
              distance between the two.  A replay that cannot see a closed
              door holds the player speed x round trip past its face; this
              catches that.  The start of a walk, when the client leads the
              server by a round trip, is excluded by the drawn one moving.

--face AXIS:VALUE names a plane the server never lets the player cross going
up that axis (a closed door's face, as the server stops the player's
origin): once the server's record is within a unit of it, the summary adds
how far past it the client ever drew the player.  --check then also wants
that under 2 units.  tools/hw-predict-door.steps says which plane.

--check requires at least one walk frame drawn by replay, at least 95% of
walk frames advanced, p95 post-ack error under 1 unit, and held distance
under 2 units. Omit --check to measure the single-step baseline.
"""
import argparse
import math
import re
import sys

FRAME = re.compile(
    r"^hwpred (?P<t>[\d.]+) (?P<path>replay|single) ran (?P<ran>-?\d+) part (?P<part>-?\d+) "
    r"ack (?P<ack>-?\d+) out (?P<out>-?\d+) org (?P<ox>\S+) (?P<oy>\S+) (?P<oz>\S+) "
    r"off \S+ \S+ \S+ srv (?P<sx>\S+) (?P<sy>\S+) (?P<sz>\S+)(?: solids (?P<solids>-?\d+))?")
WINDOW = 0.25	# the longest gap between server moves that is still a walk
STILL = 0.3	# seconds the server record must hold for "held"
ACK = re.compile(r"^hwpredack (?P<t>[\d.]+) ack (?P<ack>-?\d+) out (?P<out>-?\d+) err "
                 r"(?:(?P<ex>\S+) (?P<ey>\S+) (?P<ez>\S+)|none)")


def pct(values, p):
    if not values:
        return float("nan")
    s = sorted(values)
    return s[min(len(s) - 1, int(math.ceil(p / 100.0 * len(s))) - 1)]


def summarise(lines, face=None):
    frames, acks = [], []
    for line in lines:
        m = FRAME.match(line)
        if m:
            frames.append(m)
            continue
        m = ACK.match(line)
        if m:
            acks.append(m)
    if len(frames) < 2:
        return None

    def srv(m):
        return (float(m["sx"]), float(m["sy"]))

    times = [float(m["t"]) for m in frames]
    moved_t = [times[i] for i in range(1, len(frames))
               if math.dist(srv(frames[i]), srv(frames[i - 1])) > 0.01]
    walk, j = [], 0
    for i in range(1, len(frames)):
        # j: the first server move at or after this frame
        while j < len(moved_t) and moved_t[j] < times[i]:
            j += 1
        if 0 < j < len(moved_t) and moved_t[j] - moved_t[j - 1] <= WINDOW:
            walk.append(i)
    walk_seconds = sum(times[i] - times[i - 1] for i in walk)
    if walk_seconds <= 0:
        return {"walk": 0}
    t0, t1 = moved_t[0], moved_t[-1]
    speeds, advanced = [], 0
    for i in walk:
        a = (float(frames[i - 1]["ox"]), float(frames[i - 1]["oy"]))
        b = (float(frames[i]["ox"]), float(frames[i]["oy"]))
        d = math.dist(a, b)
        dt = times[i] - times[i - 1]
        if dt > 0:
            speeds.append(d / dt)
        advanced += d > 0.01
    errs, unmeasured = [], 0
    for m in acks:
        if not (t0 <= float(m["t"]) <= t1):
            continue
        if m["ex"] is None:
            unmeasured += 1
            continue
        errs.append(math.sqrt(sum(float(m[k]) ** 2 for k in ("ex", "ey", "ez"))))
    held, last_move = 0.0, times[0]
    for i in range(1, len(frames)):
        if math.dist(srv(frames[i]), srv(frames[i - 1])) > 0.01:
            last_move = times[i]
        elif times[i] - last_move >= STILL:
            drawn = (float(frames[i]["ox"]), float(frames[i]["oy"]))
            before = (float(frames[i - 1]["ox"]), float(frames[i - 1]["oy"]))
            if math.dist(drawn, before) < 0.01:
                held = max(held, math.dist(drawn, srv(frames[i])))
    past = None
    if face:
        axis, plane = face
        reached = False
        for f in frames:
            if float(f["s" + axis]) >= plane - 1.0:
                reached = True
            if reached:
                past = max(past if past is not None else -1e9, float(f["o" + axis]) - plane)
    mean = sum(speeds) / len(speeds) if speeds else 0.0
    sd = math.sqrt(sum((v - mean) ** 2 for v in speeds) / len(speeds)) if speeds else 0.0
    replay = sum(1 for i in walk if frames[i]["path"] == "replay")
    outstanding = [int(frames[i]["out"]) - int(frames[i]["ack"]) for i in walk]
    return {
        "walk_seconds": walk_seconds,
        "frames": len(walk),
        "advanced": advanced,
        "speed_mean": mean,
        "speed_cv": sd / mean if mean > 0 else float("inf"),
        "acks": len(errs),
        "unmeasured": unmeasured,
        "err_mean": sum(errs) / len(errs) if errs else float("nan"),
        "err_p95": pct(errs, 95),
        "err_max": max(errs) if errs else float("nan"),
        "replay_frames": replay,
        "outstanding_median": pct(outstanding, 50),
        "held": held,
        "past_face": past,
        "solids_max": max([int(frames[i]["solids"] or 0) for i in walk] or [0]),
    }


def parse_face(text):
    try:
        axis, value = text.split(":")
        plane = float(value)
        if axis in ("x", "y", "z") and math.isfinite(plane):
            return axis, plane
    except ValueError:
        pass
    raise argparse.ArgumentTypeError("expected x:VALUE, y:VALUE or z:VALUE with a finite coordinate")


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0], allow_abbrev=False)
    parser.add_argument("log", help="client qconsole.log")
    parser.add_argument("--check", action="store_true", help="fail if the walk misses the prediction thresholds")
    parser.add_argument("--face", type=parse_face, metavar="AXIS:VALUE", help="measure overshoot past a door face")
    args = parser.parse_args()
    face = args.face
    with open(args.log, encoding="utf-8", errors="replace") as f:
        r = summarise(f, face)
    if r is None:
        sys.exit("no hwpred lines: was hw_predict_trace 1 set while walking?")
    if r.get("walk") == 0:
        sys.exit("no walk to measure: need two server moves within a quarter second of each other")
    print("walk %.2fs: frames %d (%.0f fps), advanced %d (%.1f%%); speed mean %.0f u/s cv %.3f; "
          "post-ack err over %d acks: mean %.3f p95 %.3f max %.3f, %d unmeasured; "
          "replay frames %d/%d; packets in flight (median) %d; physents besides the world (max) %d; held %.2f"
          % (r["walk_seconds"], r["frames"], r["frames"] / r["walk_seconds"], r["advanced"], 100.0 * r["advanced"] / r["frames"],
             r["speed_mean"], r["speed_cv"], r["acks"], r["err_mean"], r["err_p95"],
             r["err_max"], r["unmeasured"], r["replay_frames"], r["frames"], r["outstanding_median"], r["solids_max"], r["held"]))
    if face:
        print("past the %s = %g face: %s" % (face[0], face[1], "never reached" if r["past_face"] is None
                                              else "%.2f units at most" % r["past_face"]))
    if args.check:
        ok = r["advanced"] >= 0.95 * r["frames"] and r["err_p95"] < 1.0 and r["held"] < 2.0
        if not r["replay_frames"]:
            print("no walk frame used replay; measured only the single-step fallback")
            ok = False
        if face:
            ok = ok and r["past_face"] is not None and r["past_face"] < 2.0
        print("CHECK " + ("PASS" if ok else "FAIL"))
        sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
