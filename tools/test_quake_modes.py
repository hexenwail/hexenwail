#!/usr/bin/env python3
"""Mods > Quake: the Quake modes switch at runtime and keep their own saves (#1176).

The Mods menu's Quake row opens a list of modes.  Picking one runs
`game <mode gamedir>`, and Host_Game_f (engine/rust/src/quakefs.rs) mounts the
Quake PAK that mode needs.  This pins the pieces that have to agree for that
to work, without game data:

  - the menu's mode table and quakefs.rs's FS_QUAKE_GAMES name the same
    gamedirs for the same modes, and none is the `quake' mod directory;
  - nothing outside FS_Init reads -quakemaps/-quakeprogs/-quakecross, so the
    server follows the mounted mode (FS_QuakeMode) and not the command line;
  - Host_Game_f loads the PAK before it tears the old game down (a bad
    quake_path refuses the switch) and mounts it after the search path reset
    and before the client reloads;
  - the Mods scan skips the modes' gamedirs and adds the fixed Quake row;
  - QuakePath_ParseLine, compiled from menu.c, reads quakepath.cfg strictly;
  - New Game in each mode starts the map the table says, with or without the
    class menu.

Every check is run against mutants of the sources too, and each mutant must
be caught.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
MENU = ROOT / "engine/hexen2/menu.c"
QUAKEFS = ROOT / "engine/rust/src/quakefs.rs"
PR_EDICT = ROOT / "engine/h2shared/pr_edict.c"
QUAKEFS_H = ROOT / "engine/h2shared/quakefs.h"

MODES = {"FS_QUAKE_MAPS": 1, "FS_QUAKE_PROGS": 2, "FS_QUAKE_CROSS": 3}


def function(text, signature):
    # The definition, not a forward declaration: its brace follows directly.
    start = re.search(re.escape(signature) + r"\s*\{", text).start()
    brace = text.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def rust_games(rs):
    m = re.search(r"const FS_QUAKE_GAMES: \[\(&CStr, c_int\); \d+\] = \[(.*?)\];", rs, re.S)
    if not m:
        return None
    return {name: MODES.get(mode) for name, mode in re.findall(r'\(c"([^"]+)", (FS_QUAKE_\w+)\)', m.group(1))}


def menu_modes(menu):
    m = re.search(r"static const quakemode_t quake_modes\[\] =\s*\{(.*?)\n\};", menu, re.S)
    if not m:
        return None
    rows = []
    for row in re.findall(r"\{([^{}]*)\}", m.group(1)):
        fields = [f.strip() for f in re.findall(r'"[^"]*"|NULL|true|false', row)]
        rows.append(fields)
    return rows


def source_checks(src):
    errs = []
    rs, menu, pr = src["rs"], src["menu"], src["pr"]

    games = rust_games(rs)
    rows = menu_modes(menu)
    if not games or not rows:
        return ["mode tables not found"]
    if "quake" in {g.lower() for g in games}:
        errs.append("a Quake mode uses the `quake' mod directory")
    menu_games = {r[2].strip('"'): r for r in rows if r[2] != "NULL"}
    if set(menu_games) != set(games):
        errs.append("menu gamedirs %s != quakefs.rs %s" % (sorted(menu_games), sorted(games)))
    # (label, desc, game, startmap, classes)
    want = {"quake-pure": (2, '"start"', "false"),
            "quake-cross": (3, '"e1m1"', "true"),
            "quake-maps": (1, '"e1m1"', "true")}
    for g, (mode, startmap, classes) in want.items():
        r = menu_games.get(g)
        if games.get(g) != mode:
            errs.append("%s is not mode %d in quakefs.rs" % (g, mode))
        if not r or r[3] != startmap or r[4] != classes:
            errs.append("%s starts %s (classes %s), want %s (%s)" %
                        (g, r and r[3], r and r[4], startmap, classes))
    if not any(r[2] == "NULL" for r in rows):
        errs.append("the unbuilt reverse crossover row (#1174) is gone")

    # The server follows the mount, not the command line.
    for name, text in (("pr_edict.c", pr), ("menu.c", menu)):
        if re.search(r'COM_CheckParm\s*\(\s*"-quake', text):
            errs.append("%s reads a -quake* switch; use FS_QuakeMode()" % name)
    init = rs[rs.index("pub unsafe extern \"C\" fn FS_Init()"):]
    before_init = rs[:rs.index("pub unsafe extern \"C\" fn FS_Init()")]
    if re.search(r'COM_CheckParm\(c"-quake', before_init):
        errs.append("quakefs.rs reads a -quake* switch outside FS_Init")
    if "FS_QuakeMode () != FS_QUAKE_PROGS && FS_QuakeMode () != FS_QUAKE_CROSS" not in pr:
        errs.append("PR_UseQuakeProgs no longer asks FS_QuakeMode")
    if "cross = quake && FS_QuakeMode () == FS_QUAKE_CROSS" not in pr:
        errs.append("PR_LoadProgs picks crossover some other way")

    # Host_Game_f's order.
    try:
        body = function(rs, "unsafe extern \"C\" fn Host_Game_f()")
        order = [body.index("fs_quake_open("), body.index("QuakeFS_TargetClientReset()"),
                 body.index("fs_unwind_searchpaths(FS_BASE_NOMP_SEARCHPATHS"),
                 body.index("fs_quake_install(qpak"), body.index("QuakeFS_TargetClientReinit()")]
        if order != sorted(order):
            errs.append("Host_Game_f: open PAK < reset < unwind < install < reinit is broken")
        if "fs_quake_restore_startup()" not in body:
            errs.append("Host_Game_f no longer restores the command line's mount")
        if not re.search(r"if qpak\.is_null\(\) \{\s*return;", body):
            errs.append("a missing Quake PAK no longer refuses the switch")
    except ValueError as e:
        errs.append("Host_Game_f: %s" % e)

    # Re-entering a mode remounts when -game started it without a PAK, or
    # quake_path moved; the menu always asks Host_Game_f.
    if "&& fs_quake_mount_current(dir)" not in function(rs, "unsafe extern \"C\" fn Host_Game_f()"):
        errs.append("Host_Game_f calls a Quake gamedir with no PAK `Already running'")
    enter = function(menu, "static void M_QuakeEnter (const quakemode_t *m)")
    if "return;" in enter:
        errs.append("M_QuakeEnter skips `game' for the current gamedir")
    if "FS_QuakeMode () != FS_QuakeModeForGame (m->game)" not in function(
            menu, "static const char *M_QuakeStartMap (qboolean *classes)"):
        errs.append("New Game starts a Quake map with no Quake PAK mounted")
    # A click acts on the row under it, not the last hovered one.
    press = function(menu, "static qboolean M_MousePress (void)")
    if "return M_QuakeModes_MousePress ();" not in press:
        errs.append("a click in the Quake modes menu fires the stale hover row")
    qpress = function(menu, "static qboolean M_QuakeModes_MousePress (void)")
    if not re.search(r"if \(quake_editing\)\s*return true;", qpress) or \
            not re.search(r"if \(row < 0\)\s*return true;", qpress):
        errs.append("a click while typing, or off every row, still acts")

    # The Mods menu.
    scan = function(menu, "static void M_Mods_ScanRoot (const char *root)")
    if "FS_QuakeModeForGame(alldirs[i]) != FS_QUAKE_NONE" not in scan:
        errs.append("the Mods scan lists the Quake modes' gamedirs as mods")
    if not re.search(r"#define MODS_FIXED_COUNT\s+3", menu):
        errs.append("MODS_FIXED_COUNT is not 3 (Hexen II, Portal of Praevus, Quake)")
    if '"", MOD_QUAKE, "Quake")' not in function(menu, "static void M_ScanMods (void)"):
        errs.append("M_ScanMods no longer adds the Quake row")
    return errs


PROGRAM_MAIN = r"""
#include <stdio.h>
#include <string.h>
static int fails;
#define CHECK(c, m) do { if (!(c)) { printf ("FAIL: %s\n", m); fails++; } } while (0)
static const char *parse (const char *in)
{
	static char buf[512];
	strcpy (buf, in);
	return QuakePath_ParseLine (buf);
}
int main (void)
{
	const char *v;
	v = parse ("quake_path \"/games/quake/id1\"\n");
	CHECK (v && !strcmp (v, "/games/quake/id1"), "a written line reads back");
	v = parse ("\t quake_path\t\"C:\\Quake\\ID1\\PAK0.PAK\"\r\n");
	CHECK (v && !strcmp (v, "C:\\Quake\\ID1\\PAK0.PAK"), "tabs, CRLF and a Windows path");
	v = parse ("quake_path \"/with space/id1\"");
	CHECK (v && !strcmp (v, "/with space/id1"), "spaces inside the quotes");
	v = parse ("quake_path \"\"");
	CHECK (v && !*v, "an empty value clears it");
	CHECK (!parse ("// quake_path \"/x\""), "a comment");
	CHECK (!parse ("quake_pathx \"/x\""), "another cvar's name");
	CHECK (!parse ("quake_path\"/x\""), "no space after the name");
	CHECK (!parse ("quake_path /x"), "an unquoted value");
	CHECK (!parse ("quake_path \"/x"), "an unterminated value");
	CHECK (!parse ("bind q quit"), "any other command");
	return fails != 0;
}
"""


def run_parser(cc, menu, td):
    parse = function(menu, "static const char *QuakePath_ParseLine (char *line)")
    src = Path(td) / "parse.c"
    exe = Path(td) / "parse"
    src.write_text("#include <string.h>\n" + parse + PROGRAM_MAIN)
    r = subprocess.run([cc, "-std=c99", "-Wall", "-Werror", "-o", str(exe), str(src)],
                       capture_output=True, text=True)
    if r.returncode:
        return "compile failed:\n" + r.stdout + r.stderr
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    return (r.stdout or "parser failed") if r.returncode else None


def check(cc, src, td):
    errs = source_checks(src)
    if errs:
        return "\n".join(errs)
    return run_parser(cc, src["menu"], td)


MUTANTS = [
    ("the menu names a gamedir quakefs.rs does not", "menu",
     '"quake-maps",\t"e1m1"', '"quake-map",\t"e1m1"', 1),
    ("pure Quake starts on e1m1", "menu",
     '"quake-pure",\t"start"', '"quake-pure",\t"e1m1"', 1),
    ("crossover skips the class menu", "menu",
     '"quake-cross",\t"e1m1",\t\ttrue', '"quake-cross",\t"e1m1",\t\tfalse', 1),
    ("modes swapped in quakefs.rs", "rs",
     '(c"quake-cross", FS_QUAKE_CROSS)', '(c"quake-cross", FS_QUAKE_PROGS)', 1),
    ("the server reads the command line again", "pr",
     "if (FS_QuakeMode () != FS_QUAKE_PROGS && FS_QuakeMode () != FS_QUAKE_CROSS)",
     'if (!COM_CheckParm("-quakeprogs") && !COM_CheckParm("-quakecross"))', 1),
    ("crossover chosen from the command line", "pr",
     "cross = quake && FS_QuakeMode () == FS_QUAKE_CROSS",
     'cross = quake && COM_CheckParm ("-quakecross")', 1),
    ("the PAK is mounted before the reset", "rs",
     "    if qmode != FS_QUAKE_NONE {\n        fs_quake_install(qpak, qmode, qpath.as_ptr());\n    } else {\n        fs_quake_restore_startup();\n    }\n",
     "    fs_quake_restore_startup();\n", 1),
    ("a bad path switches anyway", "rs",
     "        if qpak.is_null() {\n            return;\n        }\n",
     "", 1),
    ("the scan lists mode gamedirs", "menu",
     "\t\tif (FS_QuakeModeForGame(alldirs[i]) != FS_QUAKE_NONE)\n\t\t\tcontinue;\n", "", 1),
    ("-game quake-cross stays without its PAK", "rs",
     "    if q_strcasecmp((&raw const fs_gamedir_nopath).cast::<c_char>(), dir) == 0\n        && fs_quake_mount_current(dir)\n",
     "    if q_strcasecmp((&raw const fs_gamedir_nopath).cast::<c_char>(), dir) == 0\n", 1),
    ("the menu skips the current gamedir", "menu",
     "\tm_entersound = true;\n\t/* Even when",
     "\tm_entersound = true;\n\tif (!q_strcasecmp (fs_gamedir_nopath, m->game))\n\t\treturn;\n\t/* Even when", 1),
    ("New Game ignores the mount", "menu",
     "\tif (m && FS_QuakeMode () != FS_QuakeModeForGame (m->game))\n\t\tm = NULL;\n", "", 1),
    ("a click uses the stale hover", "menu",
     "\tif (m_state == m_quakemodes)\n\t\treturn M_QuakeModes_MousePress ();\n", "", 1),
    ("a click off every row acts", "menu",
     "\tif (row < 0)\n\t\treturn true;\n", "\tif (row < 0)\n\t\trow = quake_cursor;\n", 1),
    ("the parser accepts a prefix", "menu",
     "\tif (strncmp (p, \"quake_path\", 10) || (p[10] != ' ' && p[10] != '\\t'))",
     "\tif (strncmp (p, \"quake_path\", 10))", 1),
    ("the parser accepts an unterminated value", "menu",
     "\tend = strchr (p, '\\\"');\n\tif (!end)\n\t\treturn NULL;\n\t*end = '\\0';",
     "\tend = strchr (p, '\\\"');\n\tif (end)\n\t\t*end = '\\0';", 1),
]


def apply(srcs, which, old, new, count):
    if srcs[which].count(old) != count:
        raise ValueError("mutation anchor %r matches %d times, expected %d"
                         % (old[:60], srcs[which].count(old), count))
    out = dict(srcs)
    out[which] = srcs[which].replace(old, new)
    return out


def main():
    cc = os.environ.get("CC", "cc")
    srcs = {"menu": MENU.read_text(), "rs": QUAKEFS.read_text(), "pr": PR_EDICT.read_text()}
    if "int FS_QuakeModeForGame (const char *dir);" not in QUAKEFS_H.read_text():
        sys.exit("FAIL: quakefs.h does not declare FS_QuakeModeForGame")
    with tempfile.TemporaryDirectory() as td:
        err = check(cc, srcs, td)
        if err:
            sys.exit("FAIL:\n" + err)
        missed = []
        for name, which, old, new, count in MUTANTS:
            if not check(cc, apply(srcs, which, old, new, count), td):
                missed.append(name)
        if missed:
            sys.exit("FAIL: mutants not caught: " + "; ".join(missed))
    print("PASS Quake modes switch at runtime and stay apart (#1176): %d mutants caught"
          % len(MUTANTS))


if __name__ == "__main__":
    main()
