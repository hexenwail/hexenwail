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

typedef enum { HWCL_ABANDON, HWCL_CANCEL } hwcl_retirement_t;
extern void HWCL_RetireDownload (hwcl_transfer_t *transfer, hwcl_retirement_t why,
		hwcl_player_presentation_t *players);
extern int HWCL_TryDownloadProgress (hwcl_transfer_t *transfer, int reported,
		const char *status, sizebuf_t *message);

static void HWCL_RequestNextDownload (void);

_Static_assert(MAX_QPATH == 64, "Rust download path capacity");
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
	Host_Propagate (HWCL_TryDownloadProgress (&hwcl_transfer, hwcl_transfer.percent,
			"canceled", &hwcl_netchan.message));
	HWCL_DiscardDownload (HWCL_CANCEL);
}

extern int HWCL_TryPrecacheDownloads (const char names[][MAX_QPATH], int count,
		hwcl_dltype_t type, hwcl_transfer_t *transfer, sizebuf_t *message, int *requested);

static qboolean HWCL_StartNextPrecacheFile (hwcl_dltype_t type)
{
	int requested;
	qboolean models = type == hwcl_dl_model;

	Host_Propagate (HWCL_TryPrecacheDownloads (models ? hwcl_model_names : hwcl_sound_names,
			models ? hwcl_model_count : hwcl_sound_count, type, &hwcl_transfer,
			&hwcl_netchan.message, &requested));
	return requested;
}

typedef enum {
	HWCL_SOUNDLIST, HWCL_MODELLIST, HWCL_PRESPAWN, HWCL_BEGIN
} hwcl_signon_step_t;

extern int HWCL_TrySendSignon (sizebuf_t *message, hwcl_signon_step_t step, int server);
extern int HWCL_TryFinishModels (sizebuf_t *message, int server, const char *missing_world);

static void HWCL_SoundNextDownload (void)
{
	if (HWCL_StartNextPrecacheFile (hwcl_dl_sound))
		return;

	HWCL_CancelDownload ();
	HWCL_LoadSounds ();
	Host_Propagate (HWCL_TrySendSignon (&hwcl_netchan.message, HWCL_MODELLIST, hwcl_servercount));
}

static void HWCL_ModelNextDownload (void)
{
	const char *missing;

	if (HWCL_StartNextPrecacheFile (hwcl_dl_model))
		return;

	HWCL_CancelDownload ();
	missing = HWCL_LoadModels () ? NULL : hwcl_model_names[1];
	Host_Propagate (HWCL_TryFinishModels (&hwcl_netchan.message, hwcl_servercount, missing));
	if (missing)
		HWCL_Disconnect ();
}

extern int HWCL_TrySkinDownloads (const scoreboard_t *scores, const hwcl_player_presentation_t *players,
		hwcl_transfer_t *transfer, sizebuf_t *message, int *requested);

static void HWCL_SkinNextDownload (void)
{
	int requested;

	Host_Propagate (HWCL_TrySkinDownloads (cl.scores, hwcl_player_presentation,
			&hwcl_transfer, &hwcl_netchan.message, &requested));
	if (requested)
		return;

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
	HWCL_BLOCK_LIMIT, HWCL_BLOCK_MORE, HWCL_BLOCK_COMPLETE,
	HWCL_BLOCK_SHORT_HEADER, HWCL_BLOCK_OPEN_ERROR, HWCL_BLOCK_WRITE_ERROR
} hwcl_block_t;

typedef struct
{
	hwcl_block_t kind;
	int size, percent, payload;
	long total;
} hwcl_download_packet_t;

typedef enum { HWCL_STOP, HWCL_DISCONNECT, HWCL_SKIP, HWCL_INSTALL } hwcl_download_action_t;
extern int HWCL_TryCommitBlock (hwcl_transfer_t *transfer, hwcl_download_packet_t packet,
		size_t written, long limit, sizebuf_t *message, hwcl_download_action_t *action);

typedef enum { HWCL_INSTALLED, HWCL_PATH_ERROR, HWCL_EXISTS, HWCL_RENAME_ERROR } hwcl_install_t;
extern int HWCL_TryFinishDownload (hwcl_transfer_t *transfer, hwcl_install_t outcome,
		hwcl_player_presentation_t *players, sizebuf_t *message);

static void HWCL_ApplyDownload (hwcl_download_packet_t packet)
{
	char path[MAX_OSPATH];
	char final_path[MAX_OSPATH];
	hwcl_install_t outcome;
	hwcl_download_action_t action = HWCL_STOP;
	size_t written = 0;

	/* Preserve open-before-limit ordering, including temporary file cleanup. */
	if (!hwcl_download && (packet.kind == HWCL_BLOCK_MORE ||
			packet.kind == HWCL_BLOCK_COMPLETE || packet.kind == HWCL_BLOCK_LIMIT))
	{
		if (!HWCL_DownloadPath (path, sizeof(path), hwcl_transfer.tempname) ||
				FS_CreatePath (path) != 0 ||
				!(hwcl_download = fopen (path, "wb")))
			packet.kind = HWCL_BLOCK_OPEN_ERROR;
	}

	if (packet.kind == HWCL_BLOCK_MORE || packet.kind == HWCL_BLOCK_COMPLETE)
		written = fwrite (hw_net_message.data + packet.payload, 1, packet.size, hwcl_download);

	Host_Propagate (HWCL_TryCommitBlock (&hwcl_transfer, packet, written,
			HWCL_DOWNLOAD_MAX_BYTES, &hwcl_netchan.message, &action));
	switch (action)
	{
	case HWCL_STOP:
		return;
	case HWCL_DISCONNECT:
		HWCL_Disconnect ();
		return;
	case HWCL_SKIP:
		HWCL_DiscardDownload (HWCL_ABANDON);
		HWCL_RequestNextDownload ();
		return;
	case HWCL_INSTALL:
		break;
	}

	fclose (hwcl_download);
	hwcl_download = NULL;
	if (!HWCL_DownloadPath (path, sizeof(path), hwcl_transfer.tempname) ||
			!HWCL_DownloadPath (final_path, sizeof(final_path),
				hwcl_transfer.name))
		outcome = HWCL_PATH_ERROR;
	/* Avoid replacing a file that appeared while we downloaded. */
	else if (Sys_FileType (final_path) != FS_ENT_NONE)
		outcome = HWCL_EXISTS;
	else if (Sys_rename (path, final_path) != 0)
		outcome = HWCL_RENAME_ERROR;
	else
	{
		/* Loaded next under the same loading plaque's lookup batch. */
		FS_LookupBatchInvalidate ();
		outcome = HWCL_INSTALLED;
	}
	Host_Propagate (HWCL_TryFinishDownload (&hwcl_transfer, outcome,
			hwcl_player_presentation, &hwcl_netchan.message));
	if (outcome == HWCL_EXISTS || outcome == HWCL_RENAME_ERROR)
		Sys_unlink (path);
	HWCL_RequestNextDownload ();
}
