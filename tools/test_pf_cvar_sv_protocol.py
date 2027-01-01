#!/usr/bin/env python3
"""cvar("sv_protocol") is 2026 to Hexen II game code (GitHub #731).

jsHexen2's progs send their level-up message (jsp_levelup: "centerprint"
plus "logprint", client commands since #748) only when
cvar("sv_protocol") == 2026, jsHexen2's protocol number meaning "the client
has these commands".  The gate is LevelUpText's, in stats.hc of
gamecode/hc/h2, gamecode/hc/portals and the sv_gamecode 3 variant
(gamecode/vendor/jsHexen2-progs).  In this engine sv_protocol is a console
command, not a cvar, so the builtin read 0 and the message never showed.
The maintainer decided on 2026-12-12 that the engine reports 2026.

This compiles the real PF_cvar out of engine/h2shared/pr_cmds.c twice,
as the Hexen II server and as hwsv (-DH2W -DSERVERONLY), against a stub
Cvar_VariableValue that records every name it is asked for, and checks:

  * Hexen II: the 2026 probe follows the recipient's prespawn capability,
    independent of the wire protocol; stock clients get Raven's text;
  * both movement probes follow jsp_monstermovement in Hexen II only;
  * every other name, "SV_PROTOCOL" and "sv_protocolx" included, is
    Cvar_VariableValue's answer, exactly as before;
  * hwsv: cvar("sv_protocol") is Cvar_VariableValue's answer (HexenWorld's
    progs never ask, and our client's HexenWorld path runs only signon
    stufftext, so the commands could not arrive anyway);

and pins (source checks):

  * sv_main_init.rs still registers sv_protocol once, as the command with
    its own handler (sv_protocol_f), and nothing in the engine registers a
    cvar named "sv_protocol" (Cvar_RegisterVariable would refuse it beside
    the command; a second definition is the wrong fix);
  * PR_JSHEXEN2_PROTOCOL is the number every gamecode tree's gate compares
    against (the vendor tree when its submodule is checked out).

Every run also applies a list of mutations in memory and requires each to
be caught (a mutant that no longer compiles counts as missed), plus a
control that must still pass, so a check that has gone blind fails here.

Stock python3 and a C compiler; compatibility.yml.

  python3 tools/test_pf_cvar_sv_protocol.py
"""
from pathlib import Path
import re
import shutil
import subprocess
import argparse
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FILES = {
    "prcmds": ROOT / "engine/h2shared/pr_cmds.c",
    "svinit": ROOT / "engine/rust/src/sv_main_init.rs",
    "h2stats": ROOT / "gamecode/hc/h2/stats.hc",
    "ptstats": ROOT / "gamecode/hc/portals/stats.hc",
}
VENDOR = ROOT / "gamecode/vendor/jsHexen2-progs"
DECIDED = 2026

PRELUDE = r'''
#include <stdio.h>
#include <string.h>
#include <strings.h>
#define q_strcasecmp strcasecmp
#define q_strncasecmp strncasecmp
typedef int qboolean;
#define OFS_RETURN 1
#define OFS_PARM0 4
static float pr_globals[16];
static const char *parm0;
#define G_FLOAT(o) (pr_globals[o])
#define G_STRING(o) (parm0)
int sv_protocol = 19;
static int recipient;
struct { int *self; } sv_globals = { &recipient };
#define PROG_TO_EDICT(n) (n)
#define NUM_FOR_EDICT(n) (n)
#define SV_MAXCLIENTS 2
struct { struct { int printcmds; } clients[2]; } svs;
static char asked[16][64];
static int nasked;
static int nset;
static float movement;
static float levelup = 1;
static float Cvar_VariableValue (const char *name)
{
	if (nasked < 16)
		snprintf (asked[nasked], sizeof(asked[0]), "%s", name);
	nasked++;
	if (!strcmp (name, "skill")) return 2;
	if (!strcmp (name, "jsp_levelup")) return levelup;
	if (!strcmp (name, "jsp_monstermovement")) return movement;
	if (!strcmp (name, "SV_PROTOCOL")) return 7;
	if (!strcmp (name, "sv_protocolx")) return 8;
	return 0;
}
static void Cvar_Set (const char *a, const char *b) { (void)a; (void)b; nset++; }
/* Quake's gamecode reads Quake's registered (#997): 5 is neither cvar value */
static int quake_code;
static int quake_registered_asked;
static qboolean PR_InQuakeCode (void) { return quake_code; }
static int FS_QuakeRegistered (void) { quake_registered_asked++; return 5; }
'''

HARNESS = r'''
static int fails;
static float ask (const char *name)
{
	parm0 = name;
	pr_globals[OFS_RETURN] = -12345;
	nasked = 0;
	PF_cvar ();
	return pr_globals[OFS_RETURN];
}
#define EXPECT(cond, ...) do { if (!(cond)) { printf (__VA_ARGS__); printf ("\n"); fails++; } } while (0)

int main (void)
{
	static const int protocols[] = { 18, 19, 21, 100 };
	unsigned int i;
	float v;
	(void)Cvar_Set;
	for (i = 0; i < sizeof(protocols) / sizeof(protocols[0]); i++)
	{
		sv_protocol = protocols[i];
		v = ask ("sv_protocol");
#if defined(H2W)
		EXPECT (v == 0, "hwsv: cvar(\"sv_protocol\") is %g, want the cvar system's 0", v);
		EXPECT (nasked == 1 && !strcmp (asked[0], "sv_protocol"),
			"hwsv: cvar(\"sv_protocol\") must go to Cvar_VariableValue");
#else
		EXPECT (v == @DECIDED@, "cvar(\"sv_protocol\") is %g with the server on protocol %d, want @DECIDED@",
			v, protocols[i]);
		EXPECT (nasked == 0, "cvar(\"sv_protocol\") asked the cvar system");
		svs.clients[0].printcmds = 0;
		svs.clients[1].printcmds = 1;
		for (recipient = 1; recipient <= SV_MAXCLIENTS; ++recipient)
		{
			for (int on = 0; on <= 1; on++)
			{
				levelup = on;
				int enhanced = ask ("jsp_levelup") && ask ("sv_protocol") == @DECIDED@;
				EXPECT (enhanced == (on && recipient == 2),
					"wrong level-up text for client %d with switch %d", recipient, on);
			}
		}
		recipient = 0;
#endif
		EXPECT (sv_protocol == protocols[i], "PF_cvar changed the sv_protocol global");
	}
	{
		static const char *probes[] = { "pr_monstermovement", "pr_flymovement" };
		int on;
		for (i = 0; i < sizeof(probes) / sizeof(probes[0]); i++)
		{
			for (on = 1; on >= 0; on--)
			{
				movement = on;
				v = ask (probes[i]);
#if defined(H2W)
				EXPECT (v == 0 && nasked == 1 && !strcmp (asked[0], probes[i]),
					"hwsv: %s must use ordinary cvar lookup", probes[i]);
#else
				EXPECT (v == movement && nasked == 1 && !strcmp (asked[0], "jsp_monstermovement"),
					"%s returned %g with movement %d", probes[i], v, on);
#endif
			}
		}
	}
	EXPECT (nset == 0, "PF_cvar called Cvar_Set");
	v = ask ("registered");
	EXPECT (v == 0 && nasked == 1 && !quake_registered_asked,
		"Hexen II's code must read Hexen II's registered cvar");
#if !defined(H2W)
	quake_code = 1;
	v = ask ("registered");
	EXPECT (v == 5 && nasked == 0 && quake_registered_asked == 1,
		"Quake's code must read FS_QuakeRegistered, not Hexen II's cvar (#997)");
	v = ask ("skill");
	EXPECT (v == 2 && nasked == 1, "Quake's code reads every other cvar as before");
	quake_code = 0;
#else
	(void)PR_InQuakeCode;
	(void)FS_QuakeRegistered;
#endif
	{
		static const struct { const char *name; float want; } other[] = {
			{ "skill", 2 }, { "jsp_levelup", 1 }, { "SV_PROTOCOL", 7 },
			{ "sv_protocolx", 8 }, { "sv_protocol ", 0 }, { "sv_", 0 }, { "", 0 },
			{ "pr_monstermovementx", 0 }, { "PR_FLYMOVEMENT", 0 },
		};
		for (i = 0; i < sizeof(other) / sizeof(other[0]); i++)
		{
			v = ask (other[i].name);
			EXPECT (v == other[i].want, "cvar(\"%s\") is %g, want %g", other[i].name, v, other[i].want);
			EXPECT (nasked == 1 && !strcmp (asked[0], other[i].name),
				"cvar(\"%s\") must go to Cvar_VariableValue unchanged", other[i].name);
		}
	}
	if (fails)
		return 1;
	printf ("ok\n");
	return 0;
}
'''.replace("@DECIDED@", str(DECIDED))


def function_body(src, name):
    m = re.search(r"^(?:static )?\w[\w \*]*\b%s \([^)]*\)\n\{\n" % re.escape(name), src, re.M)
    if not m:
        raise ValueError("%s not found" % name)
    end = src.index("\n}\n", m.end())
    return src[m.start():end + 3]


def protocol_define(src):
    m = re.search(r"^#if !defined\(H2W\)\n#define\s+PR_JSHEXEN2_PROTOCOL\s+(\d+)\n#endif\n", src, re.M)
    if not m:
        raise ValueError("pr_cmds.c: the #if !defined(H2W) PR_JSHEXEN2_PROTOCOL #define is not found")
    return m.group(0), int(m.group(1))


def strip_comments(text, rust):
    if not rust:
        text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def engine_sources(s):
    """Every engine source outside the test harnesses, with the two this
    test mutates taken from s."""
    over = {FILES["prcmds"]: s["prcmds"], FILES["svinit"]: s["svinit"]}
    for p in sorted((ROOT / "engine").rglob("*")):
        if p.suffix not in (".c", ".h", ".rs", ".inc") or "/tests/" in p.as_posix() or not p.is_file():
            continue
        yield p, over.get(p) or p.read_text(encoding="latin-1")


GATE = re.compile(r'cvar\s*\(\s*"sv_protocol"\s*\)\s*!=\s*(\d+)')


def source_checks(s):
    errs = []
    reg = 'Cmd_AddCommand(c"sv_protocol".as_ptr(), Some(sv_protocol_f));'
    if s["svinit"].count(reg) != 1:
        errs.append("sv_main_init.rs must register sv_protocol once, as the command with sv_protocol_f")
    allowed = (reg, 'if (!strcmp (str, "sv_protocol"))')
    for p, text in engine_sources(s):
        for n, line in enumerate(strip_comments(text, p.suffix == ".rs").splitlines(), 1):
            if '"sv_protocol"' in line and line.strip() not in allowed:
                # An extern's linker symbol is not a runtime cvar name.
                if p.suffix == ".rs" and re.fullmatch(r'#\[\s*link_name\s*=\s*"sv_protocol"\s*\]', line.strip()):
                    continue
                errs.append('%s:%d names "sv_protocol" outside the command and PF_cvar '
                            '(a cvar of that name cannot sit beside the command): %s'
                            % (p.relative_to(ROOT), n, line.strip()))
    try:
        _, num = protocol_define(s["prcmds"])
        if num != DECIDED:
            errs.append("PR_JSHEXEN2_PROTOCOL is %d, the decision (#731) is %d" % (num, DECIDED))
        trees = [("gamecode/hc/h2/stats.hc", s["h2stats"]), ("gamecode/hc/portals/stats.hc", s["ptstats"])]
        if VENDOR.is_dir():
            for p in sorted(VENDOR.rglob("stats.hc")):
                trees.append((p.relative_to(ROOT).as_posix(), p.read_text(encoding="latin-1")))
        for name, text in trees:
            gates = GATE.findall(text)
            if name.startswith("gamecode/hc/") and not gates:
                errs.append("%s: LevelUpText's sv_protocol gate is not found" % name)
            for g in gates:
                if int(g) != num:
                    errs.append("%s gates on sv_protocol %s, PF_cvar answers %d" % (name, g, num))
    except ValueError as e:
        errs.append(str(e))
    return errs


def run_fixture(cc, s, td, defines):
    try:
        # Defined for both builds, so PF_cvar's own H2W guard is what is tested.
        _, num = protocol_define(s["prcmds"])
        src = (PRELUDE + "#define PR_JSHEXEN2_PROTOCOL %d\n" % num
               + function_body(s["prcmds"], "PF_cvar") + HARNESS)
    except ValueError as e:
        return str(e)
    tag = "hw" if defines else "h2"
    c = Path(td) / ("t_%s.c" % tag)
    exe = Path(td) / ("t_%s" % tag)
    c.write_text(src)
    r = subprocess.run([cc, "-std=c99", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function"]
                       + defines + ["-o", str(exe), str(c)], capture_output=True, text=True)
    if r.returncode:
        return "does not build against the harness (%s):\n%s" % (tag, r.stderr[-3000:])
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    if r.returncode or "ok" not in r.stdout.splitlines():
        return ("%s: " % tag) + ((r.stdout + r.stderr)[-3000:] or "harness exited %d" % r.returncode)
    return None


def check(cc, s, td):
    errs = source_checks(s)
    if errs:
        return "\n".join(errs)
    return run_fixture(cc, s, td, []) or run_fixture(cc, s, td, ["-DH2W", "-DSERVERONLY"])


# (name, file, old, new, count): each must make check() fail.
MUTANTS = [
    ("ignores client capability", "prcmds",
     " && !svs.clients[player - 1].printcmds", " && 0", 1),
    ("the override falls through", "prcmds",
     "\t\tG_FLOAT(OFS_RETURN) = PR_JSHEXEN2_PROTOCOL;\n\t\treturn;\n",
     "\t\tG_FLOAT(OFS_RETURN) = PR_JSHEXEN2_PROTOCOL;\n", 1),
    ("a prefix match", "prcmds",
     '\tif (!strcmp (str, "sv_protocol"))', '\tif (!strncmp (str, "sv_protocol", 3))', 1),
    ("case-insensitive, unlike Cvar_FindVar", "prcmds",
     '\tif (!strcmp (str, "sv_protocol"))', '\tif (!q_strcasecmp (str, "sv_protocol"))', 1),
    ("answers the wire protocol", "prcmds",
     "\t\tG_FLOAT(OFS_RETURN) = PR_JSHEXEN2_PROTOCOL;\n", "\t\tG_FLOAT(OFS_RETURN) = sv_protocol;\n", 1),
    ("not 2026", "prcmds",
     "#define\tPR_JSHEXEN2_PROTOCOL\t2026", "#define\tPR_JSHEXEN2_PROTOCOL\t2025", 1),
    ("hwsv answers too", "prcmds",
     '#if !defined(H2W)\n\t/* Quake\'s gamecode asks', '#if 1\n\t/* Quake\'s gamecode asks', 1),
    ("Hexen II's code reads Quake's registered", "prcmds",
     'if (PR_InQuakeCode () && !strcmp (str, "registered"))', 'if (!strcmp (str, "registered"))', 1),
    ("Quake's code reads Hexen II's registered", "prcmds",
     'if (PR_InQuakeCode () && !strcmp (str, "registered"))', 'if (0 && !strcmp (str, "registered"))', 1),
    ("the override writes the global", "prcmds",
     "\t\tG_FLOAT(OFS_RETURN) = PR_JSHEXEN2_PROTOCOL;\n",
     "\t\tsv_protocol = 100;\n\t\tG_FLOAT(OFS_RETURN) = PR_JSHEXEN2_PROTOCOL;\n", 1),
    ("a cvar named sv_protocol", "prcmds",
     "static void PF_cvar (void)\n",
     'static cvar_t sv_protocol_var = {"sv_protocol", "2026", CVAR_NONE};\nstatic void PF_cvar (void)\n', 1),
    ("a second Rust use of the protocol name", "svinit",
     '    Cmd_AddCommand(c"sv_protocol".as_ptr(), Some(sv_protocol_f));\n',
     '    Cmd_AddCommand(c"sv_protocol".as_ptr(), Some(sv_protocol_f));\n'
     '    let link_name = c"sv_protocol";\n', 1),
    ("the command is gone", "svinit",
     '    Cmd_AddCommand(c"sv_protocol".as_ptr(), Some(sv_protocol_f));\n', "", 1),
    ("the command runs another handler", "svinit",
     'Cmd_AddCommand(c"sv_protocol".as_ptr(), Some(sv_protocol_f));',
     'Cmd_AddCommand(c"sv_protocol".as_ptr(), Some(sv_edicts_f));', 1),
    ("the h2 gate moved to another number", "h2stats",
     'cvar ("sv_protocol") != 2026', 'cvar ("sv_protocol") != 2027', 1),
    ("the portals gate is gone", "ptstats",
     'cvar ("sv_protocol") != 2026', 'cvar ("jsp_protocol") != 2026', 1),
]

CONTROLS = [
    ("a comment in PF_cvar", "prcmds",
     "\tstr = G_STRING(OFS_PARM0);\n\n#if !defined(H2W)\n",
     "\tstr = G_STRING(OFS_PARM0);\n\t/* control */\n\n#if !defined(H2W)\n", 1),
]


def apply(srcs, which, old, new, count):
    s = srcs[which]
    if s.count(old) != count:
        raise ValueError("mutation anchor %r matches %d times, expected %d" % (old[:60], s.count(old), count))
    out = dict(srcs)
    out[which] = s.replace(old, new)
    return out


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--no-mutants", action="store_true", help="run only the regression cases")
    args = parser.parse_args()
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    srcs = {k: p.read_text(encoding="latin-1") for k, p in FILES.items()}
    with tempfile.TemporaryDirectory() as td:
        err = check(cc, srcs, td)
        if err:
            sys.exit('FAIL: cvar("sv_protocol") for jsHexen2\'s progs (#731):\n' + err)
        if args.no_mutants:
            return
        blind = []
        for name, which, old, new, count in MUTANTS:
            try:
                m = apply(srcs, which, old, new, count)
            except ValueError as e:
                sys.exit("FAIL: %s: %s" % (name, e))
            err = check(cc, m, td)
            # A mutant that no longer compiles proves nothing about the checks.
            if err is None or err.startswith("does not build"):
                blind.append(name + ("" if err is None else " (does not build)"))
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
        for name, which, old, new, count in CONTROLS:
            try:
                m = apply(srcs, which, old, new, count)
            except ValueError as e:
                sys.exit("FAIL: control %s: %s" % (name, e))
            err = check(cc, m, td)
            if err:
                sys.exit("FAIL: control %s fails:\n%s" % (name, err))
    print('PASS cvar("sv_protocol") is %d to Hexen II game code (#731): %d mutants caught, %d controls pass'
          % (DECIDED, len(MUTANTS), len(CONTROLS)))


if __name__ == "__main__":
    main()
