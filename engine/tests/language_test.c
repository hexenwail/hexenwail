/* Exercise the client and shared loaders against small VFS layers. #904 */
#include <ctype.h>
#include "quakedef.h"

#define CHECK(expr) do { if (!(expr)) { \
	fprintf (stderr, "language:%d: %s\n", __LINE__, #expr); exit (1); \
} } while (0)

typedef struct {
	const char *name, *data;
	unsigned int path;
	long size;
} file_t;

static const char translated[] = "\xc0\xff\r\n\r\nEnd";
static file_t files[] = {
	{"strings.txt", "First\n\nLast\n", 1},
	{"puzzles.txt", "2\nlens Lens of Seeing\nkey Treasury Key\n", 1},
	{"infolist.txt", "Go\nReturn\n", 1},
	{"gfx/language/strings.txt", translated, 1},
	{"gfx/language/puzzles.txt", "2\r\nkey\tK \r\nlens \xfe Name", 1},
	{"gfx/language/infolist.txt", "\xfb\rEnd", 1},
	{"bundle/siege/strings.txt", "Bundled Siege^\n", 0},
	{"bundle/hw/strings.txt", "Bundled HW^\n", 0}
};
long fs_filesize;
char fs_gamedir_nopath[MAX_QPATH] = "data1";
unsigned int gameflags = GAME_REGISTERED;
static void *hunk[32];
static int blocks;

void *Hunk_AllocName (int size, const char *name)
{
	(void) name;
	CHECK (blocks < 32);
	hunk[blocks] = calloc (size, 1);
	CHECK (hunk[blocks]);
	return hunk[blocks++];
}

static void ClearMap (void)
{
	Host_ClearStrings ();
	CL_ClearStrings ();
	while (blocks)
		free (hunk[--blocks]);
}

static const char *Lookup (const char *name, unsigned int *path)
{
	size_t i;
	for (i = 0; i < sizeof(files)/sizeof(files[0]); i++)
	{
		file_t *f = &files[i];
		if (f->data && !strcmp (name, f->name))
		{
			if (path) *path = f->path;
			fs_filesize = f->size ? f->size : (long)strlen (f->data);
			return f->data;
		}
	}
	fs_filesize = -1;
	return NULL;
}

qboolean FS_FileExists (const char *name, unsigned int *path)
{
	return Lookup (name, path) != NULL;
}

byte *FS_LoadMallocFile (const char *name, unsigned int *path)
{
	const char *src = Lookup (name, path);
	byte *out;
	if (!src) return NULL;
	out = (byte *)malloc (fs_filesize + 1);
	CHECK (out);
	return (byte *)memcpy (out, src, fs_filesize + 1);
}

byte *FS_LoadHunkFile (const char *name, unsigned int *path)
{
	const char *src = Lookup (name, path);
	if (!src) return NULL;
	return (byte *)memcpy (Hunk_AllocName (fs_filesize + 1, name), src, fs_filesize + 1);
}

static const char *bundle;
const char *PR_BundleDir (void) { return bundle; }
unsigned int FS_GetPortalsPathID (void) { return 2; }
/* quakefs.rs's table, for the gamedirs this test switches to */
int FS_QuakeModeForGame (const char *dir)
{
	if (!strcmp (dir, "quake-pure")) return FS_QUAKE_PROGS;
	if (!strcmp (dir, "quake-cross")) return FS_QUAKE_CROSS;
	if (!strcmp (dir, "quake-maps")) return FS_QUAKE_MAPS;
	return FS_QUAKE_NONE;
}
unsigned int FS_GetGamedirPathID (void) { return 4; }
byte *FS_LoadHunkFileFromOSPath (const char *path) { return FS_LoadHunkFile (path, NULL); }
int q_strcasecmp (const char *a, const char *b)
{
	while (*a && tolower ((byte)*a) == tolower ((byte)*b)) { a++; b++; }
	return tolower ((byte)*a) - tolower ((byte)*b);
}
void Cvar_SetQuick (cvar_t *var, const char *s)
{
	var->string = s;
	var->value = var->integer = atoi (s);
}
void Host_Error (const char *fmt, ...)
{
	va_list args;
	va_start (args, fmt);
	vfprintf (stderr, fmt, args);
	va_end (args);
	exit (1);
}
void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	(void) flags;
	(void) fmt;
}

static void Map (void)
{
	ClearMap ();
	Host_LoadStrings ();
	CL_LoadPuzzleStrings ();
	CL_LoadInfoStrings ();
}

static void ExpectRoot (void)
{
	CHECK (host_string_count == 3 && !strcmp (Host_GetString (2), "Last"));
	CHECK (!strcmp (CL_FindPuzzleString ("key"), "Treasury Key"));
	CHECK (!strcmp (CL_GetInfoString (1), "Return"));
}

int main (void)
{
	static const char *bad[] = {NULL, "", "Too few\n\n", "A\n\nB\nC\n",
		"A\nB\n\n", "A\n\nB\tC\n", "A\r\n\nB\n", "\xef\xbb\xbf" "A\n\nB\n"};
	static const char *puzzles[] = {NULL, "2\nkey X\n", "1\nkey X\nlens Y\n",
		"2\nkey X\nkey Y\n", "2\nkey X\nnew Y\n", "2\nkey X\nlens \n"};
	const char *saved;
	char *preview;
	size_t i;

	Cvar_SetQuick (&cl_language, "0");
	Map ();
	ExpectRoot ();
	Cvar_SetQuick (&cl_language, "1");
	Map ();
	CHECK (host_string_count == 3 && !strcmp (Host_GetString (0), "\xc0\xff"));
	CHECK (!*Host_GetString (1) && !strcmp (Host_GetString (2), "End"));
	CHECK (!strcmp (CL_FindPuzzleString ("LENS"), "\xfe Name"));
	CHECK (!strcmp (CL_FindPuzzleString ("key"), "K"));
	CHECK (info_string_count == 2 && !strcmp (CL_GetInfoString (0), "\xfb"));
	CHECK (!strcmp (CL_GetInfoString (1), "End"));
	CHECK (!*CL_GetInfoString (-1) && !*CL_GetInfoString (63));

	/* Changing the setting or opening Maps cannot replace VM-held strings
	 * or mix in a different language at local client signon. */
	saved = Host_GetString (2);
	Cvar_SetQuick (&cl_language, "0");
	preview = CL_LoadGameStrings (true);
	CHECK (!strcmp (preview, files[0].data));
	free (preview);
	CL_LoadPuzzleStrings ();
	CHECK (!strcmp (CL_FindPuzzleString ("key"), "K"));
	CHECK (saved == Host_GetString (2) && !strcmp (saved, "End"));
	Map ();
	ExpectRoot ();
	Cvar_SetQuick (&cl_language, "1");
	preview = CL_LoadGameStrings (true);
	CHECK (!strcmp (preview, translated));
	free (preview);
	ExpectRoot ();

	for (i = 0; i < sizeof(bad)/sizeof(bad[0]); i++)
	{
		files[3].data = bad[i];
		Cvar_SetQuick (&cl_language, "1");
		Map ();
		ExpectRoot ();
		CHECK (cl_language.value == 0);
	}
	files[3].data = "A\n\nB\n\0extra";
	files[3].size = 11;
	Cvar_SetQuick (&cl_language, "1");
	Map ();
	ExpectRoot ();
	files[3].size = 0;
	files[3].data = translated;

	/* A mod's root beats the base game's otherwise compatible translation. */
	files[0].path = 4;
	Cvar_SetQuick (&cl_language, "1");
	Map ();
	ExpectRoot ();
	files[3].path = 4;
	Cvar_SetQuick (&cl_language, "1");
	Map ();
	CHECK (!strcmp (Host_GetString (2), "End"));
	CHECK (!strcmp (CL_GetInfoString (1), "Return"));
	CHECK (!strcmp (CL_FindPuzzleString ("key"), "Treasury Key"));

	files[4].path = files[5].path = 4;
	for (i = 0; i < sizeof(puzzles)/sizeof(puzzles[0]); i++)
	{
		files[4].data = puzzles[i];
		files[5].data = i ? "Short\n" : NULL;
		Map ();
		CHECK (cl_language.value == 1 && !strcmp (Host_GetString (2), "End"));
		CHECK (!strcmp (CL_FindPuzzleString ("lens"), "Lens of Seeing"));
		CHECK (!strcmp (CL_GetInfoString (0), "Go"));
	}
	ClearMap ();
	CHECK (!CL_FindPuzzleString ("lens") && !*CL_GetInfoString (0));
	/* An installed Siege table beats its bundle, which beats inherited
	 * HW. Never take a table from portals or data1 for indexed prints. */
	strcpy (fs_gamedir_nopath, "siege");
	bundle = "bundle";
	files[0].data = "Obituary^\n\nPickup\n";
	CHECK (Host_LoadHWStrings () && !strcmp (Host_GetString (0), "Obituary\n"));
	ClearMap ();
	files[0].path = 3;
	CHECK (Host_LoadHWStrings () && !strcmp (Host_GetString (0), "Bundled Siege\n"));
	ClearMap ();
	strcpy (fs_gamedir_nopath, "mod");
	CHECK (Host_LoadHWStrings () && !strcmp (Host_GetString (0), "Obituary\n"));
	ClearMap ();
	files[0].path = 2;
	CHECK (Host_LoadHWStrings () && !strcmp (Host_GetString (0), "Bundled HW\n"));
	ClearMap ();
	bundle = NULL;
	files[0].path = 1;
	CHECK (Host_LoadHWStrings () && !strcmp (Host_GetString (401), "Divine Intervention"));
	CHECK (!strcmp (Host_GetString (467), " suicides\n"));
	ClearMap ();
	strcpy (fs_gamedir_nopath, "Siege");
	files[0].path = 4;
	files[0].data = "unterminated";
	CHECK (Host_LoadHWStrings () && !strcmp (Host_GetString (401), "Revivification"));
	ClearMap ();
	strcpy (fs_gamedir_nopath, "data1");

	files[0].data = NULL;
	Cvar_SetQuick (&cl_language, "0");
	Host_LoadStrings ();
	CHECK (host_string_count == 409 && !strcmp (Host_GetString (0), "You need a bead of glass"));
	preview = CL_LoadGameStrings (true);
	CHECK (preview && strstr (preview, "You need a bead of glass"));
	free (preview);
	ClearMap ();
	Cvar_SetQuick (&cl_language, "1");
	Host_LoadStrings ();
	CHECK (host_string_count == 409 && cl_language.value == 0);
	ClearMap ();
	/* A Quake mode's gamedir sits on data1 alone, so it gets data1's built-in
	 * table too; before #1176 every map load there was a Host_Error. */
	Cvar_SetQuick (&cl_language, "0");
	strcpy (fs_gamedir_nopath, "quake-pure");
	Host_LoadStrings ();
	CHECK (host_string_count == 409 && !strcmp (Host_GetString (0), "You need a bead of glass"));
	ClearMap ();
	strcpy (fs_gamedir_nopath, "sot");	/* any other mod still needs its own */
	CHECK (!CL_LoadGameStrings (true));
	strcpy (fs_gamedir_nopath, "portals");
	CHECK (!CL_LoadGameStrings (true));
	gameflags |= GAME_PORTALS;
	files[2].data = NULL;
	Map ();
	CHECK (host_string_count == 562);
	CHECK (!strcmp (CL_GetInfoString (0), "Find the Hall of the Dead"));
	CHECK (!strcmp (CL_FindPuzzleString ("bell"), "Bell of Ghanta"));
	files[0].path = 1;
	files[0].data = "Base only\n";
	Map ();
	CHECK (host_string_count == 562);
	files[0].path = files[2].path = 2;
	files[0].data = "Expansion\n";
	files[2].data = "Custom objective\n";
	Map ();
	CHECK (!strcmp (Host_GetString (0), "Expansion"));
	CHECK (!strcmp (CL_GetInfoString (0), "Custom objective"));
	ClearMap ();
	files[0].data = NULL;
	strcpy (fs_gamedir_nopath, "data1");
	gameflags = GAME_DEMO;
	CHECK (!CL_LoadGameStrings (true));
	return 0;
}
