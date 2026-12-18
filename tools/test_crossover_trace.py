#!/usr/bin/env python3
"""The crossover parity harness's data-free parts (GitHub #1195).

tools/crossover_trace runs Quake maps, so it needs the user's Quake PAK and
never runs in CI.  What it computes from a run does not need one.  This
feeds the diff engine synthetic traces and pins:

  - the engine's sv_enttrace record layout (pr_edict.c's fprintf formats)
    is the one enttrace.parse reads, and the engine calls the event hooks
    (use in OP_CALL, sounds in PF_sound, removals in ED_Free) under !H2W;
  - identical runs, runs that load a few frames apart, and a move that
    lands one tick late do not differ; a door that goes too far, one that
    goes the wrong way, one that disappears, and a solid change do, at the
    right time;
  - the allowlist format: five tab-separated columns, a reason required,
    the mode and field checked; matching is by pattern;
  - the checked-in allowlist parses and every entry has a reason;
  - fire_plan sets each mover off the way the map would, once; item_plan
    touches every item by its lump key; the run cfg spaces pickups apart;
  - events: a use and a sound are compared by order, time, channel and
    sample; a pickup by whether it gives anything (what it gives is the
    mapping tables', and Hexen II's health box heals 10 to Quake's 25);
  - point entities: where one stands is compared, how it spins is not.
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
    out = ["# enttrace 2", "M\te1m1\t1234\t3"]
    last = {}
    for i in range(frames):
        t = start + i * dt
        out.append("T\t%.4f" % t)
        if abs(t - fire) < dt / 2:
            out.append("F\t%.4f\t*1\tuse" % t)
        for key, f in moves.items():
            o = f(t - fire)
            state = None if o is None else (
                "E\t%s\tdoor\t\t%.2f %.2f %.2f\t0.00 0.00 0.00\t0.00 0.00 0.00\t%d\t7\t%s"
                "\t%.2f %.2f %.2f\t%.2f %.2f %.2f"
                % (key, o[0], o[1], o[2], 4 if len(o) < 4 else o[3], key,
                   o[0] - 8, o[1] - 8, o[2], o[0] + 8, o[1] + 8, o[2] + 16))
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
    check('Cmd_AddCommand ("sv_entempty", SV_EntEmpty_f)' in src, "sv_entempty is not registered")
    check(set(kinds) == {"#", "M", "T", "F", "E", "R", "U", "S", "P", "C"}, "pr_edict.c writes records %s" % sorted(kinds))
    e = kinds.get("E", "")
    check(e.count("\\t") == 11, "E record has %d tabs, enttrace.parse wants 11" % e.count("\\t"))
    check(kinds.get("F", "").count("\\t") == 3, "F record is not F time entity how")
    check(kinds.get("M", "").count("\\t") == 3, "M record is not M map crc mode")
    check(kinds.get("U", "").count("\\t") == 2, "U record is not U entity other")
    check(kinds.get("S", "").count("\\t") == 4, "S record is not S entity channel sample by")
    check(kinds.get("C", "").count("\\t") == 2, "C record is not C entity text")
    check("enttrace 2" in kinds.get("#", ""), "trace header version changed: update enttrace.py")
    # The hooks that write U, S and R, each in Hexen II's server only.
    for path, hook in (("engine/h2shared/pr_exec.c", "SV_EntTraceCall (a->function)"),
                       ("engine/h2shared/pr_cmds.c",
                        "SV_EntTraceStartSound (entity, channel, sample, volume, attenuation);\n\t\treturn;"),
                       ("engine/h2shared/pr_cmds.c", "SV_EntTraceCenterprint (PROG_TO_EDICT (*sv_globals.self), s)"),
                       ("engine/h2shared/pr_edict.c", "SV_EntTraceFreed (ed)")):
        text = (ROOT / path).read_text()
        i = text.find(hook)
        check(i >= 0, "%s does not call %s" % (path, hook))
        check(text.rfind("#ifndef H2W", 0, i) > text.rfind("#endif", 0, i), "%s: %s is not under #ifndef H2W" % (path, hook))
    # S is what SV_StartSound sent, not what was asked for: a sound with no
    # precache never plays, and must not look as if it did (#1247).
    ts = re.search(r"void SV_EntTraceStartSound \(.*?\n\}", src, re.S)
    ts = ts.group(0) if ts else ""
    check(ts.find("int\tbefore = sv.datagram.cursize;") >= 0 and
          ts.find("SV_StartSound (ent,") < ts.find("if (sv.datagram.cursize == before") < ts.find('fprintf (enttrace_fp, "S'),
          "the trace writes S before, or without asking whether, SV_StartSound sent the sound")
    check(src.count('"S\\t%s\\t%d\\t%s\\t%s\\n"') == 1 and src.count('"S\\t') == 1,
          "another S writer skips SV_EntTraceStartSound")
    check("SV_EntTraceName (PROG_TO_EDICT (*sv_globals.self)));" in ts,
          "S does not say whose code played the sound")
    # Every inventory field the trace reads is a float or string field in some progs.
    names = re.search(r"enttrace_inv_names\[\] =\s*\{(.*?)\};", src, re.S)
    check(names and '"health"' in names.group(1) and '"rings"' in names.group(1),
          "the inventory list lost health or rings")
    check('ED_FindGlobal ("serverflags")' in src and "serverflags=" in src, "P no longer carries serverflags")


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


def events(fires=(), uses=(), sounds=(), inv=(), ents=(), prints=(), start=1.0, frames=200, dt=1 / 72):
    """A trace of events only.  Each list holds (time, ...) tuples."""
    out = ["# enttrace 2", "M\te1m1\t1234\t3"]
    for i in range(frames):
        t = start + i * dt
        out.append("T\t%.4f" % t)
        now = lambda lst: [x for x in lst if abs(x[0] - t) < dt / 2]  # noqa: E731
        out += ["F\t%.4f\t%s\t%s" % (t, k, h) for _, k, h in now(fires)]
        out += ["U\t%s\t%s" % x[1:] for x in now(uses)]
        out += ["S\t%s\t%d\t%s" % x[1:] for x in now(sounds)]
        out += ["C\t%s\t%s" % x[1:] for x in now(prints)]
        out += ["P" + "".join("\t%s=%g" % kv for kv in x[1].items()) for x in now(inv)]
        for x in now(ents):
            key, cls, o, solid, model, lo, hi = x[1:]
            out.append("E\t%s\t%s\t\t%g %g %g\t0 %g 0\t0 0 0\t%d\t0\t%s\t%g %g %g\t%g %g %g"
                       % ((key, cls) + o + (x[0] * 90 if key[0] == "@" else 0, solid, model) + lo + hi))
    return enttrace.parse("\n".join(out) + "\n")


def test_events():
    base = dict(fires=[(1.5, "*1", "use")], uses=[(1.5, "*1", "player"), (1.6, "*2", "*1")],
                sounds=[(1.5, "*1", 2, "quake:doors/hydro1.wav")])
    ref = events(**base)
    check(enttrace.diff(ref, ref) == [], "an event trace differs from itself")
    check(ref.used == {"*1": [(1.5, "player")], "*2": [(1.6, "*1")]} or
          [round(t, 2) for t, _ in ref.used["*2"]] == [1.6], "U lines read: %s" % ref.used)
    late = events(**{k: [(x[0] + 0.3,) + x[1:] for x in v] for k, v in base.items()}, start=1.3)
    check(enttrace.diff(ref, late) == [], "events 0.3 s later with their stimulus differ")
    spawned = events(**dict(base, uses=[(1.5, "*1", "player"), (1.6, "*2", "#77")]))
    ref_spawned = events(**dict(base, uses=[(1.5, "*1", "player"), (1.6, "*2", "#12")]))
    check(enttrace.diff(ref_spawned, spawned) == [], "a run-time entity's edict number is compared")
    d = enttrace.diff(ref, events(**dict(base, uses=[(1.5, "*1", "player")])))
    check([(x["key"], x["field"]) for x in d] == [("*2", "used")], "a missing use: %s" % d)
    d = enttrace.diff(ref, events(**dict(base, uses=[(1.5, "*1", "player"), (1.9, "*2", "*1")])))
    check([(x["key"], x["field"]) for x in d] == [("*2", "used")], "a use 0.3 s late: %s" % d)
    d = enttrace.diff(ref, events(**dict(base, sounds=[(1.5, "*1", 2, "doors/mtlslide.wav")])))
    check([(x["key"], x["field"]) for x in d] == [("*1", "sample")], "another sample: %s" % d)
    d = enttrace.diff(ref, events(**dict(base, sounds=[(1.5, "*1", 4, "quake:doors/hydro1.wav")])))
    check([(x["key"], x["field"]) for x in d] == [("*1", "sound")], "another channel: %s" % d)
    d = enttrace.diff(ref, events(**dict(base, sounds=[])))
    check(sorted(x["field"] for x in d) == ["sample", "sound"], "a missing sound: %s" % d)
    longer = events(**dict(base, sounds=base["sounds"] + [(4.5, "*1", 2, "quake:doors/hydro1.wav")]), frames=200 + 72 * 2)
    check(enttrace.diff(ref, longer) == [], "an event after the other run stopped tracing differs")
    check(enttrace.diff(longer, ref) == [], "an event after this run stopped tracing differs")
    quiet = events(**dict(base, sounds=[(1.5, "player", 3, "items/a.wav"), (1.5, "#9", 1, "b.wav")]))
    check([x["field"] for x in enttrace.diff(events(**dict(base, sounds=[])), quiet)] == [],
          "sounds of the player or a run-time entity are compared")


def test_prints():
    said = [(1.5, "*3", "You need the silver keycard"), (2.0, "*4", "This hall selects\\nEASY skill")]
    ref = events(fires=[(1.5, "*3", "touch")], prints=said)
    check(enttrace.diff(ref, ref) == [], "a print differs from itself")
    check(ref.prints["*4"][0][1] == "This hall selects\\nEASY skill", "C lines read: %s" % ref.prints)
    spaced = events(fires=[(1.5, "*3", "touch")],
                    prints=[(1.5, "*3", "You need the silver keycard "), (2.0, "*4", "This hall  selects \\nEASY skill")])
    check(enttrace.diff(ref, spaced) == [], "spacing at a line's ends or between words differs")
    d = enttrace.diff(ref, events(fires=[(1.5, "*3", "touch")], prints=said[1:]))
    check([(x["key"], x["field"]) for x in d] == [("*3", "print")], "a dropped message: %s" % d)
    d = enttrace.diff(ref, events(fires=[(1.5, "*3", "touch")],
                                  prints=[(1.5, "*3", "You need the silver key"), said[1]]))
    check([(x["key"], x["field"], x["test"]) for x in d] == [("*3", "print", "You need the silver key")],
          "another text: %s" % d)
    plan = crossover_trace.message_plan([
        {"classname": "worldspawn", "message": "The Slipgate Complex"},
        {"classname": "trigger_once", "model": "*1", "message": "hi"},
        {"classname": "trigger_once", "model": "*2"},
        {"classname": "trigger_teleport", "model": "*3", "message": "away"},
        {"classname": "func_door", "model": "*4", "spawnflags": "16"},
        {"classname": "func_door", "model": "*5", "message": "This door opens elsewhere"},
        {"classname": "func_door", "model": "*6"},
        {"classname": "trigger_secret", "model": "*7", "message": "A secret"},
        {"classname": "trigger_relay", "message": "relayed"}])
    check(plan == ([("*4", "touch"), ("*5", "touch")], [("*1", "touch"), ("*7", "touch")]), "message_plan: %s" % (plan,))


def test_linked():
    # *9 moves with its master *8, which a pickup's trigger uses; *9 has
    # no use of its own, and the pickup's clock slipped 0.2 s.
    def run(t):
        return events(fires=[(2.0, "*1", "use"), (t, "@7", "touch")],
                      uses=[(t, "*8", "@7")],
                      ents=[(1.1, "*9", "door", (0, 0, 0), 4, "*9", (0, 0, 0), (1, 1, 1)),
                            (t, "*9", "door", (0, 40, 0), 4, "*9", (0, 0, 0), (1, 1, 1))])
    check(enttrace.diff(run(3.0), run(3.2)) == [], "a linked door is not compared on its master's setter's clock")
    late = events(fires=[(2.0, "*1", "use"), (3.2, "@7", "touch")], uses=[(3.2, "*8", "@7")],
                  ents=[(1.1, "*9", "door", (0, 0, 0), 4, "*9", (0, 0, 0), (1, 1, 1)),
                        (3.7, "*9", "door", (0, 40, 0), 4, "*9", (0, 0, 0), (1, 1, 1))])
    check([(x["key"], x["field"]) for x in enttrace.diff(run(3.0), late)] == [("*9", "origin")],
          "a linked door moving late after its master is not caught")


def test_delayed():
    # *9 is used by a trigger's delay entity (#n, no clock) 10.5 s after
    # the stimulus; one run rounds the delay ticks earlier.
    def run(u, move):
        return events(fires=[(2.0, "*1", "use")], uses=[(u, "*9", "#285")], frames=1100,
                      ents=[(1.1, "*9", "door", (0, 0, 0), 4, "*9", (0, 0, 0), (1, 1, 1)),
                            (move, "*9", "door", (0, 0, -40), 4, "*9", (0, 0, 0), (1, 1, 1))])
    check(enttrace.diff(run(12.5, 12.6), run(12.5 - 3 / 72, 12.6 - 3 / 72)) == [],
          "a delayed use's rounding is reported")
    d = enttrace.diff(run(12.5, 12.6), run(12.8, 12.9))
    check(sorted(set(x["field"] for x in d if x["key"] == "*9")) == ["origin", "used"],
          "a delayed use 0.3 s late is not reported: %s" % d)


def test_fired_twice():
    # *98 is touched for its message, then used a second later; the runs'
    # frames drift by 5 ticks between the two fires, and it moves on the use.
    def run(touch, use):
        ents = [(1.1, "*98", "door", (0, 0, 0), 4, "*98", (0, 0, 0), (1, 1, 1))]
        ents += [(use + i / 72, "*98", "door", (0, 0, -i), 4, "*98", (0, 0, 0), (1, 1, 1)) for i in range(1, 60)]
        return events(fires=[(2.0, "*1", "use"), (touch, "*98", "touch"), (use, "*98", "use")], ents=ents,
                      frames=400)
    check(enttrace.diff(run(3.0, 4.0), run(3.0, 4.0 - 5 / 72)) == [],
          "a door set off twice is compared on its first fire's clock only")


def test_player_sounds():
    # *8 prints its message and beeps on the player; the player's own
    # sounds (no map entity's code) are not compared.
    def run(sample, chan=2):
        text = "# enttrace 2\nM\te1m1\t1234\t3\n"
        for i in range(200):
            t = 1.0 + i / 72
            text += "T\t%.4f\n" % t
            if i == 0:
                text += "F\t%.4f\t*8\ttouch\n" % t
            if i == 36:
                text += "S\tplayer\t%d\t%s\t*8\n" % (chan, sample)
                text += "S\tplayer\t4\tplayer/land.wav\tplayer\n"
        return enttrace.parse(text)
    ref = run("quake:misc/talk.wav")
    check([x[1:] for x in ref.psounds.get("*8", ())] == [(2, "quake:misc/talk.wav")] and list(ref.psounds) == ["*8"],
          "a beep is not the entity's psound: %s" % ref.psounds)
    check(enttrace.diff(ref, ref) == [], "a beep differs from itself")
    d = enttrace.diff(ref, run("misc/comm.wav"))
    check([(x["key"], x["field"]) for x in d] == [("*8", "psample")], "another beep's file: %s" % d)
    d = enttrace.diff(ref, run("quake:misc/talk.wav", 4))
    check([(x["key"], x["field"]) for x in d] == [("*8", "psound")], "another beep's channel: %s" % d)


def test_pickups():
    def run(gain, loss=None, rot=False):
        inv = [(1.1, {"health": 1, "items": 4096})]
        if gain is not None:
            inv.append((2.2, gain))
        if rot:
            inv.append((2.4, {"health": 99}))
        return events(fires=[(2.0, "@7", "touch")], inv=inv)
    quake = run({"health": 26})
    picks = enttrace.pickups(quake)
    check(picks.get("@7", (0, ""))[1] == "health+25", "a 25 health box: %s" % picks)
    mega = enttrace.pickups(run({"health": 101, "items": 4096 | 65536}, rot=True))
    check(mega["@7"][1] == "health+100 items|65536", "megahealth with its rot and new item bit: %s" % mega)
    check(enttrace.pickups(run(None))["@7"][1] == "", "no change gives nothing")
    rune = enttrace.pickups(run({"serverflags": 1}))
    check(rune["@7"][1] == "serverflags|1", "a Quake rune's serverflags bit: %s" % rune)
    check(enttrace.diff(quake, quake) == [], "a pickup differs from itself")
    d = enttrace.diff(quake, run(None))
    check([(x["field"], x["ref"], x["test"]) for x in d] == [("gives", "health+25", "nothing")],
          "a pickup that gives nothing: %s" % d)
    check(enttrace.diff(quake, run({"health": 11})) == [], "a health box giving 10, not 25, differs")
    check(enttrace.diff(quake, run({"cnt_sh_boost": 1})) == [],
          "a pickup mapped to another item that still gives something differs")
    late = events(fires=[(2.0, "*1", "use"), (2.6, "@7", "touch")],
                  inv=[(1.1, {"health": 1}), (2.7, {"health": 26})])
    early = events(fires=[(2.0, "*1", "use"), (2.4, "@7", "touch")],
                   inv=[(1.1, {"health": 1}), (2.5, {"health": 26})])
    check(enttrace.diff(early, late) == [], "a pickup is not compared on its own touch's clock")
    keyed = lambda t: events(fires=[(2.0, "*1", "use"), (t, "@7", "touch")],  # noqa: E731
                             uses=[(t, "*9", "@7")], inv=[(1.1, {"health": 1}), (t + 0.1, {"items": 8})])
    chain = lambda t: events(fires=[(2.0, "*1", "use"), (t, "@7", "touch")],  # noqa: E731
                             uses=[(t, "*8", "@7"), (t, "*9", "*8")], inv=[(1.1, {"health": 1})])
    check(enttrace.diff(chain(2.4), chain(2.6)) == [],
          "a door a trigger opens, which a pickup set off, is not compared on the pickup's clock")
    # One door, set off twice: by the first stimulus, then through a
    # pickup's trigger, whose clock has slipped 0.2 s against it.
    two = lambda t, lat=0.0: events(  # noqa: E731
        fires=[(2.0, "*1", "use"), (t, "@7", "touch")],
        uses=[(2.0, "*9", "*1"), (t, "*8", "@7"), (t + lat, "*9", "*8")],
        ents=[(2.0, "*9", "door", (0, 0, 0), 4, "*9", (0, 0, 0), (1, 1, 1)),
              (2.5, "*9", "door", (0, 50, 0), 4, "*9", (0, 0, 0), (1, 1, 1)),
              (t + lat, "*9", "door", (0, 0, 0), 4, "*9", (0, 0, 0), (1, 1, 1))])
    check(enttrace.diff(two(3.0), two(3.2)) == [], "a door set off two ways is not compared on each one's clock")
    d = enttrace.diff(two(3.0), two(3.2, lat=0.5))
    check(("*9", "origin") in [(x["key"], x["field"]) for x in d] and ("*9", "used") in [(x["key"], x["field"]) for x in d],
          "a door set off two ways, late the second time, is not caught: %s" % d)
    check(enttrace.diff(keyed(2.4), keyed(2.6)) == [],
          "a door a pickup opens is not compared on the pickup's clock")
    d = enttrace.diff(keyed(2.4), events(fires=[(2.0, "*1", "use"), (2.6, "@7", "touch")],
                                         uses=[(2.9, "*9", "@7")], inv=[(1.1, {"health": 1}), (2.7, {"items": 8})]))
    check([(x["key"], x["field"]) for x in d] == [("*9", "used")], "a door opened late after its pickup: %s" % d)


def test_point_entities():
    lo, hi = (-8, -8, 0), (8, 8, 16)
    ref = events(ents=[(1.2, "@4", "item_shells", (0, 0, 0), 1, "a.mdl", lo, hi)])
    # Hexen II floats it 24 up, spun; its feet are where Quake's are.
    test = events(ents=[(1.2, "@4", "item_mana_blue", (0, 0, 24), 1, "b.mdl", lo, hi)])
    check(enttrace.diff(ref, test) == [], "an item standing in the same place differs")
    moved = events(ents=[(1.2, "@4", "item_mana_blue", (0, 0, 0), 1, "b.mdl", (40, -8, 0), (56, 8, 16))])
    d = enttrace.diff(ref, moved)
    check([(x["key"], x["field"]) for x in d] == [("@4", "foot")], "an item standing elsewhere: %s" % d)
    gone = events(ents=[(1.2, "@4", "item_mana_blue", (0, 0, 0), 0, "", lo, hi)])
    d = enttrace.diff(ref, gone)
    check([(x["key"], x["field"]) for x in d] == [("@4", "present")],
          "an item that never appears: %s" % d)
    taken = events(ents=[(1.2, "@4", "item_sigil", (0, 0, 0), 1, "a.mdl", lo, hi),
                         (1.5, "@4", "", (0, 0, 0), 0, "", lo, hi)])
    check(taken.ents["@4"]["classname"] == "item_sigil", "a classname blanked at pickup replaces the spawn's")
    check(enttrace._entity_match("@4", {"key": "@4"}) and not enttrace._entity_match("@4", {"key": "@44"}),
          "allowlist @i matches one entity")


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
    items = crossover_trace.item_plan([{"classname": "worldspawn"}, {"classname": "item_shells"},
                                       {"classname": "func_door", "model": "*1"},
                                       {"classname": "weapon_nailgun"}, {"classname": "light"}])
    check(items == [("@1", "touch"), ("@3", "touch")], "item_plan: %s" % items)
    cfg = crossover_trace.script(got, items, 3, [("*29", "touch")], [("*30", "touch")])
    lines = cfg.splitlines()
    check(cfg.index("setpos") < cfg.index("sv_entfire *1 touch"), "the player leaves the world before the stimulus")
    check(cfg.index("sv_entfire *15 die") < cfg.index("sv_entfire @1 touch"), "items go after the movers")
    a, b = lines.index("sv_entfire @1 touch"), lines.index("sv_entfire @3 touch")
    check(lines[a - 2:a] == ["sv_entempty", "wait"], "the player is not emptied a frame before each pickup")
    check(lines[a + 1:b].count("w36") == 1, "pickups are not half a second apart")
    d = lines.index("sv_entfire *29 touch")
    check(lines.index("setpos 0 0 16000") < d < lines.index("sv_entfire *1 touch") and
          lines[d - 2:d] == ["sv_entempty", "wait"], "doors are not touched before the movers, each after emptying")
    m = lines.index("sv_entfire *30 touch")
    check(m > b and lines[m - 2:m] == ["sv_entempty", "wait"], "messages are not touched last, each after emptying")
    check(cfg.rstrip().endswith("quit") and 'sv_enttrace ""' in cfg, "the run closes the trace and quits")
    check("sv_enttrace trace" not in cfg, "the cfg starts the trace: it belongs on the command line, before the map")


def main():
    for t in (test_format, test_diff, test_events, test_prints, test_linked, test_delayed, test_fired_twice, test_player_sounds, test_pickups, test_point_entities,
              test_allowlist, test_fire_plan):
        t()
    if FAILS:
        print("\n".join("FAIL: " + f for f in FAILS))
        return 1
    print("ok: crossover trace format, diff, events, prints, pickups, allowlist and fire plan")
    return 0


if __name__ == "__main__":
    sys.exit(main())
