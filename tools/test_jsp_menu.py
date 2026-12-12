#!/usr/bin/env python3
"""Options > Game > jsHexen2 Progs: a Preset row, then one row per jsp_* switch
(GitHub #731).

jsHexen2-progs' optional redesigns are jsp_* cvars that pr_edict.c registers
and the progs reads with cvar().  The submenu leads with a Preset row (Raven
1.12a (Classic) = every switch 0, Full = every switch 1, Custom = anything
else, always derived from the switches), lists one on/off row per switch and,
as jsHexen2's own engine does, offers a switch only where the loaded progs
defines a marker function of the same name (PR_GamecodeDefines).

Compiles the real jsp_rows table and every M_Jsp_* function, M_Menu_Jsp_f,
M_DrawRowNote, M_Menu_Game_f, the Game menu's enum and M_Game_Key out of
engine/hexen2/menu.c against stubs that record what is drawn, with the cvars
starting at the defaults pr_edict.c registers, and checks:

  * Enter on the Game menu's GAME_JSHEXEN2 row opens the submenu, Escape
    there returns to Game with the cursor still on that row;
  * the defaults are the maintainer's (five on, three off) and read Custom;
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
  * the cursor wraps over all rows and the search filter hides rows.

and, as source checks:

  * the table's cvars are exactly the jsp_* cvars pr_edict.c registers, each
    once, so a switch added there without a row fails here;
  * every row's cvar has a marker function in gamecode/hc/portals (the tree
    that carries all eight), so a row cannot name a switch no progs defines;
  * labels fit the 14-column label field, notes M_ROWNOTE_MAX, and the
    longest preset name ends inside the 320-unit canvas;
  * the Game menu draws the row, and M_Draw and M_Keydown dispatch m_jshexen2.

Every run also applies mutations in memory and requires each to be caught,
plus a control that must still pass.

Stock python3 and a C compiler; lint.yml.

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
PORTALS = ROOT / "gamecode/hc/portals"
LABEL_COLS = 15		# "Field of View :": x=76 to the value column at x=220 leaves 18
PRESET_X = 132		# where M_Jsp_Draw prints the preset's name

# The maintainer's decision (2026-12-12): five on, three off.
DEFAULTS = {"jsp_baglist": 0, "jsp_golembox": 0, "jsp_hammerreturn": 1, "jsp_levelup": 1,
            "jsp_loosedrops": 0, "jsp_swimstrokes": 1, "jsp_tempestcharge": 1, "jsp_torchblaze": 1}


def function_body(src, name):
    m = re.search(r"^static [^\n;]*\b%s \([^)]*\)\n\{" % re.escape(name), src, re.M)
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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int qboolean;
#define true 1
#define false 0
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
static int hover = -1;
static int M_MouseToMenuItem (int y, int first, int h, int n) { (void)y; (void)first; (void)h; (void)n; return hover; }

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

/* the cvars pr_edict.c registers, with its defaults, and nothing else */
typedef struct { const char *name; const char *default_string; } cvar_t;
static cvar_t cvars[] = { @CVAR_TABLE@ };
#define NCVARS ((int)(sizeof (cvars) / sizeof (cvars[0])))
static float cvar_values[NCVARS];
static int cvar_index (const char *name)
{
	int i;
	for (i = 0; i < NCVARS; i++)
		if (!strcmp (cvars[i].name, name))
			return i;
	fprintf (stderr, "unregistered cvar %s\n", name);
	abort ();
}
static cvar_t *Cvar_FindVar (const char *name) { return &cvars[cvar_index (name)]; }
static float Cvar_VariableValue (const char *name) { return cvar_values[cvar_index (name)]; }
static void Cvar_SetValue (const char *name, float v) { cvar_values[cvar_index (name)] = v; }

/* the loaded progs: no running game, or which markers it defines */
static int game_running;
static unsigned defined_mask;
static int PR_GamecodeDefines (const char *fn) {
	if (!game_running)
		return -1;
	return (defined_mask >> cvar_index (fn)) & 1;
}

/* what the menu draws, recorded */
static struct { int x, y; char text[64]; } printed[64];
static int nprinted, checkbox_y[64], checkbox_on[64], ncheck, cursor_y;
static void M_Print (int x, int y, const char *s)
{
	assert (nprinted < 64 && strlen (s) < 64);
	printed[nprinted].x = x; printed[nprinted].y = y; strcpy (printed[nprinted].text, s); nprinted++;
}
static void M_PrintWhite (int x, int y, const char *s) { M_Print (x, y, s); }
static void M_DrawCheckbox (int x, int y, int on) { assert (x == 220); checkbox_y[ncheck] = y; checkbox_on[ncheck] = on; ncheck++; }
static void M_DrawCharacter (int x, int y, int c) { (void)x; (void)c; cursor_y = y; }

/* the Game menu around its row: every other row is a plain one */
static int adjusted;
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
static void draw (void)
{
	nprinted = ncheck = 0;
	cursor_y = -1;
	M_Jsp_Draw ();
}
#define ROWY(i) (92 + 8*(i))
#define SW(s) ((s) + 1)		/* switch s's row */
#define STATUS (at (-1, ROWY (JSP_ITEMS)))
#define NOTE (at (-1, ROWY (JSP_ITEMS + 1)))
#define NOTE2 (at (-1, ROWY (JSP_ITEMS + 2)))
#define PRESET (at (PRESET_X, ROWY (JSP_PRESET)))
static int streq (const char *a, const char *b) { return a && b && !strcmp (a, b); }
static void set_mix (unsigned mix) { int s; for (s = 0; s < JSP_SWITCHES; s++) cvar_values[cvar_index (jsp_rows[s].cvar)] = (mix >> s) & 1; }
static unsigned mix_now (void) { int s; unsigned m = 0; for (s = 0; s < JSP_SWITCHES; s++) if (Cvar_VariableValue (jsp_rows[s].cvar)) m |= 1u << s; return m; }
static void reset_defaults (void) { int i; for (i = 0; i < NCVARS; i++) cvar_values[i] = (float)atof (cvars[i].default_string); }
#define FAIL(...) do { printf (__VA_ARGS__); putchar ('\n'); return 1; } while (0)

int main (void)
{
	int i, j, s;
	unsigned defaults_mix, expect = 0;

	reset_defaults ();
	defaults_mix = mix_now ();
	for (s = 0; s < JSP_SWITCHES; s++)
		for (i = 0; i < (int)(sizeof (decided) / sizeof (decided[0])); i++)
			if (!strcmp (decided[i].name, jsp_rows[s].cvar) && decided[i].on)
				expect |= 1u << s;
	if (defaults_mix != expect) FAIL ("registered defaults mix %#x, decided %#x", defaults_mix, expect);

	/* reachable from Game, and back */
	m_state = m_game;
	game_cursor = GAME_JSHEXEN2;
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

	/* Enter: Custom -> Classic -> Full -> Custom, the mix restored */
	M_Jsp_Key (K_ENTER);
	draw ();
	if (mix_now () != 0 || !streq (PRESET, "Raven 1.12a (Classic)")) FAIL ("Classic does not set every switch 0 (%#x, %s)", mix_now (), PRESET);
	for (s = 0; s < JSP_SWITCHES; s++)
		if (check_at (ROWY (SW (s))) != 0) FAIL ("switch %d checkbox not off under Classic", s);
	M_Jsp_Key (K_ENTER);
	draw ();
	if (mix_now () != JSP_ALL || !streq (PRESET, "Full")) FAIL ("Full does not set every switch 1");
	for (s = 0; s < JSP_SWITCHES; s++)
		if (check_at (ROWY (SW (s))) != 1) FAIL ("switch %d checkbox not on under Full", s);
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
		draw ();
		if (!streq (PRESET, "Custom")) FAIL ("switch %d on from Classic does not read Custom", s);
		/* and back again reads Classic */
		M_Jsp_Key (K_LEFTARROW);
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
	game_running = 1;
	defined_mask = ~0u;
	for (s = 0; s < JSP_SWITCHES; s++)
	{
		int keys[3] = { K_ENTER, K_RIGHTARROW, K_LEFTARROW };
		int k;
		for (k = 0; k < 3; k++)
		{
			set_mix (0);
			jsp_cursor = SW (s);
			M_Jsp_Key (keys[k]);
			for (j = 0; j < NCVARS; j++)
				if (cvar_values[j] != (j == cvar_index (jsp_rows[s].cvar)))
					FAIL ("switch %d key %d: %s is %g", s, keys[k], cvars[j].name, cvar_values[j]);
			draw ();
			if (check_at (ROWY (SW (s))) != 1) FAIL ("switch %d: checkbox does not show it on", s);
			M_Jsp_Key (keys[k]);
			if (Cvar_VariableValue (jsp_rows[s].cvar) != 0) FAIL ("switch %d: a second press does not switch it off", s);
		}
		draw ();
		if (!streq (at (76, ROWY (SW (s))), jsp_rows[s].label)) FAIL ("switch %d: label not drawn", s);
		if (check_at (ROWY (SW (s))) != 0) FAIL ("switch %d: no checkbox", s);
		if (cursor_y != ROWY (SW (s))) FAIL ("switch %d: cursor not drawn on it", s);
		if (!streq (NOTE, jsp_rows[s].note) || NOTE2) FAIL ("switch %d: note is not its own", s);
		if (STATUS) FAIL ("status \"%s\" with every marker present", STATUS);
	}

	/* a progs without one marker: that row is inert and says why */
	for (s = 0; s < JSP_SWITCHES; s++)
	{
		defined_mask = ~(1u << cvar_index (jsp_rows[s].cvar));
		set_mix (0);
		jsp_cursor = SW (s);
		sounds = 0;
		M_Jsp_Key (K_ENTER);
		M_Jsp_Key (K_RIGHTARROW);
		if (mix_now ()) FAIL ("absent switch %d changed a switch", s);
		if (sounds) FAIL ("an absent row sounded as if it toggled");
		draw ();
		if (!streq (at (220, ROWY (SW (s))), "--") || check_at (ROWY (SW (s))) != -1)
			FAIL ("absent switch %d does not read --", s);
		if (!streq (NOTE, M_JSP_ABSENT_NOTE)) FAIL ("absent switch %d: note \"%s\"", s, NOTE ? NOTE : "(none)");
		if (STATUS) FAIL ("status line with some markers present");
		for (j = 0; j < JSP_SWITCHES; j++)
			if (j != s && check_at (ROWY (SW (j))) != 0) FAIL ("switch %d lost its checkbox", j);
		if (!streq (PRESET, "Raven 1.12a (Classic)")) FAIL ("Preset not live with some markers present");
		/* switched on (the defaults switch most on): still "--", never its value */
		cvar_values[cvar_index (jsp_rows[s].cvar)] = 1;
		draw ();
		if (!streq (at (220, ROWY (SW (s))), "--") || check_at (ROWY (SW (s))) != -1)
			FAIL ("absent switch %d, switched on, does not read --", s);
	}

	/* Raven's progs: none of them, the Preset included */
	defined_mask = 0;
	set_mix (0);
	draw ();
	if (!streq (STATUS, M_JSP_NONE_STATUS)) FAIL ("no-marker progs does not say so");
	for (i = 0; i < JSP_ITEMS; i++)
		if (!streq (at (220, ROWY (i)), "--")) FAIL ("row %d offered with no marker", i);
	jsp_cursor = JSP_PRESET;
	M_Jsp_Key (K_ENTER);
	draw ();
	if (mix_now () || !streq (NOTE, M_JSP_ABSENT_NOTE)) FAIL ("the Preset row is live with no marker");

	/* no running game: every row live, and the status says for what */
	game_running = 0;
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
		if ((at (76, ROWY (i)) != NULL) != (i > 0 && strstr (jsp_rows[i - 1].label, "Torch") != NULL))
			FAIL ("filter \"torc\" shows row %d wrongly", i);
	if (jsp_cursor == 0 || strstr (jsp_rows[jsp_cursor - 1].label, "Torch") == NULL) FAIL ("cursor left on a hidden row");
	M_Jsp_Key (K_ESCAPE);
	if (M_Filter_Active () || m_state != m_jshexen2) FAIL ("Escape does not clear the filter first");

	puts ("ok");
	return 0;
}
'''


def harness_source(s):
    menu = s["menu"]
    regs = registered(s["pr"])
    src = PRELUDE.replace("@CVAR_TABLE@", ", ".join('{ "%s", "%s" }' % r for r in regs))
    src += "#define PRESET_X %d\n" % PRESET_X
    src += ("static const struct { const char *name; int on; } decided[] = { "
            + ", ".join('{ "%s", %d }' % kv for kv in sorted(DEFAULTS.items())) + " };\n")
    src += block(menu, "enum\n{\n\tGAME_FOV = 0,", "};")
    src += "static int game_cursor;\n"
    src += "static qboolean M_Game_IsSkip (int i) { return i < 0 || i >= GAME_ITEMS; }\n"
    src += "static void M_Game_AdjustSliders (int dir) { (void)dir; adjusted++; }\n"
    src += "static void M_Menu_Jsp_f (void);\n"
    src += re.search(r"#define\tM_ROWNOTE_MAX\t\d+\n", menu).group(0)
    src += function_body(menu, "M_DrawRowNote")
    src += function_body(menu, "M_Menu_Game_f")
    src += function_body(menu, "M_Game_Key")
    src += block(menu, "static const struct\n{\n\tconst char\t*cvar;", "static qboolean\tjsp_custom_known;")
    for f in ("M_Jsp_Mix", "M_Jsp_PresetOf", "M_Jsp_RememberMix", "M_Jsp_SetMix", "M_Jsp_RowDefined",
              "M_Jsp_Label", "M_Jsp_IsSkip", "M_Menu_Jsp_f", "M_Jsp_RotatePreset", "M_Jsp_Toggle",
              "M_Jsp_Draw", "M_Jsp_Key"):
        src += function_body(menu, f)
    return src + HARNESS


def run_harness(cc, s, td):
    try:
        src = harness_source(s)
    except (ValueError, AttributeError) as e:
        return str(e)
    c, exe = Path(td) / "t.c", Path(td) / "t"
    c.write_text(src)
    r = subprocess.run([cc, "-std=c99", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                        "-o", str(exe), str(c)], capture_output=True, text=True)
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
    if len(names) < 8:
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
    if "M_PrintWhite (%d, 92 + 8*i, jsp_preset_names" % PRESET_X not in menu:
        errs.append("the preset is not drawn at x=%d" % PRESET_X)
    if not re.search(r'M_Print \(76, 92 \+ 8\*GAME_JSHEXEN2, "jsHexen2 Progs\.\.\."\);', menu):
        errs.append("M_Game_Draw does not draw the jsHexen2 Progs row")
    if not re.search(r"case m_jshexen2:\s*M_Jsp_Draw \(\);\s*break;", menu):
        errs.append("M_Draw does not dispatch m_jshexen2")
    if not re.search(r"case m_jshexen2:\s*M_Jsp_Key \(key\);\s*return;", menu):
        errs.append("M_Keydown does not dispatch m_jshexen2")
    if "m_jshexen2," not in s["menu_h"]:
        errs.append("menu.h has no m_jshexen2")
    if not re.search(r"int PR_GamecodeDefines \(const char \*fn_name\)\n\{\n\tif \(!sv\.active \|\| !progs\)\n\t\treturn -1;", pr):
        errs.append("PR_GamecodeDefines no longer answers -1 without a running game")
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
     '\t\tif (defined == 0)\n\t\t\tM_Print (220, 92 + 8*i, "--");\n',
     '\t\tif (defined == 0)\n\t\t\tM_DrawCheckbox (220, 92 + 8*i, 0);\n'),
    ("Preset live with no marker", "menu",
     "\t\tif (d != 0)\n\t\t\treturn d;\n\t}\n\treturn 0;", "\t\tif (d != 0)\n\t\t\treturn d;\n\t}\n\treturn 1;"),
    ("no none-status", "menu", "\telse if (have == 0)\n\t\tstatus = M_JSP_NONE_STATUS;\n", ""),
    ("Game row does not open it", "menu",
     "\t\tif (game_cursor == GAME_JSHEXEN2)\n\t\t{\n\t\t\tM_Menu_Jsp_f ();\n\t\t\treturn;\n\t\t}\n", ""),
    ("Escape goes to Options", "menu",
     "\t\tM_Menu_Game_f ();\n\t\tbreak;\n\tcase K_ENTER:\n\t\tm_entersound = true;\n\t\tM_Jsp_Toggle",
     "\t\tM_Menu_Options_f ();\n\t\tbreak;\n\tcase K_ENTER:\n\t\tm_entersound = true;\n\t\tM_Jsp_Toggle"),
    ("toggle writes the wrong value", "menu",
     "Cvar_SetValue (cvar, !Cvar_VariableValue (cvar));", "Cvar_SetValue (cvar, 1);"),
    ("an absent row shows its value when on", "menu",
     '\t\tif (defined == 0)\n\t\t\tM_Print (220, 92 + 8*i, "--");\n',
     '\t\tif (defined == 0 && (i == JSP_PRESET || !((mix >> (i - 1)) & 1)))\n\t\t\tM_Print (220, 92 + 8*i, "--");\n'),
    ("the level-up note names the protocol", "menu",
     '"One message with level, health, mana"', '"One level-up message, on protocol 2026"'),
    ("note too long", "menu", '"Aim at a backpack to list its contents"',
     '"Aim at a backpack to list all its contents"'),
    ("remote reads as no game", "menu", "? M_JSP_REMOTE_STATUS : M_JSP_NOGAME_STATUS", "? M_JSP_NOGAME_STATUS : M_JSP_NOGAME_STATUS"),
    ("progs read without a running game", "pr", "\tif (!sv.active || !progs)\n\t\treturn -1;\n", "\tif (!progs)\n\t\treturn -1;\n"),
    ("Classic sets all on", "menu", "\tif (cur == JSP_CLASSIC)\n\t\tM_Jsp_SetMix (0);", "\tif (cur == JSP_CLASSIC)\n\t\tM_Jsp_SetMix (JSP_ALL);"),
    ("Custom forgets the mix", "menu", "\telse\n\t\tM_Jsp_SetMix (jsp_custom_mix);", "\telse\n\t\tM_Jsp_SetMix (JSP_ALL & ~1u);"),
    ("the draw does not remember the mix", "menu",
     "\t/* A mix set from the console is a custom mix too. */\n\tM_Jsp_RememberMix (mix);\n", ""),
    ("the rotation does not remember the mix", "menu",
     "\tM_Jsp_RememberMix (mix);\n\tn = jsp_custom_known", "\tn = jsp_custom_known"),
    ("the preset shows a stale value", "menu",
     "jsp_preset_names[M_Jsp_PresetOf (mix)]", "jsp_preset_names[JSP_CUSTOM]"),
    ("Left rotates forward", "menu", "\tcase K_LEFTARROW:\n\t\tM_Jsp_Toggle (-1);", "\tcase K_LEFTARROW:\n\t\tM_Jsp_Toggle (1);"),
]
CONTROLS = [
    ("label reworded, same width", "menu", '"Loose Drops   :"', '"Loose Items   :"'),
]


def main():
    cc = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    base = {"menu": MENU.read_text(), "pr": PR.read_text(), "menu_h": MENU_H.read_text()}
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
    print("PASS the jsHexen2 Progs submenu: a derived Preset row, one live row per registered "
          "jsp_* switch, the maintainer's defaults, the loaded progs' markers, reached from Game "
          "(#731); %d mutants caught, %d controls pass" % (len(MUTANTS), len(CONTROLS)))


if __name__ == "__main__":
    main()
