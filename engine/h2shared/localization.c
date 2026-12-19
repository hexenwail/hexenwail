/* localization.c -- the 2021 Quake rerelease's `$' strings in the Quake VM
 * (#1291).
 *
 * The rerelease's progs.dat prints keys such as "$qc_need_gold_key", and
 * the text lives in localization/loc_<language>.txt inside the rerelease's
 * QuakeEX.kpf, a zip beside its id1.  Ironwail (d5979e28, Quake/common.c
 * LOC_Init, LOC_Load, LOC_LoadFile, LOC_Language_f) loads the file once at
 * startup and on a `language' change (quake_language here); here a Quake PAK is mounted and
 * unmounted at runtime (#1176), so the table follows FS_QuakeGeneration and
 * is empty whenever no Quake mode is mounted.  An original id1 has no
 * QuakeEX.kpf, so its strings pass through unchanged, as in Ironwail.
 *
 * Where the file is looked for, in order:
 *  1. localization/loc_<language>.txt on the search path, as Ironwail's
 *     COM_LoadMallocFile (a gamedir can override the rerelease's text);
 *  2. QuakeEX.kpf in the folder above the mounted pak0's (the rerelease
 *     folder, which holds id1 and QuakeEX.kpf), then in the pak0's own
 *     folder.  Ironwail looks in its basedirs, which are that same rerelease
 *     folder, then in the Steam, GOG and Epic installs; here quake_path or
 *     the store search (quakestore.rs) has already picked the install.
 * Then loc_english.txt the same way, as LOC_Load falls back.
 *
 * GPL-2.0-or-later, as Ironwail is.
 */

#include "quakedef.h"
#include "loc_core.h"
#include "localization.h"
#if !defined(SERVERONLY)
#include "sdl_inc.h"
#endif

/* Ironwail's `language'.  Hexen II already has a `language' (0 or 1, the
 * gfx/language tables of cl_string.c, #919), so the rerelease's choice is
 * quake_language, with Ironwail's values and default. */
static void LOC_Language_f (cvar_t *var);
static cvar_t	quake_language = {"quake_language", "auto", CVAR_ARCHIVE};

static unsigned int	loc_generation;
static qboolean		loc_stale = true;

static const char *const knownlangs[][2] =
{
	{"",   "auto"},
	{"en", "english"},
	{"fr", "french"},
	{"de", "german"},
	{"it", "italian"},
	{"es", "spanish"},
};

static void LOC_Print (const char *fmt, ...)
{
	va_list	argptr;
	char	text[1024];

	va_start (argptr, fmt);
	q_vsnprintf (text, sizeof(text), fmt, argptr);
	va_end (argptr);
	Con_DPrintf ("%s", text);
}

/* Ironwail's LOC_GetSystemLanguage: the first preferred locale it knows. */
static const char *LOC_SystemLanguage (void)
{
#if !defined(SERVERONLY)
	int		i, n = 0;
	size_t		j;
	SDL_Locale	**prefs = SDL_GetPreferredLocales (&n);

	if (!prefs)
		return "english";
	for (i = 0; i < n; i++)
	{
		for (j = 1; j < sizeof(knownlangs) / sizeof(knownlangs[0]); j++)	/* 1: skip "auto" */
		{
			if (prefs[i]->language && !q_strcasecmp (prefs[i]->language, knownlangs[j][0]))
			{
				SDL_free (prefs);
				return knownlangs[j][1];
			}
		}
	}
	SDL_free (prefs);
#endif
	return "english";
}

/* QuakeEX.kpf beside the mounted id1: its parent first, then its own. */
static char *LOC_ReadKpf (const char *file)
{
	char	dir[MAX_OSPATH], path[MAX_OSPATH];
	char	*slash, *text;
	FILE	*f;
	int	up;

	for (up = 1; up >= 0; up--)
	{
		q_strlcpy (dir, FS_QuakePak (), sizeof(dir));
		slash = strrchr (dir, '/');
#ifdef _WIN32
		if (!slash || strrchr (dir, '\\') > slash)
			slash = strrchr (dir, '\\');
#endif
		if (!slash)
			continue;
		*slash = 0;			/* the pak0's folder: id1 */
		if (up)
		{
			slash = strrchr (dir, '/');
#ifdef _WIN32
			if (!slash || strrchr (dir, '\\') > slash)
				slash = strrchr (dir, '\\');
#endif
			if (!slash)
				continue;
			*slash = 0;		/* the folder above it */
		}
		if ((size_t) q_snprintf (path, sizeof(path), "%s/QuakeEX.kpf", dir) >= sizeof(path))
			continue;
		f = Sys_fopen (path, "rb");
		if (!f)
			continue;
		text = LOC_ReadZipEntry (f, file);
		fclose (f);
		if (text)
			return text;
		Con_DPrintf ("No %s in %s\n", file, path);
	}
	return NULL;
}

static qboolean LOC_LoadFile (const char *file)
{
	char	*text;
	int	count;

	text = (char *) FS_LoadMallocFile (file, NULL);
	if (!text)
		text = LOC_ReadKpf (file);
	if (!text)
		return false;
	count = LOC_ParseText (text);
	if (!count)
	{
		Con_Printf ("No localized strings in file '%s'\n", file);
		return false;
	}
	Con_DPrintf ("Loaded %d strings from '%s'\n", count, file);
	return true;
}

/* The table for what is mounted now: empty with no Quake mode or no file. */
static void LOC_Refresh (void)
{
	const char	*userlang;

	if (!loc_stale && loc_generation == FS_QuakeGeneration ())
		return;
	loc_stale = false;
	loc_generation = FS_QuakeGeneration ();
	LOC_ParseText (NULL);
	if (FS_QuakeMode () == FS_QUAKE_NONE || !FS_QuakePak ()[0])
		return;
	userlang = q_strcasecmp (quake_language.string, "auto") ? quake_language.string : LOC_SystemLanguage ();
	if (!LOC_LoadFile (va("localization/loc_%s.txt", userlang)))
		LOC_LoadFile ("localization/loc_english.txt");
}

static void LOC_Language_f (cvar_t *var)
{
	(void) var;
	loc_stale = true;
}

void LOC_Init (void)
{
	loc_print = LOC_Print;
	Cvar_RegisterVariable (&quake_language);
	Cvar_SetCallback (&quake_language, LOC_Language_f);
}

const char *LOC_GetString (const char *key)
{
	if (!key || key[0] != '$')
		return key;
	LOC_Refresh ();
	return LOC_Lookup (key);
}

qboolean LOC_HasPlaceholders (const char *str)
{
	LOC_Refresh ();
	return LOC_HasPlaceholdersIn (str) ? true : false;
}

size_t LOC_Format (const char *format, const char *(*getarg) (int idx, void *userdata),
		   void *userdata, char *out, size_t len)
{
	return LOC_FormatWith (format, getarg, userdata, out, len);
}
