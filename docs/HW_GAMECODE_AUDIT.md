# HexenWorld and Siege gamecode audit (#167)

`gamecode/hc/hw` and `gamecode/hc/siege` compared, function by function, with
Raven's HexenWorld 0.15 bytecode, and every difference traced to where it came
from.  Done 2026-12-11.  The h2 and portals trees had this audit in
uhexen2-8zia; hw and siege were left out because no Raven HexenWorld bytecode
was at hand.

## Result

Every difference is accounted for.  Our hw and siege progs are Raven 0.15 plus
changes from Raven's own later source release, uHexen2's fixes, four
Hexenwail fixes and our build stamp, each with a commit and a reason.  Nothing
is unexplained.

| | hw | siege |
|---|---|---|
| functions, Raven 0.15 / ours | 1783 / 1790 | 1400 / 1402 |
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
| `BadBackpackDump` | hw | `ac8bc42d4`: "Bad backpack!" no longer destroys the loot; this dumps the entity that dropped it (uhexen2-hwky) |
| `DropBackpack` | hw | `ac8bc42d4`: same fix, the fallthrough keeps the bag (uhexen2-hwky) |
| `FindMonsterTarget` | hw, siege | `4bea4b8e0`: a summoned minion skips `FL_NOTARGET` targets, so the `notarget` cheat works on it |
| `HexenwailGamecode_20261211` | hw, siege | the build stamp `ident.hc` defines (`c562af1be`), so a loaded progs says whose it is; restamped from 20261128 with this audit, see below |
| `MonsterDropStuff` | hw, siege | `d95a5b23b`: the CLASS_HENCHMAN drop chain ends in a bare `else`, closing a 10% dead zone (uhexen2-h77u) |
| `Use_RingFlight` | hw, siege | #691: a Ring of Flight used from the inventory sets `rings_active`, so its HUD icon shows |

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

Every tree compiled with the `hcc` from `.#utils`, the flags `.#gamecode` uses:

```
hcc -src <tree> -os -oi -on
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

and the same for siege.  `<ours>` is `nix build .#gamecode`.
`progs_lineage.py` puts each function that differs from 0.15 in the first class
it matches: Raven's source release, then uHexen2, then neither.  Checks of the
classifier: with the upstream build standing in for ours it reports no
`hexenwail` entries, and with the 0.15 binary standing in, no differences at all.

## Full lists

**hw, raven-source (5):** `PutClientInServer`, `adjustInventoryCount`, `burner_think`, `spawnNewDmToken`, `spawn_burner`

**hw, upstream (117):** `AwardExperience`, `CheckAbilities`, `CheckJump`, `CheckPowerups`, `CheckRules`, `ClientObituary`, `CycleWeaponCommand`, `CycleWeaponReverseCommand`, `DeathSound`, `FindDMLevel`, `FindDir` (removed), `FireMelee`, `HeaveHo`, `ImpulseCommands`, `ItemHitFloorWait`, `LightningDamage`, `LinkDoors`, `NextLevel`, `PF_updateSiegeInfo` (removed), `Precache_mdl`, `ResetWaypoints`, `SUB_UseTargets`, `ServerflagsCommand` (removed), `SpiderInit`, `StartFrame`, `T_RadiusDamageWater`, `ThroughWater`, `UpdateCTT`, `UseInvincibility`, `UseInvisibility`, `Use_TomeofPower`, `artifact_touch`, `ballista_think`, `barrel_check_float`, `bell_attack`, `changelevel_touch`, `check_monsterspawn_ok`, `check_puzzle_pieces`, `client_has_piece`, `create_raven_shot2`, `crusader_sphere`, `fangel_init`, `fangel_move`, `find_path` (removed), `fish_follow`, `float`, `frame_BLADE` (removed), `func_door`, `getInventoryCount`, `hurt_touch`, `ice_touch`, `linkBreakables`, `medusa_decap_init`, `medusa_die`, `mezzo_block_return`, `mezzo_block_wait`, `mezzo_die`, `mezzo_pain`, `mezzo_reflect_trig_touch`, `mezzo_slam`, `misc_fireball`, `missle_straight`, `monster_checkpos` (removed), `monster_eidolon` (added), `monster_mummy`, `monster_mummy_lord`, `mummy_die`, `necromancer_sphere`, `obj_barstool`, `obj_bonepile`, `obj_cart`, `obj_cauldron`, `obj_chair`, `obj_chest1`, `obj_chest2`, `obj_chest3`, `obj_ice`, `obj_pot1`, `obj_pot2`, `obj_pot3`, `obj_push`, `obj_statue_athena`, `obj_statue_caesar`, `obj_statue_lion`, `obj_statue_mummy`, `obj_statue_mummy_head`, `obj_statue_neptune`, `obj_statue_snake_coil`, `obj_statue_tut`, `poisong_die`, `quake_shake_next`, `rider_death` (added), `rider_famine` (added), `rider_path` (added), `rider_pestilence` (added), `rider_quake` (added), `rider_quake_center` (added), `rider_trigger_multiple` (added), `rider_trigger_once` (added), `rider_war` (added), `ring_touch`, `skullwiz_ininit`, `skullwiz_summon`, `soul_move`, `summoned_imp_die`, `trigger_crosslevel`, `trigger_crosslevel_target_think`, `updateSiegeInfo` (added), `wake_effect`, `walkmonster_start_go`, `weapon_touch`, `webs_touch`, `worldspawn`, `wp_weapon2`, `wp_weapon3`, `wp_weapon4_head`, `wp_weapon4_staff`

**siege, raven-source (74):** `AwardExperience` (removed), `BecomeImp`, `BloodMissileFade`, `BloodMissileTouch`, `CB_BoltHit`, `CheckCliffHold`, `CheckExpAward` (added), `CheckSniperBow`, `ClassChangeWeapon`, `ClientDisconnect`, `ClientKill`, `CorpseThink`, `CountSides` (added), `DispelMagic`, `DropPuzzlePiece`, `FindLevel` (removed), `FingerOfGod`, `FireBloodMissile`, `FireCB_Bolt`, `FireExplosion`, `Killed`, `MakeSolidCorpse`, `PlayerDie`, `PlayerSpeed_Calc`, `PutClientInServer`, `SetModelAndThinks`, `SnowJob`, `Spurt`, `T_Damage`, `VictoryPic`, `W_Attack`, `W_DeselectWeapon`, `W_SetCurrentAmmo`, `WaterMove`, `Wrath_Of_God`, `become_either`, `burner_think`, `catapult2_touch`, `catapult_fire`, `delete_ents` (added), `dispel_spell_touch`, `door_touch`, `drop_level` (removed), `end_siege_game`, `execute_changelevel`, `fire_hurt_field_touch`, `fire_punchdagger`, `global_sound_ent` (added), `go_smite`, `go_up`, `gsent_go` (added), `longbow_deselect` (added), `longbow_fire` (added), `longbow_idle` (added), `longbow_select` (added), `monster_werejaguar`, `multi_touch`, `numplayers` (added), `obj_fly_hurt`, `player_experience_cheat` (removed), `player_level_cheat` (removed), `player_sheep`, `poison_think`, `poly_touch`, `spawn_barrel`, `spawn_big_fire`, `spawn_rep_barrel`, `stats_NewClass`, `stats_NewPlayer`, `teleport_touch`, `trigger_monsterjump`, `trigger_monsterjump_touch`, `velocity_damage`, `warhammer_fire`

**siege, upstream (90):** `CheckAbilities`, `CheckJump`, `CheckPowerups`, `CheckRules`, `ClientObituary`, `Climb`, `CycleWeaponCommand`, `DeathSound`, `FindDir` (removed), `FireMelee`, `HeaveHo`, `ImpulseCommands`, `ItemHitFloorWait`, `LightningDamage`, `LinkDoors`, `NextLevel`, `PlayerPostThink`, `PlayerPreThink`, `Precache_wav`, `ResetWaypoints`, `SUB_UseTargets`, `ServerflagsCommand` (removed), `T_RadiusDamageWater`, `ThroughWater`, `UseInvisibility`, `Use_TomeofPower`, `art_teleport`, `artifact_touch`, `ballista_think`, `barrel_check_float`, `bell_attack`, `changelevel_touch`, `check_puzzle_pieces`, `client_has_piece`, `crusader_sphere`, `find_path` (removed), `fish_follow`, `float`, `func_door`, `getInventoryCount`, `hurt_touch`, `ice_touch`, `init_imp`, `jail_touch`, `linkBreakables`, `mezzo_block_return`, `mezzo_block_wait`, `mezzo_die`, `mezzo_pain`, `mezzo_reflect_trig_touch`, `mezzo_slam`, `misc_fireball`, `monster_checkpos` (removed), `necromancer_sphere`, `obj_barstool`, `obj_bonepile`, `obj_cart`, `obj_cauldron`, `obj_chair`, `obj_chest1`, `obj_chest2`, `obj_chest3`, `obj_ice`, `obj_pot1`, `obj_pot2`, `obj_pot3`, `obj_push`, `obj_statue_athena`, `obj_statue_caesar`, `obj_statue_lion`, `obj_statue_mummy`, `obj_statue_mummy_head`, `obj_statue_neptune`, `obj_statue_snake_coil`, `obj_statue_tut`, `poison_spell_touch`, `poisong_die`, `quake_shake_next`, `ring_touch`, `soul_move`, `summoned_imp_die`, `trigger_crosslevel`, `trigger_crosslevel_target_think`, `walkmonster_start_go`, `weapon_touch`, `webs_touch`, `wp_weapon2`, `wp_weapon3`, `wp_weapon4_head`, `wp_weapon4_staff`
