/*
 * HexenWorld signon file downloads.  Kept in its own translation unit so the
 * wire-facing half can be driven by scripts/hw_download_test.c, which supplies
 * its own stubs for the engine symbols below -- every path here parses data a
 * remote server chose, and a cooperative server never exercises the rejections.
 *
 * Textually included by cl_hw.c rather than
 * linked separately: the precache name tables and HWCL_LoadModels it calls are
 * file-static there, and publishing them to keep one subsystem testable would
 * widen more than it narrows.
 */

/*
 * Signon file downloads, ported from the original HexenWorld client's
 * CL_CheckOrDownloadFile / Sound_NextDownload / Model_NextDownload.
 *
 * Each precache list is walked before it is loaded; the first missing file
 * is requested with "download", hwsv answers with svc_download blocks that we
 * pull one at a time with "nextdl", and the walk resumes after the rename.
 * Files land in the current gamedir's userdir, which FS_AddGameDirectory put
 * on the searchpath as a loose directory, so the renamed file is found by the
 * very next lookup.
 */
/* hwsv serves one 1024-byte block per request and never states a total, so
 * without a ceiling a hostile server could fill the disk. */
#define HWCL_DOWNLOAD_MAX_BYTES	(64L * 1024L * 1024L)

typedef enum
{
	hwcl_dl_none,
	hwcl_dl_sound,
	hwcl_dl_model,
	hwcl_dl_skin
} hwcl_dltype_t;

static FILE *hwcl_download;
/* The list and cursor survive file retirement until the walk is canceled. */
typedef struct
{
	char name[MAX_QPATH], tempname[MAX_QPATH + 4];
	int percent;
	long bytes;
	hwcl_dltype_t list;
	int cursor;
} hwcl_transfer_t;
static hwcl_transfer_t hwcl_transfer;

typedef enum { HWCL_ABANDON, HWCL_CANCEL, HWCL_FINISH } hwcl_retirement_t;
extern void HWCL_RetireDownload (hwcl_transfer_t *transfer, hwcl_retirement_t why,
		hwcl_player_presentation_t *players);
extern void HWCL_DownloadProgress (hwcl_transfer_t *transfer, int reported,
		const char *status, char line[64], char plaque[64]);

static void HWCL_RequestNextDownload (void);

/* The console's transient-progress API replaces each update in both a terminal
 * and the graphical console without filling the log or scrollback.  Ten cells
 * keep the full line below the console's 38-column minimum, even at the 64 MB
 * limit. */
static void HWCL_PrintDownloadProgress (int percent, const char *status)
{
	char line[64], plaque[64];

	HWCL_DownloadProgress (&hwcl_transfer, percent, status, line, plaque);

	if (status)
	{
		/* A one-block file has no intermediate line to replace, but its
		 * successful completion is still useful confirmation. */
		if (!CON_EndProgress ("%s", line) && percent == 100)
			Con_Printf ("%s\n", line);
	}
	else
	{
		CON_Progressf ("%s", line);
		SCR_SetLoadingStatus ("%s", plaque);
	}
}

static void HWCL_EndDownloadProgress (const char *status)
{
	HWCL_PrintDownloadProgress (hwcl_transfer.percent, status);
}

/* The name comes off the wire and becomes a path under the userdir. */
_Static_assert(MAX_QPATH == 64, "HWCL_BuildDownloadRequest path capacity");
extern size_t HWCL_DownloadNameLength (const char *name);
extern void HWCL_BuildDownloadRequest (const char *name, size_t len,
		hwcl_transfer_t *transfer, char *command);

static qboolean HWCL_DownloadPath (char *buf, size_t size, const char *name)
{
	int err = 0;

	FS_MakePath_BUF (FS_USERDIR, &err, buf, size, name);
	return !err;
}

static void HWCL_DiscardDownload (hwcl_retirement_t why)
{
	char path[MAX_OSPATH];

	if (hwcl_download)
	{
		fclose (hwcl_download);
		hwcl_download = NULL;
		if (HWCL_DownloadPath (path, sizeof(path), hwcl_transfer.tempname))
			Sys_unlink (path);
	}
	HWCL_RetireDownload (&hwcl_transfer, why, hwcl_player_presentation);
}

static void HWCL_CancelDownload (void)
{
	HWCL_EndDownloadProgress ("canceled");
	HWCL_DiscardDownload (HWCL_CANCEL);
}

/* True when the file is present (or must not be fetched); false once a
 * download has been requested, in which case the caller waits for it. */
static qboolean HWCL_CheckOrDownloadFile (const char *filename)
{
	char command[MAX_QPATH + sizeof("download ") - 1];
	size_t len = HWCL_DownloadNameLength (filename);

	if (!len)
	{
		Con_Printf ("Refusing to download unsafe path %s\n", filename);
		return true;
	}
	if (FS_FileExists (filename, NULL))
		return true;

	HWCL_BuildDownloadRequest (filename, len, &hwcl_transfer, command);
	Con_Printf ("Downloading %s...\n", hwcl_transfer.name);
	/* The plaque stays up: its status line shows the transfer, and every
	 * change to that line restarts the "load timeout" (GitHub #571). */
	SCR_SetLoadingStatus ("Downloading %s", hwcl_transfer.name);
	HWCL_StringCmd (command);
	return false;
}

extern const char *HWCL_NextPrecacheFile (const char names[][MAX_QPATH], int count,
		hwcl_dltype_t type, hwcl_transfer_t *transfer, char *sound);

/* Yield to the filesystem only after the cursor has advanced past the file. */
static qboolean HWCL_StartNextPrecacheFile (hwcl_dltype_t type)
{
	char sound[MAX_QPATH + sizeof("sound/") - 1];
	const char *name;
	qboolean models = type == hwcl_dl_model;

	while ((name = HWCL_NextPrecacheFile (models ? hwcl_model_names : hwcl_sound_names,
			models ? hwcl_model_count : hwcl_sound_count, type, &hwcl_transfer, sound)))
	{
		if (!HWCL_CheckOrDownloadFile (name))
			return true;
	}
	return false;
}

typedef enum {
	HWCL_SOUNDLIST, HWCL_MODELLIST, HWCL_PRESPAWN, HWCL_BEGIN
} hwcl_signon_step_t;

extern void HWCL_BuildSignon (char reply[40], hwcl_signon_step_t step, int server, int offset);

static void HWCL_SendSignon (hwcl_signon_step_t step)
{
	char reply[40];

	HWCL_BuildSignon (reply, step, hwcl_servercount, 0);
	HWCL_StringCmd (reply);
}

static void HWCL_SoundNextDownload (void)
{
	if (HWCL_StartNextPrecacheFile (hwcl_dl_sound))
		return;

	HWCL_CancelDownload ();
	HWCL_LoadSounds ();
	SCR_SetLoadingStatus ("Receiving model list");
	HWCL_SendSignon (HWCL_MODELLIST);
}

static void HWCL_ModelNextDownload (void)
{
	if (HWCL_StartNextPrecacheFile (hwcl_dl_model))
		return;

	HWCL_CancelDownload ();
	if (!HWCL_LoadModels ())
	{
		/* Everything else is optional (a portals-less install is legal), but
		 * signon with no world leaves nothing to draw or collide against. */
		Con_Printf ("\nHexenWorld: the map %s could not be found or "
				"downloaded (gamedir %s).  Disconnecting.\n"
				"Install hw/pak4.pak and the server's mod assets under %s (or %s).\n\n",
				hwcl_model_names[1][0] ? hwcl_model_names[1] : "(none)",
				fs_gamedir_nopath, FS_GetBasedir (), FS_GetUserbase ());
		HWCL_Disconnect ();
		return;
	}
	Con_Printf ("HexenWorld precache lists received; requesting signon.\n");
	SCR_SetLoadingStatus ("Receiving world state");
	HWCL_SendSignon (HWCL_PRESPAWN);
}

extern int HWCL_NextSkinFile (const scoreboard_t *scores, const hwcl_player_presentation_t *players,
		hwcl_transfer_t *transfer, char *path);

/* svc_stufftext "skins" follows the model list during signon.  Keep skin
 * fetches in the existing download walker: HWCL_CheckOrDownloadFile remains
 * the single path validator, size limiter, and atomic-rename implementation. */
static void HWCL_SkinNextDownload (void)
{
	char path[MAX_QPATH + sizeof("skins/.pcx") - 1] = {0};

	if (hwcl_transfer.cursor == 0)
		Con_Printf ("Checking HexenWorld player skins...\n");
	SCR_SetLoadingStatus ("Checking player skins");
	while (HWCL_NextSkinFile (cl.scores, hwcl_player_presentation, &hwcl_transfer, path))
	{
		if (!HWCL_CheckOrDownloadFile (path))
			return;
	}

	HWCL_CancelDownload ();
	HWCL_FinishSignon ();
}

static void HWCL_RequestNextDownload (void)
{
	switch (hwcl_transfer.list)
	{
	case hwcl_dl_sound:
		HWCL_SoundNextDownload ();
		break;
	case hwcl_dl_model:
		HWCL_ModelNextDownload ();
		break;
	case hwcl_dl_skin:
		HWCL_SkinNextDownload ();
		break;
	case hwcl_dl_none:
	default:
		break;
	}
}

typedef enum
{
	HWCL_BLOCK_IGNORE, HWCL_BLOCK_REFUSED, HWCL_BLOCK_OVERRUN, HWCL_BLOCK_EMPTY,
	HWCL_BLOCK_LIMIT, HWCL_BLOCK_MORE, HWCL_BLOCK_COMPLETE
} hwcl_block_t;

typedef struct
{
	hwcl_block_t kind;
	int size, percent, payload;
	long total;
} hwcl_download_packet_t;

extern hwcl_download_packet_t HWCL_DownloadBlock (const hwcl_transfer_t *transfer,
		int packet_size, long limit);

static void HWCL_ParseDownload (void)
{
	char path[MAX_OSPATH];
	char final_path[MAX_OSPATH];
	hwcl_download_packet_t packet = HWCL_DownloadBlock (&hwcl_transfer,
			hw_net_message.cursize, HWCL_DOWNLOAD_MAX_BYTES);
	hwcl_block_t block = packet.kind;

	if (msg_badread)
	{
		HWCL_EndDownloadProgress ("failed");
		return;
	}

	if (block == HWCL_BLOCK_IGNORE)
		return;
	if (block == HWCL_BLOCK_REFUSED)
	{
		HWCL_EndDownloadProgress ("failed");
		Con_Printf ("Server cannot send %s.\n", hwcl_transfer.name);
		HWCL_DiscardDownload (HWCL_ABANDON);
		HWCL_RequestNextDownload ();
		return;
	}

	if (block == HWCL_BLOCK_OVERRUN)
	{
		HWCL_EndDownloadProgress ("failed");
		Con_Printf ("HexenWorld download block overruns its packet.\n");
		HWCL_Disconnect ();
		return;
	}

	if (block == HWCL_BLOCK_EMPTY)
	{
		HWCL_EndDownloadProgress ("failed");
		Con_Printf ("Server sent an empty %s; skipping it.\n",
				hwcl_transfer.name);
		HWCL_DiscardDownload (HWCL_ABANDON);
		HWCL_RequestNextDownload ();
		return;
	}

	if (!hwcl_download)
	{
		if (!HWCL_DownloadPath (path, sizeof(path), hwcl_transfer.tempname) ||
				FS_CreatePath (path) != 0 ||
				!(hwcl_download = fopen (path, "wb")))
		{
			HWCL_EndDownloadProgress ("failed");
			Con_Printf ("Unable to open %s for writing.\n",
					hwcl_transfer.tempname);
			HWCL_DiscardDownload (HWCL_ABANDON);
			HWCL_RequestNextDownload ();
			return;
		}
	}

	if (block == HWCL_BLOCK_LIMIT)
	{
		HWCL_EndDownloadProgress ("failed");
		Con_Printf ("%s exceeds the %ld MB download limit; abandoned.\n",
				hwcl_transfer.name, HWCL_DOWNLOAD_MAX_BYTES / (1024L * 1024L));
		HWCL_DiscardDownload (HWCL_ABANDON);
		HWCL_RequestNextDownload ();
		return;
	}

	if (fwrite (hw_net_message.data + packet.payload, 1, packet.size, hwcl_download)
			!= (size_t)packet.size)
	{
		HWCL_EndDownloadProgress ("failed");
		Con_Printf ("Write error while downloading %s.\n", hwcl_transfer.name);
		HWCL_DiscardDownload (HWCL_ABANDON);
		HWCL_RequestNextDownload ();
		return;
	}
	hwcl_transfer.bytes = packet.total;

	if (block == HWCL_BLOCK_MORE)
	{
		HWCL_PrintDownloadProgress (packet.percent, NULL);
		HWCL_StringCmd ("nextdl");
		return;
	}

	fclose (hwcl_download);
	hwcl_download = NULL;
	if (!HWCL_DownloadPath (path, sizeof(path), hwcl_transfer.tempname) ||
			!HWCL_DownloadPath (final_path, sizeof(final_path),
				hwcl_transfer.name))
	{
		HWCL_EndDownloadProgress ("failed");
		Con_Printf ("Download path for %s is too long.\n", hwcl_transfer.name);
	}
	/* rename() replaces on POSIX and Sys_rename replaces on Windows too, so
	 * test first: a file that appeared while we downloaded is never
	 * clobbered. */
	else if (Sys_FileType (final_path) != FS_ENT_NONE)
	{
		HWCL_EndDownloadProgress ("failed");
		Con_Printf ("%s already exists; discarding the download.\n",
				hwcl_transfer.name);
		Sys_unlink (path);
	}
	else if (Sys_rename (path, final_path) != 0)
	{
		HWCL_EndDownloadProgress ("failed");
		Con_Printf ("Failed to rename %s.\n", hwcl_transfer.tempname);
		Sys_unlink (path);
	}
	else
	{
		/* Loaded next under the same loading plaque's lookup batch. */
		FS_LookupBatchInvalidate ();
		HWCL_PrintDownloadProgress (100, "complete");
	}
	HWCL_RetireDownload (&hwcl_transfer, HWCL_FINISH, hwcl_player_presentation);
	HWCL_RequestNextDownload ();
}
