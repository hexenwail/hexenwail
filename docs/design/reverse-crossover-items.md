# Reverse Crossover (`-quakeplayer`): Items, Inventory, Rings & Weapon Progression

Design and retail campaign survey for GitHub #1264 (part of #1174).

In reverse crossover mode (`Mods > Quake > Reverse crossover`, or `-quakeplayer`),
Quake's unmodified `progs.dat` runs the player and weapons while Hexen II's
gamecode runs the world, monsters, triggers, and puzzles. Hexen II classes are
unchanged.

## Retail Campaign Survey (Single-Player)

Generated with:

```sh
python3 tools/campaign_item_survey.py data1/pak0.pak data1/pak1.pak --placement-totals --single-player
```

Every map-placed item, weapon, ring, artifact, and puzzle class across all 36
single-player campaign maps (Blackmarsh, Mazaera, Thysis, Septimus, Eidolon's
Ordeal; excluding the 5 `ravdm` deathmatch maps):

| Hexen II Class | SP Count | Quake Outcome | Rule / Notes |
|---|---:|---|---|
| `wp_weapon2` | 7 | `weapon_supershotgun` → **Shotgun** then **Super Shotgun** | 1st pickup (when lacking both shotguns) awards `IT_SHOTGUN` + 10 shells; 2nd+ awards `weapon_supershotgun` (`demo1` → Shotgun, `demo2` → Super Shotgun). |
| `wp_weapon3` | 6 | `weapon_nailgun` → **Nailgun** then **Super Nailgun** | 1st pickup awards `weapon_nailgun`; once `IT_NAILGUN` is owned, upgrades to `weapon_supernailgun` (`meso2` has two placements). |
| `wp_weapon4_head` | 5 | `weapon_grenadelauncher` (→ **Thunderbolt** once GL+RL owned) | Awards Grenade Launcher (`meso8`, `egypt4`, `romeric3`, `romeric7`, `eidolon`). |
| `wp_weapon4_staff` | 5 | `weapon_rocketlauncher` → **Rocket Launcher** then **Thunderbolt** | 1st pickup awards Rocket Launcher (`meso4`); once `IT_ROCKET_LAUNCHER` is owned, upgrades to `weapon_lightning` (`egypt1`, `egypt7`, `romeric4`, `eidolon`). |
| `item_mana_blue` | 298 | `item_shells` (`QP_SF_KEEP_BIG`) | Small → small shells (20), BIG → big shells (40). |
| `item_mana_green` | 130 | `item_spikes` (`QP_SF_KEEP_BIG`) | Small → small nails (25), BIG → big nails (50). |
| `item_mana_both` | 253 | `item_rockets` (`QP_SF_KEEP_BIG`) | Small → small rockets (5), BIG → big rockets (10). |
| `art_manaboost` | 34 | `item_cells` (large, `spawnflags=1`) | Krater of Might supplies 12 cells across all 5 hubs (including 6 in `eidolon` and 16 in Portals `tibet10`). |
| `item_armor_amulet` | 14 | `item_armor1` (Green Armor, 100) | Light armor tier. |
| `item_armor_bracer` | 12 | `item_armor1` (Green Armor, 100) | Light armor tier. |
| `item_armor_helmet` | 13 | `item_armor2` (Yellow Armor, 150) | Medium armor tier. |
| `item_armor_breastplate` | 14 | `item_armorInv` (Red Armor, 200) | Heavy armor tier. |
| `item_health` | 463 | `item_health` (+25) | Floating flag stripped so it never becomes Quake's rotten health. |
| `art_HealthBoost` | 181 | `item_health` (+25) | Quartz Flask → standard Quake health box. |
| `art_SuperHBoost` | 27 | `item_health` (`spawnflags=2`, Megahealth +100) | Mystic Urn → Quake Megahealth. |
| `art_tomeofpower` | 33 | `item_artifact_super_damage` | Tome of Power → Quad Damage. |
| `art_invincibility` | 15 | `item_artifact_invulnerability` | Icon of the Defender → Pentagram of Protection. |
| `art_invisibility` | 8 | `item_artifact_invisibility` | Ring of Shadows → Ring of Shadows. |
| `Ring_WaterBreathing` | 3 | `item_artifact_envirosuit` | Quake Biosuit (`demo2`, `meso5`, `romeric1`). |
| `Ring_Regeneration` | 3 | `item_health` (`spawnflags=2`, Megahealth +100) | Sustained health boost (`village2`, `romeric4`, `castle4`). |
| `Ring_Turning` | 2 | `item_artifact_invulnerability` | Protective reflection (`meso6`, `romeric3`). |
| `Ring_Flight` | 3 | Kept as Hexen II `Ring_Flight` | Preserved for vertical traversal (`meso9`, `romeric2`, `tower`). Ticked and expired in `PR_QuakePlayerRings` using `RING_FLIGHT_MAX = 60` s, low warning at `< 25`, cleared on death and hub reentry. |
| `puzzle_piece` | 57 | Kept as Hexen II `puzzle_piece` | Stored in `puzzle_inv1..8`, checked by `check_puzzle_pieces`, persisted across hub transitions in `clients.gip`. |
| `art_blastradius`, `art_glyph`, `art_teleport`, `art_cubeofforce`, `art_torch`, `art_polymorph`, `art_haste`, `art_summon`, `art_sword_and_crown` | 215 total | `SUB_Remove` | Hexen II-only artifacts with no Quake equivalent; removed cleanly so the Quake player never accumulates unusable Hexen II inventory. |

## Runtime Drops (`DropBackpack` and `item_spawner`)

Breakable props (`obj_barrel`, `obj_pot*`, `obj_chest1`, statues) and
`item_spawner` entities (32 SP records) drop items at runtime via Hexen II's
`DropBackpack()` rather than `ED_LoadFromFile`. `PR_QuakePlayerDropTouch`
intercepts `mana_touch`, `armor_touch`, `artifact_touch`, and `BackpackTouch`
when touched by a living Quake player and applies the same conversion rules
above, refreshing `W_SetCurrentAmmo`, firing `SUB_UseTargets`, and discarding
unmapped Hexen II artifacts silently.

## Persistence Across Hubs

- **Quake loadout** (weapons, ammo, health, armor): carried through Quake's
  `SetChangeParms` → `PutClientInServer` (`DecodeLevelParms`) on `ClientReEnter`
  (hub transitions and `restart restore`). Starting fresh spawns axe-only
  (`QP_StartLoadout`).
- **Puzzle pieces** (`puzzle_inv1..8`): restored on the player edict from
  `clients.gip` before `ClientReEnter` and untouched by Quake's `PutClientInServer`.
- **Ring of Flight**: cleared on `ClientReEnter` (`PR_QuakePlayerClearFlight`)
  and on death, matching `gamecode/hc/h2/client.hc`.

## HUD (`QHUD_HEXEN2_WORLD` only)

Pure Quake mode (`QHUD_QUAKE`) is unchanged. On Hexen II maps
(`STAT_QUAKEHUD == QHUD_HEXEN2_WORLD`):

- Held `cl.puzzle_pieces[0..7]` icons render in a compact centered strip above
  Quake's status bar (`SbarQ_DrawHexen2Puzzles`) during gameplay.
- Holding the scoreboard key (`+showinfo` / `+showdm` / `+showscores`) in SP or
  coop displays Hexen II's named puzzle overlay (`DrawPuzzlePieces(true)`)
  alongside Quake's solo scoreboard.
- Active Hexen II rings (such as `Ring_Flight`) render in the top-right corner
  via `DrawActiveEffects()`.
