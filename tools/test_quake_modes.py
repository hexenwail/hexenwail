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
  - Quake is found relative to the Hexen II folder (the basedir): an unset
    quake_path looks for <basedir>/id1 (then a store's install, which
    test_quake_store.py covers), a relative one is under the basedir,
    an absolute one is used as is.  fs_quake_path_kind is compiled from
    quakefs.rs with rustc, QuakePath_Relative (a path typed inside the
    basedir is saved relative) from menu.c;
  - New Game in each mode starts the map the table says, with or without the
    class menu;
  - every mode mounts pak0 and then pak1, pak2, ... from the same folder, as
    Ironwail's COM_AddGameDirectory does (#1185): either case, stopping at
    the first missing one, the later ones searched first.  fs_quake_scan,
    fs_quake_pak_name and fs_quake_pak0_dir are compiled from quakefs.rs with
    rustc and run against a real directory; leaving a mode unmounts them all;
    a registered set is told by id's pop.lmp and the menu says so; pak0 is
    judged before any sibling opens (which modes take the 2021 rerelease's
    all-in-one pak0 is test_quake_rerelease.py's, #1191).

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

MODES = {"FS_QUAKE_MAPS": 1, "FS_QUAKE_PROGS": 2, "FS_QUAKE_CROSS": 3, "FS_QUAKE_PLAYER": 4}


def function(text, signature):
    # The definition, not a forward declaration: its brace follows directly.
    # A Rust signature may run on (arguments, a return type) to its brace;
    # a C forward declaration stops at a semicolon first.
    tail = r"[^{]*\{" if "fn " in signature else r"[^{;]*\{"
    start = re.search(re.escape(signature) + tail, text).start()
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
    # (label, desc, game, startmap, classes, skill, quakemenus); the last is
    # test_quake_menus.py's (#1227)
    want = {"quake-pure": (2, '"start"', "false", "false"),
            "quake-cross": (3, '"e1m1"', "true", "false"),
            "quake-maps": (1, '"e1m1"', "true", "false"),
            "quake-player": (4, '"demo1"', "false", "true")}
    for g, (mode, startmap, classes, skill) in want.items():
        r = menu_games.get(g)
        if games.get(g) != mode:
            errs.append("%s is not mode %d in quakefs.rs" % (g, mode))
        if not r or len(r) != 7 or r[3:6] != [startmap, classes, skill]:
            errs.append("%s starts %s, want %s (classes %s, skill %s)" %
                        (g, r and r[3:6], startmap, classes, skill))

    # Reverse crossover's New Game asks Quake's skill, by Quake's names,
    # before demo1 (#1174); every other mode's path is unchanged.
    try:
        step = function(menu, "static qboolean M_QuakeSkillStep (void)")
        if "m->skill && FS_QuakeMode () == FS_QuakeModeForGame (m->game)" not in step:
            errs.append("the Quake skill step runs with no Quake PAK mounted")
        newgame = function(menu, "static void M_ConfirmAction (confirm_action_t action)")
        if not re.search(r"if \(map && !classes && M_QuakeSkillStep \(\)\)\s*\{\s*"
                         r"m_diff_quake = true;\s*m_enter_portals = 0;[^\n]*\n\s*M_Menu_Difficulty_f \(\);",
                         newgame):
            errs.append("New Game in Reverse crossover skips Quake's skill menu")
        if "m_diff_quake = false;" not in function(menu, "static void M_Menu_Class_f (void)"):
            errs.append("a Hexen II New Game after Reverse crossover shows Quake's skill names")
        if "QuakeSkillNames[i]" not in function(menu, "static void M_Difficulty_Draw (void)"):
            errs.append("the Quake skill step draws Hexen II's class titles")
        names = re.search(r"static const char \*QuakeSkillNames\[NUM_DIFFLEVELS\] =\s*\{(.*?)\};", menu, re.S)
        if not names or re.findall(r'"([^"]*)"', names.group(1)) != ["EASY", "NORMAL", "HARD", "NIGHTMARE"]:
            errs.append("Quake's skills are not Easy, Normal, Hard, Nightmare in order")
        if not re.search(r"case K_ESCAPE:\s*if \(m_diff_quake\)\s*M_Menu_SinglePlayer_f \(\);",
                         function(menu, "static void M_Difficulty_Key (int key)")):
            errs.append("Escape from Quake's skill menu opens the class menu")
    except ValueError as e:
        errs.append("Quake skill step: %s" % e)

    # The server follows the mount, not the command line.
    for name, text in (("pr_edict.c", pr), ("menu.c", menu)):
        if re.search(r'COM_CheckParm\s*\(\s*"-quake', text):
            errs.append("%s reads a -quake* switch; use FS_QuakeMode()" % name)
    init = rs[rs.index("pub unsafe extern \"C\" fn FS_Init()"):]
    before_init = rs[:rs.index("pub unsafe extern \"C\" fn FS_Init()")]
    if re.search(r'(?:COM_CheckParm|parm|has)\(c"-quake', before_init):
        errs.append("quakefs.rs reads a -quake* switch outside FS_Init")
    # -quakeplayer plays in quake-player/, as the menu row does, unless
    # -game/-mod name a gamedir; only the registered game switches (#1232).
    if not re.search(r"if i == 0\s*&& !crate::HWSV\s*"
                     r"&& FS_QUAKE_STARTUP_MODE == FS_QUAKE_PLAYER\s*"
                     r"&& \(gameflags & \(GAME_REGISTERED \| GAME_REGISTERED_OLD\)\) != 0\s*\{\s*"
                     r"FS_Gamedir\(fs_quake_game_for_mode\(FS_QUAKE_PLAYER\)\.as_ptr\(\)\);", init):
        errs.append("-quakeplayer from the command line stays in data1")
    elif init.index("FS_Gamedir(fs_quake_game_for_mode(FS_QUAKE_PLAYER)") < init.index("FS_QUAKE_STARTUP_MODE = mode;"):
        errs.append("-quakeplayer picks its gamedir before the mode is known")
    if "FS_QuakeMode () != FS_QUAKE_PROGS && FS_QuakeMode () != FS_QUAKE_CROSS" not in pr:
        errs.append("PR_UseQuakeProgs no longer asks FS_QuakeMode")
    if "cross = quake && FS_QuakeMode () == FS_QUAKE_CROSS" not in pr:
        errs.append("PR_LoadProgs picks crossover some other way")

    # Host_Game_f's order.
    try:
        body = function(rs, "unsafe extern \"C\" fn Host_Game_f()")
        order = [body.index("fs_quake_open("), body.index("reset_client()"),
                 body.index("fs_unwind_searchpaths(FS_BASE_NOMP_SEARCHPATHS"),
                 body.index("fs_quake_install(&qpaks"), body.index("reload_client()")]
        if order != sorted(order):
            errs.append("Host_Game_f: open PAK < reset < unwind < install < reinit is broken")
        if "fs_quake_restore_startup()" not in body:
            errs.append("Host_Game_f no longer restores the command line's mount")
        if not re.search(r"if qpaks\.count == 0 \{\s*return;", body):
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
            not re.search(r"row = M_QuakeHover \(\);\s*if \(row < 0\)\s*return true;", qpress):
        errs.append("a click while typing, or off every row, still acts")

    # Quake beside data1: every lookup goes through fs_quake_locate, which
    # reads an unset or relative quake_path against the basedir.
    try:
        locate = function(rs, "unsafe fn fs_quake_locate(setting: *const c_char, out: &mut [c_char; MAX_OSPATH]) -> bool")
        if locate.count("FS_GetBasedir()") != 1:
            errs.append("a relative quake_path is not read against the basedir")
        if "fs_quake_default_dirs(&mut dirs)" not in locate:
            errs.append("an unset quake_path no longer probes the default install dirs")
        # The candidates themselves, and their order after the basedir's
        # id1, are tools/test_quake_store.py's (#1186).
        defaults = function(rs, "unsafe fn fs_quake_default_dirs(")
        if "quakestore::candidates(FS_GetBasedir()," not in defaults:
            errs.append("an unset quake_path no longer looks for <basedir>/id1")
        if not re.search(r"FS_QUAKE_PATH_RELATIVE => \{[^}]*fs_quake_find\(dir\.as_ptr\(\), out\)", locate):
            errs.append("a relative quake_path is looked up as given (the cwd)")
        load = function(rs, "unsafe fn fs_quake_load(")
        if "fs_quake_locate(setting, out)" not in load:
            errs.append("fs_quake_load skips the basedir rules")
        if "fs_quake_locate(Cvar_VariableString(" not in function(rs, "unsafe fn fs_quake_mount_current("):
            errs.append("re-entering a mode compares against the wrong path")
    except (ValueError, AttributeError) as e:
        errs.append("fs_quake_locate: %s" % e)
    if 'Cvar_Set ("quake_path", QuakePath_Relative (quake_edit, FS_GetBasedir ()));' not in menu:
        errs.append("a path typed inside the Hexen II folder is saved absolute")
    if "quake_found[0] ? quake_found" not in function(menu, "static void M_QuakeModes_Draw (void)"):
        errs.append("the menu hides the id1 it found by itself")

    # PAK1 and later (#1185).
    try:
        install = function(rs, "unsafe fn fs_quake_install(")
        append = function(rs, "fn append_paks<")
        if "startup::append_paks(" not in install or "&set.pak[..set.count]" not in install or not re.search(r"for &pak in packs\.iter\(\)\.rev\(\) \{", append):
            errs.append("fs_quake_install does not put the last PAK first (pak1 must override pak0)")
        if "(*tail).next = search;" not in install or "tail = append(tail, pak);" not in append:
            errs.append("fs_quake_install does not chain every PAK at the tail")
        unmount = function(rs, "unsafe fn fs_quake_unmount(")
        retain = function(rs, "fn retain_base<")
        if "startup::retain_base(" not in unmount or "break;" in retain or "continue;" not in retain:
            errs.append("fs_quake_unmount stops after one PAK; leaving a mode must unmount all")
        load = function(rs, "unsafe fn fs_quake_load(")
        if load.index("fs_quake_add_siblings(&mut set, out.as_ptr(), mode)") < load.index("fs_quake_pak0_verdict("):
            errs.append("fs_quake_load opens the siblings before pak0 is checked")
        # Which modes take the rerelease's pak0 is test_quake_rerelease.py's.
        if "fs_quake_pak0_verdict(mode, |name| unsafe { fs_quake_pack_has(pak, name) })" not in load:
            errs.append("fs_quake_load no longer judges pak0 (the 2021 rerelease is let through)")
        siblings = function(rs, "unsafe fn fs_quake_add_siblings(")
        if "fs_quake_pak0_dir(bytes)" not in siblings or "fs_quake_scan(FS_QUAKE_MAX_PAKS" not in siblings:
            errs.append("fs_quake_add_siblings skips the pak0 rule or the scan")
        if "fs_quake_load_paks(FS_QUAKE_STARTUP_PAK" not in function(rs, "unsafe fn fs_quake_restore_startup("):
            errs.append("leaving a menu mode restores -quakemaps without its PAK1")
        if "let set = unsafe { fs_quake_load_paks(path, mode) };" not in rs[rs.index('pub unsafe extern "C" fn FS_Init()'):]:
            errs.append("-quakemaps <pak0> no longer mounts its PAK1")
        reg = function(rs, "unsafe fn fs_quake_registered(")
        check = function(rs, "fn registered<")
        if 'c"quake/gfx/pop.lmp"' not in reg or "startup::registered(" not in reg or "POP[i] == big_short(check[i])" not in check:
            errs.append("registered Quake is no longer id's pop.lmp, byte for byte")
        if "FS_QUAKE_REGISTERED = fs_quake_registered(set);" not in install or \
                "FS_QUAKE_REGISTERED = false;" not in unmount:
            errs.append("FS_QuakeRegistered does not follow the mount")
        probe = function(rs, 'pub unsafe extern "C" fn FS_QuakeProbe(')
        if "*is_registered = fs_quake_registered(&set)" not in probe or "fs_quake_free_paks(&mut set)" not in probe:
            errs.append("FS_QuakeProbe no longer reports registered, or leaks the set")
    except (ValueError, AttributeError) as e:
        errs.append("PAK1: %s" % e)
    if "&quake_registered);" not in function(menu, "static int M_QuakeProbe (void)"):
        errs.append("the menu does not ask whether Quake is registered")
    probe_text = function(menu, "static const char *M_QuakeProbeText (int probe)")
    found_text = function(menu, "static const char *M_QuakeFoundText (void)")
    if "case FS_QUAKE_PROBE_OK:\t\treturn M_QuakeFoundText ();" not in probe_text or \
            "\tif (quake_registered)\n" not in found_text or '"Found Quake (registered)"' not in found_text:
        errs.append("the menu does not say a registered install is registered")
    if "case FS_QUAKE_PROBE_RERELEASE:" not in probe_text:
        errs.append("the menu calls the rerelease `not Quake's PAK0.PAK'")

    # The Mods menu.
    scan = function(menu, "static void M_Mods_ScanRoot (const char *root)")
    if "FS_QuakeModeForGame(alldirs[i]) != FS_QUAKE_NONE" not in scan:
        errs.append("the Mods scan lists the Quake modes' gamedirs as mods")
    if 'if (!q_strcasecmp(alldirs[i], "id1"))\n\t\t\tcontinue;' not in scan:
        errs.append("Quake's id1 beside data1 shows up as a Hexen II mod")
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
static const char *parse_as (const char *in, const char *name)
{
	static char buf[512];
	strcpy (buf, in);
	return QuakePath_ParseLine (buf, name);
}
#define parse(in) parse_as (in, "quake_path")
#define REL(p, b, want) do { const char *r = QuakePath_Relative (p, b); \
	CHECK (!strcmp (r, want), "QuakePath_Relative (" #p ", " #b ")"); } while (0)
int main (void)
{
	const char *v;
	REL ("/games/hexen2/id1", "/games/hexen2", "id1");
	REL ("/games/hexen2/id1/PAK0.PAK", "/games/hexen2/", "id1/PAK0.PAK");
	REL ("/games/hexen2sot/id1", "/games/hexen2", "/games/hexen2sot/id1");
	REL ("/games/quake/id1", "/games/hexen2", "/games/quake/id1");
	REL ("/games/hexen2/", "/games/hexen2", "/games/hexen2/");
	REL ("/games/hexen2", "/games/hexen2", "/games/hexen2");
	REL ("id1", "/games/hexen2", "id1");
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
	/* the same file keeps quake_flavor (Ironwail's ChooseQuakeFlavor) */
	v = parse_as ("quake_flavor \"remastered\"\n", "quake_flavor");
	CHECK (v && !strcmp (v, "remastered"), "a quake_flavor line reads back");
	CHECK (!parse_as ("quake_flavor \"remastered\"\n", "quake_path"), "quake_flavor read as quake_path");
	CHECK (!parse_as ("quake_path \"/x\"\n", "quake_flavor"), "quake_path read as quake_flavor");
	CHECK (!parse_as ("quake_flavorx \"original\"", "quake_flavor"), "a longer name read as quake_flavor");
	return fails != 0;
}
"""


RUST_MAIN = r"""
fn main() {
    let cases: [(&[u8], i32); 10] = [
        (b"", FS_QUAKE_PATH_UNSET),
        (b"id1", FS_QUAKE_PATH_RELATIVE),
        (b"id1/PAK0.PAK", FS_QUAKE_PATH_RELATIVE),
        (b"../quake/id1", FS_QUAKE_PATH_RELATIVE),
        (b"/games/quake/id1", FS_QUAKE_PATH_ABSOLUTE),
        (b"C:\\Quake\\ID1", FS_QUAKE_PATH_ABSOLUTE),
        (b"c:/quake", FS_QUAKE_PATH_ABSOLUTE),
        (b"\\\\server\\quake", FS_QUAKE_PATH_ABSOLUTE),
        (b"1:/x", FS_QUAKE_PATH_RELATIVE),
        (b"quake:id1", FS_QUAKE_PATH_RELATIVE),
    ];
    let mut fails = 0;
    for (input, want) in cases {
        let got = fs_quake_path_kind(input);
        if got != want {
            println!("FAIL: fs_quake_path_kind({:?}) = {}, want {}",
                     String::from_utf8_lossy(input), got, want);
            fails += 1;
        }
    }
    std::process::exit(if fails == 0 { 0 } else { 1 });
}
"""


SCAN_MAIN = r"""
use std::path::Path;

fn name(n: usize, upper: bool) -> String {
    let mut out = [0u8; 16];
    let len = fs_quake_pak_name(n, upper, &mut out);
    String::from_utf8(out[..len].to_vec()).unwrap()
}

// A folder holding `files`, scanned as the engine scans it; `unusable` files
// exist but fail to load.  The PAKs mounted after pak0, in order, and the
// index the scan stopped at.
fn scan(root: &Path, case: &str, files: &[&str], unusable: &[&str], max: usize) -> (Vec<String>, usize) {
    let dir = root.join(case);
    std::fs::create_dir_all(&dir).unwrap();
    for f in files {
        std::fs::write(dir.join(f), b"PACK").unwrap();
    }
    let mut mounted = Vec::new();
    let stop = fs_quake_scan(max, |n| {
        let s = String::from_utf8(n.to_vec()).unwrap();
        if !dir.join(&s).is_file() {
            return QuakeScan::Missing;
        }
        if unusable.contains(&s.as_str()) {
            return QuakeScan::Unusable;
        }
        mounted.push(s);
        QuakeScan::Mounted
    });
    (mounted, stop)
}

fn main() {
    let root = Path::new(&std::env::args().nth(1).unwrap()).to_path_buf();
    let mut fails = 0;
    let mut check = |ok: bool, what: &str| {
        if !ok {
            println!("FAIL: {}", what);
            fails += 1;
        }
    };
    check(name(1, false) == "pak1.pak" && name(1, true) == "PAK1.PAK", "pak1 names");
    check(name(10, false) == "pak10.pak" && name(123, true) == "PAK123.PAK", "multi-digit names");

    let (m, stop) = scan(&root, "shareware", &["PAK0.PAK"], &[], 16);
    check(m.is_empty() && stop == 1, "shareware: nothing after PAK0");
    let (m, _) = scan(&root, "registered", &["PAK0.PAK", "PAK1.PAK"], &[], 16);
    check(m == ["PAK1.PAK"], "registered CD case: PAK1.PAK");
    let (m, _) = scan(&root, "lower", &["pak0.pak", "pak1.pak", "pak2.pak"], &[], 16);
    check(m == ["pak1.pak", "pak2.pak"], "lower case: pak1, pak2 in order");
    let (m, stop) = scan(&root, "mixed", &["PAK0.PAK", "pak1.pak", "PAK2.PAK", "pak4.pak"], &[], 16);
    check(m == ["pak1.pak", "PAK2.PAK"] && stop == 3, "mixed case, and a missing pak3 stops before pak4");
    let (m, _) = scan(&root, "both", &["pak0.pak", "pak1.pak", "PAK1.PAK"], &[], 16);
    check(m == ["pak1.pak"], "both cases of one index: lower only, once");
    let (m, _) = scan(&root, "unusable", &["pak0.pak", "pak1.pak", "pak2.pak", "pak3.pak"], &["pak2.pak"], 16);
    check(m == ["pak1.pak", "pak3.pak"], "an unusable pak2 is skipped, not a stop");
    let many: Vec<String> = (0..20).map(|n| name(n, false)).collect();
    let many: Vec<&str> = many.iter().map(|s| s.as_str()).collect();
    let (m, stop) = scan(&root, "many", &many, &[], 16);
    check(m.len() == 15 && m[14] == "pak15.pak" && stop == 16, "at most pak0..pak15");

    check(fs_quake_pak0_dir(b"/q/id1/PAK0.PAK") == Some(7), "a pak0 path's folder");
    check(fs_quake_pak0_dir(b"C:\\Quake\\ID1\\pak0.pak") == Some(13), "a Windows pak0 path");
    check(fs_quake_pak0_dir(b"Pak0.Pak") == Some(0), "a bare pak0, any case");
    check(fs_quake_pak0_dir(b"/q/id1/quake.pak") == None, "a PAK by another name is mounted alone");
    check(fs_quake_pak0_dir(b"/q/id1/pak01.pak") == None, "pak01 is not pak0");
    check(fs_quake_pak0_dir(b"/q/xpak0.pak") == None, "xpak0 is not pak0");
    std::process::exit(if fails == 0 { 0 } else { 1 });
}
"""


def run_scan(rs, td):
    try:
        pieces = [function(rs, "fn fs_quake_pak_name("), function(rs, "enum QuakeScan"),
                  function(rs, "fn fs_quake_scan("), function(rs, "fn fs_quake_pak0_dir(")]
    except (ValueError, AttributeError):
        return "the PAK scan helpers are not found"
    src = Path(td) / "scan.rs"
    exe = Path(td) / "scan"
    src.write_text("#![allow(dead_code)]\n" + pieces[0] + "\n#[derive(Clone, Copy, PartialEq, Debug)]\n"
                   + "\n".join(pieces[1:]) + SCAN_MAIN)
    r = subprocess.run([os.environ.get("RUSTC", "rustc"), "--edition=2021", "-o", str(exe), str(src)],
                       capture_output=True, text=True)
    if r.returncode:
        return "rustc failed:\n" + r.stdout + r.stderr
    dirs = Path(td) / "paks"
    subprocess.run(["rm", "-rf", str(dirs)])
    dirs.mkdir()
    r = subprocess.run([str(exe), str(dirs)], capture_output=True, text=True)
    return (r.stdout or "PAK scan failed") if r.returncode else None


def run_kind(rs, td):
    m = re.search(r"const FS_QUAKE_PATH_UNSET: i32 = 0;.*?\nfn fs_quake_path_kind\(setting: &\[u8\]\) -> i32 \{.*?\n\}\n", rs, re.S)
    if not m:
        return "fs_quake_path_kind not found"
    src = Path(td) / "kind.rs"
    exe = Path(td) / "kind"
    src.write_text("#![allow(dead_code)]\n" + m.group(0) + RUST_MAIN)
    r = subprocess.run([os.environ.get("RUSTC", "rustc"), "--edition=2021", "-o", str(exe), str(src)],
                       capture_output=True, text=True)
    if r.returncode:
        return "rustc failed:\n" + r.stdout + r.stderr
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    return (r.stdout or "path kinds failed") if r.returncode else None


def run_parser(cc, menu, td):
    parse = function(menu, "static const char *QuakePath_ParseLine (char *line, const char *name)")
    relative = function(menu, "static const char *QuakePath_Relative (const char *path, const char *basedir)")
    src = Path(td) / "parse.c"
    exe = Path(td) / "parse"
    src.write_text("#include <string.h>\n" + parse + relative + PROGRAM_MAIN)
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
    return run_parser(cc, src["menu"], td) or run_kind(src["rs"], td) or run_scan(src["rs"], td)


MUTANTS = [
    ("the menu names a gamedir quakefs.rs does not", "menu",
     '"quake-maps",\t"e1m1"', '"quake-map",\t"e1m1"', 1),
    ("pure Quake starts on e1m1", "menu",
     '"quake-pure",\t"start"', '"quake-pure",\t"e1m1"', 1),
    ("crossover skips the class menu", "menu",
     '"quake-cross",\t"e1m1",\t\ttrue', '"quake-cross",\t"e1m1",\t\tfalse', 1),
    ("modes swapped in quakefs.rs", "rs",
     '(c"quake-cross", FS_QUAKE_CROSS)', '(c"quake-cross", FS_QUAKE_PROGS)', 1),
    ("the Quake player mode (#1174) loses its gamedir", "rs",
     '    (c"quake-player", FS_QUAKE_PLAYER),\n', '', 1),
    ("the Quake player mode starts on a Quake map", "menu",
     '"quake-player",\t"demo1"', '"quake-player",\t"e1m1"', 1),
    ("the Quake player mode asks for a Hexen II class", "menu",
     '"quake-player",\t"demo1",\tfalse', '"quake-player",\t"demo1",\ttrue', 1),
    ("the Quake player mode starts demo1 without asking the skill", "menu",
     '"demo1",\tfalse,\ttrue,', '"demo1",\tfalse,\tfalse,', 1),
    ("pure Quake asks the skill before its own skill hub", "menu",
     '"start",\tfalse,\tfalse,', '"start",\tfalse,\ttrue,', 1),
    ("New Game never opens the Quake skill step", "menu",
     "if (map && !classes && M_QuakeSkillStep ())", "if (map && !classes && 0)", 1),
    ("the Quake skill step ignores a missing PAK", "menu",
     "return m && m->skill && FS_QuakeMode () == FS_QuakeModeForGame (m->game);",
     "return m && m->skill;", 1),
    ("the Quake skill step goes to the mission pack opening", "menu",
     "\t\t\t\tm_enter_portals = 0;\t/* demo1", "\t\t\t\t/* demo1", 1),
    ("a class New Game keeps Quake's skill names", "menu",
     "\tclass_flag = 0;\n\tm_diff_quake = false;\n", "\tclass_flag = 0;\n", 1),
    ("Quake's hardest skill is misnamed", "menu",
     '\t"NIGHTMARE"\n', '\t"LORD"\n', 1),
    ("Escape from Quake's skill menu opens the class menu", "menu",
     "\t\tif (m_diff_quake)\n\t\t\tM_Menu_SinglePlayer_f ();\n\t\telse\n\t\t\tM_Menu_Class_f ();",
     "\t\tM_Menu_Class_f ();", 1),
    ("-quakeplayer stays in data1 (#1232)", "rs",
     "FS_Gamedir(fs_quake_game_for_mode(FS_QUAKE_PLAYER).as_ptr());", ";", 1),
    ("-quakeplayer overrides -game (#1232)", "rs",
     "        if i == 0\n            && !crate::HWSV\n            && FS_QUAKE_STARTUP_MODE == FS_QUAKE_PLAYER",
     "        if !crate::HWSV\n            && FS_QUAKE_STARTUP_MODE == FS_QUAKE_PLAYER", 1),
    ("-quakeplayer skips the registered gate (#1232)", "rs",
     "            && FS_QUAKE_STARTUP_MODE == FS_QUAKE_PLAYER\n            && (gameflags & (GAME_REGISTERED | GAME_REGISTERED_OLD)) != 0\n",
     "            && FS_QUAKE_STARTUP_MODE == FS_QUAKE_PLAYER\n", 1),
    ("-quakecross moves out of data1 too (#1232)", "rs",
     "&& FS_QUAKE_STARTUP_MODE == FS_QUAKE_PLAYER", "&& FS_QUAKE_STARTUP_MODE != FS_QUAKE_NONE", 1),
    ("the server reads the command line again", "pr",
     "if (FS_QuakeMode () != FS_QUAKE_PROGS && FS_QuakeMode () != FS_QUAKE_CROSS)",
     'if (!COM_CheckParm("-quakeprogs") && !COM_CheckParm("-quakecross"))', 1),
    ("crossover chosen from the command line", "pr",
     "cross = quake && FS_QuakeMode () == FS_QUAKE_CROSS",
     'cross = quake && COM_CheckParm ("-quakecross")', 1),
    ("the PAK is mounted before the reset", "rs",
     "        if qmode != FS_QUAKE_NONE {\n            fs_quake_install(&qpaks, qmode, qpath.as_ptr());\n        } else {\n            fs_quake_restore_startup();\n        }\n",
     "        fs_quake_restore_startup();\n", 1),
    ("a bad path switches anyway", "rs",
     "        if qpaks.count == 0 {\n            return;\n        }\n",
     "", 1),
    ("the scan lists mode gamedirs", "menu",
     "\t\tif (FS_QuakeModeForGame(alldirs[i]) != FS_QUAKE_NONE)\n\t\t\tcontinue;\n", "", 1),
    ("-game quake-cross stays without its PAK", "rs",
     "    if unsafe { q_strcasecmp(names.as_ptr(), current.as_ptr()) == 0\n        && fs_quake_mount_current(dir)\n",
     "    if unsafe { q_strcasecmp(names.as_ptr(), current.as_ptr()) == 0\n", 1),
    ("the menu skips the current gamedir", "menu",
     "\tm_entersound = true;\n\t/* Even when",
     "\tm_entersound = true;\n\tif (!q_strcasecmp (fs_gamedir_nopath, m->game))\n\t\treturn;\n\t/* Even when", 1),
    ("New Game ignores the mount", "menu",
     "\tif (m && FS_QuakeMode () != FS_QuakeModeForGame (m->game))\n\t\tm = NULL;\n", "", 1),
    ("a click uses the stale hover", "menu",
     "\tif (m_state == m_quakemodes)\n\t\treturn M_QuakeModes_MousePress ();\n", "", 1),
    ("a click off every row acts", "menu",
     "\tif (row < 0)\n\t\treturn true;\n", "\tif (row < 0)\n\t\trow = quake_cursor;\n", 1),
    ("a drive letter is read as relative", "rs",
     "        [drive, b':', ..] if drive.is_ascii_alphabetic() => FS_QUAKE_PATH_ABSOLUTE,\n", "", 1),
    ("a backslash root is read as relative", "rs",
     "[b'/' | b'\\\\', ..]", "[b'/', ..]", 1),
    ("an empty path is read as relative", "rs",
     "        [] => FS_QUAKE_PATH_UNSET,\n", "", 1),
    ("an unset path looks in the cwd", "rs",
     "quakestore::candidates(FS_GetBasedir(),", "quakestore::candidates(c\".\".as_ptr(),", 1),
    ("an unset path probes nothing", "rs",
     "            let count = fs_quake_default_dirs(&mut dirs);", "            let count = 0;", 1),
    ("a relative path is looked up from the cwd", "rs",
     "            (n as usize) < MAX_OSPATH && fs_quake_find(dir.as_ptr(), out)",
     "            (n as usize) < MAX_OSPATH && fs_quake_find(setting, out)", 1),
    ("the probe ignores the basedir", "rs",
     "    if !unsafe { fs_quake_locate(setting, out) } {", "    if !unsafe { fs_quake_find(setting, out) } {", 1),
    ("id1 is listed as a mod", "menu",
     '\t\tif (!q_strcasecmp(alldirs[i], "id1"))\n\t\t\tcontinue;\n', "", 1),
    ("a typed path is saved absolute", "menu",
     'Cvar_Set ("quake_path", QuakePath_Relative (quake_edit, FS_GetBasedir ()));',
     'Cvar_Set ("quake_path", quake_edit);', 1),
    ("a sibling folder is cut as if inside", "menu",
     "\tif ((path[n] != '/' && path[n] != '\\\\') || !path[n + 1])\n\t\treturn path;\n", "", 1),
    ("the parser accepts a prefix", "menu",
     "\tif (strncmp (p, name, len) || (p[len] != ' ' && p[len] != '\\t'))",
     "\tif (strncmp (p, name, len))", 1),
    ("the parser accepts an unterminated value", "menu",
     "\tend = strchr (p, '\\\"');\n\tif (!end)\n\t\treturn NULL;\n\t*end = '\\0';",
     "\tend = strchr (p, '\\\"');\n\tif (end)\n\t\t*end = '\\0';", 1),
    # PAK1 and later (#1185).
    ("pak0 overrides pak1 (no reverse)", "rs",
     "for &pak in packs.iter().rev() {", "for &pak in packs.iter() {", 1),
    ("only one PAK is chained", "rs",
     "            tail = append(tail, pak);\n", "            append(tail, pak);\n", 1),
    ("leaving a mode unmounts only pak0", "rs",
     "                remove(link);\n                continue;\n",
     "                remove(link);\n                break;\n", 1),
    ("a missing PAK no longer stops the scan", "rs",
     "        if !found {\n            break;\n        }\n", "", 1),
    ("an unusable PAK stops the scan", "rs",
     "            if open(&name[..len]) != QuakeScan::Missing {",
     "            if open(&name[..len]) == QuakeScan::Mounted {", 1),
    ("upper case PAK1.PAK is not tried", "rs",
     "        for upper in [false, true] {", "        for upper in [false] {", 1),
    ("the scan starts at pak0 again", "rs",
     "    let mut n = 1;\n    while n < max {", "    let mut n = 0;\n    while n < max {", 1),
    ("pak10 is named pak01", "rs",
     "        out[3 + i] = digits[len - 1 - i];", "        out[3 + i] = digits[i];", 1),
    ("any PAK's folder is scanned", "rs",
     '    if path[cut..].eq_ignore_ascii_case(b"pak0.pak") {', "    if true {", 1),
    ("pak0 is matched in one case only", "rs",
     '    if path[cut..].eq_ignore_ascii_case(b"pak0.pak") {', '    if &path[cut..] == b"pak0.pak" {', 1),
    ("a backslash path is not split", "rs",
     "rposition(|&c| c == b'/' || c == b'\\\\')", "rposition(|&c| c == b'/')", 1),
    ("the menu mode skips the siblings", "rs",
     "    unsafe { fs_quake_add_siblings(&mut set, out.as_ptr(), mode) };\n", "", 1),
    ("-quakemaps mounts pak0 alone", "rs",
     "        let set = unsafe { fs_quake_load_paks(path, mode) };",
     "        let mut set = QuakePaks::none();\n        set.pak[0] = unsafe { fs_load_pack_file(path, 0, 0, mode, None) };\n        set.count = (!set.pak[0].is_null()) as usize;", 1),
    ("registered is any pop.lmp", "rs",
     " && (0..128).all(|i| POP[i] == big_short(check[i]))", "", 1),
    ("the probe never reports registered", "rs",
     "        *is_registered = fs_quake_registered(&set) as c_int;", "        *is_registered = 0;", 1),
    ("FS_QuakeRegistered outlives the mount", "rs",
     "    FS_QUAKE_REGISTERED = false;\n", "", 1),
    ("the rerelease is let through", "rs",
     "    let verdict = fs_quake_pak0_verdict(mode, |name| unsafe { fs_quake_pack_has(pak, name) });",
     "    let verdict = FS_QUAKE_PROBE_OK;", 1),
    ("the menu hides registered", "menu",
     "\tif (quake_registered)\n\t{\n\t\tswitch (quake_from)", "\tif (0)\n\t{\n\t\tswitch (quake_from)", 1),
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
