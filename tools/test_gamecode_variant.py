#!/usr/bin/env python3
"""sv_gamecode 3 runs jsHexen2-progs, bundled under variants/ (GitHub #731,
#164, #163).

sv_gamecode picks where the gamecode comes from: the install (0), the bundle
beside the engine (1, the default), the pak copy over a loose file (2), and
now a vendored variant bundled under variants/<name>/ (3, jsHexen2-progs,
built unmodified with upstream's compiler).  This compiles the real
PR_GamecodeWanted, PR_GamecodeState, PR_GamecodeIsUpdated,
PR_GamecodeAvailable, PR_GamecodeVariantAvailable, PR_BundledProgsPath,
PR_NoteVariantFallback and PR_JsHexen2Version out of pr_edict.c, against
stubs for the filesystem's answers and a real bundle tree on disk, and checks:

  * the clamp: 0, 1, 2 and 3 are themselves, every other value is 1, so a
    config from a build with more states selects our own gamecode;
  * the latch: a campaign started on 3 stays on 3 when the cvar moves;
  * state 3 in portals/ loads variants/jshexen2/portals/progs.dat, silently;
  * state 3 in data1/ (no -portals, or -portals with no pak3.pak, which
    unwinds to data1) loads state 1's flat data1 file and says so once,
    naming -portals; said again after a variant image has loaded in between;
  * a build that did not ship the variant falls back the same way, and
    PR_GamecodeVariantAvailable says no (and says no for non-variant states);
  * every gate in front of the bundle still holds for state 3: -vanillaprogs,
    an unregistered install, a mod's file, a gamedir the player is not in,
    and the user-directory stand-down;
  * PR_GamecodeIsUpdated is true for 1 and 3 and for nothing else;
  * PR_JsHexen2Version finds "jsHexen2+ Progs <version>" only at the start of
    a string, reads "?" for a build without a version, and bounds it;

and pins, as source checks:

  * the menu's rotation offers 3 only when PR_GamecodeVariantAvailable says
    so, and folds archived values through PR_GamecodeWanted;
  * the jsHexen2 row note fits M_ROWNOTE_MAX (test_menu_row_notes.py cannot
    see through the conditional that returns it);
  * every jsp_* switch the shipped trees read with cvar() is registered,
    CVAR_ARCHIVE, default 0 -- including all eight upstream lists;
  * lockstep: flake.nix's jsHexen2-progs rev, the gamecode/vendor submodule
    pointer and gamecode/vendor/REVIEWED are one commit.

Every run also applies mutations in memory and requires each to be caught
(a mutant that no longer compiles counts as missed), plus a control that
must still pass.

Stock python3, git and a C compiler; lint.yml.

  python3 tools/test_gamecode_variant.py
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PR = ROOT / "engine/h2shared/pr_edict.c"
PROGS_H = ROOT / "engine/h2shared/progs.h"
MENU = ROOT / "engine/hexen2/menu.c"
FLAKE = ROOT / "flake.nix"
REVIEWED = ROOT / "gamecode/vendor/REVIEWED"
SUBMODULE = "gamecode/vendor/jsHexen2-progs"

JSP_UPSTREAM = ("jsp_baglist", "jsp_golembox", "jsp_hammerreturn", "jsp_levelup",
                "jsp_loosedrops", "jsp_swimstrokes", "jsp_tempestcharge", "jsp_torchblaze")

PRELUDE = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include <sys/stat.h>
typedef int qboolean;
#define true 1
#define false 0
#define MAX_OSPATH 1024
#define MAX_QPATH 64
#define FS_ENT_NONE 0
#define FS_ENT_FILE 1
#define FS_ENT_DIRECTORY 2
#define GAME_REGISTERED 1
#define q_snprintf snprintf
#define q_strcasecmp strcasecmp
static size_t q_strlcpy (char *d, const char *s, size_t n)
{
	size_t l = strlen (s);
	if (n) { size_t c = (l >= n) ? n - 1 : l; memcpy (d, s, c); d[c] = 0; }
	return l;
}
typedef struct { const char *name, *string; unsigned int flags; float value; int integer; } cvar_t;
'''

STUBS = r'''
static cvar_t sv_gamecode = {"sv_gamecode", "1", 0, 1, 1};
static int pr_gamecode_latched = -1;
static int gameflags = GAME_REGISTERED;
static int vanilla;		/* -vanillaprogs */
static int pakonly_avail;	/* PR_GamecodePakOnlyAvailable */
static char bundle_dir[MAX_OSPATH];
static unsigned int file_path_id = 1;	/* where progname resolves */
static unsigned int portals_id = 2;
static char fs_gamedir_nopath[MAX_QPATH] = "data1";
static int userdir_has;
static char printed[8192];
static char *pr_strings;
static int pr_stringssize;

static int COM_CheckParm (const char *p) { return !strcmp (p, "-vanillaprogs") && vanilla; }
static const char *PR_FindBundleDir (void) { return bundle_dir[0] ? bundle_dir : NULL; }
static qboolean PR_GamecodePakOnlyAvailable (void) { return pakonly_avail; }
static qboolean FS_FileExists (const char *n, unsigned int *id) { (void)n; if (id) *id = file_path_id; return true; }
static unsigned int FS_GetPortalsPathID (void) { return portals_id; }
static qboolean FS_UserdirHasFile (const char *g, const char *n) { (void)g; (void)n; return userdir_has; }
static int Sys_FileType (const char *p)
{
	struct stat st;
	if (stat (p, &st) != 0) return FS_ENT_NONE;
	return S_ISDIR(st.st_mode) ? FS_ENT_DIRECTORY : FS_ENT_FILE;
}
static void Con_Printf (const char *fmt, ...)
{
	va_list ap;
	size_t l = strlen (printed);
	va_start (ap, fmt);
	vsnprintf (printed + l, sizeof(printed) - l, fmt, ap);
	va_end (ap);
}
qboolean PR_GamecodeAvailable (void);
qboolean PR_GamecodeVariantAvailable (int state);
int PR_GamecodeWanted (int raw);
static int PR_GamecodeState (void);
'''

HARNESS = r'''
static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf ("FAIL line %d: ", __LINE__); printf (__VA_ARGS__); printf ("\n"); failures++; } } while (0)

static char out[MAX_OSPATH];
static char bundle_with[MAX_OSPATH], bundle_without[MAX_OSPATH];

static void reset (void)
{
	strcpy (bundle_dir, bundle_with);
	sv_gamecode.integer = GAMECODE_JSHEXEN2;
	pr_gamecode_latched = -1;
	gameflags = GAME_REGISTERED;
	vanilla = 0;
	pakonly_avail = 0;
	userdir_has = 0;
	printed[0] = 0;
	out[0] = 0;
}

static void in_portals (void) { file_path_id = portals_id; strcpy (fs_gamedir_nopath, "portals"); }
static void in_data1 (void) { file_path_id = 1; strcpy (fs_gamedir_nopath, "data1"); }

static int ends (const char *s, const char *tail)
{
	size_t a = strlen (s), b = strlen (tail);
	return a >= b && !strcmp (s + a - b, tail);
}

static const char *jsver (const char *table, int size)
{
	static char buf[256];
	memcpy (buf, table, size);
	pr_strings = buf;
	pr_stringssize = size;
	return PR_JsHexen2Version ();
}

int main (int argc, char **argv)
{
	int i;
	const char *v;
	const int raw[] = { 0, 1, 2, 3, 4, 5, -1, 99, 1000 };
	const int want[] = { 0, 1, 2, 3, 1, 1, 1, 1, 1 };

	if (argc < 3) return 2;
	strcpy (bundle_with, argv[1]);
	strcpy (bundle_without, argv[2]);

	for (i = 0; i < (int)(sizeof(raw) / sizeof(raw[0])); i++)
		CHECK(PR_GamecodeWanted (raw[i]) == want[i], "sv_gamecode %d reads as %d, want %d",
		      raw[i], PR_GamecodeWanted (raw[i]), want[i]);

	/* availability */
	reset ();
	CHECK(PR_GamecodeVariantAvailable (GAMECODE_JSHEXEN2), "a bundle with variants/jshexen2 ships the variant");
	CHECK(!PR_GamecodeVariantAvailable (GAMECODE_BUNDLE), "state 1 is not a variant");
	CHECK(!PR_GamecodeVariantAvailable (GAMECODE_PAKONLY), "state 2 is not a variant");
	CHECK(!PR_GamecodeVariantAvailable (99), "99 is not a variant");
	strcpy (bundle_dir, bundle_without);
	CHECK(!PR_GamecodeVariantAvailable (GAMECODE_JSHEXEN2), "a bundle without variants/ does not ship it");
	reset (); vanilla = 1;
	CHECK(!PR_GamecodeVariantAvailable (GAMECODE_JSHEXEN2), "-vanillaprogs hides the variant");
	reset (); gameflags = 0;
	CHECK(!PR_GamecodeVariantAvailable (GAMECODE_JSHEXEN2), "an unregistered install has no variant");

	/* IsUpdated */
	for (i = 0; i < 5; i++)
	{
		reset (); sv_gamecode.integer = i;
		CHECK(PR_GamecodeIsUpdated () == (i == 1 || i == 3 || i == 4), "IsUpdated for %d", i);
	}

	/* state 3 in portals: the variant image, nothing printed */
	reset (); in_portals ();
	CHECK(PR_BundledProgsPath ("progs.dat", out, sizeof(out)), "state 3 substitutes in portals");
	CHECK(ends (out, "/variants/jshexen2/portals/progs.dat"), "portals loads the variant, got %s", out);
	CHECK(printed[0] == 0, "nothing to say when the variant loads, printed \"%s\"", printed);

	/* state 3 in data1: state 1's file, said once, naming -portals */
	reset (); in_data1 ();
	CHECK(PR_BundledProgsPath ("progs.dat", out, sizeof(out)), "state 3 substitutes in data1");
	CHECK(ends (out, "/data1/progs.dat") && !strstr (out, "variants"), "data1 falls back to Updated, got %s", out);
	CHECK(strstr (printed, "jsHexen2 ships no progs.dat for data1") != NULL, "fallback said, printed \"%s\"", printed);
	CHECK(strstr (printed, "-portals") != NULL, "fallback names -portals, printed \"%s\"", printed);
	printed[0] = 0;
	CHECK(PR_BundledProgsPath ("progs.dat", out, sizeof(out)), "again");
	CHECK(printed[0] == 0, "fallback said once, not per map: \"%s\"", printed);
	CHECK(PR_BundledProgsPath ("progs2.dat", out, sizeof(out)), "progs2.dat in data1");
	CHECK(ends (out, "/data1/progs2.dat"), "progs2.dat falls back to Updated, got %s", out);
	CHECK(strstr (printed, "ships no progs2.dat for data1") != NULL, "a new file is a new fallback: \"%s\"", printed);
	CHECK(PR_BundledProgsPath ("progs.dat", out, sizeof(out)), "progs.dat once more");
	in_portals (); printed[0] = 0;
	CHECK(PR_BundledProgsPath ("progs.dat", out, sizeof(out)) && ends (out, "/variants/jshexen2/portals/progs.dat"), "back to portals");
	in_data1 ();
	CHECK(PR_BundledProgsPath ("progs.dat", out, sizeof(out)), "data1 again");
	CHECK(strstr (printed, "ships no progs.dat for data1") != NULL, "said again after the variant loaded: \"%s\"", printed);

	/* the build did not ship the variant: state 1's file, out loud */
	reset (); strcpy (bundle_dir, bundle_without); in_portals ();
	CHECK(PR_BundledProgsPath ("progs.dat", out, sizeof(out)), "no variant shipped still substitutes");
	CHECK(ends (out, "/portals/progs.dat") && !strstr (out, "variants"), "unshipped variant loads Updated, got %s", out);
	CHECK(strstr (printed, "ships no progs.dat for portals") != NULL, "said: \"%s\"", printed);

	/* state 1 and unknown values never look under variants/ */
	reset (); sv_gamecode.integer = 1; in_portals ();
	CHECK(PR_BundledProgsPath ("progs.dat", out, sizeof(out)) && !strstr (out, "variants"), "state 1 is flat, got %s", out);
	CHECK(printed[0] == 0, "state 1 prints nothing: \"%s\"", printed);
	reset (); sv_gamecode.integer = 7; in_portals ();
	CHECK(PR_BundledProgsPath ("progs.dat", out, sizeof(out)) && !strstr (out, "variants"), "7 reads as 1, got %s", out);
	reset (); sv_gamecode.integer = 0; in_portals ();
	CHECK(!PR_BundledProgsPath ("progs.dat", out, sizeof(out)), "state 0 takes the install's file");
	reset (); sv_gamecode.integer = 2; pakonly_avail = 1; in_portals ();
	CHECK(!PR_BundledProgsPath ("progs.dat", out, sizeof(out)), "state 2 takes the install's pak copy");

	/* latch */
	reset (); in_portals ();
	PR_LatchGamecode ();
	sv_gamecode.integer = 1;
	CHECK(PR_GamecodeVariant () == GAMECODE_JSHEXEN2, "latched 3 survives the cvar moving");
	CHECK(PR_BundledProgsPath ("progs.dat", out, sizeof(out)) && strstr (out, "variants"), "latched 3 loads the variant");
	PR_LatchGamecode ();
	CHECK(PR_GamecodeVariant () == GAMECODE_BUNDLE, "the next new game latches 1");
	reset (); sv_gamecode.integer = 42;
	PR_LatchGamecode ();
	CHECK(PR_GamecodeVariant () == GAMECODE_BUNDLE, "42 latches as 1");

	/* every gate in front of the bundle holds for state 3 */
	reset (); in_portals (); vanilla = 1;
	CHECK(!PR_BundledProgsPath ("progs.dat", out, sizeof(out)), "-vanillaprogs beats state 3");
	reset (); in_portals (); gameflags = 0;
	CHECK(!PR_BundledProgsPath ("progs.dat", out, sizeof(out)), "unregistered declines state 3");
	reset (); in_portals (); userdir_has = 1;
	CHECK(!PR_BundledProgsPath ("progs.dat", out, sizeof(out)), "a user-directory copy beats state 3");
	reset (); in_portals (); file_path_id = 7;
	CHECK(!PR_BundledProgsPath ("progs.dat", out, sizeof(out)), "a mod's file is never replaced");
	reset (); in_portals (); strcpy (fs_gamedir_nopath, "data1");
	CHECK(!PR_BundledProgsPath ("progs.dat", out, sizeof(out)), "a gamedir the player is not in is never replaced");
	reset (); in_portals (); bundle_dir[0] = 0;
	CHECK(!PR_BundledProgsPath ("progs.dat", out, sizeof(out)), "no bundle, nothing to substitute");

	/* identity string */
	v = jsver ("foo\0jsHexen2+ Progs 1.0.0 (based on Raven v1.12a)\n\0", 52);
	CHECK(v && !strcmp (v, "1.0.0"), "version read: %s", v ? v : "NULL");
	v = jsver ("jsHexen2+ Progs 2.10.3\0", 23);
	CHECK(v && !strcmp (v, "2.10.3"), "at offset 0: %s", v ? v : "NULL");
	v = jsver ("xjsHexen2+ Progs 1.0.0\0", 23);
	CHECK(v == NULL, "inside a longer string does not count: %s", v ? v : "NULL");
	v = jsver ("a\0jsHexen2+ Progs \0", 19);
	CHECK(v && !strcmp (v, "?"), "no version reads ?: %s", v ? v : "NULL");
	v = jsver ("jsHexen2+ Progs 1.2.3.4.5.6.7.8.9.10\0", 37);
	CHECK(v && strlen (v) == 15, "version bounded to 15: %s", v ? v : "NULL");
	v = jsver ("hexenwail\0jsHexen2 Progs 1.0\0", 29);
	CHECK(v == NULL, "a near miss is not it: %s", v ? v : "NULL");

	if (failures)
		return 1;
	printf ("ok\n");
	return 0;
}
'''


def function_body(src, name):
    m = re.search(r"^(?:static )?\w[\w \*]*\b%s \([^)]*\)\n\{\n" % re.escape(name), src, re.M)
    if not m:
        raise ValueError("%s not found" % name)
    end = src.index("\n}\n", m.end())
    return src[m.start():end + 3]


def variants_table(src):
    m = re.search(r"^static const struct \{\n.*?^\} pr_gamecode_variants\[\] = \{\n.*?^\};\n", src, re.S | re.M)
    if not m:
        raise ValueError("pr_gamecode_variants table not found")
    return m.group(0)


def gamecode_defines(src):
    d = re.findall(r"^#define\tGAMECODE_\w+\t+\d+\n", src, re.M)
    if len(d) != 4:
        raise ValueError("progs.h must define the four GAMECODE_* states, found %d" % len(d))
    return "".join(d)


FUNCS = ("PR_GamecodeWanted", "PR_GamecodeVariantIndex", "PR_LatchGamecode", "PR_GamecodeState",
         "PR_GamecodeVariant", "PR_GamecodeIsUpdated", "PR_GamecodeAvailable",
         "PR_GamecodeVariantAvailable", "PR_BundledProgsPath", "PR_NoteVariantFallback",
         "PR_JsHexen2Version")


def run_fixture(cc, s, td):
    """Returns None on pass, else the failure text."""
    try:
        src = (PRELUDE + gamecode_defines(s["progs_h"]) + STUBS + variants_table(s["pr"])
               + "static void PR_NoteVariantFallback (int v, const char *gamedir, const char *progname);\n"
               + "".join(function_body(s["pr"], f) for f in FUNCS) + HARNESS)
    except ValueError as e:
        return str(e)
    c = Path(td) / "t.c"
    exe = Path(td) / "t"
    c.write_text(src)
    r = subprocess.run([cc, "-std=c99", "-D_DEFAULT_SOURCE", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-function", "-Wno-unused-variable", "-Wno-format-truncation",
                        "-o", str(exe), str(c)], capture_output=True, text=True)
    if r.returncode:
        return "does not build against the harness:\n" + r.stderr[-3000:]
    with_v = Path(td) / "with"
    without_v = Path(td) / "without"
    for b, variant in ((with_v, True), (without_v, False)):
        for rel in ("data1/progs.dat", "data1/progs2.dat", "portals/progs.dat"):
            (b / rel).parent.mkdir(parents=True, exist_ok=True)
            (b / rel).write_bytes(b"x")
        if variant:
            p = b / "variants/jshexen2/portals/progs.dat"
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(b"x")
    r = subprocess.run([str(exe), str(with_v), str(without_v)], capture_output=True, text=True)
    if r.returncode or "ok" not in r.stdout.splitlines():
        return r.stdout[-3000:] or ("exit %d" % r.returncode)
    return None


def source_checks(s):
    errs = []
    menu = s["menu"]
    try:
        key = menu[menu.index("\tcase GAME_GAMECODE:\n\t\t/* Takes effect"):]
        key = key[:key.index("\t\tbreak;\n")]
    except ValueError:
        return ["the GAME_GAMECODE key handler was not found in menu.c"]
    if not re.search(r"if \(PR_GamecodeVariantAvailable\(GAMECODE_JSHEXEN2\)\)\n\t+avail\[n\+\+\] = GAMECODE_JSHEXEN2;", key):
        errs.append("the menu must offer state 3 only where PR_GamecodeVariantAvailable says the build shipped it")
    if "v = PR_GamecodeWanted (v);" not in key:
        errs.append("the menu rotation must fold archived values through PR_GamecodeWanted")
    if "int\tavail[4];" not in key:
        errs.append("the rotation holds four states")
    draw = menu[menu.index("if (!M_Game_IsSkip(GAME_GAMECODE))"):]
    draw = draw[:draw.index("M_PrintWhite (220, 92 + 8*GAME_GAMECODE, src);")]
    if "gc = PR_GamecodeWanted (gc);" not in draw or '"jsHexen2"' not in draw:
        errs.append("the row must fold through PR_GamecodeWanted and read jsHexen2 for state 3")
    if "!PR_GamecodeVariantAvailable(gc)" not in draw:
        errs.append("the row must read an unshipped variant as what loads (Bundled)")
    note = re.search(r'#define\tM_GAMECODE_JSHEXEN2_NOTE\t"([^"]*)"', menu)
    limit = re.search(r"#define\s+M_ROWNOTE_MAX\s+(\d+)", menu)
    if not note or not limit:
        errs.append("M_GAMECODE_JSHEXEN2_NOTE / M_ROWNOTE_MAX not found")
    elif len(note.group(1)) > int(limit.group(1)):
        errs.append("the jsHexen2 row note is %d characters, over %s" % (len(note.group(1)), limit.group(1)))
    elif "-portals" not in note.group(1):
        errs.append("the jsHexen2 row note must say it plays through -portals")

    # jsp_* switches: every one the shipped trees read, and upstream's eight.
    table = re.search(r"static cvar_t\tpr_jsp_switches\[\] = \{\n(.*?)\n\};", s["pr"], re.S)
    if not table:
        errs.append("pr_jsp_switches not found in pr_edict.c")
    else:
        reg = dict(re.findall(r'\{"(jsp_\w+)",\s*"([^"]*)", CVAR_ARCHIVE\}', table.group(1)))
        read = set()
        for hc in (ROOT / "gamecode/hc").rglob("*.hc"):
            read |= set(re.findall(r'cvar\s*\(\s*"(jsp_\w+)"\s*\)', hc.read_text(errors="replace")))
        for name in sorted(read | set(JSP_UPSTREAM)):
            if name not in reg:
                errs.append("%s is read by the gamecode but not registered CVAR_ARCHIVE" % name)
            elif reg[name] != "0":
                errs.append("%s defaults to %s; defaults stay 0 until the maintainer decides" % (name, reg[name]))
        if "Cvar_RegisterVariable (&pr_jsp_switches[i]);" not in s["pr"]:
            errs.append("pr_jsp_switches are never registered")
    return errs


def lockstep_checks():
    errs = []
    m = re.search(r'repo = "jsHexen2-progs";\n\s*inherit rev;', FLAKE.read_text())
    rev = re.search(r'gamecode-jshexen2 = let\n\s*rev = "([0-9a-f]{40})";', FLAKE.read_text())
    if not m or not rev:
        return ["flake.nix: gamecode-jshexen2 must fetch jsHexen2-progs at one `rev`"]
    rev = rev.group(1)
    r = subprocess.run(["git", "-C", str(ROOT), "ls-files", "-s", "--", SUBMODULE],
                       capture_output=True, text=True)
    pin = r.stdout.split()
    if r.returncode or len(pin) < 2 or pin[0] != "160000":
        return ["%s is not a submodule in the index" % SUBMODULE]
    if pin[1] != rev:
        errs.append("flake.nix builds jsHexen2-progs %s but the submodule pins %s: one pointer, "
                    "bump both (gamecode/vendor/README.md)" % (rev[:7], pin[1][:7]))
    reviewed = REVIEWED.read_text().strip()
    if reviewed != pin[1]:
        errs.append("gamecode/vendor/REVIEWED is %s but the submodule pins %s" % (reviewed[:7], pin[1][:7]))
    return errs


def check(cc, s, td):
    errs = source_checks(s)
    if errs:
        return "\n".join(errs)
    return run_fixture(cc, s, td)


PORTALS_ONLY = '''		if (Sys_FileType(out) == FS_ENT_FILE)
		{
			PR_NoteVariantFallback (-1, NULL, NULL);
			return true;
		}
		PR_NoteVariantFallback (v, gamedir, progname);
'''

# (name, file, old, new, count): each must make check() fail.
MUTANTS = [
    ("the pre-#164 clamp: 3 reads as 1", "pr",
     "\tif (raw == GAMECODE_PAKONLY || raw == GAMECODE_JSHEXEN2)\n\t\treturn raw;\n",
     "\tif (raw == GAMECODE_PAKONLY)\n\t\treturn raw;\n", 1),
    ("unknown values pass through", "pr",
     "\treturn (raw != 0) ? GAMECODE_BUNDLE : GAMECODE_INSTALL;\n}\n\n/* The variants",
     "\treturn raw;\n}\n\n/* The variants", 1),
    ("a variant miss declines instead of falling back to Updated", "pr",
     PORTALS_ONLY, PORTALS_ONLY.replace("\t\tPR_NoteVariantFallback (v, gamedir, progname);\n",
                                        "\t\tPR_NoteVariantFallback (v, gamedir, progname);\n\t\treturn false;\n"), 1),
    ("the fallback is silent", "pr",
     "\t\tPR_NoteVariantFallback (v, gamedir, progname);\n", "", 1),
    ("the fallback is said on every map", "pr",
     "\tif (!strcmp (note, last))\n\t\treturn;\n", "", 1),
    ("a loaded variant does not re-arm the note", "pr",
     "\t\tlast[0] = '\\0';\n", "", 1),
    ("the variant skips the user-directory stand-down", "pr",
     "\tif (FS_UserdirHasFile (gamedir, progname))\n\t\treturn false;\n", "", 1),
    ("the variant path loses its namespace", "pr",
     '"%s/variants/%s/%s/%s"', '"%s/%s/%s/%s"', 1),
    ("IsUpdated covers state 1 only", "pr",
     "\treturn (state == GAMECODE_BUNDLE || PR_GamecodeVariantIndex (state) >= 0);\n",
     "\treturn (state == GAMECODE_BUNDLE);\n", 1),
    ("availability ignores -vanillaprogs", "pr",
     "\tif (v < 0 || !PR_GamecodeAvailable())\n", "\tif (v < 0)\n", 1),
    ("availability asks about a file, not the variant's directory", "pr",
     "\treturn (Sys_FileType(path) == FS_ENT_DIRECTORY);\n", "\treturn (Sys_FileType(path) == FS_ENT_FILE);\n", 1),
    ("the identity matches inside a longer string", "pr",
     "\t\tif (i > 0 && pr_strings[i - 1] != '\\0')\n\t\t\tcontinue;\n", "", 1),
    ("the identity version is unbounded", "pr",
     "\t\tif (n >= sizeof(version))\n\t\t\tn = sizeof(version) - 1;\n", "\t\tif (n >= 64)\n\t\t\tn = 63;\n", 1),
    ("the menu offers the variant unconditionally", "menu",
     "\t\t\tif (PR_GamecodeVariantAvailable(GAMECODE_JSHEXEN2))\n\t\t\t\tavail[n++] = GAMECODE_JSHEXEN2;",
     "\t\t\tavail[n++] = GAMECODE_JSHEXEN2;", 1),
    ("the menu folds with its own pre-#164 rule", "menu",
     "\t\t\tv = PR_GamecodeWanted (v);\n", "\t\t\tif (v != 0 && v != 2)\n\t\t\t\tv = 1;\n", 1),
    ("a jsp switch goes unregistered", "pr",
     '\t{"jsp_levelup",\t\t"0", CVAR_ARCHIVE},\n', "", 1),
    ("a jsp switch defaults on", "pr",
     '\t{"jsp_golembox",\t"0", CVAR_ARCHIVE},\n', '\t{"jsp_golembox",\t"1", CVAR_ARCHIVE},\n', 1),
]

CONTROLS = [
    ("a comment in PR_BundledProgsPath", "pr",
     "\tv = PR_GamecodeVariantIndex (PR_GamecodeState());\n",
     "\t/* control */\n\tv = PR_GamecodeVariantIndex (PR_GamecodeState());\n", 1),
]


def apply(srcs, which, old, new, count):
    s = srcs[which]
    if s.count(old) != count:
        raise ValueError("mutation anchor %r matches %d times, expected %d" % (old[:60], s.count(old), count))
    out = dict(srcs)
    out[which] = s.replace(old, new)
    return out


def main():
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    errs = lockstep_checks()
    if errs:
        sys.exit("FAIL: jsHexen2 variant lockstep (#731):\n  " + "\n  ".join(errs))
    srcs = {"pr": PR.read_text(), "progs_h": PROGS_H.read_text(), "menu": MENU.read_text()}
    with tempfile.TemporaryDirectory() as td:
        err = check(cc, srcs, td)
        if err:
            sys.exit("FAIL: sv_gamecode jsHexen2 variant (#164, #163):\n" + err)
        blind = []
        for name, which, old, new, count in MUTANTS:
            try:
                m = apply(srcs, which, old, new, count)
            except ValueError as e:
                sys.exit("FAIL: %s: %s" % (name, e))
            with tempfile.TemporaryDirectory() as mtd:
                err = check(cc, m, mtd)
            if err is None or err.startswith("does not build"):
                blind.append(name + ("" if err is None else " (does not build)"))
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
        for name, which, old, new, count in CONTROLS:
            try:
                m = apply(srcs, which, old, new, count)
            except ValueError as e:
                sys.exit("FAIL: control %s: %s" % (name, e))
            with tempfile.TemporaryDirectory() as mtd:
                err = check(cc, m, mtd)
            if err:
                sys.exit("FAIL: control %s fails:\n%s" % (name, err))
    print("PASS sv_gamecode 3 runs jsHexen2 from variants/, falls back to Updated out loud (#164, #163): "
          "%d mutants caught, %d controls pass" % (len(MUTANTS), len(CONTROLS)))


if __name__ == "__main__":
    main()
