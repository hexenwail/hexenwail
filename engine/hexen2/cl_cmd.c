/*
 * cl_cmd.c -- client command forwarding to server
 *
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
#include "cl_hw.h"

#if defined(H2W_INTEGRATED)
/* A HexenWorld session carries commands on its own netchan; cls.message is
 * never sent while it owns the connection.  Returns true when the command
 * was handled here (sent, or refused because the handshake is not done). */
static qboolean CL_ForwardToHexenWorld (const char *cmd, const char *args)
{
	char	line[1024];

	if (!HWCL_Active ())
		return false;
	if (cmd && args && *args)
		q_snprintf (line, sizeof(line), "%s %s", cmd, args);
	else
		q_strlcpy (line, cmd ? cmd : args, sizeof(line));
	if (!HWCL_ForwardCommand (line))
		Con_Printf ("Can't \"%s\", not connected\n", Cmd_Argv(0));
	return true;
}
#endif

/*
===================
Cmd_ForwardToServer

Sends the entire command line over to the server
===================
*/
void Cmd_ForwardToServer (void)
{
#if defined(H2W_INTEGRATED)
	if (CL_ForwardToHexenWorld (Cmd_Argv(0), Cmd_Argc() > 1 ? Cmd_Args() : NULL))
		return;
#endif
	if (cls.state != ca_connected)
	{
		Con_Printf ("Can't \"%s\", not connected\n", Cmd_Argv(0));
		return;
	}

	if (cls.demoplayback)
		return;		// not really connected

	MSG_WriteByte (&cls.message, clc_stringcmd);
	SZ_Print (&cls.message, Cmd_Argv(0));

	if (Cmd_Argc() > 1)
	{
		SZ_Print (&cls.message, " ");
		SZ_Print (&cls.message, Cmd_Args());
	}
}

// This is the command variant of the above. The only difference
// is that it doesn't forward the first argument, which is "cmd"
void Cmd_ForwardToServer_f (void)
{
#if defined(H2W_INTEGRATED)
	/* "cmd" alone sends nothing, as on the Hexen II path below. */
	if (HWCL_Active () && Cmd_Argc() < 2)
		return;
	if (CL_ForwardToHexenWorld (NULL, Cmd_Args()))
		return;
#endif
	if (cls.state != ca_connected)
	{
		Con_Printf ("Can't \"%s\", not connected\n", Cmd_Argv(0));
		return;
	}

	if (cls.demoplayback)
		return;		// not really connected

	if (Cmd_Argc() > 1)
	{
		MSG_WriteByte (&cls.message, clc_stringcmd);
		SZ_Print (&cls.message, Cmd_Args());
	}
}

void CL_Cmd_Init (void)
{
	Cmd_AddCommand ("cmd", Cmd_ForwardToServer_f);
}

/*
===================
centerprint and logprint

Commands jsHexen2's progs send with stuffcmd: "centerprint <text>" for the
bag list (jsp_baglist) and the level-up message (jsp_levelup), and
"logprint <text>" for the level-up's console copy (GitHub #731).  The progs
build one line out of many stuffcmd pieces, so the text is the raw rest of
the line, not its tokens: tokenising would collapse the runs of spaces that
line the bag list up, and drop everything past MAX_ARGS.  It keeps Raven's
centerprint encoding, '@' for a line break and \1..\4 for the lettering.
A line that is one quoted token is shown unquoted, so a typed or bound line
can quote; the progs never quote.

A server reaches no more through these than through svc_centerprint and
svc_print: the text is never a format string, and a Hexen II server's
clc_stringcmd list does not include them.
===================
*/
#define CL_PRINTCMD_MAX		1024	/* scr_centerstring's size; Cbuf_Execute's line is no longer */

static qboolean CL_PrintCmdText (char *buf, size_t size)
{
	const char	*args;

	if (Cmd_Argc () < 2)
	{
		Con_Printf ("usage: %s <text>\n", Cmd_Argv (0));
		return false;
	}
	args = Cmd_Args ();
	if (Cmd_Argc () == 2 && args[0] == '"')
		args = Cmd_Argv (1);
	q_strlcpy (buf, args, size);
	return true;
}

/* Shown as an svc_centerprint is, but not echoed to the console: the bag
 * list is resent every second, and the level-up sends its own logprint. */
static void CL_CenterPrint_f (void)
{
	char	buf[CL_PRINTCMD_MAX];

	if (CL_PrintCmdText (buf, sizeof(buf)))
		SCR_CenterPrintNoLog (buf);
}

/* To the console without the notify lines.  The lettering codes are drawn
 * by M_Print alone, so they are dropped here as SCR_CenterPrintToConsole
 * drops them; '@' is left as it is, nothing sends it as a break here. */
static void CL_LogPrint_f (void)
{
	char	buf[CL_PRINTCMD_MAX];
	char	*s, *d;

	if (!CL_PrintCmdText (buf, sizeof(buf)))
		return;
	for (s = d = buf; *s; s++)
	{
		if (s[0] == '\\' && s[1] >= '1' && s[1] <= '4')
		{
			s++;
			continue;
		}
		*d++ = *s;
	}
	*d = '\0';
	if (buf[0])
		CON_Printf (_PRINT_NONOTIFY, "%s\n", buf);
}

/* From CL_Init: a client command, never on a dedicated server. */
void CL_InitPrintCommands (void)
{
	Cmd_AddCommand ("centerprint", CL_CenterPrint_f);
	Cmd_AddCommand ("logprint", CL_LogPrint_f);
}

