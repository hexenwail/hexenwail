/*
 * host_string.c --
 * internationalized string resource shared between client and server
 *
 * Copyright (C) 1997-1998 Raven Software Corp.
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
#include "hw_strings_data.h"	/* generated: scripts/gen_hw_strings.py */

static char	*host_strings = NULL;
static int	*host_string_index = NULL;
int		host_string_count = 0;


void Host_ClearStrings (void)
{
	host_strings = NULL;
	host_string_index = NULL;
	host_string_count = 0;
}

/* Index the lines of a strings.txt already in memory, in place.  `data` must
 * live on the hunk for as long as the table is used (the index is allocated
 * there too).  caret_newlines turns '^' into '\n', which is how HexenWorld's
 * table marks the line break at the end of an indexed print.  Returns the
 * number of lines; on 0 the table is left empty. */
int Host_ParseStrings (char *data, qboolean caret_newlines)
{
	int		i, count, start;
	signed char	newline_char;

	Host_ClearStrings ();
	newline_char = -1;

	for (i = count = 0; data[i] != 0; i++)
	{
		if (data[i] == '\r' || data[i] == '\n')
		{
			if (newline_char == data[i] || newline_char == -1)
			{
				newline_char = data[i];
				count++;
			}
		}
	}

	if (!count)
		return 0;

	host_string_index = (int *)Hunk_AllocName ((count + 1)*sizeof(int), "string_index");

	for (i = count = start = 0; data[i] != 0; i++)
	{
		if (data[i] == '\r' || data[i] == '\n')
		{
			if (newline_char == data[i])
			{
				host_string_index[count] = start;
				start = i + 1;
				count++;
			}
			else
			{
				start++;
			}

			data[i] = 0;
		}
		else if (caret_newlines && data[i] == '^')
		{
			data[i] = '\n';
		}
	}

	host_strings = data;
	host_string_count = count;
	Con_DPrintf("Read in %d string lines\n", count);
	return count;
}

#ifndef H2W
/* The mission pack inherits data1's search path, not its table indices.
 * Treat compiled tables as the lowest priority files in portals/,
 * above data1 but below any installed expansion table. */
char *Host_LoadGameTable (const char *name, qboolean use_malloc, unsigned int *path, long *size)
{
	const char *src = NULL;
	char *data;
	unsigned int id = 0;
	size_t len;

	if ((gameflags & GAME_PORTALS) && !q_strcasecmp (fs_gamedir_nopath, "portals") &&
	    (!FS_FileExists (name, &id) || id == 1U))
	{
		id = FS_GetPortalsPathID ();
		if (!strcmp (name, "strings.txt"))
			src = portals_strings;
		else if (!strcmp (name, "puzzles.txt"))
			src = portals_puzzles;
		else if (!strcmp (name, "infolist.txt"))
			src = portals_infolist;
	}
	if (!src)
	{
		data = use_malloc ? (char *)FS_LoadMallocFile (name, path) :
			(char *)FS_LoadHunkFile (name, path);
		if (size)
			*size = fs_filesize;
		/* A Quake mode's gamedir sits on data1 alone (#1176), so data1's
		 * table is the one it would have found. */
		if (data || !(gameflags & GAME_REGISTERED) ||
		    (q_strcasecmp (fs_gamedir_nopath, "data1") &&
		     FS_QuakeModeForGame (fs_gamedir_nopath) == FS_QUAKE_NONE) ||
		    strcmp (name, "strings.txt"))
			return data;
		id = 1U;
		src = h2_strings;
	}

	/* Menu and map parsers split their private copies in place. */
	len = strlen (src);
	data = use_malloc ? (char *)malloc (len + 1) :
		(char *)Hunk_AllocName ((int)len + 1, name);
	if (!data)
		return NULL;
	if (path)
		*path = id;
	if (size)
		*size = (long)len;
	return (char *)memcpy (data, src, len + 1);
}
#endif

void Host_LoadStrings (void)
{
	char	*data;

#ifdef H2W
	data = (char *)FS_LoadHunkFile ("strings.txt", NULL);
#elif defined(SERVERONLY)
	data = Host_LoadGameTable ("strings.txt", false, NULL, NULL);
#else
	data = CL_LoadGameStrings (false);
#endif
	if (!data)
		Host_Error ("%s: couldn't load strings.txt", __thisfunc__);
#if defined(H2W)
	if (!Host_ParseStrings (data, true))
#else
	if (!Host_ParseStrings (data, false))
#endif
		Host_Error ("%s: no string lines found", __thisfunc__);
}

/* HexenWorld's strings.txt, for the integrated client and hwsv alike.  Its
 * indices are not Hexen II's -- STR_SUICIDES is 468 and the obituaries run
 * to 592, while data1's table has 409 lines and portals' 562 -- and Siege's
 * differs again (lines 402-404, 432, and five more).  No pak ships one and a
 * retail install usually has none, so a plain FS lookup lands on data1's or
 * portals' table: wrong text on the client, and on the server PF_print_indexed
 * PR_RunErrors for every index past the end.  Tiers, most specific first:
 *   1. installed in the current gamedir (siege, hw, or a mod over hw)
 *   2. shipped beside the engine for that gamedir (PR_BundleDir)
 *   3. installed in a HexenWorld layer below it (hw under a mod)
 *   4. hw's, shipped beside the engine
 *   5. compiled into the binary (hw_strings_data.h), so a bare retail
 *      install needs nothing copied anywhere
 * Never data1's (path_id 1) or portals'.  Loaded on the hunk like
 * Host_LoadStrings.  Only a table with no lines can fail it now.
 * GitHub #214. */
qboolean Host_LoadHWStrings (void)
{
	char		path[MAX_OSPATH];
	const char	*bundle = PR_BundleDir ();
	unsigned int	path_id = 0;
	qboolean	hw_family;
	char		*data = NULL;

	hw_family = FS_FileExists ("strings.txt", &path_id) &&
		    path_id != 1U && path_id != FS_GetPortalsPathID ();

	if (hw_family && path_id == FS_GetGamedirPathID ())
		data = (char *)FS_LoadHunkFile ("strings.txt", NULL);
	if (!data && bundle)
	{
		q_snprintf (path, sizeof(path), "%s/%s/strings.txt", bundle,
				fs_gamedir_nopath);
		data = (char *)FS_LoadHunkFileFromOSPath (path);
	}
	if (!data && hw_family)
		data = (char *)FS_LoadHunkFile ("strings.txt", NULL);
	if (!data && bundle)
	{
		q_snprintf (path, sizeof(path), "%s/hw/strings.txt", bundle);
		data = (char *)FS_LoadHunkFileFromOSPath (path);
	}
	if (data && Host_ParseStrings (data, true))
		return true;

	/* 5. compiled in -- also when a file above was found but empty.  A
	 *    legacy install (retail data1 and hw/pak4.pak, nothing else) must
	 *    work with no manual install step, on the client and on hwsv, so
	 *    the tables ship inside the binary.  Copied to the hunk because
	 *    Host_ParseStrings rewrites in place. */
	{
		const char *src = q_strcasecmp (fs_gamedir_nopath, "siege") ?
					hw_strings_hw : hw_strings_siege;
		size_t len = strlen (src) + 1;

		data = (char *)Hunk_AllocName ((int)len, "hwstrings");
		memcpy (data, src, len);
	}

	if (!Host_ParseStrings (data, true))
	{
		Host_ClearStrings ();
		return false;
	}
	return true;
}

const char *Host_GetString (int idx)
{
	return &host_strings[host_string_index[idx]];
}

