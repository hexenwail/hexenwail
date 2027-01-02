#!/usr/bin/env python3
"""Options > Game > jsHexen2 Progs: a Preset row, then one row per jsp_* switch
(GitHub #731), the built-ins and any the loaded game code defines (#754).

jsHexen2-progs' optional redesigns are jsp_* cvars that pr_edict.c registers
and the progs reads with cvar().  The submenu leads with a Preset row (Raven
1.12a (Classic) = every switch 0, Full = every switch 1, Custom = anything
else, always derived from the switches), lists one on/off row per switch and,
as jsHexen2's own engine does, offers a switch only where the loaded progs
defines a marker function of the same name. PR_ScanJspSwitches keeps a
per-image list of up to 32 markers separate from the cvars that persist
across mods.

Compiles the real jsp_rows table and every M_Jsp_* function, M_Menu_Jsp_f,
M_DrawRowNote, M_Menu_Game_f, the Game menu's enum and M_Game_Key out of
engine/hexen2/menu.c, and the real pr_jsp_switches table and switch pool
(PR_AddJspSwitch, PR_ScanJspSwitches, PR_RegisterJspSwitch_f,
PR_WriteJspSwitches, PR_JspSwitchCount, PR_JspSwitchName) out of
engine/h2shared/pr_edict.c, against stubs that keep a cvar list the way
cvar.c does and record what is drawn, and checks:

  * Enter on the Game menu's GAME_JSHEXEN2 row opens the submenu, Escape
    there returns to Game with the cursor still on that row;
  * the registered defaults read Custom;
  * the Preset row: Enter rotates Custom -> Classic (all 0) -> Full (all 1)
    -> Custom (the mix it left, restored), Left rotates the other way;
    toggling one switch away from Full or Classic reads Custom at once, and
    that mix is the one Custom restores;
  * every switch row toggles its own cvar and no other, by Enter and arrows;
  * availability: with a running game, a row whose marker the progs lacks
    reads "--", takes no press and notes why; with none of the markers the
    status line says so and the Preset row is inert too; with no running
    game every row toggles and the status says what they apply to, and on a
    client attached to a remote server it says the host's settings apply;
  * the cursor wraps over all rows and the search filter hides rows;
  * a progs' own jsp_* markers: each new one is registered once, archived,
    default on unless its leading literal return specifies off, in progs
    order; one that is already a cvar (built-in or
    someone else's), a command or an alias is left alone; malformed names
    are not registered; loading the progs again registers nothing new;
  * v6 and v7 return operands, clipped labels and wrapped tooltips, and
    readable fallback labels for empty, computed, named or invalid returns;
    reserved engine text and changed built-in text, and presets that count
    the mod's live markers but never apply to another mod's settings;
  * scrolling: past nine rows the list scrolls with the cursor, rows draw at
    their window position, the arrows and scrollbar show, the footer stays
    put, the pointer maps to the window, and the filter scrolls to its row;
  * register_jsp_switch, which config.cfg uses, registers quietly, says why
    when it cannot, and PR_WriteJspSwitches writes the registration and
    value for each assigned switch (including a saved zero), nothing for
    bare registrations, and hides the pool from Cvar_WriteVariables until
    PR_WriteJspSwitchesDone;
  * 23 and 32 custom markers, overflow, changing mods and reloading config,
    and Full/Classic with all 32 bits in use even with a full archive.

and, as source checks:

  * the table's cvars are exactly the jsp_* cvars pr_edict.c registers, each
    once, so a switch added there without a row fails here;
  * every row's cvar has a marker function in gamecode/hc/portals (the tree
    that carries all built-ins), so a row cannot name a switch no progs defines;
  * labels fit the 14-column label field, notes M_ROWNOTE_MAX, and the
    longest preset name ends inside the 320-unit canvas;
  * the Game menu draws the row, and M_Draw and M_Keydown dispatch m_jshexen2;
  * PR_LoadProgs scans for markers, PR_Init adds register_jsp_switch, and
    Host_WriteConfiguration writes the pool ahead of the cvars.

Every run also applies mutations in memory and requires each to be caught,
plus a control that must still pass.

Stock python3 and a C compiler; extended.yml.

  python3 tools/test_jsp_menu.py
"""
from pathlib import Path
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
MENU = ROOT / "engine/hexen2/menu.c"
MENU_H = ROOT / "engine/hexen2/menu.h"
PR = ROOT / "engine/h2shared/pr_edict.c"
PROGS_H = ROOT / "engine/h2shared/progs.h"
HOST = ROOT / "engine/rust/src/host_config.rs"
PORTALS = ROOT / "gamecode/hc/portals"
LABEL_COLS = 15		# "Field of View :": x=76 to the value column at x=220 leaves 18
PRESET_X = 132		# where M_Jsp_Draw prints the preset's name

DEFAULTS = {"jsp_baglist": 0, "jsp_golembox": 0, "jsp_hammerreturn": 1, "jsp_levelup": 1,
            "jsp_loosedrops": 0, "jsp_monstermovement": 1, "jsp_swimstrokes": 1,
            "jsp_tempestcharge": 1,
            "jsp_torchblaze": 1, "jsp_tornado": 0}


def function_body(src, name):
    # A callback parameter has parentheses of its own.
    m = re.search(r"^(?:static )?[^\n;]*\b%s \([^\n;]*\)\n\{" % re.escape(name), src, re.M)
    if not m:
        raise ValueError("%s not found" % name)
    depth, i = 1, m.end()
    while depth:
        depth += (src[i] == "{") - (src[i] == "}")
        i += 1
    return src[m.start():i] + "\n"


def block(src, start, end):
    i = src.find(start)
    if i < 0:
        raise ValueError("%r not found" % start)
    j = src.find(end, i)
    if j < 0:
        raise ValueError("%r not found after %r" % (end, start))
    return src[i:j + len(end)] + "\n"


def registered(pr):
    """[(name, default string)] in pr_jsp_switches order."""
    m = re.search(r"static cvar_t\s+pr_jsp_switches\[\]\s*=\s*\{(.*?)\};", pr, re.S)
    if not m:
        raise ValueError("pr_jsp_switches not found in pr_edict.c")
    return re.findall(r'\{\s*"(jsp_\w+)",\s*"([^"]*)"', m.group(1))


def table(menu):
    m = re.search(r"\} jsp_rows\[\] =\n\{(.*?)\n\};", menu, re.S)
    if not m:
        raise ValueError("jsp_rows not found in menu.c")
    return re.findall(r'\{\s*"(jsp_\w+)",\s*"([^"]*)",\s*"([^"]*)"\s*\}', m.group(1))


PRELUDE = r'''
#include <assert.h>
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int qboolean;
typedef unsigned char byte;
#define COMPILE_TIME_ASSERT(name, x) typedef int dummy_ ## name[(x) ? 1 : -1]
#include "pr_comp.h"
#define true 1
#define false 0
#define __thisfunc__ __func__
#define K_ENTER 13
#define K_ESCAPE 27
#define K_UPARROW 128
#define K_DOWNARROW 129
#define K_LEFTARROW 130
#define K_RIGHTARROW 131
enum m_state_e { m_none, m_options, m_game, m_jshexen2 };
enum { key_game, key_menu };
enum { ca_disconnected, ca_connected };
static enum m_state_e m_state;
static qboolean m_entersound;
static int menu_mouse_y = -1;
static double realtime;
static struct { int state; qboolean demoplayback; } cls;
static int dest;
static void Key_SetDest (int d) { dest = d; }
static int sounds;
static void S_LocalSound (const char *name) { (void)name; sounds++; }
static void ScrollTitle (const char *pic) { (void)pic; }
static void M_Menu_Options_f (void) { m_state = m_options; }
static int hover = -1, hover_items = -1;
static int M_MouseToMenuItem (int y, int first, int h, int n) { (void)y; (void)first; (void)h; hover_items = n; return hover < n ? hover : -1; }
static int q_isalnum (int c) { return isalnum (c); }
static int q_isprint (int c) { return isprint (c); }
static int q_toupper (int c) { return toupper (c); }
static size_t q_strlcpy (char *dst, const char *src, size_t size)
{
	size_t n = strlen (src);
	if (size)
	{
		size_t c = (n >= size) ? size - 1 : n;
		memcpy (dst, src, c);
		dst[c] = 0;
	}
	return n;
}

/* the console: what was printed, and how often */
static char conbuf[8192];
static int con_lines, con_dlines;
static void Con_Printf (const char *fmt, ...)
{
	va_list ap;
	size_t n = strlen (conbuf);
	va_start (ap, fmt);
	vsnprintf (conbuf + n, sizeof (conbuf) - n, fmt, ap);
	va_end (ap);
	con_lines++;
}
static void Con_DPrintf (const char *fmt, ...) { (void)fmt; con_dlines++; }

/* the search filter, as a plain case-insensitive substring */
static char filter[32];
static qboolean M_Filter_Active (void) { return filter[0] != 0; }
static void M_Filter_Clear (void) { filter[0] = 0; }
static void M_Filter_Draw (int x, int y) { (void)x; (void)y; }
static qboolean M_Filter_Matches (const char *label)
{
	const char *p;
	size_t n = strlen (filter), i;
	for (p = label; *p; p++)
	{
		for (i = 0; i < n && p[i] && tolower ((unsigned char)p[i]) == tolower ((unsigned char)filter[i]); i++)
			;
		if (i == n)
			return true;
	}
	return false;
}
static qboolean M_Filter_HandleKey (int k)
{
	size_t n = strlen (filter);
	if (k < 32 || k > 126 || n + 1 >= sizeof (filter))
		return false;
	filter[n] = (char)k;
	filter[n + 1] = 0;
	return true;
}

/* commands, as Cmd_Exists sees them */
static const char *commands[] = { "jsp_cmd", "register_jsp_switch", "edict" };
static qboolean Cmd_Exists (const char *name)
{
	size_t i;
	for (i = 0; i < sizeof (commands) / sizeof (commands[0]); i++)
		if (!strcmp (commands[i], name))
			return true;
	return false;
}
static qboolean Cmd_AliasExists (const char *name) { return !strcmp (name, "jsp_alias"); }
static int cmd_argc;
static const char *cmd_argv[4];
static int Cmd_Argc (void) { return cmd_argc; }
static const char *Cmd_Argv (int i) { return (i < cmd_argc) ? cmd_argv[i] : ""; }

/* a cvar list with cvar.c's rules: a name is registered once, never over a
 * command, and the cvar_t and its name are kept from then on */
#define CVAR_NONE 0u
#define CVAR_ARCHIVE 1u
typedef struct cvar_s
{
	const char *name;
	const char *string;
	unsigned int flags;
	float value;
	int integer;
	void *callback;
	struct cvar_s *next;
	const char *default_string;
	char buf[16];	/* the stub's own: where Cvar_SetValue points string */
} cvar_t;
static cvar_t *cvars[512];
static int ncvars, refused;
static cvar_t *Cvar_FindVar (const char *name)
{
	int i;
	for (i = 0; i < ncvars; i++)
		if (!strcmp (cvars[i]->name, name))
			return cvars[i];
	return NULL;
}
static char *Z_Strdup (const char *s)
{
	char *copy = malloc (strlen (s) + 1);
	assert (copy);
	return strcpy (copy, s);
}
#define Z_Free free
static void Cvar_RegisterVariable (cvar_t *v)
{
	if (Cvar_FindVar (v->name) || Cmd_Exists (v->name))
	{
		refused++;
		return;
	}
	assert (ncvars < 512);
	v->default_string = Z_Strdup (v->string);
	v->value = (float)atof (v->string);
	cvars[ncvars++] = v;
}
static cvar_t *must_find (const char *name)
{
	cvar_t *v = name ? Cvar_FindVar (name) : NULL;
	if (!v)
	{
		fprintf (stderr, "unregistered cvar %s\n", name ? name : "(null)");
		abort ();
	}
	return v;
}
static float Cvar_VariableValue (const char *name) { return must_find (name)->value; }
static void Cvar_SetValue (const char *name, float v)
{
	cvar_t *c = must_find (name);
	c->value = v;
	snprintf (c->buf, sizeof (c->buf), "%g", v);
	c->string = c->buf;
}

static void Cvar_SetQuick (cvar_t *v, const char *s) { Cvar_SetValue (v->name, (float)atof (s)); }

/* Use the real progs formats and v6 conversion routines. */
#define Hunk_AllocName(size, name) calloc (1, size)
#define LittleShort(n) (n)
#define LittleLong(n) (n)
static int pr_globals[70004];
#define G_INT(n) pr_globals[n]
static char pr_strings[1024] = "\0I+\0IMMEDIATE\0named\0LCL+";
static int pr_stringssize = sizeof (pr_strings);
static dstatement_t statements[65], *pr_statements = statements;
static ddef_t defs[64], *pr_globaldefs = defs;
static dprograms_t progs_image, *progs = &progs_image;
static dfunction_t pr_functions[64];
static const char *pr_fnames[64];
static const char *PR_GetString (int num) { return pr_fnames[num]; }
static struct { int active; } sv;
'''

HARNESS = r'''

static const char *at (int x, int y)
{
	int i;
	for (i = 0; i < nprinted; i++)
		if (printed[i].y == y && (x < 0 || printed[i].x == x))
			return printed[i].text;
	return NULL;
}
static int check_at (int y)
{
	int i;
	for (i = 0; i < ncheck; i++)
		if (checkbox_y[i] == y)
			return checkbox_on[i];
	return -1;
}
static int char_at (int x, int y)
{
	int i;
	for (i = 0; i < nchars; i++)
		if (chars[i].x == x && chars[i].y == y)
			return chars[i].c;
	return -1;
}
static int chars_in_column (int x)
{
	int i, n = 0;
	for (i = 0; i < nchars; i++)
		n += chars[i].x == x;
	return n;
}
static void draw (void)
{
	nprinted = ncheck = nchars = 0;
	cursor_y = -1;
	M_Jsp_Draw ();
}
#define ROWY(i) (92 + 8*(i))
#define SW(s) ((s) + 1)		/* switch s's row */
#define SWITCH_Y(s) ROWY (SW (s) - jsp_top)
#define SHOWN (JSP_ITEMS < jsp_visible ? JSP_ITEMS : jsp_visible)
#define STATUS (at (-1, ROWY (SHOWN)))
#define NOTE (at (-1, ROWY (SHOWN + 1)))
#define NOTE2 (at (-1, ROWY (SHOWN + 2)))
#define PRESET (at (PRESET_X, ROWY (JSP_PRESET - jsp_top)))
static int streq (const char *a, const char *b) { return a && b && !strcmp (a, b); }
static void set_mix (unsigned mix) { int s; for (s = 0; s < JSP_SWITCHES; s++) Cvar_SetValue (M_Jsp_Cvar (s), (mix >> s) & 1); }
static unsigned mix_now (void) { int s; unsigned m = 0; for (s = 0; s < JSP_SWITCHES; s++) if (Cvar_VariableValue (M_Jsp_Cvar (s))) m |= 1u << s; return m; }
static void reset_defaults (void) { int i; for (i = 0; i < ncvars; i++) cvars[i]->value = (float)atof (cvars[i]->default_string); }
static unsigned all_of (int n) { return n >= 32 ? ~0u : (1u << n) - 1; }
#define FAIL(...) do { printf (__VA_ARGS__); putchar ('\n'); return 1; } while (0)

/* "load" a progs with these functions through the engine's marker scan. */
static void load_progs (const char **names, int n)
{
	int i;
	assert (n <= 64);
	for (i = 0; i < n; i++)
	{
		pr_fnames[i] = names[i];
		pr_functions[i].s_name = i;
		pr_functions[i].first_statement = i + 1;
	}
	progs->numfunctions = n;
	PR_ScanJspSwitches ();
	sv.active = 1;
}
static void load_builtins (unsigned mask)
{
	const char *names[JSP_BUILTIN];
	int i, n = 0;
	for (i = 0; i < JSP_BUILTIN; i++)
		if ((mask >> i) & 1)
			names[n++] = jsp_rows[i].cvar;
	load_progs (names, n);
}
static void command (const char *a0, const char *a1)
{
	cmd_argv[0] = a0;
	cmd_argv[1] = a1;
	cmd_argc = a1 ? 2 : 1;
	PR_RegisterJspSwitch_f ();
}
static void restore (const char *name, const char *value)
{
	cmd_argv[0] = "register_jsp_switch";
	cmd_argv[1] = name;
	cmd_argv[2] = value;
	cmd_argc = 3;
	PR_RegisterJspSwitch_f ();
}

static int test_literals (void)
{
	static const char *mod[] = { "jsp_jump", "jsp_sprint", "jsp_fromcfg", "jsp_baglist" };
	int i, n;
	cvar_t *jump, *sprint;
	char all[257];
	/* v6: a global in the unsigned half of the operand range. */
	dstatement_v6_t st[5] = { {0}, {OP_RETURN, (short)45000, 0, 0},
		{OP_RETURN, 100, 0, 0}, {0}, {OP_RETURN, (short)45000, 0, 0} };
	ddef_v6_t def[] = { {ev_string, 45000, 1}, {ev_string, 100, 4} };

	pr_statements = PR_ConvertV6Stmts (st, 5);
	pr_globaldefs = PR_ConvertV6Defs (def, 2);
	progs->numglobaldefs = 2;
	pr_globals[45000] = 32;
	pr_globals[100] = 128;
	strcpy (pr_strings + 32, "Big Jump|Jump twice as high.|off");
	strcpy (pr_strings + 128, "Quick Feet|Running\nspeed");
	load_progs (mod, 4);
	free (pr_statements);
	free (pr_globaldefs);
	pr_statements = statements;
	pr_globaldefs = defs;
	pr_strings[32] = pr_strings[128] = 0; /* the menu must own the text */
	jump = must_find (mod[0]);
	sprint = must_find (mod[1]);
	if (jump->value || !streq (jump->default_string, "0")) FAIL ("|off not honoured");
	if (sprint->value != 1 || !streq (sprint->default_string, "1")) FAIL ("missing default-on");
	if (Cvar_VariableValue (mod[2]) || !streq (must_find (mod[2])->default_string, "1"))
		FAIL ("config zero lost or reset value not updated");
	if (!streq (must_find (mod[3])->default_string, "0")) FAIL ("overrode built-in default");
	M_Menu_Jsp_f ();
	jsp_cursor = SW (0);
	draw ();
	if (!streq (at (44, cursor_y), "Big Jump                 :") ||
	    !streq (NOTE, "Jump twice as high.")) FAIL ("built-in v6 marker text");
	jsp_cursor = SW (1);
	draw ();
	if (!streq (NOTE, "Jump twice as high.") || check_at (cursor_y) != 0)
		FAIL ("missing v6 tooltip or wrong checkbox");
	M_Jsp_Key ('q');
	draw ();
	if (jsp_cursor != SW (2) || !streq (NOTE, "Running speed") ||
	    !strstr (M_Jsp_Label (jsp_cursor), "Quick Feet")) FAIL ("search by marker label");
	M_Jsp_Key (K_ESCAPE);
	Cvar_SetValue (mod[0], 1);

	/* v7: no truncation to 16 bits. The clipped portions of both fields
	 * must be skipped to reach the final |off, not displayed or executed. */
	progs->numglobaldefs = 1;
	defs[0].type = ev_string;
	defs[0].ofs = 70000;
	defs[0].s_name = 1;
	statements[1].op = OP_RETURN;
	statements[1].a = 70000;
	pr_globals[70000] = 32;
	strcpy (pr_strings + 32, "ABCDEFGHIJKLMNOPQRSTUVWXYextra|");
	memset (pr_strings + 63, 'a', 255);
	strcpy (pr_strings + 318, "Zdiscarded|off");
	load_progs (mod, 1);
	if (jump->value != 1 || !streq (jump->default_string, "0")) FAIL ("reload lost saved on or missed off");
	M_Menu_Jsp_f ();
	jsp_cursor = 0;
	M_Jsp_Key ('x');
	M_Jsp_Key ('y');
	draw ();
	if (jsp_cursor != SW (0) ||
	    !streq (at (44, cursor_y), "ABCDEFGHIJKLMNOPQRSTUVWXY:") || check_at (cursor_y) != 1)
		FAIL ("25-character v7 label or scrolling by filter");
	for (i = 0, n = 0; i < nprinted; i++)
	{
		if (printed[i].y <= ROWY (SHOWN)) continue;
		if (printed[i].y >= ROWY (JSP_VISIBLE + 3) || printed[i].x < 0 ||
		    strlen (printed[i].text) > 38 || n + strlen (printed[i].text) > 256)
			FAIL ("tooltip overlaps search or runs off canvas");
		strcpy (all + n, printed[i].text);
		n += (int)strlen (printed[i].text);
	}
	if (n != 256 || memcmp (all, pr_strings + 63, 256)) FAIL ("tooltip clipped or reordered");
	M_Jsp_Key (K_ESCAPE);

	strcpy (pr_strings + 32, "New Label||off");
	load_progs (mod, 1);
	M_Menu_Jsp_f ();
	draw ();
	if (!streq (NOTE, M_JSP_DYNAMIC_NOTE) || !streq (PR_JspSwitchText (mod[0])->label, "New Label")
	    || !streq (jump->default_string, "0")) FAIL ("empty tooltip or stale metadata");
	/* Valid string bits do not make a named, stripped, numeric, or
	 * computed return an immediate. A bad offset isn't a dynamic string. */
	for (i = 0; i < 7; i++)
	{
		defs[0].s_name = i == 0 ? 14 : i == 1 ? 20 : i == 2 ? pr_stringssize : 1;
		defs[0].type = i == 3 ? ev_float : ev_string;
		pr_globals[70000] = i == 4 ? -1 : i == 5 ? pr_stringssize : 32;
		statements[1].op = i == 6 ? OP_CALL0 : OP_RETURN;
		statements[2].op = OP_RETURN;
		statements[2].a = 70000;
		load_progs (mod, 1);
		draw ();
		if (strncmp (M_Jsp_Label (jsp_cursor), "Jump ", 5) || !streq (NOTE, M_JSP_DYNAMIC_NOTE)
		    || !streq (jump->default_string, "1")) FAIL ("non-literal case %d used as metadata", i);
	}
	/* All seven text-bearing built-ins can change. The other three never
	 * surrender their engine labels or notes. Neither path changes values. */
	statements[1].op = OP_RETURN;
	pr_globals[70000] = 32;
	for (i = 0; i < JSP_BUILTIN; i++)
	{
		const char *name = jsp_rows[i].cvar;
		int fixed = streq (name, "jsp_loosedrops") || streq (name, "jsp_tempestcharge") ||
			    streq (name, "jsp_torchblaze");
		cvar_t *v = must_find (name);
		int initial = atoi (v->default_string);
		Cvar_SetValue (name, !initial);
		strcpy (pr_strings + 32, "ABCDEFGHIJKLMNOPQRSTUVWXYcut|");
		memset (pr_strings + 61, 'z', 260);
		strcpy (pr_strings + 321, "|off");
		load_progs (&name, 1);
		jsp_cursor = SW (i);
		draw ();
		if (fixed)
		{
			if (!streq (at (76, cursor_y), jsp_rows[i].label) || !streq (NOTE, jsp_rows[i].note))
				FAIL ("%s lost reserved text", name);
		}
		else if (!streq (at (44, cursor_y), "ABCDEFGHIJKLMNOPQRSTUVWXY:") || !NOTE ||
			 *NOTE != 'z' || strlen (M_Jsp_Note (jsp_cursor)) != 256 || SHOWN != 4)
			FAIL ("%s missed v7 marker text or clipping", name);
		strcpy (pr_strings + 32, "Changed||off");
		load_progs (&name, 1);
		draw ();
		if (!streq (NOTE, jsp_rows[i].note) || (!fixed && strncmp (M_Jsp_Label (jsp_cursor), "Changed ", 8)))
			FAIL ("%s empty tooltip fallback", name);
		defs[0].s_name = 20; /* hcc -on strips the distinction between local and immediate */
		load_progs (&name, 1);
		draw ();
		if (!streq (at (76, cursor_y), jsp_rows[i].label) || !streq (NOTE, jsp_rows[i].note))
			FAIL ("%s stripped marker kept stale text", name);
		if (v->value != !initial || atoi (v->default_string) != initial)
			FAIL ("%s changed player choice or built-in default", name);
		defs[0].s_name = 1;
	}
	statements[1].op = statements[2].op = OP_DONE;
	progs->numglobaldefs = 0;
	{
		const char *extra[] = { "jsp_pending", "jsp_not_a_marker" };
		command ("register_jsp_switch", extra[0]);
		pr_functions[1].numparms = 1;
		load_progs (extra, 2);
		pr_functions[1].numparms = 0;
		if (Cvar_VariableValue (extra[0]) != 1 || Cvar_FindVar (extra[1]))
			FAIL ("bare registration masked default or parameterized function registered");
	}
	return 0;
}

static int test_mods (void)
{
	char names[2][32][32], line[128], name[32], value[2];
	const char *mods[2][32];
	FILE *f;
	int i, j, before;

	for (i = 0; i < 2; i++)
		for (j = 0; j < 32; j++)
		{
			snprintf (names[i][j], sizeof (names[i][j]), "jsp_mod%d_%02d", i, j);
			mods[i][j] = names[i][j];
		}
	mods[1][31] = mods[0][0];
	load_progs (mods[0], 23);
	if (JSP_SWITCHES != 23 || PR_JspSwitchCount () != 23 || !streq (M_Jsp_Cvar (22), mods[0][22]))
		FAIL ("23 custom markers did not all fit");
	load_progs (mods[0], 32);
	if (JSP_SWITCHES != 32 || mix_now () != ~0u) FAIL ("32 default-on custom markers");
	set_mix (0x80000002u);
	draw ();
	load_progs (mods[1], 32);
	if (JSP_SWITCHES != 32 || mix_now () != 0x7fffffffu)
		FAIL ("mod B wrong rows or shared zero lost");
	Cvar_SetValue (mods[1][31], 1);
	jsp_cursor = 0;
	M_Jsp_Key (K_ENTER);
	if (mix_now () != 0) FAIL ("mod A's Custom mix leaked into mod B");
	Cvar_SetValue (mods[1][31], 1);
	load_progs (mods[0], 32);
	if (mix_now () != 0x80000003u) FAIL ("return to mod A: shared one or private values lost");
	Cvar_SetValue (mods[0][0], 0);

	/* Replay the actual saved lines with an empty switch registry. */
	f = tmpfile ();
	if (!f) FAIL ("tmpfile");
	PR_WriteJspSwitches (f);
	PR_WriteJspSwitchesDone ();
	rewind (f);
	for (i = 0; i < pr_jsp_pool_count; i++)
		free ((void *)pr_jsp_pool[i].default_string);
	ncvars -= pr_jsp_pool_count;
	memset (pr_jsp_pool, 0, sizeof (pr_jsp_pool));
	pr_jsp_pool_count = 0;
	sv.active = 0;
	while (fgets (line, sizeof (line), f))
	{
		if (sscanf (line, "register_jsp_switch %31s %1[01]", name, value) != 2)
			FAIL ("bad config line %s", line);
		restore (name, value);
	}
	fclose (f);
	if (JSP_SWITCHES != JSP_BUILTIN) FAIL ("saved registrations consumed no-game rows");
	load_progs (mods[1], 32);
	if (mix_now () != 0) FAIL ("mod B restart forgot zero choices");
	load_progs (mods[0], 32);
	if (mix_now () != 0x80000002u) FAIL ("mod A restart changed settings");
	restore ("jsp_owned", "0");
	restore ("jsp_cmd", "1");
	restore ("jsp_alias", "1");
	restore ("jsp_wrong", "0;quit");
	if (Cvar_VariableValue ("jsp_owned") != 7 || Cvar_FindVar ("jsp_cmd") ||
	    Cvar_FindVar ("jsp_alias") || Cvar_FindVar ("jsp_wrong"))
		FAIL ("config command stole a name or accepted a non-boolean");
	/* Fill the independent archive. Incoming markers must still get all
	 * 32 slots, without evicting saved choices or growing the registry. */
	for (i = 0; i < PR_JSP_ARCHIVE; i++)
	{
		snprintf (name, sizeof (name), "jsp_stuffed%d", i);
		command ("register_jsp_switch", name);
	}
	before = ncvars;
	command ("register_jsp_switch", "jsp_toomany");
	if (ncvars != before) FAIL ("unbounded registrations");
	for (i = 0; i < 2; i++)
	{
		for (j = 0; j < 32; j++)
		{
			snprintf (names[i][j], sizeof (names[i][j]), "jsp_tmp%d_%02d", i, j);
			mods[i][j] = names[i][j];
		}
		if (i) mods[i][31] = mods[0][0];
		load_progs (mods[i], 32);
		if (JSP_SWITCHES != 32 || ncvars != before + 32 ||
		    mix_now () != (i ? 0x7fffffffu : ~0u))
			FAIL ("temporary slots stole settings or exceeded limit");
		set_mix (0);
	}
	if (Cvar_VariableValue ("jsp_mod0_31") != 1 || Cvar_VariableValue ("jsp_mod0_00"))
		FAIL ("temporary slots evicted old choices");
	return 0;
}

int main (void)
{
	int i, j, s;
	unsigned defaults_mix, expect = 0;
	/* registered by something else before any progs loads */
	static cvar_t owned = { "jsp_owned", "7", CVAR_NONE, 0, 0, NULL, NULL, NULL };

	for (i = 0; i < (int)(sizeof (pr_jsp_switches) / sizeof (pr_jsp_switches[0])); i++)
		Cvar_RegisterVariable (&pr_jsp_switches[i]);
	Cvar_RegisterVariable (&owned);
	if (JSP_SWITCHES != JSP_BUILTIN || PR_JspSwitchCount () != 0) FAIL ("switches before any progs loads");

	reset_defaults ();
	defaults_mix = mix_now ();
	for (s = 0; s < JSP_SWITCHES; s++)
		for (i = 0; i < (int)(sizeof (decided) / sizeof (decided[0])); i++)
			if (!strcmp (decided[i].name, jsp_rows[s].cvar) && decided[i].on)
				expect |= 1u << s;
	if (defaults_mix != expect) FAIL ("registered defaults mix %#x, decided %#x", defaults_mix, expect);

	/* No matches: neither the last slider nor the submenu is actionable. */
	m_state = m_game;
	game_cursor = GAME_FOV;
	M_Game_Key ('z');
	M_Game_Key (K_RIGHTARROW);
	M_Game_Key (K_LEFTARROW);
	M_Game_Key (K_ENTER);
	if (adjusted) FAIL ("empty search adjusted a hidden Game setting");
	M_Game_Key (K_ESCAPE);
	M_Game_Key ('j');
	if (game_cursor != GAME_JSHEXEN2) FAIL ("search did not select jsHexen2 Progs");
	M_Game_Key ('z');
	M_Game_Key (K_ENTER);
	if (m_state != m_game) FAIL ("empty search opened the hidden submenu");
	M_Game_Key (K_ESCAPE);
	if (m_state != m_game || M_Filter_Active ()) FAIL ("Escape did not clear the search");

	/* reachable from Game, and back */
	M_Game_Key (K_ENTER);
	if (m_state != m_jshexen2) FAIL ("Enter on GAME_JSHEXEN2 does not open the submenu");
	if (adjusted) FAIL ("Enter on GAME_JSHEXEN2 also adjusted a slider");
	if (dest != key_menu) FAIL ("the submenu does not take the keys");
	M_Jsp_Key (K_ESCAPE);
	if (m_state != m_game || game_cursor != GAME_JSHEXEN2) FAIL ("Escape does not return to Game on its row");

	/* a fresh install, no game: the preset reads Custom */
	m_state = m_game;
	M_Game_Key (K_ENTER);
	draw ();
	if (jsp_cursor != JSP_PRESET || cursor_y != ROWY (JSP_PRESET)) FAIL ("the cursor does not start on Preset");
	if (!streq (at (76, ROWY (JSP_PRESET)), M_JSP_PRESET_LABEL)) FAIL ("Preset label not drawn");
	if (!streq (PRESET, "Custom")) FAIL ("defaults read \"%s\", not Custom", PRESET ? PRESET : "(none)");
	if (!streq (NOTE, jsp_preset_notes[JSP_CUSTOM]) || !streq (NOTE2, M_JSP_PRESET_NOTE2)) FAIL ("Preset notes");
	if (jsp_top != 0) FAIL ("scrolled away from Preset");
	if (char_at (52, ROWY (JSP_VISIBLE - 1)) != 129) FAIL ("no arrow for the remaining switches");

	/* Enter: Custom -> Classic -> Full -> Custom, the mix restored */
	M_Jsp_Key (K_ENTER);
	draw ();
	if (mix_now () != 0 || !streq (PRESET, "Raven 1.12a (Classic)")) FAIL ("Classic does not set every switch 0 (%#x, %s)", mix_now (), PRESET);
	for (s = 0; s < JSP_SWITCHES; s++)
	{
		jsp_cursor = SW (s);
		draw ();
		if (check_at (SWITCH_Y (s)) != 0) FAIL ("switch %d checkbox not off under Classic", s);
	}
	jsp_cursor = JSP_PRESET;
	M_Jsp_Key (K_ENTER);
	draw ();
	if (mix_now () != JSP_ALL || !streq (PRESET, "Full")) FAIL ("Full does not set every switch 1");
	for (s = 0; s < JSP_SWITCHES; s++)
	{
		jsp_cursor = SW (s);
		draw ();
		if (check_at (SWITCH_Y (s)) != 1) FAIL ("switch %d checkbox not on under Full", s);
	}
	jsp_cursor = JSP_PRESET;
	M_Jsp_Key (K_ENTER);
	draw ();
	if (mix_now () != defaults_mix || !streq (PRESET, "Custom")) FAIL ("Custom does not restore the mix (%#x)", mix_now ());
	/* Left goes the other way */
	M_Jsp_Key (K_LEFTARROW);
	if (mix_now () != JSP_ALL) FAIL ("Left from Custom is not Full");
	M_Jsp_Key (K_LEFTARROW);
	if (mix_now () != 0) FAIL ("Left from Full is not Classic");
	M_Jsp_Key (K_LEFTARROW);
	if (mix_now () != defaults_mix) FAIL ("Left from Classic is not Custom");

	/* one switch away from Full reads Custom, live, and becomes Custom's mix */
	for (s = 0; s < JSP_SWITCHES; s++)
	{
		set_mix (JSP_ALL);
		jsp_cursor = SW (s);
		M_Jsp_Key (K_ENTER);
		jsp_cursor = JSP_PRESET;
		draw ();
		if (mix_now () != (JSP_ALL & ~(1u << s)) || !streq (PRESET, "Custom")) FAIL ("switch %d off from Full does not read Custom", s);
		jsp_cursor = JSP_PRESET;
		M_Jsp_Key (K_ENTER);	/* Classic */
		M_Jsp_Key (K_ENTER);	/* Full */
		M_Jsp_Key (K_ENTER);	/* Custom */
		if (mix_now () != (JSP_ALL & ~(1u << s))) FAIL ("Custom does not restore the mix toggled from Full");
		/* and one switch on from Classic */
		set_mix (0);
		jsp_cursor = SW (s);
		M_Jsp_Key (K_RIGHTARROW);
		jsp_cursor = JSP_PRESET;
		draw ();
		if (!streq (PRESET, "Custom")) FAIL ("switch %d on from Classic does not read Custom", s);
		/* and back again reads Classic */
		jsp_cursor = SW (s);
		M_Jsp_Key (K_LEFTARROW);
		jsp_cursor = JSP_PRESET;
		draw ();
		if (!streq (PRESET, "Raven 1.12a (Classic)")) FAIL ("switch %d back off does not read Classic", s);
	}
	/* a mix set from the console counts as the custom mix */
	set_mix (5);
	draw ();
	set_mix (0);
	jsp_cursor = JSP_PRESET;
	M_Jsp_Key (K_LEFTARROW);
	if (mix_now () != 5) FAIL ("a console-set mix is not what Custom restores");
	/* and one set between two frames, with no draw to see it */
	set_mix (6);
	M_Jsp_Key (K_LEFTARROW);	/* Custom -> Full */
	M_Jsp_Key (K_RIGHTARROW);	/* Full -> Custom */
	if (mix_now () != 6) FAIL ("a mix set since the last frame is lost by the Preset row");

	/* every switch row: draws its label and a checkbox, toggles its own cvar */
	load_builtins (~0u);
	for (s = 0; s < JSP_SWITCHES; s++)
	{
		int keys[3] = { K_ENTER, K_RIGHTARROW, K_LEFTARROW };
		int k;
		for (k = 0; k < 3; k++)
		{
			set_mix (0);
			jsp_cursor = SW (s);
			M_Jsp_Key (keys[k]);
			for (j = 0; j < ncvars; j++)
				if (cvars[j] != &owned && cvars[j]->value != (cvars[j] == must_find (jsp_rows[s].cvar)))
					FAIL ("switch %d key %d: %s is %g", s, keys[k], cvars[j]->name, cvars[j]->value);
			draw ();
			if (check_at (SWITCH_Y (s)) != 1) FAIL ("switch %d: checkbox does not show it on", s);
			M_Jsp_Key (keys[k]);
			if (Cvar_VariableValue (jsp_rows[s].cvar) != 0) FAIL ("switch %d: a second press does not switch it off", s);
		}
		draw ();
		if (!streq (at (76, SWITCH_Y (s)), jsp_rows[s].label)) FAIL ("switch %d: label not drawn", s);
		if (check_at (SWITCH_Y (s)) != 0) FAIL ("switch %d: no checkbox", s);
		if (cursor_y != SWITCH_Y (s)) FAIL ("switch %d: cursor not drawn on it", s);
		if (!streq (NOTE, jsp_rows[s].note) || NOTE2) FAIL ("switch %d: note is not its own", s);
		if (STATUS) FAIL ("status \"%s\" with every marker present", STATUS);
	}

	/* a progs without one marker: that row is inert and says why */
	for (s = 0; s < JSP_SWITCHES; s++)
	{
		load_builtins (~(1u << s));
		set_mix (0);
		jsp_cursor = SW (s);
		sounds = 0;
		M_Jsp_Key (K_ENTER);
		M_Jsp_Key (K_RIGHTARROW);
		if (mix_now ()) FAIL ("absent switch %d changed a switch", s);
		if (sounds) FAIL ("an absent row sounded as if it toggled");
		draw ();
		if (!streq (at (220, SWITCH_Y (s)), "--") || check_at (SWITCH_Y (s)) != -1)
			FAIL ("absent switch %d does not read --", s);
		if (!streq (NOTE, M_JSP_ABSENT_NOTE)) FAIL ("absent switch %d: note \"%s\"", s, NOTE ? NOTE : "(none)");
		if (STATUS) FAIL ("status line with some markers present");
		for (j = 0; j < JSP_SWITCHES; j++)
		{
			if (j == s) continue;
			jsp_cursor = SW (j);
			draw ();
			if (check_at (SWITCH_Y (j)) != 0) FAIL ("switch %d lost its checkbox", j);
		}
		jsp_cursor = JSP_PRESET;
		draw ();
		if (!streq (PRESET, "Raven 1.12a (Classic)")) FAIL ("Preset not live with some markers present");
		/* switched on (the defaults switch most on): still "--", never its value */
		Cvar_SetValue (jsp_rows[s].cvar, 1);
		jsp_cursor = SW (s);
		draw ();
		if (!streq (at (220, SWITCH_Y (s)), "--") || check_at (SWITCH_Y (s)) != -1)
			FAIL ("absent switch %d, switched on, does not read --", s);
	}

	/* Raven's progs: none of them, the Preset included */
	load_builtins (0);
	set_mix (0);
	draw ();
	if (!streq (STATUS, M_JSP_NONE_STATUS)) FAIL ("no-marker progs does not say so");
	for (i = 0; i < JSP_ITEMS; i++)
	{
		jsp_cursor = i;
		draw ();
		if (!streq (at (220, ROWY (i - jsp_top)), "--")) FAIL ("row %d offered with no marker", i);
	}
	jsp_cursor = JSP_PRESET;
	M_Jsp_Key (K_ENTER);
	draw ();
	if (mix_now () || !streq (NOTE, M_JSP_ABSENT_NOTE)) FAIL ("the Preset row is live with no marker");

	/* no running game: every row live, and the status says for what */
	sv.active = 0;
	cls.state = ca_disconnected;
	draw ();
	if (!streq (STATUS, M_JSP_NOGAME_STATUS)) FAIL ("no-game status missing");
	cls.state = ca_connected;
	cls.demoplayback = true;
	draw ();
	if (!streq (STATUS, M_JSP_NOGAME_STATUS)) FAIL ("a demo reads as a remote game");
	cls.demoplayback = false;
	draw ();
	if (!streq (STATUS, M_JSP_REMOTE_STATUS)) FAIL ("remote-game status missing");
	for (s = 0; s < JSP_SWITCHES; s++)
	{
		set_mix (0);
		jsp_cursor = SW (s);
		M_Jsp_Key (K_ENTER);
		if (Cvar_VariableValue (jsp_rows[s].cvar) != 1) FAIL ("switch %d does not toggle with no game", s);
		draw ();
		if (!streq (NOTE, jsp_rows[s].note)) FAIL ("switch %d: no-game note", s);
	}
	cls.state = ca_disconnected;

	/* the cursor wraps and visits every row */
	jsp_cursor = 0;
	for (i = 1; i <= JSP_ITEMS; i++)
	{
		M_Jsp_Key (K_DOWNARROW);
		if (jsp_cursor != i % JSP_ITEMS) FAIL ("down arrow skips or sticks");
	}
	M_Jsp_Key (K_UPARROW);
	if (jsp_cursor != JSP_ITEMS - 1) FAIL ("up arrow does not wrap");

	/* the filter hides what does not match, and the cursor follows */
	jsp_cursor = 0;
	M_Jsp_Key ('t');
	M_Jsp_Key ('o');
	M_Jsp_Key ('r');
	M_Jsp_Key ('c');
	draw ();
	for (i = 0; i < JSP_ITEMS; i++)
		if ((at (76, ROWY (i - jsp_top)) != NULL) != (i > 0 && strstr (jsp_rows[i - 1].label, "Torch") != NULL))
			FAIL ("filter \"torc\" shows row %d wrongly", i);
	if (jsp_cursor == 0 || strstr (jsp_rows[jsp_cursor - 1].label, "Torch") == NULL) FAIL ("cursor left on a hidden row");
	M_Jsp_Key (K_ESCAPE);
	if (M_Filter_Active () || m_state != m_jshexen2) FAIL ("Escape does not clear the filter first");

	/* ---- switches the game code defines (#754) ---- */
	{
		static const char *mod[] = {
			"main", "worldspawn",
			"jsp_baglist",			/* built in: already a cvar */
			"jsp_monstermovement",		/* built in, too */
			"jsp_swimstrokes", "jsp_tempestcharge", "jsp_torchblaze", "jsp_tornado",
			"jsp_golembox", "jsp_hammerreturn", "jsp_levelup", "jsp_loosedrops",
			"jsp_testswitch",
			"jsp_fast_reload",
			"jsp_owned",			/* someone else's cvar */
			"jsp_cmd",			/* a command */
			"jsp_alias",			/* an alias */
			"jsp_",				/* no name */
			"jsp_bad-name",			/* would not survive config.cfg */
			"jsp_abcdefghijklmnopqrstuvwxyz12",	/* 32 characters, no room for the NUL */
			"JSP_upper",			/* not the prefix */
			"jsp_averyverylongname_x",
			"jsp_testswitch",		/* twice */
		};
		static const char *mine[] = { "jsp_testswitch", "jsp_fast_reload", "jsp_averyverylongname_x" };
		static const char *labels[] = { "Testswitch", "Fast Reload", "Averyverylongname X" };
		const int nmod = (int)(sizeof (mod) / sizeof (mod[0]));
		int before = ncvars, d, top;
		cvar_t *v;
		char buf[1024];
		FILE *f;

		con_lines = con_dlines = 0;
		conbuf[0] = 0;
		load_progs (mod, nmod);
		if (PR_JspSwitchCount () != 3) FAIL ("%d switches registered from the mod, not 3", PR_JspSwitchCount ());
		for (i = 0; i < 3; i++)
		{
			if (!streq (PR_JspSwitchName (i), mine[i])) FAIL ("switch %d is %s, not %s", i, PR_JspSwitchName (i), mine[i]);
			v = Cvar_FindVar (mine[i]);
			if (!v || !(v->flags & CVAR_ARCHIVE) || !streq (v->default_string, "1") || v->value != 1)
				FAIL ("%s is not an archived cvar defaulting on", mine[i]);
			if (v->name == mine[i]) FAIL ("%s keeps the progs' string, which the next map frees", mine[i]);
		}
		if (PR_JspSwitchName (3) || PR_JspSwitchName (-1)) FAIL ("a name past the pool");
		if (ncvars != before + 3) FAIL ("%d cvars registered, not 3", ncvars - before);
		if (refused) FAIL ("asked to register a name that was taken (%d)", refused);
		if (Cvar_FindVar ("jsp_owned") != &owned || owned.value != 7) FAIL ("someone else's jsp_owned was taken over");
		if (Cvar_FindVar ("jsp_cmd")) FAIL ("a command's name was registered as a cvar");
		if (Cvar_FindVar ("jsp_alias")) FAIL ("an alias's name was registered as a cvar");
		if (Cvar_FindVar ("jsp_bad-name") || Cvar_FindVar ("jsp_") || Cvar_FindVar ("jsp_abcdefghijklmnopqrstuvwxyz12") || Cvar_FindVar ("JSP_upper"))
			FAIL ("a malformed name was registered");
		if (con_lines) FAIL ("the scan printed \"%s\" under the cap", conbuf);
		if (con_dlines != 3) FAIL ("%d developer notes for the 3 malformed names", con_dlines);
		/* the next map loads the same progs */
		load_progs (mod, nmod);
		if (PR_JspSwitchCount () != 3 || ncvars != before + 3 || refused) FAIL ("loading the progs again registered more");
		if (JSP_SWITCHES != JSP_BUILTIN + 3) FAIL ("the menu counts %d switches", JSP_SWITCHES);

		/* their rows: after the built-ins, made-up label, own note, own cvar */
		M_Filter_Clear ();
		set_mix (0);
		jsp_cursor = 0;
		draw ();
		if (JSP_ITEMS != JSP_BUILTIN + 4 || SHOWN != JSP_VISIBLE || hover_items != JSP_VISIBLE) FAIL ("wrong window size (%d, %d)", JSP_ITEMS, hover_items);
		for (i = JSP_VISIBLE; i < JSP_ITEMS; i++)
			for (j = 0; j < nprinted; j++)
				if (strstr (printed[j].text, M_Jsp_Label (i)))
					FAIL ("row %d drawn while scrolled out", i);
		if (char_at (20, ROWY (0)) != -1 || char_at (20, ROWY (JSP_VISIBLE - 1)) != 129) FAIL ("scroll arrows at the top");
		if (chars_in_column (308) != JSP_VISIBLE) FAIL ("scrollbar is %d cells", chars_in_column (308));
		/* the footer stays under the window */
		if (!streq (NOTE, jsp_preset_notes[JSP_CLASSIC]) || !streq (NOTE2, M_JSP_PRESET_NOTE2)) FAIL ("footer moved with extra rows");
		for (s = 0; s < 3; s++)
		{
			int row = SW (JSP_BUILTIN + s);
			jsp_cursor = (row == JSP_ITEMS - 1) ? 0 : row + 1;
			M_Jsp_Key (K_UPARROW);	/* arrive by key, so the window follows */
			if (jsp_cursor != row) FAIL ("up arrow does not reach row %d", row);
			top = jsp_top;
			if (row < top || row >= top + JSP_VISIBLE) FAIL ("row %d scrolled out of the window at %d", row, top);
			draw ();
			if (jsp_top != top) FAIL ("the draw moved the window");
			{
				char label[27];
				snprintf (label, sizeof (label), "%-25s:", labels[s]);
				if (!streq (at (44, ROWY (row - top)), label)) FAIL ("row %d label not \"%s\"", row, label);
				if (!streq (M_Jsp_Label (row), label)) FAIL ("label width");
			}
			if (cursor_y != ROWY (row - top)) FAIL ("cursor not on row %d in the window", row);
			if (check_at (ROWY (row - top)) != 0) FAIL ("row %d has no checkbox", row);
			if (!streq (NOTE, M_JSP_DYNAMIC_NOTE) || NOTE2) FAIL ("row %d note \"%s\"", row, NOTE ? NOTE : "(none)");
			M_Jsp_Key (K_ENTER);
			for (j = 0; j < ncvars; j++)
				if (cvars[j] != &owned && cvars[j]->value != (cvars[j] == must_find (mine[s])))
					FAIL ("row %d: %s is %g", row, cvars[j]->name, cvars[j]->value);
			draw ();
			if (check_at (ROWY (row - top)) != 1) FAIL ("row %d checkbox does not show it on", row);
			if (M_Jsp_PresetOf (M_Jsp_Mix ()) != JSP_CUSTOM) FAIL ("one dynamic switch on does not read Custom");
			M_Jsp_Key (K_LEFTARROW);
			if (Cvar_VariableValue (mine[s])) FAIL ("row %d does not switch off", row);
		}
		/* at the bottom: up arrow, no down arrow, the window ends at the last row */
		jsp_cursor = JSP_ITEMS - 2;
		M_Jsp_Key (K_DOWNARROW);
		draw ();
		if (jsp_top != JSP_ITEMS - JSP_VISIBLE) FAIL ("window at %d with the cursor on the last row", jsp_top);
		if (char_at (20, ROWY (0)) != 128 || char_at (20, ROWY (JSP_VISIBLE - 1)) != -1) FAIL ("scroll arrows at the bottom");
		if (char_at (308, ROWY (JSP_VISIBLE - 1)) != 11 || char_at (308, ROWY (0)) != '-') FAIL ("scrollbar thumb not at the bottom");
		if (streq (at (44, ROWY (0)), M_JSP_PRESET_LABEL)) FAIL ("Preset drawn while scrolled out");
		/* wrap: down from the last row goes to the top of the list */
		M_Jsp_Key (K_DOWNARROW);
		if (jsp_cursor != 0 || jsp_top != 0) FAIL ("wrap to the top leaves the window at %d", jsp_top);
		M_Jsp_Key (K_UPARROW);
		if (jsp_cursor != JSP_ITEMS - 1 || jsp_top != JSP_ITEMS - JSP_VISIBLE) FAIL ("wrap to the bottom leaves the window at %d", jsp_top);
		/* the pointer picks rows in the window, not from the top of the list */
		draw ();
		hover = 2;
		draw ();
		hover = -1;
		if (jsp_cursor != jsp_top + 2) FAIL ("hover on window row 2 picked row %d", jsp_cursor);
		/* the filter scrolls to what it finds */
		jsp_cursor = 0;
		M_Jsp_Key (K_DOWNARROW);
		M_Jsp_Key (K_UPARROW);
		M_Jsp_Key ('r');
		M_Jsp_Key ('e');
		M_Jsp_Key ('l');
		M_Jsp_Key ('o');
		if (jsp_cursor < jsp_top || jsp_cursor >= jsp_top + JSP_VISIBLE) FAIL ("the filter left its row out of the window");
		draw ();
		if (jsp_cursor != SW (JSP_BUILTIN + 1)) FAIL ("filter \"relo\" leaves the cursor on %d", jsp_cursor);
		if (!streq (at (44, ROWY (jsp_cursor - jsp_top)), M_Jsp_Label (jsp_cursor))) FAIL ("the filter's row is not in the window");
		M_Jsp_Key (K_ESCAPE);

		/* the Preset covers them */
		jsp_cursor = 0;
		set_mix (JSP_ALL & ~(7u << JSP_BUILTIN));	/* built-ins on, the three off */
		draw ();
		if (!streq (PRESET, "Custom")) FAIL ("built-ins on and the mod's off reads \"%s\"", PRESET);
		M_Jsp_Key (K_LEFTARROW);	/* Custom -> Full */
		if (mix_now () != all_of (JSP_BUILTIN + 3)) FAIL ("Full leaves the mod's switches (%#x)", mix_now ());
		for (s = 0; s < 3; s++)
			if (Cvar_VariableValue (mine[s]) != 1) FAIL ("Full does not set %s", mine[s]);
		draw ();
		if (!streq (PRESET, "Full")) FAIL ("all on reads \"%s\"", PRESET);
		M_Jsp_Key (K_LEFTARROW);	/* Full -> Classic */
		if (mix_now () != 0) FAIL ("Classic leaves the mod's switches");
		M_Jsp_Key (K_LEFTARROW);	/* Classic -> Custom */
		if (mix_now () != (JSP_ALL & ~(7u << JSP_BUILTIN))) FAIL ("Custom does not restore the mix with the mod's switches");

		/* A disconnect or remote game falls back to built-ins, even with
		 * a stale progs pointer and the cursor on a now-missing switch. */
		sv.active = 0;
		jsp_cursor = SW (JSP_BUILTIN);
		draw ();
		if (JSP_SWITCHES != JSP_BUILTIN || jsp_cursor != 0 || jsp_top != 0)
			FAIL ("stale mod rows or cursor after disconnect");
		/* A local progs without them retains their values but not rows. */
		{
			static const char *other[] = { "main", "jsp_baglist" };
			load_progs (other, 2);
		}
		if (PR_JspSwitchCount () || JSP_SWITCHES != JSP_BUILTIN) FAIL ("stale mod rows");
		for (s = 0; s < 3; s++)
			if (Cvar_VariableValue (mine[s])) FAIL ("lost saved off for %s", mine[s]);
		d = M_Jsp_RowDefined (JSP_PRESET);
		if (d != 1) FAIL ("Preset not live with jsp_baglist defined");
		/* and the Preset leaves them alone: built-ins on reads Full whatever
		 * they hold, and Classic and Full do not touch them */
		jsp_cursor = 0;
		set_mix (all_of (JSP_BUILTIN));
		draw ();
		if (!streq (PRESET, "Full")) FAIL ("built-ins on, stale switches off reads \"%s\"", PRESET);
		for (s = 0; s < 3; s++) Cvar_SetValue (mine[s], 1);
		draw ();
		if (!streq (PRESET, "Full")) FAIL ("everything on reads \"%s\"", PRESET);
		M_Jsp_Key (K_LEFTARROW);	/* Full -> Classic */
		if (mix_now ()) FAIL ("Classic not applied");
		for (s = 0; s < 3; s++)
			if (!Cvar_VariableValue (mine[s])) FAIL ("Classic touched stale %s", mine[s]);
		draw ();
		if (!streq (PRESET, "Raven 1.12a (Classic)")) FAIL ("built-ins off, stale switches on reads \"%s\"", PRESET);
		for (s = 0; s < 3; s++) Cvar_SetValue (mine[s], 0);
		jsp_custom_known = 0;
		M_Jsp_Key (K_RIGHTARROW);	/* Classic -> Full */
		if (mix_now () != all_of (JSP_BUILTIN)) FAIL ("Full set stale switches (%#x)", mix_now ());
		for (s = 0; s < 3; s++)
			if (Cvar_VariableValue (mine[s])) FAIL ("Full touched stale %s", mine[s]);
		set_mix (0);

		/* register_jsp_switch: what config.cfg runs at the next start */
		con_lines = 0;
		conbuf[0] = 0;
		command ("register_jsp_switch", "jsp_fromcfg");
		if (PR_JspSwitchCount () || !Cvar_FindVar ("jsp_fromcfg")) FAIL ("config registration cost a live row");
		command ("register_jsp_switch", "jsp_fromcfg");
		command ("register_jsp_switch", "jsp_baglist");
		if (con_lines) FAIL ("register_jsp_switch on a registered name printed \"%s\"", conbuf);
		if (ncvars != before + 4 || refused) FAIL ("register_jsp_switch registered twice");
		command ("register_jsp_switch", "foo");
		if (con_lines != 1 || !strstr (conbuf, "foo") || Cvar_FindVar ("foo")) FAIL ("a bad name is not refused aloud");
		command ("register_jsp_switch", NULL);
		if (con_lines != 2 || !strstr (conbuf, "usage")) FAIL ("no usage line");
		/* A bare registration disappears, but an explicit off survives
		 * even before loading any progs that defines that switch. */
		for (i = -1; i < 2; i++)
		{
			static const char *want[3] = {
				"register_jsp_switch jsp_testswitch 0\nregister_jsp_switch jsp_fast_reload 0\n"
				"register_jsp_switch jsp_averyverylongname_x 0\n",
				"register_jsp_switch jsp_testswitch 0\nregister_jsp_switch jsp_fast_reload 0\n"
				"register_jsp_switch jsp_averyverylongname_x 0\nregister_jsp_switch jsp_fromcfg 0\n",
				"register_jsp_switch jsp_testswitch 0\nregister_jsp_switch jsp_fast_reload 0\n"
				"register_jsp_switch jsp_averyverylongname_x 0\nregister_jsp_switch jsp_fromcfg 1\n",
			};
			if (i >= 0) Cvar_SetValue ("jsp_fromcfg", (float)i);
			f = tmpfile ();
			if (!f) FAIL ("tmpfile");
			PR_WriteJspSwitches (f);
			for (j = 0; j < 4; j++)
				if (cvars[before+j]->flags & CVAR_ARCHIVE) FAIL ("%s not hidden from Cvar_WriteVariables", cvars[before+j]->name);
			PR_WriteJspSwitchesDone ();
			for (j = 0; j < 4; j++)
				if (!(cvars[before+j]->flags & CVAR_ARCHIVE)) FAIL ("%s not archived again", cvars[before+j]->name);
			if (!(pr_jsp_switches[0].flags & CVAR_ARCHIVE)) FAIL ("a built-in switch lost CVAR_ARCHIVE");
			rewind (f);
			buf[fread (buf, 1, sizeof (buf) - 1, f)] = 0;
			fclose (f);
			if (strcmp (buf, want[i + 1])) FAIL ("config lines with jsp_fromcfg %d:\n%s", i, buf);
		}
		Cvar_SetValue ("jsp_fromcfg", 0);
		if (test_literals ()) return 1;

		/* The first 32 distinct markers, regardless of existing cvars. */
		{
			static char names[40][16];
			static const char *many[40];
			int room = 32;
			for (i = 0; i < 40; i++)
			{
				snprintf (names[i], sizeof (names[i]), "jsp_c%02d", i);
				many[i] = names[i];
			}
			con_lines = 0;
			conbuf[0] = 0;
			load_progs (many, 40);
			if (PR_JspSwitchCount () != room) FAIL ("%d custom markers, expected 32", PR_JspSwitchCount ());
			if (!Cvar_FindVar (names[room - 1]) || Cvar_FindVar (names[room])) FAIL ("the cap does not stop at %s", names[room]);
			if (con_lines != 1 || !strstr (conbuf, "32")) FAIL ("cap message: %d lines, \"%s\"", con_lines, conbuf);
			load_progs (many, 40);
			if (con_lines != 1) FAIL ("the cap message repeats on the next map");
			command ("register_jsp_switch", "jsp_more");
			if (con_lines != 1 || !Cvar_FindVar ("jsp_more")) FAIL ("live cap blocked config registration");
			if (JSP_SWITCHES != 32 || JSP_ITEMS != 33) FAIL ("%d switches in the menu", JSP_SWITCHES);
			/* At the cap a seven-line note leaves less than one cell
			 * for the proportional thumb. It must still show at bottom. */
			progs->numglobaldefs = 1;
			defs[0].type = ev_string;
			defs[0].ofs = 100;
			defs[0].s_name = 1;
			statements[room].op = OP_RETURN;
			statements[room].a = 100;
			pr_globals[100] = 32;
			strcpy (pr_strings + 32, "Last|");
			memset (pr_strings + 37, 'b', 256);
			pr_strings[293] = 0;
			load_progs (many, 40);
			M_Menu_Jsp_f ();
			jsp_cursor = 0;
			M_Jsp_Key (K_UPARROW);
			draw ();
			if (!NOTE || *NOTE != 'b' || cursor_y != ROWY (SHOWN - 1) ||
			    char_at (308, cursor_y) != 11) FAIL ("last tooltip, cursor or scrollbar at cap");
			statements[room].op = OP_DONE;
			progs->numglobaldefs = 0;
			load_progs (many, 32);
		}
		/* all 32 bits in use */
		M_Menu_Jsp_f ();
		jsp_cursor = 0;
		set_mix (1);
		M_Jsp_Key (K_LEFTARROW);	/* Custom -> Full */
		draw ();
		if (mix_now () != ~0u || !streq (PRESET, "Full")) FAIL ("Full with 32 switches: %#x, %s", mix_now (), PRESET);
		M_Jsp_Key (K_LEFTARROW);	/* Full -> Classic */
		draw ();
		if (mix_now () != 0 || !streq (PRESET, "Raven 1.12a (Classic)")) FAIL ("Classic with 32 switches");
		/* the last row: scrolled to, drawn in the window's last line */
		jsp_cursor = 0;
		M_Jsp_Key (K_UPARROW);
		draw ();
		if (jsp_cursor != 32 || jsp_top != 33 - JSP_VISIBLE || cursor_y != ROWY (JSP_VISIBLE - 1)) FAIL ("the 33rd row is not drawn last");
		if (!streq (at (44, ROWY (JSP_VISIBLE - 1)), M_Jsp_Label (32))) FAIL ("the 33rd row's label");
		if (test_mods ()) return 1;
	}

	puts ("ok");
	return 0;
}
'''

DRAW_STUBS = r'''
/* what the menu draws, recorded */
static struct { int x, y; char text[64]; } printed[64];
static int nprinted, checkbox_y[64], checkbox_on[64], ncheck, cursor_y;
static struct { int x, y, c; } chars[64];
static int nchars;
static int M_CenterOfs (void) { return 0; }
static void M_TextBg_Span (int x, int y, int width)
{
    assert (x >= 0 && x + width <= 320 && y >= 0);
}
static void M_Print (int x, int y, const char *s)
{
	assert (nprinted < 64 && strlen (s) < 64);
	printed[nprinted].x = x; printed[nprinted].y = y; strcpy (printed[nprinted].text, s); nprinted++;
}
static void M_PrintWhite (int x, int y, const char *s) { M_Print (x, y, s); }
static void M_DrawCheckbox (int x, int y, int on) { assert (x == 220 || x == 260); checkbox_y[ncheck] = y; checkbox_on[ncheck] = on; ncheck++; }
static void M_DrawCharacter (int x, int y, int c)
{
	if (x == 32 || x == 64)
		cursor_y = y;
	assert (nchars < 64);
	chars[nchars].x = x; chars[nchars].y = y; chars[nchars].c = c; nchars++;
}

/* the Game menu around its row: every other row is a plain one */
static int adjusted;
'''


def harness_source(s):
    menu, pr = s["menu"], s["pr"]
    regs = registered(pr)
    src = PRELUDE
    src += "#define PRESET_X %d\n" % PRESET_X
    src += "#define LABEL_COLS %d\n" % LABEL_COLS
    src += ("static const struct { const char *name; int on; } decided[] = { "
            + ", ".join('{ "%s", %d }' % kv for kv in sorted(DEFAULTS.items())) + " };\n")
    if not regs:
        raise ValueError("no pr_jsp_switches")
    src += block(pr, "static cvar_t\tpr_jsp_switches[] = {", "};")
    src += block(s["progs_h"], "#define\tPR_JSP_MAX", "} pr_jsp_text_t;")
    for f in ("ED_GlobalAtOfs", "PR_ConvertV6Defs", "PR_ConvertV6Stmts"):
        src += function_body(pr, f)
    src += block(pr, "static qboolean PR_JspMarker", "\treturn pr_jsp_mod_names[i];\n}")
    src += DRAW_STUBS
    src += block(menu, "enum\n{\n\tGAME_FOV = 0,", "};")
    src += "static int game_cursor;\n"
    src += block(menu, "static const char *game_labels[GAME_ITEMS] = {", "};")
    src += "static qboolean M_Game_IsSkip (int i) { return i < 0 || i >= GAME_ITEMS || !M_Filter_Matches (game_labels[i]); }\n"
    src += function_body(menu, "M_OptionsSelectVisible")
    src += function_body(menu, "M_OptionsFilterKey")
    src += "static void M_Game_AdjustSliders (int dir) { (void)dir; adjusted++; }\n"
    src += "static void M_Menu_Jsp_f (void);\n"
    src += re.search(r"#define\tM_ROWNOTE_MAX\t\d+\n", menu).group(0)
    src += function_body(menu, "M_DrawRowNote")
    src += function_body(menu, "M_Menu_Game_f")
    src += function_body(menu, "M_Game_Key")
    src += '#include "menu_pointer.h"\n'
    src += "static menu_scrollbar_t jsp_sb;\n"
    src += block(menu, "static const struct\n{\n\tconst char\t*cvar;", "static qboolean\tjsp_wide;")
    for f in ("M_Jsp_AddRow", "M_Jsp_Switches", "M_Jsp_All", "M_Jsp_Cvar", "M_Jsp_DynamicLabel", "M_Jsp_Mix",
              "M_Jsp_RowDefined", "M_Jsp_PresetOf", "M_Jsp_RememberMix",
              "M_Jsp_SetMix",
              "M_Jsp_Label", "M_Jsp_Note", "M_Jsp_DrawTooltip", "M_Jsp_IsSkip", "M_Jsp_EnsureVisible", "M_Menu_Jsp_f",
              "M_Jsp_RotatePreset", "M_Jsp_Toggle", "M_Jsp_Draw", "M_Jsp_Key"):
        src += function_body(menu, f)
    return src + HARNESS


def run_harness(cc, s, td):
    try:
        src = harness_source(s)
    except (ValueError, AttributeError) as e:
        return str(e)
    c, exe = Path(td) / "t.c", Path(td) / "t"
    c.write_text(src)
    r = subprocess.run([cc, "-std=c99", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-Wno-missing-field-initializers",
                        "-I", str(ROOT / "common"), "-I", str(ROOT / "engine/h2shared"), "-o", str(exe), str(c)], capture_output=True, text=True)
    if r.returncode:
        return "does not build against the harness:\n" + r.stderr[-3000:]
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    if r.returncode or "ok" not in r.stdout.splitlines():
        return (r.stdout + r.stderr)[-3000:] or ("exit %d" % r.returncode)
    return None


def source_checks(s):
    menu, pr = s["menu"], s["pr"]
    errs = []
    try:
        regs = registered(pr)
        rows = table(menu)
    except ValueError as e:
        return [str(e)]
    names = [n for n, _ in regs]
    limit = int(re.search(r"#define\s+M_ROWNOTE_MAX\s+(\d+)", menu).group(1))
    cvars = [r[0] for r in rows]
    for n in names:
        if cvars.count(n) != 1:
            errs.append("%s is registered in pr_edict.c and has %d rows" % (n, cvars.count(n)))
    for c in cvars:
        if c not in names:
            errs.append("row %s names a cvar pr_edict.c does not register" % c)
    if len(names) < len(DEFAULTS):
        errs.append("only %d jsp_* cvars parsed from pr_edict.c" % len(names))
    if {n: int(d) for n, d in regs} != DEFAULTS:
        errs.append("pr_edict.c's defaults %s are not the maintainer's %s" % (dict(regs), DEFAULTS))
    portals = "".join(p.read_text(errors="replace") for p in sorted(PORTALS.glob("*.hc")))
    for c, label, note in rows:
        if not re.search(r"^(?:string|void)\s+%s\s*\(\s*void\s*\)" % c, portals, re.M):
            errs.append("%s has no marker function in gamecode/hc/portals" % c)
        if len(label) != LABEL_COLS or not label.endswith(":"):
            errs.append("%s label \"%s\" is not %d columns ending in ':'" % (c, label, LABEL_COLS))
        if len(note) > limit:
            errs.append("%s note is %d characters, over %d" % (c, len(note), limit))
        # The engine answers cvar("sv_protocol") with 2026 for game code (#752),
        # so a note conditioned on the protocol would describe a state no
        # player can reach.
        if "protocol" in note.lower():
            errs.append("%s note names the protocol: \"%s\"" % (c, note))
    for macro in re.findall(r'#define\tM_JSP_\w+\t"([^"]*)"', menu):
        if len(macro) > limit:
            errs.append("\"%s\" is over %d characters" % (macro, limit))
    m = re.search(r"jsp_preset_names\[\] = \{(.*?)\};", menu, re.S)
    n = re.search(r"jsp_preset_notes\[\] = \{(.*?)\};", menu, re.S)
    if not m or not n:
        errs.append("jsp_preset_names / jsp_preset_notes not found")
    else:
        names_ = re.findall(r'"([^"]*)"', m.group(1))
        if names_ != ["Raven 1.12a (Classic)", "Full", "Custom"]:
            errs.append("preset names are %s" % names_)
        for t in names_:
            if PRESET_X + 8 * len(t) > 320:
                errs.append("preset \"%s\" runs off the canvas" % t)
        for t in re.findall(r'"([^"]*)"', n.group(1)):
            if len(t) > limit:
                errs.append("preset note \"%s\" is over %d characters" % (t, limit))
    if "M_PrintWhite (%d, y, jsp_preset_names" % PRESET_X not in menu:
        errs.append("the preset is not drawn at x=%d" % PRESET_X)
    # The window plus the status line, two note lines and the search prompt
    # end inside the 200-unit canvas the Mods menu lays out against.
    vis = re.search(r"#define\tJSP_VISIBLE\t(\d+)", menu)
    if not vis:
        errs.append("no JSP_VISIBLE in menu.c")
    elif 92 + 8 * (int(vis.group(1)) + 3) + 8 > 200:
        errs.append("JSP_VISIBLE %s puts the search prompt past y=200" % vis.group(1))
    if not re.search(r'M_Print \(76, first \+ 8\*GAME_JSHEXEN2, "jsHexen2 Progs\.\.\."\);', menu):
        errs.append("M_Game_Draw does not draw the jsHexen2 Progs row")
    if not re.search(r"case m_jshexen2:\s*M_Jsp_Draw \(\);\s*break;", menu):
        errs.append("M_Draw does not dispatch m_jshexen2")
    if not re.search(r"case m_jshexen2:\s*M_Jsp_Key \(key\);\s*return;", menu):
        errs.append("M_Keydown does not dispatch m_jshexen2")
    if "m_jshexen2," not in s["menu_h"]:
        errs.append("menu.h has no m_jshexen2")
    # The pool is only reached through these three call sites.
    try:
        if "\tPR_ScanJspSwitches ();\n" not in function_body(pr, "PR_LoadProgs"):
            errs.append("PR_LoadProgs does not scan for jsp_* markers")
        if "Cmd_AddCommand (PR_JSP_REGISTER_CMD, PR_RegisterJspSwitch_f);" not in function_body(pr, "PR_Init"):
            errs.append("PR_Init does not add register_jsp_switch")
        w = block(s["host"], "fn Host_WriteConfiguration(", "\n}")
        a, b, c = (w.find("PR_WriteJspSwitches(f);"), w.find("Cvar_WriteVariables(f);"),
                   w.find("PR_WriteJspSwitchesDone();"))
        if a < 0 or b < 0 or c < 0 or not a < b < c:
            errs.append("Host_WriteConfiguration does not wrap Cvar_WriteVariables in "
                        "PR_WriteJspSwitches / PR_WriteJspSwitchesDone")
    except ValueError as e:
        errs.append(str(e))
    if '#define\tPR_JSP_REGISTER_CMD\t"register_jsp_switch"' not in pr:
        errs.append("the config command is not register_jsp_switch")
    return errs


def check(cc, s, td):
    errs = source_checks(s)
    if errs:
        return "\n  ".join(errs)
    return run_harness(cc, s, td)


MUTANTS = [
    ("a row removed", "menu",
     '\t{ "jsp_golembox",\t"Iron Golem Box:",\t"Iron golems move in the player\'s box" },\n', ""),
    ("a row's cvar swapped", "menu",
     '{ "jsp_swimstrokes",\t"Swim Strokes  :"', '{ "jsp_torchblaze",\t"Swim Strokes  :"'),
    ("a switch registered without a row", "pr",
     '\t{"jsp_torchblaze",\t"1", CVAR_ARCHIVE},\n',
     '\t{"jsp_torchblaze",\t"1", CVAR_ARCHIVE},\n\t{"jsp_newswitch",\t"0", CVAR_ARCHIVE},\n'),
    ("a default flipped", "pr", '\t{"jsp_baglist",\t\t"0", CVAR_ARCHIVE},\n', '\t{"jsp_baglist",\t\t"1", CVAR_ARCHIVE},\n'),
    ("absent rows toggle", "menu",
     "\tif (M_Jsp_RowDefined (jsp_cursor) == 0)\n\t\treturn;\n", ""),
    ("absent rows draw a checkbox", "menu",
     '\t\tif (defined == 0)\n\t\t\tM_Print (value_x, y, "--");\n',
     '\t\tif (defined == 0)\n\t\t\tM_DrawCheckbox (value_x, y, 0);\n'),
    ("Preset live with no marker", "menu",
     "\t\tif (jsp_menu[s].text)\n\t\t\treturn 1;\n\t}\n\treturn 0;", "\t\tif (jsp_menu[s].text)\n\t\t\treturn 1;\n\t}\n\treturn 1;"),
    ("no none-status", "menu", "\telse if (have == 0)\n\t\tstatus = M_JSP_NONE_STATUS;\n", ""),
    ("Game row does not open it", "menu",
     "\t\tif (game_cursor == GAME_JSHEXEN2)\n\t\t{\n\t\t\tM_Menu_Jsp_f ();\n\t\t\treturn;\n\t\t}\n", ""),
    ("Escape goes to Options", "menu",
     "\t\tM_Menu_Game_f ();\n\t\tbreak;\n\tcase K_ENTER:\n\t\tm_entersound = true;\n\t\tM_Jsp_Toggle",
     "\t\tM_Menu_Options_f ();\n\t\tbreak;\n\tcase K_ENTER:\n\t\tm_entersound = true;\n\t\tM_Jsp_Toggle"),
    ("toggle writes the wrong value", "menu",
     "Cvar_SetValue (cvar, !Cvar_VariableValue (cvar));", "Cvar_SetValue (cvar, 1);"),
    ("an absent row shows its value when on", "menu",
     '\t\tif (defined == 0)\n\t\t\tM_Print (value_x, y, "--");\n',
     '\t\tif (defined == 0 && (i == JSP_PRESET || !((mix >> (i - 1)) & 1)))\n\t\t\tM_Print (value_x, y, "--");\n'),
    ("the level-up note names the protocol", "menu",
     '"One message with level, health, mana"', '"One level-up message, on protocol 2026"'),
    ("note too long", "menu", '"Aim at a backpack to list its contents"',
     '"Aim at a backpack to list all its contents"'),
    ("remote reads as no game", "menu", "? M_JSP_REMOTE_STATUS : M_JSP_NOGAME_STATUS", "? M_JSP_NOGAME_STATUS : M_JSP_NOGAME_STATUS"),
    ("stale progs after disconnect", "pr", "return sv.active && progs ? pr_jsp_generation : 0;", "return progs ? pr_jsp_generation : 0;"),
    ("Classic sets all on", "menu", "\tif (cur == JSP_CLASSIC)\n\t\tM_Jsp_SetMix (0);", "\tif (cur == JSP_CLASSIC)\n\t\tM_Jsp_SetMix (JSP_ALL);"),
    ("Custom forgets the mix", "menu", "\telse\n\t\tM_Jsp_SetMix (jsp_custom_mix);", "\telse\n\t\tM_Jsp_SetMix (JSP_ALL & ~1u);"),
    ("the draw does not remember the mix", "menu",
     "\t/* A mix set from the console is a custom mix too. */\n\tM_Jsp_RememberMix (mix);\n", ""),
    ("the rotation does not remember the mix", "menu",
     "\tM_Jsp_RememberMix (mix);\n\tn = jsp_custom_known", "\tn = jsp_custom_known"),
    ("the preset shows a stale value", "menu",
     "jsp_preset_names[M_Jsp_PresetOf (mix)]", "jsp_preset_names[JSP_CUSTOM]"),
    ("Left rotates forward", "menu", "\tcase K_LEFTARROW:\n\t\tM_Jsp_Toggle (-1);", "\tcase K_LEFTARROW:\n\t\tM_Jsp_Toggle (1);"),
    # #754: the pool
    ("someone else's cvar taken over", "pr",
     "return Cvar_FindVar (name) && !PR_JspBuiltin (name) && PR_JspPoolIndex (name) < 0;", "return false;"),
    ("a command's name registered", "pr",
     "if (Cmd_Exists (name) || Cmd_AliasExists (name))", "if (Cmd_AliasExists (name))"),
    ("any character allowed", "pr",
     "\t\tif (!q_isalnum ((unsigned char)name[i]) && name[i] != '_')", "\t\tif (!name[i])"),
    ("names up to the buffer", "pr", "len >= PR_JSP_NAMELEN)", "len > PR_JSP_NAMELEN)"),
    ("the pool's cvars not archived", "pr", "var->flags = n < PR_JSP_ARCHIVE ? CVAR_ARCHIVE : CVAR_NONE;", "var->flags = CVAR_NONE;"),
    ("ignores off", "pr", 'return !strcmp (s, "off") ? "0" : "1";', 'return "1";'),
    ("the pool keeps the progs' string", "pr",
     "\t\t\tvar->name = pr_jsp_pool_names[n];\n", "\t\t\tvar->name = name;\n"),
    ("built-ins take slots without markers", "pr",
     "if (pr_jsp_count == PR_JSP_MAX)", "if (pr_jsp_count == PR_JSP_MAX - PR_JSP_BUILTIN)"),
    ("the cap message every map", "pr", "\tif (full && !pr_jsp_capped)\n", "\tif (full)\n"),
    ("the cap goes unsaid", "pr", "\tif (full && !pr_jsp_capped)\n", "\tif (0)\n"),
    ("the scan stops at the first marker", "pr",
     "\t\tmarkers[pr_jsp_count++] = &pr_functions[i];",
     "\t\tmarkers[pr_jsp_count++] = &pr_functions[i];\n\t\tbreak;"),
    ("the scan is not run", "pr", "#if !defined(H2W)\n\tPR_ScanJspSwitches ();\n#endif\n", ""),
    ("the config command is not added", "pr", "\tCmd_AddCommand (PR_JSP_REGISTER_CMD, PR_RegisterJspSwitch_f);\n", ""),
    ("register_jsp_switch talks on a registered name", "pr",
     "\tvar = PR_AddJspSwitch (name, NULL);", "\tCon_Printf (\"registered\\n\");\n\tvar = PR_AddJspSwitch (name, NULL);"),
    ("register_jsp_switch quiet on a bad name", "pr",
     "\t\tCon_Printf (\"%s: %s is not a jsp_* switch name\\n\", PR_JSP_REGISTER_CMD, name);\n",
     ""),
    ("the config gets no register lines", "pr",
     "\t\t\tfprintf (f, \"%s %s %d\\n\", PR_JSP_REGISTER_CMD, var->name, var->value != 0);\n", "\t\t\t(void)f;\n"),
    ("the config loses off values", "pr",
     "PR_JSP_REGISTER_CMD, var->name, var->value != 0);", "PR_JSP_REGISTER_CMD, var->name, 1);"),
    ("the config writes every pool switch", "pr",
     "\t\tif (*var->string)\n", "\t\tif (1)\n"),
    ("the config keeps only non-zero switches", "pr",
     "\t\tif (*var->string)\n", "\t\tif (var->value != 0)\n"),
    ("mod overrides saved zero", "pr",
     "\t\tif (reuse || !*var->string)\n", "\t\tif (reuse || !var->value)\n"),
    ("the pool not hidden from Cvar_WriteVariables", "pr",
     "\t\tvar->flags &= ~CVAR_ARCHIVE;\n", ""),
    ("the pool not archived again", "pr",
     "\t\tpr_jsp_pool[i].flags |= CVAR_ARCHIVE;\n", ""),
    ("an alias's name registered", "pr",
     " || Cmd_AliasExists (name))\n", ")\n"),
    ("the menu shows stale mod switches", "menu",
     "mods = generation ? PR_JspSwitchCount () : 0;", "mods = PR_JspSwitchCount ();"),
    ("the mod overrides the three engine rows", "pr",
     'if (!strcmp (name, "jsp_loosedrops") ||', 'if ('),
    ("a previous mod consumes the next one's slots", "pr",
     "pr_jsp_count = pr_jsp_mod_count = 0;", "pr_jsp_mod_count = 0;"),
    ("saved settings never applied", "pr",
     "\t\tCvar_SetQuick (var, value);", "\t\t(void)value;"),
    ("the pool written after the cvars", "host",
     "        PR_WriteJspSwitches(f);\n        Cvar_WriteVariables(f);\n",
     "        Cvar_WriteVariables(f);\n        PR_WriteJspSwitches(f);\n"),
    ("the pool never archived again in the engine", "host",
     "        PR_WriteJspSwitchesDone();\n", ""),
    # #754: the menu
    ("the menu lists only the built-ins", "menu",
     "mods = generation ? PR_JspSwitchCount () : 0;", "mods = 0;"),
    ("the menu lists absent built-ins alongside custom markers", "menu",
     "if (!mods || text)", "if (1)"),
    ("the mix leaves out the mod's switches", "menu",
     "\tint\t\ts, n = JSP_SWITCHES;\n\n\tfor (s = 0; s < n; s++)\n\t{\n\t\tif (Cvar_VariableValue",
     "\tint\t\ts, n = JSP_BUILTIN;\n\n\tfor (s = 0; s < n; s++)\n\t{\n\t\tif (Cvar_VariableValue"),
    ("the presets leave out the mod's switches", "menu",
     "\tfor (s = 0; s < n; s++)\n\t\tCvar_SetValue (M_Jsp_Cvar (s), (mix >> s) & 1);",
     "\tfor (s = 0; s < n && s < JSP_BUILTIN; s++)\n\t\tCvar_SetValue (M_Jsp_Cvar (s), (mix >> s) & 1);"),
    ("Full with 32 switches shifts by 32", "menu",
     "\treturn (n >= (int)sizeof(unsigned) * 8) ? ~0u : (1u << n) - 1;", "\treturn (1u << n) - 1;"),
    ("labels not capitalised", "menu",
     "\t\t\tout[n++] = word ? (char) q_toupper (*in) : *in;", "\t\t\tout[n++] = *in;"),
    ("label underscores kept", "menu",
     "\t\t\tif (*in == '_')\n\t\t\t{\n\t\t\t\tout[n++] = ' ';", "\t\t\tif (*in == '_')\n\t\t\t{\n\t\t\t\tout[n++] = '_';"),
    ("labels keep the prefix", "menu", "\t\tin = M_Jsp_Cvar (s) + 4;", "\t\tin = M_Jsp_Cvar (s);"),
    ("labels not padded", "menu", "\twhile (n < JSP_LABEL_COLS)\n\t\tout[n++] = ' ';\n", ""),
    ("the mod's rows get the absent note", "menu", "\treturn M_JSP_DYNAMIC_NOTE;", "\treturn M_JSP_ABSENT_NOTE;"),
    ("no scrolling", "menu",
     "\telse if (jsp_cursor >= jsp_top + jsp_visible)\n\t\tjsp_top = jsp_cursor - jsp_visible + 1;\n", ""),
    ("rows drawn at their list position", "menu", "\t\ty = 92 + 8*(i - jsp_top);", "\t\ty = 92 + 8*i;"),
    ("cursor drawn at its list position", "menu",
     "M_DrawCharacter (x - 12, 92 + (jsp_cursor - jsp_top)*8,", "M_DrawCharacter (x - 12, 92 + jsp_cursor*8,"),
    ("the pointer ignores the scroll", "menu",
     "\t\tif (h >= 0 && !M_Jsp_IsSkip(jsp_top + h))\n\t\t\tjsp_cursor = jsp_top + h;",
     "\t\tif (h >= 0 && !M_Jsp_IsSkip(h))\n\t\t\tjsp_cursor = h;"),
    ("the footer follows the list", "menu", "M_Jsp_DrawTooltip (92 + 8*(shown + 1), note);", "M_Jsp_DrawTooltip (92 + 8*(items + 1), note);"),
    ("no scroll arrows", "menu", "\t\tif (jsp_top > 0)\n\t\t\tM_DrawCharacter (x - 24, 92, 128);\n", ""),
    ("the filter does not scroll", "menu",
     "\t\t\t}\n\t\t\tM_Jsp_EnsureVisible ();\n\t\t\treturn;", "\t\t\t}\n\t\t\treturn;"),
    ("the window does not follow the keys", "menu",
     "\t\tM_Jsp_Toggle (1);\n\t\tbreak;\n\t}\n\tM_Jsp_EnsureVisible ();\n}", "\t\tM_Jsp_Toggle (1);\n\t\tbreak;\n\t}\n}"),
    ("the window too tall for the canvas", "menu", "#define\tJSP_VISIBLE\t9", "#define\tJSP_VISIBLE\t10"),
]
CONTROLS = [
    ("label reworded, same width", "menu", '"Loose Drops   :"', '"Loose Items   :"'),
]


def main():
    cc = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    base = {"menu": MENU.read_text(), "pr": PR.read_text(), "menu_h": MENU_H.read_text(),
            "progs_h": PROGS_H.read_text(), "host": HOST.read_text()}
    with tempfile.TemporaryDirectory() as td:
        err = check(cc, base, td)
        if err:
            sys.exit("FAIL: " + err)
        blind = []
        for name, key, old, new in MUTANTS:
            if base[key].count(old) != 1:
                sys.exit("FAIL: mutant %r no longer applies; update it" % name)
            s = dict(base)
            s[key] = s[key].replace(old, new)
            if check(cc, s, td) is None:
                blind.append(name)
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
        for name, key, old, new in CONTROLS:
            if base[key].count(old) != 1:
                sys.exit("FAIL: control %r no longer applies; update it" % name)
            s = dict(base)
            s[key] = s[key].replace(old, new)
            e = check(cc, s, td)
            if e:
                sys.exit("FAIL: control %s fails:\n%s" % (name, e))
    print("PASS the jsHexen2 Progs submenu: presets, search, scroll, v6/v7 marker text, "
          "32 markers per progs, mod switching and saved choices (#731/#754/#868/#904); "
          "%d mutants caught, %d controls pass"
          % (len(MUTANTS), len(CONTROLS)))


if __name__ == "__main__":
    main()
