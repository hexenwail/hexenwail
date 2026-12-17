/*
 * cl_string.c: Hexen II internationalized stuff
 * strings for the client-side puzzle piece and objectives displays.
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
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

/* Only Host_LoadStrings latches this choice. In particular, the local server
 * may already have given progs pointers into the table before the client
 * loads the puzzles and objectives. Never change those pointers in a menu
 * or a cvar callback. HexenWorld has a separate loader and index space. */
cvar_t		cl_language = {"language", "0", CVAR_ARCHIVE};
static unsigned int language_path;

/* puzzle piece strings for Sbar_PuzzlePieceOverlay() */
static char	*puzzle_strings = NULL;
static int	*puzzle_string_index = NULL;
int		puzzle_string_count = 0;

/* strings for the mission pack's Objectives display. */
static char	*info_strings = NULL;
static int	*info_string_index = NULL;
int		info_string_count = 0;

void CL_ClearStrings (void)
{
	language_path = 0;
	puzzle_strings = info_strings = NULL;
	puzzle_string_index = info_string_index = NULL;
	puzzle_string_count = info_string_count = 0;
}

/* Validate the replacement against the actual game, not a hard-coded retail
 * line count. Blank slots are indices too. Host_ParseStrings counts only
 * terminated lines, using the first terminator throughout the file. */
static qboolean CL_MatchLines (const char *root, const char *text)
{
	int root_eol = 0, text_eol = 0;

	while (*root && *text)
	{
		size_t n = strcspn (root, "\r\n");
		size_t m = strcspn (text, "\r\n");

		/* Even a map title can go over the wire (MSG_ReadString). */
		if (m > 2046 || (strspn (root, " \t") == n) != (strspn (text, " \t") == m))
			return false;
		root += n;
		text += m;
		if (!*root || (root_eol && *root != root_eol))
			return false;
		root_eol = *root++;
		if (root_eol == '\r' && *root == '\n')
			root++;
		if (!*text)	/* a missing final terminator is added on the hunk */
			return !*root;
		if (text_eol && *text != text_eol)
			return false;
		text_eol = *text++;
		if (text_eol == '\r' && *text == '\n')
			text++;
	}
	return !*root && !*text;
}

/* The original puzzle reader tolerates malformed rows and one more name
 * than advertised (up to 256 + 1). Keep that tolerance for root files, but
 * require a translation to account for every key and its own header. */
#define MAX_PUZZLE_NAMES 256
static int CL_IndexPuzzles (char *data, int *index, qboolean strict)
{
	char *p, *end;
	long expected = strtol (data, &p, 10);
	int count = 0;

	if (expected < 1 || (strict && expected > MAX_PUZZLE_NAMES))
		return 0;
	if (expected > MAX_PUZZLE_NAMES)
		expected = MAX_PUZZLE_NAMES;
	end = data + strcspn (data, "\r\n");
	if (!*end || (strict && p + strspn (p, " \t") != end))
		return 0;

	while (count <= expected)
	{
		char *key, *name;
		key = end + strspn (end, " \t\r\n");
		if (!*key)
			break;
		end = key + strcspn (key, "\r\n");
		p = key + strcspn (key, " \t\r\n");
		name = p + strspn (p, " \t");
		if (name == end)
		{
			if (strict)
				return 0;
			continue;
		}
		*p = 0;
		p = end;
		while (p[-1] == ' ' || p[-1] == '\t')
			p--;
		if (*end)
			end++;
		*p = 0;
		index[2*count] = key - data;
		index[2*count+1] = name - data;
		count++;
	}
	return strict && count != expected ? 0 : count;
}

static qboolean CL_SelectPuzzles (char *root, char *text)
{
	int original[2*(MAX_PUZZLE_NAMES+1)], translated[2*(MAX_PUZZLE_NAMES+1)];
	int i, j, count = CL_IndexPuzzles (root, original, false);
	qboolean use = false;

	if (!count)
		return false;
	if (text && CL_IndexPuzzles (text, translated, true) == count)
	{
		/* Names are keyed, not positional. Allow reordering but not a
		 * missing key disguised by a duplicate. */
		for (i = 0; i < count; i++)
		{
			for (j = 0; j < count; j++)
				if (!q_strcasecmp (root + original[2*i], text + translated[2*j]))
					break;
			if (j == count)
				break;
		}
		use = i == count;
	}
	puzzle_string_count = count * 2;
	puzzle_string_index = (int *)Hunk_AllocName (puzzle_string_count*sizeof(int), "puzzle_string_index");
	memcpy (puzzle_string_index, use ? translated : original, puzzle_string_count*sizeof(int));
	Con_DPrintf ("Read in %d puzzle piece names\n", count);
	return use;
}

/* Optional files can be loose or archived. A base translation must never
 * cover a mod's own root table, nor fill holes in a higher-priority pack.
 * Keep these legacy 8-bit bytes intact, including glyphs above 127. */
static char *CL_Translation (const char *name, unsigned int root_path, unsigned int *path)
{
	char file[MAX_QPATH], *data;
	long i;

	q_snprintf (file, sizeof(file), "gfx/language/%s", name);
	if (!FS_FileExists (file, path) || *path < root_path ||
	    fs_filesize <= 0 || fs_filesize > 1024*1024)
		return NULL;
	data = (char *)FS_LoadMallocFile (file, path);
	if (!data)
		return NULL;
	/* Including embedded NUL and short reads. Tabs separate puzzle fields
	 * but would break a map title used as a one-token save comment. */
	if (!strncmp (data, "\xef\xbb\xbf", 3))
	{
		free (data);
		return NULL;
	}
	for (i = 0; i < fs_filesize; i++)
	{
		if ((byte)data[i] < 32 && data[i] != '\r' && data[i] != '\n' &&
		    !(data[i] == '\t' && !strcmp (name, "puzzles.txt")))
		{
			free (data);
			return NULL;
		}
	}
	return data;
}

typedef enum { GAME_STRINGS, GAME_PUZZLES, GAME_INFO } game_table_t;

static char *CL_LoadTable (game_table_t table, qboolean for_menu)
{
	static const char *const names[] = {"strings.txt", "puzzles.txt", "infolist.txt"};
	const char *name = names[table];
	qboolean requested = table == GAME_STRINGS ? cl_language.value == 1 : language_path != 0;
	unsigned int root_path, path;
	char *data, *text;
	long size, translated_size;
	qboolean use;

	if (!requested)
	{
		data = for_menu ? (char *)FS_LoadMallocFile (name, NULL) :
			(char *)FS_LoadHunkFile (name, NULL);
		if (!data && table == GAME_STRINGS)
			return Host_RetailStrings (for_menu, NULL);
		if (for_menu)
			return data;
		if (data && table == GAME_PUZZLES)
			CL_SelectPuzzles (data, NULL);
		return data;
	}

	data = (char *)FS_LoadMallocFile (name, &root_path);
	size = fs_filesize;
	if (!data && table == GAME_STRINGS)
	{
		data = Host_RetailStrings (true, &size);
		root_path = 1U;	/* same translation precedence as data1 */
	}
	if (!data)
		return NULL;
	if (table != GAME_STRINGS && root_path < language_path)
		root_path = language_path;
	text = CL_Translation (name, root_path, &path);
	translated_size = fs_filesize;
	if (table == GAME_PUZZLES)
		use = CL_SelectPuzzles (data, text);
	else
		use = text && CL_MatchLines (data, text);
	if (use)
	{
		free (data);
		data = text;
		size = translated_size;
		if (!for_menu && table == GAME_STRINGS)
			language_path = path;
		Con_DPrintf ("Using gfx/language/%s\n", name);
	}
	else
	{
		free (text);
		if (!for_menu)
		{
			Con_Printf ("Missing or incompatible gfx/language/%s; using %s\n", name, name);
			if (table == GAME_STRINGS)
				Cvar_SetQuick (&cl_language, "0");
		}
	}
	if (for_menu)
		return data;

	/* Commit only the winning table to the map hunk. The menu's private
	 * index accepts an unterminated final line; the hunk readers do not. */
	text = (char *)Hunk_AllocName (size + 2, name);
	memcpy (text, data, size + 1);
	free (data);
	if (use && table != GAME_PUZZLES && text[size-1] != '\r' && text[size-1] != '\n')
	{
		text[size] = text[strcspn (text, "\r\n")] == '\r' ? '\r' : '\n';
		text[size+1] = 0;
	}
	return text;
}

char *CL_LoadGameStrings (qboolean for_menu)
{
	if (!for_menu)
		language_path = 0;
	return CL_LoadTable (GAME_STRINGS, for_menu);
}

void CL_LoadPuzzleStrings (void)
{
	puzzle_string_index = NULL;
	puzzle_string_count = 0;
	puzzle_strings = CL_LoadTable (GAME_PUZZLES, false);
}

const char *CL_FindPuzzleString (const char *shortname)
{
	int		i;

	for (i = 0; i < puzzle_string_count; i += 2)
	{
		if (q_strcasecmp(shortname, &puzzle_strings[puzzle_string_index[i]]) == 0)
			return &puzzle_strings[puzzle_string_index[i + 1]];
	}

	return NULL;
}


void CL_LoadInfoStrings (void)
{
	int		i, count, start;
	signed char	newline_char;

	info_strings = CL_LoadTable (GAME_INFO, false);
	if (!info_strings)
		Host_Error ("%s: couldn't load infolist.txt", __thisfunc__);

	newline_char = -1;

	for (i = count = 0; info_strings[i] != 0; i++)
	{
		if (info_strings[i] == '\r' || info_strings[i] == '\n')
		{
			if (newline_char == info_strings[i] || newline_char == -1)
			{
				newline_char = info_strings[i];
				count++;
			}
		}
	}

	if (!count)
	{
		Host_Error ("%s: no string lines found", __thisfunc__);
	}

	info_string_index = (int *)Hunk_AllocName ((count + 1)*sizeof(int), "info_string_index");

	for (i = count = start = 0; info_strings[i] != 0; i++)
	{
		if (info_strings[i] == '\r' || info_strings[i] == '\n')
		{
			if (newline_char == info_strings[i])
			{
				info_string_index[count] = start;
				start = i + 1;
				count++;
			}
			else
			{
				start++;
			}

			info_strings[i] = 0;
		}
	}

	info_string_count = count;
	Con_DPrintf("Read in %d objectives\n", count);
}

const char *CL_GetInfoString (int idx)
{
	/* The server can set any of the 64 objective bits, even with a
	 * shorter custom infolist. */
	if (idx < 0 || idx >= info_string_count)
		return "";
	return &info_strings[info_string_index[idx]];
}

