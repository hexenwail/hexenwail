/*
 * cfgfile.c -- misc reads from the config file
 *
 * Copyright (C) 2008-2012  O.Sezer <sezero@users.sourceforge.net>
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
#include "cfgshare.h"


static fshandle_t		*cfg_file;

/*
===================
CFG_ReadCvars

used for doing early reads from config.cfg searching the list
of given cvar names for the user-set values. a temporary
solution until we merge a better cvar system.
the num_vars argument must be the exact number of strings in the
array, otherwise I have nothing against going out of bounds.
Reads the whole file, so a repeated name ends with its last line, as
exec'ing the file would.  Takes `name "value"` as Cvar_WriteVariables
writes it, and a hand-edited `name value` whose value is one plain token.
===================
*/
void CFG_ReadCvars (const char **vars, int num_vars)
{
	char	buff[1024], *tmp;
	int			i;
	qboolean	quoted;

	if (!cfg_file || num_vars < 1)
		return;

	do {
		i = 0;
		memset (buff, 0, sizeof(buff));
		// we expect a line in the format that Cvar_WriteVariables
		// writes to the config file. although I'm trying to be as
		// much cautious as possible, if the user screws it up by
		// editing it, it's his fault.
		if (FS_fgets(buff, sizeof(buff), cfg_file))
		{
			// remove end-of-line characters
			while (buff[i])
			{
				if (buff[i] == '\r' || buff[i] == '\n')
					buff[i] = '\0';
				// while we're here, replace tabs with spaces
				if (buff[i] == '\t')
					buff[i] = ' ';
				i++;
			}
			// go to the last character
			while (buff[i] == 0 && i > 0)
				i--;
			// remove trailing spaces
			while (i > 0)
			{
				if (buff[i] == ' ')
				{
					buff[i] = '\0';
					i--;
				}
				else
					break;
			}

			// a quoted value ends the line with a quotation mark
			quoted = (buff[i] == '\"');
			if (quoted)
				buff[i] = '\0';

			for (i = 0; i < num_vars && vars[i]; i++)
			{
				// look for the cvar name + one space
				tmp = strstr(buff, va("%s ",vars[i]));
				if (tmp != buff)
					continue;
				if (quoted)
				{
					// locate the first quotation mark
					tmp = strchr(buff, '\"');
					if (tmp)
						tmp++;
				}
				else
				{
					// one plain token, no comment or second command
					tmp = buff + strlen(vars[i]) + 1;
					while (*tmp == ' ')
						tmp++;
					if (!*tmp || strpbrk(tmp, " \";/"))
						tmp = NULL;
				}
				if (tmp)
				{
					Cvar_Set (vars[i], tmp);
					break;
				}
			}
		}

	} while (!FS_feof(cfg_file) && !FS_ferror(cfg_file));

	FS_rewind (cfg_file);
}

/*
===================
CFG_ReadCvarOverrides

convenience function, reading the "+" command line override
values of cvars in the given list. doesn't do anything with
the config file.
===================
*/
void CFG_ReadCvarOverrides (const char **vars, int num_vars)
{
	char	buff[64];
	int		i, j;

	if (num_vars < 1)
		return;

	buff[0] = '+';

	for (i = 0; i < num_vars; i++)
	{
		q_strlcpy (&buff[1], vars[i], sizeof(buff) - 1);
		j = COM_CheckParm(buff);
		if (j != 0 && j < com_argc - 1)
		{
			if (com_argv[j + 1][0] != '-' && com_argv[j + 1][0] != '+')
				Cvar_Set(vars[i], com_argv[j + 1]);
		}
	}
}

void CFG_CloseConfig (void)
{
	if (cfg_file)
	{
		FS_fclose(cfg_file);
		Z_Free(cfg_file);
		cfg_file = NULL;
	}
}

int CFG_OpenConfig (const char *cfg_name)
{
	long	length;
	char	cfgpath[MAX_OSPATH];

	CFG_CloseConfig ();

	cfg_file = (fshandle_t *) Z_Malloc(sizeof(fshandle_t), Z_MAINZONE);

	/* FS_OpenFileHandle fills the handle for every backing, including a
	 * deflated .pk3 entry, which the FS_OpenFile + ftell() pair this replaced
	 * could not express.  uhexen2-pzha.  The mission pack's config.cfg is
	 * data1's (cfgshare.h), and this early read must agree with the exec
	 * that follows it. */
	if (FS_SharedConfigPath (cfg_name, false, cfgpath, sizeof(cfgpath)))
	{
		/* A loose file: a plain FILE-backed handle at offset 0. */
		memset (cfg_file, 0, sizeof(*cfg_file));
		length = Sys_filesize (cfgpath);
		if (length >= 0 && (cfg_file->file = Sys_fopen (cfgpath, "rb")) != NULL)
			cfg_file->length = length;
		else
			length = -1;
	}
	else
		length = FS_OpenFileHandle (cfg_name, cfg_file, NULL);
	if (length < 0)
	{
		Z_Free (cfg_file);
		cfg_file = NULL;
		return -1;
	}

	return 0;
}
