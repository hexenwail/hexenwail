/*
 * Unit tests for the HexenWorld signon download parser
 * (engine/hexen2/cl_hw_download.inc).
 *
 * Everything under test consumes data a remote HexenWorld server chose: the
 * file name, the block length, the percent byte.  scripts/hw-smoke.sh proves
 * the cooperative path works against a real hwsv, and a cooperative server is
 * exactly what never produces a device name, a negative length, an unsolicited
 * block or a percent byte that overflowed.  Those are the paths here.
 *
 * The .inc is textually included, so the file-static functions are reachable
 * without publishing them. The shipping MSG and download readers consume
 * each packet. FS/Sys stubs use a real temp directory for rename, unlink
 * and already-exists paths.
 *
 * Build and run:
 *     nix develop -c bash scripts/check-rust-hw-movevars.sh
 * Exit status 0 on pass, 1 on any failed assertion.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <limits.h>
#include <errno.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>

/* ------------------------------------------------------------------ */
/* engine types and constants the .inc expects                         */
/* ------------------------------------------------------------------ */

typedef int qboolean;
#define true	1
#define false	0

#define MAX_QPATH	64
#define MAX_OSPATH	256
#define MAX_MODELS	256
#define MAX_SOUNDS	256

#define FS_USERDIR	1
#define FS_ENT_NONE	0
#define FS_ENT_FILE	1
#define FS_ENT_DIRECTORY 2

typedef unsigned char byte;

#include "../engine/h2shared/sizebuf.h"
#include "../engine/h2shared/msg_io.h"

/* ------------------------------------------------------------------ */
/* recorded side effects                                               */
/* ------------------------------------------------------------------ */

static char	rec_console[16384];
static byte reliable[2048];
static struct { sizebuf_t message; } hwcl_netchan;

void Sys_Error (const char *fmt, ...)
{
	va_list ap;
	va_start (ap, fmt);
	vfprintf (stderr, fmt, ap);
	va_end (ap);
	abort ();
}

void CON_Printf (unsigned flags, const char *fmt, ...)
{
	(void)flags;
	Sys_Error ("unexpected reliable buffer diagnostic: %s", fmt);
}
static int	rec_disconnects;
/* The loading plaque's line, last set.  64 bytes, as scr_loadstatus in
 * engine/h2shared/scr_loading.inc: what does not fit is cut there too. */
static char	rec_status[64];
static int	rec_status_sets;
static int	rec_loadmodels_calls;
static int	rec_loadsounds_calls;
static int	rec_signon_finishes;
static qboolean	rec_progress_active;
static qboolean	rec_progress_needs_separator;
static qboolean	stub_loadmodels_result = true;

static char	testdir[MAX_OSPATH];
static int	stub_makepath_fail;	/* force FS_MakePath_BUF to report overflow */
static int	stub_fs_fileexists;	/* what FS_FileExists claims */
static int	rec_renames;		/* successful Sys_rename calls */
static int	rec_invalidates;	/* FS_LookupBatchInvalidate calls */
static int	rec_invalidate_renames;	/* rec_renames at the last of them */

static void rec_reset (void)
{
	rec_console[0] = 0;
	hwcl_netchan.message = (sizebuf_t){ .data = reliable, .maxsize = sizeof(reliable) };
	rec_disconnects = 0;
	rec_status[0] = 0;
	rec_status_sets = 0;
	rec_loadmodels_calls = 0;
	rec_loadsounds_calls = 0;
	rec_signon_finishes = 0;
	rec_progress_active = false;
	rec_progress_needs_separator = false;
	stub_loadmodels_result = true;
	stub_makepath_fail = 0;
	stub_fs_fileexists = 0;
	rec_renames = 0;
	rec_invalidates = 0;
	rec_invalidate_renames = 0;
}

static qboolean console_said (const char *needle)
{
	return strstr (rec_console, needle) != NULL;
}

static int command_count (const char *needle)
{
	int matches = 0;
	const byte *end = reliable + hwcl_netchan.message.cursize;
	for (const byte *p = reliable; p < end; )
	{
		if (*p++ != 4 || !memchr (p, 0, end - p))
			Sys_Error ("malformed reliable string command");
		if (!needle || strstr ((const char *)p, needle))
			matches++;
		p += strlen ((const char *)p) + 1;
	}
	return matches;
}

static qboolean sent_cmd (const char *needle)
{
	return command_count (needle) != 0;
}

static int count_char (const char *text, char needle)
{
	int count = 0;

	for ( ; *text; text++)
		if (*text == needle)
			count++;
	return count;
}

/* ------------------------------------------------------------------ */
/* engine stubs                                                        */
/* ------------------------------------------------------------------ */

static size_t q_strlcpy (char *dst, const char *src, size_t siz)
{
	size_t len = strlen (src);

	if (siz)
	{
		size_t n = (len >= siz) ? siz - 1 : len;
		memcpy (dst, src, n);
		dst[n] = 0;
	}
	return len;
}

int q_snprintf (char *str, size_t size, const char *fmt, ...)
{
	va_list	ap;
	int	n;

	va_start (ap, fmt);
	n = vsnprintf (str, size, fmt, ap);
	va_end (ap);
	return n;
}

static void rec_console_append (const char *text)
{
	if (strlen (rec_console) + strlen (text) < sizeof(rec_console))
		strcat (rec_console, text);
}

static void Con_Printf (const char *fmt, ...)
{
	char	line[1024];
	va_list	ap;
	qboolean interrupted = false;
	size_t	len;

	if (rec_progress_active)
	{
		rec_console_append ("\n");
		rec_progress_active = false;
		interrupted = true;
	}
	va_start (ap, fmt);
	vsnprintf (line, sizeof(line), fmt, ap);
	va_end (ap);
	rec_console_append (line);
	if (interrupted || rec_progress_needs_separator)
	{
		len = strlen (line);
		if (len != 0)
			rec_progress_needs_separator =
				(line[len - 1] != '\n' && line[len - 1] != '\r');
		else if (interrupted)
			rec_progress_needs_separator = false;
	}
}

static void CON_Progressf (const char *fmt, ...)
{
	char	line[1024];
	va_list	ap;

	if (!rec_progress_active && rec_progress_needs_separator)
	{
		rec_console_append ("\n");
		rec_progress_needs_separator = false;
	}
	va_start (ap, fmt);
	vsnprintf (line, sizeof(line), fmt, ap);
	va_end (ap);
	rec_console_append (line);
	rec_console_append ("\r");
	rec_progress_active = true;
}

static qboolean CON_EndProgress (const char *fmt, ...)
{
	char	line[1024];
	va_list	ap;

	if (!rec_progress_active)
		return false;
	va_start (ap, fmt);
	vsnprintf (line, sizeof(line), fmt, ap);
	va_end (ap);
	rec_console_append (line);
	rec_console_append ("\n");
	rec_progress_active = false;
	rec_progress_needs_separator = false;
	return true;
}

#define Con_DPrintf Con_Printf

/* The walk keeps the loading plaque up and reports on its status line
 * (GitHub #571), so there is deliberately no SCR_EndLoadingPlaque stub: a
 * walk that drops the plaque again does not build. */
static void SCR_SetLoadingStatus (const char *fmt, ...)
{
	va_list	ap;

	va_start (ap, fmt);
	vsnprintf (rec_status, sizeof(rec_status), fmt, ap);
	va_end (ap);
	rec_status_sets++;
}

static int cancel_request;

int Cmd_TryInvoke (void (*callback)(void))
{
	if (cancel_request == 4) return 3;
	callback ();
	return 0;
}

int Host_TryPacketPrint (const char *text)
{
	if (cancel_request == 1 || cancel_request == 10) return 3;
	Con_Printf ("%s", text);
	return 0;
}

int Host_TryDownloadProgress (const char *text, int *ended)
{
	if (cancel_request == 1) return 3;
	if (ended) *ended = CON_EndProgress ("%s", text);
	else CON_Progressf ("%s", text);
	return 0;
}

int Host_TryLoadingStatus (const char *text)
{
	if (cancel_request == 2) return 3;
	SCR_SetLoadingStatus ("%s", text);
	return 0;
}

static void Host_Propagate (int status)
{
	if (status) Sys_Error ("unexpected host exit %d", status);
}

static void HWCL_Disconnect (void) { rec_disconnects++; }

char fs_gamedir_nopath[MAX_QPATH] = "hw";
const char *FS_GetBasedir (void) { return "/basedir"; }
const char *FS_GetUserbase (void) { return "/userbase"; }

static char *FS_MakePath_BUF (int base, int *error, char *buf, size_t siz, const char *path)
{
	int	n;

	(void) base;
	if (stub_makepath_fail)
	{
		if (error) *error = 1;
		return buf;
	}
	n = snprintf (buf, siz, "%s/%s", testdir, path);
	if (error)
		*error = (n < 0 || (size_t)n >= siz);
	return buf;
}

static int file_probes;
int Host_TryHWFileExists (const char *filename, int *found)
{
	(void) filename;
	file_probes++;
	if (cancel_request == 3) return 3;
	*found = stub_fs_fileexists;
	return 0;
}

/* Real mkdir -p, so a nested "maps/x.bsp" actually gets its directory. */
static int FS_CreatePath (char *path)
{
	char	work[MAX_OSPATH];
	char	*p;

	q_strlcpy (work, path, sizeof(work));
	for (p = work + 1; *p; p++)
	{
		if (*p != '/')
			continue;
		*p = 0;
		if (mkdir (work, 0777) != 0 && errno != EEXIST)
			return -1;
		*p = '/';
	}
	return 0;
}

int Sys_unlink (const char *path) { return unlink (path); }
int Sys_rename (const char *oldp, const char *newp)
{
	int r = rename (oldp, newp);

	if (r == 0)
		rec_renames++;
	return r;
}

/* A finished download restarts the loading plaque's lookup batch, so the
 * precache that follows finds the file (#1225).  Records when it ran. */
void FS_LookupBatchInvalidate (void)
{
	rec_invalidates++;
	rec_invalidate_renames = rec_renames;
}

int Sys_FileType (const char *path)
{
	struct stat st;

	if (stat (path, &st) != 0)
		return FS_ENT_NONE;
	return S_ISDIR(st.st_mode) ? FS_ENT_DIRECTORY : FS_ENT_FILE;
}

sizebuf_t net_message;
static byte msg_buffer[70000];
static sizebuf_t hw_net_message = { .data = msg_buffer, .maxsize = sizeof(msg_buffer) };

/* ------------------------------------------------------------------ */
/* precache tables the walk reads                                      */
/* ------------------------------------------------------------------ */

static char	hwcl_model_names[MAX_MODELS][MAX_QPATH];
static char	hwcl_sound_names[MAX_SOUNDS][MAX_QPATH];
static int	hwcl_model_count;
static int	hwcl_sound_count;
static int	hwcl_servercount = 7;

static int HWCL_TryLoadPrecache (int models, const char **missing)
{
	if (cancel_request == 9) return 3;
	if (models)
	{
		rec_loadmodels_calls++;
		if (!stub_loadmodels_result) *missing = hwcl_model_names[1];
	}
	else
		rec_loadsounds_calls++;
	return 0;
}

/* Minimal HW player-presentation surface used by the skin download phase. */
#define HWCL_MAX_CLIENTS 32
/* Match the engine records consumed by the Rust skin cursor. */
typedef struct {
	char name[32];
	float entertime;
	int frags, colors;
	byte translations[64 * 256];
	float playerclass;
} scoreboard_t;
typedef struct { scoreboard_t *scores; } test_client_state_t;
typedef struct {
	char skin[MAX_QPATH];
	int playerclass, topcolor, bottomcolor;
	qboolean translation_dirty;
} hwcl_player_presentation_t;
static scoreboard_t test_scores[HWCL_MAX_CLIENTS];
static test_client_state_t cl = { test_scores };
static hwcl_player_presentation_t hwcl_player_presentation[HWCL_MAX_CLIENTS];

static int HWCL_TryFinishSignon (sizebuf_t *message, int server);

#include "../engine/hexen2/cl_hw_download.inc"

static int short_write;
int Host_TryHWWriteBlock (int offset, int size, int *written)
{
	if (cancel_request == 5) return 3;
	*written = HWCL_WriteBlock (offset, size - short_write);
	return 0;
}

int Host_TryHWInstallDownload (void)
{
	if (cancel_request == 6) return 3;
	HWCL_InstallDownload ();
	return 0;
}

int Host_TryHWRequestNextDownload (hwcl_dltype_t list)
{
	if (cancel_request == 7) return 3;
	HWCL_RequestNextDownload (list);
	return 0;
}

int Host_TryHWDisconnect (void)
{
	if (cancel_request == 8) return 3;
	HWCL_Disconnect ();
	return 0;
}

/* ------------------------------------------------------------------ */
/* harness                                                             */
/* ------------------------------------------------------------------ */

static int failures;
static int checks;

#define CHECK(cond, ...) do { \
		checks++; \
		if (!(cond)) { \
			failures++; \
			printf ("  FAIL %s:%d: ", __func__, __LINE__); \
			printf (__VA_ARGS__); \
			printf ("\n"); \
		} \
	} while (0)

static int HWCL_TryFinishSignon (sizebuf_t *message, int server)
{
	CHECK (message == &hwcl_netchan.message && server == hwcl_servercount,
		"skin completion lost the live signon destination");
	CHECK (!hwcl_download && hwcl_transfer.list == hwcl_dl_none && !hwcl_transfer.cursor,
		"signon ran before retiring the skin walk");
	rec_signon_finishes++;
	return cancel_request == 11 ? 3 : 0;
}

/* Put the client in "waiting for blocks of NAME" state without going through
 * the precache walk, which would need a whole server conversation. */
static void begin_download (const char *name)
{
	HWCL_CancelDownload ();
	hwcl_transfer.list = hwcl_dl_model;
	hwcl_transfer.cursor = 1;
	q_strlcpy (hwcl_transfer.name, name, sizeof(hwcl_transfer.name));
	q_snprintf (hwcl_transfer.tempname, sizeof(hwcl_transfer.tempname), "%s.tmp", name);
	hwcl_transfer.bytes = 0;
	/* One entry, already "present", so the walk that follows a finished or
	 * abandoned file terminates instead of asking for more. */
	memset (hwcl_model_names, 0, sizeof(hwcl_model_names));
	hwcl_model_count = 1;
}

extern int HWCL_TryDownloadBlock (hwcl_transfer_t *transfer, int packet_size,
		long limit, sizebuf_t *message, void (*cleanup)(void));

static int apply_block (void)
{
	return HWCL_TryDownloadBlock (&hwcl_transfer, hw_net_message.cursize,
			HWCL_DOWNLOAD_MAX_BYTES, &hwcl_netchan.message, HWCL_RemovePartialDownload);
}

/* Feed one svc_download body: size, percent, then payload bytes. */
static int try_feed_block (int size, int percent, const byte *payload, int payload_len)
{
	msg_buffer[0] = (byte)(size & 0xff);
	msg_buffer[1] = (byte)((size >> 8) & 0xff);
	msg_buffer[2] = (byte)percent;
	if (payload_len > 0)
		memcpy (msg_buffer + 3, payload, payload_len);
	hw_net_message.cursize = 3 + payload_len;
	MSG_BeginReadingFrom (&hw_net_message);
	int result = apply_block ();
	int length = (short)size;
	int consumed = length > 0 && length <= payload_len ? length : 0;
	CHECK (!msg_badread && msg_readcount == 3 + consumed,
		"block length %d, payload %d left cursor %d", length, payload_len, msg_readcount);
	return result;
}

static void feed_block (int size, int percent, const byte *payload, int payload_len)
{
	Host_Propagate (try_feed_block (size, percent, payload, payload_len));
}

static char *tmppath (const char *name)
{
	static char buf[MAX_OSPATH * 2];

	snprintf (buf, sizeof(buf), "%s/%s", testdir, name);
	return buf;
}

static qboolean exists (const char *name)
{
	return Sys_FileType (tmppath (name)) != FS_ENT_NONE;
}

static long filesize (const char *name)
{
	struct stat st;

	if (stat (tmppath (name), &st) != 0)
		return -1;
	return (long) st.st_size;
}

/* ================================================================== */
/* 1. name safety                                                      */
/* ================================================================== */

extern int HWCL_TryCheckDownload (const char *name, hwcl_transfer_t *transfer,
		sizebuf_t *message, int *requested);

/* True when the file is present (or must not be fetched); false once a
 * download has been requested, in which case the caller waits for it. */
static qboolean HWCL_CheckOrDownloadFile (const char *filename)
{
	int requested;

	Host_Propagate (HWCL_TryCheckDownload (filename, &hwcl_transfer,
			&hwcl_netchan.message, &requested));
	return !requested;
}

/* The length boundary, spelled out so both sides of it stay in step. */
#define NAME_LONGEST_OK	"maps/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.bsp"
#define NAME_TOO_LONG	"maps/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.bsp"

static void test_name_safety (void)
{
	static const char *const reject[] = {
		/* empty and over-long */
		"",
		NAME_TOO_LONG,
		/* traversal, in every position */
		"../etc/passwd",
		"maps/../../etc/passwd",
		"maps/..",
		"a/..b/c",		/* ".." as a substring is refused wholesale */
		/* absolute and leading-dot */
		"/etc/passwd",
		".hidden/x.bsp",
		"./maps/x.bsp",
		/* backslash anywhere: a separator on Windows */
		"maps\\x.bsp",
		"\\\\server\\share\\x.bsp",
		"maps/sub\\x.bsp",
		/* drive letters and the other Windows-illegal characters */
		"c:/windows/x.bsp",
		"maps/a<b.bsp", "maps/a>b.bsp", "maps/a\"b.bsp",
		"maps/a|b.bsp", "maps/a?b.bsp", "maps/a*b.bsp",
		/* control characters, including the classic NUL-adjacent ones */
		"maps/a\tb.bsp", "maps/a\nb.bsp", "maps/a\rb.bsp",
		"maps/a\x01" "b.bsp", "maps/a\x1f" "b.bsp", "maps/a\x7f" "b.bsp",
		/* trailing dot or space: Windows strips them, so the checked name
		 * is not the opened name */
		"maps/x.bsp.", "maps/x.bsp ", "maps./x.bsp", "maps /x.bsp",
		/* empty component */
		"maps//x.bsp", "/maps/x.bsp",
		/* no subdirectory at all */
		"pak9.pak", "config.cfg",
		/* Windows reserved devices, any case, any extension, any depth,
		 * and with the spaces Windows ignores before the extension */
		"maps/con", "maps/CON", "maps/Con.bsp", "maps/con.bsp.bsp",
		"maps/prn.wav", "maps/PRN", "maps/aux.mdl", "maps/AUX.bsp",
		"maps/nul", "maps/NUL.bsp", "maps/nUl.lmp",
		"maps/com1", "maps/COM1.bsp", "maps/com9.wav", "maps/lpt1",
		"maps/LPT9.bsp", "maps/Lpt3.mdl",
		"maps/con .bsp", "maps/COM1  .bsp",
		"con/x.bsp", "nul/sub/x.bsp",	/* device as a directory component */
		"sound/misc/LpT9  .old/talk.wav",
		NULL
	};
	static const char *const accept[] = {
		"maps/hwdm1.bsp",
		"maps/HWDM1.BSP",
		"sound/misc/talk.wav",
		"models/paladin.mdl",
		"progs/sub/dir/thing.mdl",
		"maps/come1.bsp",	/* "come" is not "com" + digit */
		"maps/console.bsp",	/* "console" is not "con" */
		"maps/com0.bsp",	/* COM0 is not a device */
		"maps/com10.bsp",	/* five characters, not COMn */
		"maps/nula.bsp",
		"maps/a.b.c.bsp",
		"maps/x-y_z.bsp",
		"maps/m\200ge.bsp",	/* legacy names are bytes, not UTF-8 */
		"sound/misc/.alt.wav",
		"maps/lpt0.bsp",
		NAME_LONGEST_OK,
		NULL
	};
	int i, requested;

	rec_reset ();
	stub_fs_fileexists = 1;
	file_probes = 0;
	for (i = 0; reject[i]; i++)
		CHECK (HWCL_CheckOrDownloadFile (reject[i]) && !file_probes,
			"accepted unsafe name \"%s\"", reject[i]);
	for (i = 0; accept[i]; i++)
		CHECK (HWCL_CheckOrDownloadFile (accept[i]) && file_probes == i + 1,
			"rejected legitimate name \"%s\"", accept[i]);

	/* MAX_QPATH-1 is the last accepted length; one more is refused.  Asserted
	 * on the fixtures themselves so a change to MAX_QPATH cannot quietly turn
	 * the boundary pair into two names on the same side of it. */
	CHECK (strlen (NAME_LONGEST_OK) == MAX_QPATH - 1,
		"length fixture is %d, not %d", (int) strlen (NAME_LONGEST_OK), MAX_QPATH - 1);
	CHECK (strlen (NAME_TOO_LONG) == MAX_QPATH,
		"over-long fixture is %d, not %d", (int) strlen (NAME_TOO_LONG), MAX_QPATH);

	/* An unsafe name must never reach the wire, and must not stall the walk:
	 * CheckOrDownloadFile reports "handled" so the caller moves on. */
	rec_reset ();
	HWCL_CancelDownload ();
	CHECK (HWCL_CheckOrDownloadFile ("maps/../../etc/passwd"),
		"unsafe name did not resolve as handled");
	CHECK (!sent_cmd ("download"), "requested an unsafe name from the server");
	CHECK (console_said ("Refusing to download unsafe path"),
		"unsafe name was refused silently");
	CHECK (hwcl_transfer.name[0] == 0, "unsafe name became the active download");

	stub_fs_fileexists = 1;
	CHECK (HWCL_CheckOrDownloadFile (NAME_LONGEST_OK), "cached file stalled the walk");
	CHECK (!command_count (NULL) && !hwcl_transfer.name[0] && !hwcl_transfer.tempname[0],
		"cached file started a transfer");
	stub_fs_fileexists = 0;
	cancel_request = 1;
	CHECK (HWCL_TryCheckDownload (NAME_TOO_LONG, &hwcl_transfer, &hwcl_netchan.message,
			&requested) == 3 && !requested && !hwcl_transfer.name[0] && !command_count (NULL),
		"cancelled refusal started a transfer");
	for (int stage = 1; stage <= 3; stage++)
	{
		rec_reset ();
		cancel_request = stage;
		CHECK (HWCL_TryCheckDownload (NAME_LONGEST_OK, &hwcl_transfer,
				&hwcl_netchan.message, &requested) == 3 && !requested, "lost request cancellation");
		CHECK (stage != 3 || (!hwcl_transfer.name[0] && !hwcl_transfer.tempname[0]),
			"cancelled lookup claimed transfer state");
		CHECK (!command_count (NULL) && !rec_status_sets, "canceled request escaped");
		CHECK (!!console_said ("Downloading " NAME_LONGEST_OK "...\n") == (cancel_request == 2),
			"out-of-order download announcement");
		cancel_request = 0;
		HWCL_CancelDownload ();
	}
	rec_reset ();
	CHECK (!HWCL_CheckOrDownloadFile (NAME_LONGEST_OK), "missing file was skipped");
	CHECK (!memcmp (rec_status, "Downloading " NAME_LONGEST_OK, sizeof(rec_status) - 1) &&
		!rec_status[sizeof(rec_status) - 1], "maximum-length plaque was not clipped and terminated");
	CHECK (command_count (NULL) == 1 && !strcmp ((const char *)reliable + 1, "download " NAME_LONGEST_OK),
		"maximum-length request was not sent intact");
	CHECK (!strcmp (hwcl_transfer.name, NAME_LONGEST_OK) &&
		!strcmp (hwcl_transfer.tempname, NAME_LONGEST_OK ".tmp"), "download paths were truncated");
	HWCL_CancelDownload ();

	rec_reset ();
	CHECK (!HWCL_CheckOrDownloadFile ("maps/m\200ge.bsp") &&
		!strcmp ((const char *)reliable + 1, "download maps/m\200ge.bsp") &&
		!strcmp (hwcl_transfer.tempname, "maps/m\200ge.bsp.tmp") &&
		!strcmp (rec_status, "Downloading maps/m\200ge.bsp"),
		"request staging changed a legacy filename byte");
	HWCL_CancelDownload ();

	rec_reset ();
	CHECK (HWCL_CheckOrDownloadFile (NAME_TOO_LONG NAME_TOO_LONG) &&
		!command_count (NULL) && strlen (rec_console) == 127 &&
		!memcmp (rec_console, "Refusing to download unsafe path " NAME_TOO_LONG NAME_TOO_LONG, 127),
		"overlong refusal did not preserve the clipped diagnostic");
}

/* ================================================================== */
/* 2. size field: negative, zero, oversized, packet overrun            */
/* ================================================================== */

static void test_download_errors (void)
{
	byte payload = 42;
	const byte final[] = {1, 2, 3, 4};

	rec_reset ();
	begin_download ("maps/open.bsp");
	stub_makepath_fail = 1;
	feed_block (1, 50, &payload, 1);
	stub_makepath_fail = 0;
	CHECK (console_said ("Unable to open maps/open.bsp.tmp for writing.") &&
		!hwcl_transfer.name[0] && rec_loadmodels_calls == 1, "open error did not resume walk");

	rec_reset ();
	begin_download ("maps/write.bsp");
	hwcl_download = fopen ("/dev/null", "rb");
	CHECK (hwcl_download != NULL, "cannot open write failure fixture");
	if (hwcl_download)
	{
		setbuf (hwcl_download, NULL);
		feed_block (1, 50, &payload, 1);
		CHECK (console_said ("Write error while downloading maps/write.bsp.") &&
			!hwcl_download && rec_loadmodels_calls == 1 && !sent_cmd ("nextdl"),
			"write failure did not abandon the file");
	}

	rec_reset ();
	begin_download ("maps/partial.bsp");
	hwcl_transfer.bytes = 8;
	cancel_request = 5;
	CHECK (try_feed_block (4, 100, final, sizeof(final)) == 3 &&
			hwcl_transfer.bytes == 8 && !hwcl_download && !sent_cmd ("nextdl"),
		"interrupted write advanced the transfer");
	cancel_request = 0;
	short_write = 1;
	cancel_request = 7;
	CHECK (try_feed_block (4, 100, final, sizeof(final)) == 3 &&
			!hwcl_transfer.bytes && !hwcl_download && !exists ("maps/partial.bsp.tmp") &&
			!hwcl_transfer.name[0] && hwcl_transfer.list == hwcl_dl_model && hwcl_transfer.cursor == 1 &&
			!sent_cmd ("nextdl") && console_said ("Write error while downloading maps/partial.bsp."),
		"interrupted resume after short write lost the next list position");
	cancel_request = 0;
	short_write = 0;
	HWCL_CancelDownload ();

	rec_reset ();
	begin_download ("maps/paused.bsp");
	cancel_request = 6;
	CHECK (try_feed_block (4, 100, final, sizeof(final)) == 3 &&
			hwcl_download && hwcl_transfer.bytes == 4 && !rec_loadmodels_calls &&
			!exists ("maps/paused.bsp"), "interrupted installation advanced the model walk");
	cancel_request = 0;
	HWCL_CancelDownload ();

	rec_reset ();
	begin_download ("maps/overrun.bsp");
	cancel_request = 8;
	CHECK (try_feed_block (4, 100, final, 3) == 3 &&
			console_said ("overruns its packet") && !rec_loadmodels_calls &&
			hwcl_transfer.name[0], "interrupted disconnect skipped the current file");
	cancel_request = 0;
	HWCL_CancelDownload ();

	rec_reset ();
	begin_download ("maps/abort.bsp");
	cancel_request = 1;
	CHECK (try_feed_block (-1, 0, NULL, 0) == 3 && !console_said ("Server cannot send") &&
		!strcmp (hwcl_transfer.name, "maps/abort.bsp"),
		"failure continued after progress cancellation");
	cancel_request = 0;
	feed_block (1, 50, (const byte *)"x", 1);
	cancel_request = 4;
	CHECK (try_feed_block (-1, 0, NULL, 0) == 3 &&
		console_said ("Server cannot send maps/abort.bsp.") && hwcl_download &&
		hwcl_transfer.bytes == 1 && exists ("maps/abort.bsp.tmp"),
		"interrupted skip lost the failure notice or partial file");
	cancel_request = 0;
	HWCL_CancelDownload ();
}

static void test_size_negative (void)
{
	rec_reset ();
	begin_download ("maps/gone.bsp");
	feed_block (-1, 0, NULL, 0);
	CHECK (console_said ("Server cannot send maps/gone.bsp"),
		"size -1 was not reported as a refusal");
	CHECK (hwcl_transfer.name[0] == 0, "size -1 left the download active");
	CHECK (!exists ("maps/gone.bsp.tmp"), "size -1 left a temp file behind");
	CHECK (rec_disconnects == 0, "size -1 dropped the connection");
	/* The walk continues: the one-entry model list finishes and asks to spawn. */
	CHECK (rec_loadmodels_calls == 1, "size -1 did not resume the precache walk");

	/* Any negative value, not just -1 (MSG_ReadShort sign-extends). */
	rec_reset ();
	begin_download ("maps/gone.bsp");
	feed_block (-32768, 0, NULL, 0);
	CHECK (rec_disconnects == 0, "size -32768 dropped the connection");
	CHECK (hwcl_transfer.name[0] == 0, "size -32768 left the download active");
}

static void test_size_zero (void)
{
	rec_reset ();
	begin_download ("maps/empty.bsp");
	feed_block (0, 0, NULL, 0);
	CHECK (console_said ("Server sent an empty maps/empty.bsp"),
		"an empty block was not reported");
	CHECK (!exists ("maps/empty.bsp"), "an empty block created the target file");
	CHECK (!exists ("maps/empty.bsp.tmp"), "an empty block left a temp file");
	CHECK (hwcl_transfer.name[0] == 0, "an empty block left the download active");
	CHECK (rec_disconnects == 0, "an empty block dropped the connection");

	/* percent 100 must not make an empty block count as a finished file. */
	rec_reset ();
	begin_download ("maps/empty.bsp");
	feed_block (0, 100, NULL, 0);
	CHECK (!exists ("maps/empty.bsp"), "an empty 100%% block created the target file");
}

static void test_packet_overrun (void)
{
	byte payload[64];

	memset (payload, 'A', sizeof(payload));

	/* Claims 4096 bytes, ships 64: the read would run off the packet. */
	rec_reset ();
	begin_download ("maps/lie.bsp");
	feed_block (4096, 50, payload, sizeof(payload));
	CHECK (!msg_badread && msg_readcount == 3, "overrun consumed the partial payload");
	CHECK (console_said ("overruns its packet"), "packet overrun was not reported");
	CHECK (rec_disconnects == 1, "packet overrun did not drop the connection");
	CHECK (msg_readcount == 3, "an overrun advanced past the header");
	CHECK (!exists ("maps/lie.bsp.tmp"), "packet overrun wrote a temp file");

	/* One byte over is still over. */
	rec_reset ();
	begin_download ("maps/lie.bsp");
	feed_block (sizeof(payload) + 1, 50, payload, sizeof(payload));
	CHECK (rec_disconnects == 1, "off-by-one overrun was accepted");

	/* Exactly the remaining bytes is legal and must be written. */
	rec_reset ();
	begin_download ("maps/exact.bsp");
	feed_block (sizeof(payload), 100, payload, sizeof(payload));
	CHECK (rec_disconnects == 0, "an exactly-sized block was rejected");
	CHECK (msg_readcount == 3 + (int) sizeof(payload), "completed payload consumed incorrectly");
	CHECK (filesize ("maps/exact.bsp") == (long) sizeof(payload),
		"an exactly-sized block did not land whole (got %ld)",
		filesize ("maps/exact.bsp"));
	unlink (tmppath ("maps/exact.bsp"));
}

/* ================================================================== */
/* 3. unsolicited blocks                                               */
/* ================================================================== */

static void test_unsolicited (void)
{
	byte payload[32];

	memset (payload, 'U', sizeof(payload));

	/* Nothing in progress at all. */
	rec_reset ();
	HWCL_CancelDownload ();
	memset (hwcl_model_names, 0, sizeof(hwcl_model_names));
	hwcl_model_count = 1;
	feed_block (sizeof(payload), 100, payload, sizeof(payload));
	CHECK (rec_disconnects == 0, "an unsolicited block dropped the connection");
	CHECK (msg_readcount == 3 + (int) sizeof(payload),
		"an unsolicited block was not consumed (readcount %d)", msg_readcount);
	CHECK (rec_loadmodels_calls == 0,
		"an unsolicited block drove the precache walk");

	/* A type is set but no name: the half-state left by an abandon. */
	rec_reset ();
	HWCL_CancelDownload ();
	hwcl_transfer.list = hwcl_dl_model;
	hwcl_transfer.name[0] = 0;
	feed_block (sizeof(payload), 100, payload, sizeof(payload));
	CHECK (msg_readcount == 3 + (int) sizeof(payload),
		"a nameless block was not consumed");
	CHECK (rec_loadmodels_calls == 0, "a nameless block drove the precache walk");

	/* size -1 with nothing in progress must also be a silent no-op. */
	rec_reset ();
	HWCL_CancelDownload ();
	feed_block (-1, 0, NULL, 0);
	CHECK (rec_disconnects == 0, "an unsolicited -1 dropped the connection");
	CHECK (rec_console[0] == 0, "an unsolicited -1 printed \"%s\"", rec_console);

	/* A truncated header is a bad read, not a parse. */
	rec_reset ();
	begin_download ("maps/x.bsp");
	for (int cut = 0; cut < 3; ++cut)
	{
		hw_net_message.cursize = cut;
		MSG_BeginReadingFrom (&hw_net_message);
		Host_Propagate (apply_block ());
		CHECK (msg_badread && msg_readcount == cut, "short header cursor at %d", cut);
	}
	CHECK (!exists ("maps/x.bsp.tmp"), "a truncated header opened a file");
}

/* ================================================================== */
/* 4. the 64 MB cap                                                    */
/* ================================================================== */

static void test_size_cap (void)
{
	byte payload[1024];

	memset (payload, 'C', sizeof(payload));

	CHECK (HWCL_DOWNLOAD_MAX_BYTES == 64L * 1024L * 1024L,
		"the cap moved: %ld", HWCL_DOWNLOAD_MAX_BYTES);

	rec_reset ();
	begin_download ("maps/limit.bsp");
	hwcl_transfer.bytes = HWCL_DOWNLOAD_MAX_BYTES;
	stub_makepath_fail = 1;
	feed_block (1, 50, payload, 1);
	stub_makepath_fail = 0;
	CHECK (console_said ("Unable to open maps/limit.bsp.tmp") && !console_said ("exceeds the"),
		"limit check took precedence over opening the temporary file");

	rec_reset ();
	begin_download ("maps/limit.bsp");
	hwcl_transfer.bytes = HWCL_DOWNLOAD_MAX_BYTES;
	cancel_request = 4;
	CHECK (try_feed_block (1, 50, payload, 1) == 3 &&
			hwcl_download && ftell (hwcl_download) == 0,
		"over-limit block must open the file without writing payload");
	cancel_request = 0;
	HWCL_CancelDownload ();

	/* Exactly at the cap is still accepted. */
	rec_reset ();
	begin_download ("maps/cap.bsp");
	feed_block (sizeof(payload), 50, payload, sizeof(payload));
	hwcl_transfer.bytes = HWCL_DOWNLOAD_MAX_BYTES - (long) sizeof(payload);
	feed_block (sizeof(payload), 50, payload, sizeof(payload));
	CHECK (!console_said ("exceeds the"), "a block landing exactly on the cap was refused");
	CHECK (hwcl_transfer.bytes == HWCL_DOWNLOAD_MAX_BYTES,
		"byte counter is %ld, expected %ld", hwcl_transfer.bytes,
		HWCL_DOWNLOAD_MAX_BYTES);

	/* One byte past it is not. */
	feed_block (1, 50, payload, 1);
	CHECK (msg_readcount == 4, "over-limit block left bytes in the message");
	CHECK (console_said ("exceeds the 64 MB download limit"),
		"passing the cap was not reported");
	CHECK (hwcl_transfer.name[0] == 0, "passing the cap left the download active");
	CHECK (!exists ("maps/cap.bsp"), "passing the cap renamed a partial file into place");
	CHECK (!exists ("maps/cap.bsp.tmp"), "passing the cap left a temp file");
	CHECK (rec_loadmodels_calls == 1, "passing the cap did not resume the walk");
	CHECK (rec_disconnects == 0, "passing the cap dropped the connection");

	/* The running total is a long on purpose.  Counted in an int, a server
	 * that kept feeding blocks would wrap the sum negative right here and
	 * sail straight past the cap. */
	CHECK (sizeof(hwcl_transfer.bytes) >= sizeof(long),
		"the byte counter is %d bytes, too narrow to hold the sum safely",
		(int) sizeof(hwcl_transfer.bytes));
	rec_reset ();
	begin_download ("maps/cap2.bsp");
	feed_block (sizeof(payload), 50, payload, sizeof(payload));
	hwcl_transfer.bytes = (long) INT_MAX;
	feed_block (sizeof(payload), 50, payload, sizeof(payload));
	CHECK (console_said ("exceeds the"), "a block at INT_MAX slipped under the cap");
	CHECK (!exists ("maps/cap2.bsp"), "a block at INT_MAX renamed a partial file");

	rec_reset ();
	begin_download ("maps/cap3.bsp");
	hwcl_transfer.bytes = LONG_MAX;
	feed_block (1, 100, payload, 1);
	CHECK (console_said ("exceeds the") && msg_readcount == 4,
		"byte ceiling wrapped at LONG_MAX");
}

/* ================================================================== */
/* 5. inline progress display                                          */
/* ================================================================== */

static void test_progress_display (void)
{
	byte payload[16];

	memset (payload, 'D', sizeof(payload));

	for (int stage = 1; stage <= 2; stage++)
	{
		rec_reset ();
		begin_download ("maps/progress.bsp");
		cancel_request = stage;
		CHECK (try_feed_block (sizeof(payload), 25, payload, sizeof(payload)) == 3 &&
				hwcl_transfer.bytes == 16,
			"lost progress cancellation at stage %d", cancel_request);
		CHECK (!hwcl_netchan.message.cursize && !rec_status_sets &&
			rec_progress_active == (cancel_request == 2), "nextdl escaped a canceled update");
		cancel_request = 0;
		HWCL_CancelDownload ();
	}

	/* Intermediate blocks rewrite one line.  The exact byte count changes
	 * even when integer percentage rounding leaves percent unchanged. */
	rec_reset ();
	begin_download ("maps/progress.bsp");
	feed_block (sizeof(payload), 25, payload, sizeof(payload));
	CHECK (hwcl_netchan.message.cursize == sizeof("\004nextdl") &&
		!memcmp (reliable, "\004nextdl", sizeof("\004nextdl")), "wrong nextdl framing");
	CHECK (console_said ("[==        ]  25% 16 B\r"),
		"first block did not print the expected progress line: %s", rec_console);
	CHECK (rec_progress_active, "progress line was not marked active");
	feed_block (sizeof(payload), 25, payload, sizeof(payload));
	CHECK (console_said ("[==        ]  25% 32 B\r"),
		"unchanged percent did not update the byte count: %s", rec_console);
	CHECK (!strcmp (rec_status, "Downloading 25% (0 KB) maps/progress.bsp"),
		"a block did not update the plaque's status: '%s'", rec_status);
	CHECK (count_char (rec_console, '\n') == 0,
		"intermediate progress added %d console-history lines",
		count_char (rec_console, '\n'));

	/* Values produced by hwsv's signed overflow must neither complete the
	 * file nor appear as nonsensical percentages. */
	feed_block (sizeof(payload), 185, payload, sizeof(payload));
	CHECK (!console_said ("185%"), "overflowed percent was shown to the user");
	CHECK (console_said ("25% 48 B\r"),
		"overflowed percent hid the trustworthy byte progress: %s", rec_console);
	feed_block (sizeof(payload), 12, payload, sizeof(payload));
	CHECK (console_said ("25% 64 B\r"), "regressing progress rewound the display");

	feed_block (sizeof(payload), 100, payload, sizeof(payload));
	CHECK (console_said ("[==========] 100% 80 B complete\n"),
		"completion did not finish the inline line: %s", rec_console);
	CHECK (!rec_progress_active, "completion left progress active");
	unlink (tmppath ("maps/progress.bsp"));

	/* A long name is what the 64-byte status line cuts, never the progress:
	 * a cut progress would freeze the line and stop restarting the load
	 * timeout. */
	rec_reset ();
	begin_download ("maps/a_rather_long_custom_map_name_from_some_mod_pack.bsp");
	feed_block (sizeof(payload), 40, payload, sizeof(payload));
	CHECK (!strcmp (rec_status, "Downloading 40% (0 KB) maps/a_rather_long_custom_map_name_from_"),
		"unexpected clipped progress plaque: '%s'", rec_status);
	for (int stage = 1; stage <= 4; stage += 3)
	{
		cancel_request = stage;
		CHECK (HWCL_TryCancelDownload (&hwcl_transfer, &hwcl_netchan.message,
				HWCL_RemovePartialDownload) == 3 && hwcl_download &&
				hwcl_transfer.bytes == (long)sizeof(payload) && hwcl_transfer.percent == 40 &&
				hwcl_transfer.list == hwcl_dl_model && exists (hwcl_transfer.tempname),
			"interrupted discard retired a live transfer at stage %d", stage);
	}
	cancel_request = 0;
	HWCL_CancelDownload ();

	rec_reset ();
	begin_download ("maps/regress.bsp");
	feed_block (sizeof(payload), 9, payload, sizeof(payload));
	CHECK (console_said ("[          ]   9% 16 B\r"), "new transfer inherited the previous bar");
	feed_block (sizeof(payload), 10, payload, sizeof(payload));
	CHECK (console_said ("[=         ]  10% 32 B\r"), "first cell did not fill at ten percent");
	feed_block (sizeof(payload), 2, payload, sizeof(payload));
	CHECK (console_said ("[=         ]  10% 48 B\r"), "regressing report rewound progress");
	CHECK (!strcmp (rec_status, "Downloading 10% (0 KB) maps/regress.bsp"),
		"plaque and console disagreed after regressing report");
	HWCL_CancelDownload ();

	/* Cancellation and failures replace the active line with a terminated
	 * status, rather than leaving a carriage-return line pending. */
	rec_reset ();
	begin_download ("maps/cancel.bsp");
	feed_block (sizeof(payload), 50, payload, sizeof(payload));
	HWCL_CancelDownload ();
	CHECK (console_said ("50% 16 B canceled\n"),
		"cancel did not terminate the progress line: %s", rec_console);
	CHECK (!rec_progress_active, "cancel left progress active");
	CHECK (!exists ("maps/cancel.bsp.tmp"), "cancel left the partial file");

	rec_reset ();
	begin_download ("maps/fail.bsp");
	feed_block (sizeof(payload), 50, payload, sizeof(payload));
	feed_block (-1, 0, NULL, 0);
	CHECK (console_said ("50% 16 B failed\n"),
		"server refusal did not terminate the progress line: %s", rec_console);
	CHECK (console_said ("Server cannot send maps/fail.bsp"),
		"server refusal lost its diagnostic");
	CHECK (!rec_progress_active, "failure left progress active");

	/* Unrelated output owns the line and makes a later cancellation stale. */
	rec_reset ();
	begin_download ("maps/interrupted.bsp");
	feed_block (sizeof(payload), 50, payload, sizeof(payload));
	Con_Printf ("server notice\n");
	CHECK (!rec_progress_active, "ordinary output did not abandon progress");
	HWCL_CancelDownload ();
	CHECK (!console_said ("canceled"),
		"cancel printed stale status after interleaved output: %s", rec_console);
	CHECK (console_said ("server notice\n"),
		"interleaved output was lost: %s", rec_console);

	/* An empty print must not clear the separator owed after unterminated
	 * interleaved output. */
	rec_reset ();
	begin_download ("maps/empty-print.bsp");
	feed_block (sizeof(payload), 25, payload, sizeof(payload));
	Con_Printf ("unterminated notice");
	Con_Printf ("");
	feed_block (sizeof(payload), 50, payload, sizeof(payload));
	CHECK (console_said ("unterminated notice\n[=====     ]  50% 32 B\r"),
		"empty print cleared the pending progress separator: %s", rec_console);
	HWCL_CancelDownload ();
}

/* ================================================================== */
/* 6. the percent guard (hwsv's int overflow past ~21.4 MB)            */
/* ================================================================== */

static void test_percent_guard (void)
{
	byte payload[16];

	memset (payload, 'P', sizeof(payload));

	/* hwsv computes percent as int downloadcount*100/size, which overflows
	 * once downloadcount passes INT_MAX/100 = 21474836 bytes and then sends
	 * arbitrary values mid-file.  Only exactly 100 may finish the file. */
	CHECK (INT_MAX / 100 == 21474836, "the overflow threshold moved: %d", INT_MAX / 100);

	{
		/* Post-overflow values a real hwsv emits, plus the neighbours of 100. */
		static const int midfile[] = { 0, 1, 50, 99, 101, 128, 185, 200, 255 };
		size_t i;

		for (i = 0; i < sizeof(midfile) / sizeof(midfile[0]); i++)
		{
			rec_reset ();
			begin_download ("maps/pct.bsp");
			feed_block (sizeof(payload), midfile[i], payload, sizeof(payload));
			CHECK (!exists ("maps/pct.bsp"),
				"percent %d renamed a truncated file into place", midfile[i]);
			CHECK (exists ("maps/pct.bsp.tmp"),
				"percent %d did not keep the partial file open", midfile[i]);
			CHECK (sent_cmd ("nextdl"),
				"percent %d did not ask for the next block", midfile[i]);
			CHECK (hwcl_transfer.name[0] != 0,
				"percent %d cleared the active download", midfile[i]);
			HWCL_CancelDownload ();
			CHECK (!exists ("maps/pct.bsp.tmp"),
				"percent %d: cancel did not remove the partial", midfile[i]);
		}
	}

	/* Exactly 100 finishes it. */
	rec_reset ();
	begin_download ("maps/pct.bsp");
	feed_block (sizeof(payload), 100, payload, sizeof(payload));
	CHECK (exists ("maps/pct.bsp"), "percent 100 did not complete the file");
	CHECK (console_said ("[==========] 100% 16 B complete\n"),
		"one-block completion was not printed: %s", rec_console);
	CHECK (!exists ("maps/pct.bsp.tmp"), "percent 100 left the temp file");
	CHECK (filesize ("maps/pct.bsp") == (long) sizeof(payload),
		"completed file is %ld bytes, expected %d",
		filesize ("maps/pct.bsp"), (int) sizeof(payload));
	CHECK (!sent_cmd ("nextdl"), "percent 100 asked for another block");
	CHECK (rec_invalidates == 1 && rec_invalidate_renames == 1,
		"a completed download did not invalidate the lookup batch after its rename "
		"(%d calls, %d renames before)", rec_invalidates, rec_invalidate_renames);
	unlink (tmppath ("maps/pct.bsp"));

	/* A multi-block file: only the block carrying 100 completes it, and the
	 * bytes accumulate in order. */
	rec_reset ();
	begin_download ("maps/multi.bsp");
	feed_block (sizeof(payload), 33, payload, sizeof(payload));
	feed_block (sizeof(payload), 66, payload, sizeof(payload));
	CHECK (!exists ("maps/multi.bsp"), "an intermediate block completed the file");
	feed_block (sizeof(payload), 100, payload, sizeof(payload));
	CHECK (filesize ("maps/multi.bsp") == 3 * (long) sizeof(payload),
		"multi-block file is %ld bytes, expected %d",
		filesize ("maps/multi.bsp"), 3 * (int) sizeof(payload));
	unlink (tmppath ("maps/multi.bsp"));
}

/* ================================================================== */
/* 7. the rename guard                                                 */
/* ================================================================== */

static void test_rename_guard (void)
{
	byte payload[8];
	FILE *f;
	char buf[64];
	char temp[MAX_OSPATH], target[MAX_OSPATH];

	memset (payload, 'N', sizeof(payload));

	/* A file that appeared while the download ran must never be clobbered. */
	rec_reset ();
	begin_download ("maps/pre.bsp");
	mkdir (tmppath ("maps"), 0777);
	f = fopen (tmppath ("maps/pre.bsp"), "wb");
	CHECK (f != NULL, "could not create the pre-existing fixture");
	if (f) { fputs ("ORIGINAL", f); fclose (f); }

	feed_block (sizeof(payload), 100, payload, sizeof(payload));
	CHECK (console_said ("maps/pre.bsp already exists"),
		"the already-exists case was not reported");
	CHECK (!exists ("maps/pre.bsp.tmp"), "the discarded download was not unlinked");
	f = fopen (tmppath ("maps/pre.bsp"), "rb");
	CHECK (f != NULL, "the pre-existing file disappeared");
	if (f)
	{
		size_t n = fread (buf, 1, sizeof(buf) - 1, f);
		buf[n] = 0;
		fclose (f);
		CHECK (!strcmp (buf, "ORIGINAL"), "the pre-existing file was overwritten: \"%s\"", buf);
	}
	CHECK (hwcl_transfer.name[0] == 0, "the discard left the download active");
	CHECK (rec_loadmodels_calls == 1, "the discard did not resume the walk");
	CHECK (rec_invalidates == 0, "a discarded download invalidated the lookup batch");
	unlink (tmppath ("maps/pre.bsp"));

	/* A directory sitting on the target name is also "exists": discard, do
	 * not try to rename a file onto a directory. */
	rec_reset ();
	begin_download ("maps/dir.bsp");
	mkdir (tmppath ("maps"), 0777);
	mkdir (tmppath ("maps/dir.bsp"), 0777);
	feed_block (sizeof(payload), 100, payload, sizeof(payload));
	CHECK (console_said ("already exists"), "a directory on the target name was not caught");
	CHECK (!exists ("maps/dir.bsp.tmp"), "the discarded download was not unlinked");
	rmdir (tmppath ("maps/dir.bsp"));

	/* Remove the source while the file is still open to force rename failure. */
	rec_reset ();
	begin_download ("maps/lost.bsp");
	feed_block (sizeof(payload), 50, payload, sizeof(payload));
	CHECK (!unlink (tmppath ("maps/lost.bsp.tmp")), "could not remove rename source");
	feed_block (sizeof(payload), 100, payload, sizeof(payload));
	CHECK (console_said ("Failed to rename maps/lost.bsp.tmp.\n") && !rec_invalidates &&
		!exists ("maps/lost.bsp") && !hwcl_transfer.name[0] && rec_loadmodels_calls == 1,
		"rename failure did not report the temporary name and resume the walk");

	rec_reset ();
	begin_download ("maps/interrupted.bsp");
	q_strlcpy (temp, tmppath (hwcl_transfer.tempname), sizeof(temp));
	q_strlcpy (target, tmppath (hwcl_transfer.name), sizeof(target));
	f = fopen (temp, "wb");
	CHECK (f != NULL, "could not create interrupted temporary file");
	if (f) fclose (f);
	f = fopen (target, "wb");
	CHECK (f != NULL, "could not create competing file");
	if (f) fclose (f);
	cancel_request = 1;
	CHECK (HWCL_TryFinishDownload (&hwcl_transfer, temp, target, hwcl_player_presentation,
		&hwcl_netchan.message) == 3 && !strcmp (hwcl_transfer.name, "maps/interrupted.bsp") &&
		exists ("maps/interrupted.bsp.tmp") && !rec_renames && !rec_invalidates,
		"aborted completion retired the transfer or discarded its file");
	cancel_request = 0;
	HWCL_CancelDownload ();
	unlink (temp);
	unlink (target);

	/* An over-long path is reported and must not leave the walk wedged. */
	rec_reset ();
	begin_download ("maps/long.bsp");
	feed_block (sizeof(payload), 50, payload, sizeof(payload));
	stub_makepath_fail = 1;
	feed_block (sizeof(payload), 100, payload, sizeof(payload));
	CHECK (console_said ("Download path for maps/long.bsp is too long"),
		"an unrepresentable path was not reported");
	CHECK (hwcl_transfer.name[0] == 0, "the path failure left the download active");
	CHECK (rec_loadmodels_calls == 1, "the path failure did not resume the walk");
	stub_makepath_fail = 0;
	unlink (tmppath ("maps/long.bsp.tmp"));
}

/* ================================================================== */
/* 8. the missing-world disconnect                                     */
/* ================================================================== */

static void test_missing_world (void)
{
	/* The world (model index 1) still absent after the walk is the one
	 * failure that cannot be shrugged off: there is nothing to draw. */
	rec_reset ();
	HWCL_CancelDownload ();
	memset (hwcl_model_names, 0, sizeof(hwcl_model_names));
	q_strlcpy (hwcl_model_names[1], "maps/nosuch.bsp", MAX_QPATH);
	hwcl_model_count = 2;
	stub_fs_fileexists = 1;		/* pretend it is on disk, so no request */
	stub_loadmodels_result = false;	/* but it will not load */
	HWCL_PrecacheNextDownload (hwcl_dl_model);
	CHECK (console_said ("\nHexenWorld: the map maps/nosuch.bsp could not be found or downloaded "
		"(gamedir hw).  Disconnecting.\nInstall hw/pak4.pak and the server's mod assets "
		"under /basedir (or /userbase).\n\n"), "incorrect missing world diagnostic: %s", rec_console);
	CHECK (rec_disconnects == 1, "a missing world did not disconnect (got %d)",
		rec_disconnects);
	CHECK (!sent_cmd ("prespawn"), "a missing world still asked to spawn");

	rec_reset ();
	stub_fs_fileexists = 1;
	stub_loadmodels_result = false;
	cancel_request = 9;
	CHECK (HWCL_TryPrecacheDownloads (hwcl_model_names, 2, hwcl_dl_model, &hwcl_transfer,
			&hwcl_netchan.message, &hwcl_servercount, NULL, HWCL_TryLoadPrecache) == 3 &&
			!rec_disconnects && !hwcl_netchan.message.cursize && !rec_status_sets,
		"interrupted model load advanced signon");
	cancel_request = 10;
	CHECK (HWCL_TryPrecacheDownloads (hwcl_model_names, 2, hwcl_dl_model, &hwcl_transfer,
			&hwcl_netchan.message, &hwcl_servercount, NULL, HWCL_TryLoadPrecache) == 3 &&
			rec_loadmodels_calls == 1 && !rec_disconnects && !hwcl_netchan.message.cursize && !rec_status_sets,
		"cancelled map warning advanced signon");
	cancel_request = 0;
	stub_loadmodels_result = false;
	hwcl_model_names[1][0] = 0;
	HWCL_PrecacheNextDownload (hwcl_dl_model);
	CHECK (console_said ("the map (none)") && rec_disconnects == 1 && !sent_cmd ("prespawn"),
		"empty world slot did not stop signon");
	q_strlcpy (hwcl_model_names[1], "maps/nosuch.bsp", MAX_QPATH);

	/* A world that does load proceeds to prespawn instead. */
	rec_reset ();
	HWCL_CancelDownload ();
	stub_fs_fileexists = 1;
	stub_loadmodels_result = true;
	hwcl_model_count = 2;
	HWCL_PrecacheNextDownload (hwcl_dl_model);
	CHECK (rec_disconnects == 0, "a loadable world disconnected");
	CHECK (sent_cmd ("prespawn 7 0"), "a loadable world did not ask to spawn");
	CHECK (!strcmp (rec_status, "Receiving world state"),
		"prespawn did not name its stage: '%s'", rec_status);
}

/* ================================================================== */
/* 9. the precache walk requests what is missing                       */
/* ================================================================== */

static void test_walk_requests (void)
{
	/* Inline brush models ("*3") and empty slots are never fetched. */
	rec_reset ();
	HWCL_CancelDownload ();
	memset (hwcl_model_names, 0, sizeof(hwcl_model_names));
	q_strlcpy (hwcl_model_names[1], "maps/world.bsp", MAX_QPATH);
	q_strlcpy (hwcl_model_names[2], "*3", MAX_QPATH);
	q_strlcpy (hwcl_model_names[3], "models/thing.mdl", MAX_QPATH);
	hwcl_model_count = 4;
	stub_fs_fileexists = 0;		/* nothing on disk */
	HWCL_PrecacheNextDownload (hwcl_dl_model);
	CHECK (sent_cmd ("download maps/world.bsp"),
		"the walk did not request the first missing model");
	CHECK (!strcmp (rec_status, "Downloading maps/world.bsp"),
		"the walk did not put the download on the plaque: '%s'", rec_status);
	/* A refusal after a partial write drops only this file, not the walk. */
	feed_block (1, 75, (const byte *)"x", 1);
	CHECK (exists ("maps/world.bsp.tmp"), "partial model never reached disk");
	feed_block (-1, 0, NULL, 0);
	CHECK (!exists ("maps/world.bsp.tmp") && sent_cmd ("download models/thing.mdl"),
		"refusal did not clear the partial and resume after the inline model");
	feed_block (1, 5, (const byte *)"y", 1);
	CHECK (console_said ("[          ]   5% 1 B\r"),
		"the next model inherited the previous byte count or meter");
	HWCL_CancelDownload ();
	CHECK (!exists ("models/thing.mdl.tmp") && !hwcl_transfer.name[0] &&
		!hwcl_transfer.tempname[0] && !hwcl_transfer.percent && !hwcl_transfer.bytes &&
		hwcl_transfer.list == hwcl_dl_none && !hwcl_transfer.cursor,
		"cancel did not retire the transfer and its walk");

	/* Inline brush models have no file to fetch: asking hwsv for "*1" gets a
	 * refusal at best, and the walk must step over them rather than stall on
	 * one.  Nothing is on disk here, so the first name the walk asks for is
	 * proof of which entries it considered. */
	rec_reset ();
	HWCL_CancelDownload ();
	memset (hwcl_model_names, 0, sizeof(hwcl_model_names));
	q_strlcpy (hwcl_model_names[1], "*1", MAX_QPATH);
	q_strlcpy (hwcl_model_names[2], "*3", MAX_QPATH);
	/* index 3 deliberately left empty: empty slots are skipped too */
	q_strlcpy (hwcl_model_names[4], "models/thing.mdl", MAX_QPATH);
	hwcl_model_count = 5;
	stub_fs_fileexists = 0;
	HWCL_PrecacheNextDownload (hwcl_dl_model);
	CHECK (sent_cmd ("download models/thing.mdl"),
		"the walk did not step over the inline brush models");
	CHECK (!sent_cmd ("download *"), "the walk requested an inline brush model");
	/* Not merely unrequested: never even offered to the name check.  "*1"
	 * would be rejected there anyway, but only after printing a scary
	 * "Refusing to download unsafe path" for every brush model in the map. */
	CHECK (!console_said ("Refusing to download unsafe path"),
		"the walk ran inline brush models through the name check");
	CHECK (command_count (NULL) == 1, "the walk sent %d commands, expected 1",
		command_count (NULL));

	/* The walk resumes after the file it just handled, not from the top. */
	rec_reset ();
	HWCL_CancelDownload ();
	memset (hwcl_model_names, 0, sizeof(hwcl_model_names));
	q_strlcpy (hwcl_model_names[1], "maps/world.bsp", MAX_QPATH);
	q_strlcpy (hwcl_model_names[2], "models/thing.mdl", MAX_QPATH);
	hwcl_model_count = 3;
	stub_fs_fileexists = 0;
	HWCL_PrecacheNextDownload (hwcl_dl_model);
	CHECK (sent_cmd ("download maps/world.bsp"), "the walk did not start at index 1");
	rec_reset ();
	hwcl_transfer.name[0] = 0;
	hwcl_transfer.tempname[0] = 0;
	HWCL_RequestNextDownload (hwcl_transfer.list);
	CHECK (sent_cmd ("download models/thing.mdl"),
		"the walk did not resume past the file it just handled");
	CHECK (!sent_cmd ("download maps/world.bsp"), "the walk restarted from the top");

	/* Sounds get the "sound/" prefix and hand off to the model list. */
	rec_reset ();
	HWCL_CancelDownload ();
	memset (hwcl_sound_names, 0, sizeof(hwcl_sound_names));
	q_strlcpy (hwcl_sound_names[0], "reserved.wav", MAX_QPATH);
	q_strlcpy (hwcl_sound_names[1], NAME_LONGEST_OK, MAX_QPATH);
	q_strlcpy (hwcl_sound_names[3], "misc/talk.wav", MAX_QPATH);
	q_strlcpy (hwcl_sound_names[5], "misc/last.wav", MAX_QPATH);
	hwcl_sound_count = 6;
	cancel_request = 1;
	file_probes = 0;
	CHECK (HWCL_TryPrecacheDownloads (hwcl_sound_names, hwcl_sound_count, hwcl_dl_sound,
			&hwcl_transfer, &hwcl_netchan.message, &hwcl_servercount, NULL, HWCL_TryLoadPrecache) == 3 &&
			!file_probes && hwcl_transfer.cursor == 2 && !command_count (NULL),
		"cancelled sound refusal advanced to a later row");
	cancel_request = 0;
	HWCL_CancelDownload ();
	stub_fs_fileexists = 0;
	HWCL_PrecacheNextDownload (hwcl_dl_sound);
	CHECK (console_said ("Refusing to download unsafe path sound/" NAME_LONGEST_OK "\n"),
		"the refusal did not preserve the full prefixed sound path");
	CHECK (sent_cmd ("download sound/misc/talk.wav"),
		"the sound walk did not prefix the path");
	rec_reset ();
	feed_block (-1, 0, NULL, 0);
	CHECK (command_count (NULL) == 1 && sent_cmd ("download sound/misc/last.wav"),
		"a refused sound did not resume at the next populated slot");
	rec_reset ();
	feed_block (-1, 0, NULL, 0);
	CHECK (rec_loadsounds_calls == 1 && sent_cmd ("modellist 7 0"),
		"the last refusal did not advance to the model list");

	/* Restart the walk with a different list and advance explicitly. */
	rec_reset ();
	memset (hwcl_sound_names, 0, sizeof(hwcl_sound_names));
	q_strlcpy (hwcl_sound_names[1], "misc/talk.wav", MAX_QPATH);
	hwcl_sound_count = 2;
	HWCL_PrecacheNextDownload (hwcl_dl_sound);
	CHECK (sent_cmd ("download sound/misc/talk.wav"), "a new sound list did not restart at one");

	/* Resume across a gap and a path that only exceeds MAX_QPATH after
	 * prefixing. Never request a truncated version of that sound. */
	memset (hwcl_sound_names[3], 'x', MAX_QPATH - 1);
	q_strlcpy (hwcl_sound_names[4], "misc/next.wav", MAX_QPATH);
	hwcl_sound_count = 5;
	rec_reset ();
	HWCL_RequestNextDownload (hwcl_transfer.list);
	CHECK (console_said ("Refusing to download unsafe path"), "long sound was not rejected");
	CHECK (command_count (NULL) == 1 && sent_cmd ("download sound/misc/next.wav"),
		"sound walk did not resume after the missing and oversized entries");
	rec_reset ();
	HWCL_RequestNextDownload (hwcl_transfer.list);
	CHECK (rec_loadsounds_calls == 1 && sent_cmd ("modellist 7 0"),
		"sound walk did not advance to models after the final request");

	rec_reset ();
	HWCL_CancelDownload ();
	stub_fs_fileexists = 1;		/* all present */
	HWCL_PrecacheNextDownload (hwcl_dl_sound);
	CHECK (rec_loadsounds_calls == 1, "a complete sound list did not load");
	CHECK (sent_cmd ("modellist 7 0"), "a complete sound list did not ask for models");
}

static void test_signon_phases (void)
{
	static const byte expected[] = "\004modellist 7 0\0\004prespawn 7 0";
	rec_reset ();
	HWCL_CancelDownload ();
	stub_fs_fileexists = 1;
	hwcl_sound_count = 1;
	hwcl_model_count = 2;
	q_strlcpy (hwcl_model_names[1], "maps/start.bsp", MAX_QPATH);
	HWCL_PrecacheNextDownload (hwcl_dl_sound);
	HWCL_PrecacheNextDownload (hwcl_dl_model);
	CHECK (rec_loadsounds_calls == 1 && rec_loadmodels_calls == 1 &&
		hwcl_netchan.message.cursize == sizeof(expected) && !memcmp (reliable, expected, sizeof(expected)),
		"completed walks did not queue modellist then prespawn intact");

	for (int stage = 0; stage < 2; ++stage)
	{
		rec_reset ();
		stub_fs_fileexists = 1;
		cancel_request = stage ? 2 : 10; /* plaque or console, not cleanup progress */
		CHECK (HWCL_TryPrecacheDownloads (hwcl_model_names, hwcl_model_count, hwcl_dl_model,
			&hwcl_transfer, &hwcl_netchan.message, &hwcl_servercount, NULL, HWCL_TryLoadPrecache) == 3 &&
			rec_loadmodels_calls == 1 && !hwcl_netchan.message.cursize && !rec_status_sets,
			"aborted prespawn escaped");
		CHECK (!!console_said ("requesting signon") == stage,
			"prespawn announcement order changed");
	}
	rec_reset ();
	cancel_request = 2;
	CHECK (HWCL_TryPrecacheDownloads (hwcl_sound_names, hwcl_sound_count, hwcl_dl_sound,
		&hwcl_transfer, &hwcl_netchan.message, &hwcl_servercount, NULL, HWCL_TryLoadPrecache) == 3 &&
		rec_loadsounds_calls == 1 && !hwcl_netchan.message.cursize && !rec_status_sets,
		"aborted model list request escaped");
	cancel_request = 0;
}

static void test_walk_retirement (void)
{
	for (hwcl_dltype_t list = hwcl_dl_sound; list <= hwcl_dl_skin; ++list)
	{
		int status;
		rec_reset ();
		begin_download ("maps/exhausted.bsp");
		feed_block (1, 50, (const byte *)"x", 1);
		hwcl_transfer.cursor = 32;
		cancel_request = 4;
		if (list == hwcl_dl_skin)
			status = HWCL_TrySkinDownloads (cl.scores, hwcl_player_presentation, &hwcl_transfer,
					&hwcl_netchan.message, &hwcl_servercount, HWCL_RemovePartialDownload, HWCL_TryFinishSignon);
		else
			status = HWCL_TryPrecacheDownloads (hwcl_sound_names, 1, list, &hwcl_transfer,
					&hwcl_netchan.message, &hwcl_servercount, HWCL_RemovePartialDownload, HWCL_TryLoadPrecache);
		CHECK (status == 3 && !rec_signon_finishes && hwcl_download && hwcl_transfer.list == list &&
			hwcl_transfer.cursor == 32 && exists (hwcl_transfer.tempname),
			"interrupted walk cleanup lost the partial file or cursor for list %d", list);
		cancel_request = 0;
		HWCL_CancelDownload ();
	}
}

static void test_skin_walk (void)
{
	rec_reset ();
	HWCL_CancelDownload ();
	memset (test_scores, 0, sizeof(test_scores));
	memset (hwcl_player_presentation, 0, sizeof(hwcl_player_presentation));
	cancel_request = 11;
	CHECK (HWCL_TrySkinDownloads (cl.scores, hwcl_player_presentation, &hwcl_transfer,
			&hwcl_netchan.message, &hwcl_servercount, NULL, HWCL_TryFinishSignon) == 3 &&
			rec_signon_finishes == 1 && !command_count (NULL),
		"exhausted skin walk lost signon interruption");
	cancel_request = 0;
	q_strlcpy (test_scores[2].name, "skin player", sizeof(test_scores[2].name));
	q_strlcpy (hwcl_player_presentation[2].skin, "custom", MAX_QPATH);
	for (int stage = 1; stage <= 3; stage++)
	{
		rec_reset ();
		HWCL_CancelDownload ();
		cancel_request = stage;
		CHECK (HWCL_TrySkinDownloads (cl.scores, hwcl_player_presentation, &hwcl_transfer,
				&hwcl_netchan.message, &hwcl_servercount, NULL, HWCL_TryFinishSignon) == 3 &&
				!rec_signon_finishes && !command_count (NULL),
			"cancelled skin walk queued a request");
		CHECK (hwcl_transfer.cursor == (cancel_request == 3 ? 3 : 0),
			"skin cancellation advanced past the interrupted phase");
		cancel_request = 0;
	}
	rec_reset ();
	HWCL_CancelDownload ();
	HWCL_SkinNextDownload ();
	CHECK (console_said ("Checking HexenWorld player skins..."), "missing initial skin announcement");
	CHECK (!rec_signon_finishes && sent_cmd ("download skins/custom.pcx"),
		"the skin walk did not request the userinfo skin");

	rec_reset ();
	q_strlcpy (test_scores[3].name, "long skin", sizeof(test_scores[3].name));
	memset (hwcl_player_presentation[3].skin, 'x', MAX_QPATH - 1);
	q_strlcpy (test_scores[31].name, "default skin", sizeof(test_scores[31].name));
	feed_block (-1, 0, NULL, 0);
	CHECK (!hwcl_player_presentation[2].translation_dirty, "refusal invalidated skin translation");
	CHECK (console_said ("Refusing to download unsafe path skins/"
		"xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx.pcx\n"),
		"the refusal did not preserve the full skin path and extension");
	CHECK (!rec_signon_finishes && command_count (NULL) == 1 && sent_cmd ("download skins/base.pcx"),
		"skin walk did not resume at the final player's default skin");
	CHECK (hwcl_transfer.cursor == 32, "skin cursor lost the final player");
	rec_reset ();
	feed_block (1, 100, (const byte *)"s", 1);
	CHECK (!console_said ("Checking HexenWorld player skins...") &&
		!strcmp (rec_status, "Checking player skins"), "resumed skin walk announced twice or lost plaque");
	CHECK (hwcl_player_presentation[31].translation_dirty && !hwcl_player_presentation[30].translation_dirty,
		"skin completion did not invalidate exactly the final slot");
	unlink (tmppath ("skins/base.pcx"));
	CHECK (rec_signon_finishes == 1 && !command_count (NULL), "skin walk restarted at the end");
	rec_reset ();
	cl.scores = NULL;
	HWCL_SkinNextDownload ();
	CHECK (rec_signon_finishes == 1 && !command_count (NULL), "absent scores stalled signon");
	cl.scores = test_scores;

	rec_reset ();
	HWCL_CancelDownload ();
	memset (test_scores, 0, sizeof(test_scores));
	memset (hwcl_player_presentation, 0, sizeof(hwcl_player_presentation));
	q_strlcpy (test_scores[0].name, "bad skin", sizeof(test_scores[0].name));
	q_strlcpy (hwcl_player_presentation[0].skin, "../escape", MAX_QPATH);
	HWCL_SkinNextDownload ();
	CHECK (!sent_cmd ("download skins/"),
		"the skin walk requested an unsafe userinfo path");
	CHECK (rec_signon_finishes == 1,
		"refused skin did not let the signon phase continue");
	CHECK (!strcmp (rec_status, "Checking player skins"),
		"the skin walk did not name its stage: '%s'", rec_status);
}

/* ================================================================== */

int main (void)
{
	char	tmpl[] = "/tmp/hwdltest.XXXXXX";
	char	cmd[MAX_OSPATH + 16];

	if (!mkdtemp (tmpl))
	{
		perror ("mkdtemp");
		return 1;
	}
	q_strlcpy (testdir, tmpl, sizeof(testdir));

	test_name_safety ();
	test_download_errors ();
	test_size_negative ();
	test_size_zero ();
	test_packet_overrun ();
	test_unsolicited ();
	test_size_cap ();
	test_progress_display ();
	test_percent_guard ();
	test_rename_guard ();
	test_missing_world ();
	test_walk_requests ();
	test_signon_phases ();
	test_skin_walk ();
	test_walk_retirement ();

	HWCL_CancelDownload ();
	snprintf (cmd, sizeof(cmd), "rm -rf '%s'", testdir);
	if (system (cmd) != 0)
		printf ("warning: could not remove %s\n", testdir);

	printf ("hw_download_test: %d checks, %d failure(s)\n", checks, failures);
	return failures ? 1 : 0;
}
