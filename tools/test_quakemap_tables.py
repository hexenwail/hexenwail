#!/usr/bin/env python3
"""Quake map entities translate to something Hexen II defines (GitHub #1175).

engine/h2shared/quakemap_spawn.h holds the tables -quakemaps uses to run
Quake's maps under Hexen II's own gamecode ("mode 3"), and the pickup table
-quakecross shares.  A typo in a Hexen II name there is not a build error:
it only shows up as a "No spawn function" line on whichever map has that
entity.  This test turns that into a gate:

  - every Quake monster and pickup classname has a row, and every class with
    a conditional row also has an unconditional one to fall back on; but
    Quake's two bosses, which the engine plays as Quake's own (#1275), have
    none, and pr_edict.c keeps them under their Quake names;
  - every Hexen II name in a row is a spawn function compiled into the h2 or
    the portals gamecode, and each row resolves under both: some name it
    lists is defined there, or QM_REMOVE comes first;
  - puzzle_piece rows carry a puzzle id the game knows and a pickup name;
  - every soundtype is one the spawn function's file compares against;
  - a monster's placement matches where its QUAKED box puts the origin;
  - pr_edict.c includes the header and reads every table.

It runs itself against a copy with a misspelt monster first, so a parser that
silently matched nothing could not pass.
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
HEADER = ROOT / "engine/h2shared/quakemap_spawn.h"

# Every monster and pickup classname in id's Quake (QuakeC 1.06).
QUAKE_MONSTERS = """army dog knight hell_knight ogre ogre_marksman wizard demon1
    shambler zombie enforcer shalrath tarbaby fish""".split()
# Quake's own in the Quake maps mode (pr_edict.c ED_QuakeBossSpawn, #1275)
ENGINE_MONSTERS = ["monster_boss", "monster_oldone"]
QUAKE_ITEMS = """weapon_supershotgun weapon_nailgun weapon_supernailgun
    weapon_grenadelauncher weapon_rocketlauncher weapon_lightning
    item_shells item_spikes item_rockets item_cells item_health
    item_armor1 item_armor2 item_armorInv
    item_artifact_super_damage item_artifact_invulnerability
    item_artifact_invisibility item_artifact_envirosuit
    item_key1 item_key2 item_sigil""".split()


def strip_c_comments(text):
    text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def gamecode(tree):
    """Spawn functions and per-file source of one gamecode tree."""
    base = ROOT / "gamecode/hc" / tree
    files = []
    for line in strip_c_comments((base / "progs.src").read_text(errors="replace")).splitlines()[1:]:
        line = line.strip()
        if line.endswith(".hc"):
            files.append(base / line)
    funcs, where = set(), {}
    define = re.compile(
        r"^\s*void\s*\(\s*\)\s*(\w+)\s*=\s*(?!#)"      # void() name = ...
        r"|^\s*void\s+(\w+)\s*\(\s*(?:void)?\s*\)\s*(?:\{|$)",  # void name() {
        re.M)
    for f in files:
        src = strip_c_comments(f.read_text(errors="replace"))
        for m in define.finditer(src):
            name = m.group(1) or m.group(2)
            funcs.add(name)
            where.setdefault(name, src)
    return funcs, where


def parse_tables(text):
    """{table: [row dict]} for the qm_spawn_t tables, plus the side tables."""
    src = strip_c_comments(text)
    tables = {}
    for m in re.finditer(r"static const qm_spawn_t (\w+)\[\]\s*=\s*\{(.*?)\n\};", src, re.S):
        rows = []
        for r in re.finditer(r'\{\s*"([^"]+)"\s*,\s*(\d+)\s*,\s*\{([^}]*)\}([^}]*)\}', m.group(2)):
            h2 = [x.strip() for x in r.group(3).split(",") if x.strip()]
            rest = [x.strip() for x in r.group(4).split(",") if x.strip()]
            rows.append({
                "quake": r.group(1), "when": int(r.group(2)),
                "h2": [None if x == "NULL" else "" if x == "QM_REMOVE" else x.strip('"') for x in h2],
                "keep": int(rest[0]) if len(rest) > 0 else 0,
                "add": int(rest[1]) if len(rest) > 1 else 0,
                "place": rest[2] if len(rest) > 2 else "QM_KEEP_AT",
                "puzzle": rest[3].strip('"') if len(rest) > 3 else None,
                "netname": rest[4].strip('"') if len(rest) > 4 else None,
            })
        tables[m.group(1)] = rows
    amb = re.search(r"qm_ambient\[\]\s*=\s*\{(.*?)\n\};", src, re.S)
    tables["qm_ambient"] = [(a, int(b)) for a, b in re.findall(r'\{\s*"(\w+)"\s*,\s*(-?\d+)\s*\}', amb.group(1))] if amb else []
    snd = re.search(r"qm_sounds\[\]\s*=\s*\{(.*?)\n\};", src, re.S)
    tables["qm_sounds"] = [(a, [int(x) for x in b.split(",")])
                           for a, b in re.findall(r'\{\s*"(\w+)"\s*,\s*\{([-\d,\s]+)\}\s*\}', snd.group(1))] if snd else []
    n = re.search(r"#define\s+QM_SOUNDS\s+(\d+)", src)
    tables["QM_SOUNDS"] = int(n.group(1)) if n else None
    return tables


def check(text, trees, puzzles, edict_c, quaked):
    errors = []
    t = parse_tables(text)
    for name in ("qm_monsters", "qm_items", "qm_world"):
        if not t.get(name):
            errors.append(f"{name}: no rows parsed")
    rows = [(name, r) for name in ("qm_monsters", "qm_items", "qm_world") for r in t.get(name, [])]

    # coverage, and an unconditional row after any conditional one
    for want, table in [("monster_" + m, "qm_monsters") for m in QUAKE_MONSTERS] + \
                       [(i, "qm_items") for i in QUAKE_ITEMS]:
        mine = [r for r in t.get(table, []) if r["quake"] == want]
        if not mine:
            errors.append(f"{table}: no row for Quake's {want}")
        elif mine[-1]["when"] != 0:
            errors.append(f"{table}: {want} has no unconditional (when 0) last row")
    for want in ENGINE_MONSTERS:
        if any(r["quake"] == want for _, r in rows):
            errors.append(f"{want} has a row, but the engine plays it as Quake's own")
    if 'if (!strcmp (name, "monster_boss") || !strcmp (name, "monster_oldone"))\n\t\treturn true;' not in edict_c:
        errors.append("pr_edict.c does not keep Quake's bosses under their own names")
    for name in ("qm_monsters", "qm_items", "qm_world"):
        seen = {}
        for r in t.get(name, []):
            if seen.get(r["quake"]) == 0:
                errors.append(f"{name}: {r['quake']} row after its unconditional row is never used")
            seen[r["quake"]] = r["when"]

    # names exist, and each row resolves under every tree
    allfuncs = set().union(*(f for f, _ in trees.values()))
    for table, r in rows:
        if not r["h2"] or all(x is None for x in r["h2"]):
            errors.append(f"{table}: {r['quake']} lists no Hexen II name (use QM_REMOVE to drop it)")
            continue
        for x in r["h2"]:
            if x and x not in allfuncs:
                errors.append(f"{table}: {r['quake']} -> {x}: no such spawn function in any gamecode")
        for tree, (funcs, _) in trees.items():
            for x in r["h2"]:
                if x == "" or (x and x in funcs):
                    break
            else:
                errors.append(f"{table}: {r['quake']} resolves to nothing in {tree} gamecode")
        if r["place"] not in ("QM_KEEP_AT", "QM_FEET", "QM_CORNER"):
            errors.append(f"{table}: {r['quake']} has placement {r['place']}")
        if "puzzle_piece" in r["h2"]:
            if r["puzzle"] not in puzzles:
                errors.append(f"{table}: {r['quake']} puzzle id {r['puzzle']!r} is not in puzzles.txt")
            if not r["netname"]:
                errors.append(f"{table}: {r['quake']} puzzle piece has no pickup name")
        if table == "qm_monsters" and any(r["h2"]):
            # Quake's monster origins sit 24 above the feet.  A Hexen II
            # monster whose QUAKED box starts at 0 stands on its origin
            # and needs QM_FEET; one whose box reaches below its origin
            # is closer to Quake's placement as it is.
            low = quaked.get(next(x for x in r["h2"] if x))
            want = "QM_FEET" if low == 0 else "QM_KEEP_AT"
            if low is None:
                errors.append(f"{table}: {r['quake']}: no QUAKED box for {r['h2'][0]}")
            elif r["place"] != want:
                errors.append(f"{table}: {r['quake']}: box bottom {low:g} wants {want}, not {r['place']}")

    # soundtypes: values the spawn function's own file tests for
    def allowed(cls):
        _, where = trees["h2"]
        src = where.get(cls)
        return None if src is None else {0} | {int(v) for v in re.findall(r"soundtype\s*==\s*(\d+)", src)}
    for cls, vals in t["qm_sounds"]:
        if len(vals) != t["QM_SOUNDS"]:
            errors.append(f"qm_sounds: {cls} has {len(vals)} entries, QM_SOUNDS is {t['QM_SOUNDS']}")
        # trigger_secret's own spawn function is commented out; the row
        # that renames it says whose soundtypes apply.
        spawn = next((r["h2"][0] for _, r in rows if r["quake"] == cls and r["h2"][0]), cls)
        ok = allowed(spawn)
        if ok is None:
            errors.append(f"qm_sounds: {cls} is not an h2 spawn function")
            continue
        for v in vals:
            if v != -1 and v not in ok:
                errors.append(f"qm_sounds: {cls} soundtype {v} is not one {spawn}'s file handles {sorted(ok)}")
    ok = allowed("sound_ambient")
    for cls, v in t["qm_ambient"]:
        if not any(r["quake"] == cls and "sound_ambient" in r["h2"] for _, r in rows):
            errors.append(f"qm_ambient: {cls} has no qm_world row to sound_ambient")
        if ok is None or v not in ok:
            errors.append(f"qm_ambient: {cls} soundtype {v} is not a sound_ambient soundtype")
    if not t["qm_sounds"] or not t["qm_ambient"]:
        errors.append("qm_sounds / qm_ambient: no rows parsed")

    for sym in ('#include "quakemap_spawn.h"', "qm_monsters", "qm_items", "qm_world",
                "qm_ambient", "qm_sounds", "QM_SOUNDS"):
        if sym not in edict_c:
            errors.append(f"pr_edict.c does not use {sym}")
    return errors


def main():
    trees = {tree: gamecode(tree) for tree in ("h2", "portals")}
    puzzles = set()
    for line in (ROOT / "gamecode/res/portals/puzzles.txt").read_text(errors="replace").splitlines()[1:]:
        if line.split():
            puzzles.add(line.split()[0])
    # QUAKED name (r g b) (minx miny minz) ...: the bottom of each box
    quaked = {}
    for f in sorted((ROOT / "gamecode/hc/h2").glob("*.hc")):
        for m in re.finditer(r"/\*QUAKED\s+(\w+)\s+\([^)]*\)\s+\(\s*-?[\d.]+\s+-?[\d.]+\s+(-?[\d.]+)\s*\)",
                             f.read_text(errors="replace")):
            quaked.setdefault(m.group(1), float(m.group(2)))
    text = HEADER.read_text()
    edict_c = (ROOT / "engine/h2shared/pr_edict.c").read_text()

    bad = text.replace('{ "monster_archer" }', '{ "monster_archr" }', 1)
    if bad == text or not any("monster_archr" in e for e in check(bad, trees, puzzles, edict_c, quaked)):
        print("FAIL: self-check: a misspelt monster was not caught")
        return 1

    bad = text.replace('\t{ "monster_shambler",', '\t{ "monster_boss",\t0, { "monster_fallen_angel_lord" },\t0, 0, QM_KEEP_AT },\n\t{ "monster_shambler",', 1)
    if bad == text or not any("monster_boss has a row" in e for e in check(bad, trees, puzzles, edict_c, quaked)):
        print("FAIL: self-check: a stand-in row for Quake's Chthon was not caught")
        return 1

    errors = check(text, trees, puzzles, edict_c, quaked)
    for e in errors:
        print("FAIL:", e)
    if errors:
        return 1
    n = sum(len(v) for k, v in parse_tables(text).items() if isinstance(v, list))
    print(f"OK: {n} quakemap_spawn.h rows resolve under h2 and portals gamecode")
    return 0


if __name__ == "__main__":
    sys.exit(main())
