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
- **Stage 3, monsters** (`--monsters`): the map with its monsters, every
  one hit by the same damage rounds, compared by aggregates: which spawn,
  their size and health, which die and after how many rounds, the damage
  they take and deal, which teleport in, and the map's kill, secret and
  item counts.  See "Stage 3: monsters" below.

It needs your Quake `pak0.pak`, so it runs locally, never in CI.  CI runs
`tools/test_crossover_trace.py` (the trace format, diff engine, allowlist,
fire plan, pickups and monster aggregates, on synthetic traces) and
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
   `+map`, so the trace sees every entity spawn, and a second later puts
   the player out of the world with `god`, `notarget`, `noclip` and
   `setpos`.  Not sooner: the cfg runs as the client connects, and a
   cheat that reaches the server before the client's `spawn` is undone
   by `PutClientInServer` (until stage 3, none of them ever took).
3. After two seconds, sets off every mover the way the map would, with
   `sv_entfire` (`fire_plan` in `crossover_trace.py`): a button is touched
   (a shootable one is touched, which must do nothing, then killed), a
   door opens through its trigger field, a key door through its use, a
   shootable door through `th_die`, a secret door through its use, a plat
   through its inside trigger, anything a trigger aims at through its use.  Movers that another mover aims at are left to
   it, so a button opens its door.  Trains with no name start themselves.
   Before the movers, every door with a message or a key is touched
   (`message_plan`), half a second apart, each a frame after
   `sv_entempty`, so a key door finds no key and names it: a door says
   its message only until it opens.
4. Then picks up every item and weapon (`item_plan`), one every half
   second, by touching it with `sv_entfire @i touch`.  A frame before
   each, `sv_entempty` takes the player down to 1 health and nothing else
   (no ammo, mana, armor, items or artifacts), since a pickup gives only
   what the player lacks.
5. Then touches every trigger with a message (`trigger_once`,
   `trigger_multiple`, `trigger_secret`, `trigger_onlyregistered`) the
   same way.  Teleporters, level changes and hurt or push triggers are
   left to the chains that fire them.
6. Traces at least `--seconds` (30) after the movers, then quits.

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
| `S` | key, channel, sample, by | the entity started a sound, as `SV_StartSound` sent it: one it drops (not precached, no room) is not written (#1247).  `quake:` names are Quake's files, #1208.  `by` is `self`, whose code played it (#1255) |
| `C` | key, text | the entity centerprinted text to the player (`PF_centerprint`); a line break, Quake's newline or Hexen II's `@`, is written `\n` |
| `P` | `field=value` ... | the player's inventory changed (only the fields that did), and the `serverflags` global, which holds Quake's runes |
| `H` | key, health | a map monster's health (a `monster_*` or `FL_MONSTER` map entity), first as it spawns, then when it changes |
| `G` | monsters, killed, secrets, found | the gamecode's `total_monsters`, `killed_monsters`, `total_secrets` and `found_secrets`, when one changes |
| `D` | target, attacker, amount | the gamecode's `T_Damage` was called (from the VM's `OP_CALL`, or `sv_entfire ... damage`): the damage asked for, before armour, god mode or a monster's own rules |

Keys name an entity by the map, so they are the same under every progs;
edict numbers are not.  `*n` is the entity with brush model `*n`; `@i` is
the i-th entity in the entity lump (`@0` is worldspawn), for a point
entity, which has no brush model.  The key is given at spawn, so the trace
has to be on when the map loads.  In `U`, `S` and `C`, `player` is the player,
`world` the world, and `#n` an entity the gamecode spawned at run time
(edict n); those have no name in the map and are not compared.

An `E` holds until the next `E` or `R` for the same entity; `U`, `S`, `C`
and `P` happen at the time of the `T` before them.  An entity with no model
and not solid (Quake's `func_episodegate` on a fresh game never calls
`setmodel`; a picked-up item) counts as absent.  Only changes are
written, so a still door costs one line.  `U` comes from the VM's call
(`OP_CALL`, when the function called is `self.use`), `S` from `PF_sound` (through `SV_EntTraceStartSound`),
`C` from `PF_centerprint` (keyed by `self`), `R` from `ED_Free`, all in Hexen II's server only (not HexenWorld).

`sv_entfire <*n|@i|edict> <use|touch|trigger|die>` runs the entity's use,
touch or `th_die` function, or the touch of the trigger it spawned (a
door's field, a plat's inside trigger), with the player as `other` and
`activator`.  `sv_entfire <entity> damage <n>` calls the gamecode's own
`T_Damage` on it for `n`, from the world (so neither game's class,
weapon or powerup scales it), and does nothing to one already dead.  It works for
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
| `psound`, `psample` | a sound the entity's code played on the player (a message's beep, a pickup's sound): when, on which channel, and which file (#1255).  The player's own sounds are not compared |
| `print` | what it centerprints, and when.  Spaces at a line's ends, and runs of them, are not compared |
| `gives` | for a pickup: that it gives something, and the same health when both give health.  What else it gives is the mapping tables' business (#1174, #1175), listed in `pickups.tsv` |

`--fields` picks the fields compared (default: all of the above);
`velocity` and `movetype` can be added.

## The allowlist

`allowlist.tsv` lists the differences that are deliberate, for every
stage.  One per line, five tab-separated columns:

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
it here.

## Stage 3: monsters

```sh
tools/crossover_trace/crossover_trace.py sweep --monsters \
    --engine /tmp/hw/bin/hexenwail --pak ~/quake/id1/pak0.pak \
    --basedir ~/hexen2 --progs /tmp/hwgc/share/hexenwail/data1/progs.dat \
    --outdir /tmp/xmonsters
```

Same maps, modes and skills as the stage 1 and 2 sweep, about 45 minutes
with `--jobs 2`.  It writes `skill<k>/<map>-<mode>.monsters`,
`monsters.json` and `aggregates.tsv` (each monster's class, health,
hits, killed, damage and dealt in every mode, and each map's counts, to
read the stand-ins against the #1175 table), and exits 1 on any difference the
allowlist does not explain.  `run --monsters` and `diff --monsters` do one.

A monster's AI is random (where it walks, when it attacks, a pain
animation's length), so frames cannot be compared.  The run takes the
AI out of what it can: the player is out of the world, with `god` and
`notarget`, so no monster finds them, and every monster takes the same
damage from the world.  `monster_script` in `crossover_trace.py`:

1. The stage 1 and 2 plan, with the monsters in the map.
2. `release_plan`: every trigger that sets off a targeted
   `trigger_teleport` (directly or through a `trigger_relay`) is
   touched, so the monsters in closets teleport in.
3. `secret_plan`: every `trigger_secret` is touched, as the message
   triggers are, so `found` counts them.
4. `lightning_plan`, on a map with an `event_lightning` (e1m7): three
   times, the electrodes down and the button pressed, so Chthon, woken
   by the sigil the item plan picked up, takes the bolts that kill him.
5. `DAMAGE_ROUNDS`: every monster, half a second apart, gets
   `sv_entfire @i damage 25` four times, then `damage 100` six times.
   The small rounds sort them by health, and the large ones kill the rest.
   Then `FINISH_ROUNDS`: `damage 100` once a second for 12 seconds, to
   outlast a monster that cannot be hurt for a while (Hexen II's
   werepanther may roar for about five seconds below 100 health with
   `takedamage` off, healing).  A dead monster is never hit again.

Then each monster is reduced to aggregates (`aggregates` in
enttrace.py), compared with pure Quake's (`diff_aggregates`):

| field | what is compared |
|---|---|
| `spawned` | it is there once the map loads.  A monster only one run has gets this row alone |
| `size` | its box, `absmax - absmin`, as it spawned |
| `health` | its health as it spawned (Quake's Chthon has 0 until he wakes) |
| `killed` | `Killed` ran on it, or its health fell to 0 or below after being above it |
| `hits` | how many damage rounds it took to fall: its toughness, under the same blows |
| `damage` | the health it lost until it died, the killing blow counted down to 0.  Overkill is not counted: Quake's `Killed` sets the health to -99, and Hexen II gives a corpse or head health again |
| `teleported` | it moved more than 100 units at once while alive, or in the frame it died (a closet that opens as the rounds kill what is in it).  Not after: a corpse rides a teleporter, a gib flies |
| `dealt` | the damage it asked `T_Damage` to do to the player |

The map gets `monsters`, `kills`, `secrets` and `found` (the gamecode's
own counts, at the end), `items` (how many of pure Quake's items and
weapons are gone by the end), `taken` (all the monsters' `damage`) and
`dealt_total` (all their `dealt`).

What the AI decides is compared loosely: `dealt`, `taken` and
`dealt_total` match within 30 points or half the larger.  So does a
monster's `damage` once anything but the rounds hurt it first, in either
run (a train that crushes a soldier that walked a little further this
time, a grenade that catches a neighbour); its `hits` are not compared
then.  Everything else must match exactly.  A difference reads the same
as in stages 1 and 2, with the class and the two values; `t`, `frames`
and `max` mean nothing here.

To allowlist a difference, write the same five columns, with a stage 3
field: `maps	*	monster_ogre	health	why (#n)`.  A map total's entity
is `(map)`.

## Known differences

The shareware sweeps (skills 0 and 2), stages 1 and 2 and stage 3,
report none outside the allowlist.

Stage 3: in quake-cross every monster matches pure Quake's, and every
map's counts do.  In quake-maps every monster spawns where Quake's does,
falls to the damage rounds, and counts as a kill, and every secret and
item is found as in Quake; the stand-ins' own size, health and
toughness are the #1175 table's (allowlisted).  The monster total must
match even on maps where fire imps replace scrags (#1283).  Chthon
dies to the bolts in all three modes.

Fixed, and gone from the sweep: a key door's unlock sound (#1228), a
train's stop sound at a `wait -1` corner (#1229), a fired once-trigger
that stayed (#1230), and quake-cross's start map skill and
registered-only triggers (#1231).  Quake's message text in quake-cross,
with its line breaks as Hexen II's `@` in both modes, a key door's "You need the silver keycard" by the world's look, and its
try sound, in both modes (#1239).  The key sounds, and the start map's
registered-only beep, are Quake's files in quake-maps too, which mounts
them alone of the PAK's sounds (the beep is the player's, so the trace
does not compare it), and the
sigil centerprints Quake's "You got the rune!" (#1247).  A fixture's
message beeps Quake's `misc/talk.wav` on Quake's channel, the
unregistered gate beeps once, and a counter's "Sequence completed!" is
silent, as in Quake (#1255).  Chthon's electrodes (e1m7 `*10`, `*11`
and `event_lightning`) are Quake's in both modes: the bolt fires only
with the electrodes level, lasts a second and sends them back up, and
Chthon takes one bolt at skill 0 and three above, and nothing else
(#1195).  The engine plays Quake's part where
Hexen II's code differs (`ED_QuakeFixtureCall` in pr_edict.c, pinned by
`tools/test_quake_fixtures.py`).

A door linked to another (e1m6 `*20`, to `*7`) moves with its master
and gets no `use` of its own.  It is compared on the clock of whatever
was used as it began to move, and of what set that off (`_partners` in
enttrace.py), as an entity that is used is on its user's.  An entity
the plan sets off more than once (a door touched for its message, then
used) has a clock for each time, matched in order.

## Still to build

- **Light styles**: a targeted light is compared only by its `use`, which
  Hexen II does not have (allowlisted); the style change it makes is not
  traced.
- **Deathmatch respawn**: pickups are compared under single-player rules
  only; the harness's cheats (`noclip`, `sv_entempty`) are off in
  deathmatch.
