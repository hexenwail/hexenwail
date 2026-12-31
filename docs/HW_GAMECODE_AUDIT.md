# HexenWorld and Siege gamecode audit (#167)

`gamecode/hc/hw` and `gamecode/hc/siege` compared, function by function, with
Raven's HexenWorld 0.15 bytecode, and every difference traced to where it came
from.  Done 2026-12-11.  The h2 and portals trees had this audit in
uhexen2-8zia; hw and siege were left out because no Raven HexenWorld bytecode
was at hand.

## Result

**Decision (#167):** ship both string tables to players, not `hwprogs.dat`.
Keep the base fallback in `.#hwsv-bundled` and both images in `.#gamecode`
for operators. See [scope and installation](GAMECODE.md#hexenworld-and-siege).

The original audit (#706) accounted for every difference from Raven 0.15:
Raven's later source release, uHexen2's fixes, four Hexenwail fixes and our
build stamp. The counts below describe that build, not today's frozen images.

Since #767 and #771 (both 2026-12-12) the Hexenwail changes are gone from
hw and siege: what is left is Raven 0.15, Raven's later source releases,
uHexen2's changes and the stamp.
See "Raven parity (#771)" below.  Since #773 (also 2026-12-12) hw and
siege are exactly uHexen2's released 1.29b game code plus the stamp, the
code deployed HexenWorld servers run; see "uHexen2 1.29b (#773)" below.

| | hw | siege |
|---|---|---|
| functions, Raven 0.15 / ours (as of this 2026-12-11 audit) | 1783 / 1790 | 1400 / 1402 |
| identical | 1550 | 1124 |
| as in Raven's source release (`raven-source`) | 5 | 74 |
| as in uHexen2 (`upstream`) | 117 | 90 |
| ours alone (`hexenwail`) | 6 | 4 |

"Identical" is `tools/progs_audit.py`'s count of code functions; the classes
are `tools/progs_lineage.py`'s, which also counts functions on one side only.
The one signature difference, siege's `DropPuzzlePiece` (no parameters in
0.15, one in ours), is in the `raven-source` class: Raven's source release
already has it.

### The Hexenwail changes

| function | trees | why |
|---|---|---|
| `BadBackpackDump` | hw | `ac8bc42d4`: "Bad backpack!" no longer destroys the loot; this dumps the entity that dropped it (uhexen2-hwky).  **Reverted by #771** |
| `DropBackpack` | hw | `ac8bc42d4`: same fix, the fallthrough keeps the bag (uhexen2-hwky).  **Reverted by #771** |
| `FindMonsterTarget` | hw, siege | `4bea4b8e0`: a summoned minion skips `FL_NOTARGET` targets, so the `notarget` cheat works on it.  **Reverted by #771** |
| `HexenwailGamecode_20261211` (now `20261212`) | hw, siege | the build stamp `ident.hc` defines (`c562af1be`), so a loaded progs says whose it is; restamped from 20261128 with this audit, see below |
| `MonsterDropStuff` | hw, siege | `d95a5b23b`: the CLASS_HENCHMAN drop chain ends in a bare `else`, closing a 10% dead zone (uhexen2-h77u).  **Reverted by #771** |
| `Use_RingFlight` | hw, siege | #691: a Ring of Flight used from the inventory sets `rings_active`, so its HUD icon shows.  **Reverted by #767** |

Each is listed in `gamecode/README`.  The audit found one that was not: #691
changed `Use_RingFlight` with no entry there, so the stamp gate in `flake.nix`
(the newest dated entry must equal the `HexenwailGamecode_*` stamp) never
asked for a restamp, and the progs shipped after it still said 20261128.  The
entry and a restamp to 20261211 land with this audit.

## Since the audit: frozen (#767)

The maintainer froze hw and siege on 2026-12-12: HexenWorld servers run this
game code, so it keeps doing what it does.  Changes made after this audit were
compared function by function with `tools/hw_freeze.py diff`, each commit's
image against its parent's:

| change | hw, siege functions that differ | done |
|---|---|---|
| #573, #589, #706, #734 (stamp only), #436, #479 | none | kept |
| #691 ring icon | `Use_RingFlight` | reverted |
| #751 globals as locals | `imp_find_target`, `func_door`, `brush_use`, `poly_HitEffect`, `CB_HitEffect` (hw) | reverted; the other #751 edits compile to the same code and stay |
| #763 fish guards | `fish_follow`, `fish_friends` | reverted |
| hcc #732, #739, #741 | 11 hw and 9 siege functions, recursion saves, temporaries | hw and siege compiled by `hcc-hw`, the hcc of this audit |

`hw_freeze`'s normalization is stricter than `progs_audit`'s: it keeps the
first two call arguments, which Raven's HCC passes in the CALL statement's b
and c operands and `qcdis --pseudo` does not show, and it keeps every
temporary's identity rather than collapsing expressions.  The control above
holds under it too: Raven's hw-0.15 and siege-0.15 sources compiled with
`hcc-hw` match the 0.15 binaries with 0 records different (fields, saved
globals, arrays, every function).  With today's hcc, 1361 hw and 1046 siege
functions differ.  Built with `-noot` and compared with locals and
temporaries numbered as one class (`--merge-storage`), 11 and 9 remain, the
#732 ones above, and `tools/hcc_share_check.py` finds the `-noot` and the
shared builds the same in value flow.  The rest is renamed temporaries.

After #767, hw and siege compile to the images built just before #691:
statements and globals byte-identical, only the stamp string differs.  So
the tables above hold, without the `Use_RingFlight` row.

## Raven parity (#771)

On 2026-12-12 the maintainer decided that the three Hexenwail changes the
#767 review left in place (the Hexenwail rows of the table above other than
the stamp) are reverted in hw and siege unless they are cosmetic.  None was.
Each compiled to code that plays differently from Raven's 0.15 binaries:

| change | trees | compiled difference | done |
|---|---|---|---|
| Bad backpack loot fix (`ac8bc42d4`, `c4e19b71d`, the dprint of `036a0b531`) | hw | `DropBackpack`'s fallthrough drops a `bag.mdl` instead of `remove(item)`; the `!total` test that deletes a mana/health-only bag is gone; a five-call dprint and `BadBackpackDump` replace Raven's one `dprint("Bad backpack!")` | reverted: `DropBackpack` back to Raven's, `BadBackpackDump` removed |
| `FL_NOTARGET` test (`4bea4b8e0`) | hw, siege | `FindMonsterTarget` loads `.flags`, tests `FL_NOTARGET` and skips the entity | reverted |
| CLASS_HENCHMAN dead zone (`d95a5b23b`) | hw, siege | `MonsterDropStuff`'s last henchman branch has no `chance < .90` test, so `[.90,1.0)` sets `cnt_blast` | reverted |

After the revert, `tools/hw_freeze.py diff --loose-empty-strings` against
Raven's 0.15 binaries no longer lists `BadBackpackDump`, hw's
`DropBackpack`, `FindMonsterTarget` and `MonsterDropStuff`, or siege's
`MonsterDropStuff`.  siege's `FindMonsterTarget` still differs, by the
`if(found.siege_team)` test that Raven's Siege source release has and the
0.15 binary does not (`170ca2ac6` below).  The baselines
`gamecode/fieldsets/{hw,siege}.frozen` were regenerated with the
maintainer's approval (#771).  h2 and portals did not change: their three
images are byte-identical to origin/master's.

### What still differs from Raven's 0.15 binaries

Everything else is uHexen2's.  (This section describes the trees #771 left;
#773 then moved them to uHexen2's 1.29b release, which undoes the 2022
rows below.  See "uHexen2 1.29b (#773)".)  Built with `hcc-hw`, our hw and
siege trees after #771 compiled to the same code as uHexen2's own trees at
sezero/uhexen2 `cdf678862` (unreleased 1.5.10 HEAD), apart from the ident
marker: 1 record each.  uHexen2's last released gamedata, 1.29b
(`ff84be3ae`, shipped with HoT 1.5.9), differs from that by 37 records per
tree, all from its 2022 commits `7b2c25fae`..`42f80c4f6`.  Most are
cosmetic; `webs_touch`, `bell_attack`, `ice_touch` and `obj_push`
(`9a64dd55a`) change behaviour, and the `obj_*` drawflags,
`ClientObituary` and `ballista_think` are edge cases.
And `hcc-hw` compiles Raven's 0.15 sources to code that matches the 0.15
binaries (0 records, the #767 control).  So each remaining difference was
made by one or more uHexen2 commits, Raven's own source releases among
them.  Each was attributed by compiling the tree at every uHexen2 commit
that touched it, with `hcc-hw`, and comparing each image with the one
before it.

Counts, records that differ from the 0.15 binary:

| | hw | siege |
|---|---|---|
| ident marker `HexenwailGamecode_*` (allowed) | 1 | 1 |
| needed by the engine | 5 | 0 |
| cosmetic (other bytecode, same result for every input) | 44 | 33 |
| debug text only (a `dprint` changed or went away) | 4 | 1 |
| behavioural in an edge case (named below) | 25 | 23 |
| behavioural | 51 | 121 |
| total | 130 | 179 |

"Needed by the engine": Raven's hw source release swapped `EF_ONFIRE` and
`EF_BRIGHTFIELD` (1 and 1024) relative to the 0.15 binary, and the engine's
HexenWorld code uses the source release's values
(`engine/h2shared/model.h:347`).  A record's verdict is the strongest of
its commits'.  The verdicts come from reading each commit's hw and siege
hunks.  A "cosmetic" verdict means the rewrite gives the same values on
every path: `x = x | y` and `x (+) y` both store
`(int)x | (int)y` (`pr_exec.c` OP_BITOR, OP_BITSET), an `else` after a
returning `if`, a dead store, a `return;` before `DONE`, a cached
`pointcontents()`.

**Counting by name.**  The plain `hw_freeze.py diff --loose-empty-strings`
reports 171 hw and 224 siege records.  The extra 41 and 45 are not code
differences.  `hw_freeze` reads an untyped call argument (a field such as
`find()`'s `.classname`, a function pointer passed with `STORE_F`) by its
number: as a string if a string starts at that offset, else as the
function with that index.  Our function table is numbered differently from
Raven's (`ident.hc` adds a function; uHexen2 added and removed some), so the
same field or function reads as two different names.  The counts above
compare such words by every name they could be (string text, function name,
field name), and two match when any agrees.  Inside our own builds the
numbering is shared, so the freeze gate is unaffected; a change that
renumbers functions shows up there as a false alarm.  This one did: removing
`BadBackpackDump` moved 10 more hw records in the regenerated baseline.

These are not reverted.  The non-cosmetic ones are reported on #771 for
the maintainer.

### Every remaining difference, by commit

Commits in history order.  `progs` is the header record (version, CRCs,
entity field count); `field 428 float` is a field Raven's Siege source
release added.

| commit | date | change | verdict | hw | siege |
|---|---|---|---|---|---|
| 7282897f9 | 2004-11-29 | Raven's hw source release: EF_ONFIRE = 1 and EF_BRIGHTFIELD = 1024, swapped from the 0.15 binary; the engine uses the source release's values (engine/h2shared/model.h:347) | needed by the engine | `PutClientInServer`, `adjustInventoryCount`, `burner_think`, `spawnNewDmToken`, `spawn_burner` |  |
| 1fce6f782 | 2005-01-26 | map cycling (Kor Skarn) | behavioural | `NextLevel`, `worldspawn` |  |
| 170ca2ac6 | 2005-01-26 | Raven's Siege source release (siege-src-release), which differs from the 0.15 binary | behavioural |  | `AwardExperience`, `BecomeImp`, `BloodMissileFade`, `BloodMissileTouch`, `CB_BoltHit`, `CheckCliffHold`, `CheckExpAward`, `CheckJump`, `CheckPowerups`, `CheckRules`, `CheckSniperBow`, `ClassChangeWeapon`, `ClientDisconnect`, `ClientKill`, `ClientObituary`, `Climb`, `CorpseThink`, `CountSides`, `DispelMagic`, `DropPuzzlePiece`, `FindLevel`, `FindMonsterTarget`, `FingerOfGod`, `FireBloodMissile`, `FireCB_Bolt`, `FireExplosion`, `ImpulseCommands`, `Killed`, `MakeSolidCorpse`, `NextLevel`, `PlayerDie`, `PlayerPostThink`, `PlayerPreThink`, `PlayerSpeed_Calc`, `PlayerTouch`, `Precache_mdl`, `Precache_wav`, `PutClientInServer`, `SetModelAndThinks`, `SnowJob`, `Spurt`, `T_Damage`, `VictoryPic`, `W_Attack`, `W_DeselectWeapon`, `W_SetCurrentAmmo`, `WaterMove`, `Wrath_Of_God`, `array CheckExpAward[0]`, `array CheckExpAward[1]`, `array player_level_cheat[0]`, `array stats_NewPlayer[1]`, `artifact_touch`, `become_either`, `burner_think`, `catapult2_touch`, `catapult_fire`, `crossbow_select`, `delete_ents`, `dispel_spell_touch`, `door_touch`, `drop_level`, `end_siege_game`, `execute_changelevel`, `field 428 float`, `fire_hurt_field_touch`, `fire_punchdagger`, `global_sound_ent`, `go_smite`, `go_up`, `gsent_go`, `init_imp`, `jail_touch`, `longbow_deselect`, `longbow_fire`, `longbow_idle`, `longbow_select`, `monster_werejaguar`, `multi_touch`, `numplayers`, `obj_fly_hurt`, `player_experience_cheat`, `player_level_cheat`, `player_sheep`, `poison_think`, `poly_touch`, `progs`, `spawn_barrel`, `spawn_big_fire`, `spawn_rep_barrel`, `stats_NewClass`, `stats_NewPlayer`, `teleport_touch`, `trigger_monsterjump`, `trigger_monsterjump_touch`, `velocity_damage`, `warhammer_fire` |
| 4acc13541 | 2005-01-26 | Siege map cycling (Kor Skarn) | behavioural |  | `NextLevel`, `progs` |
| 3ff8b1d8d | 2005-01-27 | Kor Skarn's Siege changes (sgcycle.zip) | behavioural |  | `CheckPowerups`, `CheckRules`, `Climb`, `PlayerPostThink`, `PlayerPreThink`, `PlayerTouch`, `jail_touch`, `poison_spell_touch` |
| 7b8fad475 | 2005-01-27 | map cycling fix | behavioural | `NextLevel`, `changelevel_touch` |  |
| 56872324e | 2005-02-15 | spawn stubs for boss-map entities (hwsv crashed on rider1a, rider2c, romeric6, meso9, eidolon) | behavioural | `monster_eidolon`, `rider_death`, `rider_famine`, `rider_path`, `rider_pestilence`, `rider_quake`, `rider_quake_center`, `rider_trigger_multiple`, `rider_trigger_once`, `rider_war` |  |
| a4b1a9279 | 2005-07-29 | map cycling rename, dprints | behavioural | `worldspawn` |  |
| 86c7a809d | 2005-07-29 | builtin renamed (updateSiegeInfo, #120) and precache_sound5 (#116 = PF_precache_sound, same as #19) | cosmetic | `builtin PF_updateSiegeInfo`, `builtin updateSiegeInfo` | `Precache_wav`, `init_imp` |
| 99061579a | 2005-08-09 | weapon cycling skips weapons without mana | behavioural | `CycleWeaponCommand`, `CycleWeaponReverseCommand` |  |
| 8f440ef48 | 2005-09-28 | poisong_die dprint removed | debug text | `poisong_die` | `poisong_die` |
| 849e7a4f0 | 2005-11-02 | noexit only in deathmatch | behavioural | `changelevel_touch` |  |
| 1baf64296 | 2005-11-02 | CheckRules timelimit/fraglimit only in deathmatch | behavioural | `CheckRules` |  |
| d8c798bbd | 2005-11-02 | misc_fireball typo fix | behavioural | `misc_fireball` | `misc_fireball` |
| ae6b7711d | 2006-02-23 | broadcasts current/next map names | behavioural | `worldspawn` |  |
| 6d4edbbff | 2006-03-20 | dmmode 1 server crash band-aid | behavioural | `UpdateCTT` |  |
| 453ea3a3a | 2006-03-20 | dmmode 1 server crash fix | behavioural | `Precache_mdl`, `UpdateCTT`, `global InvincibleCache`, `worldspawn` |  |
| 815b20ddc | 2006-03-20 | dmmode change notice, brightfield cleared | behavioural | `StartFrame` |  |
| 61b5bc7e2 | 2006-08-11 | mezzoman deflect.wav / world assignment fix | behavioural | `mezzo_reflect_trig_touch` | `mezzo_reflect_trig_touch` |
| 23299385c | 2006-08-11 | impulse 11 (ServerflagsCommand) disabled | behavioural | `ImpulseCommands`, `ServerflagsCommand` | `ImpulseCommands`, `ServerflagsCommand` |
| 4e1ff4e4c | 2006-08-19 | mezzoman world assignment fix | behavioural | `mezzo_reflect_trig_touch` | `mezzo_reflect_trig_touch` |
| 2f480b371 | 2006-10-12 | precache_model2 -> precache_model: differs only without registered data (demo) | edge case | `wp_weapon2`, `wp_weapon3`, `wp_weapon4_head`, `wp_weapon4_staff` |  |
| 65f6e10d0 | 2006-10-12 | precache_model2 -> precache_model: differs only without registered data (demo) | edge case |  | `wp_weapon2`, `wp_weapon3`, `wp_weapon4_head`, `wp_weapon4_staff` |
| 5c8772f1a | 2006-10-14 | dprint typo ("FIX ME" -> "FIXME") | debug text | `func_monsterspawn_spot` |  |
| 38cafb5d5 | 2006-10-31 | map cycling, DM level change crash fix | behavioural | `NextLevel`, `worldspawn` |  |
| 7239163c7 | 2006-10-31 | demo3 and HW DM maps in FindDMLevel | behavioural | `FindDMLevel` |  |
| dc814f865 | 2007-03-18 | tomed vorpal sword / purifier fire origin | behavioural | `launch_pmissile2`, `launch_vorpal_missile` |  |
| 6eeb3cc06 | 2011-01-04 | trigger_crosslevel spawnflag 8 fix | behavioural | `trigger_crosslevel` | `trigger_crosslevel` |
| d39fcf7d5 | 2011-05-05 | werepanther "undead" fix | behavioural | `mezzo_slam` | `mezzo_slam` |
| 5ff41d311 | 2011-05-14 | mezzoman shield removal fix (yakman in tibet7) | behavioural | `mezzo_block_return`, `mezzo_block_wait`, `mezzo_die`, `mezzo_pain` | `mezzo_block_return`, `mezzo_block_wait`, `mezzo_die`, `mezzo_pain` |
| 5a976b897 | 2011-05-22 | LinkDoors change, reverted by eae82d30c (no net effect) | cosmetic | `LinkDoors`, `StartFrame`, `func_door` | `LinkDoors`, `func_door` |
| eae82d30c | 2011-05-25 | reverts 5a976b897 (no net effect) | cosmetic | `LinkDoors`, `StartFrame`, `func_door` | `LinkDoors`, `func_door` |
| 52b06092e | 2011-06-17 | walkmonster_start_go returns after removing a stuck summon | behavioural | `walkmonster_start_go` | `walkmonster_start_go` |
| e330053a0 | 2011-06-17 | ResetWaypoints checks self.controller | behavioural | `ResetWaypoints` | `ResetWaypoints` |
| 251e36381 | 2011-06-17 | summoned_imp_die clears FL_ALIVE | behavioural | `summoned_imp_die` | `summoned_imp_die` |
| fc78a50b5 | 2011-06-17 | summoned_imp_die clears FL_ALIVE (gib case) | behavioural | `summoned_imp_die` | `summoned_imp_die` |
| 7a1dea32e | 2011-06-19 | medusa gaze sound stops on death | behavioural | `medusa_decap_init`, `medusa_die` |  |
| 085f58808 | 2011-06-23 | soul sphere sync and fullbright | behavioural | `crusader_sphere`, `necromancer_sphere`, `soul_move` | `crusader_sphere`, `necromancer_sphere`, `soul_move` |
| af48e9874 | 2011-06-30 | snake wake sets FL_ALIVE | behavioural | `wake_effect` |  |
| 21f64ee79 | 2011-07-01 | no soul sphere for rider bosses | behavioural | `crusader_sphere`, `necromancer_sphere` | `crusader_sphere`, `necromancer_sphere` |
| 1cdfa36be | 2011-07-01 | skullwiz_ininit resets enemy/goalentity | behavioural | `skullwiz_ininit` |  |
| 777f5d0ce | 2012-05-22 | fish_follow checks goalentity | behavioural | `fish_follow` | `fish_follow` |
| 220e770ad | 2012-09-11 | fangel dprints commented out | debug text | `fangel_init`, `fangel_move` |  |
| 2a494a933 | 2012-09-12 | CycleWeapon loops rewritten, default case returns | behavioural | `CycleWeaponCommand`, `CycleWeaponReverseCommand` | `CycleWeaponCommand`, `CycleWeaponReverseCommand` |
| 6183da28d | 2012-09-12 | while(1)/do-while(1) -> loop{} | cosmetic | `CycleWeaponCommand`, `CycleWeaponReverseCommand`, `LinkDoors`, `SUB_UseTargets`, `linkBreakables` | `CycleWeaponCommand`, `LinkDoors`, `SUB_UseTargets`, `linkBreakables` |
| fb56351d7 | 2012-10-01 | x = x - (x & y) and x = x / y -> BITCLR/BITSET (same values, pr_exec.c) | cosmetic | `CheckPowerups`, `UseInvincibility`, `UseInvisibility`, `Use_Haste`, `Use_TomeofPower` | `CheckPowerups`, `UseInvisibility`, `Use_Haste`, `Use_TomeofPower` |
| 64de07f05 | 2013-03-08 | map cycling moved off strings.txt | behavioural | `NextLevel`, `worldspawn` | `NextLevel`, `progs` |
| 30d42ceec | 2013-03-08 | NextLevel sets SFL_NEW_UNIT unconditionally | behavioural | `NextLevel` |  |
| 8e344cf90 | 2013-03-08 | map cycling simplified | behavioural | `FindDMLevel`, `NextLevel`, `changelevel_touch` | `CheckRules` |
| fe8ca2adc | 2013-07-26 | create_raven_shot2 no longer sets missile.solid = DAMAGE_YES | behavioural | `create_raven_shot2`, `missle_straight` |  |
| bc43b4b9b | 2013-07-26 | FireMelee backstab test nested: random() is now drawn only for an assassin with weapon 1 (RNG stream) | edge case | `FireMelee` | `FireMelee` |
| 1e65872dc | 2013-07-28 | Siege PlayerTouch braces (toward 0.15) | behavioural |  | `PlayerTouch` |
| 88ab9dc03 | 2013-08-02 | Siege Climb, PlayerPostThink, ClientObituary toward 0.15 | behavioural |  | `ClientObituary`, `Climb`, `PlayerPostThink` |
| c3bbc457e | 2013-08-05 | useless returns, else-if after return, dead store; its changelevel_touch noexit parentheses fix is behavioural | cosmetic; `changelevel_touch` behavioural; `changelevel_touch` behavioural | `CheckJump`, `DeathSound`, `changelevel_touch`, `hurt_touch`, `mummy_die`, `quake_shake_next`, `rat_touch` | `CheckJump`, `DeathSound`, `changelevel_touch`, `hurt_touch`, `quake_shake_next`, `rat_touch` |
| fcf9638ba | 2013-08-05 | CheckAbilities drawflags parentheses fix; unused functions removed | behavioural; `FindDir` edge case; `find_path` edge case; `frame_BLADE` edge case; `monster_checkpos` edge case; `FindDir` edge case; `find_path` edge case; `monster_checkpos` edge case | `CheckAbilities`, `FindDir`, `find_path`, `frame_BLADE`, `monster_checkpos` | `CheckAbilities`, `FindDir`, `find_path`, `monster_checkpos` |
| 39421ac91 | 2013-12-14 | duplicated IsPlayer test merged | cosmetic | `AwardExperience` |  |
| f88f53ecc | 2015-10-31 | x = x / y -> BITSET (same values, pr_exec.c) | cosmetic | `SpiderInit`, `func_door`, `monster_mummy`, `monster_mummy_lord`, `obj_barstool`, `obj_cart`, `obj_cauldron`, `obj_chair`, `obj_chest1`, `obj_chest2`, `obj_chest3`, `obj_pot1`, `obj_pot2`, `obj_pot3`, `obj_statue_mummy_head`, `obj_statue_tut`, `ring_touch`, `skullwiz_summon`, `weapon_touch` | `func_door`, `obj_barstool`, `obj_cart`, `obj_cauldron`, `obj_chair`, `obj_chest1`, `obj_chest2`, `obj_chest3`, `obj_pot1`, `obj_pot2`, `obj_pot3`, `obj_statue_mummy_head`, `obj_statue_tut`, `ring_touch`, `weapon_touch` |
| 3e764bd24 | 2015-10-31 | x = x - (x & y) -> BITCLR | cosmetic | `HeaveHo` | `HeaveHo`, `obj_push` |
| 7b2c25fae | 2022-04-30 | SFL_CROSS_TRIGGER tests split into separate ifs | cosmetic | `trigger_crosslevel`, `trigger_crosslevel_target_think` | `trigger_crosslevel`, `trigger_crosslevel_target_think` |
| df9f9d849 | 2022-04-30 | pointcontents() result cached | cosmetic | `CheckJump`, `LightningDamage`, `T_RadiusDamageWater`, `ThroughWater`, `barrel_check_float`, `float`, `obj_push` | `CheckJump`, `LightningDamage`, `T_RadiusDamageWater`, `ThroughWater`, `barrel_check_float`, `float`, `obj_push` |
| 9a64dd55a | 2022-04-30 | FL_ONGROUND -=/+= -> BITCLR/BITSET; webs_touch now always sets FL_ONGROUND (was only when flags == 0) | behavioural | `bell_attack`, `ice_touch`, `obj_push`, `webs_touch` | `bell_attack`, `ice_touch`, `webs_touch` |
| 9bd01edba | 2022-04-30 | flags2 += FL_SUMMONED -> (+) on a fresh spawn() | cosmetic | `check_monsterspawn_ok` |  |
| fd1ac9ee6 | 2022-04-30 | unused global attck_cnt removed | cosmetic | `global attck_cnt` | `global attck_cnt` |
| 7a3ee751b | 2022-04-30 | drawflags += -> (+): differs only if the map already set that bit | edge case | `obj_bonepile`, `obj_cauldron`, `obj_ice`, `obj_pot1`, `obj_pot2`, `obj_pot3`, `obj_statue_athena`, `obj_statue_caesar`, `obj_statue_lion`, `obj_statue_mummy`, `obj_statue_mummy_head`, `obj_statue_neptune`, `obj_statue_snake_coil`, `obj_statue_tut` | `obj_bonepile`, `obj_cauldron`, `obj_ice`, `obj_pot1`, `obj_pot2`, `obj_pot3`, `obj_statue_athena`, `obj_statue_caesar`, `obj_statue_lion`, `obj_statue_mummy`, `obj_statue_mummy_head`, `obj_statue_neptune`, `obj_statue_snake_coil`, `obj_statue_tut` |
| e3a1856af | 2022-04-30 | early return on impulse 0, else after return removed | cosmetic | `ImpulseCommands` | `ImpulseCommands` |
| 9ec758ce2 | 2022-04-30 | 'else' after a returning 'if' removed | cosmetic | `artifact_touch`, `getInventoryCount` | `art_teleport`, `artifact_touch`, `getInventoryCount` |
| 4d91f0b99 | 2022-04-30 | ClientObituary returns after each attacker match; differs only if a sheep-model attacker also has a listed monster classname | edge case | `ClientObituary` | `ClientObituary` |
| bc38df605 | 2022-05-01 | redundant else removed, OR chain split | cosmetic | `ItemHitFloorWait`, `check_puzzle_pieces`, `client_has_piece`, `weapon_touch` | `ItemHitFloorWait`, `check_puzzle_pieces`, `client_has_piece`, `weapon_touch` |
| 42f80c4f6 | 2022-06-12 | ballista_think breaks before calling visible(world) (one traceline fewer, trace_* globals) | edge case | `ballista_think` | `ballista_think` |

**hw, by record:**
- behavioural (51): `CheckAbilities`, `CheckRules`, `CycleWeaponCommand`, `CycleWeaponReverseCommand`, `FindDMLevel`, `ImpulseCommands`, `NextLevel`, `Precache_mdl`, `ResetWaypoints`, `ServerflagsCommand`, `StartFrame`, `UpdateCTT`, `bell_attack`, `changelevel_touch`, `create_raven_shot2`, `crusader_sphere`, `fish_follow`, `global InvincibleCache`, `ice_touch`, `launch_pmissile2`, `launch_vorpal_missile`, `medusa_decap_init`, `medusa_die`, `mezzo_block_return`, `mezzo_block_wait`, `mezzo_die`, `mezzo_pain`, `mezzo_reflect_trig_touch`, `mezzo_slam`, `misc_fireball`, `missle_straight`, `monster_eidolon`, `necromancer_sphere`, `obj_push`, `rider_death`, `rider_famine`, `rider_path`, `rider_pestilence`, `rider_quake`, `rider_quake_center`, `rider_trigger_multiple`, `rider_trigger_once`, `rider_war`, `skullwiz_ininit`, `soul_move`, `summoned_imp_die`, `trigger_crosslevel`, `wake_effect`, `walkmonster_start_go`, `webs_touch`, `worldspawn`
- edge case (25): `ClientObituary`, `FindDir`, `FireMelee`, `ballista_think`, `find_path`, `frame_BLADE`, `monster_checkpos`, `obj_bonepile`, `obj_cauldron`, `obj_ice`, `obj_pot1`, `obj_pot2`, `obj_pot3`, `obj_statue_athena`, `obj_statue_caesar`, `obj_statue_lion`, `obj_statue_mummy`, `obj_statue_mummy_head`, `obj_statue_neptune`, `obj_statue_snake_coil`, `obj_statue_tut`, `wp_weapon2`, `wp_weapon3`, `wp_weapon4_head`, `wp_weapon4_staff`
- debug text (4): `fangel_init`, `fangel_move`, `func_monsterspawn_spot`, `poisong_die`
- needed by the engine (5): `PutClientInServer`, `adjustInventoryCount`, `burner_think`, `spawnNewDmToken`, `spawn_burner`
- cosmetic (44): `AwardExperience`, `CheckJump`, `CheckPowerups`, `DeathSound`, `HeaveHo`, `ItemHitFloorWait`, `LightningDamage`, `LinkDoors`, `SUB_UseTargets`, `SpiderInit`, `T_RadiusDamageWater`, `ThroughWater`, `UseInvincibility`, `UseInvisibility`, `Use_Haste`, `Use_TomeofPower`, `artifact_touch`, `barrel_check_float`, `builtin PF_updateSiegeInfo`, `builtin updateSiegeInfo`, `check_monsterspawn_ok`, `check_puzzle_pieces`, `client_has_piece`, `float`, `func_door`, `getInventoryCount`, `global attck_cnt`, `hurt_touch`, `linkBreakables`, `monster_mummy`, `monster_mummy_lord`, `mummy_die`, `obj_barstool`, `obj_cart`, `obj_chair`, `obj_chest1`, `obj_chest2`, `obj_chest3`, `quake_shake_next`, `rat_touch`, `ring_touch`, `skullwiz_summon`, `trigger_crosslevel_target_think`, `weapon_touch`
- allowed (ident marker) (1): `HexenwailGamecode_*`

**siege, by record:**
- behavioural (121): `AwardExperience`, `BecomeImp`, `BloodMissileFade`, `BloodMissileTouch`, `CB_BoltHit`, `CheckAbilities`, `CheckCliffHold`, `CheckExpAward`, `CheckJump`, `CheckPowerups`, `CheckRules`, `CheckSniperBow`, `ClassChangeWeapon`, `ClientDisconnect`, `ClientKill`, `ClientObituary`, `Climb`, `CorpseThink`, `CountSides`, `CycleWeaponCommand`, `CycleWeaponReverseCommand`, `DispelMagic`, `DropPuzzlePiece`, `FindLevel`, `FindMonsterTarget`, `FingerOfGod`, `FireBloodMissile`, `FireCB_Bolt`, `FireExplosion`, `ImpulseCommands`, `Killed`, `MakeSolidCorpse`, `NextLevel`, `PlayerDie`, `PlayerPostThink`, `PlayerPreThink`, `PlayerSpeed_Calc`, `PlayerTouch`, `Precache_mdl`, `Precache_wav`, `PutClientInServer`, `ResetWaypoints`, `ServerflagsCommand`, `SetModelAndThinks`, `SnowJob`, `Spurt`, `T_Damage`, `VictoryPic`, `W_Attack`, `W_DeselectWeapon`, `W_SetCurrentAmmo`, `WaterMove`, `Wrath_Of_God`, `array CheckExpAward[0]`, `array CheckExpAward[1]`, `array player_level_cheat[0]`, `array stats_NewPlayer[1]`, `artifact_touch`, `become_either`, `bell_attack`, `burner_think`, `catapult2_touch`, `catapult_fire`, `changelevel_touch`, `crossbow_select`, `crusader_sphere`, `delete_ents`, `dispel_spell_touch`, `door_touch`, `drop_level`, `end_siege_game`, `execute_changelevel`, `field 428 float`, `fire_hurt_field_touch`, `fire_punchdagger`, `fish_follow`, `global_sound_ent`, `go_smite`, `go_up`, `gsent_go`, `ice_touch`, `init_imp`, `jail_touch`, `longbow_deselect`, `longbow_fire`, `longbow_idle`, `longbow_select`, `mezzo_block_return`, `mezzo_block_wait`, `mezzo_die`, `mezzo_pain`, `mezzo_reflect_trig_touch`, `mezzo_slam`, `misc_fireball`, `monster_werejaguar`, `multi_touch`, `necromancer_sphere`, `numplayers`, `obj_fly_hurt`, `player_experience_cheat`, `player_level_cheat`, `player_sheep`, `poison_spell_touch`, `poison_think`, `poly_touch`, `progs`, `soul_move`, `spawn_barrel`, `spawn_big_fire`, `spawn_rep_barrel`, `stats_NewClass`, `stats_NewPlayer`, `summoned_imp_die`, `teleport_touch`, `trigger_crosslevel`, `trigger_monsterjump`, `trigger_monsterjump_touch`, `velocity_damage`, `walkmonster_start_go`, `warhammer_fire`, `webs_touch`
- edge case (23): `FindDir`, `FireMelee`, `ballista_think`, `find_path`, `monster_checkpos`, `obj_bonepile`, `obj_cauldron`, `obj_ice`, `obj_pot1`, `obj_pot2`, `obj_pot3`, `obj_statue_athena`, `obj_statue_caesar`, `obj_statue_lion`, `obj_statue_mummy`, `obj_statue_mummy_head`, `obj_statue_neptune`, `obj_statue_snake_coil`, `obj_statue_tut`, `wp_weapon2`, `wp_weapon3`, `wp_weapon4_head`, `wp_weapon4_staff`
- debug text (1): `poisong_die`
- needed by the engine (0): 
- cosmetic (33): `DeathSound`, `HeaveHo`, `ItemHitFloorWait`, `LightningDamage`, `LinkDoors`, `SUB_UseTargets`, `T_RadiusDamageWater`, `ThroughWater`, `UseInvisibility`, `Use_Haste`, `Use_TomeofPower`, `art_teleport`, `barrel_check_float`, `check_puzzle_pieces`, `client_has_piece`, `float`, `func_door`, `getInventoryCount`, `global attck_cnt`, `hurt_touch`, `linkBreakables`, `obj_barstool`, `obj_cart`, `obj_chair`, `obj_chest1`, `obj_chest2`, `obj_chest3`, `obj_push`, `quake_shake_next`, `rat_touch`, `ring_touch`, `trigger_crosslevel_target_think`, `weapon_touch`
- allowed (ident marker) (1): `HexenwailGamecode_*`

## uHexen2 1.29b (#773)

On 2026-12-12 the maintainer decided that multiplayer game code maximizes
compatibility with existing servers: Hexenwail can be modern for
single-player and legacy-compatible for multiplayer.  Servers run uHexen2's
last released game data, 1.29b (sezero/uhexen2 `ff84be3ae`, 2018-02-20,
shipped with Hammer of Thyrion 1.5.9), not the unreleased HEAD `cdf678862`
that #771 left the trees matching.  So `gamecode/hc/hw` and
`gamecode/hc/siege` are now `git archive ff84be3ae gamecode/hc/hw
gamecode/hc/siege`, plus `ident.hc` and its `progs.src` line, and nothing
else.  They move only when uHexen2 ships a release.

Evidence:

| check | hw | siege |
|---|---|---|
| `git diff ff84be3ae` on the trees | `ident.hc` added, 1 `progs.src` line | same |
| 1.29b's own tree plus our `ident.hc`/`progs.src`, and ours, built with `hcc-hw`: `cmp` | identical (sha256 `084f6886...`) | identical (sha256 `fca2afc5...`) |
| uHexen2's released binary (`gamedata-all-1.29b.tgz`, sha256 `54d4a42d...` hw, `368a3381...` siege) vs our tree without `ident.hc`, `hw_freeze.py diff --loose-empty-strings` | 0 records | 0 records |
| the same, byte for byte, section by section | header, statements, globaldefs, fielddefs, functions and strings identical; `numglobals` +2, two trailing zero globals (8 bytes) | same |
| the same binary vs our image, untyped words compared by number or name | 1 record, `HexenwailGamecode_*` | 1 record, `HexenwailGamecode_*` |
| the released tarball's source (`gamedata-src-1.29b.tgz`) vs `ff84be3ae` | one expanded `$Id$` comment in `mezzoman.hc` | same |
| our image vs #771's (master), number or name | 37 records | 37 records |

`tools/test_hw_freeze.py` repeats the release comparison when
`UHEXEN2_GAMEDATA` points at the unpacked `gamedata-all-1.29b.tgz`
(sourceforge.net/projects/uhexen2, "Hexen2 GameData/gamedata-1.29b").

The 37 records are the 2022 rows of the table above (`7b2c25fae` through
`42f80c4f6`), now back at 1.29b's code: `9a64dd55a`'s `webs_touch` sets
`FL_ONGROUND` only when `other.flags` is 0 again (1.29b's
`!other.flags&FL_ONGROUND` parses as `(!other.flags)&FL_ONGROUND`), and
`bell_attack`, `ice_touch` and `obj_push` go back to a guarded
`-= FL_ONGROUND`, which clears the same bit; the `obj_*` drawflags `+=`,
`ClientObituary`'s fall-through and `ballista_think`'s search that tests
`world` before stopping are the edge cases; the rest are cosmetic.  The
other uHexen2 commits after 1.29b that touch these trees change no code:
`b4c3e786c` removed the CVS keywords, and `85244498c` edits a commented-out
block in `projbhvr.hc`.  With those rows gone, the number-or-name count of
records that differ from Raven's 0.15 binaries falls from 133 to 107 (hw)
and 180 to 157 (siege).  This count does not also try field names, so it
is a few records above the table in "Raven parity (#771)" (130 and 179),
which is otherwise still correct for everything older than 2022.

Engine side, nothing changes: the field sets (531 hw, 553 siege fields),
the builtins (#1 to #120, all bound in hwsv's `pr_builtin[]`), the function
names and the progdefs CRC (25203) are the same as #771's images.  Of
the fields the engine looks up by name, `gravity` and `map` are there;
`maxspeed` is not, in #771's images or in 1.29b's, and hwsv NULL-checks it
(`sv_send.c:998`, `sv_user.c:362`), so its absence is the 1.29b
behaviour.  The functions it looks up (`SpectatorConnect`,
`SpectatorThink`, `SpectatorDisconnect`) are all there.  `EF_ONFIRE` and `EF_BRIGHTFIELD`
are as before: hw has 1 and 1024 like `engine/h2shared/model.h:347`, and
siege keeps Raven's Siege values, 1024 and 1, as uHexen2 does.

### Frozen images versus Raven 0.15

Repeating `tools/progs_audit.py` against the two **stamped** `.#gamecode`
images above gives these counts (progdefs CRC 25203 on both sides):

| | hw | siege |
|---|---:|---:|
| named functions, Raven / frozen | 1783 / 1789 | 1400 / 1402 |
| shared names, including builtins | 1777 | 1391 |
| shared code functions | 1659 | 1272 |
| identical / different normalized bodies | 1578 / 81 | 1149 / 123 |
| different local word counts | 4 | 12 |
| different opcode sequences | 74 | 114 |
| byte-identical statement ranges | 19 | 14 |

The last three rows are independent checks on shared code functions using
`qcdis.Progs`: compare `locals`, then slice `statements` from each function's
start up to the next start (or end of image). Compare just the opcode for
the sequence check and all four words for byte identity. Relocated operands
change bytes without changing code; opcode alone misses changed constants.
Use the normalized counts for the lineage comparison. The only signature change
remains Siege's `DropPuzzlePiece`, from Raven's own source release.

In **both** games `Use_TimeBomb`, `TimeBombThink` and `TimeBombExplode`
match 0.15 after normalization. The spawn at `origin + proj_ofs`, radius-90
orbit and ten-second timeout are HexenWorld behaviour, not the Hexen II
regression. Neither reference has `TimeBombBoom`. `DropBackpack` now also
matches 0.15 in both games; the fork's diagnostic is not in the frozen code.

## Reference files and provenance

uHexen2's maintainer publishes `hcode_archive.tar.gz` on SourceForge
(`uhexen2/files/Hexen2 GameData/hcode_archive/`, sha256
`1cbe449ac63787b38207aeca4a1bb200b598a550061aaf788b0281a9172aadd0`, 17,077,997
bytes).  It holds:

- `hw-0.15/bin/hwprogs.dat` and `siege-0.15/bin/hwprogs.dat`: the 0.15 binary
  releases (sha256 prefixes `4f843630dd89c322` and `10b7b27d1970a9b6`).  Neither
  carries a `HexenwailGamecode_*` function, so neither is one of our builds.
- `hw-0.15/`, `siege-0.15/`: HexenC rebuilt from those binaries.  The archive's
  README says each compiles to exactly the original bytes.
- `hw-src-release/`, `siege-src-release/`: Raven's official HexenC source
  releases, which differ from the 0.15 binaries.  The README names one such
  difference: the source release swaps `EF_BRIGHTFIELD` and `EF_ONFIRE`.

The upstream baseline is `gamecode/hc/hw` and `gamecode/hc/siege` at
sezero/uhexen2 master `cdf678862`.

## Method

The original audit used the then-current `hcc` from `.#utils`. To repeat it
with the original C compiler, build `.#hcc-hw-reference`. Use `.#hcc-hw`
instead to check the Rust release compiler with the same command line:

```
nix build .#hcc-hw-reference -o result-hcc-hw
result-hcc-hw/bin/hcc-hw -src <tree> -os -oi -on
```

**Control:** `hw-0.15/`'s source, compiled this way, against its own shipped
binary: 1783 functions each side, 1664 of 1664 code functions identical.  The
bytes differ (temporaries land elsewhere), which is what the normalization
exists to see through.  So a difference reported below is a code difference.

Then:

```
tools/progs_audit.py  hw-0.15/bin/hwprogs.dat  <ours>/hw/hwprogs.dat
tools/progs_lineage.py hw-0.15/bin/hwprogs.dat <raven-hw>/hwprogs.dat \
                       <upstream-hw>/hwprogs.dat <ours>/hw/hwprogs.dat
```

and the same for siege. For the original counts use the #706 checkout
(`f3789138e`); for the frozen counts use the current tree. In either case
`<ours>` is `result/share/hexenwail` after `nix build .#gamecode`.
`progs_audit.py` exits 1 for differences, 2 for a refused input.
`progs_lineage.py` puts each function that differs from 0.15 in the first class
it matches: Raven's source release, then uHexen2, then neither.  Checks of the
classifier: with the upstream build standing in for ours it reports no
`hexenwail` entries, and with the 0.15 binary standing in, no differences at all.

## Full lists

**hw, raven-source (5):** `PutClientInServer`, `adjustInventoryCount`, `burner_think`, `spawnNewDmToken`, `spawn_burner`

**hw, upstream (117):** `AwardExperience`, `CheckAbilities`, `CheckJump`, `CheckPowerups`, `CheckRules`, `ClientObituary`, `CycleWeaponCommand`, `CycleWeaponReverseCommand`, `DeathSound`, `FindDMLevel`, `FindDir` (removed), `FireMelee`, `HeaveHo`, `ImpulseCommands`, `ItemHitFloorWait`, `LightningDamage`, `LinkDoors`, `NextLevel`, `PF_updateSiegeInfo` (removed), `Precache_mdl`, `ResetWaypoints`, `SUB_UseTargets`, `ServerflagsCommand` (removed), `SpiderInit`, `StartFrame`, `T_RadiusDamageWater`, `ThroughWater`, `UpdateCTT`, `UseInvincibility`, `UseInvisibility`, `Use_TomeofPower`, `artifact_touch`, `ballista_think`, `barrel_check_float`, `bell_attack`, `changelevel_touch`, `check_monsterspawn_ok`, `check_puzzle_pieces`, `client_has_piece`, `create_raven_shot2`, `crusader_sphere`, `fangel_init`, `fangel_move`, `find_path` (removed), `fish_follow`, `float`, `frame_BLADE` (removed), `func_door`, `getInventoryCount`, `hurt_touch`, `ice_touch`, `linkBreakables`, `medusa_decap_init`, `medusa_die`, `mezzo_block_return`, `mezzo_block_wait`, `mezzo_die`, `mezzo_pain`, `mezzo_reflect_trig_touch`, `mezzo_slam`, `misc_fireball`, `missle_straight`, `monster_checkpos` (removed), `monster_eidolon` (added), `monster_mummy`, `monster_mummy_lord`, `mummy_die`, `necromancer_sphere`, `obj_barstool`, `obj_bonepile`, `obj_cart`, `obj_cauldron`, `obj_chair`, `obj_chest1`, `obj_chest2`, `obj_chest3`, `obj_ice`, `obj_pot1`, `obj_pot2`, `obj_pot3`, `obj_push`, `obj_statue_athena`, `obj_statue_caesar`, `obj_statue_lion`, `obj_statue_mummy`, `obj_statue_mummy_head`, `obj_statue_neptune`, `obj_statue_snake_coil`, `obj_statue_tut`, `poisong_die`, `quake_shake_next`, `rider_death` (added), `rider_famine` (added), `rider_path` (added), `rider_pestilence` (added), `rider_quake` (added), `rider_quake_center` (added), `rider_trigger_multiple` (added), `rider_trigger_once` (added), `rider_war` (added), `ring_touch`, `skullwiz_ininit`, `skullwiz_summon`, `soul_move`, `summoned_imp_die`, `trigger_crosslevel`, `trigger_crosslevel_target_think`, `updateSiegeInfo` (added), `wake_effect`, `walkmonster_start_go`, `weapon_touch`, `webs_touch`, `worldspawn`, `wp_weapon2`, `wp_weapon3`, `wp_weapon4_head`, `wp_weapon4_staff`

**siege, raven-source (74):** `AwardExperience` (removed), `BecomeImp`, `BloodMissileFade`, `BloodMissileTouch`, `CB_BoltHit`, `CheckCliffHold`, `CheckExpAward` (added), `CheckSniperBow`, `ClassChangeWeapon`, `ClientDisconnect`, `ClientKill`, `CorpseThink`, `CountSides` (added), `DispelMagic`, `DropPuzzlePiece`, `FindLevel` (removed), `FingerOfGod`, `FireBloodMissile`, `FireCB_Bolt`, `FireExplosion`, `Killed`, `MakeSolidCorpse`, `PlayerDie`, `PlayerSpeed_Calc`, `PutClientInServer`, `SetModelAndThinks`, `SnowJob`, `Spurt`, `T_Damage`, `VictoryPic`, `W_Attack`, `W_DeselectWeapon`, `W_SetCurrentAmmo`, `WaterMove`, `Wrath_Of_God`, `become_either`, `burner_think`, `catapult2_touch`, `catapult_fire`, `delete_ents` (added), `dispel_spell_touch`, `door_touch`, `drop_level` (removed), `end_siege_game`, `execute_changelevel`, `fire_hurt_field_touch`, `fire_punchdagger`, `global_sound_ent` (added), `go_smite`, `go_up`, `gsent_go` (added), `longbow_deselect` (added), `longbow_fire` (added), `longbow_idle` (added), `longbow_select` (added), `monster_werejaguar`, `multi_touch`, `numplayers` (added), `obj_fly_hurt`, `player_experience_cheat` (removed), `player_level_cheat` (removed), `player_sheep`, `poison_think`, `poly_touch`, `spawn_barrel`, `spawn_big_fire`, `spawn_rep_barrel`, `stats_NewClass`, `stats_NewPlayer`, `teleport_touch`, `trigger_monsterjump`, `trigger_monsterjump_touch`, `velocity_damage`, `warhammer_fire`

**siege, upstream (90):** `CheckAbilities`, `CheckJump`, `CheckPowerups`, `CheckRules`, `ClientObituary`, `Climb`, `CycleWeaponCommand`, `DeathSound`, `FindDir` (removed), `FireMelee`, `HeaveHo`, `ImpulseCommands`, `ItemHitFloorWait`, `LightningDamage`, `LinkDoors`, `NextLevel`, `PlayerPostThink`, `PlayerPreThink`, `Precache_wav`, `ResetWaypoints`, `SUB_UseTargets`, `ServerflagsCommand` (removed), `T_RadiusDamageWater`, `ThroughWater`, `UseInvisibility`, `Use_TomeofPower`, `art_teleport`, `artifact_touch`, `ballista_think`, `barrel_check_float`, `bell_attack`, `changelevel_touch`, `check_puzzle_pieces`, `client_has_piece`, `crusader_sphere`, `find_path` (removed), `fish_follow`, `float`, `func_door`, `getInventoryCount`, `hurt_touch`, `ice_touch`, `init_imp`, `jail_touch`, `linkBreakables`, `mezzo_block_return`, `mezzo_block_wait`, `mezzo_die`, `mezzo_pain`, `mezzo_reflect_trig_touch`, `mezzo_slam`, `misc_fireball`, `monster_checkpos` (removed), `necromancer_sphere`, `obj_barstool`, `obj_bonepile`, `obj_cart`, `obj_cauldron`, `obj_chair`, `obj_chest1`, `obj_chest2`, `obj_chest3`, `obj_ice`, `obj_pot1`, `obj_pot2`, `obj_pot3`, `obj_push`, `obj_statue_athena`, `obj_statue_caesar`, `obj_statue_lion`, `obj_statue_mummy`, `obj_statue_mummy_head`, `obj_statue_neptune`, `obj_statue_snake_coil`, `obj_statue_tut`, `poison_spell_touch`, `poisong_die`, `quake_shake_next`, `ring_touch`, `soul_move`, `summoned_imp_die`, `trigger_crosslevel`, `trigger_crosslevel_target_think`, `walkmonster_start_go`, `weapon_touch`, `webs_touch`, `wp_weapon2`, `wp_weapon3`, `wp_weapon4_head`, `wp_weapon4_staff`
