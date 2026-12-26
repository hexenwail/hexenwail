/* quakefs.h - Hexen II filesystem
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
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

#ifndef __QUAKEFS_H
#define __QUAKEFS_H

/* game data flags */
#define	GAME_DEMO		(1 << 0)
#define	GAME_OEM		(1 << 1)
#define	GAME_OEM0		(1 << 2)
#define	GAME_OEM2		(1 << 3)
#define	GAME_REGISTERED		(1 << 4)
#define	GAME_REGISTERED0	(1 << 5)
#define	GAME_REGISTERED1	(1 << 6)
#define	GAME_PORTALS		(1 << 7)
#define	GAME_HEXENWORLD		(1 << 8)

/* FIXME: more detailed data needed for the oem
 * (Matrox m3D bundle) original 1.08 version.  */
#define	GAME_OLD_CDROM0		(1 << 9)
#define	GAME_OLD_CDROM1		(1 << 10)
#define	GAME_OLD_DEMO		(1 << 11)
#define	GAME_REGISTERED_OLD	(1 << 12)
#define	GAME_OLD_OEM		(1 << 13)
#define	GAME_OLD_OEM0		(1 << 14)
#define	GAME_OLD_OEM2		(1 << 15)

#define	GAME_MODIFIED		(1 << 16)

extern	char	fs_gamedir_nopath[MAX_QPATH];

const char *FS_GetBasedir (void);
const char *FS_GetUserbase (void);
const char *FS_GetGamedir (void);
const char *FS_GetUserdir (void);

#ifndef SERVERONLY
#define FS_GAMENAMES_LEN	1024
#define FS_GAME_MAXDIRS		16
/* Semicolon-separated mount order, base first, as reported by `game`. */
void FS_GameNames (char out[FS_GAMENAMES_LEN]);
/* Check both roots for the mission pack without mounting it. If loose is
 * supplied, loose[0] and loose[1] say whether a loose progs.dat would
 * shadow an archive member in data1 and data1 + portals respectively. */
qboolean FS_ProbeCampaigns (qboolean loose[2]);
/* Parse a campaign's optional gamecode choice before the game reset. */
extern int QuakeFS_TargetGameArgs (char *choice, size_t size);
#endif

unsigned int FS_GetPortalsPathID (void);
	/* path_id the "portals" gamedir was assigned, or 0 if portals was never
	 * added.  data1's id is the constant 1U, but portals' depends on what
	 * else is on the path, so it has to be read rather than assumed.  */
unsigned int FS_GetGamedirPathID (void);
	/* path_id of the gamedir added last (the one fs_gamedir names). */

extern	struct cvar_s	registered;
extern	struct cvar_s	oem;
extern	unsigned int	gameflags;

void FS_Init (void);

void FS_Gamedir (const char *dir);
	/* Sets the gamedir and path to a different directory. */

/* Quake modes (#1176).  A Quake PAK mounted below data1 (path_id 0) for one
 * of these; -quakemaps/-quakeprogs/-quakecross choose one for the session,
 * and switching to a mode's gamedir ("quake-pure", "quake-cross",
 * "quake-maps") chooses one at runtime. */
#define	FS_QUAKE_NONE		0
#define	FS_QUAKE_MAPS		1	/* Hexen II gamecode on Quake maps (#1175) */
#define	FS_QUAKE_PROGS		2	/* Quake's own gamecode (#997) */
#define	FS_QUAKE_CROSS		3	/* Hexen II classes vs Quake monsters (#998) */
#define	FS_QUAKE_PLAYER		4	/* the Quake player on Hexen II maps (#1174) */
int FS_QuakeMode (void);
	/* what the mounted Quake PAK is for, FS_QUAKE_NONE when none is */
int FS_QuakeRegistered (void);
	/* the mounted Quake PAKs hold id's gfx/pop.lmp: registered Quake */
const char *FS_QuakePak (void);
	/* the pak0 path the mounted Quake PAKs came from, "" when none is */
unsigned int FS_QuakeGeneration (void);
	/* changes whenever a Quake PAK is mounted or unmounted */
int FS_QuakeModeForGame (const char *dir);
	/* the mode a gamedir name selects, or FS_QUAKE_NONE */
#define	FS_QUAKE_PROBE_OK		0
#define	FS_QUAKE_PROBE_UNSET		1	/* quake_path is empty, and no id1 in the basedir or a store */
#define	FS_QUAKE_PROBE_MISSING		2	/* no PAK0.PAK where it points */
#define	FS_QUAKE_PROBE_NOT_QUAKE	3	/* a pak, but not Quake's */
#define	FS_QUAKE_PROBE_RERELEASE	4	/* the 2021 rerelease's pak0, for a mode
						 * FS_QuakeRereleaseSupports does not name (#1191) */
int FS_QuakeProbe (const char *setting, char *found, size_t foundsize, int *registered);
	/* would quake_path = setting work for a Quake mode?  An empty setting
	 * means <basedir>/id1, then a Steam, GOG or Epic install (#1186); a
	 * relative one is under the basedir.  found gets the PAK0 it resolved
	 * to, or "" (found may be NULL).  registered gets whether PAK1 and later
	 * make it registered Quake (may be NULL). */
int FS_QuakeRereleaseSupports (int mode);
	/* whether a FS_QUAKE_* mode runs on the 2021 rerelease's id1: Quake
	 * maps does, the modes that run Quake's progs.dat not yet (#1191) */
int FS_IsQuakeData (const char *root, const char *dir);
/* What FS_Init refused at launch (-game with Quake's data, or a game the
 * client cannot draw), printed once; the client calls it after Con_Init. */
void FS_PrintStartupNotice (void);
	/* root/dir holds Quake's own pak0 (E1M1 and Quake's palette): a Quake
	 * install, never a Hexen II mod, whatever the folder is named (#1238) */
#define	FS_QUAKE_FROM_NONE		0
#define	FS_QUAKE_FROM_PATH		1	/* quake_path */
#define	FS_QUAKE_FROM_BASEDIR		2	/* id1 in the Hexen II folder */
#define	FS_QUAKE_FROM_STEAM		3
#define	FS_QUAKE_FROM_STEAM_RERELEASE	4	/* Steam's rerelease/id1 */
#define	FS_QUAKE_FROM_GOG		5
#define	FS_QUAKE_FROM_GOG_ENHANCED	6
#define	FS_QUAKE_FROM_EPIC		7
int FS_QuakeFoundFrom (void);
	/* where the last FS_QuakeProbe found its PAK, FS_QUAKE_FROM_* */
#define	FS_QUAKE_FOUND_ORIGINAL		1
#define	FS_QUAKE_FOUND_RERELEASE	2
int FS_QuakeFlavors (void);
	/* which flavours the last FS_QuakeProbe of an unset quake_path found,
	 * FS_QUAKE_FOUND_* bits; both is when Ironwail asks which to play */
#define	FS_QUAKE_FLAVOR_ASK		0	/* not chosen: the original */
#define	FS_QUAKE_FLAVOR_ORIGINAL	1
#define	FS_QUAKE_FLAVOR_REMASTERED	2
int FS_QuakeFlavor (int *fixed);
	/* the flavour an unset quake_path takes when it finds both: Ironwail's
	 * -remastered or -original switches, else the quake_flavor cvar.
	 * fixed (may be NULL) gets whether a switch chose it */

#ifdef H2W_INTEGRATED
qboolean FS_HWGamedir (const char *dir);
void FS_HWRestore (void);
	/* Temporary server-selected HW/mod paths; restore the local game on exit. */
#endif


/* file i/o within qfs */
extern	long	fs_filesize;	/* size of the last file opened through QFS api */

extern	int	file_from_pak;	/* global indicating that file came from a pak. */

#define	FS_ENT_NONE		(0)
#define	FS_ENT_FILE		(1 << 0)
#define	FS_ENT_DIRECTORY	(1 << 1)

int FS_CopyFile (const char *frompath, const char *topath);
	/* Copies the FROMPATH file as TOPATH file, creating any dirs needed.
	 * Used for saving the game. Returns 0 on success, non-zero on error. */

int FS_WriteFileFromHandle (FILE *fromfile, const char *topath, size_t size);
	/* takes an open file as its source, writes a new file copying `size' bytes */

/* FS_WriteFile builds the full path in a fixed buffer (MAX_OSPATH in
 * engine/rust/src/quakefs.rs), even when the platform PATH_MAX is larger.
 * Use this size with FS_MakePath_BUF to check user-supplied names first. */
#define FS_WRITEPATH_SIZE	256

int FS_WriteFile (const char *filename, const void *data, size_t len);
	/* Prefixes the filename by the current game directory and does an fwrite()
	 * Returns 0 on success, 1 on error.  */

int FS_CreatePath (char *path);
	/* Creates directory under user's path, making parent directories as needed.
	 * The path must either be a path to a file, or, if the full path is meant to
	 * be created, it must have the trailing path seperator. Returns 0 on success,
	 * non-zero on error. */

long FS_OpenFile (const char *filename, FILE **file, unsigned int *path_id);
	/* Opens a file (a standalone file or a file in pak) in the hexen2 filesystem,
	 * returns fs_filesize on success or (-1) on failure.  If path_id is not NULL,
	 * the id number of the opened file's gamedir is stored in path_id.  */

long FS_OpenFile_Silent (const char *filename, FILE **file, unsigned int *path_id);
	/* Same as FS_OpenFile but does not print error messages for missing files.
	 * Use for optional file checks (e.g., external textures).  */
long FS_OpenPakFileFromPathID (const char *filename, FILE **file, unsigned int path_id);
	/* the first pak member with this name among the searchpaths that carry
	 * path_id only: one source's copy of a name another source shares (a
	 * Quake mode's sounds, path_id 0).  Silent; -1 and *file NULL if none. */

qboolean FS_FileExists (const char *filename, unsigned int *path_id);
	/* Returns whether the file is found in the hexen2 filesystem.  if path_id is
	 * not NULL, the id number of the found file's gamedir is stored in path_id. */

qboolean FS_DirectoryExists (const char *dirname);
	/* A loose directory or the parent of a mounted archive member. Pass a
	 * relative path without a trailing slash. Scans archive names, so ask
	 * once per map, not once per asset. Does not change the last lookup. */

/* These live in engine/rust/quakefs_variadic.c, not in the C original,
 * so they are declared extern: the quakefs differential harness renames every
 * plain declaration in this header to the C original's c_* name. */
extern void FS_LookupBatchBegin (void);
extern void FS_LookupBatchEnd (void);
	/* Bracket a synchronous stretch of loading (a model, a texture search,
	 * a loading plaque).  Inside it a loose directory is checked on disk once
	 * and then trusted, its absence too, so a miss costs no syscall.  Nests;
	 * the outermost begin starts over, so each load sees the disk afresh.
	 * #1225 */
extern void FS_LookupBatchReset (void);
	/* Host_Error: a longjmp can skip a batch's end. */
extern unsigned int FS_LookupBatchResets (void);
	/* How many resets so far: a holder of a batch can tell one closed it. */
extern void FS_LookupBatchInvalidate (void);
	/* After the engine creates a file or directory, or changes the
	 * searchpaths: an open batch is restarted, so its listings, absences
	 * and directory answers are read again.  A write without it is
	 * invisible for the rest of the batch. */
extern unsigned int FS_LookupBatchGeneration (void);
	/* Nonzero inside a batch, new for each outermost one: lets a caller
	 * cache what it learnt from lookups for exactly as long. */

qboolean FS_FileExistsInPak (const char *filename, unsigned int *path_id);
	/* Same question asked of pak members only, so it still answers yes when a
	 * loose file of that name is hiding the pak copy -- FS_AddGameDirectory
	 * ranks a gamedir's directory entry above its own paks.  Reads no
	 * directories, so it is the cheap half of "is something shadowing this?".
	 * Like every lookup here it overwrites fs_filesize, file_from_pak and
	 * FS_LastFileSource().  uhexen2-nt96.  */

const char *FS_LastFileSource (void);
	/* OS path of the searchpath entry that satisfied the most recent lookup:
	 * the pak file the entry lives in, or the loose file itself.  Empty after
	 * a failed lookup.  Like fs_filesize, this describes the *last* call, so
	 * read it right after the FS_OpenFile / FS_Load*File you care about.  */

qboolean FS_FileInGamedir (const char *filename);
	/* Reports the existance of a file with read permissions in
	 * fs_gamedir or fs_userdir. *NOT* for files in pakfiles!  */

qboolean FS_UserdirHasFile (const char *gamedir, const char *filename);
	/* Is there a loose copy of filename in the user directory's named gamedir,
	 * i.e. did the player install their own?  Case-insensitive on the same
	 * platforms the searchpath is.  *NOT* for files in pakfiles, and always
	 * false where there is no user directory (Windows, OS/2).  */

int FS_ListSearchSubdirs (const char *relpath, char dirs[][64], int maxdirs);
	/* Enumerates subdirectories of relpath (e.g. "music") across all loose
	 * (non-pak) searchpath gamedirs.  Names are deduped case-insensitively;
	 * higher-priority gamedirs are scanned first.  Returns count, capped at
	 * maxdirs.  Pak entries are skipped — pak-packed mods will not contribute
	 * subdir names here.  */

#if !defined(SERVERONLY)
/* Console tab-completion listers, shaped like ListCommands() in cmd.h: each
 * writes matches into buf[pos+i], capped at MAX_MATCHES, and returns how many
 * it added.  Names are matched against prefix case-insensitively and deduped,
 * and keep their on-disk casing.
 *
 * OWNERSHIP: all three share one name list owned by quakefs.c.  Only one list
 * can be live at a time; the pointers are valid until the next List*() call or
 * FS_FreeNameList(), whichever comes first.  Callers must call
 * FS_FreeNameList() on every path once they are done reading the names.  */

int ListMaps (const char *prefix, const char **buf, int pos);
	/* .bsp basenames under maps/ across every searchpath. */

int ListDemos (const char *prefix, const char **buf, int pos);
	/* .dem basenames in the gamedir root across every searchpath, which
	 * includes the user directory where CL_Record_f writes new demos. */

int ListGames (const char *prefix, const char **buf, int pos);
	/* Directories "game" will accept: data1, portals when installed, and
	 * every other game data directory under fs_basedir except hw. */

int ListCfgs (const char *prefix, const char **buf, int pos);
	/* .cfg basenames in the gamedir root across every searchpath, for
	 * "exec".  Includes the user directory. */

int ListSkies (const char *prefix, const char **buf, int pos);
	/* Skybox names for "sky": gfx/env/<name>_rt.{png,tga,pcx} with the suffix
	 * trimmed, which is exactly what Sky_LoadSkyBox will look for. */

int ListSaves (const char *prefix, const char **buf, int pos);
	/* Savegame names for "save" and "load": directories under fs_userdir
	 * holding an info.dat, i.e. the ones Host_Loadgame_f can actually
	 * read.  Not limited to the menu's fixed s0..sN slots. */

void FS_FreeNameList (void);

/* Map enumeration for the maps browser menu (uhexen2-a5nn.13).  Same scan
 * maplist and randmap use; names are only valid until FS_FreeNameList() or
 * the next FS_* scan, so copy anything you keep. */
int FS_BuildMapList (const char *prefix);
const char *FS_MapListName (int i);
qboolean FS_GetMapTitle (const char *mapname, char *out, size_t outsize);
	/* Releases the names a preceding List*() handed out.  Safe to call when
	 * there is no outstanding list.  */

qboolean FS_IsGamedir (const char *basedir, const char *dir);
	/* Does basedir/dir hold game data -- a progs.dat, or any of pak0.pak
	 * through pak9.pak?  The single definition of "mod directory": the mods
	 * menu tests candidates with this too.  */
#endif	/* SERVERONLY */

/* these procedures open a file using FS_OpenFile and loads it into a proper
 * buffer. the buffer is allocated with a total size of fs_filesize + 1. the
 * procedures differ by their buffer allocation method.  */
byte *FS_LoadZoneFile (const char *path, int zone_id, unsigned int *path_id);
	/* allocates the buffer on the zone. zone_id: which zone to use.  */
byte *FS_LoadTempFile (const char *path, unsigned int *path_id);
	/* allocates the buffer on the temp hunk.  */
byte *FS_LoadHunkFile (const char *path, unsigned int *path_id);
	/* allocates the buffer on the hunk.  */
byte *FS_LoadHunkFileFromPak (const char *path, unsigned int *path_id);
	/* as FS_LoadHunkFile, but only pak members can satisfy the lookup: a
	 * loose file of the same name is stepped over rather than preferred.
	 * NULL if no pak on the path holds it.  */
byte *FS_LoadMallocFile (const char *path, unsigned int *path_id);
	/* allocates the buffer on the system mem (malloc).  */
byte *FS_LoadStackFile (const char *path, void *buffer, long bufsize,
							unsigned int *path_id);
	/* uses the specified stack stack buffer with the specified size
	 * of bufsize. if bufsize is too short, uses temp hunk. the bufsize
	 * must include the +1  */

byte *FS_LoadHunkFileFromOSPath (const char *ospath);
	/* Loads an absolute OS path onto the hunk, bypassing the searchpath
	 * entirely.  Returns NULL if the path is not a readable file.  Leaves
	 * fs_filesize, file_from_pak and FS_LastFileSource() describing this
	 * load, exactly as the searchpath loaders above do.  */

struct cache_user_s;
void  FS_LoadCacheFile (const char *path, struct cache_user_s *cu,
							unsigned int *path_id);
	/* uses cache mem for allocating the buffer.  */

#define	FS_BASEDIR	0	/* host_parms->basedir (i.e.:  fs_basedir) */
#define	FS_USERBASE	1	/* host_parms->userdir */
#define	FS_GAMEDIR	2	/* host_parms->basedir/gamedir (fs_gamedir) */
#define	FS_USERDIR	3	/* host_parms->userdir/gamedir (fs_userdir) */

char *FS_MakePath (int base, int *error, const char *path);
	/* strcat to an FS path basename. returns a static buffer.  */
char *FS_MakePath_VA (int base, int *error, const char *format, ...) FUNC_PRINTF(3,4);
				/* like FS_MakePath(), but does varargs.  */
char *FS_MakePath_BUF (int base, int *error, char *buf, size_t siz, const char *path);
char *FS_MakePath_VABUF (int base, int *error, char *buf, size_t siz, const char *format, ...) FUNC_PRINTF(5,6);
		/* like the two above, but with a user-provided buffer.  */

/* The following FS_*() stdio replacements are necessary if one is
 * to perform non-sequential reads on files reopened on pak files
 * because we need the bookkeeping about file start/end positions.
 * Allocating and filling in the fshandle_t structure is the users'
 * responsibility when the file is initially opened. */

typedef struct _fshandle_t
{
	FILE *file;
	qboolean pak;	/* is the file read from a pak */
	long start;	/* file or data start position */
	long length;	/* file or data size */
	long pos;	/* current position relative to start */
	/* Memory backing, used when the file came from a DEFLATED .pk3 entry:
	 * there is no offset in the archive that holds the decompressed bytes, so
	 * the entry is inflated once on open and served from `data' afterwards.
	 * `file' is NULL in that case and every FS_f*() below branches on `data'.
	 * FS_fclose() frees it.  A STORED archive entry does not come through
	 * here -- it is contiguous in the archive and stays FILE-backed, exactly
	 * like a pak member.  uhexen2-pzha. */
	byte *data;
} fshandle_t;

/* Open through the searchpath and fill in fh.  Handles loose files, pak
 * members and both kinds of .pk3 entry, so callers that used to take a raw
 * FILE * from FS_OpenFile() should use this instead -- a deflated archive
 * entry is invisible to the FILE * path.  Returns the file length, or -1.
 * Leaves fs_filesize / file_from_pak / FS_LastFileSource() set as FS_OpenFile
 * does. */
long FS_OpenFileHandle (const char *filename, fshandle_t *fh, unsigned int *path_id);
long FS_OpenFileHandle_Silent (const char *filename, fshandle_t *fh, unsigned int *path_id);

size_t FS_fread(void *ptr, size_t size, size_t nmemb, fshandle_t *fh);
int FS_fseek(fshandle_t *fh, long offset, int whence);
long FS_ftell(fshandle_t *fh);
void FS_rewind(fshandle_t *fh);
int FS_feof(fshandle_t *fh);
int FS_ferror(fshandle_t *fh);
int FS_fclose(fshandle_t *fh);
int FS_fgetc(fshandle_t *fh);
char *FS_fgets(char *s, int size, fshandle_t *fh);
long FS_filelength (fshandle_t *fh);

#endif	/* __QUAKEFS_H */
