#!/usr/bin/env python3
"""Summarise a HexenWorld prediction trace (GitHub #650).

    hw_predict_trace.py <qconsole.log> [--check]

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
  path        frames drawn by the replay vs the single-step fallback

--check exits 1 unless at least 95% of walk frames advanced and the p95
post-ack error is under 1 unit; that is what #650 asks of the replay on a
local server.
"""
import math
import re
import sys

FRAME = re.compile(
    r"^hwpred (?P<t>[\d.]+) (?P<path>replay|single) ran (?P<ran>-?\d+) part (?P<part>-?\d+) "
    r"ack (?P<ack>-?\d+) out (?P<out>-?\d+) org (?P<ox>\S+) (?P<oy>\S+) (?P<oz>\S+) "
    r"off \S+ \S+ \S+ srv (?P<sx>\S+) (?P<sy>\S+) (?P<sz>\S+)")
WINDOW = 0.25	# the longest gap between server moves that is still a walk
ACK = re.compile(r"^hwpredack (?P<t>[\d.]+) ack (?P<ack>-?\d+) out (?P<out>-?\d+) err "
                 r"(?:(?P<ex>\S+) (?P<ey>\S+) (?P<ez>\S+)|none)")


def pct(values, p):
    if not values:
        return float("nan")
    s = sorted(values)
    return s[min(len(s) - 1, int(math.ceil(p / 100.0 * len(s))) - 1)]


def summarise(lines):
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
    if not moved_t:
        return {"frames": len(frames), "walk": 0}
    walk, j = [], 0
    for i in range(1, len(frames)):
        # j: the first server move at or after this frame
        while j < len(moved_t) and moved_t[j] < times[i]:
            j += 1
        if 0 < j < len(moved_t) and moved_t[j] - moved_t[j - 1] <= WINDOW:
            walk.append(i)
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
    mean = sum(speeds) / len(speeds) if speeds else 0.0
    sd = math.sqrt(sum((v - mean) ** 2 for v in speeds) / len(speeds)) if speeds else 0.0
    replay = sum(1 for i in walk if frames[i]["path"] == "replay")
    outstanding = [int(frames[i]["out"]) - int(frames[i]["ack"]) for i in walk]
    return {
        "walk_seconds": sum(times[i] - times[i - 1] for i in walk),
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
    }


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if len(args) != 1:
        sys.exit(__doc__.split("\n\n")[1])
    with open(args[0], encoding="utf-8", errors="replace") as f:
        r = summarise(f.read().splitlines())
    if r is None:
        sys.exit("no hwpred lines: was hw_predict_trace 1 set while walking?")
    if r.get("walk") == 0:
        sys.exit("the server never moved the player: no walk to measure")
    print("walk %.2fs: frames %d (%.0f fps), advanced %d (%.1f%%); speed mean %.0f u/s cv %.3f; "
          "post-ack err over %d acks: mean %.3f p95 %.3f max %.3f, %d unmeasured; "
          "replay frames %d/%d; packets in flight (median) %d"
          % (r["walk_seconds"], r["frames"], r["frames"] / r["walk_seconds"], r["advanced"], 100.0 * r["advanced"] / r["frames"],
             r["speed_mean"], r["speed_cv"], r["acks"], r["err_mean"], r["err_p95"],
             r["err_max"], r["unmeasured"], r["replay_frames"], r["frames"], r["outstanding_median"]))
    if "--check" in sys.argv:
        ok = r["advanced"] >= 0.95 * r["frames"] and r["err_p95"] < 1.0
        print("CHECK " + ("PASS" if ok else "FAIL"))
        sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
