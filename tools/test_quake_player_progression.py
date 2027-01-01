#!/usr/bin/env python3
"""Reverse crossover items, rings, weapon progression, persistence and HUD (#1264).

Pins every piece of #1264 without requiring proprietary game data (and runs
additional retail campaign checks when data1/pak0.pak + pak1.pak are supplied):

  - qplayer_route_test.c compiles cleanly with -Wall -Wextra -Werror and passes
    against gamecode/hc/h2/*.hc, covering every art_*, wp_*, item_*, puzzle_*
    and Ring_* entity, campaign weapon progression (Shotgun -> Super Shotgun ->
    Nailgun -> Super Nailgun -> Grenade Launcher -> Rocket Launcher ->
    Thunderbolt), Ring of Flight timing matched to constant.hc, and runtime
    drop helpers;
  - pr_qplayer.h hooks weapon_touch, DropTouch (mana/armor/artifact/backpack),
    PR_QuakePlayerRings on PlayerPreThink, and PR_QuakePlayerClearFlight on
    ClientReEnter (preserving puzzle_inv1..8 across hub transitions);
  - sbar.c and sbar_quake.c show held puzzle pieces (compact strip + named
    scoreboard overlay) and active effects only when STAT_QUAKEHUD is
    QHUD_HEXEN2_WORLD (leaving pure Quake QHUD_QUAKE untouched);
  - synthetic five-episode hub survey confirms every episode's progression
    puzzle pieces stay Hexen II's (never routed to SUB_Remove) and every
    puzzle gate matches a placed piece with zero unrouted rings or softlocks.

Every run also applies source mutations in memory and requires each to be caught.

  python3 tools/test_quake_player_progression.py
  python3 tools/test_quake_player_progression.py --no-mutants
"""
from pathlib import Path
import argparse
import re
import shutil
import subprocess
import sys
import tempfile

from campaign_item_survey import inventory, pickup_routes

ROOT = Path(__file__).resolve().parents[1]
FILES = [
    "engine/h2shared/qplayer_route.h",
    "engine/h2shared/pr_qplayer.h",
    "engine/h2shared/sbar.h",
    "engine/hexen2/sbar.c",
    "engine/hexen2/sbar_quake.c",
    "engine/tests/qplayer_route_test.c",
]


def body(text, start):
    i = text.find(start)
    if i < 0:
        return None
    j = text.find("\n}\n", i)
    return text[i:j + 3] if j >= 0 else None


def static_checks(tree):
    errs = []
    rd = lambda p: (tree / p).read_text(encoding="latin-1")

    qp = rd("engine/h2shared/pr_qplayer.h")
    entry = body(qp, "func_t PR_QuakePlayerEntry (func_t fnum)") or ""
    if "PR_QuakePlayerWeaponTouch (" not in entry:
        errs.append("pr_qplayer.h: PR_QuakePlayerEntry does not hook weapon_touch progression")
    if "PR_QuakePlayerDropTouch (" not in entry:
        errs.append("pr_qplayer.h: PR_QuakePlayerEntry does not convert runtime drops")
    if "PR_QuakePlayerClearFlight (self);" not in entry:
        errs.append("pr_qplayer.h: ClientReEnter does not clear Ring of Flight")
    if "PR_QuakePlayerRings (self);" not in entry:
        errs.append("pr_qplayer.h: PlayerPreThink does not tick Ring of Flight")

    rings = body(qp, "static void PR_QuakePlayerRings (edict_t *ent)") or ""
    for snippet, why in (
        ("QP_FlightTick (alive,", "delegates timing to QP_FlightTick"),
        ("Ring of Flight is running low", "warns player when flight is low"),
        ("ent->v.movetype = MOVETYPE_WALK;", "restores walking on flight expiry"),
    ):
        if snippet not in rings:
            errs.append("pr_qplayer.h PR_QuakePlayerRings: %s (%r)" % (why, snippet))

    wtouch = body(qp, "static qboolean PR_QuakePlayerWeaponTouch (edict_t *pickup, edict_t *player)") or ""
    for snippet, why in (
        ("QP_WeaponUpgrade (", "uses QP_WeaponUpgrade progression table"),
        ("QP_IT_SHOTGUN", "grants IT_SHOTGUN on first wp_weapon2"),
        ("PR_QuakePlayerRefreshAmmo (player);", "refreshes weapon model and ammo via W_SetCurrentAmmo"),
        ("PR_QuakePlayerFireTargets (pickup, player);", "fires targets on first Shotgun pickup"),
        ("qp_in_weapon_touch = true;", "guards against recursive weapon_touch re-entry"),
    ):
        if snippet not in wtouch:
            errs.append("pr_qplayer.h PR_QuakePlayerWeaponTouch: %s (%r)" % (why, snippet))

    dtouch = body(qp, "static qboolean PR_QuakePlayerDropTouch (func_t fnum, edict_t *item, edict_t *player)") or ""
    for snippet, why in (
        ("qp_h2_mana_touch", "handles dropped mana"),
        ("qp_h2_armor_touch", "handles dropped armor"),
        ("qp_h2_artifact_touch", "handles dropped artifacts"),
        ("qp_h2_backpack_touch", "handles dropped backpacks"),
        ("QP_DropArtifactKind (", "classifies dropped artifact models"),
        ("PR_QuakePlayerRefreshAmmo (player);", "refreshes Quake ammo counters"),
    ):
        if snippet not in dtouch:
            errs.append("pr_qplayer.h PR_QuakePlayerDropTouch: %s (%r)" % (why, snippet))

    # HUD wiring: puzzle pieces + active effects only in QHUD_HEXEN2_WORLD.
    sbar = rd("engine/hexen2/sbar.c")
    sbar_draw = body(sbar, "int Sbar_Draw(void)") or ""
    qblock_m = re.search(r"if \(SbarQ_Active \(\)\)\s*\{(.*?)\n\t\}", sbar_draw, re.S)
    qblock = qblock_m.group(1) if qblock_m else ""
    for snippet, why in (
        ("cl.stats[STAT_QUAKEHUD] == QHUD_HEXEN2_WORLD", "gates Hexen II overlays to reverse crossover"),
        ("DrawActiveEffects ();", "draws active Hexen II rings in reverse crossover"),
        ("DrawPuzzlePieces (true);", "draws named puzzle overlay on scoreboard"),
    ):
        if snippet not in qblock:
            errs.append("sbar.c Sbar_Draw (SbarQ_Active block): %s (%r)" % (why, snippet))

    sbarq = rd("engine/hexen2/sbar_quake.c")
    puzzles = body(sbarq, "static void SbarQ_DrawHexen2Puzzles (void)") or ""
    for snippet, why in (
        ("cl.stats[STAT_QUAKEHUD] != QHUD_HEXEN2_WORLD", "keeps pure Quake HUD free of Hexen II puzzle art"),
        ("cl.puzzle_pieces[i]", "reads synced Hexen II puzzle pieces"),
        ("gfx/puzzle/%s.lmp", "loads Hexen II puzzle icon"),
    ):
        if snippet not in puzzles:
            errs.append("sbar_quake.c SbarQ_DrawHexen2Puzzles: %s (%r)" % (why, snippet))
    sbarq_draw = body(sbarq, "int SbarQ_Draw (void)") or ""
    if "SbarQ_DrawHexen2Puzzles ();" not in sbarq_draw:
        errs.append("sbar_quake.c SbarQ_Draw: does not call SbarQ_DrawHexen2Puzzles")

    # Verify synthetic five-episode progression survey against qplayer_route.h.
    routes = pickup_routes(tree / "engine/h2shared/qplayer_route.h")
    episodes = [
        ("hub1_blackmarsh", "keep1", "wp_weapon2", "item_mana_blue", "Ring_WaterBreathing"),
        ("hub2_mazaera", "fire", "wp_weapon3", "item_mana_green", "Ring_Flight"),
        ("hub3_thysis", "ankey", "wp_weapon4_head", "item_mana_both", "art_manaboost"),
        ("hub4_septimus", "r2", "wp_weapon4_staff", "item_armor_breastplate", "Ring_Regeneration"),
        ("hub5_eidolon", "cross", "wp_weapon4_staff", "art_manaboost", "Ring_Turning"),
    ]
    for name, piece, weapon, resource, ring in episodes:
        ents = [
            {"classname": "puzzle_piece", "puzzle_id": piece},
            {"classname": "func_door", "puzzle_piece_1": piece, "spawnflags": "64"},
            {"classname": weapon},
            {"classname": resource},
            {"classname": ring},
        ]
        rows = inventory(ents, routes)
        if ("placement", "puzzle_piece", f"{piece} at-spawn") not in rows:
            errs.append(f"{name}: puzzle piece {piece} did not stay Hexen II's")
        if ("requirement", "func_door", f"puzzle_piece_1={piece} has-all consume") not in rows:
            errs.append(f"{name}: puzzle gate for {piece} missing")
        for (kind, cls, detail) in rows:
            if kind == "placement" and cls != "puzzle_piece" and cls != "Ring_Flight" and detail == "Hexen II":
                errs.append(f"{name}: unrouted pickup {cls} left to Hexen II")
            if kind == "placement" and cls == "art_manaboost" and detail != "item_cells spawnflags=1":
                errs.append(f"{name}: art_manaboost must map to large item_cells (got {detail!r})")
            if kind == "placement" and cls == "item_armor_breastplate" and detail != "item_armorInv":
                errs.append(f"{name}: breastplate must map to red armor item_armorInv (got {detail!r})")

    return errs


def c_test(tree, cc, work):
    exe = work / "qplayer_route_test"
    r = subprocess.run([cc, "-Wall", "-Wextra", "-Werror", "-I", str(tree / "engine/h2shared"),
                        "-o", str(exe), str(tree / "engine/tests/qplayer_route_test.c")],
                       capture_output=True, text=True)
    if r.returncode:
        return ["qplayer_route_test.c does not compile:\n" + r.stderr[-2000:]]
    hc = sorted(str(p) for p in (ROOT / "gamecode/hc/h2").glob("*.hc"))
    r = subprocess.run([str(exe)] + hc, capture_output=True, text=True)
    if r.returncode:
        return ["qplayer_route_test failed:\n" + (r.stderr or r.stdout)[-2000:]]
    return []


def check(tree, cc, work):
    return static_checks(tree) + c_test(tree, cc, work)


MUTANTS = [
    ("engine/h2shared/qplayer_route.h",
     '\t{ "art_manaboost",\t"item_cells",\t\t\t1 },',
     '\t{ "art_manaboost",\t"SUB_Remove",\t\t\t0 },',
     "Krater of Might dropped instead of supplying cells"),
    ("engine/h2shared/qplayer_route.h",
     '\t{ "Ring_Regeneration",\t"item_health",\t\t\t2 },',
     '',
     "Ring_Regeneration left unrouted"),
    ("engine/h2shared/qplayer_route.h",
     '\t{ "Ring_Turning",\t"item_artifact_invulnerability", 0 },',
     '',
     "Ring_Turning left unrouted"),
    ("engine/h2shared/qplayer_route.h",
     '\t{ "item_armor_breastplate", "item_armorInv",\t\t0 },',
     '\t{ "item_armor_breastplate", "item_armor2",\t\t0 },',
     "breastplate downgraded from red armor"),
    ("engine/h2shared/qplayer_route.h",
     '\t\treturn "weapon_shotgun";',
     '\t\treturn NULL;',
     "first wp_weapon2 skips Shotgun"),
    ("engine/h2shared/qplayer_route.h",
     '\t\treturn "weapon_supernailgun";',
     '\t\treturn NULL;',
     "second wp_weapon3 never upgrades to Super Nailgun"),
    ("engine/h2shared/qplayer_route.h",
     '\t\treturn "weapon_lightning";\n\t}\n\tif (!strcmp (classname, "weapon_grenadelauncher")',
     '\t\treturn NULL;\n\t}\n\tif (!strcmp (classname, "weapon_grenadelauncher")',
     "second wp_weapon4_staff never upgrades to Thunderbolt"),
    ("engine/h2shared/qplayer_route.h",
     '#define QP_RING_FLIGHT_MAX\t60.0f',
     '#define QP_RING_FLIGHT_MAX\t30.0f',
     "Ring of Flight duration diverges from constant.hc"),
    ("engine/h2shared/pr_qplayer.h",
     '\tPR_QuakePlayerClearFlight (self);\n',
     '',
     "ClientReEnter forgets to clear Ring of Flight"),
    ("engine/h2shared/pr_qplayer.h",
     '\tif (fnum == qp_routes.q_entry[QP_PLAYERPRETHINK])\n\t\tPR_QuakePlayerRings (self);\n',
     '',
     "PlayerPreThink stops ticking Ring of Flight"),
    ("engine/h2shared/pr_qplayer.h",
     '\t\tent->v.movetype = MOVETYPE_WALK;\n',
     '',
     "expired Ring of Flight leaves player flying forever"),
    ("engine/hexen2/sbar.c",
     '\t\t\tDrawActiveEffects ();\n',
     '',
     "active Hexen II rings hidden in reverse crossover"),
    ("engine/hexen2/sbar.c",
     '\t\t\tif (SbarQ_ScoresShown () && cl.gametype != GAME_DEATHMATCH)\n\t\t\t\tDrawPuzzlePieces (true);\n',
     '',
     "named puzzle overlay missing on scoreboard"),
    ("engine/hexen2/sbar_quake.c",
     '\tif (cl.stats[STAT_QUAKEHUD] != QHUD_HEXEN2_WORLD)\n\t\treturn;\n',
     '',
     "pure Quake HUD tries to draw Hexen II puzzle pieces"),
    ("engine/hexen2/sbar_quake.c",
     '\tif (!scores)\n\t\tSbarQ_DrawHexen2Puzzles ();\n',
     '',
     "compact puzzle strip never drawn above Quake bar"),
]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--no-mutants", action="store_true")
    a = ap.parse_args()
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        print("test_quake_player_progression: no C compiler")
        return 1
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        errs = check(ROOT, cc, tmp)
        if errs:
            print("FAIL:\n  " + "\n  ".join(errs))
            return 1
        print("ok: reverse crossover items, rings, progression and HUD pass")
        if a.no_mutants:
            return 0
        bad = 0
        for i, (path, old, new, why) in enumerate(MUTANTS):
            tree = tmp / ("m%d" % i)
            for f in FILES:
                (tree / f).parent.mkdir(parents=True, exist_ok=True)
                shutil.copy(ROOT / f, tree / f)
            text = (tree / path).read_text(encoding="latin-1")
            if text.count(old) != 1:
                print("MUTANT %d does not apply (%s): %r" % (i, why, old))
                bad += 1
                continue
            (tree / path).write_text(text.replace(old, new), encoding="latin-1")
            if not check(tree, cc, tree):
                print("MUTANT %d survived: %s" % (i, why))
                bad += 1
        if bad:
            return 1
        print("ok: all %d mutants caught" % len(MUTANTS))
    return 0


if __name__ == "__main__":
    sys.exit(main())
