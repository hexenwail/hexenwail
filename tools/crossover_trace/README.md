# Crossover parity harness

The crossover modes run Quake's maps through Hexen II code: `quake-cross`
(-quakecross, #998) and `quake-maps` (-quakemaps with Hexen II gamecode,
#1175).  `quake-pure` (-quakeprogs, #997) runs the same map under Quake's
own progs, so it is the reference for everything the map owns.  This tool
runs a map in each mode, sets things off the same way, and reports every
brush entity that behaves differently from pure Quake.

Issue #1195 tracks the whole harness.  What exists is **stage 1, movers**:
doors, secret doors, plats, buttons and trains, plus any trigger that keeps
its brush model.  It found #1193 (Quake doors that glided and overshot).

It needs your Quake `pak0.pak`, so it runs locally, never in CI.  CI runs
`tools/test_crossover_trace.py` (the trace format, diff engine, allowlist
and fire plan, on synthetic traces) and `tools/test_quake_movers.py` (the
mover spawnflag table).

## Running it

```sh
nix build .#default -o /tmp/hw            # any engine with sv_enttrace
nix build .#gamecode -o /tmp/hwgc         # optional: the progs to test

tools/crossover_trace/crossover_trace.py sweep \
    --engine /tmp/hw/bin/hexenwail \
    --pak ~/quake/id1/pak0.pak \
    --basedir ~/hexen2 \
    --progs /tmp/hwgc/share/hexenwail/data1/progs.dat \
    --outdir /tmp/xtrace
```

That runs every map in the PAK under `pure`, `cross` and `maps`, writes
`<map>-<mode>.trace` and `report.json` to `--outdir`, prints a table per
map and mode, and exits 1 if anything differs that the allowlist does not
explain.  A shareware sweep (start, e1m1..e1m8) takes about 25 minutes.
`--maps e1m1,e1m3` and `--modes cross` narrow it.  `--progs` is the Hexen II
progs.dat for the two crossover modes; without it the basedir's is used.

One run, and one comparison:

```sh
crossover_trace.py run  --map e1m1 --mode pure  -o pure.trace  --engine ... --pak ... --basedir ...
crossover_trace.py run  --map e1m1 --mode cross -o cross.trace --engine ... --pak ... --basedir ...
crossover_trace.py diff pure.trace cross.trace --mode cross
```

`--format json` gives the machine-readable report instead of the table.

## What a run does

1. Writes the map's entities, minus monsters, as `maps/<map>.ent` in a
   fresh userdir.  Monsters open doors and ride plats when they like, so
   stage 1 leaves them out.
2. Starts the engine offscreen, puts the player out of the world with
   `noclip` and `setpos`, and turns the trace on with `sv_enttrace`.
3. After a second, sets off every mover the way the map would, with
   `sv_entfire` (`fire_plan` in `crossover_trace.py`): a button is touched
   (a shootable one is touched, which must do nothing, then killed), a
   door opens through its trigger field, a key door through its use, a
   shootable door through `th_die`, a secret door through its use, a plat
   through its inside trigger, anything a trigger aims at through its use.  Movers that another mover aims at are left to
   it, so a button opens its door.  Trains with no name start themselves.
4. Traces `--seconds` (30) more, then quits.

## The trace

`sv_enttrace <file>` (engine/h2shared/pr_edict.c, `SV_EntTrace`) writes
`<userdir>/<file>`, one record per line, tab separated:

| record | fields | meaning |
|---|---|---|
| `# enttrace 1` | | header, format version |
| `M` | map, progs CRC, Quake mode | a map started |
| `T` | sv.time | a server frame ran |
| `F` | sv.time, entity, how | `sv_entfire` set an entity off |
| `E` | `*n`, classname, targetname, origin, angles, velocity, solid, movetype | brush entity `*n` changed this frame |
| `R` | `*n` | brush entity `*n` went away |

An `E` holds until the next `E` or `R` for the same entity.  Entities are
keyed by brush model, `*n`, which names the same entity under every progs;
edict numbers do not.  A brush entity with no model index (Quake's
`func_episodegate` on a fresh game never calls `setmodel`) counts as gone.
Only changes are written, so a still door costs one line.

`sv_entfire <*n|edict> <use|touch|trigger|die>` runs the entity's use,
touch or `th_die` function, or the touch of the trigger it spawned (a
door's field, a plat's inside trigger), with the player as `other` and
`activator`.  It works for
any progs, which is what lets the same stimulus go to all three modes.

## Reading a diff

```
== cross e1m1: 2 difference(s)
class  entity  field   t     quake        this mode   frames  max
door   *1      origin  0.01  0 -5.56 0    0 -26.67 0  367     127.72
door   *8      origin  0.12  0 -231.67 0  0 -140 0    360     1632.3
```

- **t**: seconds after the first `sv_entfire` when the field first differed.
  Each entity is lined up on whichever clock fits it: the stimulus (a door
  a button opens) or the map's (a train that starts itself at load).  The
  runs take different times to load, so the two clocks disagree between
  them.  `--format json` says which clock each row used.
- **quake / this mode**: the field's value in each run at that moment.
- **frames**: how many frames it stayed different.  A handful is a timing
  difference; hundreds is a mover in the wrong place.
- **max**: the largest distance (units, or degrees for angles).

Positions match within 1 unit, and a frame matches if the other run has
the same value within one tick (1/72 s) of it: Quake and Hexen II think on
the same server tick but can finish a move a tick apart.  `--fields` picks
the fields compared; the default is `present,origin,angles,solid`, and
`velocity,movetype` can be added.

## The allowlist

`allowlist.tsv` lists the differences that are deliberate.  One per line,
five tab-separated columns:

```
mode	map	entity	field	reason
maps	e1m7	*10	origin	why it is deliberate, and the decision it comes from (#NNNN)
```

`mode` is `cross`, `maps` or `*`.  `map` and `field` are shell patterns.
`entity` is `*n` for one brush entity (exactly: `*1` is not `*21`, so
give the map too) or a classname pattern such as `trigger_*`.  The reason is required and must name the issue or maintainer
decision behind it (`#n`); CI rejects an entry without one.  A difference
that matches an entry is counted, not reported.  The list is empty: every
difference stage 1 found on the shareware maps was fixed, except the one
under "Known differences".  Anything else is a bug:
fix it, or file it and, if the maintainer decides it stays, add it here.

## Known differences

- **e1m7, skill 1, `*10` and `*11`** (Chthon's electrodes): under Quake's
  progs, its `event_lightning` sends the electrodes back up a second after
  the bolt; Hexen II's stand-in (`trap_lightning` in quake-maps, nothing
  in quake-cross, which has no `event_lightning`) leaves them for the
  door's `wait` of 20 seconds.  Not a mover translation: the boss event,
  stage 3.  At skill 2 the two runs match; why is not yet known.

## Stages still to build (#1195)

- **Events**: trigger firings, `use` chains, sounds, removals are not
  traced yet; only brush entities' state is.
- **Stage 2, items**: point entities have no brush model to key them by,
  so they need a key (classname plus spawn origin) first.
- **Stage 3, monsters**: aggregate comparison (who dies, damage, counts).
- **Stage 4, the episode sweep** at skill 0 and 2 in all three modes.
