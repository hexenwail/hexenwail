/*
 * host_cmd.c -- console commands
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2001 contributors of the Anvil of Thyrion project
 * Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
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
#include "q_ctype.h"
#ifdef SERVERONLY
#include "host_lifecycle.inc"
#endif

extern double old_svtime;

#ifndef SERVERONLY
/*
==================
Host_Quit_f
==================
*/

/* Ironwail's cl_confirmquit (uhexen2-a5nn.16), with upstream's default.
 * Nonzero keeps the confirmation prompt on the menu's Quit entry, 0 takes
 * that entry straight out.  Read in M_Menu_Quit_f, which is now the only thing
 * that asks.  1 and 2 differ only on pure Quake's quit screen, as upstream's
 * Simple and Classic: 2 picks one of Quake's insults, 1 asks "Leave QUAKE?".
 * Hexen II's own quit screen is the same for both.
 *
 * THE PROMPT BELONGS TO THE MENU, NOT TO THE `quit` COMMAND (GitHub #204).
 * Upstream raises it from here whenever the client is connected and the console
 * is closed, and that catches every scripted quit as well: `quit` in a cfg, in
 * a bind or on the command line opened a modal menu and left the engine
 * running.  A headless run cannot answer that prompt -- no key events arrive,
 * and the console cannot even be opened to retry, because with a connection
 * live the menu takes the grave key.  So every harness run sat in the prompt
 * until its own timeout killed it.  The two lines the hang was always reported
 * with, "Sending clc_disconnect" and "Client player removed", come from the
 * SIGTERM that timeout sends (SDL_EVENT_QUIT -> CL_Disconnect in in_sdl.c):
 * they are printed AFTER the hang, which is what made it look like a blocked
 * shutdown rather than a shutdown that never started.
 *
 * The accident worth guarding -- Escape, Quit, oops -- is reached through the
 * menu, and the menu still asks.  A `quit` command is an instruction, and the
 * dedicated server's own Host_Quit_f has
 * always treated it as one. */
cvar_t	cl_confirmquit = {"cl_confirmquit", "2", CVAR_ARCHIVE};
#endif

#include "host_save.h"

#ifndef SERVERONLY
dfunction_t *ED_FindFunctioni (const char *fn_name);

static int strdiff (const char *s1, const char *s2)
{
	int	L1, L2, i;

	L1 = strlen(s1);
	L2 = strlen(s2);

	for (i = 0; (i < L1 && i < L2); i++)
	{
		if (q_tolower(s1[i]) != q_tolower(s2[i]))
			break;
	}

	return i;
}

void Host_Create_f (void)
{
	const char	*FindName;
	dfunction_t	*Search, *func;
	edict_t		*ent;
	int		i, fLength, NumFound, Diff, NewDiff;

	if (!sv.active)
	{
		Con_Printf("server is not active!\n");
		return;
	}

	if (svs.maxclients != 1 || skill.integer > 2)
	{
		Con_Printf("can't cheat anymore!\n");
		return;
	}

	if (Cmd_Argc () == 1)
	{
		Con_Printf("create <quake-ed spawn function>\n");
		return;
	}

	FindName = Cmd_Argv(1);

	func = ED_FindFunctioni ( FindName );

	if (!func)
	{
		fLength = strlen(FindName);
		NumFound = 0;

		Diff = 999;

		for (i = 0; i < progs->numfunctions; i++)
		{
			Search = &pr_functions[i];
			if ( !q_strncasecmp(PR_GetString(Search->s_name), FindName, fLength) )
			{
				if (NumFound == 1)
				{
					Con_Printf("   %s\n", PR_GetString(func->s_name));
				}
				if (NumFound)
				{
					Con_Printf("   %s\n", PR_GetString(Search->s_name));
					NewDiff = strdiff(PR_GetString(Search->s_name), PR_GetString(func->s_name));
					if (NewDiff < Diff)
						Diff = NewDiff;
				}

				func = Search;
				NumFound++;
			}
		}

		if (!NumFound)
		{
			Con_Printf("Could not find spawn function\n");
			return;
		}

		if (NumFound != 1)
		{
			q_snprintf(key_lines[edit_line], MAXCMDLINE, ">create %s", PR_GetString(func->s_name));
			key_lines[edit_line][Diff+8] = 0;
			key_linepos = strlen(key_lines[edit_line]);
			return;
		}
	}

	Con_Printf("Executing %s...\n", PR_GetString(func->s_name));

	ent = ED_Alloc ();

	ent->v.classname = func->s_name;
	VectorCopy(r_origin,ent->v.origin);
	ent->v.origin[0] += vpn[0] * 80;
	ent->v.origin[1] += vpn[1] * 80;
	ent->v.origin[2] += vpn[2] * 80;
	VectorCopy(ent->v.origin,ent->v.absmin);
	VectorCopy(ent->v.origin,ent->v.absmax);
	ent->v.absmin[0] -= 16;
	ent->v.absmin[1] -= 16;
	ent->v.absmin[2] -= 16;
	ent->v.absmax[0] += 16;
	ent->v.absmax[1] += 16;
	ent->v.absmax[2] += 16;

	*sv_globals.self = EDICT_TO_PROG(ent);
	ignore_precache = true;
	PR_ExecuteProgram (func - pr_functions, PR_GetString(func->s_name));
	ignore_precache = false;
}

/*
===============================================================================

DEBUGGING TOOLS

===============================================================================
*/

static edict_t *FindViewthing (void)
{
	int		i;
	edict_t	*e;

	/* sv.num_edicts and the edicts outlive a disconnect (#805). */
	for (i = 0; sv.active && i < sv.num_edicts; i++)
	{
		e = EDICT_NUM(i);
		if ( !strcmp (PR_GetString(e->v.classname), "viewthing") )
			return e;
	}
	Con_Printf ("No viewthing on map\n");
	return NULL;
}

/* cl.model_precache[0] is never filled, and PrintFrameName reads an alias
 * header, so the frame commands need an alias model with frames (#805). */
static qmodel_t *ViewthingAliasModel (edict_t *e)
{
	int		i = (int)e->v.modelindex;
	qmodel_t	*m = NULL;

	if (i > 0 && i < MAX_MODELS)
		m = cl.model_precache[i];
	if (!m || m->type != mod_alias || m->numframes <= 0)
	{
		Con_Printf ("viewthing has no alias model\n");
		return NULL;
	}
	return m;
}

static float ClampViewframe (qmodel_t *m, float f)
{
	if (f >= m->numframes)
		f = m->numframes - 1;
	if (!(f >= 0))	/* NaN too */
		f = 0;
	return f;
}

/*
==================
Host_Viewmodel_f
==================
*/
void Host_Viewmodel_f (void)
{
	edict_t		*e;
	qmodel_t	*m;
	int		i;

	/* Mod_FindName("") is Sys_Error("NULL name"), crash=false or not (#800). */
	if (Cmd_Argc() < 2 || !*Cmd_Argv(1))
	{
		Con_Printf ("usage: viewmodel <modelname>\n");
		return;
	}

	e = FindViewthing ();
	if (!e)
		return;
	i = (int)e->v.modelindex;
	if (i <= 0 || i >= MAX_MODELS)
	{
		Con_Printf ("viewthing has no model slot\n");
		return;
	}

	m = Mod_ForName (Cmd_Argv(1), false);
	if (!m)
	{
		Con_Printf ("Can't load %s\n", Cmd_Argv(1));
		return;
	}

	e->v.frame = 0;
	cl.model_precache[i] = m;
}

/*
==================
Host_Viewframe_f
==================
*/
void Host_Viewframe_f (void)
{
	edict_t		*e;
	qmodel_t	*m;
	int		f;

	e = FindViewthing ();
	if (!e)
		return;
	m = ViewthingAliasModel (e);
	if (!m)
		return;

	f = atoi(Cmd_Argv(1));
	e->v.frame = ClampViewframe (m, f);
}


static void PrintFrameName (qmodel_t *m, int frame)
{
	aliashdr_t 			*hdr;
	maliasframedesc_t	*pframedesc;

	hdr = (aliashdr_t *)Mod_Extradata (m);
	if (!hdr)
		return;
	pframedesc = &hdr->frames[frame];

	Con_Printf ("frame %i: %s\n", frame, pframedesc->name);
}

/*
==================
Host_Viewnext_f
==================
*/
void Host_Viewnext_f (void)
{
	edict_t		*e;
	qmodel_t	*m;

	e = FindViewthing ();
	if (!e)
		return;
	m = ViewthingAliasModel (e);
	if (!m)
		return;

	e->v.frame = ClampViewframe (m, e->v.frame + 1);

	PrintFrameName (m, e->v.frame);
}

/*
==================
Host_Viewprev_f
==================
*/
void Host_Viewprev_f (void)
{
	edict_t		*e;
	qmodel_t	*m;

	e = FindViewthing ();
	if (!e)
		return;
	m = ViewthingAliasModel (e);
	if (!m)
		return;

	e->v.frame = ClampViewframe (m, e->v.frame - 1);

	PrintFrameName (m, e->v.frame);
}
#endif
