#!/usr/bin/env python3
"""sv_gamecode 3 runs jsHexen2-progs, bundled under variants/ (GitHub #731,
#164, #163).

sv_gamecode picks where the gamecode comes from: the install (0), the bundle
beside the engine (1, the default), the pak copy over a loose file (2), and
now a vendored variant bundled under variants/<name>/ (3, jsHexen2-progs,
built unmodified with upstream's compiler).  This compiles the real
PR_GamecodeWanted, PR_GamecodeState, PR_GamecodeIsUpdated,
PR_GamecodeAvailable, PR_GamecodeVariantAvailable, PR_BundledProgsPath,
PR_NoteVariantFallback, PR_JsHexen2Version, PR_LoadBundledImage and the
bundle branch of PR_LoadProgs out of pr_edict.c, against stubs for the
filesystem's answers and real bundle trees on disk, and checks:

  * the clamp: 0, 1, 2 and 3 are themselves, every other value is 1, so a
    config from a build with more states selects our own gamecode;
  * the latch: a campaign started on 3 stays on 3 when the cvar moves;
  * state 3 in portals/ loads variants/jshexen2/portals/progs.dat, silently;
  * state 3 in data1/ (no -portals, or -portals with no pak3.pak, which
    unwinds to data1) loads state 1's flat data1 file and says so once,
    naming -portals; said again after a variant image has loaded in between;
  * a build that did not ship the variant falls back the same way, says it
    is not included rather than pointing at -portals, and
    PR_GamecodeVariantAvailable says no (and says no for non-variant states);
  * a damaged or unreadable variant image is refused out loud and state 1's
    flat file loads instead -- the install's file only if that fails too;
  * every gate in front of the bundle still holds for state 3: -vanillaprogs,
    an unregistered install, a mod's file, a gamedir the player is not in,
    and the user-directory stand-down;
  * PR_GamecodeIsUpdated is true for 1 and 3 and for nothing else;
  * PR_JsHexen2Version finds "jsHexen2+ Progs <version>" only at the start of
    a string, reads "?" for a build without a version, and bounds it;

and compiles both menu selectors' shared gamecode helpers with the provider
catalog to check the label, notes and rotation agree: 3 is offered and noted
only where shipped, an archived value the build cannot reach reads as what
loads, and no press from any state on any install with a choice lands on the
state already shown. Labels and both help lines must fit the canvas;

and pins, as source checks:

  * every jsp_* switch the shipped trees read with cvar() is registered,
    CVAR_ARCHIVE, with the maintainer's default (JSP_DEFAULTS) -- including
    every switch upstream lists;
  * lockstep: flake.nix's jsHexen2-progs rev, the gamecode/vendor submodule
    pointer and gamecode/vendor/REVIEWED are one commit;
  * nixos-bundled, h2ded-bundled and release compose the variant in (ci.yml
    also inspects the built release tree).

Every run also applies mutations in memory and requires each to be caught
(a mutant that no longer compiles counts as missed), plus a control that
must still pass.

Stock python3, git and a C compiler; compatibility.yml.

  python3 tools/test_gamecode_variant.py
"""
from pathlib import Path
import re
import shutil
import subprocess
import argparse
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
                "jsp_loosedrops", "jsp_monstermovement", "jsp_swimstrokes",
                "jsp_tempestcharge", "jsp_torchblaze",
                "jsp_tornado")
# The maintainer's defaults (2026-12-12, GitHub #731).  A switch added later
# defaults to 0, Raven's behaviour, until decided otherwise.
JSP_DEFAULTS = {"jsp_baglist": "0", "jsp_golembox": "0", "jsp_hammerreturn": "1",
                "jsp_levelup": "1", "jsp_loosedrops": "0", "jsp_monstermovement": "1",
                "jsp_swimstrokes": "1",
                "jsp_tempestcharge": "1", "jsp_torchblaze": "1"}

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
#define GAME_PORTALS 2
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
typedef struct { int unused; } dprograms_t;
typedef unsigned char byte;
static long fs_filesize;
static int hunk_freed;
/* Reads the file whole; an image under 100 bytes stands for a damaged one. */
static byte *FS_LoadHunkFileFromOSPath (const char *path)
{
	FILE *f = fopen (path, "rb");
	byte *b;
	if (!f) return NULL;
	fseek (f, 0, SEEK_END); fs_filesize = ftell (f); fseek (f, 0, SEEK_SET);
	b = malloc (fs_filesize + 1);
	if (fread (b, 1, fs_filesize, f) != (size_t)fs_filesize) { fclose (f); free (b); return NULL; }
	fclose (f);
	return b;
}
static const char *PR_CheckProgsExtents (const dprograms_t *raw, long filelen)
{
	(void)raw;
	return (filelen < 100) ? "statements go past end of file" : NULL;
}
static int Hunk_LowMark (void) { return 0; }
static void Hunk_FreeToLowMark (int m) { (void)m; hunk_freed++; }

static int COM_CheckParm (const char *p) { return !strcmp (p, "-vanillaprogs") && vanilla; }
static const char *PR_FindBundleDir (void) { return bundle_dir[0] ? bundle_dir : NULL; }
static qboolean PR_GamecodePakOnlyAvailable (void) { return pakonly_avail; }
static qboolean FS_FileExists (const char *n, unsigned int *id) { (void)n; if (id) *id = file_path_id; return file_path_id != 0; }
static unsigned int FS_GetPortalsPathID (void) { return portals_id; }
#define FS_QUAKE_NONE 0
/* quakefs.rs's Quake mode gamedirs (#1176) */
static int FS_QuakeModeForGame (const char *d) { return !strcmp (d, "quake-cross") ? 3 : FS_QUAKE_NONE; }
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

static char out[MAX_OSPATH], fb[MAX_OSPATH];
static char bundle_with[MAX_OSPATH], bundle_without[MAX_OSPATH], bundle_damaged[MAX_OSPATH];

/* The real bundle-load branch lifted out of PR_LoadProgs, from its call to
 * PR_BundledProgsPath up to the pak-only branch.  Returns "good" if the
 * image it ended on is a healthy bundled one, NULL where normal resolution
 * (the install's own file) would run. */
static const char *load_bundled (const char *progname)
{
	dprograms_t *progs = NULL;
	char bundled[MAX_OSPATH];
	char fallback[MAX_OSPATH];
	int hunkmark = Hunk_LowMark ();
	fs_filesize = 0;
LOAD_BLOCK
	if (!progs)
		return NULL;
	return (fs_filesize >= 100) ? "good" : "damaged";
}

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

	if (argc < 4) return 2;
	strcpy (bundle_with, argv[1]);
	strcpy (bundle_without, argv[2]);
	strcpy (bundle_damaged, argv[3]);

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
	CHECK(PR_BundledProgsPath ("progs.dat", out, sizeof(out), fb, sizeof(fb)), "state 3 substitutes in portals");
	CHECK(ends (out, "/variants/jshexen2/portals/progs.dat"), "portals loads the variant, got %s", out);
	CHECK(printed[0] == 0, "nothing to say when the variant loads, printed \"%s\"", printed);
	CHECK(ends (fb, "/portals/progs.dat") && !strstr (fb, "variants"), "a variant image carries state 1's file as its fallback, got \"%s\"", fb);

	/* state 3 in data1: state 1's file, said once, naming -portals */
	reset (); in_data1 ();
	CHECK(PR_BundledProgsPath ("progs.dat", out, sizeof(out), fb, sizeof(fb)), "state 3 substitutes in data1");
	CHECK(ends (out, "/data1/progs.dat") && !strstr (out, "variants"), "data1 falls back to Updated, got %s", out);
	CHECK(fb[0] == 0, "a flat image has no further fallback, got \"%s\"", fb);
	CHECK(strstr (printed, "jsHexen2 ships no progs.dat for data1") != NULL, "fallback said, printed \"%s\"", printed);
	CHECK(strstr (printed, "-portals") != NULL, "fallback names -portals, printed \"%s\"", printed);
	printed[0] = 0;
	CHECK(PR_BundledProgsPath ("progs.dat", out, sizeof(out), fb, sizeof(fb)), "again");
	CHECK(printed[0] == 0, "fallback said once, not per map: \"%s\"", printed);
	CHECK(PR_BundledProgsPath ("progs2.dat", out, sizeof(out), fb, sizeof(fb)), "progs2.dat in data1");
	CHECK(ends (out, "/data1/progs2.dat"), "progs2.dat falls back to Updated, got %s", out);
	CHECK(strstr (printed, "ships no progs2.dat for data1") != NULL, "a new file is a new fallback: \"%s\"", printed);
	CHECK(PR_BundledProgsPath ("progs.dat", out, sizeof(out), fb, sizeof(fb)), "progs.dat once more");
	in_portals (); printed[0] = 0;
	CHECK(PR_BundledProgsPath ("progs.dat", out, sizeof(out), fb, sizeof(fb)) && ends (out, "/variants/jshexen2/portals/progs.dat"), "back to portals");
	in_data1 ();
	CHECK(PR_BundledProgsPath ("progs.dat", out, sizeof(out), fb, sizeof(fb)), "data1 again");
	CHECK(strstr (printed, "ships no progs.dat for data1") != NULL, "said again after the variant loaded: \"%s\"", printed);

	/* the build did not ship the variant: state 1's file, out loud */
	reset (); strcpy (bundle_dir, bundle_without); in_portals ();
	CHECK(PR_BundledProgsPath ("progs.dat", out, sizeof(out), fb, sizeof(fb)), "no variant shipped still substitutes");
	CHECK(ends (out, "/portals/progs.dat") && !strstr (out, "variants"), "unshipped variant loads Updated, got %s", out);
	CHECK(strstr (printed, "jsHexen2 is not included in this build") != NULL, "unshipped variant says so: \"%s\"", printed);
	CHECK(strstr (printed, "-portals") == NULL, "and does not send the player to -portals: \"%s\"", printed);
	CHECK(fb[0] == 0, "no variant image, no fallback: \"%s\"", fb);

	/* PR_LoadProgs' bundle branch: a damaged variant image falls back to
	 * state 1's file, not to the install's (GitHub #163) */
	reset (); in_portals (); hunk_freed = 0;
	v = load_bundled ("progs.dat");
	CHECK(v && !strcmp (v, "good") && hunk_freed == 0, "a good variant image loads: %s", v ? v : "NULL");
	CHECK(strstr (printed, "Ignoring") == NULL, "nothing ignored: \"%s\"", printed);
	reset (); strcpy (bundle_dir, bundle_damaged); in_portals (); hunk_freed = 0;
	v = load_bundled ("progs.dat");
	CHECK(v && !strcmp (v, "good"), "a damaged variant falls back to state 1's file, got %s", v ? v : "NULL (the install's file)");
	CHECK(strstr (printed, "Ignoring bundled") && strstr (printed, "variants/jshexen2/portals/progs.dat: statements go past end of file"),
	      "the damaged image is named: \"%s\"", printed);
	CHECK(hunk_freed == 1, "the damaged image's hunk is released once, %d", hunk_freed);
	reset (); strcpy (bundle_dir, bundle_damaged); in_data1 (); hunk_freed = 0;
	v = load_bundled ("progs.dat");
	CHECK(v == NULL && hunk_freed == 1, "a damaged flat image with no fallback goes to the install's file");
	reset (); sv_gamecode.integer = 1; strcpy (bundle_dir, bundle_damaged); in_portals (); hunk_freed = 0;
	v = load_bundled ("progs.dat");
	CHECK(v && !strcmp (v, "good") && hunk_freed == 0, "state 1 never touches the variant: %s", v ? v : "NULL");

	/* state 1 and unknown values never look under variants/ */
	reset (); sv_gamecode.integer = 1; in_portals ();
	CHECK(PR_BundledProgsPath ("progs.dat", out, sizeof(out), fb, sizeof(fb)) && !strstr (out, "variants"), "state 1 is flat, got %s", out);
	CHECK(printed[0] == 0, "state 1 prints nothing: \"%s\"", printed);
	reset (); sv_gamecode.integer = 7; in_portals ();
	CHECK(PR_BundledProgsPath ("progs.dat", out, sizeof(out), fb, sizeof(fb)) && !strstr (out, "variants"), "7 reads as 1, got %s", out);
	reset (); sv_gamecode.integer = 0; in_portals ();
	CHECK(!PR_BundledProgsPath ("progs.dat", out, sizeof(out), fb, sizeof(fb)), "state 0 takes the install's file");
	reset (); sv_gamecode.integer = 2; pakonly_avail = 1; in_portals ();
	CHECK(!PR_BundledProgsPath ("progs.dat", out, sizeof(out), fb, sizeof(fb)), "state 2 takes the install's pak copy");
	CHECK(PR_GamecodeIsPakOnly (), "Pak steps over a loose override");
	PR_LatchGamecode ();
	sv_gamecode.integer = GAMECODE_BUNDLE;
	pakonly_avail = 0;
	CHECK(!PR_GamecodeIsPakOnly () && !PR_GamecodeIsUpdated (), "Pak folds to Install without an override");
	pakonly_avail = 1;
	CHECK(PR_GamecodeIsPakOnly () && !PR_GamecodeIsUpdated (), "Pak intent survives searchpath changes");

	/* latch */
	reset (); in_portals ();
	PR_LatchGamecode ();
	sv_gamecode.integer = 1;
	CHECK(PR_GamecodeState () == GAMECODE_JSHEXEN2, "latched 3 survives the cvar moving");
	CHECK(PR_BundledProgsPath ("progs.dat", out, sizeof(out), fb, sizeof(fb)) && strstr (out, "variants"), "latched 3 loads the variant");
	PR_LatchGamecode ();
	CHECK(PR_GamecodeState () == GAMECODE_BUNDLE, "the next new game latches 1");
	reset (); sv_gamecode.integer = 42;
	PR_LatchGamecode ();
	CHECK(PR_GamecodeState () == GAMECODE_BUNDLE, "42 latches as 1");

	/* Retail v1.11: maplist.txt is packed, the two programs are not. */
	reset (); in_data1 (); file_path_id = 0; sv_gamecode.integer = 1;
	CHECK(load_bundled ("progs.dat"), "PAK-only base campaign");
	CHECK(load_bundled ("progs2.dat"), "PAK-only maplist campaign");
	vanilla = 1;
	CHECK(!load_bundled ("progs.dat"), "vanilla requires original gamecode");
	vanilla = 0; sv_gamecode.integer = 0;
	CHECK(!load_bundled ("progs.dat"), "Loose does not opt in to fallback");
	sv_gamecode.integer = 1; strcpy (fs_gamedir_nopath, "mod");
	CHECK(!load_bundled ("progs.dat"), "no implicit gamecode in mods");
	strcpy (fs_gamedir_nopath, "portals");
	CHECK(!load_bundled ("progs.dat"), "no implicit data1 gamecode in portals");
	gameflags |= GAME_PORTALS;
	CHECK(PR_BundledProgsPath ("progs.dat", out, sizeof(out), fb, sizeof(fb)) &&
	      ends (out, "/portals/progs.dat"), "pak3 selects the expansion program");
	CHECK(!load_bundled ("progs2.dat"), "never borrow the base alternate program");
	vanilla = 1;
	CHECK(!load_bundled ("progs.dat"), "pak3 alone does not override vanilla");

	/* every gate in front of the bundle holds for state 3 */
	reset (); in_portals (); vanilla = 1;
	CHECK(!PR_BundledProgsPath ("progs.dat", out, sizeof(out), fb, sizeof(fb)), "-vanillaprogs beats state 3");
	reset (); in_portals (); gameflags = 0;
	CHECK(!PR_BundledProgsPath ("progs.dat", out, sizeof(out), fb, sizeof(fb)), "unregistered declines state 3");
	reset (); in_portals (); userdir_has = 1;
	CHECK(!PR_BundledProgsPath ("progs.dat", out, sizeof(out), fb, sizeof(fb)), "a user-directory copy beats state 3");
	reset (); in_portals (); file_path_id = 7;
	CHECK(!PR_BundledProgsPath ("progs.dat", out, sizeof(out), fb, sizeof(fb)), "a mod's file is never replaced");
	reset (); in_portals (); strcpy (fs_gamedir_nopath, "data1");
	CHECK(!PR_BundledProgsPath ("progs.dat", out, sizeof(out), fb, sizeof(fb)), "a gamedir the player is not in is never replaced");
	/* a Quake mode's gamedir plays data1's gamecode (#1176) */
	reset (); in_data1 (); strcpy (fs_gamedir_nopath, "quake-cross");
	CHECK(PR_BundledProgsPath ("progs.dat", out, sizeof(out), fb, sizeof(fb)) &&
	      ends (out, "/data1/progs.dat"), "a Quake mode runs data1's bundled program");
	reset (); in_portals (); strcpy (fs_gamedir_nopath, "quake-cross");
	CHECK(!PR_BundledProgsPath ("progs.dat", out, sizeof(out), fb, sizeof(fb)), "a Quake mode never borrows portals' program");
	reset (); in_portals (); bundle_dir[0] = 0;
	CHECK(!PR_BundledProgsPath ("progs.dat", out, sizeof(out), fb, sizeof(fb)), "no bundle, nothing to substitute");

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


MENU_PRELUDE = r'''
#include <stdio.h>
#include <string.h>
typedef int qboolean;
#define true 1
#define false 0
#define q_snprintf snprintf
#define CMD_LINE_SIZE 1024
typedef enum { MOD_BASE, MOD_PORTALS, MOD_QUAKE, MOD_CUSTOM } modkind_t;
typedef struct { const char *dir; modkind_t kind; } modentry_t;
static qboolean mods_editing, mods_loose[2], mods_picked[2];
static int mods_gamecode[2], vanilla;
static int COM_CheckParm (const char *p) { return !strcmp (p, "-vanillaprogs") && vanilla; }
static float sv_gamecode = 1;
static int avail_bundle = 1, avail_pak = 0, avail_js = 1;
static float Cvar_VariableValue (const char *n) { return strcmp (n, "sv_gamecode") ? 0 : sv_gamecode; }
static void Cvar_SetValue (const char *n, float v) { if (!strcmp (n, "sv_gamecode")) sv_gamecode = v; }
static qboolean PR_GamecodeAvailable (void) { return avail_bundle; }
static qboolean PR_GamecodePakOnlyAvailable (void) { return avail_pak; }
static qboolean PR_GamecodeLooseShadowsPak (void) { return avail_pak; }
/* As pr_edict.c: a variant needs the bundle and its own directory. */
static qboolean PR_GamecodeVariantAvailable (int st) { return st == GAMECODE_JSHEXEN2 && avail_bundle && avail_js; }
'''

MENU_HARNESS = r'''
static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf ("FAIL line %d: ", __LINE__); printf (__VA_ARGS__); printf ("\n"); failures++; } } while (0)

static void set (float v, int bundle, int pak, int js) { sv_gamecode = v; avail_bundle = bundle; avail_pak = pak; avail_js = js; }

int main (void)
{
	int i, before;
	const float vals[] = { 0, 1, 2, 3, 4, 7, -1 };
	char cmd[CMD_LINE_SIZE];
	const modentry_t base = {"data1", MOD_BASE}, expansion = {"portals", MOD_PORTALS};

	/* a shipped variant reads, notes and rotates as 3 */
	set (3, 1, 0, 1);
	CHECK(M_Game_GamecodeShown () == 3, "3 shows as jsHexen2");
	CHECK(!strcmp (M_Game_GamecodePackage ()->label, "jsHexen2"), "the shipped variant is named");
	CHECK(M_Game_GamecodePackage ()->detail &&
	      strstr (M_Game_GamecodePackage ()->detail, "-portals"),
	      "jsHexen2 carries its scope note");
	M_Game_RotateGamecode (1);
	CHECK(sv_gamecode == 0, "right from jsHexen2 wraps to 0, got %g", sv_gamecode);
	set (3, 1, 0, 1); M_Game_RotateGamecode (-1);
	CHECK(sv_gamecode == 1, "left from jsHexen2 is Bundled, got %g", sv_gamecode);
	set (1, 1, 0, 1); M_Game_RotateGamecode (1);
	CHECK(sv_gamecode == 3, "right from Bundled reaches jsHexen2, got %g", sv_gamecode);

	/* an archived 3 on a build without the variant reads Bundled and the
	 * first press moves off Bundled (the audit's inert press) */
	set (3, 1, 0, 0);
	CHECK(M_Game_GamecodeShown () == 1, "unshipped 3 shows as Bundled");
	CHECK(!strcmp (M_Game_GamecodePackage ()->label, "Bundled"), "the unshipped variant names its fallback");
	CHECK(!M_Game_GamecodePackage ()->detail ||
	      !strstr (M_Game_GamecodePackage ()->detail, "-portals"),
	      "no jsHexen2 note when it is not shipped");
	M_Game_RotateGamecode (1);
	CHECK(sv_gamecode == 0, "right from an unshipped 3 moves to 0, got %g", sv_gamecode);
	set (3, 1, 0, 0); M_Game_RotateGamecode (-1);
	CHECK(sv_gamecode == 0, "left from an unshipped 3 moves to 0, got %g", sv_gamecode);
	set (3, 0, 0, 1);
	CHECK(M_Game_GamecodeShown () == 0, "3 with no bundle at all shows the install's");
	CHECK(!M_Game_GamecodePackage ()->detail, "and has no jsHexen2 note");
	CHECK(!strcmp (M_Game_GamecodePackage ()->label, "Pak"), "no loose override, install reads Pak");
	M_Game_RotateGamecode (1);
	CHECK(sv_gamecode == 3, "an inert selector leaves the archived preference intact");

	set (0, 1, 1, 1);
	CHECK(!strcmp (M_Game_GamecodePackage ()->label, "Loose"), "install reads Loose over a pak");
	M_Game_RotateGamecode (-1);
	CHECK(sv_gamecode == 3, "left from Loose wraps to jsHexen2");
	M_Game_RotateGamecode (-1);
	CHECK(sv_gamecode == 2 && !strcmp (M_Game_GamecodePackage ()->label, "Pak"), "choose pak over Loose");
	M_Game_RotateGamecode (-1);
	CHECK(sv_gamecode == 1, "left from Pak goes to Bundled");

	/* no press is ever inert: every start moves to a state not shown */
	for (i = 0; i < (int)(sizeof(vals) / sizeof(vals[0])); i++)
	{
		int b, k, j;
		for (b = 0; b < 2; b++) for (k = 0; k < 2; k++) for (j = 0; j < 2; j++)
		{
			int dirn;
			for (dirn = -1; dirn <= 1; dirn += 2)
			{
				set (vals[i], b, k, j);
				before = M_Game_GamecodeShown ();
				const pr_gamecode_package_t *p = PR_GamecodePackage (before, NULL);
				CHECK(PR_GamecodeHasChoice (NULL) == (b || k), "availability bundle %d pak %d js %d", b, k, j);
				CHECK(strlen (p->label) <= 12 && strlen (p->description) <= M_ROWNOTE_MAX &&
				      (!p->detail || strlen (p->detail) <= M_ROWNOTE_MAX), "text for %s fits", p->label);
				M_Game_RotateGamecode (dirn);
				if (b || k)	/* more than one reachable state */
					CHECK(M_Game_GamecodeShown () != before,
					      "press %d from %g (bundle %d pak %d js %d) stays on %d", dirn, vals[i], b, k, j, before);
			}
		}
	}

	/* unknown values read as 1 */
	set (7, 1, 0, 1);
	CHECK(M_Game_GamecodeShown () == 1, "7 shows as Bundled");
	CHECK(!strcmp (M_Game_GamecodePackage ()->label, "Bundled"), "unknown choice names Bundled");

	/* The mod has no choice. Only Portals has an override hiding a pak. */
	set (1, 0, 0, 0);
	mods_loose[MOD_PORTALS] = true;
	M_Mods_InitGamecode (GAMECODE_PAKONLY);
	CHECK(!M_Mods_GamecodeChoice (MOD_BASE) && M_Mods_GamecodeChoice (MOD_PORTALS),
	      "a choice belongs to the highlighted campaign, not the running mod");
	CHECK(mods_gamecode[MOD_BASE] == GAMECODE_INSTALL && mods_gamecode[MOD_PORTALS] == GAMECODE_PAKONLY,
	      "the shared pak preference folds independently");
	M_Mods_RotateGamecode (MOD_PORTALS, 1);
	CHECK(!strcmp (PR_GamecodePackage (mods_gamecode[MOD_PORTALS], &mods_loose[MOD_PORTALS])->label, "Loose"),
	      "an unmounted expansion labels its own loose override");
	CHECK(sv_gamecode == 1, "preview changed the live mod preference");
	strcpy (cmd, "game data1\n");
	M_Mods_ApplyGamecode (&base, cmd);
	CHECK(!strcmp (cmd, "game data1\n"), "an untouched row inherited another row's choice");
	M_Mods_RotateGamecode (MOD_PORTALS, 1);
	M_Mods_ApplyGamecode (&expansion, cmd);
	CHECK(!strcmp (cmd, "game portals -gamecode 2\n") && sv_gamecode == 1,
	      "selected Pak must travel with the switch, not the outgoing config");
	mods_editing = true;
	strcpy (cmd, "game mod\n");
	M_Mods_ApplyGamecode (&expansion, cmd);
	CHECK(!M_Mods_GamecodeChoice (MOD_PORTALS) && !strcmp (cmd, "game mod\n"),
	      "a package stack inherited the campaign choice");
	mods_editing = false;
	M_Mods_InitGamecode (GAMECODE_INSTALL);
	cmd[0] = 0;
	M_Mods_ApplyGamecode (&expansion, cmd);
	CHECK(sv_gamecode == 1, "reopening the menu must drop unconfirmed choices");
	M_Mods_RotateGamecode (MOD_PORTALS, -1);
	M_Mods_ApplyGamecode (&expansion, cmd);
	CHECK(sv_gamecode == GAMECODE_PAKONLY && !cmd[0], "same campaign should apply without a game reset");
	vanilla = 1;
	CHECK(!M_Mods_GamecodeChoice (MOD_PORTALS), "vanilla forbids the Pak override in previews too");

	if (failures)
		return 1;
	printf ("ok\n");
	return 0;
}
'''


def run_menu_fixture(cc, s, td):
    menu = s["menu"]
    try:
        limit = re.search(r'^#define\s+M_ROWNOTE_MAX\s+\d+', menu, re.M)
        if not limit:
            raise ValueError("M_ROWNOTE_MAX not found")
        src = (gamecode_defines(s["progs_h"]) + MENU_PRELUDE + limit.group(0) + "\n"
               + package_table(s["pr"])
               + "".join(function_body(s["pr"], f) for f in (
                   "PR_GamecodeWanted", "PR_GamecodeSelectable", "PR_GamecodeShown",
                   "PR_GamecodeStep", "PR_GamecodeHasChoice", "PR_GamecodePackage"))
               + function_body(menu, "M_Game_GamecodeShown")
               + function_body(menu, "M_Game_GamecodePackage")
               + function_body(menu, "M_Game_RotateGamecode")
               + "".join(function_body(menu, f) for f in (
                   "M_Mods_InitGamecode", "M_Mods_GamecodeChoice", "M_Mods_RotateGamecode",
                   "M_Mods_ApplyGamecode")) + MENU_HARNESS)
    except ValueError as e:
        return str(e)
    c = Path(td) / "m.c"
    exe = Path(td) / "m"
    c.write_text(src)
    r = subprocess.run([cc, "-std=c99", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                        "-o", str(exe), str(c)], capture_output=True, text=True)
    if r.returncode:
        return "does not build against the menu harness:\n" + r.stderr[-3000:]
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    if r.returncode or "ok" not in r.stdout.splitlines():
        return r.stdout[-3000:] or ("exit %d" % r.returncode)
    return None


def package_table(src):
    end = src.index("} pr_gamecode_packages[] = {")
    start = src.rindex("static const struct {", 0, end)
    return src[start:src.index("\n", src.index("#define PR_GAMECODE_COUNT", end)) + 1]


def gamecode_defines(src):
    d = re.findall(r"^#define\tGAMECODE_\w+\t+\d+\n", src, re.M)
    end = src.index("} pr_gamecode_package_t;") + len("} pr_gamecode_package_t;")
    return "".join(d) + src[src.rindex("typedef struct {", 0, end):end] + "\n"


FUNCS = ("PR_GamecodeWanted", "PR_LatchGamecode", "PR_GamecodeState",
         "PR_GamecodeIsUpdated", "PR_GamecodeIsPakOnly", "PR_GamecodeAvailable",
         "PR_GamecodeVariantAvailable", "PR_BundledProgsPath", "PR_NoteVariantFallback",
         "PR_JsHexen2Version", "PR_LoadBundledImage")


def load_block(src):
    """PR_LoadProgs' bundle branch, from the PR_BundledProgsPath call up to
    the pak-only branch: the if and its body."""
    body = function_body(src, "PR_LoadProgs")
    a = body.find("\t\tif (PR_BundledProgsPath (progname,")
    b = body.find("\t\telse if (PR_GamecodeIsPakOnly ())", a)
    if a < 0 or b < 0:
        raise ValueError("PR_LoadProgs' bundle branch not found")
    return body[a:b]


def run_fixture(cc, s, td):
    """Returns None on pass, else the failure text."""
    try:
        src = (PRELUDE + gamecode_defines(s["progs_h"]) + STUBS + package_table(s["pr"])
               + "static void PR_NoteVariantFallback (int v, const char *gamedir, const char *progname);\n"
               + "".join(function_body(s["pr"], f) for f in FUNCS)
               + HARNESS.replace("LOAD_BLOCK", load_block(s["pr"])))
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
    damaged = Path(td) / "damaged"
    good, bad = b"x" * 200, b"x" * 10
    # damaged: the variant image is truncated, and so is data1's flat one
    for b, flat1, var in ((with_v, good, good), (without_v, good, None), (damaged, bad, bad)):
        for rel in ("data1/progs.dat", "data1/progs2.dat", "portals/progs.dat"):
            (b / rel).parent.mkdir(parents=True, exist_ok=True)
            (b / rel).write_bytes(flat1 if rel.startswith("data1") else good)
        if var is not None:
            p = b / "variants/jshexen2/portals/progs.dat"
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(var)
    r = subprocess.run([str(exe), str(with_v), str(without_v), str(damaged)], capture_output=True, text=True)
    if r.returncode or "ok" not in r.stdout.splitlines():
        return r.stdout[-3000:] or ("exit %d" % r.returncode)
    return None


def source_checks(s):
    errs = []
    # jsp_* switches: every one the shipped trees read, and upstream's list.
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
            elif reg[name] != JSP_DEFAULTS.get(name, "0"):
                errs.append("%s defaults to %s, not the maintainer's %s"
                            % (name, reg[name], JSP_DEFAULTS.get(name, "0")))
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
    return errs + composition_checks(FLAKE.read_text())


def flake_block(flake, name):
    """The text of `name = ...` up to the next sibling package definition."""
    m = re.search(r"^          %s =" % re.escape(name), flake, re.M)
    if not m:
        return None
    nxt = re.search(r"^          [\w-]+ =(?: |$)", flake[m.end():], re.M)
    return flake[m.start():m.end() + (nxt.start() if nxt else len(flake))]


def composition_checks(flake):
    """Every bundled output carries the variant.  ci.yml inspects the built
    release tree too; this catches the two bundles CI does not build."""
    errs = []
    want = {
        "bundleClient": ["cp -r ${jshexen2Pkg}/share/hexenwail/variants $out/share/hexenwail/"],
        "h2ded-bundled": ["cp -r ${jshexen2Pkg}/share/hexenwail/variants $out/share/hexenwail/"],
        "release": ["${self.packages.${system}.gamecode-jshexen2}/share/hexenwail/variants \\\n"
                    "              $out/release/gamecode/",
                    "${self.packages.${system}.gamecode-jshexen2}/share/hexenwail/variants \\\n"
                    "              $out/release/linux-x86_64/share/hexenwail/"],
    }
    for name, needles in want.items():
        block = flake_block(flake, name)
        if block is None:
            errs.append("flake.nix: no %s package" % name)
            continue
        for n in needles:
            if n not in block:
                errs.append("flake.nix: %s does not compose the jsHexen2 variant (%s)" % (name, n.split("\n")[-1].strip()))
        if name != "release" and "jshexen2Pkg = self.packages.${system}.gamecode-jshexen2;" not in block:
            errs.append("flake.nix: %s does not take its variant from packages.gamecode-jshexen2" % name)
    return errs


def check(cc, s, td):
    errs = source_checks(s)
    if errs:
        return "\n".join(errs)
    return run_fixture(cc, s, td) or run_menu_fixture(cc, s, td)


HIT = """		if (Sys_FileType(out) == FS_ENT_FILE)
		{
			PR_NoteVariantFallback (-1, NULL, NULL);
"""
MISS = "\t\tPR_NoteVariantFallback (v, gamedir, progname);\n\t}\n"

# (name, file, old, new, count): each must make check() fail.
MUTANTS = [
    ("the pre-#164 clamp: 3 reads as 1", "pr",
     "raw < PR_GAMECODE_COUNT ?", "raw < GAMECODE_JSHEXEN2 ?", 1),
    ("unknown values select the install", "pr",
     "raw < PR_GAMECODE_COUNT ? raw : GAMECODE_BUNDLE;",
     "raw < PR_GAMECODE_COUNT ? raw : GAMECODE_INSTALL;", 1),
    ("a variant miss declines instead of falling back to Updated", "pr",
     MISS, "\t\tPR_NoteVariantFallback (v, gamedir, progname);\n\t\treturn false;\n\t}\n", 1),
    ("the fallback is silent", "pr", MISS, "\t}\n", 1),
    ("the fallback is said on every map", "pr",
     "\tif (!strcmp (note, last))\n\t\treturn;\n", "", 1),
    ("a loaded variant does not re-arm the note", "pr",
     "\t\tlast[0] = '\\0';\n", "", 1),
    ("an unshipped variant is sent to -portals", "pr",
     "\tif (!PR_GamecodeVariantAvailable (v))\n",
     "\tif (0)\n", 1),
    ("the variant skips the user-directory stand-down", "pr",
     "\tif (FS_UserdirHasFile (gamedir, progname))\n\t\treturn false;\n", "", 1),
    ("a Quake mode's gamedir is not data1", "pr",
     "\t    !(path_id == 1U && FS_QuakeModeForGame (fs_gamedir_nopath) != FS_QUAKE_NONE))\n",
     "\t    1)\n", 1),
    ("a Quake mode's gamedir is any gamedir", "pr",
     "\t    !(path_id == 1U && FS_QuakeModeForGame (fs_gamedir_nopath) != FS_QUAKE_NONE))\n",
     "\t    !(FS_QuakeModeForGame (fs_gamedir_nopath) != FS_QUAKE_NONE))\n", 1),
    ("the variant path loses its namespace", "pr",
     '"%s/variants/%s/%s/%s"', '"%s/%s/%s/%s"', 1),
    ("a variant image carries no fallback", "pr",
     HIT + "\t\t\tq_snprintf (fallback, fallbacksz,", HIT + "\t\t\tif (0) q_snprintf (fallback, fallbacksz,", 1),
    ("a damaged variant goes straight to the install's file", "pr",
     "\t\t\tif (!progs && fallback[0])\n\t\t\t\tprogs = PR_LoadBundledImage (fallback, hunkmark);\n", "", 1),
    # Also hits PR_LoadBundledHWProgs, which the harness does not compile.
    ("a damaged image's hunk is not released", "pr",
     "\t\tHunk_FreeToLowMark (hunkmark);\n\t\treturn NULL;\n", "\t\t(void)hunkmark;\n\t\treturn NULL;\n", 2),
    ("IsUpdated covers state 1 only", "pr",
     "\treturn pr_gamecode_packages[PR_GamecodeState()].source == GAMECODE_BUNDLE;\n",
     "\treturn PR_GamecodeState() == GAMECODE_BUNDLE;\n", 1),
    ("Pak never steps over loose files", "pr",
     "\treturn pr_gamecode_packages[PR_GamecodeState()].source == GAMECODE_PAKONLY;\n",
     "\treturn false;\n", 1),
    ("availability ignores -vanillaprogs", "pr",
     "\tif (!dir || !PR_GamecodeAvailable())\n", "\tif (!dir)\n", 1),
    ("availability asks about a file, not the variant's directory", "pr",
     "\treturn (Sys_FileType(path) == FS_ENT_DIRECTORY);\n", "\treturn (Sys_FileType(path) == FS_ENT_FILE);\n", 1),
    ("the identity matches inside a longer string", "pr",
     "\t\tif (i > 0 && pr_strings[i - 1] != '\\0')\n\t\t\tcontinue;\n", "", 1),
    ("the identity version is unbounded", "pr",
     "\t\tif (n >= sizeof(version))\n\t\t\tn = sizeof(version) - 1;\n", "\t\tif (n >= 64)\n\t\t\tn = 63;\n", 1),
    ("the menu offers the variant unconditionally", "pr",
     "? PR_GamecodeVariantAvailable (state) : PR_GamecodeAvailable ();",
     "? true : PR_GamecodeAvailable ();", 1),
    ("the rotation starts from the raw value (the inert press)", "menu",
     "\tint shown = M_Game_GamecodeShown ();\n",
     "\tint shown = PR_GamecodeWanted ((int)Cvar_VariableValue(\"sv_gamecode\"));\n", 1),
    ("the row shows an unshipped variant as jsHexen2", "pr",
     "\twhile (!PR_GamecodeSelectable (state, loose))\n",
     "\twhile (state != GAMECODE_JSHEXEN2 && !PR_GamecodeSelectable (state, loose))\n", 1),
    ("the label reads the raw cvar", "menu",
     "PR_GamecodePackage (M_Game_GamecodeShown (), NULL)",
     "PR_GamecodePackage (PR_GamecodeWanted ((int)Cvar_VariableValue(\"sv_gamecode\")), NULL)", 1),
    ("a jsp switch goes unregistered", "pr",
     '\t{"jsp_levelup",\t\t"1", CVAR_ARCHIVE},\n', "", 1),
    ("a jsp switch defaults on", "pr",
     '\t{"jsp_golembox",\t"0", CVAR_ARCHIVE},\n', '\t{"jsp_golembox",\t"1", CVAR_ARCHIVE},\n', 1),
    ("a jsp switch defaults off", "pr",
     '\t{"jsp_torchblaze",\t"1", CVAR_ARCHIVE},\n', '\t{"jsp_torchblaze",\t"0", CVAR_ARCHIVE},\n', 1),
]

CONTROLS = [
    ("a comment in PR_BundledProgsPath", "pr",
     "\tv = PR_GamecodeState ();\n\tif (pr_gamecode_packages[v].dir)\n",
     "\t/* control */\n\tv = PR_GamecodeState ();\n\tif (pr_gamecode_packages[v].dir)\n", 1),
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
    errs = lockstep_checks()
    if errs:
        sys.exit("FAIL: jsHexen2 variant lockstep (#731):\n  " + "\n  ".join(errs))
    srcs = {"pr": PR.read_text(), "progs_h": PROGS_H.read_text(), "menu": MENU.read_text()}
    with tempfile.TemporaryDirectory() as td:
        err = check(cc, srcs, td)
        if err:
            sys.exit("FAIL: sv_gamecode jsHexen2 variant (#164, #163):\n" + err)
        if args.no_mutants:
            return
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
