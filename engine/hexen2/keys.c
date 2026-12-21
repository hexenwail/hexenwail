/*
 * keys.c -- key up events are sent even if in console mode
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 2006-2012  O.Sezer
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "sdl_inc.h"
#include "quakedef.h"
#include "input.h"	/* IN_GetGamepadType for brand-aware glyphs */

char	key_lines[32][MAXCMDLINE];
int		key_linepos;
static qboolean	shift_down = false;
int		key_lastpress;
int		key_insert = 1;		// insert/overwrite mode toggle

int		edit_line = 0;
static int	history_line = 0;

static keydest_t	key_dest;
static qboolean		key_gamekey, prev_gamekey;

int		key_count;		// incremented every key event

char		*keybindings[MAX_KEYS];
char		*doublebindings[MAX_KEYS];	// double-tap bindings, parallel to keybindings[]
static qboolean	consolekeys[MAX_KEYS];	// if true, can't be rebound while in console
static qboolean	menubound[MAX_KEYS];		// if true, can't be rebound while in menu
static int	keyshift[MAX_KEYS];		// key to map to if shift held down in console
static int	key_repeats[MAX_KEYS];	// if > 1, it is autorepeating
static qboolean	keyreserved[MAX_KEYS];	// hardcoded, can't be rebound by the user
/* Layout-independent defaults for consolekeys/menubound, snapshotted at the end
 * of Key_Init.  Whichever key is bound to "toggleconsole" gets its entries
 * overridden (see Key_UpdateToggleConsole); unbinding it restores these.
 * uhexen2-slhi. */
static qboolean	consolekeys_default[MAX_KEYS];
static qboolean	menubound_default[MAX_KEYS];
static qboolean	keydown[MAX_KEYS];
static double	key_lastdown[MAX_KEYS];	// realtime timestamp of last key-down for each key
static qboolean	key_doubletap_active[MAX_KEYS]; // true if doublebinding +cmd is currently active
static cvar_t	key_doubletap_time = {"key_doubletap_time", "0.4", CVAR_ARCHIVE};

typedef struct
{
	const char	*name;
	int		keynum;
} keyname_t;

static keyname_t keynames[] =
{
	{"TAB", K_TAB},
	{"ENTER", K_ENTER},
	{"ESCAPE", K_ESCAPE},
	{"SPACE", K_SPACE},
	{"BACKSPACE", K_BACKSPACE},
	{"UPARROW", K_UPARROW},
	{"DOWNARROW", K_DOWNARROW},
	{"LEFTARROW", K_LEFTARROW},
	{"RIGHTARROW", K_RIGHTARROW},

	{"ALT", K_ALT},
	{"CTRL", K_CTRL},
	{"SHIFT", K_SHIFT},
	
	{"F1", K_F1},
	{"F2", K_F2},
	{"F3", K_F3},
	{"F4", K_F4},
	{"F5", K_F5},
	{"F6", K_F6},
	{"F7", K_F7},
	{"F8", K_F8},
	{"F9", K_F9},
	{"F10", K_F10},
	{"F11", K_F11},
	{"F12", K_F12},

	{"INS", K_INS},
	{"DEL", K_DEL},
	{"PGDN", K_PGDN},
	{"PGUP", K_PGUP},
	{"HOME", K_HOME},
	{"END", K_END},

//	{"KP_NUMLOCK", K_KP_NUMLOCK},
	{"KP_SLASH", K_KP_SLASH},
	{"KP_STAR", K_KP_STAR},
	{"KP_MINUS", K_KP_MINUS},
	{"KP_HOME", K_KP_HOME},
	{"KP_UPARROW", K_KP_UPARROW},
	{"KP_PGUP", K_KP_PGUP},
	{"KP_PLUS", K_KP_PLUS},
	{"KP_LEFTARROW", K_KP_LEFTARROW},
	{"KP_5", K_KP_5},
	{"KP_RIGHTARROW", K_KP_RIGHTARROW},
	{"KP_END", K_KP_END},
	{"KP_DOWNARROW", K_KP_DOWNARROW},
	{"KP_PGDN", K_KP_PGDN},
	{"KP_ENTER", K_KP_ENTER},
	{"KP_INS", K_KP_INS},
	{"KP_DEL", K_KP_DEL},

	{"COMMAND", K_COMMAND},

	{"MOUSE1", K_MOUSE1},
	{"MOUSE2", K_MOUSE2},
	{"MOUSE3", K_MOUSE3},
	{"MWHEELUP", K_MWHEELUP},
	{"MWHEELDOWN", K_MWHEELDOWN},
	{"MOUSE4", K_MOUSE4},
	{"MOUSE5", K_MOUSE5},

	{"JOY1", K_JOY1},
	{"JOY2", K_JOY2},
	{"JOY3", K_JOY3},
	{"JOY4", K_JOY4},

	{"AUX1", K_AUX1},
	{"AUX2", K_AUX2},
	{"AUX3", K_AUX3},
	{"AUX4", K_AUX4},
	{"AUX5", K_AUX5},
	{"AUX6", K_AUX6},
	{"AUX7", K_AUX7},
	{"AUX8", K_AUX8},
	{"AUX9", K_AUX9},
	{"AUX10", K_AUX10},
	{"AUX11", K_AUX11},
	{"AUX12", K_AUX12},
	{"AUX13", K_AUX13},
	{"AUX14", K_AUX14},
	{"AUX15", K_AUX15},
	{"AUX16", K_AUX16},
	{"AUX17", K_AUX17},
	{"AUX18", K_AUX18},
	{"AUX19", K_AUX19},
	{"AUX20", K_AUX20},
	{"AUX21", K_AUX21},
	{"AUX22", K_AUX22},
	{"AUX23", K_AUX23},
	{"AUX24", K_AUX24},
	{"AUX25", K_AUX25},
	{"AUX26", K_AUX26},
	{"AUX27", K_AUX27},
	{"AUX28", K_AUX28},
	{"AUX29", K_AUX29},
	{"AUX30", K_AUX30},
	{"AUX31", K_AUX31},
	{"AUX32", K_AUX32},

	{"GP_A", K_GP_A},
	{"GP_B", K_GP_B},
	{"GP_X", K_GP_X},
	{"GP_Y", K_GP_Y},
	{"GP_LSHOULDER", K_GP_LSHOULDER},
	{"GP_RSHOULDER", K_GP_RSHOULDER},
	{"GP_LTRIGGER", K_GP_LTRIGGER},
	{"GP_RTRIGGER", K_GP_RTRIGGER},
	{"GP_LTHUMB", K_GP_LTHUMB},
	{"GP_RTHUMB", K_GP_RTHUMB},
	{"GP_BACK", K_GP_BACK},
	{"GP_START", K_GP_START},
	{"GP_DPAD_UP", K_GP_DPAD_UP},
	{"GP_DPAD_DOWN", K_GP_DPAD_DOWN},
	{"GP_DPAD_LEFT", K_GP_DPAD_LEFT},
	{"GP_DPAD_RIGHT", K_GP_DPAD_RIGHT},

	{"GP_A_ALT", K_GP_A_ALT},
	{"GP_B_ALT", K_GP_B_ALT},
	{"GP_X_ALT", K_GP_X_ALT},
	{"GP_Y_ALT", K_GP_Y_ALT},
	{"GP_LSHOULDER_ALT", K_GP_LSHOULDER_ALT},
	{"GP_RSHOULDER_ALT", K_GP_RSHOULDER_ALT},
	{"GP_LTRIGGER_ALT", K_GP_LTRIGGER_ALT},
	{"GP_RTRIGGER_ALT", K_GP_RTRIGGER_ALT},
	{"GP_LTHUMB_ALT", K_GP_LTHUMB_ALT},
	{"GP_RTHUMB_ALT", K_GP_RTHUMB_ALT},
	{"GP_BACK_ALT", K_GP_BACK_ALT},
	{"GP_START_ALT", K_GP_START_ALT},

	{"PAUSE", K_PAUSE},

	{"SEMICOLON", ';'},	// because a raw semicolon seperates commands

	{NULL,		0}
};

/*
==============================================================================

			LINE TYPING INTO THE CONSOLE

==============================================================================
*/

/*
Argument completion. Each row says how to complete one argument slot of
one command: argno 1 is the first argument, argno 0 being the command
word itself, which the command/cvar/alias listers already handle. A
command can appear more than once when its slots take different things
-- "record <demoname> [<map>]" is why the table is keyed on the slot and
not just the command.

The completer has the same shape as ListCommands/ListCvars. cleanup (may
be NULL) releases whatever storage the returned strings live in;
CompleteCommand calls it on every path once it is done with them.
*/
typedef int  (*arg_completer_t) (const char *prefix, const char **buf, int pos);
typedef void (*arg_cleanup_t) (void);

static const struct
{
	const char	*command;
	int		argno;
	arg_completer_t	complete;
	arg_cleanup_t	cleanup;
} arg_completion_types[] =
{
	{ "map",		1,	ListMaps,	FS_FreeNameList },
	{ "changelevel",	1,	ListMaps,	FS_FreeNameList },
	{ "game",		1,	ListGames,	FS_FreeNameList },
	{ "record",		1,	ListDemos,	FS_FreeNameList },
	{ "record",		2,	ListMaps,	FS_FreeNameList },
	{ "playdemo",		1,	ListDemos,	FS_FreeNameList },
	{ "timedemo",		1,	ListDemos,	FS_FreeNameList },
	{ "exec",		1,	ListCfgs,	FS_FreeNameList },
	{ "save",		1,	ListSaves,	FS_FreeNameList },
	{ "load",		1,	ListSaves,	FS_FreeNameList },
	{ "sky",		1,	ListSkies,	FS_FreeNameList },
};

#define NUM_ARG_COMPLETIONS	(int)(sizeof(arg_completion_types)/sizeof(arg_completion_types[0]))

static void CompleteCommand (void)
{
	char	*matches[MAX_MATCHES];
	char		backup[MAXCMDLINE];
	char		cmdword[MAXCMDLINE];
	char		c, *prefix, *workline, *next;
	qboolean	editing;
	arg_cleanup_t	cleanup;
	int		count, i, argno, entry;
	size_t		offset, len1, len2, cmdlen;

	if (key_linepos < 2)
		return;

	workline = key_lines[edit_line];
	c = workline[key_linepos];
	editing = (c != 0);

	if (editing)
	{
		// make a copy of the text starting from the
		// cursor position (see below)
		q_strlcpy(backup, workline + key_linepos, sizeof(backup));
	}

	// complete the text only up to the cursor position:
	// bash style. cut off the rest for now.
	workline[key_linepos] = 0;
	prefix = workline + 1;

	// skip the leading whitespace and command markers
	while (*prefix)
	{
		if (*prefix != '\\' && *prefix != '/' && *prefix > ' ')
			break;
		++prefix;
	}

	// if the remainder line has no length, don't bother
	if (!*prefix)
	{
		workline[key_linepos] = c;
		return;
	}

	// walk the tokens ahead of the cursor to find which argument slot the
	// cursor sits in, leaving prefix on the token being completed. argno 0
	// means the cursor is still on the command word itself.
	argno = 0;
	cmdword[0] = 0;
	for (;;)
	{
		next = strchr (prefix, ' ');
		if (!next)
			break;
		if (argno == 0)
		{
			cmdlen = next - prefix;
			if (cmdlen >= sizeof(cmdword))
				cmdlen = sizeof(cmdword) - 1;
			memcpy (cmdword, prefix, cmdlen);
			cmdword[cmdlen] = 0;
		}
		argno++;
		// a run of spaces is one separator, matching how the command
		// itself will be tokenized -- otherwise "map  demo" would look
		// like argument 2 and refuse to complete
		prefix = next + 1;
		while (*prefix == ' ')
			++prefix;
	}

	count = 0;
	cleanup = NULL;

	if (argno == 0)
	{
		// no argument typed yet: complete the command word itself
		count += ListCommands(prefix, (const char**)matches, count);
		count += ListCvars   (prefix, (const char**)matches, count);
		count += ListAlias   (prefix, (const char**)matches, count);
	}
	else
	{
		entry = -1;
		for (i = 0; i < NUM_ARG_COMPLETIONS; i++)
		{
			if (arg_completion_types[i].argno == argno &&
			    !q_strcasecmp(cmdword, arg_completion_types[i].command))
			{
				entry = i;
				break;
			}
		}

		// nothing knows how to complete this slot: leave the line alone
		if (entry < 0)
		{
			workline[key_linepos] = c;
			return;
		}

		cleanup = arg_completion_types[entry].cleanup;
		count = arg_completion_types[entry].complete (prefix, (const char**)matches, 0);
	}

	// where in the line the token being completed starts: the command
	// word at workline+1, or the argument just past its space
	offset = prefix - workline;

	// store the length of the relevant partial
	len1 = len2 = strlen(prefix);

	// Everything below must leave key_linepos <= MAXCMDLINE-1, so that the
	// terminator lands inside workline and the q_strlcpy that puts the tail
	// back is handed a size of at least 1. offset is wherever the token under
	// the cursor starts, so unlike the command word it can sit arbitrarily
	// far into the line and a completed name can run off the end.
	if (count)
	{
		// do not do a full auto-complete
		// unless there is only one match
		if (count == 1)
		{
			q_strlcpy (workline + offset, matches[0], MAXCMDLINE-offset);
			key_linepos = offset + strlen(workline + offset);
			// append the trailing space only if it still fits
			if (key_linepos < MAXCMDLINE - 1)
			{
				workline[key_linepos] = ' ';
				key_linepos++;
			}
		}
		else
		{
			// more than one match, sort and list all of them
			qsort (matches, count, sizeof(char *), COM_StrCompare);
			Con_Printf("\n");
#if 0
			// plain listing
			for (i = 0; i < count && i < MAX_MATCHES; i++)
				Con_Printf ("%s\n", matches[i]);
			Con_Printf("\n%d matches found\n\n", count);
#else
			// S.A.: columnize the listing.
			Con_Printf("%d possible completions:\n\n", count);
			Con_ShowList (count, (const char**) matches);
			Con_Printf("\n");
#endif

			// cycle throgh all matches and see
			// if there is a partial completion
		_search:
			if (!matches[0][len2])
				goto _check;
			for (i = 1; i < count && i < MAX_MATCHES; i++)
			{
				// compare case-insensitively: map names carry their
				// on-disk casing, so a byte compare would cut the
				// common prefix short at the first casing difference
				if (q_strncasecmp(matches[0] + len2, matches[i] + len2, 1) != 0)
					goto _check;
			}
			++len2;
			goto _search;
		_check:
			// clamp before the copy, not after: len2 is bounded only by
			// the length of the matched name
			if (len2 > MAXCMDLINE - 1 - offset)
				len2 = MAXCMDLINE - 1 - offset;
			if (len2 > len1)	// found a partial match
			{
				// always take the bytes from matches[0] so the line
				// holds one real name's casing, never a splice
				strncpy (workline + offset, matches[0], len2);
				key_linepos = offset + len2;
			}
		}

		workline[key_linepos] = 0;
	}

	if (cleanup)
		cleanup ();

	// put back the remainder of the original text
	// which was lost after the trimming
	if (editing)
		q_strlcpy (workline + key_linepos, backup, MAXCMDLINE-key_linepos);
}

static void PasteToConsole (void)
{
	char *cbd, *p, *workline;
	int mvlen, inslen;

	if (key_linepos == MAXCMDLINE - 1)
		return;

	if ((cbd = Sys_GetClipboardData()) == NULL)
		return;

	p = cbd;
	while (*p)
	{
		if (*p == '\n' || *p == '\r' || *p == '\b')
		{
			*p = 0;
			break;
		}
		p++;
	}

	inslen = (int) (p - cbd);
	if (inslen + key_linepos > MAXCMDLINE - 1)
		inslen = MAXCMDLINE - 1 - key_linepos;
	if (inslen <= 0) goto done;

	workline = key_lines[edit_line];
	workline += key_linepos;
	mvlen = (int) strlen(workline);
	if (mvlen + inslen + key_linepos > MAXCMDLINE - 1)
	{
		mvlen = MAXCMDLINE - 1 - key_linepos - inslen;
		if (mvlen < 0) mvlen = 0;
	}

	// insert the string
	if (mvlen != 0)
		memmove (workline + inslen, workline, mvlen);
	memcpy (workline, cbd, inslen);
	key_linepos += inslen;
	workline[mvlen + inslen] = '\0';
  done:
	Z_Free(cbd);
}

/*
====================
Key_Console

Interactive line editing and console scrollback
====================
*/
static void Key_Console (int key)
{
	int	history_line_last;
	size_t		len;
	char	*workline = key_lines[edit_line];

	switch (key)
	{
	case K_ENTER:
		Cbuf_AddText (workline + 1);	// skip the >
		Cbuf_AddText ("\n");
		Con_Printf ("%s\n", workline);
		edit_line = (edit_line + 1) & 31;
		history_line = edit_line;
		key_lines[edit_line][0] = ']';
		key_lines[edit_line][1] = 0;
		key_linepos = 1;
		if (cls.state == ca_disconnected)
			SCR_UpdateScreen ();	// force an update, because the command
								// may take some time
		return;

	case K_TAB:
		CompleteCommand ();
		return;

	case K_LEFTARROW:
		if (key_linepos < 2)
			return;
		if (keydown[K_CTRL])
		{
		/* ctrl - left, word processor style: first,
		 * move to the ending of previous word, then
		 * move to its beginning
		 */
			char *p = workline + key_linepos - 1;
			while (p != workline && *p == ' ')
				--p;
			while (p != workline)
			{
				if (*--p == ' ')
					break;
			}
			key_linepos = (int)(p - workline) + 1;
		}
		else	/* simple cursor-to-left, only. */
		{
			--key_linepos;
		}
		return;

	case K_RIGHTARROW:
		if (!workline[key_linepos])
			return;
		if (keydown[K_CTRL])
		{
		/* ctrl - right, word processor style: if
		 * we are on a text move to its end, then
		 * move to the beginning of the next word
		 */
			char *p = workline + key_linepos;
			while (*p && *p != ' ')
				++p;
			while (*p && *p == ' ')
				++p;
			key_linepos = (int)(p - workline);
		}
		else	/* simple cursor-to-right only. */
		{
			++key_linepos;
		}
		return;

	case K_BACKSPACE:
		if (key_linepos > 1)
		{
			workline += key_linepos - 1;
			if (workline[1])
			{
				len = strlen(workline);
				memmove (workline, workline + 1, len);
			}
			else	*workline = 0;

			key_linepos--;
		}
		return;

	case K_DEL:
		workline += key_linepos;
		if (*workline)
		{
			if (workline[1])
			{
				len = strlen(workline);
				memmove (workline, workline + 1, len);
			}
			else	*workline = 0;
		}
		return;

	case K_UPARROW:
		history_line_last = history_line;
		do
		{
			history_line = (history_line - 1) & 31;
		} while (history_line != edit_line && !key_lines[history_line][1]);

		if (history_line == edit_line)
			history_line = history_line_last;

		len = strlen(key_lines[history_line]);
		memmove(workline, key_lines[history_line], len+1);
		key_linepos = (int)len;
		return;

	case K_DOWNARROW:
		if (history_line == edit_line)
			return;
		do
		{
			history_line = (history_line + 1) & 31;
		} while (history_line != edit_line && !key_lines[history_line][1]);

		if (history_line == edit_line)
		{
			workline[0] = ']';
			workline[1] = 0;
			key_linepos = 1;
		}
		else
		{
			len = strlen(key_lines[history_line]);
			memmove(workline, key_lines[history_line], len+1);
			key_linepos = (int)len;
		}
		return;

	case K_PGUP:
	case K_MWHEELUP:
		con->display -= 2;
		return;

	case K_PGDN:
	case K_MWHEELDOWN:
		con->display += 2;
		if (con->display > con->current)
			con->display = con->current;
		return;

	case K_HOME:
		if (keydown[K_CTRL])
			con->display = con->current - con_totallines + 10;
		else	key_linepos = 1;
		return;

	case K_END:
		if (keydown[K_CTRL])
			con->display = con->current;
		else	key_linepos = strlen(workline);
		return;

	case K_INS:
		if (keydown[K_SHIFT])		/* Shift+Ins paste */
			PasteToConsole();
		else	key_insert ^= 1;
		return;

	case 'v':
	case 'V':
#if defined(PLATFORM_OSX) || defined(PLATFORM_MAC)
		if (keydown[K_COMMAND]) {	/* Cmd+V paste (Mac-only) */
			PasteToConsole();
			return;
		}
#endif
		if (keydown[K_CTRL]) {		/* Ctrl+v paste */
			PasteToConsole();
			return;
		}
		break;

	case 'c':
	case 'C':
		if (keydown[K_CTRL]) {
			/* Ctrl+C: copy selection if available, else abort the line */
			if (Con_CopySelectionToClipboard())
				return;
			Con_Printf ("%s\n", workline);
			workline[0] = ']';
			workline[1] = 0;
			key_linepos = 1;
			history_line= edit_line;
			return;
		}
		break;

	case 'a':
	case 'A':
		if (keydown[K_CTRL]) {		/* Ctrl+A: select all */
			Con_SelectAll();
			return;
		}
		break;
	}

	/* printable characters now arrive via Key_CharEvent / SDL_TextInputEvent */
}

//============================================================================

qboolean	chat_team = false;
static char	chat_buffer[32];
static int	chat_bufferlen = 0;

const char *Key_GetChatBuffer (void)
{
	return chat_buffer;
}

int Key_GetChatMsgLen (void)
{
	return chat_bufferlen;
}

void Key_EndChat (void)
{
	Key_SetDest (key_game);
	chat_bufferlen = 0;
	chat_buffer[0] = 0;
}

static void Key_Message (int key)
{
	if (key == K_ENTER)
	{
		if (chat_team)
			Cbuf_AddText ("say_team \"");
		else
			Cbuf_AddText ("say \"");
		Cbuf_AddText(chat_buffer);
		Cbuf_AddText("\"\n");

		Key_EndChat ();
		return;
	}

	if (key == K_ESCAPE)
	{
		Key_EndChat ();
		return;
	}

	if (key == K_BACKSPACE)
	{
		if (chat_bufferlen)
			chat_buffer[--chat_bufferlen] = 0;
		return;
	}

	/* printable characters now arrive via Key_CharEvent / SDL_TextInputEvent */
}

//============================================================================


/*
===================
Key_StringToKeynum

Returns a key number to be used to index keybindings[] by looking at
the given string.  Single ascii characters return themselves, while
the K_* names are matched up.
===================
*/
static int Key_StringToKeynum (const char *str)
{
	keyname_t	*kn;

	if (!str || !str[0])
		return -1;
	if (!str[1])
		return str[0];

	for (kn = keynames; kn->name; kn++)
	{
		if (!q_strcasecmp(str,kn->name))
			return kn->keynum;
	}
	return -1;
}

/*
===================
Key_KeynumToDisplayString  (uhexen2-asln)

Returns the brand-correct short label for gamepad keys (face buttons,
shoulders, triggers, sticks, back/start), based on the currently-open
controller's reported type.  Falls back to Key_KeynumToString for
non-gamepad keys.

ALT-layer keys (K_GP_*_ALT) get the same base label with a "*" suffix
to denote the modifier — the suffix is brand-agnostic.

Note: Switch's SOUTH face button (which we map to K_GP_A because that's
what SDL calls SDL_GAMEPAD_BUTTON_SOUTH) is physically labeled "B" on
the controller, so a Switch user binding "K_GP_A" sees "B" in the menu.
That matches the controller's own face print and is the convention
Ironwail uses.
===================
*/
const char *Key_KeynumToDisplayString (int keynum)
{
	static const char *labels[4][12] = {
		/* Order: A, B, X, Y, LSHOULDER, RSHOULDER, LTRIGGER, RTRIGGER,
		 *        LTHUMB, RTHUMB, BACK, START
		 * Indexed by gamepad_type_t */
		/* UNKNOWN  */ { "A","B","X","Y","LB","RB","LT","RT","LS","RS","Back","Start" },
		/* XBOX     */ { "A","B","X","Y","LB","RB","LT","RT","LS","RS","Back","Start" },
		/* PS       */ { "Cross","Circle","Square","Triangle","L1","R1","L2","R2","L3","R3","Share","Options" },
		/* SWITCH   */ { "B","A","Y","X","L","R","ZL","ZR","LS","RS","-","+" }
	};
	static char altbuf[24];
	gamepad_type_t gt;
	int base;
	int is_alt = 0;

	if (keynum >= K_GP_A && keynum <= K_GP_START)
		base = keynum - K_GP_A;
	else if (keynum >= K_GP_A_ALT && keynum <= K_GP_START_ALT)
	{
		base = keynum - K_GP_A_ALT;
		is_alt = 1;
	}
	else
		return Key_KeynumToString(keynum);

	gt = IN_GetGamepadType();
	if ((int)gt < 0 || (int)gt > 3)
		gt = GAMEPAD_TYPE_UNKNOWN;

	if (!is_alt)
		return labels[gt][base];

	q_snprintf(altbuf, sizeof(altbuf), "%s*", labels[gt][base]);
	return altbuf;
}

/*
===================
Key_KeynumToString

Returns a string (either a single ascii char, or a K_* name) for the
given keynum.
FIXME: handle quote special (general escape sequence?)
===================
*/
const char *Key_KeynumToString (int keynum)
{
	static	char	tinystr[2];
	keyname_t	*kn;

	if (keynum == -1)
		return "<KEY NOT FOUND>";
	if (keynum > 32 && keynum < 127)
	{	// printable ascii
		tinystr[0] = keynum;
		tinystr[1] = 0;
		return tinystr;
	}

	for (kn = keynames; kn->name; kn++)
	{
		if (keynum == kn->keynum)
			return kn->name;
	}

	return "<UNKNOWN KEYNUM>";
}


/*
===================
Key_IsToggleConsole

True if this key's binding is the console toggle.  The console has to treat
that key as a command rather than as text no matter which character it happens
to produce on the user's layout -- see Key_UpdateToggleConsole.
===================
*/
static qboolean Key_IsToggleConsole (int keynum)
{
	if (keynum < 0 || keynum >= MAX_KEYS)
		return false;
	return keybindings[keynum] && !strcmp(keybindings[keynum], "toggleconsole");
}

/*
===================
Key_UpdateToggleConsole

Re-derive consolekeys[]/menubound[] for one key from its current binding.

The console toggle has to escape two filters to work as a toggle.  Key_Event
only dispatches a binding while the console is up when !consolekeys[key]
(otherwise the key is console text), and only dispatches while a menu is up
when menubound[key].  Both used to be hardcoded for '`' and '~' alone, so any
other key bound to "toggleconsole" -- the console key on a great many non-US
layouts -- would open the console and then be typed into the input line instead
of closing it again.  uhexen2-slhi, and the same defect as uhexen2-7nf, which
was fixed for the two characters rather than for the binding.
===================
*/
static void Key_UpdateToggleConsole (int keynum)
{
	qboolean	toggle;

	if (keynum < 0 || keynum >= MAX_KEYS)
		return;

	toggle = Key_IsToggleConsole (keynum);
	consolekeys[keynum] = toggle ? false : consolekeys_default[keynum];
	menubound[keynum]   = toggle ? true  : menubound_default[keynum];
}

/*
===================
Key_SetBinding
===================
*/
void Key_SetBinding (int keynum, const char *binding)
{
	if (keynum == -1)
		return;
	if (keyreserved[keynum])
		return;

// free old bindings
	if (keybindings[keynum])
	{
		Z_Free (keybindings[keynum]);
		keybindings[keynum] = NULL;
	}

// allocate memory for new binding
	if (binding)
		keybindings[keynum] = Z_Strdup(binding);

// binding "toggleconsole" onto a key (or off it) changes how the console and
// the menu have to filter that key.  uhexen2-slhi
	Key_UpdateToggleConsole (keynum);

// Host_WriteConfiguration emits bindings alongside the archived cvars, so a
// rebind makes config.cfg stale just as a cvar change does.  uhexen2-ghv0
	Cvar_MarkConfigDirty ();
}

/*
===================
Key_Unbind_f
===================
*/
static void Key_Unbind_f (void)
{
	int	b;

	if (Cmd_Argc() != 2)
	{
		Con_Printf ("unbind <key> : remove commands from a key\n");
		return;
	}

	b = Key_StringToKeynum (Cmd_Argv(1));
	if (b == -1)
	{
		Con_Printf ("\"%s\" isn't a valid key\n", Cmd_Argv(1));
		return;
	}

	Key_SetBinding (b, NULL);
}

static void Key_Unbindall_f (void)
{
	int	i;

	for (i = 0; i < MAX_KEYS; i++)
		Key_SetBinding(i, NULL);
}

/*
===================
Key_Bindlist_f

Ironwail's bindlist: every bound key and its command, then the count.  The
gamepad ALT layer is part of keybindings[] (K_GP_A_ALT and up), so it is
listed with the rest; double-tap bindings (bind2) follow, marked as such.
===================
*/
static void Key_Bindlist_f (void)
{
	int	i, count = 0, doubles = 0;

	for (i = 0; i < MAX_KEYS; i++)
	{
		if (keybindings[i] && *keybindings[i])
		{
			Con_SafePrintf ("   %s \"%s\"\n", Key_KeynumToString(i), keybindings[i]);
			count++;
		}
	}
	for (i = 0; i < MAX_KEYS; i++)
	{
		if (doublebindings[i] && *doublebindings[i])
		{
			Con_SafePrintf ("   %s \"%s\" (double-tap)\n", Key_KeynumToString(i), doublebindings[i]);
			doubles++;
		}
	}
	if (doubles)
		Con_SafePrintf ("%i bindings, %i double-tap\n", count, doubles);
	else
		Con_SafePrintf ("%i bindings\n", count);
}


/*
===================
Key_Bind_f
===================
*/
static void Key_Bind_f (void)
{
	int	i, c, b;
	char	cmd[1024];

	c = Cmd_Argc();

	if (c != 2 && c != 3)
	{
		Con_Printf ("bind <key> [command] : attach a command to a key\n");
		return;
	}
	b = Key_StringToKeynum (Cmd_Argv(1));
	if (b == -1)
	{
		Con_Printf ("\"%s\" isn't a valid key\n", Cmd_Argv(1));
		return;
	}

	if (c == 2)
	{
		if (keybindings[b])
			Con_Printf ("\"%s\" = \"%s\"\n", Cmd_Argv(1), keybindings[b] );
		else
			Con_Printf ("\"%s\" is not bound\n", Cmd_Argv(1) );
		return;
	}

// copy the rest of the command line
	cmd[0] = 0;
	for (i = 2; i < c; i++)
	{
		q_strlcat (cmd, Cmd_Argv(i), sizeof(cmd));
		if (i != (c-1))
			q_strlcat (cmd, " ", sizeof(cmd));
	}

	Key_SetBinding (b, cmd);
}

/*
===================
Key_Unbind2_f

Remove double-tap command from a key
===================
*/
static void Key_Unbind2_f (void)
{
	int	b;

	if (Cmd_Argc() != 2)
	{
		Con_Printf ("unbind2 <key> : remove double-tap command from a key\n");
		return;
	}

	b = Key_StringToKeynum (Cmd_Argv(1));
	if (b == -1)
	{
		Con_Printf ("\"%s\" isn't a valid key\n", Cmd_Argv(1));
		return;
	}

	if (doublebindings[b])
	{
		Z_Free (doublebindings[b]);
		doublebindings[b] = NULL;
	}
}

/*
===================
Key_Bind2_f

Set double-tap command for a key
===================
*/
static void Key_Bind2_f (void)
{
	int	i, c, b;
	char	cmd[1024];

	c = Cmd_Argc();

	if (c != 2 && c != 3)
	{
		Con_Printf ("bind2 <key> [command] : attach a double-tap command to a key\n");
		return;
	}
	b = Key_StringToKeynum (Cmd_Argv(1));
	if (b == -1)
	{
		Con_Printf ("\"%s\" isn't a valid key\n", Cmd_Argv(1));
		return;
	}

	if (c == 2)
	{
		if (doublebindings[b])
			Con_Printf ("\"%s\" double-tap = \"%s\"\n", Cmd_Argv(1), doublebindings[b] );
		else
			Con_Printf ("\"%s\" double-tap is not bound\n", Cmd_Argv(1) );
		return;
	}

// copy the rest of the command line
	cmd[0] = 0;
	for (i = 2; i < c; i++)
	{
		q_strlcat (cmd, Cmd_Argv(i), sizeof(cmd));
		if (i != (c-1))
			q_strlcat (cmd, " ", sizeof(cmd));
	}

// free old binding
	if (doublebindings[b])
	{
		Z_Free (doublebindings[b]);
		doublebindings[b] = NULL;
	}

// allocate memory for new binding
	if (cmd[0])
		doublebindings[b] = Z_Strdup(cmd);
}

/*
============
Key_WriteBindings

Key_IsGamepadAltModifier / Key_GetGamepadAltModifierState
============
*/
/*
===================
Key_IsDown

Live state of one key, for callers that need to know a key is HELD rather than
that it was pressed.  keydown[] stays static here; demo speed control is the
one consumer so far and it queries per frame precisely so it never has to track
transitions itself (cl_demo.c, CL_UpdateDemoSpeed).  uhexen2-ofl9.
===================
*/
qboolean Key_IsDown (int keynum)
{
	if ((unsigned int) keynum >= MAX_KEYS)
		return false;
	return keydown[keynum];
}

qboolean Key_IsGamepadAltModifier (int keynum)
{
	return keybindings[keynum] && !strcmp(keybindings[keynum], "+altmodifier");
}

qboolean Key_GetGamepadAltModifierState (void)
{
	int k;
	for (k = 0; k < MAX_KEYS; k++)
		if (keydown[k] && Key_IsGamepadAltModifier(k))
			return true;
	return false;
}

/*
============
Writes lines containing "bind key value" and "bind2 key value"
============
*/
void Key_WriteBindings (FILE *f)
{
	int	i;

	// unbindall before loading stored bindings:
	if (cfg_unbindall.integer)
		fprintf (f, "unbindall\n");
	for (i = 0; i < MAX_KEYS; i++)
	{
		if (keybindings[i] && *keybindings[i])
			fprintf (f, "bind \"%s\" \"%s\"\n", Key_KeynumToString(i), keybindings[i]);
	}
	for (i = 0; i < MAX_KEYS; i++)
	{
		if (doublebindings[i] && *doublebindings[i])
			fprintf (f, "bind2 \"%s\" \"%s\"\n", Key_KeynumToString(i), doublebindings[i]);
	}
}


/* A menu reset clears both layers. Plain unbindall remains the normal
 * layer only, as expected by existing configs and mod scripts. */
void Key_ResetBindings (void)
{
	int i;

	for (i = 0; i < MAX_KEYS; i++)
	{
		if (keybindings[i])
			Key_SetBinding (i, NULL);
		if (doublebindings[i])
		{
			Z_Free (doublebindings[i]);
			doublebindings[i] = NULL;
		}
	}

// default gamepad bindings
	Key_SetBinding (K_GP_RTRIGGER, "+attack");
	Key_SetBinding (K_GP_LTRIGGER, "+jump");
	Key_SetBinding (K_GP_RSHOULDER, "impulse 10");	/* next weapon */
	Key_SetBinding (K_GP_LSHOULDER, "impulse 12");	/* prev weapon */
	Key_SetBinding (K_GP_A, "+jump");
	Key_SetBinding (K_GP_B, "+crouch");
	Key_SetBinding (K_GP_X, "impulse 23");		/* use artifact */
	Key_SetBinding (K_GP_Y, "+jump");
	Key_SetBinding (K_GP_LTHUMB, "impulse 13");	/* lift object */
	Key_SetBinding (K_GP_RTHUMB, "+altmodifier");	/* hold for second layer */
	Key_SetBinding (K_GP_START, "togglemenu");
	Key_SetBinding (K_GP_BACK, "toggleconsole");
	Key_SetBinding (K_GP_DPAD_LEFT, "invleft");	/* prev inventory item */
	Key_SetBinding (K_GP_DPAD_RIGHT, "invright");	/* next inventory item */

// default keyboard bindings — inventory cycle on classic Doom/Heretic/Hexen keys
	Key_SetBinding ('[', "invleft");
	Key_SetBinding (']', "invright");
}

/*
===================
Key_Init
===================
*/
void Key_Init (void)
{
	int	i;

	for (i = 0; i < 32; i++)
	{
		key_lines[i][0] = ']';
		key_lines[i][1] = 0;
	}
	key_linepos = 1;

	memset (consolekeys, 0, sizeof(consolekeys));
	memset (menubound, 0, sizeof(menubound));
	memset (keyreserved, 0, sizeof(keyreserved));

// init ascii characters in console mode
	for (i = 32; i < 128; i++)
		consolekeys[i] = true;
	consolekeys[K_ENTER] = true;
	consolekeys[K_TAB] = true;
	consolekeys[K_LEFTARROW] = true;
	consolekeys[K_RIGHTARROW] = true;
	consolekeys[K_UPARROW] = true;
	consolekeys[K_DOWNARROW] = true;
	consolekeys[K_BACKSPACE] = true;
	consolekeys[K_DEL] = true;
	consolekeys[K_INS] = true;
	consolekeys[K_HOME] = true;
	consolekeys[K_END] = true;
	consolekeys[K_PGUP] = true;
	consolekeys[K_PGDN] = true;
	consolekeys[K_SHIFT] = true;
	consolekeys[K_MWHEELUP] = true;
	consolekeys[K_MWHEELDOWN] = true;

	for (i = 0; i < MAX_KEYS; i++)
		keyshift[i] = i;
	for (i = 'a'; i <= 'z'; i++)
		keyshift[i] = i - 'a' + 'A';
	keyshift['1'] = '!';
	keyshift['2'] = '@';
	keyshift['3'] = '#';
	keyshift['4'] = '$';
	keyshift['5'] = '%';
	keyshift['6'] = '^';
	keyshift['7'] = '&';
	keyshift['8'] = '*';
	keyshift['9'] = '(';
	keyshift['0'] = ')';
	keyshift['-'] = '_';
	keyshift['='] = '+';
	keyshift[','] = '<';
	keyshift['.'] = '>';
	keyshift['/'] = '?';
	keyshift[';'] = ':';
	keyshift['\''] = '"';
	keyshift['['] = '{';
	keyshift[']'] = '}';
	keyshift['`'] = '~';
	keyshift['\\'] = '|';

	menubound[K_ESCAPE] = true;
	for (i = 0; i < 12; i++)
		menubound[K_F1+i] = true;

/* Snapshot the layout-independent defaults before any binding exists, then
 * re-derive every key.  From here on the "is this the console toggle" entries
 * in consolekeys[]/menubound[] follow the binding table, so '`' and '~' get
 * theirs from the Key_SetBinding calls just below exactly like a user's own
 * rebind would.  uhexen2-slhi */
	memcpy (consolekeys_default, consolekeys, sizeof(consolekeys_default));
	memcpy (menubound_default, menubound, sizeof(menubound_default));
	for (i = 0; i < MAX_KEYS; i++)
		Key_UpdateToggleConsole (i);

	memset (key_repeats, 0, sizeof(key_repeats));

// bind our reserved keys
	Key_SetBinding ('`', "toggleconsole");
	Key_SetBinding ('~', "toggleconsole");
	Key_SetBinding (K_PAUSE, "pause");
	keyreserved['`'] = true;
	keyreserved['~'] = true;
	keyreserved[K_KP_NUMLOCK] = true;
	keyreserved[K_PAUSE] = true;

	Key_ResetBindings ();

// register our functions
	Cmd_AddCommand ("bind",Key_Bind_f);
	Cmd_AddCommand ("unbind",Key_Unbind_f);
	Cmd_AddCommand ("unbindall",Key_Unbindall_f);
	Cmd_AddCommand ("bindlist",Key_Bindlist_f);
	Cmd_AddCommand ("bind2",Key_Bind2_f);
	Cmd_AddCommand ("unbind2",Key_Unbind2_f);

// register double-tap cvar
	Cvar_RegisterVariable (&key_doubletap_time);
}

/*
===================
Key_Event

Called by the system between frames for both key up and key down events
Should NOT be called during an interrupt!
===================
*/
void Key_Event (int key, qboolean down)
{
	char	*kb;
	char	cmd[1024];

	keydown[key] = down;

	/* Gamepad alt-modifier: remap to _ALT variant when held.
	 * Fallback to base binding if ALT slot is unbound. */
	if (joy_altmodifier_pressed && key >= K_GP_A && key <= K_GP_START)
	{
		if (!Key_IsGamepadAltModifier(key))
		{
			int altkey = key + K_GP_ALT_OFFSET;
			if (keybindings[altkey] != NULL || keybindings[key] == NULL)
				key = altkey;
		}
	}

	if (!down)
		key_repeats[key] = 0;

	key_lastpress = key;
	key_count++;
	if (key_count <= 0)
		return;		// just catching keys for Con_NotifyBox

// update auto-repeat status
	if (down)
	{
		/* Pause key doesn't generate a scancode when released,
		 * never increment its auto-repeat status.
		 */
		if (key != K_PAUSE && key != K_KP_NUMLOCK)
			key_repeats[key]++;
#if 0
		if (key != K_BACKSPACE && key != K_PGUP && key != K_PGDN &&
					key_repeats[key] > 1)
			return;	// ignore most autorepeats
#endif
		if (key_repeats[key] > 1)
		{
			if (key_dest == key_game && !con_forcedup)
				return;	// ignore autorepeats in game mode
		}
		else if (key >= 200 && !keybindings[key] && cl_showunbound.integer)
			Con_Printf ("%s is unbound, hit F4 to set.\n", Key_KeynumToString(key));
	}

	if (key == K_SHIFT)
		shift_down = down;

// handle escape specialy, so the user can never unbind it
	if (key == K_ESCAPE)
	{
		if (!down)
			return;
		switch (key_dest)
		{
		case key_message:
			Key_Message (key);
			break;
		case key_menu:
			M_Keydown (key, key_repeats[key] > 1);
			break;
		case key_menubind:
			M_Keybind (key);
			break;
		case key_game:
		case key_console:
			/* Esc over a loading plaque drops it, as the console key does,
			 * or the menu opens invisible under it until signon ends.  Here
			 * and not in M_ToggleMenu_f: CL_StopPlayback calls that mid-load.
			 * GitHub #571. */
			if (key_dest == key_game && scr_disabled_for_loading)
				SCR_EndLoadingPlaque ();
			M_ToggleMenu_f ();
			break;
		default:
			Sys_Error ("Bad key_dest");
		}
		return;
	}

// key up events only generate commands if the game key binding is
// a button command (leading + sign).  These will occur even in console mode,
// to keep the character from continuing an action started before a console
// switch.  Button commands include the kenum as a parameter, so multiple
// downs can be matched with ups
	if (!down)
	{
		kb = keybindings[key];
		if (kb && kb[0] == '+')
		{
			sprintf (cmd, "-%s %i\n", kb+1, key);
			Cbuf_AddText (cmd);
		}
		if (keyshift[key] != key)
		{
			kb = keybindings[keyshift[key]];
			if (kb && kb[0] == '+')
			{
				sprintf (cmd, "-%s %i\n", kb+1, key);
				Cbuf_AddText (cmd);
			}
		}
		// Release active double-tap +commands
		if (key_doubletap_active[key])
		{
			kb = doublebindings[key];
			if (kb && kb[0] == '+')
			{
				sprintf (cmd, "-%s %i\n", kb+1, key);
				Cbuf_AddText (cmd);
			}
			key_doubletap_active[key] = false;
		}
		return;
	}

// Demo playback controls (uhexen2-ofl9), Ironwail's block in the same slot --
// ABOVE the menu toggle below, which would otherwise swallow all of them: the
// arrows and space are consolekeys, so during playback they open the main menu.
	if (cls.demoplayback && key_dest == key_game)
	{
		switch (key)
		{
		case K_SPACE:
			/* Fresh press only, never an autorepeat -- a held down-arrow
			 * would otherwise walk the speed ladder all the way to
			 * paused.  The early return above already drops autorepeats
			 * for key_dest == key_game, but not while con_forcedup, so
			 * the test is here rather than assumed. */
			if (down && key_repeats[key] <= 1)
				cls.demopaused = !cls.demopaused;
			return;

		case K_UPARROW:
			/* Double the speed, or resume from pause without also
			 * doubling -- so up after a pause plays at the speed you
			 * paused at, which is what the down-arrow ladder below
			 * expects to be able to walk back up. */
			if (down && key_repeats[key] <= 1)
			{
				if (!cls.demopaused)
					cls.basedemospeed = CLAMP (0.25f, cls.basedemospeed * 2.0f, 8.0f);
				cls.demopaused = false;
			}
			return;

		case K_DOWNARROW:
			/* Halve, and pause when the ladder bottoms out, so repeated
			 * presses walk 1x -> 1/2 -> 1/4 -> stopped. */
			if (down && key_repeats[key] <= 1)
			{
				cls.basedemospeed *= 0.5f;
				if (cls.basedemospeed < 0.25f)
				{
					cls.basedemospeed = 0.25f;
					cls.demopaused = true;
				}
			}
			return;

		case K_LEFTARROW:
		case K_RIGHTARROW:
		case K_SHIFT:
		case K_CTRL:
			/* Held modifiers, read per frame by CL_UpdateDemoSpeed
			 * rather than acted on here.  Swallowed so they do not open
			 * the menu, and so that phase B's rewind (uhexen2-i9y6) is
			 * a change to that function alone and not to this one. */
			return;

		default:
			break;
		}
	}

// during demo playback, most keys bring up the main menu
	if (cls.demoplayback && down && consolekeys[key] && key_dest == key_game)
	{
		M_ToggleMenu_f ();
		return;
	}

// Input that stays with the demo re-arms the playback bar's timeout, which is
// what scr_demobar_timeout measures "no interaction" from.  This sits BELOW the
// menu toggle above on purpose, and requires key_dest == key_game: during
// playback most keys open the main menu, so counting the key that opens it --
// or the navigation that follows, which arrives with key_dest == key_menu --
// pops the bar up underneath the menu and re-arms it on every keystroke, which
// reads as blinking (uhexen2-tkn5).  What is left is the non-consolekey input
// that the demo itself keeps, mouse buttons chiefly.  Key-up events returned
// above, so reaching here means a keydown.
	if (cls.demoplayback && key_dest == key_game)
		cls.demoactivity = realtime;

	if (cl.intermission == 12 && down)
	{
		//Launch the new mission (on a custom map if so specificied in the command line)
		int i = COM_CheckParm("-startnew");
		if (i && i < com_argc - 1)
		{
			Cbuf_AddText("map ");
			Cbuf_AddText(com_argv[i + 1]);
			Cbuf_AddText("\n");
		}
		else
		{
			/* mods can set "startmap" in autoexec.cfg */
			if (startmap.string[0])
				Cbuf_AddText(va("map %s\n", startmap.string));
			else
				Cbuf_AddText("map keep1\n");
		}
	}

// if not a consolekey, send to the interpreter no matter what mode is
	if (((key_dest & key_menu) && menubound[key]) ||
	    (key_dest == key_console && !consolekeys[key]) ||
	    (key_dest == key_game && (!con_forcedup || !consolekeys[key])))
	{
		// Double-tap detection (only on first press, not autorepeat)
		if (down && key_repeats[key] == 1 && doublebindings[key] && key_doubletap_time.value > 0)
		{
			double now = realtime;
			if ((now - key_lastdown[key]) <= key_doubletap_time.value)
			{
				// Execute double-tap binding
				const char *dkb = doublebindings[key];
				if (dkb[0] == '+')
				{
					sprintf (cmd, "%s %i\n", dkb, key);
					Cbuf_AddText (cmd);
					key_doubletap_active[key] = true;
				}
				else
				{
					Cbuf_AddText (dkb);
					Cbuf_AddText ("\n");
				}
				key_lastdown[key] = 0;	// reset to avoid triple-tap
				return;
			}
		}

		// Update last-down time on first press
		if (down && key_repeats[key] == 1)
			key_lastdown[key] = realtime;

		kb = keybindings[key];
		if (kb)
		{
			if (kb[0] == '+')
			{	// button commands add keynum as a parm
				sprintf (cmd, "%s %i\n", kb, key);
				Cbuf_AddText (cmd);
			}
			else
			{
				Cbuf_AddText (kb);
				Cbuf_AddText ("\n");
			}
		}
		return;
	}

	if (!down)
		return;		// other systems only care about key down events

	if (shift_down)
		key = keyshift[key];

	switch (key_dest)
	{
	case key_message:
		Key_Message (key);
		break;
	case key_menu:
		M_Keydown (key, key_repeats[key] > 1);
		break;
	case key_menubind:
		M_Keybind (key);
		break;
	case key_game:
	case key_console:
		Key_Console (key);
		break;
	default:
		Sys_Error ("Bad key_dest");
	}
}

/*
===================
Key_CharEvent

Called from SDL_EVENT_TEXT_INPUT handler.  Feeds printable characters
into the console or chat input buffer, replacing the old keyshift[]
path for text entry.  Only processes ASCII (the engine font only
supports code page 437 / ASCII printable range).
===================
*/
void Key_CharEvent (const char *text)
{
	int		i;
	char		*workline;
	size_t		len;
	qboolean	to_console;

	if (!text)
		return;

	/* key_game with con_forcedup is the forced-up console: no world to draw,
	 * console at full height, key_dest never updated because nothing on the
	 * way in had reason to.  Typing has to land there too.  uhexen2-lx4m */
	to_console = (key_dest == key_console || (key_dest == key_game && con_forcedup));

	for (i = 0; text[i]; i++)
	{
		int ch = (unsigned char)text[i];

		/* skip non-ASCII and control characters */
		if (ch < 32 || ch > 127)
			continue;

		/* Don't insert the console toggle key as text input.  Keyed off
		 * the binding rather than off '`'/'~' so a layout whose console
		 * key produces some other character still closes the console
		 * instead of typing into it.  uhexen2-slhi */
		if (to_console && Key_IsToggleConsole (ch))
			continue;

		if (to_console)
		{
			workline = key_lines[edit_line];
			if (key_linepos < MAXCMDLINE - 1)
			{
				qboolean endpos = !workline[key_linepos];
				if (key_insert && !endpos)
				{
					workline[MAXCMDLINE - 2] = 0;
					workline += key_linepos;
					len = strlen(workline);
					if (len > 0)
						memmove(workline + 1, workline, len);
					workline[len + 1] = 0;
					*workline = ch;
				}
				else
				{
					workline += key_linepos;
					*workline = ch;
					if (endpos)
						workline[1] = 0;
				}
				key_linepos++;
			}
		}
		else if (key_dest == key_message)
		{
			if (chat_bufferlen < (int)sizeof(chat_buffer) - 1)
			{
				chat_buffer[chat_bufferlen++] = ch;
				chat_buffer[chat_bufferlen] = 0;
			}
		}
	}
}

/*
===================
Key_ConsoleTakesText

True when a typed character belongs to the console or the chat line.

The forced-up console counts, and that is the whole point of this helper.
con_forcedup is set by the renderer whenever there is no world to draw
(gl_screen.c SCR_SetUpToDrawConsole), and in that state key_dest is normally
still key_game -- nothing on the way in has any reason to change it.  Key_Event
already routes consolekeys there on exactly that condition, so text entry has
to follow the same rule or the console accepts Enter, Backspace and the arrow
keys but silently drops every letter.  uhexen2-lx4m.
===================
*/
static qboolean Key_ConsoleTakesText (void)
{
	return (key_dest == key_console || key_dest == key_message ||
		(key_dest == key_game && con_forcedup));
}

/*
===================
Key_SetTextInputMode

Enable or disable SDL text input events.  Called when key_dest
changes to/from console or message mode.

SDL3 does not start text input for us the way SDL2 did: without an explicit
SDL_StartTextInput there are no SDL_EVENT_TEXT_INPUT events at all, and since
Key_CharEvent is the only path printable characters have, that reads to the
player as a dead keyboard.

Guarded on the current state because Key_UpdateTextInputMode runs once a frame:
SDL_RaiseWindow on every frame would fight the window manager for focus.  The
guard is keyed on the window as well as the flag -- a vid_restart destroys the
window and builds a new one whose text input starts off again, so a cached
"already on" from the old window would leave the new one mute.
===================
*/
void Key_SetTextInputMode (qboolean on)
{
	static qboolean		text_input_on = false;
	static SDL_Window	*text_input_window = NULL;
	SDL_Window *w = VID_GetWindow();

	if (!w)
	{
		text_input_window = NULL;
		return;
	}
	if (on == text_input_on && w == text_input_window)
		return;
	text_input_on = on;
	text_input_window = w;

	if (on)
	{
		/* Ensure window has input focus and is capable of receiving text input */
		SDL_RaiseWindow(w);
		SDL_StartTextInput(w);
	}
	else
	{
		SDL_StopTextInput(w);
	}
}

/*
===================
Key_UpdateTextInputMode

Re-sync SDL text input with what is actually on screen.

Key_SetDest alone is not enough.  con_forcedup is owned by the renderer and
changes without anyone touching key_dest -- a Host_Error mid-load is the case
that gets reported, because it longjmps out with key_dest still at key_game and
leaves a full-height console holding the error message.  Called from
SCR_SetUpToDrawConsole, right where con_forcedup is decided, so the two can
never disagree for longer than the frame that changed it.
===================
*/
void Key_UpdateTextInputMode (void)
{
	Key_SetTextInputMode (Key_ConsoleTakesText());
}

/*
===================
Key_ClearStates
===================
*/
void Key_ClearStates (void)
{
	int	i;

	for (i = 0; i < MAX_KEYS; i++)
	{
		if (keydown[i])
			Key_Event (i, false);
	}
}

qboolean Key_IsGameKey (void)
{
	return ((key_dest == key_game && !con_forcedup) || (key_dest == key_menubind));
}

keydest_t Key_GetDest (void)
{
	return key_dest;
}

void Key_SetDest (keydest_t dest)
{
	keydest_t	old = key_dest;

	key_dest = dest;

	/* A menu opening or closing decides who holds the pointer (#91). */
	if ((old ^ dest) & key_menu)
		IN_MenuPointerFollowDest ();

	/* enable SDL text input for console and chat, disable otherwise */
	Key_UpdateTextInputMode ();

	if ((key_gamekey = Key_IsGameKey()) != prev_gamekey)
	{
		prev_gamekey = key_gamekey;
		Key_ClearStates();
	}
}

