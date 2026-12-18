# Crossover parity harness

The crossover modes run Quake's maps through Hexen II code: `quake-cross`
(-quakecross, #998) and `quake-maps` (-quakemaps with Hexen II gamecode,
#1175).  `quake-pure` (-quakeprogs, #997) runs the same map under Quake's
own progs, so it is the reference for everything the map owns.  This tool
runs a map in each mode, sets things off the same way, and reports every
map entity that behaves differently from pure Quake.

Issue #1195 tracks the whole harness.  What exists:

- **Stage 1, movers and events**: doors, secret doors, plats, buttons and
  trains, plus any trigger that keeps its brush model: where each is, and
  what it does (the `use` calls that reach it, the sounds it starts, its
  removal).  It found #1193 (Quake doors that glided and overshot).
- **Stage 2, items**: every item and weapon is keyed by its place in the
  map, and the harness checks it spawns, stands where Quake's does, and
  gives the player something when picked up; `pickups.tsv` lists what
  each gives in every mode, to read against the mapping tables.

It needs your Quake `pak0.pak`, so it runs locally, never in CI.  CI runs
`tools/test_crossover_trace.py` (the trace format, diff engine, allowlist
fire plan and pickups, on synthetic traces) and
`tools/test_quake_movers.py` (the mover spawnflag table).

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

That one command runs every map in the PAK under `pure`, `cross` and
`maps`, at skill 0 and at skill 2, writes `skill<k>/<map>-<mode>.trace`,
`report.json` and `pickups.tsv` to `--outdir`, prints a table per skill,
map and mode, and exits 1 if anything differs that the allowlist does not
explain.  A shareware sweep (start, e1m1..e1m8, both skills) takes about
an hour with `--jobs 2` (two engines at a time; more starves a shared GPU).
`--maps e1m1,e1m3`, `--modes cross` and `--skills 1` narrow it.  `--reuse`
diffs the traces already in `--outdir` without running anything, for
working on the allowlist.  `--progs` is the Hexen II progs.dat for the two
crossover modes; without it the basedir's is used.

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
   stages 1 and 2 leave them out.
2. Starts the engine offscreen with `+sv_enttrace trace.txt` before
   `+map`, so the trace sees every entity spawn, and puts the player out
   of the world with `noclip` and `setpos`.
3. After two seconds, sets off every mover the way the map would, with
   `sv_entfire` (`fire_plan` in `crossover_trace.py`): a button is touched
   (a shootable one is touched, which must do nothing, then killed), a
   door opens through its trigger field, a key door through its use, a
   shootable door through `th_die`, a secret door through its use, a plat
   through its inside trigger, anything a trigger aims at through its use.  Movers that another mover aims at are left to
   it, so a button opens its door.  Trains with no name start themselves.
4. Then picks up every item and weapon (`item_plan`), one every half
   second, by touching it with `sv_entfire @i touch`.  A frame before
   each, `sv_entempty` takes the player down to 1 health and nothing else
   (no ammo, mana, armor, items or artifacts), since a pickup gives only
   what the player lacks.
5. Traces at least `--seconds` (30) after the movers, then quits.

Single-player rules only: deathmatch respawn is not run, since cheats
(`noclip`, `give`) are off in deathmatch.

## The trace

`sv_enttrace <file>` (engine/h2shared/pr_edict.c, `SV_EntTrace`) writes
`<userdir>/<file>`, one record per line, tab separated:

| record | fields | meaning |
|---|---|---|
| `# enttrace 2` | | header, format version |
| `M` | map, progs CRC, Quake mode | a map started |
| `T` | sv.time | a server frame ran |
| `F` | sv.time, entity, how | `sv_entfire` set an entity off |
| `E` | key, classname, targetname, origin, angles, velocity, solid, movetype, model, absmin, absmax | a map entity changed this frame |
| `R` | key | a map entity went away |
| `U` | key, other | the entity's `use` ran; `other` is what set it off |
| `S` | key, channel, sample | the entity started a sound (`quake:` names are Quake's files, #1208) |
| `P` | `field=value` ... | the player's inventory changed (only the fields that did), and the `serverflags` global, which holds Quake's runes |

Keys name an entity by the map, so they are the same under every progs;
edict numbers are not.  `*n` is the entity with brush model `*n`; `@i` is
the i-th entity in the entity lump (`@0` is worldspawn), for a point
entity, which has no brush model.  The key is given at spawn, so the trace
has to be on when the map loads.  In `U` and `S`, `player` is the player,
`world` the world, and `#n` an entity the gamecode spawned at run time
(edict n); those have no name in the map and are not compared.

An `E` holds until the next `E` or `R` for the same entity; `U`, `S` and
`P` happen at the time of the `T` before them.  An entity with no model
and not solid (Quake's `func_episodegate` on a fresh game never calls
`setmodel`; a picked-up item) counts as absent.  Only changes are
written, so a still door costs one line.  `U` comes from the VM's call
(`OP_CALL`, when the function called is `self.use`), `S` from `PF_sound`,
`R` from `ED_Free`, all in Hexen II's server only (not HexenWorld).

`sv_entfire <*n|@i|edict> <use|touch|trigger|die>` runs the entity's use,
touch or `th_die` function, or the touch of the trigger it spawned (a
door's field, a plat's inside trigger), with the player as `other` and
`activator`.  It works for
any progs, which is what lets the same stimulus go to all three modes.

`sv_entempty` empties the player's inventory to 1 health, whichever
game's fields the progs has (not in deathmatch).

## Reading a diff

```
== cross e1m1: 2 difference(s)
class  entity  field   t     quake        this mode   frames  max
door   *1      origin  0.01  0 -5.56 0    0 -26.67 0  367     127.72
door   *8      origin  0.12  0 -231.67 0  0 -140 0    360     1632.3
```

- **t**: seconds after the first `sv_entfire` when the field first differed.
  Each entity is lined up on whichever clock fits it: its own `sv_entfire`
  (an item picked up in turn), that of whatever set it off through a
  chain of uses (the door a key's trigger opens), the first one (a door a
  button opens) or the map's (a train that starts itself at load); an
  entity set off more than one way is matched move by move on any of
  them.  The runs take different
  times to load and the cfg counts frames, not ticks, so the clocks drift
  apart between runs.  `--format json` says which clock each row used.
- **quake / this mode**: the field's value in each run at that moment.
- **frames**: how many frames it stayed different.  A handful is a timing
  difference; hundreds is a mover in the wrong place.
- **max**: the largest distance (units, or degrees for angles).

Positions match within 1 unit, and a frame matches if the other run has
the same value within one tick (1/72 s) of it: Quake and Hexen II think on
the same server tick but can finish a move a tick apart.  Events match in
order, each within 0.1 s.

| field | what is compared |
|---|---|
| `present` | in the world (alive, and a model or solid) |
| `origin`, `angles` | a brush entity's position and rotation |
| `foot` | where a point entity stands: the middle of the bottom of its box, while solid.  Its origin and angles are each game's own (Hexen II floats and spins its items) |
| `solid` | the solid type |
| `used` | the `use` calls that reach it, and from what |
| `sound` | when it starts a sound, on which channel |
| `sample` | which sound file |
| `gives` | for a pickup: that it gives something, and the same health when both give health.  What else it gives is the mapping tables' business (#1174, #1175), listed in `pickups.tsv` |

`--fields` picks the fields compared (default: all of the above);
`velocity` and `movetype` can be added.

## The allowlist

`allowlist.tsv` lists the differences that are deliberate.  One per line,
five tab-separated columns:

```
mode	map	entity	field	reason
maps	e1m7	*10	origin	why it is deliberate, and the decision it comes from (#NNNN)
```

`mode` is `cross`, `maps` or `*`.  `map` and `field` are shell patterns.
`entity` is `*n` or `@i` for one entity (exactly: `*1` is not `*21`, so
give the map too) or a pattern on pure Quake's classname such as
`trigger_*`.  The reason is required and must name the issue or maintainer
decision behind it (`#n`); CI rejects an entry without one.  A difference
that matches an entry is counted, not reported.  Anything not on the list
is a bug: fix it, or file it and, if the maintainer decides it stays, add
it here.  Chthon's electrodes are not on it on purpose: the maintainer
decided they follow Quake (#1195), which is stage 3's work.

## Known differences

What the shareware sweep (skills 0 and 2) still reports, none of it on
the allowlist, because none of it is decided:

- **Chthon's electrodes, e1m7 `*10` and `*11`**, skill 0: under Quake's
  progs, `event_lightning` sends them back up a second after the bolt;
  Hexen II's stand-in (`trap_lightning` in quake-maps, nothing in
  quake-cross, which has no `event_lightning`) leaves them for the door's
  `wait` of 20 seconds.  The maintainer decided they follow Quake; that
  is the boss event, stage 3.  `event_lightning`'s own use and sound rows
  are the same thing.
- **A key door's unlock sound**: Quake's `door_fire` plays the key sound
  (`doors/meduse.wav`, `runeuse.wav`) from the master door when a key door
  opens; Hexen II's door does not.
- **A train's stop sound**: Quake's `train_wait` plays `noise` (the stop
  sound, `plats/train2.wav`) at a corner whose `wait` is -1; Hexen II's
  stops there in silence.
- **A fired trigger stays**: Quake removes a `trigger_once` (and a fired
  `trigger_onlyregistered`) once it has fired.  Hexen II's `multi_trigger`
  keeps it, with no touch, think or use ("may be checked later"), so it is
  still a solid trigger nothing can set off.
- **The start map's skill and registered-only triggers in quake-cross**:
  Hexen II has no spawn function for either (both are commented out in
  `triggers.hc`), and the crossover image does not expose Quake's, so they
  are dropped.  Quake's would run, but read `.message` as a Quake string,
  where Hexen II's field is a `strings.txt` index.
- **Clock slips**: e1m6 `*20`, a door linked to `*7`, moves with it but
  gets no `use` of its own, so the trace cannot tell which setter's clock
  it runs on, and a two-tick slip between the runs shows (skill 2).  e1m3
  `*9` in quake-maps lands a tick off (1.4 units) on its second move.

## Stages still to build (#1195)

- **Stage 3, monsters and boss events**: aggregate comparison (who dies,
  damage, counts), and Chthon's electrodes.
- **Light styles**: a targeted light is compared only by its `use`, which
  Hexen II does not have (allowlisted); the style change it makes is not
  traced.
- **Deathmatch respawn**: pickups are compared under single-player rules
  only; the harness's cheats (`noclip`, `sv_entempty`) are off in
  deathmatch.
