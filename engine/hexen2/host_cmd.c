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
