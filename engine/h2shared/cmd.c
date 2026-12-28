/*
 * cmd.c - Quake script command processing module
 * Copyright (C) 1996-1997  Id Software, Inc.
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

#include "quakedef.h"
int FS_SharedConfigPath (const char *name, int for_write, char *buf, size_t size);

#define	MAX_ALIAS_NAME	32
#define	MAX_ARGS	80

static sizebuf_t	cmd_text;

cmd_source_t	cmd_source;

typedef struct cmdalias_s
{
	struct cmdalias_s	*next;
	char	name[MAX_ALIAS_NAME];
	char	*value;
} cmdalias_t;

typedef struct cmd_function_s
{
	struct cmd_function_s	*next;
	const char		*name;
	xcommand_t		function;
} cmd_function_t;

static cmdalias_t	*cmd_alias = NULL;
static cmd_function_t	*cmd_functions = NULL;

static	int			cmd_argc;
static	char		*cmd_argv[MAX_ARGS];
static	char		cmd_null_string[] = "";
static	const char	*cmd_args = NULL;

static qboolean	cmd_wait;


//=============================================================================

/*
============
Cmd_Wait_f

Causes execution of the remainder of the command buffer to be delayed until
next frame.  This allows commands like:
bind g "impulse 5 ; +attack ; wait ; -attack ; impulse 2"
============
*/
static void Cmd_Wait_f (void)
{
	cmd_wait = true;
}

/*
=============================================================================

						COMMAND BUFFER

=============================================================================
*/

/*
============
Cbuf_Init
============
*/
void Cbuf_Init (void)
{
	/* exec inserts the entire config ahead of pending commands. Allow for
	 * archived switches from multiple mods as well as bindings and cvars. */
	SZ_Init (&cmd_text, NULL, 64 * 1024);
}


/*
============
Cbuf_Clear

Empties the command buffer, discarding all pending commands.
============
*/
void Cbuf_Clear (void)
{
	SZ_Clear (&cmd_text);
}


/*
============
Cbuf_AddText

Adds command text at the end of the buffer
============
*/
void Cbuf_AddText (const char *text)
{
	int		l;

	l = strlen (text);

	if (cmd_text.cursize + l >= cmd_text.maxsize)
	{
		Con_Printf ("%s: overflow\n", __thisfunc__);
		return;
	}
	SZ_Write (&cmd_text, text, l);
}


/*
============
Cbuf_InsertText

Adds command text immediately after the current command
Adds a \n to the text
FIXME: actually change the command buffer to do less copying
============
*/
void Cbuf_InsertText (const char *text)
{
	char	*temp;
	int		templen;

// copy off any commands still remaining in the exec buffer
	templen = cmd_text.cursize;
	if (templen)
	{
		temp = (char *) Z_Malloc (templen, Z_MAINZONE);
		memcpy (temp, cmd_text.data, templen);
		SZ_Clear (&cmd_text);
	}
	else
		temp = NULL;	// shut up compiler

// add the entire text of the file
	Cbuf_AddText (text);
	SZ_Write (&cmd_text, "\n", 1);
// add the copied off data
	if (templen)
	{
		SZ_Write (&cmd_text, temp, templen);
		Z_Free (temp);
	}
}

/*
============
Cbuf_Execute
============
*/
void Cbuf_Execute (void)
{
	int		i;
	char	*text;
	char	line[CMD_LINE_SIZE];
	int		quotes;

	while (cmd_text.cursize)
	{
// find a \n or ; line break
		text = (char *)cmd_text.data;

		quotes = 0;
		for (i = 0; i < cmd_text.cursize; i++)
		{
			if (text[i] == '"')
				quotes++;
			if ( !(quotes&1) &&  text[i] == ';')
				break;	// don't break if inside a quoted string
			if (text[i] == '\n')
				break;
		}

		if (i > (int)sizeof(line) - 1)
		{
			memcpy (line, text, sizeof(line) - 1);
			line[sizeof(line) - 1] = 0;
		}
		else
		{
			memcpy (line, text, i);
			line[i] = 0;
		}

// delete the text from the command buffer and move remaining commands down
// this is necessary because commands (exec, alias) can insert data at the
// beginning of the text buffer

		if (i == cmd_text.cursize)
			cmd_text.cursize = 0;
		else
		{
			i++;
			cmd_text.cursize -= i;
			memmove (text, text + i, cmd_text.cursize);
		}

// execute the command line
		Cmd_ExecuteString (line, src_command);

		if (cmd_wait)
		{	// skip out while text still remains in buffer, leaving it
			// for next frame
			cmd_wait = false;
			break;
		}
	}
}

/*
==============================================================================

						SCRIPT COMMANDS

==============================================================================
*/

/*
===============
Cmd_StuffCmds_f

Adds command line parameters as script statements
Commands lead with a + and continue until a switch or another command.
quake +prog jctest.qp +cmd amlev1
quake -nosound +cmd amlev1
===============
*/
void Cmd_StuffCmds_f (void)
{
	static qboolean	done = false;
	int		i;
	int		s;
	char		*text;

	if (done)
		return;
	done = true;

	s = 0;
	for (i = 1; i < com_argc; i++)
	{
		if (!com_argv[i])
			continue;		// NEXTSTEP nulls out -NXHost
		s += strlen (com_argv[i]) + 1;
	}
	if (!s)
		return;

	text = (char *) Z_Malloc (s+1, Z_MAINZONE);
	text[0] = '\0';

	for (i = 1; i < com_argc; i++)
	{
		if (!com_argv[i])
			continue;		// NEXTSTEP nulls out -NXHost
		if (com_argv[i][0] != '+')
			continue;
		// found a command
		if (text[0] != '\0')
			strcat (text, " ");	// separate it from previous one
		strcat (text, &com_argv[i][1]);
		if (i == com_argc - 1)
		{
			strcat (text, "\n");	// finished all args
			break;
		}
		// add the arguments of the command
		++i;
		for ( ; i < com_argc; i++)
		{
			const char *arg = com_argv[i];
			/* Negative numbers (e.g. +midi_volume -1) are arguments. */
			if (arg[0] == '+' || (arg[0] == '-' &&
			    !(arg[1] >= '0' && arg[1] <= '9') &&
			    !(arg[1] == '.' && arg[2] >= '0' && arg[2] <= '9')))
			{
			// found a new command or a new command-line switch
				strcat (text, "\n");
				--i;
				break;
			}
			strcat (text, " ");
			strcat (text, com_argv[i]);
			if (i == com_argc - 1)
				strcat (text, "\n");	// finished all args
		}
	}

	if (text[0] != '\0')
		Cbuf_InsertText (text);

	Z_Free (text);
}


/*
 * Engine-side defaults, applied around default.cfg.
 *
 * The default.cfg players actually execute lives inside Raven's retail
 * pak0.pak.  The copies under gamecode/res/<game>/ are only source-of-truth
 * for rebuilding a game data pak, and no release artifact ships them, so a
 * default the engine has superseded stays superseded only in the repo unless
 * it is re-applied from here.
 *
 * Seed a mod's controls before its script; override Raven's after it.
 * config.cfg and autoexec.cfg follow, including on a gamedir change.
 *
 * Keep this minimal -- only defaults the engine has genuinely replaced.  Set
 * cfg_enginedefaults 0 for the unmodified retail defaults on the later
 * default.cfg runs (reset to defaults, gamedir change).  It cannot reach the
 * startup one: hexen.rc runs "exec default.cfg" before config.cfg,
 * autoexec.cfg and stuffcmds (where "+" commands land), and
 * CFG_ReadCvarOverrides does not pre-read this cvar.
 */
static cvar_t	cfg_enginedefaults = {"cfg_enginedefaults", "1", CVAR_NONE};

static const char cmd_engine_defaults[] =
/* Raven's default.cfg fakes a zoom with a zoom_in/zoom_out alias pair that
 * steps the fov cvar with "wait" between each step: frame-rate dependent,
 * clobbers the user's fov and sensitivity, and fights SCR_UpdateZoom.  Point
 * the aliases at the engine zoom instead of unbinding them, so every key any
 * config bound to them keeps working -- F11 and MOUSE2 in h2/portals, F11 and
 * ' in hw, PGUP/PGDN in siege -- including keys in a stale user config.cfg. */
	"alias zoom_in \"togglezoom\"\n"
	"alias zoom_out \"togglezoom\"\n"
;

#if !defined(SERVERONLY) && !defined(_NO_SOUND)
/* Music Type "ALL CODECS", over Raven's "bgmtype cd".  CD ONLY plays a real
 * disc only on Linux (cd_linux.c); the Windows, macOS and web builds take
 * cd_sdl.c, which falls back to cd_null.c, so there CD ONLY is just the
 * music/trackNN.<ext> fallback, and that hands a Portals map Hexen II's rips
 * whenever they are the only ones installed.  "midi" plays the music each map
 * names, as music/<name>.<ext> when ripped and the original MIDI otherwise.
 *
 * Only after Raven's own default.cfg (Cmd_IsRetailDefaultCfg): a mod that ships
 * a default.cfg choosing bgmtype keeps its choice.  Servers have no music
 * cvars, and a no-sound client keeps the null drivers' own defaults.  #786. */
static const char cmd_engine_music_defaults[] =
	"bgmtype midi\n"
	"bgm_extmusic 1\n"
;

/* Around config.cfg: bgm_cfgversion reads 0 unless the file sets it, and
 * bgm_cfgmigrate (snd_dma.c) moves an older file's "bgmtype cd" to ALL CODECS
 * once.  Every config.cfg saved before #786 carried Raven's cd whether the
 * player chose it or not.  #819. */
static const char cmd_config_music_pre[] = "bgm_cfgversion 0\n";
static const char cmd_config_music_post[] = "bgm_cfgmigrate\n";
#endif	/* !SERVERONLY && !_NO_SOUND */

#ifndef SERVERONLY
/* "Full" HUD, over Raven's "viewsize 100".  At 100 sb_lines keeps the bottom
 * 36 lines (46 in software) for the status bar and SCR_TileClear fills what
 * the bar does not cover, so on any screen wider than 320 the view ends above
 * a strip of backtile -- and the Display menu's HUD Layout row reads "Full",
 * which is what 110 is.  110 is the engine's own default (gl_screen.c,
 * screen.c) and the first of the menu's presets; Ironwail makes the same
 * change in the default.cfg its pak ships ("//viewsize 100" over
 * "viewsize 110").  Only after Raven's own default.cfg: a mod's default.cfg
 * that chooses a viewsize keeps it.  #1252. */
static const char cmd_engine_view_defaults[] =
	"viewsize 110\n"
	"defaultcontrols retail\n"
;

/* Raven's default.cfg bodies, by length and FNV-1a 32 of the exact bytes:
 * data1/pak0.pak of v1.11 (byte-identical in the Nov. 1997 demo's pak0),
 * portals/pak3.pak, and the Aug. 1997 demo's data1/pak0.pak (sourceforge
 * uhexen2 Hexen2Demo-Aug.1997, linux-i586 tgz sha256 86e46973...16d92c2).
 * The Aug. demo's sets "bgmtype midi" rather than cd, so it already starts
 * on ALL CODECS; recognising it makes "reset to defaults" after MIDI ONLY
 * land on ALL CODECS there too, as it does on retail data.  #790.  The
 * lengths are the content marks quakefs.c records. */
static const struct
{
	size_t		len;
	unsigned int	fnv1a;
} cmd_retail_defaultcfg[] =
{
	{ 2793, 0x203a21ddu },
	{ 3164, 0xf64724a0u },
	{ 2646, 0x552c3693u },
};

static qboolean Cmd_IsRetailDefaultCfg (const char *text)
{
	size_t		i, len = strlen(text);
	unsigned int	h = 2166136261u;

	for (i = 0; i < len; i++)
	{
		h ^= (unsigned char)text[i];
		h *= 16777619u;
	}
	for (i = 0; i < sizeof(cmd_retail_defaultcfg) / sizeof(cmd_retail_defaultcfg[0]); i++)
	{
		if (cmd_retail_defaultcfg[i].len == len && cmd_retail_defaultcfg[i].fnv1a == h)
			return true;
	}
	return false;
}
#endif	/* !SERVERONLY */

#ifndef SERVERONLY
/*
 * A PAK-only install lacks the loose hexen.rc, on desktop as well as
 * on the web. Without its exec chain the client has no default bindings,
 * never reads saved settings and ignores +commands.
 *
 * This is retail data1/hexen.rc verbatim, less the startdemos line that ships
 * commented out there and in the mission pack's copy.
 * uhexen2-g2i8
 */
static const char cmd_builtin_hexenrc[] =
	"developer 0\n"
	"exec default.cfg\n"
	"exec config.cfg\n"
	"exec autoexec.cfg\n"
	"menu_main\n"
	"stuffcmds\n"
;
#endif	/* !SERVERONLY */

/*
===============
Cmd_StartupScript
===============
*/
const char *Cmd_StartupScript (void)
{
#ifndef SERVERONLY
/* Asked of the current searchpath, so a player who did import a real hexen.rc
 * still gets theirs, and a gamedir change re-asks for the new gamedir (the
 * mission pack ships its own copy next to pak3.pak). */
	if (!FS_FileExists("hexen.rc", NULL))
	{
		Con_Printf ("Could not load hexen.rc. Using the built-in startup script.\n");
		return cmd_builtin_hexenrc;
	}
#endif
	return "exec hexen.rc\n";
}

/*
===============
Cmd_Exec_f
===============
*/
static void Cmd_Exec_f (void)
{
	char	*f;
	char	cfgpath[MAX_OSPATH];
	int		mark;
#ifndef SERVERONLY
	qboolean	custom_defaults = false;
#endif

	if (Cmd_Argc () != 2)
	{
		Con_Printf ("exec <filename> : execute a script file\n");
		return;
	}

	// FIXME: is this safe freeing the hunk here???
	mark = Hunk_LowMark ();
	/* config.cfg in the mission pack is data1's, not the searchpath's first
	 * hit: see cfgshare.rs. */
	if (FS_SharedConfigPath (Cmd_Argv(1), false, cfgpath, sizeof(cfgpath)))
		f = (char *)FS_LoadHunkFileFromOSPath (cfgpath);
	else
		f = (char *)FS_LoadHunkFile (Cmd_Argv(1), NULL);
	if (!f)
	{
		Con_Printf ("Could not load script: %s\n", Cmd_Argv(1));
		return;
	}
	CON_Printf (_PRINT_SAFE | _PRINT_NONOTIFY, "Executing %s\n", Cmd_Argv(1));

/* Inserts in reverse, defaults first: Cbuf_InsertText prepends, so the file
 * body ends up ahead of the engine defaults (zoom, then music, then view),
 * which end up ahead of the rest of the buffer.  Order is default.cfg ->
 * engine defaults -> config.cfg. */
	if (cfg_enginedefaults.integer && !q_strcasecmp(Cmd_Argv(1), "default.cfg"))
	{
#ifndef SERVERONLY
		qboolean	retail = Cmd_IsRetailDefaultCfg(f);

		if (retail)
			Cbuf_InsertText (cmd_engine_view_defaults);
		else
		{
			custom_defaults = true;
			Cbuf_InsertText ("defaultcontrols inherited\n");
		}
#endif
#if !defined(SERVERONLY) && !defined(_NO_SOUND)
		if (retail)
			Cbuf_InsertText (cmd_engine_music_defaults);
#endif
		Cbuf_InsertText (cmd_engine_defaults);
	}
#ifndef SERVERONLY
	if (cfg_enginedefaults.integer && !q_strcasecmp (Cmd_Argv(1), "autoexec.cfg"))
		Cbuf_InsertText ("defaultcontrols autoexec\n");
	if (cfg_enginedefaults.integer && !q_strcasecmp (Cmd_Argv(1), "config.cfg"))
		Cbuf_InsertText ("defaultcontrols config\n");
#endif
#if !defined(SERVERONLY) && !defined(_NO_SOUND)
	if (cfg_enginedefaults.integer && !q_strcasecmp(Cmd_Argv(1), "config.cfg"))
	{	/* pre -> config.cfg -> post, inserted in reverse */
		Cbuf_InsertText (cmd_config_music_post);
		Cbuf_InsertText (f);
		Cbuf_InsertText (cmd_config_music_pre);
		Hunk_FreeToLowMark (mark);
		return;
	}
#endif

	Cbuf_InsertText (f);
#ifndef SERVERONLY
	/* Prepend the baseline so even nested execs and aliases in a mod's
	 * default.cfg run on top of it, exactly once. */
	if (custom_defaults)
		Cbuf_InsertText ("defaultcontrols prepare\n");
#endif
	Hunk_FreeToLowMark (mark);
}


/*
===============
Cmd_Echo_f

Just prints the rest of the line to the console
===============
*/
static void Cmd_Echo_f (void)
{
	int		i;

	for (i = 1; i < Cmd_Argc(); i++)
		Con_Printf ("%s ", Cmd_Argv(i));
	Con_Printf ("\n");
}

/*
===============
Cmd_Alias_f

Creates a new command that executes a command string (possibly ; seperated)
===============
*/
static void Cmd_Alias_f (void)
{
	cmdalias_t	*a;
	char		cmd[1024];
	int			i, c;
	const char	*s;

	if (Cmd_Argc() == 1)
	{
		Con_Printf ("Current alias commands:\n");
		for (a = cmd_alias ; a ; a = a->next)
			Con_Printf ("%s : %s\n", a->name, a->value);
		return;
	}

	s = Cmd_Argv(1);

	if (Cmd_Argc() == 2)
	{
		for (a = cmd_alias ; a ; a = a->next)
		{
			if ( !strcmp(s, a->name) )
			{
				Con_Printf ("%s : %s\n", s, a->value);
				return;
			}
		}
		Con_Printf ("No alias named %s\n", s);
		return;
	}

	if (strlen(s) >= MAX_ALIAS_NAME)
	{
		Con_Printf ("Alias name is too long\n");
		return;
	}

	// if the alias already exists, reuse it
	for (a = cmd_alias ; a ; a = a->next)
	{
		if ( !strcmp(s, a->name) )
		{
			Z_Free (a->value);
			break;
		}
	}

	if (!a)
	{
		a = (cmdalias_t *) Z_Malloc (sizeof(cmdalias_t), Z_MAINZONE);
		a->next = cmd_alias;
		cmd_alias = a;
	}
	strcpy (a->name, s);

// copy the rest of the command line
	cmd[0] = 0;		// start out with a null string
	c = Cmd_Argc();
	for (i = 2; i < c; i++)
	{
		q_strlcat (cmd, Cmd_Argv(i), sizeof(cmd));
		if (i != c - 1)
			q_strlcat (cmd, " ", sizeof(cmd));
	}
	if (q_strlcat(cmd, "\n", sizeof(cmd)) >= sizeof(cmd))
	{
		Con_Printf("alias value too long!\n");
		cmd[0] = '\n';	// nullify the string
		cmd[1] = 0;
	}

	a->value = Z_Strdup (cmd);
}

/*
===============
Cmd_Unalias_f

Delete an alias
===============
*/
void Cmd_Unalias_f (void)
{
	cmdalias_t	*prev = NULL, *a;

	if (Cmd_Argc() != 2)
	{
		Con_Printf("unalias <name> : delete alias\n"
			   "unaliasall : delete all aliases\n");
		return;
	}

	for (a = cmd_alias ; a ; a=a->next)
	{
		if ( !strcmp(Cmd_Argv(1), a->name) )
		{
			if (prev)
				prev->next = a->next;
			else
				cmd_alias  = a->next;

			Z_Free (a->value);
			Z_Free (a);
			return;
		}
		prev = a;
	}

	Con_Printf ("No alias named %s\n", Cmd_Argv(1));
}

/*
===============
Cmd_Unaliasall_f

Delete all aliases
===============
*/
void Cmd_Unaliasall_f (void)
{
	cmdalias_t	*a;

	while (cmd_alias)
	{
		a = cmd_alias->next;
		Z_Free(cmd_alias->value);
		Z_Free(cmd_alias);
		cmd_alias = a;
	}
}

/*
=============================================================================

					COMMAND EXECUTION

=============================================================================
*/

/*
============
Cmd_Argc
============
*/
int Cmd_Argc (void)
{
	return cmd_argc;
}

/*
============
Cmd_Argv
============
*/
const char *Cmd_Argv (int arg)
{
	if (arg < 0 || arg >= cmd_argc)
		return cmd_null_string;
	return cmd_argv[arg];
}

/*
============
Cmd_Args

Returns a single string containing argv(1) to argv(argc()-1)
============
*/
const char *Cmd_Args (void)
{
	if (!cmd_args)
		return cmd_null_string;
	return cmd_args;
}


/*
============
Cmd_TokenizeString

Parses the given string into command line tokens.
============
*/
void Cmd_TokenizeString (const char *text)
{
	int		i;

// clear the args from the last string
	for (i = 0; i < cmd_argc; i++)
		Z_Free (cmd_argv[i]);

	cmd_argc = 0;
	cmd_args = NULL;

	while (1)
	{
// skip whitespace up to a /n
		while (*text && *text <= ' ' && *text != '\n')
		{
			text++;
		}

		if (*text == '\n')
		{	// a newline seperates commands in the buffer
			text++;
			break;
		}

		if (!*text)
			return;

		if (cmd_argc == 1)
			cmd_args = text;

		text = COM_Parse (text);
		if (!text)
			return;

		if (cmd_argc < MAX_ARGS)
		{
			cmd_argv[cmd_argc] = Z_Strdup (com_token);
			cmd_argc++;
		}
	}
}


/*
============
Cmd_AddCommand
============
*/
void Cmd_AddCommand (const char *cmd_name, xcommand_t function)
{
	cmd_function_t	*cmd;

	if (host_initialized)	// because hunk allocation would get stomped
		Sys_Error ("Cmd_AddCommand after host_initialized");

// fail if the command is a variable name
	if (Cvar_VariableString(cmd_name)[0])
	{
		Con_Printf ("%s: %s already defined as a var\n", __thisfunc__, cmd_name);
		return;
	}

// fail if the command already exists
	for (cmd = cmd_functions ; cmd ; cmd = cmd->next)
	{
		if ( !strcmp(cmd_name, cmd->name) )
		{
			Con_Printf ("%s: %s already defined\n", __thisfunc__, cmd_name);
			return;
		}
	}

	cmd = (cmd_function_t *) Hunk_AllocName (sizeof(cmd_function_t), "commands");
	cmd->name = cmd_name;
	cmd->function = function;
	cmd->next = cmd_functions;
	cmd_functions = cmd;
}

/*
============
Cmd_Exists
============
*/
qboolean Cmd_Exists (const char *cmd_name)
{
	cmd_function_t	*cmd;

	for (cmd = cmd_functions ; cmd ; cmd = cmd->next)
	{
		if ( !strcmp(cmd_name, cmd->name) )
			return true;
	}

	return false;
}

/*
============
Cmd_AliasExists

Companion to Cmd_Exists for the alias table, which is otherwise private here.
Wanted by the Key Setup menu, which has to tell "this bindlist.lst row names
something this engine can actually run" from "this row would bind a key to
nothing" -- and a mod's own aliases are a legitimate thing to bind.
uhexen2-a5nn.22.
============
*/
qboolean Cmd_AliasExists (const char *alias_name)
{
	cmdalias_t	*a;

	for (a = cmd_alias ; a ; a = a->next)
	{
		if ( !q_strcasecmp(alias_name, a->name) )
			return true;
	}

	return false;
}


/*
============
Cmd_CheckCommand
============
*/
qboolean Cmd_CheckCommand (const char *partial)
{
	cmd_function_t	*cmd;
	cmdalias_t	*a;
	cvar_t		*var;

	if (!partial || !partial[0])
		return false;
	for (cmd = cmd_functions ; cmd ; cmd = cmd->next)
	{
		if ( !strcmp(partial, cmd->name) )
			return true;
	}
	var = Cvar_FindVarAfter ("", CVAR_NONE);
	for ( ; var ; var = var->next)
	{
		if ( !strcmp(partial, var->name) )
			return true;
	}
	for (a = cmd_alias ; a ; a = a->next)
	{
		if ( !strcmp(partial, a->name) )
			return true;
	}

	return false;
}

/*
============
Cmd_ExecuteString

A complete command line has been parsed, so try to execute it
FIXME: lookupnoadd the token to speed search?
============
*/
void Cmd_ExecuteString (const char *text, cmd_source_t src)
{
	cmd_function_t	*cmd;
	cmdalias_t		*a;

	cmd_source = src;
	Cmd_TokenizeString (text);

// execute the command line
	if (!Cmd_Argc())
		return;		// no tokens

// check functions
	for (cmd = cmd_functions ; cmd ; cmd = cmd->next)
	{
		if ( !q_strcasecmp(cmd_argv[0], cmd->name) )
		{
#if defined(H2W)
			if (!cmd->function)
#  ifndef SERVERONLY
				Cmd_ForwardToServer ();
#  else
				Sys_Printf ("FIXME: command %s has NULL handler function\n", cmd->name);
#  endif
			else
#endif
				cmd->function ();

			return;
		}
	}

// check alias
	for (a = cmd_alias ; a ; a = a->next)
	{
		if ( !q_strcasecmp(cmd_argv[0], a->name) )
		{
			Cbuf_InsertText (a->value);
			return;
		}
	}

// check cvars
	if (!Cvar_Command())
	{
		/* silently ignore removed legacy commands (from old configs) */
		static const char *legacy_cmds[] = {
			"gl_ztrick", "gl_max_size",
			"sys_delay", "r_transwater",
			"_windowed_mouse", "vid_stretch_by_2",
			"vid_config_y", "vid_config_x",
			"_vid_default_mode_win", "_vid_default_mode",
			"_vid_wait_override", "vid_nopageflip",
			"sys_quake2",
			NULL
		};
		const char **lc;
		for (lc = legacy_cmds; *lc; lc++)
		{
			if (!q_strcasecmp(cmd_argv[0], *lc))
				return;
		}
		Con_Printf ("Unknown command \"%s\"\n", Cmd_Argv(0));
	}
}

/*
================
Cmd_CheckParm

Returns the position (1 to argc-1) in the command's argument list
where the given parameter apears, or 0 if not present
================
*/
int Cmd_CheckParm (const char *parm)
{
	int	i;

	if (!parm)
		Sys_Error ("%s: null input\n", __thisfunc__);

	for (i = 1; i < Cmd_Argc (); i++)
		if ( !q_strcasecmp(parm, Cmd_Argv (i)) )
			return i;

	return 0;
}

#ifndef SERVERONLY
/*
===============
Cmd_List_f

Lists the commands to the console
===============
*/
int ListCommands (const char *prefix, const char **buf, int pos)
{
	cmd_function_t	*cmd;
	int	i = 0;
	int	preLen = (prefix == NULL) ? 0 : strlen(prefix);

	for (cmd = cmd_functions ; cmd ; cmd = cmd->next)
	{
		if (!preLen)	// completion procedures always send a prefix
		{
			Con_Printf (" %s\n", cmd->name);
			continue;
		}

		if ( !q_strncasecmp(prefix, cmd->name, preLen) )
		{
			if (!buf)	// completion procedures always send a buf
			{
				Con_Printf (" %s\n", cmd->name);
				continue;
			}

			if (pos+i < MAX_MATCHES)
				buf[pos+i] = cmd->name;
			else
				break;

			i++;
		}
	}

	return i;
}

static void Cmd_List_f(void)
{
	if ( Cmd_Argc() > 1 )
		ListCommands (Cmd_Argv(1), NULL, 0);
	else
		ListCommands (NULL, NULL, 0);
}

/*
===============
Cmd_ListCvar_f

Lists the cvars to the console
===============
*/
int ListCvars (const char *prefix, const char **buf, int pos)
{
	cvar_t		*var;
	int i = 0;
	int preLen = (prefix == NULL) ? 0 : strlen(prefix);

	var = Cvar_FindVarAfter ("", CVAR_NONE);
	for ( ; var ; var = var->next)
	{
		if (!preLen)	// completion procedures always send a prefix
		{
			Con_Printf (" %s\n", var->name);
			continue;
		}

		if ( !q_strncasecmp(prefix, var->name, preLen) )
		{
			if (!buf)	// completion procedures always send a buf
			{
				Con_Printf (" %s\n", var->name);
				continue;
			}

			if (pos+i < MAX_MATCHES)
				buf[pos+i] = var->name;
			else
				break;

			i++;
		}
	}

	return i;
}

static void Cmd_ListCvar_f(void)
{
	if ( Cmd_Argc() > 1 )
	{
		const char *filter = Cmd_Argv(1);
		cvar_t *var;
		int count = 0;
		var = Cvar_FindVarAfter ("", CVAR_NONE);
		for ( ; var ; var = var->next)
		{
			if (strstr(var->name, filter))
			{
				Con_Printf (" %s : %s\n", var->name, var->string);
				count++;
			}
		}
		Con_Printf ("%d cvar(s) matching \"%s\"\n", count, filter);
	}
	else
		ListCvars (NULL, NULL, 0);
}

/*
===============
Cmd_ListAlias_f

Lists the cvars to the console
===============
*/
int ListAlias (const char *prefix, const char **buf, int pos)
{
	cmdalias_t	*a;
	int	i = 0;
	int preLen = (prefix == NULL) ? 0 : strlen(prefix);

	for (a = cmd_alias ; a ; a = a->next)
	{
		if (!preLen)	// completion procedures always send a prefix
		{
			Con_Printf (" %s\n", a->name);
			continue;
		}

		if ( !q_strncasecmp(prefix, a->name, preLen) )
		{
			if (!buf)	// completion procedures always send a buf
			{
				Con_Printf (" %s\n", a->name);
				continue;
			}

			if (pos+i < MAX_MATCHES)
				buf[pos+i] = a->name;
			else
				break;

			i++;
		}
	}

	return i;
}

static void Cmd_ListAlias_f(void)
{
	if ( Cmd_Argc() > 1 )
		ListAlias (Cmd_Argv(1), NULL, 0);
	else
		ListAlias (NULL, NULL, 0);
}

static void Cmd_WriteCommands_f (void)
{
	FILE	*FH;
	cmd_function_t	*cmd;
	cvar_t		*var;
	cmdalias_t	*a;

	FH = Sys_fopen(FS_MakePath(FS_USERDIR,NULL,"commands.txt"), "w");
	if (!FH)
	{
		return;
	}

	fprintf(FH,"\n\nConsole Commands:\n");
	for (cmd = cmd_functions ; cmd ; cmd = cmd->next)
		fprintf(FH, "   %s\n", cmd->name);

	fprintf(FH,"\n\nAlias Commands:\n");
	for (a = cmd_alias ; a ; a = a->next)
		fprintf(FH, "   %s :\n\t%s\n", a->name, a->value);

	fprintf(FH,"\n\nConsole Variables:\n");
	var = Cvar_FindVarAfter ("", CVAR_NONE);
	for ( ; var ; var = var->next)
		fprintf(FH, "   %s\n", var->name);

	fclose(FH);
}
#endif

/*
============
Cmd_Init
============
*/
/*
============
Cmd_Apropos_f

apropos / find <substring> -- one search across commands, aliases and cvars.

We already had cmdlist / cvarlist / aliaslist, each filtering its own list.
The reason this earns its own command is triage: when you ask a field tester
what a setting is called, you do not know which of the three it lives in, and
asking them to run three commands and paste three outputs is how you get one
output pasted.
============
*/
static void Cmd_Apropos_f (void)
{
	const char	*substr = Cmd_Argv(1);
	cmd_function_t	*cmd;
	cmdalias_t	*a;
	cvar_t		*var;
	int		count = 0;

	if (!*substr)
	{
		Con_Printf ("%s <substring> : search commands, aliases and cvars\n", Cmd_Argv(0));
		return;
	}

	for (cmd = cmd_functions; cmd; cmd = cmd->next)
	{
		if (strstr(cmd->name, substr))
		{
			Con_Printf ("  command %s\n", cmd->name);
			count++;
		}
	}

	for (a = cmd_alias; a; a = a->next)
	{
		if (strstr(a->name, substr))
		{
			Con_Printf ("  alias   %s\n", a->name);
			count++;
		}
	}

	for (var = Cvar_FindVarAfter ("", CVAR_NONE); var; var = var->next)
	{
		if (strstr(var->name, substr))
		{
			Con_Printf ("  cvar    %s \"%s\"\n", var->name, var->string);
			count++;
		}
	}

	Con_Printf ("%d match(es) for \"%s\"\n", count, substr);
}

void Cmd_Init (void)
{
//
// register our commands
//
	Cmd_AddCommand ("stuffcmds",Cmd_StuffCmds_f);
	Cmd_AddCommand ("exec",Cmd_Exec_f);
	Cmd_AddCommand ("echo",Cmd_Echo_f);
	Cmd_AddCommand ("alias",Cmd_Alias_f);
	Cmd_AddCommand ("unalias",Cmd_Unalias_f);
	Cmd_AddCommand ("unaliasall",Cmd_Unaliasall_f);
	Cmd_AddCommand ("wait", Cmd_Wait_f);
#ifndef SERVERONLY
	Cmd_AddCommand ("commands", Cmd_WriteCommands_f);
	Cmd_AddCommand ("cmdlist", Cmd_List_f);
	Cmd_AddCommand ("cvarlist", Cmd_ListCvar_f);
	Cmd_AddCommand ("aliaslist", Cmd_ListAlias_f);
#endif

	/* Registered outside the SERVERONLY guard above: these need only the
	 * command/cvar lists, which h2ded has, and a server operator wants them
	 * as much as a player does. */
	Cmd_AddCommand ("apropos", Cmd_Apropos_f);
	Cmd_AddCommand ("find", Cmd_Apropos_f);

	Cvar_RegisterVariable (&cfg_enginedefaults);

	Cvar_Init ();
}

