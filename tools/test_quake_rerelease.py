#!/usr/bin/env python3
"""The 2021 rerelease's id1 runs every Quake mode (#1191, #1291).

The rerelease's id1 is one pak0.pak holding all four episodes; id's own pak0
is the shareware episode in every release up to 1.09.  So a pak0 holding
maps/e2m1.bsp is the rerelease's (engine/rust/src/quakefs.rs,
fs_quake_pak0_verdict).  Quake maps (#1175) runs Hexen II's gamecode on its
maps.  Pure Quake, crossover and the Quake player run its progs.dat, whose
`$' text, builtins and quad and pent lights the Quake VM has had since
#1291.  The refusal stays for a mode added later and not named in
fs_quake_rerelease_supports, so its machinery is still tested here, through
a sixth, unknown mode.

No rerelease data is on the dev box and none may be committed, so this builds
synthetic PAKs of each shape -- id's shareware pak0, a registered pak0 and
pak1, a pak0 of maps and palette alone, the rerelease's pak0 with and
without a progs.dat or a palette, Hexen II's pak0 --
and checks:

  - fs_quake_rerelease_supports and fs_quake_pak0_verdict, compiled from
    quakefs.rs with rustc, give every mode the right verdict on every PAK.
    The PAK's directory is read as fs_load_pack_file reads it, with the
    mode filter's renames (gfx/palette.lmp -> gfx/quakepal.lmp, progs.dat ->
    quake/progs.dat for the modes that run Quake's gamecode);
  - fs_quake_load takes its verdict from fs_quake_pak0_verdict, and FS_Init
    refuses -quakeprogs, -quakecross and -quakeplayer on a rerelease pak0
    by the same verdict;
  - the Quake player's link no longer needs an argument-free Quake
    SelectSpawnPoint: the rerelease's takes forceSpawn, and the call is
    routed to Hexen II's, which takes none;
  - M_QuakeModeUsable, compiled from menu.c against stubs, lets through on
    the rerelease exactly the modes FS_QuakeRereleaseSupports names (all
    four now, Quake maps alone before #1291), and the menu gates Enter and a
    saved path on it and says "not supported" where a mode does not run.

Every check is run against mutants of the sources too, and each mutant must
be caught.  Live verification with real rerelease data is still owed (#1191).
"""
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
MENU = ROOT / "engine/hexen2/menu.c"
QUAKEFS = ROOT / "engine/rust/src/quakefs.rs"
QUAKEFS_H = ROOT / "engine/h2shared/quakefs.h"
QPLAYER = ROOT / "engine/h2shared/pr_qplayer.h"


def function(text, signature):
    tail = r"[^{]*\{" if "fn " in signature else r"[^{;]*\{"
    start = re.search(re.escape(signature) + tail, text).start()
    brace = text.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def make_pak(path, names):
    """A real PACK file: each entry a few bytes of its own name."""
    data = b""
    entries = []
    for n in names:
        body = n.encode() + b"\n"
        entries.append((n.encode(), 12 + len(data), len(body)))
        data += body
    dirofs = 12 + len(data)
    directory = b"".join(struct.pack("<56sii", n, pos, size) for n, pos, size in entries)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(b"PACK" + struct.pack("<ii", dirofs, len(directory)) + data + directory)


SHAREWARE = ["maps/e1m1.bsp", "maps/start.bsp", "gfx/palette.lmp", "progs.dat",
             "sound/doors/meduse.wav", "progs/boss.mdl"]
# The rerelease folds episodes 2 to 4 (and their bosses) into pak0.
RERELEASE = SHAREWARE + ["maps/e2m1.bsp", "maps/e4m8.bsp", "maps/end.bsp",
                         "progs/oldone.mdl", "gfx/pop.lmp"]
FIXTURES = {
    "shareware/id1/PAK0.PAK": SHAREWARE,
    "registered/id1/PAK0.PAK": SHAREWARE,
    "registered/id1/PAK1.PAK": ["maps/e2m1.bsp", "maps/end.bsp", "gfx/pop.lmp"],
    "rerelease/id1/pak0.pak": RERELEASE,
    "noprogs/id1/pak0.pak": [n for n in RERELEASE if n != "progs.dat"],
    "mapsonly/id1/PAK0.PAK": [n for n in SHAREWARE if n != "progs.dat"],
    "hexen2/data1/pak0.pak": ["maps/demo1.bsp", "gfx/palette.lmp", "progs.dat"],
    "nopalette/id1/pak0.pak": [n for n in RERELEASE if n != "gfx/palette.lmp"],
}

# (pak0, mode) -> verdict.  OK 0, NOT_QUAKE 3, RERELEASE 4; modes are
# FS_QUAKE_MAPS 1, PROGS 2, CROSS 3, PLAYER 4, and 5, a mode added later
# that fs_quake_rerelease_supports does not name.
EXPECT = {
    "shareware": [0, 0, 0, 0, 0],
    "registered": [0, 0, 0, 0, 0],   # pak0 alone decides; pak1's E2M1 is not pak0's
    "rerelease": [0, 0, 0, 0, 4],
    "noprogs": [0, 3, 3, 3, 4],      # an unnamed mode reads "rerelease", never "not Quake"
    "mapsonly": [0, 3, 3, 3, 3],     # maps and palette: Quake maps only
    "hexen2": [3, 3, 3, 3, 3],
    "nopalette": [3, 3, 3, 3, 3],
}

RUST_MAIN = r"""
use std::ffi::CString;

// fs_load_pack_file's directory read and mode filter renames, for the names
// fs_quake_pak0_verdict asks about.
fn pak_names(path: &str, mode: c_int) -> Vec<CString> {
    let b = std::fs::read(path).unwrap();
    assert!(&b[..4] == b"PACK");
    let ofs = i32::from_le_bytes(b[4..8].try_into().unwrap()) as usize;
    let len = i32::from_le_bytes(b[8..12].try_into().unwrap()) as usize;
    let native = mode != FS_QUAKE_MAPS;
    b[ofs..ofs + len].chunks_exact(64).map(|e| {
        let n = &e[..56];
        let n = &n[..n.iter().position(|&c| c == 0).unwrap_or(56)];
        let n: &[u8] = if n == b"gfx/palette.lmp" {
            b"gfx/quakepal.lmp"
        } else if native && n == b"progs.dat" {
            b"quake/progs.dat"
        } else {
            n
        };
        CString::new(n).unwrap()
    }).collect()
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let mut out = String::new();
    for path in &args {
        let mut row = Vec::new();
        for mode in 1..=5 {
            let names = pak_names(path, mode);
            row.push(fs_quake_pak0_verdict(mode, |n| names.iter().any(|x| x.as_c_str() == n)).to_string());
        }
        out += &row.join(" ");
        out += "\n";
    }
    let sup: Vec<String> = (0..=5).map(|m| (fs_quake_rerelease_supports(m) as i32).to_string()).collect();
    out += &sup.join(" ");
    print!("{}", out);
}
"""

MENU_MAIN = r"""
#include <stdio.h>
typedef int qboolean;
#define true 1
#define false 0
#define FS_QUAKE_PROBE_OK 0
#define FS_QUAKE_PROBE_NOT_QUAKE 3
#define FS_QUAKE_PROBE_RERELEASE 4
typedef struct { const char *label, *desc, *game, *startmap; qboolean classes, skill, quakemenus; } quakemode_t;
static int probe;
static int M_QuakeProbe (void) { return probe; }
static int FS_QuakeModeForGame (const char *g)
{
	if (!g) return 0;
	switch (g[6]) { case 'p': return g[7] == 'u' ? 2 : 4; case 'c': return 3; case 'm': return 1; }
	return 0;
}
static int supported;	/* a mask of modes, as FS_QuakeRereleaseSupports might name */
static int FS_QuakeRereleaseSupports (int mode) { return (supported >> mode) & 1; }
%s
int main (void)
{
	static const quakemode_t modes[] = {
		{ 0, 0, "quake-pure" }, { 0, 0, "quake-cross" }, { 0, 0, "quake-player" }, { 0, 0, "quake-maps" } };
	int p, i, s;
	static const int probes[] = { FS_QUAKE_PROBE_OK, FS_QUAKE_PROBE_NOT_QUAKE, FS_QUAKE_PROBE_RERELEASE };
	static const int masks[] = { 1 << 1, (1 << 1) | (1 << 2) | (1 << 3) | (1 << 4) };
	for (s = 0; s < 2; s++)
	{
		supported = masks[s];
		for (p = 0; p < 3; p++)
		{
			probe = probes[p];
			for (i = 0; i < 4; i++)
				printf ("%%d", M_QuakeModeUsable (&modes[i]) ? 1 : 0);
			printf ("\n");
		}
	}
	return 0;
}
"""
# pure, cross, player, maps -- for OK, NOT_QUAKE, RERELEASE; first with Quake
# maps alone supported (as before #1291), then with all four (now)
MENU_EXPECT = "1111\n0000\n0001\n1111\n0000\n1111\n"


def consts(rs):
    out = []
    for name in ("FS_QUAKE_MAPS", "FS_QUAKE_PROGS", "FS_QUAKE_CROSS", "FS_QUAKE_PLAYER",
                 "FS_QUAKE_PROBE_OK", "FS_QUAKE_PROBE_NOT_QUAKE",
                 "FS_QUAKE_PROBE_RERELEASE"):
        m = re.search(r"const %s: c_int = \d+;" % name, rs)
        if not m:
            return None
        out.append(m.group(0))
    return "\n".join(out)


def run_rust(rs, td):
    try:
        pieces = [function(rs, "fn fs_quake_rerelease_supports("),
                  function(rs, "fn fs_quake_pak0_verdict(")]
    except (ValueError, AttributeError):
        return "fs_quake_rerelease_supports / fs_quake_pak0_verdict not found"
    c = consts(rs)
    if not c:
        return "the FS_QUAKE_* constants are not found"
    src = Path(td) / "verdict.rs"
    exe = Path(td) / "verdict"
    src.write_text("#![allow(dead_code, non_camel_case_types)]\nuse std::ffi::CStr;\ntype c_int = i32;\n"
                   + c + "\n" + "\n".join(pieces) + RUST_MAIN)
    r = subprocess.run([os.environ.get("RUSTC", "rustc"), "--edition=2021", "-o", str(exe), str(src)],
                       capture_output=True, text=True)
    if r.returncode:
        return "rustc failed:\n" + r.stdout + r.stderr
    order = list(EXPECT)
    paks = [str(Path(td) / "data" / next(k for k in FIXTURES if k.startswith(c + "/") and "PAK1" not in k))
            for c in order]
    r = subprocess.run([str(exe)] + paks, capture_output=True, text=True)
    if r.returncode:
        return "verdict harness failed:\n" + r.stdout + r.stderr
    lines = r.stdout.splitlines()
    errs = []
    for case, line in zip(order, lines):
        got = [int(x) for x in line.split()]
        if got != EXPECT[case]:
            errs.append("%s pak0: verdicts by mode %s, want %s" % (case, got, EXPECT[case]))
    if lines[-1] != "0 1 1 1 1 0":
        errs.append("modes that run on the rerelease (0..5): %s, want the four Quake modes (1..4)" % lines[-1])
    return "\n".join(errs) or None


def run_menu(cc, menu, td):
    try:
        usable = function(menu, "static qboolean M_QuakeModeUsable (const quakemode_t *m)")
    except (ValueError, AttributeError):
        return "M_QuakeModeUsable not found"
    src = Path(td) / "usable.c"
    exe = Path(td) / "usable"
    src.write_text(MENU_MAIN % usable)
    r = subprocess.run([cc, "-std=c99", "-Wall", "-Werror", "-o", str(exe), str(src)],
                       capture_output=True, text=True)
    if r.returncode:
        return "compile failed:\n" + r.stdout + r.stderr
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    if r.stdout != MENU_EXPECT:
        return "M_QuakeModeUsable (pure, cross, player, maps by OK/NOT_QUAKE/RERELEASE): %r, want %r" % (
            r.stdout, MENU_EXPECT)
    return None


def source_checks(src):
    errs = []
    rs, menu = src["rs"], src["menu"]
    try:
        load = function(rs, "unsafe fn fs_quake_load(")
        if "fs_quake_pak0_verdict(mode, |name| fs_quake_pack_has(pak, name))" not in load:
            errs.append("fs_quake_load does not take fs_quake_pak0_verdict's verdict")
        if load.index("fs_quake_pak0_verdict(") > load.index("fs_quake_add_siblings("):
            errs.append("fs_quake_load opens the siblings before pak0 is judged")
        init = rs[rs.index('pub unsafe extern "C" fn FS_Init()'):]
        cmd = init[init.index("let set = fs_quake_load_paks(path, mode);"):]
        cmd = cmd[:cmd.index("fs_quake_install(&set, mode, path);")]
        if not re.search(r"fs_quake_pak0_verdict\(mode, \|name\| fs_quake_pack_has\(set\.pak\[0\], name\)\)"
                         r"\s*== FS_QUAKE_PROBE_RERELEASE\s*\{\s*Sys_Error\(", cmd):
            errs.append("-quakeprogs/-quakecross/-quakeplayer take a rerelease pak0 from the command line")
        if 'pub unsafe extern "C" fn FS_QuakeRereleaseSupports(mode: c_int) -> c_int {\n' \
                '    fs_quake_rerelease_supports(mode) as c_int\n}' not in rs:
            errs.append("FS_QuakeRereleaseSupports is not fs_quake_rerelease_supports")
        probe = function(rs, 'pub unsafe extern "C" fn FS_QuakeProbe(')
        if "fs_quake_load(setting, FS_QUAKE_PROGS, &mut path)" not in probe:
            errs.append("FS_QuakeProbe no longer probes as a Quake-gamecode mode (the rerelease would read OK)")
    except (ValueError, AttributeError) as e:
        errs.append("quakefs.rs: %s" % e)
    # The Quake player routes Quake's SelectSpawnPoint call to Hexen II's,
    # and the rerelease's takes an argument (forceSpawn): only Hexen II's
    # may be required to take none, or -quakeplayer refuses the rerelease.
    if not re.search(r"if \(pr_functions\[qp_routes\.h2_spawnpoint\]\.numparms\)\s*Host_Error", src["qp"]) or \
            "q_spawnpoint].numparms" in src["qp"]:
        errs.append("-quakeplayer still needs an argument-free Quake SelectSpawnPoint, which the rerelease's is not")
    if "int FS_QuakeRereleaseSupports (int mode);" not in src["h"]:
        errs.append("quakefs.h does not declare FS_QuakeRereleaseSupports")

    try:
        text = function(menu, "static const char *M_QuakeProbeText (int probe)")
        if 'case FS_QUAKE_PROBE_RERELEASE:\treturn "2021 rerelease: not supported";' not in text:
            errs.append("the status line does not say an unsupported rerelease is not supported")
        draw = function(menu, "static void M_QuakeModes_Draw (void)")
        if not re.search(r'if \(probe == FS_QUAKE_PROBE_RERELEASE && !M_QuakeModeUsable \(m\)\)\s*'
                         r'M_PrintWhite \([^;]*"2021 rerelease: not supported"\);\s*else\s*'
                         r'M_Print \([^;]*m->desc\);', draw):
            errs.append("a mode the rerelease cannot run does not say `not supported'")
        key = function(menu, "static void M_QuakeModes_Key (int key)")
        if "if (!M_QuakeModeUsable (&quake_modes[quake_cursor - 1]))" not in key or \
                "M_QuakeProbe () != FS_QUAKE_PROBE_OK" in key:
            errs.append("Enter on a mode is not gated on M_QuakeModeUsable")
        edit = function(menu, "static void M_QuakeEditKey (int key)")
        if not re.search(r"if \(!M_QuakeModeUsable \(m\)\)\s*return;[^\n]*\n\s*quake_pending = -1;\s*"
                         r"M_QuakeEnter \(m\);", edit):
            errs.append("a saved path enters the pending mode without asking whether it runs")
        if not re.search(r"quake_modes\[quake_cursor - 1\]\.game &&\s*"
                         r"M_QuakeModeUsable \(&quake_modes\[quake_cursor - 1\]\)\)\s*return;", edit):
            errs.append("a saved path does not land on a mode the data runs")
    except (ValueError, AttributeError) as e:
        errs.append("menu.c: %s" % e)
    return errs


def check(cc, src, td):
    errs = source_checks(src)
    if errs:
        return "\n".join(errs)
    return run_menu(cc, src["menu"], td) or run_rust(src["rs"], td)


MUTANTS = [
    ("an unknown mode runs on the rerelease", "rs",
     "    matches!(mode, FS_QUAKE_MAPS | FS_QUAKE_PROGS | FS_QUAKE_CROSS | FS_QUAKE_PLAYER)\n}", "    true\n}", 1),
    ("no mode runs on the rerelease", "rs",
     "    matches!(mode, FS_QUAKE_MAPS | FS_QUAKE_PROGS | FS_QUAKE_CROSS | FS_QUAKE_PLAYER)\n}", "    false\n}", 1),
    ("only Quake maps runs on the rerelease (the old refusal)", "rs",
     "    matches!(mode, FS_QUAKE_MAPS | FS_QUAKE_PROGS | FS_QUAKE_CROSS | FS_QUAKE_PLAYER)\n}",
     "    mode == FS_QUAKE_MAPS\n}", 1),
    ("pure Quake refuses the rerelease", "rs",
     "matches!(mode, FS_QUAKE_MAPS | FS_QUAKE_PROGS | FS_QUAKE_CROSS | FS_QUAKE_PLAYER)",
     "matches!(mode, FS_QUAKE_MAPS | FS_QUAKE_CROSS | FS_QUAKE_PLAYER)", 1),
    ("crossover refuses the rerelease", "rs",
     "matches!(mode, FS_QUAKE_MAPS | FS_QUAKE_PROGS | FS_QUAKE_CROSS | FS_QUAKE_PLAYER)",
     "matches!(mode, FS_QUAKE_MAPS | FS_QUAKE_PROGS | FS_QUAKE_PLAYER)", 1),
    ("the Quake player refuses the rerelease", "rs",
     "matches!(mode, FS_QUAKE_MAPS | FS_QUAKE_PROGS | FS_QUAKE_CROSS | FS_QUAKE_PLAYER)",
     "matches!(mode, FS_QUAKE_MAPS | FS_QUAKE_PROGS | FS_QUAKE_CROSS)", 1),
    ("the rerelease is let through", "rs",
     '    if has(c"maps/e2m1.bsp") && !fs_quake_rerelease_supports(mode) {', "    if false {", 1),
    ("Quake maps refuses the rerelease too", "rs",
     '    if has(c"maps/e2m1.bsp") && !fs_quake_rerelease_supports(mode) {',
     '    if has(c"maps/e2m1.bsp") {', 1),
    ("a rerelease without progs.dat reads `not Quake'", "rs",
     '    if has(c"maps/e2m1.bsp") && !fs_quake_rerelease_supports(mode) {\n'
     '        return FS_QUAKE_PROBE_RERELEASE;\n    }\n'
     '    if mode != FS_QUAKE_MAPS && !has(c"quake/progs.dat") {\n'
     '        return FS_QUAKE_PROBE_NOT_QUAKE;\n    }\n',
     '    if mode != FS_QUAKE_MAPS && !has(c"quake/progs.dat") {\n'
     '        return FS_QUAKE_PROBE_NOT_QUAKE;\n    }\n'
     '    if has(c"maps/e2m1.bsp") && !fs_quake_rerelease_supports(mode) {\n'
     '        return FS_QUAKE_PROBE_RERELEASE;\n    }\n', 1),
    ("Hexen II's pak0 passes for Quake maps", "rs",
     '    if !has(c"maps/e1m1.bsp") || !has(c"gfx/quakepal.lmp") {', '    if !has(c"gfx/quakepal.lmp") {', 1),
    ("the Quake-gamecode modes stop needing progs.dat", "rs",
     '    if mode != FS_QUAKE_MAPS && !has(c"quake/progs.dat") {', "    if false {", 1),
    ("fs_quake_load ignores the verdict", "rs",
     "    let verdict = fs_quake_pak0_verdict(mode, |name| fs_quake_pack_has(pak, name));",
     "    let verdict = FS_QUAKE_PROBE_OK;", 1),
    ("the command line takes a rerelease for -quakeprogs", "rs",
     "            == FS_QUAKE_PROBE_RERELEASE\n        {\n            Sys_Error(",
     "            == -1\n        {\n            Sys_Error(", 1),
    ("the menu export says no", "rs",
     "    fs_quake_rerelease_supports(mode) as c_int\n}", "    0\n}", 1),
    ("the menu lets every mode run on the rerelease", "menu",
     "\t\t(probe == FS_QUAKE_PROBE_RERELEASE &&\n\t\t FS_QuakeRereleaseSupports (FS_QuakeModeForGame (m->game)));",
     "\t\t(probe == FS_QUAKE_PROBE_RERELEASE);", 1),
    ("the menu refuses the rerelease outright", "menu",
     "\treturn probe == FS_QUAKE_PROBE_OK ||\n\t\t(probe == FS_QUAKE_PROBE_RERELEASE &&",
     "\treturn probe == FS_QUAKE_PROBE_OK || (0 &&", 1),
    ("the menu lets a bad path through", "menu",
     "\treturn probe == FS_QUAKE_PROBE_OK ||", "\treturn probe != FS_QUAKE_PROBE_RERELEASE ||", 1),
    ("-quakeplayer needs Quake's SelectSpawnPoint argument-free again", "qp",
     "\tif (pr_functions[qp_routes.h2_spawnpoint].numparms)",
     "\tif (pr_functions[qp_routes.q_spawnpoint].numparms || pr_functions[qp_routes.h2_spawnpoint].numparms)", 1),
    ("-quakeplayer stops checking Hexen II's SelectSpawnPoint", "qp",
     "\tif (pr_functions[qp_routes.h2_spawnpoint].numparms)", "\tif (0)", 1),
    ("the status line still says Quake maps only", "menu",
     'return "2021 rerelease: not supported";', 'return "2021 rerelease: Quake maps only";', 1),
    ("an unsupported mode shows its usual line", "menu",
     "\t\tif (probe == FS_QUAKE_PROBE_RERELEASE && !M_QuakeModeUsable (m))",
     "\t\tif (0)", 1),
    ("Enter is gated on the old OK-only test", "menu",
     "\t\tif (!M_QuakeModeUsable (&quake_modes[quake_cursor - 1]))",
     "\t\tif (M_QuakeProbe () != FS_QUAKE_PROBE_OK)", 1),
    ("a saved path enters an unsupported pending mode", "menu",
     "\t\t\tif (!M_QuakeModeUsable (m))\n\t\t\t\treturn;", "\t\t\tif (0)\n\t\t\t\treturn;", 1),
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
    srcs = {"menu": MENU.read_text(), "rs": QUAKEFS.read_text(), "h": QUAKEFS_H.read_text(),
            "qp": QPLAYER.read_text()}
    with tempfile.TemporaryDirectory() as td:
        for rel, names in FIXTURES.items():
            make_pak(Path(td) / "data" / rel, names)
        err = check(cc, srcs, td)
        if err:
            sys.exit("FAIL:\n" + err)
        missed = []
        for name, which, old, new, count in MUTANTS:
            if not check(cc, apply(srcs, which, old, new, count), td):
                missed.append(name)
        if missed:
            sys.exit("FAIL: mutants not caught: " + "; ".join(missed))
    print("PASS the 2021 rerelease runs every Quake mode (#1191, #1291): %d mutants caught"
          % len(MUTANTS))


if __name__ == "__main__":
    main()
