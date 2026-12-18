#!/usr/bin/env python3
"""The crossover parity harness's data-free parts (GitHub #1195).

tools/crossover_trace runs Quake maps, so it needs the user's Quake PAK and
never runs in CI.  What it computes from a run does not need one.  This
feeds the diff engine synthetic traces and pins:

  - the engine's sv_enttrace record layout (pr_edict.c's fprintf formats)
    is the one enttrace.parse reads;
  - identical runs, runs that load a few frames apart, and a move that
    lands one tick late do not differ; a door that goes too far, one that
    goes the wrong way, one that disappears, and a solid change do, at the
    right time;
  - the allowlist format: five tab-separated columns, a reason required,
    the mode and field checked; matching is by pattern;
  - the checked-in allowlist parses and every entry has a reason;
  - fire_plan sets each mover off the way the map would, once.
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools/crossover_trace"))
import crossover_trace  # noqa: E402
import enttrace  # noqa: E402

FAILS = []


def check(cond, what):
    if not cond:
        FAILS.append(what)


def trace(moves, start=1.0, fire=2.0, frames=400, dt=1 / 72):
    """moves: {key: f(t) -> origin or None (gone)}; t is time after fire."""
    out = ["# enttrace 1", "M\te1m1\t1234\t3"]
    last = {}
    for i in range(frames):
        t = start + i * dt
        out.append("T\t%.4f" % t)
        if abs(t - fire) < dt / 2:
            out.append("F\t%.4f\t*1\tuse" % t)
        for key, f in moves.items():
            o = f(t - fire)
            state = None if o is None else ("E\t%s\tdoor\t\t%.2f %.2f %.2f\t0.00 0.00 0.00\t0.00 0.00 0.00\t%d\t7"
                                            % (key, o[0], o[1], o[2], 4 if len(o) < 4 else o[3]))
            if state is None and last.get(key) is not None:
                out.append("R\t%s" % key)
            elif state is not None and state != last.get(key):
                out.append(state)
            last[key] = state
    return enttrace.parse("\n".join(out) + "\n")


def door(speed=100, dist=96, delay=0.0, sign=-1):
    def f(t):
        t -= delay
        return (0.0, sign * min(max(t, 0.0) * speed, dist), 0.0)
    return f


def test_format():
    src = (ROOT / "engine/h2shared/pr_edict.c").read_text()
    fmts = re.findall(r'fprintf \(enttrace_fp, "([A-Z#][^"]*)"', src)
    kinds = {f[0]: f for f in fmts}
    check(set(kinds) == {"#", "M", "T", "F", "E", "R"}, "pr_edict.c writes records %s" % sorted(kinds))
    e = kinds.get("E", "")
    check(e.count("\\t") == 8, "E record has %d tabs, enttrace.parse wants 8" % e.count("\\t"))
    check(kinds.get("F", "").count("\\t") == 3, "F record is not F time entity how")
    check(kinds.get("M", "").count("\\t") == 3, "M record is not M map crc mode")
    check("enttrace 1" in kinds.get("#", ""), "trace header version changed: update enttrace.py")


def test_diff():
    ref = trace({"*1": door(), "*2": door(sign=1)})
    check(enttrace.diff(ref, ref) == [], "a trace differs from itself")
    late_load = trace({"*1": door(), "*2": door(sign=1)}, start=1.3, fire=2.3)
    check(enttrace.diff(ref, late_load) == [], "runs that load 0.3 s apart differ")
    train = {"*1": lambda t: (50 * (t + 2), 0, 0)}
    check(enttrace.diff(trace(train), trace(train, start=1.6)) == [],
          "a run whose trace starts later differs before it began")
    # A train that starts itself runs on the map's clock, not the stimulus.
    both = {"*1": door(), "*2": lambda t: (40 * (t + 2), 0, 0)}
    late = trace({"*1": door(), "*2": lambda t: (40 * (t + 2.3), 0, 0)}, start=1.3, fire=2.3)
    check(enttrace.diff(trace(both), late) == [], "a self-started train differs: the map clock was not tried")
    check(enttrace.diff(trace(both), trace({"*1": door(), "*2": lambda t: (40 * (t + 2.5), 0, 0)})) != [],
          "a train running late on the map clock is not caught")
    tick = trace({"*1": door(delay=1 / 72), "*2": door(sign=1)})
    check(enttrace.diff(ref, tick) == [], "a move one tick late differs")
    far = trace({"*1": door(dist=192), "*2": door(sign=1)})
    d = enttrace.diff(ref, far)
    check(len(d) == 1 and d[0]["key"] == "*1" and d[0]["field"] == "origin",
          "a door that goes too far: %s" % d)
    if d:
        check(0.9 < d[0]["time"] < 1.05, "too-far door found at %s, not when it passed 96" % d[0]["time"])
        check(abs(d[0]["maxdev"] - 96) < 1.5, "too-far door max deviation %s" % d[0]["maxdev"])
    wrong = trace({"*1": door(sign=1), "*2": door(sign=1)})
    d = enttrace.diff(ref, wrong)
    check([x["key"] for x in d] == ["*1"] and d[0]["time"] < 0.1, "a door that goes the wrong way: %s" % d)
    gone = trace({"*1": door(), "*2": lambda t: None if t > 1 else (0, 0, 0)})
    d = enttrace.diff(trace({"*1": door(), "*2": lambda t: (0, 0, 0)}), gone)
    check([(x["key"], x["field"]) for x in d] == [("*2", "present")], "a removed entity: %s" % d)
    solid = trace({"*1": lambda t: (0, 0, 0, 0 if t > 0.5 else 4)})
    d = enttrace.diff(trace({"*1": lambda t: (0, 0, 0, 4)}), solid)
    check([(x["key"], x["field"]) for x in d] == [("*1", "solid")], "a solid change: %s" % d)
    check(enttrace.diff(ref, far, tol=200) == [], "tolerance is not applied")
    try:
        enttrace.parse("E\t*1\tdoor\n")
        check(False, "an E line before any frame parses")
    except ValueError:
        pass


def test_allowlist():
    rules = enttrace.parse_allowlist("# c\nmaps\te1m*\t*3\torigin\tdecided in #1\n"
                                     "*\t*\ttrigger_*\tpresent\tharmless, #2\n")
    check(len(rules) == 2, "allowlist with two entries")
    d = {"key": "*3", "classname": "door", "field": "origin"}
    check(enttrace.allowed(rules, "maps", "e1m4", d), "pattern match")
    check(not enttrace.allowed(rules, "cross", "e1m4", d), "mode is matched")
    for key in ("*30", "*13"):
        check(not enttrace.allowed(rules, "maps", "e1m4", {"key": key, "classname": "door", "field": "origin"}),
              "entity *3 matches %s" % key)
    t = {"key": "*28", "classname": "trigger_counter", "field": "present"}
    check(enttrace.allowed(rules, "cross", "e1m1", t), "classname pattern")
    check(not enttrace.allowed(rules, "cross", "e1m1", dict(t, classname="door")), "classname pattern is matched")
    for bad in ("maps\te1m1\t*3\torigin\t\n", "maps\te1m1\t*3\torigin\n",
                "pure\te1m1\t*3\torigin\twhy\n", "maps\te1m1\t*3\tcolour\twhy\n",
                "maps e1m1 *3 origin why\n"):
        try:
            enttrace.parse_allowlist(bad)
            check(False, "allowlist accepts %r" % bad)
        except ValueError:
            pass
    shipped = enttrace.parse_allowlist((ROOT / "tools/crossover_trace/allowlist.tsv").read_text())
    for r in shipped:
        check(re.search(r"#\d+", r["reason"]), "allowlist line %d names no issue or decision" % r["line"])


def test_fire_plan():
    ents = [
        {"classname": "func_button", "model": "*1", "target": "t1"},
        {"classname": "func_door", "model": "*2", "targetname": "t1"},
        {"classname": "func_door", "model": "*3"},
        {"classname": "func_door", "model": "*4", "spawnflags": "16"},
        {"classname": "func_door", "model": "*5", "health": "10"},
        {"classname": "trigger_once", "model": "*6", "target": "t2"},
        {"classname": "func_door", "model": "*7", "targetname": "t2"},
        {"classname": "func_plat", "model": "*8"},
        {"classname": "func_plat", "model": "*9", "targetname": "t3"},
        {"classname": "func_train", "model": "*10", "target": "p1"},
        {"classname": "func_train", "model": "*11", "targetname": "t4"},
        {"classname": "func_button", "model": "*12", "target": "t4"},
        {"classname": "func_door_secret", "model": "*13"},
        {"classname": "func_button", "model": "*15", "health": "1", "target": "t9"},
        {"classname": "func_wall", "model": "*14"},
        {"classname": "monster_army"},
    ]
    want = [("*1", "touch"), ("*3", "trigger"), ("*4", "use"), ("*5", "die"), ("*7", "use"),
            ("*8", "trigger"), ("*9", "use"), ("*12", "touch"), ("*13", "use"),
            ("*15", "touch"), ("*15", "die")]
    got = crossover_trace.fire_plan(ents)
    check(got == want, "fire_plan:\n  got  %s\n  want %s" % (got, want))
    cfg = crossover_trace.script(got, 3, "trace.txt")
    check(cfg.index("sv_enttrace trace.txt") < cfg.index("sv_entfire *1 touch"), "the trace starts before the stimulus")
    check(cfg.rstrip().endswith("quit") and 'sv_enttrace ""' in cfg, "the run closes the trace and quits")
    check(cfg.index("setpos") < cfg.index("sv_enttrace trace.txt"), "the player leaves the world before tracing")


def main():
    for t in (test_format, test_diff, test_allowlist, test_fire_plan):
        t()
    if FAILS:
        print("\n".join("FAIL: " + f for f in FAILS))
        return 1
    print("ok: crossover trace format, diff, allowlist and fire plan")
    return 0


if __name__ == "__main__":
    sys.exit(main())
