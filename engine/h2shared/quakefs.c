/*
 * quakefs.c -- Hexen II filesystem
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

#include "quakedef.h"
#include "pakfile.h"
#include "bgmusic.h"
#include <errno.h>
#ifdef PLATFORM_WINDOWS
#include <windows.h>	/* MultiByteToWideChar/MAX_PATH: only the client gets these free via glheader.h */
#include <io.h>
#else
#include <dirent.h>
#endif
#include "filenames.h"
#include "hashindex.h"
#include "miniz.h"

/* UTF-8 paths on Windows: Sys_fopen (sys_files.rs), the one helper the whole
 * engine opens files through.  GitHub #647. */
static FILE *FS_FOpen (const char *path, const char *mode)
{
	return Sys_fopen(path, mode);
}

typedef struct
{
	char	name[MAX_QPATH];
	int	filepos, filelen;
} pakfiles_t;

typedef struct pack_s
{
	char	filename[MAX_OSPATH];
	FILE	*handle;
	int	numfiles;
	pakfiles_t	*files;
	hashindex_t	hash;
} pack_t;

/* A .pk3/.zip searchpath entry.  Deliberately shaped like pack_t so the two
 * lookup paths in FS_OpenFile_Internal stay recognisably the same code.
 *
 * The split that matters is per entry, not per archive: a STORED entry (method
 * 0) is a contiguous uncompressed run inside the archive, so it is served
 * exactly like a .pak entry -- reopen the archive, fseek to the data, hand back
 * the FILE *.  Costs nothing and keeps O(1) streaming for the case that needs
 * it most, since already-compressed media (ogg/mp3/opus) is what people store
 * rather than deflate.  A DEFLATED entry has no byte offset to seek to and must
 * be inflated into memory. */
/* Cap on archives mounted from one gamedir.  Generous next to how many pk3s a
 * Hexen II install would plausibly carry, and it keeps the scan buffer off the
 * heap without risking a silent truncation nobody notices. */
#define MAX_PK3_PER_DIR		64

/* Entry-count ceiling for one archive.  MAX_FILES_IN_PACK is the .pak
 * equivalent; a pk3 has no format limit, so this is ours.  Refusing the whole
 * archive rather than truncating it keeps the failure loud -- a half-mounted
 * archive would fail lookups that the file listing says should work. */
#define MAX_FILES_IN_ZIP	65536

/*
 * Ceiling on what a single DEFLATED entry may inflate to.
 *
 * A deflated entry has no offset in the archive holding its decompressed
 * bytes, so it is inflated whole on open -- into malloc for FS_OpenFileHandle,
 * into the hunk or zone for FS_LoadFile.  The archive merely *states* its
 * uncompressed size in the directory, and deflate's ratio is unbounded, so
 * without a limit the size of a .pk3 tells you nothing about what opening one
 * costs.  Measured: a 261 KB archive holding one compressible entry took peak
 * RSS from 296 MB to 558 MB, a ~1000x amplification, with no diagnostic and no
 * failure -- it simply worked, expensively.
 *
 * STORED entries are exempt and must stay exempt: they are contiguous in the
 * archive and stay FILE-backed, streaming exactly like a pak member at no
 * memory cost, so the only bound they need is the 2 GB one above that keeps
 * the length in a long.
 *
 * 64 MB against a largest-shipped-file of 2.3 MB (egypt1.bsp) leaves any
 * plausible mod ample room, and is already half the WASM build's 128 MB
 * initial heap (engine/CMakeLists.txt:747) -- that is the platform that
 * decides where the line has to be, not the desktop.  Refused at mount rather
 * than at open, so it costs one warning naming the archive instead of a lookup
 * that mysteriously fails much later.  uhexen2-k4lc.
 */
#define MAX_ZIP_INFLATE		(64 * 1024 * 1024)

static int FS_CompareZipNames (const void *a, const void *b)
{
	return q_strcasecmp ((const char *) a, (const char *) b);
}

typedef struct
{
	char	name[MAX_QPATH];
	mz_uint	index;		/* miniz central-directory index */
	int	filelen;	/* uncompressed size */
	int	filepos;	/* data offset for STORED entries, -1 until resolved,
				 * -2 for entries that must be inflated */
} zipfiles_t;

typedef struct zippack_s
{
	char	filename[MAX_OSPATH];
	FILE	*handle;
	mz_zip_archive	archive;
	int	numfiles;
	zipfiles_t	*files;
	hashindex_t	hash;
} zippack_t;

typedef struct searchpath_s
{
	unsigned int	path_id;	/* identifier assigned to the game directory
					 *	Note that <install_dir>/game1 and
					 *	<userdir>/game1 have the same id. */
	char		filename[MAX_OSPATH];
	struct pack_s		*pack;	/* only one of filename / pack / zip is used */
	struct zippack_s	*zip;
	struct searchpath_s	*next;
} searchpath_t;

static searchpath_t	*fs_searchpaths;
static searchpath_t	*fs_base_searchpaths;	/* without gamedirs */
/* The base searchpath WITHOUT the mission pack: the state right after step 1
 * of FS_Init added data1.  fs_base_searchpaths cannot serve here because a
 * -game launch folds portals into the base (FS_Init step 2), so unwinding to
 * it leaves the mission pack on the path forever -- base-game maps then read
 * portals content, gamecode included.  Host_Game_f rebuilds from this mark
 * instead and re-adds portals only when the destination wants it.
 * uhexen2-5vb6. */
static searchpath_t	*fs_base_nomp_searchpaths;

/* State left behind by the most recent FS_OpenFile_Internal(), in the same
 * "read it immediately after the call" idiom as fs_filesize, file_from_pak and
 * fs_lastfile_source.
 *
 * Set only when the lookup landed on a DEFLATED archive entry, which is the one
 * case that cannot be handed back as a FILE * -- there is no byte offset in the
 * archive that holds the decompressed bytes.  FS_OpenFile then returns the
 * uncompressed length with *file == NULL, and the caller inflates via
 * FS_ReadZipIntoBuffer() instead of reading.  NULL for every other outcome,
 * including a STORED archive entry, which is served like a pak member. */
static zippack_t	*fs_lastzip;
static const zipfiles_t	*fs_lastzipentry;

static const char	*fs_basedir;
static char	fs_gamedir[MAX_OSPATH];
static char	fs_userdir[MAX_OSPATH];
char	fs_gamedir_nopath[MAX_QPATH];

/* path_id the "portals" gamedir was assigned, or 0 if it was never added.
 * Unlike data1's, it is not a constant: it depends on what else is already on
 * the path, and Host_Game_f can add portals again at runtime with a different
 * one.  See FS_GetPortalsPathID(). */
static unsigned int	fs_portals_path_id;

unsigned int	gameflags;

cvar_t	oem = {"oem", "0", CVAR_ROM};
cvar_t	registered = {"registered", "0", CVAR_ROM};

typedef struct
{
	int	numfiles;
	unsigned int	crc;
	long	size;
	const char	*dirname;
} pakdata_t;

#define	MAX_PAKDATA	5 /* pak0...4 */
static pakdata_t pakdata[MAX_PAKDATA] =
{
	{ 696,	34289,	22704056, "data1"	},	/* pak0.pak, registered, up-to-date, v1.11
							 *	MD5: c9675191e75dd25a3b9ed81ee7e05eff	*/
	{ 523,	2995 ,	75601170, "data1"	},	/* pak1.pak, registered, up-to-date, v1.11
							 *	MD5: c2ac5b0640773eed9ebe1cda2eca2ad0	*/
	{ 183,	4807 ,	17742721, "data1"	},	/* pak2.pak, oem (Matrox m3D bundle) v1.10
							 *	MD5: 99e0054861e94f66fc8e0e29416859c9	*/
	{ 245,	1478 ,	49089114, "portals"	},	/* pak3.pak, Portal of Praevus expansion pack
							 *	MD5: 77ae298dd0dcd16ab12f4a68067ff2c3	*/
	{ 102,	41062,	10780245, "hw"		}	/* pak4.pak, hexenworld, versions 0.14 - 0.15
							 *	MD5: 88109ee385d9723ac5f1015e034a44dd	*/
};

static pakdata_t demo_pakdata[] =
{
	{ 797,	22780,	27750257, "data1"	}	/* pak0.pak, demo v1.11 from Nov. 1997
							 *	MD5: 8e598d82bf53436ed7a0e133aa4b9f09	*/
};

static pakdata_t oem0_pakdata[] =	/* Continent of Blackmarsh */
{
	{ 697,	9787 ,	22720659, "data1"	}	/* pak0.pak, oem (Matrox m3D bundle) v1.10
							 *	MD5: 8c9c6118117baca7b9349d477403fcc0	*/
};

static pakdata_t old_pakdata[] =
{
	{ 697,	53062,	21714275, "data1"	},	/* pak0.pak, original cdrom (1.03) version
							 *	MD5: b53c9391d16134cb3baddc1085f18683	*/
	{ 525,	47762,	76958474, "data1"	},	/* pak1.pak, original cdrom (1.03) version
							 *	MD5: 9a2010aafb9c0fe71c37d01292030270	*/
	{ 701,	20870,	23537707, "data1"	},	/* pak0.pak, original demo v0.42 from Aug. 1997
							 *	(h2.exe -> console -> version says 1.07!)
							 *	MD5: 208643a09193dafbca4b851762479438	*/
/* !!! FIXME:  I don't have the original v1.08 of Continent of Blackmarsh. I only know the file sizes.	*/
	{ -1,	0,	22719295, "data1"	},	/* pak0.pak, original oem (Matrox m3D) v1.08
							 *	MD5: ????????????????????????????????	*/
	{ -1,	0,	17739969, "data1"	},	/* pak2.pak, original oem (Matrox m3D) v1.08
							 *	MD5: ????????????????????????????????	*/
	{  98,	25864,	10678369, "hw"	},		/* pak4.pak, Hexen2World v0.11 (ugh..)
							 *	MD5: c311a30ac8ee1f112019723b4fe42268	*/
	{  40,	48258,	 3357888, "hw"	},		/* pak4.pak, Hexen2World v0.09 (ugh ugh ugh!)
							 *	MD5: 7708da4323f668cf9c71f99315704baa	*/
};

/* A CONTAINER-AGNOSTIC fingerprint: member files, by name and exact
 * uncompressed size, that together identify one of Raven's shipped content
 * sets no matter what kind of archive delivered it.  See check_known_zip().
 *
 * Sizes read from Raven's v1.11 pak0.pak, pak1.pak and pak3.pak.  The small
 * text files carry the most edition-specific byte counts: maplist.txt names
 * the ten progs2.dat levels, none of which the demo has, and puzzles.txt names
 * all 54 puzzle pieces across the four hubs.  The maps are there for weight --
 * a coincidental match on six exact sizes at once is not a thing that happens.
 */
typedef struct
{
	const char	*name;
	int		filelen;
} contentmark_t;

static const contentmark_t mark_data1_pak0[] =
{
	{ "maplist.txt",	193	},
	{ "puzzles.txt",	1131	},
	{ "default.cfg",	2793	},
	{ "gfx.wad",		10732	},
	{ "gfx/palette.lmp",	768	},
	{ "maps/demo1.bsp",	1896452	}
};

static const contentmark_t mark_data1_pak1[] =
{
	{ "gfx/pop.lmp",	256	},
	{ "maps/eidolon.bsp",	528796	},
	{ "maps/cath.bsp",	2013328	},
	{ "maps/egypt1.bsp",	2338472	}
};

static const contentmark_t mark_portals[] =
{
	{ "default.cfg",	3164	},
	{ "maps/keep1.bsp",	2500124	},
	{ "maps/tibet1.bsp",	2463304	},
	{ "maps/tibet7.bsp",	2749412	}
};

/* The free demo's data1/pak0.pak (Nov. 1997, demo_pakdata[0]).  It is a
 * superset of the v1.11 pak0: every member of that one at the same size, plus
 * 100 files the retail game ships in pak1, plus strings.txt, which no retail
 * pak carries.  So it matches mark_data1_pak0 as well, and its row cancels
 * GAME_REGISTERED0 for the archive it matches (contentdata[].supersedes): a
 * demo pk3 then identifies as GAME_DEMO alone, as the demo pak does.  The
 * four pak1-era files are there for weight.  GitHub #130. */
static const contentmark_t mark_data1_demo[] =
{
	{ "strings.txt",		16539	},
	{ "models/h_cru.mdl",		16896	},
	{ "models/h_nec.mdl",		8052	},
	{ "models/castrch.mdl",		16996	},
	{ "gfx/menu/netp2.lmp",		7760	}
};

/* The Aug. 1997 (0.42) demo's data1/pak0.pak (old_pakdata[2]).  Read off a
 * pak whose MD5 is the one old_pakdata[2] records
 * (208643a09193dafbca4b851762479438): 701 files, 23,537,707 bytes.
 *
 * Two of its members match the v1.11 pak0 marks (maplist.txt 193,
 * gfx/palette.lmp 768), so it does NOT match mark_data1_pak0 as a whole and
 * its row takes nothing back (supersedes 0).  And none of the Nov. 1997
 * demo's marks matches here -- strings.txt is 12300, not 16539, and
 * h_cru/h_nec/castrch/netp2 are absent -- so a Nov-demo pk3 can never gain
 * GAME_OLD_DEMO from this row (that would refuse it and regress #370).
 * default.cfg, gfx.wad and demo1.bsp differ from both the v1.11 and the
 * Nov demo sizes; the Mill is merged into demo1 in 0.42, which is why its
 * bsp is the biggest of the three.  The ogre model ships only in 0.42.
 * GitHub #130. */
static const contentmark_t mark_data1_old_demo[] =
{
	{ "default.cfg",		2646	},
	{ "strings.txt",		12300	},
	{ "gfx.wad",			112732	},
	{ "maps/demo1.bsp",		2440396	},
	{ "models/h_ogre.mdl",		14900	}
};

/* Raven's hwcl_b11 (0.11, MD5 c311a30ac8ee1f112019723b4fe42268) and
 * 0.14 - 0.15 (MD5 88109ee385d9723ac5f1015e034a44dd) share all 98 of
 * the former's names and sizes.  The latter adds lantern.mdl, turn-s.wav
 * and taunts 037/038.  Use the same marks and flag for both, but record
 * both counts so either faithful repack is a whole pak.  GitHub #130. */
static const contentmark_t mark_hw_pak4[] =
{
	{ "maps/hwdm1.bsp",		1066196	},
	{ "maps/hwdm3.bsp",		620284	},
	{ "maps/hwdm5.bsp",		1521668	},
	{ "sound/taunt/taunt001.wav",	9996	},
	{ "models/h_suc.mdl",		6268	}
};

static const struct
{
	const contentmark_t	*marks;
	int			nummarks;
	const char		*dirname;
	unsigned int		gameflag;
	unsigned int		supersedes;	/* flags this match takes back from the same archive */
	int			numfiles;	/* members in Raven's pak, which a faithful repack keeps */
} contentdata[] =
{
	{ mark_data1_pak0, (int)(sizeof(mark_data1_pak0)/sizeof(mark_data1_pak0[0])), "data1",   GAME_REGISTERED0, 0,                696 },
	{ mark_data1_pak1, (int)(sizeof(mark_data1_pak1)/sizeof(mark_data1_pak1[0])), "data1",   GAME_REGISTERED1, 0,                523 },
	{ mark_data1_demo, (int)(sizeof(mark_data1_demo)/sizeof(mark_data1_demo[0])), "data1",   GAME_DEMO,        GAME_REGISTERED0, 797 },
	{ mark_data1_old_demo, (int)(sizeof(mark_data1_old_demo)/sizeof(mark_data1_old_demo[0])), "data1",   GAME_OLD_DEMO,    0,                701 },
	{ mark_portals,    (int)(sizeof(mark_portals)   /sizeof(mark_portals[0])),    "portals", GAME_PORTALS,     0,                245 },
	{ mark_hw_pak4,    (int)(sizeof(mark_hw_pak4)   /sizeof(mark_hw_pak4[0])),    "hw",      GAME_HEXENWORLD,  0,                 98 },
	{ mark_hw_pak4,    (int)(sizeof(mark_hw_pak4)   /sizeof(mark_hw_pak4[0])),    "hw",      GAME_HEXENWORLD,  0,                102 }
};

#define	MAX_CONTENTDATA	(int)(sizeof(contentdata)/sizeof(contentdata[0]))

/* this graphic needs to be in the pak file to use registered features */
static const unsigned short pop[] =
{
	0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x0000, 0x6600, 0x0000, 0x0000, 0x0000, 0x6600, 0x0000,
	0x0000, 0x0066, 0x0000, 0x0000, 0x0000, 0x0000, 0x0067, 0x0000,
	0x0000, 0x6665, 0x0000, 0x0000, 0x0000, 0x0000, 0x0065, 0x6600,
	0x0063, 0x6561, 0x0000, 0x0000, 0x0000, 0x0000, 0x0061, 0x6563,
	0x0064, 0x6561, 0x0000, 0x0000, 0x0000, 0x0000, 0x0061, 0x6564,
	0x0064, 0x6564, 0x0000, 0x6469, 0x6969, 0x6400, 0x0064, 0x6564,
	0x0063, 0x6568, 0x6200, 0x0064, 0x6864, 0x0000, 0x6268, 0x6563,
	0x0000, 0x6567, 0x6963, 0x0064, 0x6764, 0x0063, 0x6967, 0x6500,
	0x0000, 0x6266, 0x6769, 0x6a68, 0x6768, 0x6a69, 0x6766, 0x6200,
	0x0000, 0x0062, 0x6566, 0x6666, 0x6666, 0x6666, 0x6562, 0x0000,
	0x0000, 0x0000, 0x0062, 0x6364, 0x6664, 0x6362, 0x0000, 0x0000,
	0x0000, 0x0000, 0x0000, 0x0062, 0x6662, 0x0000, 0x0000, 0x0000,
	0x0000, 0x0000, 0x0000, 0x0061, 0x6661, 0x0000, 0x0000, 0x0000,
	0x0000, 0x0000, 0x0000, 0x0000, 0x6500, 0x0000, 0x0000, 0x0000,
	0x0000, 0x0000, 0x0000, 0x0000, 0x6400, 0x0000, 0x0000, 0x0000
};

static char *FSERR_MakePath_BUF (const char *caller, int linenum, int base,
				 char *buf, size_t siz, const char *path);
static char *FSERR_MakePath_VABUF (const char *caller, int linenum, int base,
				char *buf, size_t siz, const char *format, ...)
							FUNC_PRINTF(6,7);
static char *do_MakePath_VA (int base, int *error, char *buf, size_t siz,
					const char *format, va_list args)
							FUNC_PRINTF(5,0);

/*
All of Quake's data access is through a hierchal file system, but the contents
of the file system can be transparently merged from several sources.

The "base directory" is the path to the directory holding the exe and all game
directories.  The sys_* files pass this to host_init in quakeparms_t->basedir.
This can be overridden with the "-basedir" command line parm to allow code
debugging in a different directory.  The base directory is only used during
filesystem initialization.

The "game directory" is the first tree on the search path and directory that
all generated files (savegames, screenshots, demos, config files) will be saved
to.  This can be overridden with the "-game" command line parameter.  The game
directory can never be changed while quake is executing.  This is a precacution
against having a malicious server instruct clients to write files over areas
they shouldn't.
*/


static unsigned int check_known_paks (const char *dir, int paknum, int numfiles, unsigned short crc)
{
	if (paknum >= MAX_PAKDATA)
		return GAME_MODIFIED;

	if (strcmp(dir, pakdata[paknum].dirname) != 0)
		return GAME_MODIFIED;	/* Raven didn't ship like that */

	if (numfiles != pakdata[paknum].numfiles)
	{
		switch (paknum)
		{
		case 0:	/* demo ?? */
			if (numfiles == demo_pakdata[0].numfiles &&
					crc == demo_pakdata[0].crc)
				return GAME_DEMO;
			/* oem ?? */
			if (numfiles == oem0_pakdata[0].numfiles &&
					crc == oem0_pakdata[0].crc)
				return GAME_OEM0;
			/* old version of demo ?? */
			if (numfiles == old_pakdata[2].numfiles &&
					crc == old_pakdata[2].crc)
				return GAME_OLD_DEMO;
			/* old cdrom version ?? */
			if (numfiles == old_pakdata[0].numfiles &&
					crc == old_pakdata[0].crc)
				return GAME_OLD_CDROM0;
			/* old oem version ?? */
			if (numfiles == old_pakdata[3].numfiles &&
					crc == old_pakdata[3].crc)
				return GAME_OLD_OEM0;
			/* not original: */
			return GAME_MODIFIED;
		case 1:	/* old cdrom version ?? */
			if (numfiles == old_pakdata[1].numfiles &&
					crc == old_pakdata[1].crc)
				return GAME_OLD_CDROM1;
			/* not original: */
			return GAME_MODIFIED;
		case 2:	/* old oem version ?? */
			if (numfiles == old_pakdata[4].numfiles &&
					crc == old_pakdata[4].crc)
				return GAME_OLD_OEM2;
			/* not original: */
			return GAME_MODIFIED;
		case 4:	/* old HW version ?? */
			if (numfiles == old_pakdata[5].numfiles &&
					crc == old_pakdata[5].crc)
				return GAME_HEXENWORLD;
			/* not original: */
			return GAME_MODIFIED;
		default:/* not original */
			return GAME_MODIFIED;
		}
	}

	if (crc != pakdata[paknum].crc)
		return GAME_MODIFIED;	/* not original */

	/* both crc and numfiles are good, we are still original */
	switch (paknum)
	{
	case 0:	/* pak0 of full version 1.11 */
		return GAME_REGISTERED0;
	case 1:	/* pak1 of full version 1.11 */
		return GAME_REGISTERED1;
	case 2:	/* bundle version */
		return GAME_OEM2;
	case 3:	/* mission pack */
		return GAME_PORTALS;
	case 4:	/* hexenworld */
		return GAME_HEXENWORLD;
	}

	return GAME_MODIFIED;	/* we shouldn't reach here */
}

/*
=================
zip_has_marks

Does this ONE archive hold every listed member, each at its exact size?
=================
*/
static qboolean zip_has_marks (zippack_t *zip, const contentmark_t *marks, int nummarks)
{
	int		i, j, key;
	qboolean	found;

	for (i = 0; i < nummarks; i++)
	{
		found = false;
		key = Hash_GenerateKeyString (&zip->hash, marks[i].name, false);
		for (j = Hash_First (&zip->hash, key); j != -1; j = Hash_Next (&zip->hash, j))
		{
			if (q_strcasecmp (zip->files[j].name, marks[i].name) != 0)
				continue;
			/* Right name, wrong size is a NO rather than a keep-looking:
			 * whatever this archive is, it is not the edition being asked
			 * about, and a duplicate entry further down the chain that did
			 * match would describe a repack we cannot vouch for. */
			if (zip->files[j].filelen != marks[i].filelen)
				return false;
			found = true;
			break;
		}
		if (!found)
			return false;	/* not in this archive at all */
	}

	return true;
}

/*
=================
check_known_zip

The container-agnostic half of check_known_paks.

check_known_paks fingerprints the CONTAINER: a CRC over the .pak directory plus
its file count.  A .pk3 has an entirely different directory format, so no
archive can ever produce a matching CRC.  An install repacked as archives --
which is the point of pk3 support, and about half the disk -- therefore mounted
every one of its files correctly and then identified as nothing at all, which
is not merely quiet: FS_Init ends by refusing to start without an edition
(uhexen2-f1i7).

So ask what is INSIDE instead.  That is a fair trade because these flags answer
"which edition's data is this", never "is this licensed": every reader of them
is a version or content-availability check -- PR_GamecodeAvailable declines the
bundled 1.11 gamecode for other editions, precache_sound2..4 skip assets an
edition lacks, GAME_PORTALS decides which player classes exist, and the rest
print or reject mix'n'match installs.  The engine even runs the free 1997 demo
as a first-class case and points a user with no data at a download helper.

Matched within ONE archive rather than across the searchpath.  That keeps the
per-container attribution the pak path has -- pak0's content and pak1's content
stay separate flags, so mixing editions is still detectable -- and it means a
mod that happens to override a marker file cannot demote a real install.

Listed: the v1.11 content sets, the Nov. 1997 demo's pak0, the Aug. 1997
(0.42) demo's pak0, and HexenWorld 0.11 and 0.14 - 0.15's hw/pak4 (#130).
The pre-1.11 CDs, OEM bundle and HexenWorld 0.09 have no marks: none is
at hand to read.  An unrecognised archive falls through to GAME_MODIFIED.
=================
*/
static unsigned int check_known_zip (const char *dir, zippack_t *zip, qboolean *whole)
{
	unsigned int	flags = 0, taken = 0;
	int		i;

	*whole = false;

	for (i = 0; i < MAX_CONTENTDATA; i++)
	{
		if (strcmp(dir, contentdata[i].dirname) != 0)
			continue;	/* Raven didn't ship it there */
		if (zip_has_marks (zip, contentdata[i].marks, contentdata[i].nummarks))
		{
			flags |= contentdata[i].gameflag;
			taken |= contentdata[i].supersedes;
			if (zip->numfiles == contentdata[i].numfiles)
				*whole = true;
		}
	}

	return flags & ~taken;
}

/* A pack is a single line in developer output, not a new SYS snapshot
 * field: the path command already lists every mounted archive on demand. */
static unsigned int FS_DetailFlags (void)
{
#if !defined(SERVERONLY) && !defined(H2W)
	if (!isDedicated)
		return _PRINT_SAFE | _PRINT_NONOTIFY | _PRINT_DEVEL;
#endif
	return _PRINT_TERMONLY;
}

static void FS_ReportPack (const char *path, int files, qboolean zip)
{
	unsigned int flags = FS_DetailFlags ();
	if (flags == _PRINT_TERMONLY)
	{
		Sys_Printf ("Added %s %s (%i files)\n", zip ? "archive" : "packfile", path, files);
		return;
	}

	/* Leave user-directory and external archives unambiguous. */
	if (fs_basedir && *fs_basedir)
	{
		size_t len = strlen (fs_basedir);
		if (!strncmp (path, fs_basedir, len))
		{
			if (IS_DIR_SEPARATOR(path[len]))
				path += len + 1;
			else if (IS_DIR_SEPARATOR(fs_basedir[len - 1]))
				path += len;
		}
	}
	CON_Printf (flags, "Pack: %s (%i file%s)\n", path, files, files == 1 ? "" : "s");
}

/*
=================
FS_LoadPackFile

Takes a path to a pak file.  Loads the header and directory.
=================
*/
static pack_t *FS_LoadPackFile (const char *packfile, int paknum, qboolean base_fs, unsigned int *preview)
{
	dpackheader_t	header;
	int	i, numpackfiles, numfiles, key;
	long	paksize;
	pakfiles_t	*newfiles;
	pack_t		*pack;
	FILE		*packhandle;
	dpackfile_t	info[MAX_FILES_IN_PACK];
	unsigned short	crc;

	packhandle = FS_FOpen (packfile, "rb");
	if (!packhandle)
		return NULL;

	if (fseek (packhandle, 0, SEEK_END) != 0 ||
	    (paksize = ftell (packhandle)) <= 0 ||
	    fseek (packhandle, 0, SEEK_SET) != 0)
	{
		Sys_Printf ("WARNING: %s is not a packfile, ignored\n", packfile);
		goto pak_error;
	}

	if (fread (&header, 1, sizeof(header), packhandle) != sizeof(header) ||
	    header.id[0] != 'P' || header.id[1] != 'A' ||
	    header.id[2] != 'C' || header.id[3] != 'K')
	{
		Sys_Printf ("WARNING: %s is not a packfile, ignored\n", packfile);
		goto pak_error;
	}

	header.dirofs = LittleLong (header.dirofs);
	header.dirlen = LittleLong (header.dirlen);

	/* The directory is read into info[] above, so dirlen itself has to
	 * fit it, not just the entry count dirlen / sizeof(dpackfile_t)
	 * rounds down to: dirlen = 131135 claims 2048 entries and then
	 * writes 63 bytes past the array.  A ragged dirlen is not a whole
	 * number of entries either.  And the directory has to lie inside
	 * the file, or the fread below parses whatever the stack held. */
	if (header.dirlen < 0 || header.dirofs < 0 ||
	    header.dirlen % (int) sizeof(dpackfile_t) != 0 ||
	    header.dirlen > MAX_FILES_IN_PACK * (int) sizeof(dpackfile_t) ||
	    /* long long, not long: long is 32 bits on Windows, where two
	     * in-range ints can sum past it. */
	    (long long) header.dirofs + header.dirlen > (long long) paksize)
	{
		Sys_Printf ("WARNING: %s has a bad directory (dirlen: %i, dirofs: %i), ignored\n",
					packfile, header.dirlen, header.dirofs);
		goto pak_error;
	}

	numpackfiles = header.dirlen / sizeof(dpackfile_t);

	if (!numpackfiles)
	{
		Sys_Printf ("WARNING: %s has no files, ignored\n", packfile);
		goto pak_error;
	}

	/* malloc, NOT Z_Malloc -- see the note on the zip directory below.
	 * MAX_FILES_IN_PACK * sizeof(pakfiles_t) is 2048 * 72 = 144 KB, so ONE
	 * full pak is 7% of the client's 2 MB zone and a mod shipping a dozen
	 * exhausts it outright.  Every field is written by the parse loop below,
	 * so nothing depends on Z_Malloc's zeroing.  uhexen2-mm4l */
	newfiles = (pakfiles_t *) malloc (numpackfiles * sizeof(pakfiles_t));
	if (!newfiles)
		Sys_Error ("%s: out of memory for %i pak entries", __thisfunc__, numpackfiles);

	if (fseek (packhandle, header.dirofs, SEEK_SET) != 0 ||
	    fread (info, 1, header.dirlen, packhandle) != (size_t) header.dirlen)
	{
		Sys_Printf ("WARNING: %s: short read on directory, ignored\n", packfile);
		free (newfiles);
		goto pak_error;
	}

	/* crc the directory */
	CRC_Init (&crc);
	for (i = 0; i < header.dirlen; i++)
		CRC_ProcessByte (&crc, ((byte *)info)[i]);

	pack = (pack_t *) Z_Malloc (sizeof(pack_t), Z_MAINZONE);
	/* get the hash table size from the number of files in the pak */
	for (i = 1; i < MAX_FILES_IN_PACK; i <<= 1)
	{
		if (i > numpackfiles)
			break;
	}
	Hash_Allocate(&pack->hash, i);

	/* Parse the directory, skipping entries that cannot be served --
	 * the same per-entry refusal the zip path makes, for the same
	 * reason: one bad member should not cost the whole archive, and a
	 * member kept with a bogus offset or length fails much later and
	 * much stranger (a negative filelen leaks the reopened FILE *, a
	 * negative filepos serves the pak header as file content). */
	numfiles = 0;
	for (i = 0; i < numpackfiles; i++)
	{
		const char	*nul;
		size_t		namelen;
		int		filepos, filelen;

		/* The name field is PAK_PATH_LENGTH bytes and need not be
		 * NUL-terminated -- a name using all 56 is legitimate -- so
		 * copy it bounded instead of handing it to a string copy
		 * that reads on into filepos/filelen and the next entries.
		 * 56 < MAX_QPATH, so the result always fits. */
		nul = (const char *) memchr (info[i].name, '\0', PAK_PATH_LENGTH);
		namelen = nul ? (size_t) (nul - info[i].name) : PAK_PATH_LENGTH;
		if (!namelen)
		{
			Sys_Printf ("WARNING: %s: entry %i has no name, skipped\n",
						packfile, i);
			continue;
		}
		filepos = LittleLong(info[i].filepos);
		filelen = LittleLong(info[i].filelen);
		if (filepos < 0 || filelen < 0 ||
		    (long long) filepos + filelen > (long long) paksize)
		{
			Sys_Printf ("WARNING: %s: entry %.*s lies outside the packfile, skipped\n",
						packfile, (int) namelen, info[i].name);
			continue;
		}
		memcpy (newfiles[numfiles].name, info[i].name, namelen);
		newfiles[numfiles].name[namelen] = '\0';
		newfiles[numfiles].filepos = filepos;
		newfiles[numfiles].filelen = filelen;
		key = Hash_GenerateKeyString (&pack->hash, newfiles[numfiles].name, false);
		Hash_Add (&pack->hash, key, numfiles);
		numfiles++;
	}

	if (!numfiles)
	{
		Sys_Printf ("WARNING: %s has no usable files, ignored\n", packfile);
		Hash_Free (&pack->hash);
		Z_Free (pack);
		free (newfiles);
		goto pak_error;
	}

	qerr_strlcpy(__thisfunc__, __LINE__, pack->filename, packfile, MAX_OSPATH);
	pack->handle = packhandle;
	pack->numfiles = numfiles;
	pack->files = newfiles;

	if (preview)
		*preview |= check_known_paks ("portals", paknum, numpackfiles, crc);
	else
	{
		gameflags |= base_fs ? check_known_paks (fs_gamedir_nopath, paknum, numpackfiles, crc) : GAME_MODIFIED;
		FS_ReportPack (packfile, numfiles, false);
	}
	return pack;
pak_error:
	fclose (packhandle);
	return NULL;
}


/*
================
FS_ZipRead

miniz I/O callback.  We do not use miniz's own stdio layer: Ironwail's trimmed
copy is built with MINIZ_NO_STDIO, and we want FS_FOpen anyway so that UTF-8
archive paths keep working on Windows.
================
*/
static size_t FS_ZipRead (void *opaque, mz_uint64 ofs, void *buf, size_t n)
{
	FILE	*f = (FILE *) opaque;

	if (fseek (f, (long) ofs, SEEK_SET) != 0)
		return 0;
	return fread (buf, 1, n, f);
}


/*
================
FS_ZipDataOffset

Resolve where a STORED entry's bytes actually start.

The central directory records the offset of the entry's *local* header, not of
its data, and the local header carries its own name and extra-field lengths
which are permitted to differ from the central copies -- so the data offset
cannot be computed from central-directory information alone.  Read the 30-byte
local header and use its lengths.

Done lazily on first open rather than for every entry at mount time: a large
pk3 would otherwise pay thousands of seeks up front for entries the map may
never touch.
================
*/
#define ZIP_LOCALHDR_SIZE	30
#define ZIP_LOCALHDR_SIG	0x04034b50

static int FS_ZipDataOffset (zippack_t *zip, mz_uint64 localhdr)
{
	byte	hdr[ZIP_LOCALHDR_SIZE];
	unsigned int	sig;
	unsigned int	namelen, extralen;

	if (fseek (zip->handle, (long) localhdr, SEEK_SET) != 0)
		return -1;
	if (fread (hdr, 1, ZIP_LOCALHDR_SIZE, zip->handle) != ZIP_LOCALHDR_SIZE)
		return -1;

	/* little-endian on the wire regardless of host byte order */
	sig = (unsigned int)hdr[0] | ((unsigned int)hdr[1] << 8) |
	      ((unsigned int)hdr[2] << 16) | ((unsigned int)hdr[3] << 24);
	if (sig != ZIP_LOCALHDR_SIG)
		return -1;

	namelen  = (unsigned int)hdr[26] | ((unsigned int)hdr[27] << 8);
	extralen = (unsigned int)hdr[28] | ((unsigned int)hdr[29] << 8);

	localhdr += ZIP_LOCALHDR_SIZE + namelen + extralen;
	if (localhdr > (mz_uint64) 0x7fffffff)
		return -1;	/* past what fseek()/filepos can address; inflate instead */

	return (int) localhdr;
}


/*
================
FS_LoadZipFile

Mount a .pk3/.zip as a searchpath.  Returns NULL (quietly enough) on anything
malformed -- a bad archive should cost the user a warning, not a Sys_Error,
because unlike pak0.pak these are optional content the engine never shipped.
================
*/
static zippack_t *FS_LoadZipFile (const char *zipfile, qboolean base_fs, unsigned int *preview)
{
	zippack_t	*zip;
	FILE		*handle;
	long		filesize;
	mz_uint		i, numentries;
	int		numfiles, hashsize, key;
	zipfiles_t	*newfiles;
	mz_zip_archive_file_stat	stat;

	handle = FS_FOpen (zipfile, "rb");
	if (!handle)
		return NULL;

	if (fseek (handle, 0, SEEK_END) != 0)
		goto zip_error;
	filesize = ftell (handle);
	if (filesize <= 0)
		goto zip_error;

	zip = (zippack_t *) Z_Malloc (sizeof(zippack_t), Z_MAINZONE);
	memset (zip, 0, sizeof(zippack_t));
	zip->handle = handle;
	zip->archive.m_pRead = FS_ZipRead;
	zip->archive.m_pIO_opaque = handle;

	if (!mz_zip_reader_init (&zip->archive, (mz_uint64) filesize, 0))
	{
		Sys_Printf ("WARNING: %s is not a valid zip archive, ignored\n", zipfile);
		Z_Free (zip);
		goto zip_error;
	}

	/* mz_zip_reader_get_num_files() sits inside a large block Ironwail
	 * disabled; m_total_files is the public field it would have returned. */
	numentries = zip->archive.m_total_files;
	if (!numentries)
	{
		Sys_Printf ("WARNING: %s has no files, ignored\n", zipfile);
		mz_zip_reader_end (&zip->archive);
		Z_Free (zip);
		goto zip_error;
	}
	if (numentries > MAX_FILES_IN_ZIP)
	{
		Sys_Printf ("WARNING: %s has %u files (max. allowed is %i), ignored\n",
				zipfile, (unsigned int) numentries, MAX_FILES_IN_ZIP);
		mz_zip_reader_end (&zip->archive);
		Z_Free (zip);
		goto zip_error;
	}

	/* malloc, NOT Z_Malloc.  uhexen2-mm4l, same failure shape as uhexen2-oq51:
	 * the zone is a fixed 2 MB (1 MB on h2ded) carved once at startup, and
	 * Z_Malloc aborts rather than returning NULL when it runs dry.  This array
	 * is sized by the archive, and the ceiling we set ourselves is 2.5x the
	 * whole pool -- MAX_FILES_IN_ZIP * sizeof(zipfiles_t) is 65536 * 76 =
	 * 4.75 MB -- so the entry-count check above was passing archives the
	 * allocator could not possibly serve.  Worse, the searchpath list holds
	 * every mounted archive at once (up to MAX_PK3_PER_DIR = 64 per gamedir),
	 * so even modest pk3s add up: 64 archives of 400 files each is already
	 * 1.9 MB of a 2 MB zone, and the abort would land wherever the NEXT zone
	 * allocation happened to be.  Only entries [0, numfiles) are ever read and
	 * the loop below writes each one in full, so the zeroing is not missed. */
	newfiles = (zipfiles_t *) malloc (numentries * sizeof(zipfiles_t));
	if (!newfiles)
		Sys_Error ("%s: out of memory for %u zip entries", __thisfunc__,
				(unsigned int) numentries);

	/* smallest power of two that covers the entry count, floor of 16 */
	for (hashsize = 16; (mz_uint) hashsize < numentries; hashsize <<= 1)
		;
	Hash_Allocate (&zip->hash, hashsize);

	numfiles = 0;
	for (i = 0; i < numentries; i++)
	{
		if (!mz_zip_reader_file_stat (&zip->archive, i, &stat))
			continue;
		if (stat.m_is_directory)
			continue;
		if (!stat.m_is_supported)
		{	/* encrypted, or a compression method miniz cannot decode */
			Sys_Printf ("WARNING: %s: unsupported entry %s, skipped\n",
					zipfile, stat.m_filename);
			continue;
		}
		if (stat.m_uncomp_size > (mz_uint64) 0x7fffffff)
		{
			Sys_Printf ("WARNING: %s: entry %s too large, skipped\n",
					zipfile, stat.m_filename);
			continue;
		}
		if (stat.m_method != 0 && stat.m_uncomp_size > (mz_uint64) MAX_ZIP_INFLATE)
		{
			Sys_Printf ("WARNING: %s: deflated entry %s inflates to %u MB, "
					"over the %u MB limit -- skipped\n",
					zipfile, stat.m_filename,
					/* round up, so an entry a little over the
					 * limit cannot print as equal to it */
					(unsigned int) ((stat.m_uncomp_size
						+ (1 << 20) - 1) >> 20),
					(unsigned int) (MAX_ZIP_INFLATE >> 20));
			continue;
		}
		if (strlen(stat.m_filename) >= MAX_QPATH)
		{	/* a name we could never look up: every FS entry point takes a
			 * MAX_QPATH buffer, so this entry is unreachable by design */
			Sys_Printf ("WARNING: %s: entry name too long, skipped: %s\n",
					zipfile, stat.m_filename);
			continue;
		}

		q_strlcpy (newfiles[numfiles].name, stat.m_filename, MAX_QPATH);
		newfiles[numfiles].index = i;
		newfiles[numfiles].filelen = (int) stat.m_uncomp_size;
		/* STORED entries get a real offset resolved on first open; anything
		 * else is flagged as needing inflation.  -1 means "not yet resolved". */
		newfiles[numfiles].filepos = (stat.m_method == 0) ? -1 : -2;

		/* Hash_GenerateKeyString(caseSensitive=false) matches how the pak path
		 * indexes, so a pk3 authored on a case-sensitive filesystem resolves
		 * the same way a pak does. */
		key = Hash_GenerateKeyString (&zip->hash, newfiles[numfiles].name, false);
		Hash_Add (&zip->hash, key, numfiles);
		numfiles++;
	}

	if (!numfiles)
	{
		Sys_Printf ("WARNING: %s has no usable files, ignored\n", zipfile);
		Hash_Free (&zip->hash);
		free (newfiles);
		mz_zip_reader_end (&zip->archive);
		Z_Free (zip);
		goto zip_error;
	}

	q_strlcpy (zip->filename, zipfile, MAX_OSPATH);
	zip->numfiles = numfiles;
	zip->files = newfiles;

	/* An archive counts as content the original game never shipped unless it
	 * is a whole Raven pak repacked: its marks match an edition AND it holds
	 * exactly as many members as that pak, the pair of facts check_known_paks
	 * reads off a pak (numfiles and the directory CRC).  The one reader is the
	 * "modified games need the full version" check at the end of FS_Init.  A
	 * registered install satisfies it whatever this says, but the demo does
	 * not, so a faithful demo pk3 must not count as modified, and a demo pk3
	 * with anything added still does.  GitHub #130. */
	{
		qboolean	whole = false;
		if (preview)
			*preview |= check_known_zip ("portals", zip, &whole);
		else
		{
			if (base_fs)
				gameflags |= check_known_zip (fs_gamedir_nopath, zip, &whole);
			if (!whole)
				gameflags |= GAME_MODIFIED;
			FS_ReportPack (zipfile, numfiles, true);
		}
	}
	return zip;

zip_error:
	fclose (handle);
	return NULL;
}


/*
================
FS_ZipReadEntry

Inflate a DEFLATED entry straight into a caller-supplied buffer.  buf must hold
entry->filelen bytes.  Returns false on a corrupt stream.
================
*/
static qboolean FS_ZipReadEntry (zippack_t *zip, const zipfiles_t *entry, void *buf)
{
	if (!entry->filelen)
		return true;	/* nothing to do; an empty entry is not an error */
	return mz_zip_reader_extract_to_mem (&zip->archive, entry->index, buf,
						(size_t) entry->filelen, 0) ? true : false;
}

static void FS_FreePack (pack_t *pack)
{
	fclose (pack->handle);
	free (pack->files);
	Hash_Free (&pack->hash);
	Z_Free (pack);
}

static void FS_FreeZip (zippack_t *zip)
{
	mz_zip_reader_end (&zip->archive);
	fclose (zip->handle);
	free (zip->files);
	Hash_Free (&zip->hash);
	Z_Free (zip);
}


/*
================
FS_UnwindSearchpaths

Pops and frees every searchpath entry above `mark', leaving fs_searchpaths
at `mark'.  The three callers that used to open-code this loop -- FS_Gamedir,
Host_Game_f's reset and FS_Init's mission pack rollback -- differ only in
whether they narrate what they removed.

Centralised because of fs_portals_path_id: an id that outlives the entries it
names is worse than no id at all, since PR_ShouldSubstituteProgs matches on it
to decide the file it found belongs to the mission pack.  A removal path that
forgot to clear it would hand that gate a stale answer.  uhexen2-5vb6.
================
*/
static void FS_UnwindSearchpaths (searchpath_t *mark, qboolean verbose)
{
	searchpath_t	*next;

	while (fs_searchpaths != mark)
	{
		if (fs_searchpaths->pack)
		{
			if (verbose)
				CON_Printf (FS_DetailFlags (), "Removed packfile %s\n", fs_searchpaths->pack->filename);
			FS_FreePack (fs_searchpaths->pack);
		}
		else if (fs_searchpaths->zip)
		{
			if (verbose)
				CON_Printf (FS_DetailFlags (), "Removed archive %s\n", fs_searchpaths->zip->filename);
			FS_FreeZip (fs_searchpaths->zip);
		}
		else if (verbose)
		{
			CON_Printf (FS_DetailFlags (), "Removed path %s\n", fs_searchpaths->filename);
		}
		if (fs_portals_path_id && fs_searchpaths->path_id == fs_portals_path_id)
			fs_portals_path_id = 0;
		next = fs_searchpaths->next;
		Z_Free (fs_searchpaths);
		fs_searchpaths = next;
	}
}

/* The preview and mount must see the same archives, including the cap. */
static int FS_ListZips (const char *scandir, char zipnames[][MAX_QPATH])
{
	fsfind_t find;
	const char *name;
	int count = 0;

	for (name = Sys_FindFirstFile (&find, scandir, "*.pk3"); name; name = Sys_FindNextFile (&find))
	{
		if (count == MAX_PK3_PER_DIR)
		{
			Sys_Printf ("WARNING: more than %i pk3 files in %s, ignoring the rest\n",
				    MAX_PK3_PER_DIR, scandir);
			break;
		}
		q_strlcpy (zipnames[count++], name, MAX_QPATH);
	}
	Sys_FindClose (&find);
	return count;
}


/*
================
FS_AddGameDirectory

Sets fs_gamedir, fs_userdir and fs_gamedir_nopath.  adds the directory
to the head of the path, then loads and adds pak1.pak pak2.pak ...
================
*/
static void FS_AddGameDirectory (const char *dir, qboolean base_fs)
{
	unsigned int	path_id;
	searchpath_t	*search;
	pack_t		*pak;
	char	pakfile[MAX_OSPATH];
	qboolean do_userdir = false;
	int	i;

	qerr_strlcpy(__thisfunc__, __LINE__, fs_gamedir_nopath, dir,
						sizeof(fs_gamedir_nopath));
	FSERR_MakePath_BUF (__thisfunc__, __LINE__, FS_BASEDIR,
				fs_gamedir, sizeof(fs_gamedir), dir);
	FSERR_MakePath_BUF (__thisfunc__, __LINE__, FS_USERBASE,
				fs_userdir, sizeof(fs_userdir), dir);

/* assign a path_id to this game directory */
	if (fs_searchpaths)
		path_id = fs_searchpaths->path_id << 1;
	else	path_id = 1U;

	/* Recorded where it is assigned rather than recomputed by walking the
	 * searchpath later: this is the one place that sees every add, including
	 * Host_Game_f's runtime one. */
	if (!q_strcasecmp(dir, "portals"))
		fs_portals_path_id = path_id;

#if DO_USERDIRS
add_pakfile:
#endif
/* add any pak files in the format pak0.pak pak1.pak, ...
 * unlike Quake, Hexen II can't stop at first unavailable
 * pak: the mission pack has only pak3, hw has only pak4.
 */
	for (i = 0; i < 10; i++)
	{
		FSERR_MakePath_VABUF (__thisfunc__, __LINE__,
					(do_userdir) ? FS_USERDIR : FS_GAMEDIR,
					pakfile, sizeof(pakfile), "pak%i.pak", i);
		pak = FS_LoadPackFile (pakfile, i, base_fs, NULL);
		if (!pak) continue;
		search = (searchpath_t *) Z_Malloc (sizeof(searchpath_t), Z_MAINZONE);
		search->path_id = path_id;
		search->pack = pak;
		search->next = fs_searchpaths;
		fs_searchpaths = search;
	}

/* add any .pk3 archives in this directory, alphabetically.
 *
 * Pushed after the numbered paks and before the loose directory, so the
 * resulting search order is: loose files, then pk3s, then paks.  That mirrors
 * QSS and FTE -- an archive can override pak content, a loose file can override
 * both -- and it is the order people already expect from Quake engines.
 *
 * Load order within the pk3s is ascending by name, which (because each is
 * pushed onto the head) makes the alphabetically *last* archive win.  Same
 * convention as pak1 overriding pak0.  uhexen2-pzha.
 */
	{
		char		zipnames[MAX_PK3_PER_DIR][MAX_QPATH];
		int		numzips, j;
		const char	*scandir = (do_userdir) ? fs_userdir : fs_gamedir;

		numzips = FS_ListZips (scandir, zipnames);

		/* Sys_FindFirstFile makes no ordering promise -- readdir order is
		 * filesystem order, not alphabetical -- so sort rather than assume. */
		if (numzips > 1)
			qsort (zipnames, numzips, MAX_QPATH, FS_CompareZipNames);

		for (j = 0; j < numzips; j++)
		{
			zippack_t	*zip;

			FSERR_MakePath_VABUF (__thisfunc__, __LINE__,
						(do_userdir) ? FS_USERDIR : FS_GAMEDIR,
						pakfile, sizeof(pakfile), "%s", zipnames[j]);
			zip = FS_LoadZipFile (pakfile, base_fs, NULL);
			if (!zip) continue;
			search = (searchpath_t *) Z_Malloc (sizeof(searchpath_t), Z_MAINZONE);
			search->path_id = path_id;
			search->zip = zip;
			search->next = fs_searchpaths;
			fs_searchpaths = search;
		}
	}

/* add the directory itself to the search path.  unlike Quake,
 * Hexen II does this ~after~ adding the pakfiles in this dir,
 * so that the dir itself will be placed above the pakfiles in
 * the search order which, in turn, will allow override files.
 */
	search = (searchpath_t *) Z_Malloc (sizeof(searchpath_t), Z_MAINZONE);
	if (do_userdir)
		qerr_strlcpy(__thisfunc__, __LINE__, search->filename, fs_userdir, MAX_OSPATH);
	else	qerr_strlcpy(__thisfunc__, __LINE__, search->filename, fs_gamedir, MAX_OSPATH);
	search->path_id = path_id;
	search->next = fs_searchpaths;
	fs_searchpaths = search;

	if (do_userdir)
		return;
	do_userdir = true;

#if DO_USERDIRS
/* add user's directory to the search path and
 * add any pak files in the user's directory.
 */
	if (strcmp(fs_gamedir, fs_userdir))
	{
		Sys_mkdir (fs_userdir, true);
		goto add_pakfile;
	}
#endif
}

#ifdef H2W_INTEGRATED
/* Keep the local game's paths alive, but out of the server's search order.
 * Only temporary HW/mod entries above the base are freed on disconnect. */
static searchpath_t *fs_hw_saved_paths;
static char fs_hw_saved_game[MAX_QPATH];
static char fs_hw_saved_gamedir[MAX_OSPATH], fs_hw_saved_userdir[MAX_OSPATH];
static unsigned int fs_hw_saved_flags;

qboolean FS_HWGamedir (const char *dir)
{
	const unsigned char *p = (const unsigned char *)dir;

	/* A wire string must be one safe directory component, not a console
	 * command, traversal, absolute path, or reserved local base directory. */
	if (!*p || strlen(dir) >= MAX_QPATH || !strcmp(dir, ".") ||
	    strstr(dir, "..") || !q_strcasecmp(dir, "data1") ||
	    !q_strcasecmp(dir, "portals"))
		return false;
	for (; *p; p++)
		if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
		      (*p >= '0' && *p <= '9') || *p == '_' || *p == '-' || *p == '.'))
			return false;

	if (!fs_hw_saved_paths)
	{
		fs_hw_saved_paths = fs_searchpaths;
		q_strlcpy (fs_hw_saved_game, fs_gamedir_nopath, sizeof(fs_hw_saved_game));
		q_strlcpy (fs_hw_saved_gamedir, fs_gamedir, sizeof(fs_hw_saved_gamedir));
		q_strlcpy (fs_hw_saved_userdir, fs_userdir, sizeof(fs_hw_saved_userdir));
		fs_hw_saved_flags = gameflags;
		fs_searchpaths = fs_base_searchpaths;
	}
	else
		FS_UnwindSearchpaths (fs_base_searchpaths, false);
	Cache_Flush ();
	FS_AddGameDirectory ("hw", false);
	if (q_strcasecmp(dir, "hw"))
		FS_AddGameDirectory (dir, false);
	return true;
}

void FS_HWRestore (void)
{
	if (!fs_hw_saved_paths)
		return;
	Cache_Flush ();
	FS_UnwindSearchpaths (fs_base_searchpaths, false);
	fs_searchpaths = fs_hw_saved_paths;
	fs_hw_saved_paths = NULL;
	gameflags = fs_hw_saved_flags;
	q_strlcpy (fs_gamedir_nopath, fs_hw_saved_game, sizeof(fs_gamedir_nopath));
	q_strlcpy (fs_gamedir, fs_hw_saved_gamedir, sizeof(fs_gamedir));
	q_strlcpy (fs_userdir, fs_hw_saved_userdir, sizeof(fs_userdir));
}
#endif

/*
================
FS_Gamedir

Sets the gamedir and path to a different directory.

Hexen II uses this for setting the game directory from a -game
command line argument.

HexenWorld uses this to set the gamedir on both server and client
sides while the game is running: The client calls this upon every
map change from within CL_ParseServerData(), and the Server calls
this upon a gamedir command from within SV_Gamedir_f().
================
*/
#ifdef H2W
static inline void set_hw_dir (void) { /* helper for FS_Gamedir () */
	qerr_strlcpy(__thisfunc__, __LINE__, fs_gamedir_nopath, "hw",
					sizeof(fs_gamedir_nopath));
	FSERR_MakePath_BUF (__thisfunc__, __LINE__, FS_BASEDIR,
				fs_gamedir, sizeof(fs_gamedir), "hw");
	FSERR_MakePath_BUF (__thisfunc__, __LINE__, FS_USERBASE,
				fs_userdir, sizeof(fs_userdir), "hw");
	#ifdef SERVERONLY
	/* change the *gamedir serverinfo properly */
	Info_SetValueForStarKey (svs.info, "*gamedir", "hw", MAX_SERVERINFO_STRING);
	#endif
}
#endif

void FS_Gamedir (const char *dir)
{
	if (!*dir || !strcmp(dir, ".") || strstr(dir, "..") || strstr(dir, "/") || strstr(dir, "\\") || strstr(dir, ":"))
	{
		if (!host_initialized)
			Sys_Error ("gamedir should be a single directory name, not a path\n");
		else {
			Con_Printf("gamedir should be a single directory name, not a path\n");
			return;
		}
	}

	if (!q_strcasecmp(fs_gamedir_nopath, dir))
		return;		/* still the same */

/* free up any current game dir info: our top searchpath dir will be hw
 * and any gamedirs set before by this very procedure will be removed.
 * since hexen2 doesn't use this during game execution there will be no
 * changes for it: it has portals or data1 at the top.
 */
	FS_UnwindSearchpaths (fs_base_searchpaths, false);

/* flush all data, so it will be forced to reload */
#if !defined(SERVERONLY)
	Cache_Flush ();
#endif

/* check for reserved gamedirs */
	if (!q_strcasecmp(dir, "hw"))
	{
#if defined(H2W)
	/* that we reached here means the hw server decided to abandon
	 * whatever the previous mod it was running and went back to
	 * pure hw. weird.. do as he wishes anyway and adjust our variables. */
		set_hw_dir ();
#elif defined(H2W_INTEGRATED)
	/* The HexenWorld client lives inside a plain Hexenwail launch whose
	 * base searchpaths were built for data1 (+ portals).  The H2W server
	 * keeps hw in its base because it was started with -game hw; this
	 * client was not, so the server-directed gamedir must be mounted now
	 * or every model/sound/map it references (hw/pak4.pak especially) is
	 * unresolvable -- the world itself included. */
		FS_AddGameDirectory (dir, false);
#else	/* hexen2 case: */
	/* hw is reserved for hexenworld only. hexen2 shouldn't use it */
		Con_Printf ("WARNING: Gamedir not set to hw :\n"
			    "It is reserved for HexenWorld.\n");
#endif	/* H2W */
		return;
	}

	if (!q_strcasecmp(dir, "portals"))
	{
	/* no hw server is supposed to set gamedir to portals
	 * and hw must be above portals in hierarchy. this is
	 * actually a hypothetical case.
	 * as for hexen2, it cannot reach here.  */
#ifdef H2W
		set_hw_dir ();
#endif
		return;
	}

	if (!q_strcasecmp(dir, "data1"))
	{
	/* another hypothetical case: no hw mod is supposed to
	 * do this and hw must stay above data1 in hierarchy.
	 * as for hexen2, it can only reach here by a silly
	 * command line argument like -game data1, ignore it. */
#ifdef H2W
		set_hw_dir ();
#endif
		return;
	}

/* a new gamedir: let's set it here. */
	FS_AddGameDirectory(dir, false);
#if defined(H2W) && defined(SERVERONLY)
/* change the *gamedir serverinfo properly */
	Info_SetValueForStarKey (svs.info, "*gamedir", dir, MAX_SERVERINFO_STRING);
#endif
}


/*
==============================================================================

FILE I/O within QFS

==============================================================================
*/

long		fs_filesize;	/* size of the last file opened through QFS */
int		file_from_pak;	/* ZOID: global indicating that file came from a pak */

/* OS path of the searchpath entry that satisfied the last lookup; see
 * FS_LastFileSource().  Tracked alongside fs_filesize / file_from_pak. */
static char	fs_lastfile_source[MAX_OSPATH];


/*
===========
FS_CopyFile

Copies the FROMPATH file as TOPATH file, creating any dirs needed.
Used for saving the game. Returns 0 on success, non-zero on error.
===========
*/
/* NOTE: reachable from the background save worker (Host_CopyFiles), so this
 * must stay free of both zone allocation and console output — neither is
 * thread-safe. FS_CreatePath only needs a mutable copy, which the stack
 * provides, and failures are reported by the caller, which names both paths. */
int FS_CopyFile (const char *frompath, const char *topath)
{
	char	tmp[MAX_OSPATH];
	int	err;

	if (!frompath || !topath)
		return 1;
	if (q_strlcpy(tmp, topath, sizeof(tmp)) >= sizeof(tmp))
		return 1;
	/* create directories up to the dest file */
	err = FS_CreatePath(tmp);
	if (err != 0)
		return err;

	return Sys_CopyFile (frompath, topath);
}

#define	COPY_READ_BUFSIZE		8192	/* BUFSIZ */
int FS_WriteFileFromHandle (FILE *fromfile, const char *topath, size_t size)
{
	char	buf[COPY_READ_BUFSIZE];
	FILE	*out;
/*	off_t	remaining, count;*/
	size_t	remaining, count;
	char	tmp[MAX_OSPATH];
	int	err;

	if (!fromfile || !topath)
	{
		Con_Printf ("%s: null input\n", __thisfunc__);
		return 1;
	}
	if (q_strlcpy(tmp, topath, sizeof(tmp)) >= sizeof(tmp))
	{
		Con_Printf ("%s: path too long\n", __thisfunc__);
		return 1;
	}

	/* create directories up to the dest file */
	err = FS_CreatePath(tmp);
	if (err != 0)
	{
		Con_Printf ("%s: unable to create directory\n", __thisfunc__);
		return err;
	}

	out = FS_FOpen (topath, "wb");
	if (!out)
	{
		Con_Printf ("%s: unable to create %s\n", topath, __thisfunc__);
		return 1;
	}

	remaining = size;
	while (remaining)
	{
		if (remaining < sizeof(buf))
			count = remaining;
		else	count = sizeof(buf);

		if (fread(buf, 1, count, fromfile) != count)
			break;
		if (fwrite(buf, 1, count, out) != count)
			break;

		remaining -= count;
	}

	fclose (out);

	return (remaining == 0)? 0 : 1;
}

/*
============
FS_WriteFile

The filename will be prefixed by the current game directory
Returns 0 on success, 1 on error.
============
*/
int FS_WriteFile (const char *filename, const void *data, size_t len)
{
	FILE	*f;
	char	name[MAX_OSPATH];
	size_t	size;
	int	err;

	FS_MakePath_BUF (FS_USERDIR, &err, name, sizeof(name), filename);
	if (err)
	{
		Host_Error("%s: %d: string buffer overflow!", __thisfunc__, __LINE__);
		return 1;
	}

	f = FS_FOpen (name, "wb");
	if (!f)
	{
		Con_Printf ("Error opening %s\n", filename);
		return 1;
	}

	Sys_Printf ("%s: %s\n", __thisfunc__, name);
	size = fwrite (data, 1, len, f);
	fclose (f);
	if (size != len)
	{
		Con_Printf ("Error in writing %s\n", filename);
		return 1;
	}
	return 0;
}


/*
============
FS_CreatePath

Creates directory under user's path, making parent directories
as needed. The path must either be a path to a file, or, if the
full path is meant to be created, it must have the trailing path
seperator. Returns 0 on success, non-zero on error.
============
*/
int FS_CreatePath (char *path)
{
	char	*ofs, c;
	int	err = 0;
	size_t	offset;

	if (!path || !*path)
	{
		Con_Printf ("%s: no path!\n", __thisfunc__);
		return 1;
	}

	if (strstr(path, ".."))
	{
		Con_Printf ("Relative pathnames are not allowed.\n");
		return 1;
	}

	offset = strlen(host_parms->userdir);
	if (offset && strstr(path, host_parms->userdir) != path)
	{
		Sys_Error ("Attempted to create a directory out of user's path");
		return 1;
	}

	ofs = path + offset;
	if (*ofs == '\0')	/* not necessarily an error. */
		return 0;
	/* check for the path separator after the userdir. */
	if (IS_DIR_SEPARATOR(*ofs))
		ofs++;
	else if (offset)
	{
		/* if the userdir itself has no trailing DIRSEP
		 * either, then it is a bad path: */
		if (!IS_DIR_SEPARATOR(host_parms->userdir[offset - 1]))
		{
			Con_Printf ("%s: bad path\n", __thisfunc__);
			return 1;
		}
	}

	for ( ; *ofs; ofs++)
	{
		c = *ofs;
		if (IS_DIR_SEPARATOR(c))
		{	/* create the directory */
			*ofs = 0;
			err = Sys_mkdir (path, false);
			*ofs = c;
			if (err)
				break;
		}
	}

	return err;
}


/*
===========
FS_ResolveCasePath

On case-sensitive filesystems (Linux), resolve a path with case-insensitive
matching. Walks each component of relpath under basedir, scanning directories
for case-insensitive matches. Returns true and writes result to resolved
(size MAX_OSPATH) on success.
===========
*/
#ifndef PLATFORM_WINDOWS
static qboolean FS_ResolveCasePath (const char *basedir, const char *relpath, char *resolved)
{
	char		buf[MAX_OSPATH];
	const char	*p, *end;
	DIR		*dir;
	struct dirent	*ent;

	q_strlcpy (buf, basedir, sizeof(buf));

	p = relpath;
	while (*p)
	{
		/* extract next path component */
		end = p;
		while (*end && *end != '/')
			end++;

		dir = opendir (buf);
		if (!dir)
			return false;

		{
			char component[MAX_QPATH];
			size_t len = end - p;
			qboolean found = false;

			if (len >= sizeof(component))
				len = sizeof(component) - 1;
			memcpy (component, p, len);
			component[len] = '\0';

			while ((ent = readdir(dir)) != NULL)
			{
				if (!q_strcasecmp(ent->d_name, component))
				{
					q_strlcat (buf, "/", sizeof(buf));
					q_strlcat (buf, ent->d_name, sizeof(buf));
					found = true;
					break;
				}
			}
			closedir (dir);
			if (!found)
				return false;
		}

		p = end;
		if (*p == '/')
			p++;
	}

	q_strlcpy (resolved, buf, MAX_OSPATH);
	return true;
}
#endif

/*
===========
FS_OpenFile_Internal

Internal function - finds the file in the search path, returns fs_filesize.
If silent is true, suppresses error messages for missing files.

If paks_only is true the directory entries are skipped and only pak members
can satisfy the lookup.  FS_AddGameDirectory links a gamedir's bare directory
entry ABOVE its pak entries on purpose (see the comment there), so a loose
file permanently hides the pak copy of the same name; this is the only way to
reach the copy underneath without moving the loose file out of the way.  A
flag through the one loop rather than a second copy of it: the two searches
must stay in step on case folding, hashing and the fs_filesize /
file_from_pak / fs_lastfile_source state every caller reads afterwards.
uhexen2-nt96.
===========
*/
static long FS_OpenFile_Internal (searchpath_t *search, const char *filename, FILE **file,
				  unsigned int *path_id, qboolean silent, qboolean paks_only)
{
	pack_t		*pak;
	char	ospath[MAX_OSPATH];
	int	i, key;

	file_from_pak = 0;
	fs_lastzip = NULL;
	fs_lastzipentry = NULL;

	/* search through the path, one element at a time */
	for (; search; search = search->next)
	{
		if (search->pack)	/* look through all the pak file elements */
		{
			pak = search->pack;
			key = Hash_GenerateKeyString (&pak->hash, filename, false);
			for (i = Hash_First(&pak->hash, key); i != -1; i = Hash_Next(&pak->hash, i))
			{
				if (q_strcasecmp(pak->files[i].name, filename) != 0)
					continue;
				/* found it! */
				fs_filesize = pak->files[i].filelen;
				file_from_pak = 1;
				q_strlcpy (fs_lastfile_source, pak->filename, sizeof(fs_lastfile_source));
				if (path_id)
					*path_id = search->path_id;
				if (!file) /* for FS_FileExists() */
					return fs_filesize;
				/* open a new file on the pakfile */
				*file = FS_FOpen (pak->filename, "rb");
				if (!*file)
					Sys_Error ("Couldn't reopen %s", pak->filename);
				fseek (*file, pak->files[i].filepos, SEEK_SET);
				return fs_filesize;
			}
		}
		else if (search->zip)	/* look through a mounted .pk3 */
		{
			zippack_t	*zip = search->zip;

			key = Hash_GenerateKeyString (&zip->hash, filename, false);
			for (i = Hash_First(&zip->hash, key); i != -1; i = Hash_Next(&zip->hash, i))
			{
				if (q_strcasecmp(zip->files[i].name, filename) != 0)
					continue;
				/* found it! */
				fs_filesize = zip->files[i].filelen;
				/* An archive member is "from a pak" for every purpose that
				 * asks: gamedir provenance, progs substitution, the modified
				 * -content check.  The question those callers are really
				 * asking is "did this come from packaged content rather than
				 * a loose file", and it did. */
				file_from_pak = 1;
				q_strlcpy (fs_lastfile_source, zip->filename, sizeof(fs_lastfile_source));
				if (path_id)
					*path_id = search->path_id;
				if (!file) /* for FS_FileExists() */
					return fs_filesize;

				if (zip->files[i].filepos == -1)
				{	/* STORED, offset not resolved yet */
					mz_zip_archive_file_stat	st;
					int	ofs = -2;

					if (mz_zip_reader_file_stat (&zip->archive, zip->files[i].index, &st))
						ofs = FS_ZipDataOffset (zip, st.m_local_header_ofs);
					/* A local header we cannot parse demotes the entry to the
					 * inflate path rather than failing the lookup: miniz can
					 * still decode it, we just cannot shortcut it. */
					zip->files[i].filepos = (ofs < 0) ? -2 : ofs;
				}

				if (zip->files[i].filepos >= 0)
				{	/* STORED: contiguous plain bytes, serve it like a pak member */
					*file = FS_FOpen (zip->filename, "rb");
					if (!*file)
						Sys_Error ("Couldn't reopen %s", zip->filename);
					fseek (*file, zip->files[i].filepos, SEEK_SET);
					return fs_filesize;
				}

				/* DEFLATED: no FILE * can represent this. */
				*file = NULL;
				fs_lastzip = zip;
				fs_lastzipentry = &zip->files[i];
				return fs_filesize;
			}
		}
		else if (!paks_only)	/* check a file in the directory tree */
		{
			q_snprintf (ospath, sizeof(ospath), "%s/%s",search->filename, filename);
			fs_filesize = Sys_filesize (ospath);
#ifndef PLATFORM_WINDOWS
			if (fs_filesize < 0)
			{	/* case-insensitive fallback for loose files */
				if (FS_ResolveCasePath (search->filename, filename, ospath))
					fs_filesize = Sys_filesize (ospath);
			}
#endif
			if (fs_filesize < 0)
				continue;
			q_strlcpy (fs_lastfile_source, ospath, sizeof(fs_lastfile_source));
			if (path_id)
				*path_id = search->path_id;
			if (!file) /* for FS_FileExists() */
				return fs_filesize;
			*file = FS_FOpen (ospath, "rb");
			if (!*file)
				Sys_Error ("Couldn't reopen %s", ospath);
			return fs_filesize;
		}
	}

	// Only print "can't find" messages when developer >= 1 and not in silent mode
	// (suppresses noise from optional external textures and missing assets)
	if (!silent && developer.integer >= 1)
		Sys_Printf ("%s: can't find %s\n", __thisfunc__, filename);

	if (file) *file = NULL;
	fs_filesize = -1;
	fs_lastfile_source[0] = '\0';
	return fs_filesize;
}

/*
===========
FS_LastFileSource

OS path of the searchpath entry that satisfied the most recent lookup:
the pak file the entry lives in, or the loose file itself.  Empty after a
failed lookup.  Same "state left behind by the last call" contract as
fs_filesize, so read it immediately after the FS_OpenFile / FS_Load*File
whose provenance you want.
===========
*/
const char *FS_LastFileSource (void)
{
	return fs_lastfile_source;
}

/*
===========
FS_OpenFile

Finds the file in the search path, returns fs_filesize.
===========
*/
long FS_OpenFile (const char *filename, FILE **file, unsigned int *path_id)
{
	return FS_OpenFile_Internal (fs_searchpaths, filename, file, path_id, false, false);
}

/*
===========
FS_OpenFileInPak

Same, but only pak members are considered.  Silent, because both callers
report the miss themselves in terms the player can act on.
===========
*/
static long FS_OpenFileInPak (const char *filename, FILE **file, unsigned int *path_id)
{
	return FS_OpenFile_Internal (fs_searchpaths, filename, file, path_id, true, true);
}

/*
===========
FS_OpenFile_Silent

Finds the file in the search path, returns fs_filesize.
Does not print error messages for missing files.
Use for optional file checks (e.g., external textures).
===========
*/
long FS_OpenFile_Silent (const char *filename, FILE **file, unsigned int *path_id)
{
	return FS_OpenFile_Internal (fs_searchpaths, filename, file, path_id, true, false);
}


/*
===========
FS_OpenFileHandle

FS_OpenFile() for callers that want to read incrementally rather than slurp the
whole file.  Fills in the fshandle_t they would otherwise have had to populate
by hand, and -- the reason it exists -- transparently covers DEFLATED .pk3
entries, which FS_OpenFile() cannot express because there is no FILE * position
holding the decompressed bytes.

A loose file, a pak member and a STORED archive entry all come back FILE-backed
and behave exactly as before.  A deflated entry is inflated once here into a
malloc'd buffer that FS_fclose() frees.
===========
*/
static long FS_OpenFileHandle_Internal (const char *filename, fshandle_t *fh,
					unsigned int *path_id, qboolean silent)
{
	FILE	*f;
	long	len;

	if (!fh)
		return -1;

	memset (fh, 0, sizeof(*fh));

	len = silent ? FS_OpenFile_Silent (filename, &f, path_id)
		     : FS_OpenFile (filename, &f, path_id);
	if (len < 0)
		return -1;

	if (f)
	{
		fh->file = f;
		fh->pak = (file_from_pak != 0);
		fh->start = ftell (f);
		fh->length = len;
		fh->pos = 0;
		return len;
	}

	/* deflated archive entry */
	fh->data = (byte *) malloc ((size_t)len + 1);
	if (!fh->data)
	{
		Sys_Printf ("%s: out of memory for %s\n", __thisfunc__, filename);
		return -1;
	}
	fh->data[len] = 0;

	if (!FS_ZipReadEntry (fs_lastzip, fs_lastzipentry, fh->data))
	{
		Sys_Printf ("%s: corrupt deflate stream for %s in %s\n",
			    __thisfunc__, filename, fs_lastzip->filename);
		free (fh->data);
		fh->data = NULL;
		return -1;
	}

	fh->pak = true;		/* it came out of packaged content */
	fh->start = 0;
	fh->length = len;
	fh->pos = 0;
	return len;
}

long FS_OpenFileHandle (const char *filename, fshandle_t *fh, unsigned int *path_id)
{
	return FS_OpenFileHandle_Internal (filename, fh, path_id, false);
}

/* ...and the quiet form, for optional content whose absence is normal:
 * external texture replacements, DDS/KTX sidecars. */
long FS_OpenFileHandle_Silent (const char *filename, fshandle_t *fh, unsigned int *path_id)
{
	return FS_OpenFileHandle_Internal (filename, fh, path_id, true);
}

/*
===========
FS_FileExists

Returns whether the file is found in the hexen2 filesystem.
===========
*/
qboolean FS_FileExists (const char *filename, unsigned int *path_id)
{
	long ret = FS_OpenFile_Silent(filename, NULL, path_id);
	return (ret < 0) ? false : true;
}

/* Archives need not contain directory entries. Match a whole component,
 * not e.g. "textures/demo10" for "textures/demo1". */
qboolean FS_DirectoryExists (const char *dirname)
{
	searchpath_t	*search;
	char		path[MAX_OSPATH];
	size_t		len = strlen (dirname);
	int		i;

	for (search = fs_searchpaths; search; search = search->next)
	{
		if (search->pack || search->zip)
		{
			int count = search->pack ? search->pack->numfiles : search->zip->numfiles;

			for (i = 0; i < count; i++)
			{
				const char *name = search->pack ? search->pack->files[i].name :
								  search->zip->files[i].name;
				if (!q_strncasecmp (name, dirname, len) && name[len] == '/')
					return true;
			}
			continue;
		}
		if (q_snprintf (path, sizeof(path), "%s/%s", search->filename, dirname) >= (int)sizeof(path))
			continue;
		if (Sys_FileType (path) == FS_ENT_DIRECTORY)
			return true;
#ifndef PLATFORM_WINDOWS
		if (FS_ResolveCasePath (search->filename, dirname, path) &&
		    Sys_FileType (path) == FS_ENT_DIRECTORY)
			return true;
#endif
	}
	return false;
}

/*
===========
FS_FileExistsInPak

Is there a copy of the file inside some pak on the search path, whether or
not a loose file is currently hiding it?  Touches no directories, so it costs
a few hash lookups and no syscalls -- ask it first when both questions are
being asked.
===========
*/
qboolean FS_FileExistsInPak (const char *filename, unsigned int *path_id)
{
	long ret = FS_OpenFileInPak(filename, NULL, path_id);
	return (ret < 0) ? false : true;
}

/*
============
FS_FileInGamedir

Reports the existance of a file with read permissions in
fs_gamedir or fs_userdir. *NOT* for files in pakfiles!
============
*/
qboolean FS_FileInGamedir (const char *filename)
{
	int	ret;

	ret = Sys_FileType(FS_MakePath(FS_USERDIR, NULL, filename));
	if (ret & FS_ENT_FILE)
		return true;
	ret = Sys_FileType(FS_MakePath(FS_GAMEDIR, NULL, filename));
	if (ret & FS_ENT_FILE)
		return true;

	return false;
}

/*
============
FS_UserdirHasFile

Is there a loose copy of `filename' in the user directory's `gamedir'?

Not the same question as FS_FileInGamedir(): that one asks about the gamedir
currently set and answers yes for the install directory's copy as well.  This
one is specifically "did the player put their own file in ~/.hexen2?", and it
takes the gamedir by name because the caller need not be asking about the
current one -- fs_userdir tracks the gamedir last *set*.

Resolved the way FS_OpenFile_Internal resolves a loose file, case-fold and
all, so that a hand-copied PROGS.DAT is seen exactly when the searchpath
would have seen it.

False where there is no user directory (Windows, OS/2), and false where the
user directory and the install directory are the same place: that is the test
FS_AddGameDirectory uses to decide whether a userdir searchpath exists at all,
and where it doesn't, the "user's own file" would just be the install's.
============
*/
qboolean FS_UserdirHasFile (const char *gamedir, const char *filename)
{
#if DO_USERDIRS
	char	userpath[MAX_OSPATH];
	char	basepath[MAX_OSPATH];
	char	ospath[MAX_OSPATH];

	FS_MakePath_BUF (FS_USERBASE, NULL, userpath, sizeof(userpath), gamedir);
	FS_MakePath_BUF (FS_BASEDIR, NULL, basepath, sizeof(basepath), gamedir);
	if (!strcmp(userpath, basepath))
		return false;

	q_snprintf (ospath, sizeof(ospath), "%s/%s", userpath, filename);
	if (Sys_FileType(ospath) & FS_ENT_FILE)
		return true;
#ifndef PLATFORM_WINDOWS
	if (FS_ResolveCasePath (userpath, filename, ospath))
		return (Sys_FileType(ospath) & FS_ENT_FILE) ? true : false;
#endif
	return false;
#else
	(void) gamedir;
	(void) filename;
	return false;
#endif	/* DO_USERDIRS */
}

/*
============
FS_LoadFile

Filename are reletive to the quake directory.
Allways appends a 0 byte to the loaded data.
============
*/
#define	LOADFILE_ZONE		0
#define	LOADFILE_HUNK		1
#define	LOADFILE_TEMPHUNK	2
#define	LOADFILE_CACHE		3
#define	LOADFILE_STACK		4
#define	LOADFILE_MALLOC		5

static byte	*loadbuf;
#if !defined(SERVERONLY)
static cache_user_t *loadcache;
#endif
static long		loadsize;
static int		zone_num;

#if defined (SERVERONLY)
#define Draw_BeginDisc()
#define Draw_EndDisc()
#endif

/* Allocate-and-read tail, shared by the searchpath loader below and by
 * FS_LoadHunkFileFromOSPath().  Consumes `h': it is closed either way. */
/* Allocation half of FS_ReadIntoBuffer(), split out so the archive path can
 * obtain a destination buffer by exactly the same rules before inflating into
 * it -- same hunk tags, same LOADFILE_STACK reuse, same Sys_Error on failure.
 * uhexen2-pzha. */
static byte *FS_AllocLoadBuffer (const char *path, int usehunk, long len)
{
	byte	*buf;
	char	base[32];

	/* Every allocator below but malloc takes an int size, and the
	 * terminator write at the end indexes by the full long.  A loose
	 * file past 2 GB -- Sys_filesize reports its real size on Unix --
	 * would truncate len+1 to a small or negative int, get a buffer
	 * to match, and then write the terminator gigabytes past it.
	 * Nothing loadable whole can be that large anyway: the zip path
	 * already refuses entries over 0x7fffffff, and len+1 has to fit
	 * the int as well, so the line is one byte lower here. */
	if (len < 0 || len >= 0x7fffffffL)
		Sys_Error ("%s: %s is too large to load (%ld bytes)",
					__thisfunc__, path, len);

/* extract the file's base name for hunk tag */
	COM_FileBase (path, base, sizeof(base));
	buf = NULL;	/* quiet compiler warning */

	switch (usehunk)
	{
	case LOADFILE_HUNK:
		buf = (byte *) Hunk_AllocName (len+1, base);
		break;
	case LOADFILE_TEMPHUNK:
		buf = (byte *) Hunk_TempAlloc (len+1);
		break;
	case LOADFILE_ZONE:
		buf = (byte *) Z_Malloc (len+1, zone_num);
		break;
#if !defined(SERVERONLY)
	case LOADFILE_CACHE:
		buf = (byte *) Cache_Alloc (loadcache, len+1, base);
		break;
#endif
	case LOADFILE_STACK:
		if (len < loadsize)
			buf = loadbuf;
		else
			buf = (byte *) Hunk_TempAlloc (len+1);
		break;
	case LOADFILE_MALLOC:
		buf = (byte *) malloc (len+1);
		break;
	default:
		Sys_Error ("%s: bad usehunk", __thisfunc__);
	}

	if (!buf)
		Sys_Error ("%s: not enough space for %s", __thisfunc__, path);

	((byte *)buf)[len] = 0;

	return buf;
}

static byte *FS_ReadIntoBuffer (FILE *h, const char *path, int usehunk, long len)
{
	byte	*buf;
	size_t	nread;

	buf = FS_AllocLoadBuffer (path, usehunk, len);

	Draw_BeginDisc ();
	nread = fread (buf, 1, (size_t)len, h);
	fclose (h);
	Draw_EndDisc ();

	/* A short read means the length the filesystem promised and the bytes
	 * that actually arrived disagree -- a truncated pak member, an I/O
	 * error, a file rewritten under us.  Every caller sizes its parsing from
	 * fs_filesize rather than from what was read, so the gap has to be
	 * filled rather than left: Hunk_AllocName() hands back zeroed memory,
	 * but malloc(), Cache_Alloc() and the LOADFILE_STACK buffer do not, and
	 * on those paths the tail of a short read is whatever the allocator was
	 * holding, which the caller then parses as file content.  Zeroing keeps
	 * the hunk paths behaving exactly as before and extends that behaviour
	 * to the rest; the warning is what turns a genuine short read from
	 * silent into diagnosable.  Deliberately not an error: the loaders'
	 * contract is unchanged, which is what kept 9f52d0a6a from touching
	 * this.  uhexen2-huys. */
	if (nread < (size_t)len)
	{
		memset (buf + nread, 0, (size_t)len - nread);
		Sys_Printf ("WARNING: %s: short read on %s (%lu of %ld bytes)\n",
			    __thisfunc__, path, (unsigned long)nread, len);
	}

	return buf;
}


/*
===========
FS_ReadZipIntoBuffer

Inflate the DEFLATED archive entry that the preceding FS_OpenFile() landed on.

Called instead of FS_ReadIntoBuffer() when that lookup returned a length with a
NULL FILE *; see the fs_lastzip commentary above.  Allocates by the same rules,
so from the caller's side the only difference is where the bytes came from.
===========
*/
static byte *FS_ReadZipIntoBuffer (const char *path, int usehunk, long len)
{
	byte	*buf;

	buf = FS_AllocLoadBuffer (path, usehunk, len);

	Draw_BeginDisc ();
	if (!FS_ZipReadEntry (fs_lastzip, fs_lastzipentry, buf))
	{
		/* Matches FS_ReadIntoBuffer's short-read contract rather than
		 * erroring: callers size their parsing from fs_filesize, so the
		 * buffer has to be fully defined either way. */
		memset (buf, 0, (size_t)len);
		Sys_Printf ("WARNING: %s: corrupt deflate stream for %s in %s\n",
			    __thisfunc__, path, fs_lastzip->filename);
	}
	Draw_EndDisc ();

	return buf;
}

static byte *FS_LoadFile (const char *path, int usehunk, unsigned int *path_id)
{
	FILE	*h;
	long	len;

/* look for it in the filesystem or pack files */
	len = FS_OpenFile (path, &h, path_id);
	if (len < 0)
		return NULL;

	if (!h)		/* deflated archive entry -- inflate rather than read */
		return FS_ReadZipIntoBuffer (path, usehunk, len);

	return FS_ReadIntoBuffer (h, path, usehunk, len);
}

byte *FS_LoadHunkFileFromOSPath (const char *ospath)
{
	FILE	*h;
	long	len;

	len = Sys_filesize (ospath);
	if (len < 0)
		return NULL;
	h = FS_FOpen (ospath, "rb");
	if (!h)
		return NULL;

	/* Callers read fs_filesize, file_from_pak and FS_LastFileSource() as
	 * state left behind by the load.  PR_LoadProgs() uses fs_filesize three
	 * times -- the size print, the CRC over the whole file, and the strings
	 * bounds check -- so a stale one there corrupts the CRC and the bounds
	 * check silently rather than failing. */
	fs_filesize = len;
	file_from_pak = 0;
	q_strlcpy (fs_lastfile_source, ospath, sizeof(fs_lastfile_source));

	return FS_ReadIntoBuffer (h, ospath, LOADFILE_HUNK, len);
}

byte *FS_LoadHunkFile (const char *path, unsigned int *path_id)
{
	return FS_LoadFile (path, LOADFILE_HUNK, path_id);
}

byte *FS_LoadHunkFileFromPak (const char *path, unsigned int *path_id)
{
	FILE	*h;
	long	len;

	len = FS_OpenFileInPak (path, &h, path_id);
	if (len < 0)
		return NULL;

	if (!h)		/* deflated archive entry -- inflate rather than read */
		return FS_ReadZipIntoBuffer (path, LOADFILE_HUNK, len);

	/* FS_OpenFileInPak has already left fs_filesize, file_from_pak and
	 * fs_lastfile_source describing the pak member, exactly as FS_OpenFile
	 * does for FS_LoadFile above -- PR_LoadProgs' provenance line reads all
	 * three and must name the pak, not the loose file it stepped over. */
	return FS_ReadIntoBuffer (h, path, LOADFILE_HUNK, len);
}

byte *FS_LoadZoneFile (const char *path, int zone_id, unsigned int *path_id)
{
	zone_num = zone_id;
	return FS_LoadFile (path, LOADFILE_ZONE, path_id);
}

byte *FS_LoadTempFile (const char *path, unsigned int *path_id)
{
	return FS_LoadFile (path, LOADFILE_TEMPHUNK, path_id);
}

#if !defined(SERVERONLY)
void FS_LoadCacheFile (const char *path, struct cache_user_s *cu, unsigned int *path_id)
{
	loadcache = cu;
	FS_LoadFile (path, LOADFILE_CACHE, path_id);
}
#endif

/* uses temp hunk if larger than bufsize */
byte *FS_LoadStackFile (const char *path, void *buffer, long bufsize, unsigned int *path_id)
{
	byte	*buf;

	loadbuf = (byte *)buffer;
	loadsize = bufsize;
	buf = FS_LoadFile (path, LOADFILE_STACK, path_id);

	return buf;
}

/* returns malloc'd memory */
byte *FS_LoadMallocFile (const char *path, unsigned int *path_id)
{
	return FS_LoadFile (path, LOADFILE_MALLOC, path_id);
}


/*
==============================================================================

MISC CONSOLE COMMANDS

==============================================================================
*/

/*
============
FS_ListSearchSubdirs

Enumerates subdirectories of <relpath> across all loose (non-pak)
searchpath gamedirs.  Higher-priority gamedirs are scanned first;
duplicate names (case-insensitive) are skipped.  Archive (pak and pk3) entries
are ignored.
============
*/
int FS_ListSearchSubdirs (const char *relpath, char dirs[][64], int maxdirs)
{
	searchpath_t	*search;
	char		path[MAX_OSPATH];
	char		buf[64][64];
	int		count = 0;
	int		i, n, j;

	if (!relpath || !dirs || maxdirs <= 0)
		return 0;

	for (search = fs_searchpaths; search && count < maxdirs; search = search->next)
	{
		/* Archives are skipped, pk3s as well as paks: a zip searchpath has
		 * no filename, and listing "/<relpath>" from the filesystem root
		 * would offer whatever directories happen to live there. */
		if (search->pack || search->zip)
			continue;
		q_snprintf (path, sizeof(path), "%s/%s", search->filename, relpath);
		n = Sys_ListDirectories (path, buf, 64);
		for (i = 0; i < n && count < maxdirs; i++)
		{
			qboolean dup = false;
			for (j = 0; j < count; j++)
			{
				if (!q_strcasecmp(dirs[j], buf[i]))
				{
					dup = true;
					break;
				}
			}
			if (!dup)
			{
				q_strlcpy (dirs[count], buf[i], 64);
				count++;
			}
		}
	}

	return count;
}


/*
============
FS_Path_f
Prints the search path to the console
============
*/
static void FS_Path_f (void)
{
	searchpath_t	*s;

	Con_Printf ("Current search path:\n");
	for (s = fs_searchpaths ; s ; s = s->next)
	{
		if (s == fs_base_searchpaths)
			Con_Printf ("----------\n");
		if (s->pack)
			Con_Printf ("%s (%i files)\n", s->pack->filename, s->pack->numfiles);
		else if (s->zip)	/* a pk3 has no filename of its own: name the archive */
			Con_Printf ("%s (%i files)\n", s->zip->filename, s->zip->numfiles);
		else
			Con_Printf ("%s\n", s->filename);
	}
}

/*
==============================================================================

NAME LISTING (console listers and tab-completion)

The listers below all share one name list. Only one list can be live at a
time, which is fine because every caller is synchronous: it reads the names
and calls FS_FreeNameList() before returning. Each scan drops whatever the
previous caller left behind, so a caller that bails out early cannot leak.

==============================================================================
*/
#if !defined(SERVERONLY)	/* dedicated servers dont need these commands */

#define MAX_LISTNAMES	256	/* max number of names to list */
#define MAX_GAMEDIRS	128	/* max subdirectories probed for "game" */
static int	listname_count = 0;
static char	*listnames[MAX_LISTNAMES];

/*
===========
FS_FreeNameList
Releases the names handed out by the last scan.
===========
*/
void FS_FreeNameList (void)
{
	while (listname_count)
		Z_Free (listnames[--listname_count]);
}

/*
===========
addListName
Adds one already-trimmed name to the list, skipping names that
are already there (case-insensitively, so the same file reached
through two searchpaths is only offered once).
Returns 0 if the name is skipped, the new count if it is added,
or -1 when the list is full.
===========
*/
static int addListName (const char *name)
{
	int	j;

	if (listname_count >= MAX_LISTNAMES)
	{
		Con_Printf ("WARNING: reached maximum number of names to list\n");
		return -1;
	}

	for (j = 0; j < listname_count; j++)
	{
		if (! q_strcasecmp(listnames[j], name))
			return 0;	/* duplicated name. skip. */
	}

	listnames[listname_count] = Z_Strdup (name);
	return (++listname_count);
}

/*
===========
addFileName
Prefix-filters a filename, strips its extension and adds it.
The prefix is matched against the name with the extension still
on, which is what the maplist command has always done.
===========
*/
static int addFileName (const char *filename, const char *partial, size_t len_partial, const char *ext)
{
	char	cur_name[MAX_QPATH];
	size_t	extlen = strlen(ext);
	size_t	len;

	if (len_partial)
	{
		if (q_strncasecmp(partial, filename, len_partial) != 0)
			return 0;	/* doesn't match the prefix. skip. */
	}

	len = q_strlcpy (cur_name, filename, sizeof(cur_name));
	if (len >= sizeof(cur_name))
		return 0;	/* truncated: not a name we could hand back */
	if (len <= extlen)
		return 0;

	len -= extlen;
	if (q_strcasecmp(&cur_name[len], ext) != 0)
		return 0;

	cur_name[len] = 0;

	return addListName (cur_name);
}

/* Unix fnmatch filters loose maps before addFileName can compare the
 * extension case-insensitively. Windows wildcards already ignore case. */
#ifdef _WIN32
#define BSP_GLOB "*.bsp"
#else
#define BSP_GLOB "*.[bB][sS][pP]"
#endif

/*
===========
FS_ScanFiles
Walks every searchpath collecting files with the given extension.
subdir names a directory below the gamedir ("maps"), or is NULL to
scan the gamedir root, in which case pak entries in subdirectories
are ignored. Fills the shared name list.
===========
*/
static void FS_ScanFilesEx (const char *subdir, const char *ext, const char *prefix, size_t preLen, qboolean reset)
{
	searchpath_t	*search;
	fsfind_t	find;
	const char	*findname, *glob;
	char		pakdir[MAX_QPATH];
	char		pattern[MAX_QPATH];
	size_t		dirlen;

	if (reset)
		FS_FreeNameList ();

	pakdir[0] = 0;
	if (subdir)
		q_snprintf (pakdir, sizeof(pakdir), "%s/", subdir);
	dirlen = strlen (pakdir);
	if (!strcmp(ext, ".bsp"))
		glob = BSP_GLOB;
	else
	{
		q_snprintf (pattern, sizeof(pattern), "*%s", ext);
		glob = pattern;
	}

	for (search = fs_searchpaths; search; search = search->next)
	{
		if (search->pack)
		{
			int i = 0;
			for (; i < search->pack->numfiles; ++i)
			{
				const char *name = search->pack->files[i].name;

				if (dirlen)
				{
					if (strncmp(pakdir, name, dirlen) != 0)
						continue;
					name += dirlen;
				}
				else if (strchr(name, '/'))
					continue;	/* gamedir root only */

				if (addFileName(name, prefix, preLen, ext) < 0)
					return;
			}
		}
		else if (search->zip)
		{
			/* A mounted .pk3 lists its members the way a pak does.  Without
			 * this branch a zip searchpath fell through to the loose-file
			 * scan below with an empty filename, so maplist, the map menu,
			 * randmap and the demo/cfg/sky listings saw nothing inside any
			 * pk3 and globbed "/maps" at the filesystem root instead. */
			int i = 0;
			for (; i < search->zip->numfiles; ++i)
			{
				const char *name = search->zip->files[i].name;

				if (dirlen)
				{
					if (strncmp(pakdir, name, dirlen) != 0)
						continue;
					name += dirlen;
				}
				else if (strchr(name, '/'))
					continue;	/* gamedir root only */

				if (addFileName(name, prefix, preLen, ext) < 0)
					return;
			}
		}
		else
		{
			findname = Sys_FindFirstFile(&find,
					subdir ? va("%s/%s", search->filename, subdir) : search->filename,
					glob);
			while (findname)
			{
				if (addFileName(findname, prefix, preLen, ext) < 0)
				{
					Sys_FindClose (&find);
					return;
				}
				findname = Sys_FindNextFile (&find);
			}
			Sys_FindClose (&find);
		}
	}
}

/* The common case: one extension, starting a fresh list. */
static void FS_ScanFiles (const char *subdir, const char *ext, const char *prefix, size_t preLen)
{
	FS_ScanFilesEx (subdir, ext, prefix, preLen, true);
}

/*
===========
fillMatches
Hands the scanned names to a tab-completion caller in the
ListCommands() shape: fills buf[pos+i], returns the count added.
===========
*/
static int fillMatches (const char **buf, int pos)
{
	int	i;

	if (!buf)
		return 0;

	for (i = 0; i < listname_count; i++)
	{
		if (pos + i >= MAX_MATCHES)
			break;
		buf[pos + i] = listnames[i];
	}

	return i;
}

/*
===========
ListMaps
Console tab-completion lister for map names.
===========
*/
int ListMaps (const char *prefix, const char **buf, int pos)
{
	FS_ScanFiles ("maps", ".bsp", prefix, (prefix == NULL) ? 0 : strlen(prefix));
	return fillMatches (buf, pos);
}

/*
===========
ListDemos
Console tab-completion lister for demo names. Demos live in the
gamedir root, and CL_Record_f writes them through FS_USERDIR, so
on platforms with a user directory the freshly recorded ones are
picked up from that searchpath entry rather than the basedir one.
===========
*/
int ListDemos (const char *prefix, const char **buf, int pos)
{
	FS_ScanFiles (NULL, ".dem", prefix, (prefix == NULL) ? 0 : strlen(prefix));
	return fillMatches (buf, pos);
}

/*
===========
ListCfgs
Console tab-completion lister for "exec" targets: .cfg basenames in
the gamedir root across every searchpath.  That includes the user
directory, so a config the player wrote themselves completes the same
as the shipped ones.
===========
*/
int ListCfgs (const char *prefix, const char **buf, int pos)
{
	FS_ScanFiles (NULL, ".cfg", prefix, (prefix == NULL) ? 0 : strlen(prefix));
	return fillMatches (buf, pos);
}

/*
===========
ListSkies
Console tab-completion lister for "sky" targets.

Sky_LoadSkyBox builds gfx/env/<name>_<suf>.<ext> for suf in rt/bk/lf/
ft/up/dn, trying png, then tga, then pcx.  So the set of valid names is
exactly the set of files matching gfx/env/*_rt.<ext> with the suffix
trimmed -- the right face is enough to offer a name, and demanding all
six would reject a half-installed skybox that the loader itself accepts
face by face.

Names ending in '_' are not a separate case: Sky_LoadSkyBox only skips
the separator it would otherwise double, so "moon" and "moon_" resolve
to the same files and "moon" is the form to offer.
===========
*/
int ListSkies (const char *prefix, const char **buf, int pos)
{
	size_t	preLen = (prefix == NULL) ? 0 : strlen(prefix);

	FS_ScanFilesEx ("gfx/env", "_rt.png", prefix, preLen, true);
	FS_ScanFilesEx ("gfx/env", "_rt.tga", prefix, preLen, false);
	FS_ScanFilesEx ("gfx/env", "_rt.pcx", prefix, preLen, false);
	return fillMatches (buf, pos);
}

/*
===========
ListSaves
Console tab-completion lister for "save" and "load" targets.

The console commands take an arbitrary name, unlike the menu's fixed
s0..sN / ms0..msN slots, so this enumerates whatever is actually there:
directories directly under fs_userdir holding an info.dat.  That file is
what Host_Loadgame_f reads first, so its presence is the same test the
loader applies -- a directory without one would complete and then fail.

Offered for "save" as well as "load" so overwriting an existing save is
as easy to type as loading it.  New names simply have nothing to
complete against, which is correct.
===========
*/
int ListSaves (const char *prefix, const char **buf, int pos)
{
	char	alldirs[MAX_GAMEDIRS][MAX_QPATH];
	char	path[MAX_OSPATH];
	size_t	preLen = (prefix == NULL) ? 0 : strlen(prefix);
	int	numdirs, i;

	FS_FreeNameList ();

	numdirs = Sys_ListDirectories (fs_userdir, alldirs, MAX_GAMEDIRS);

	for (i = 0; i < numdirs; i++)
	{
		if (preLen && q_strncasecmp(prefix, alldirs[i], preLen) != 0)
			continue;
		q_snprintf (path, sizeof(path), "%s/%s/info.dat", fs_userdir, alldirs[i]);
		if (Sys_FileType(path) != FS_ENT_FILE)
			continue;
		if (addListName(alldirs[i]) < 0)
			break;
	}

	return fillMatches (buf, pos);
}

/*
===========
FS_IsGamedir
Is basedir/dir a game data directory? This is the one definition of
"mod directory" -- the mods menu and "game" tab-completion both use it.

It answers "would a player call this a mod", not "can the engine mount
it": Host_Game_f mounts any directory that exists and never consults
this, so a directory rejected here is not unusable, only undiscoverable.
That distinction is why the test is deliberately generous -- a mod that
fails it is one the player installed and then cannot find.
===========
*/
qboolean FS_IsGamedir (const char *basedir, const char *dir)
{
	char	path[MAX_OSPATH];
	fsfind_t	find;
	const char	*findname;
	qboolean	found;
	int	i;

	q_snprintf (path, sizeof(path), "%s/%s/progs.dat", basedir, dir);
	if (Sys_FileType(path) == FS_ENT_FILE)
		return true;

	/* ...or hwprogs.dat.  A HexenWorld mod carries gamecode just as much as a
	 * Hexen II one does.  Six of the thirty-nine mods in the reference corpus
	 * (docs/MODS_CORPUS.md) ship a loose hwprogs.dat and nothing this function
	 * used to recognise -- db, hexarena, hwctf, hwcycle, rk and siege -- so
	 * every one of them was invisible to the mods menu and to "game"
	 * tab-completion while "game <dir>" accepted it without complaint.
	 * The Hexen II client still cannot run them; the mods menu tags them and
	 * refuses to select them.  Being listed and marked beats not existing.
	 * uhexen2-3m0h. */
	q_snprintf (path, sizeof(path), "%s/%s/hwprogs.dat", basedir, dir);
	if (Sys_FileType(path) == FS_ENT_FILE)
		return true;

	for (i = 0; i < 10; i++)
	{
		q_snprintf (path, sizeof(path), "%s/%s/pak%d.pak", basedir, dir, i);
		if (Sys_FileType(path) == FS_ENT_FILE)
			return true;
	}

	/* ...or any .pk3.  A mod shipped as a single archive is still a mod, and
	 * without this it would mount correctly but never appear in the mods menu
	 * or in "game" tab-completion.  Unlike the pak probe above this cannot be
	 * a fixed set of names, since pk3s carry arbitrary ones.  uhexen2-pzha. */
	q_snprintf (path, sizeof(path), "%s/%s", basedir, dir);
	findname = Sys_FindFirstFile (&find, path, "*.pk3");
	found = (findname != NULL);
	Sys_FindClose (&find);
	if (found)
		return true;

	/* ...or a maps/ directory holding at least one .bsp.  A pure map pack
	 * ships no gamecode and no archive -- it runs on the base game's
	 * progs.dat -- but it is still a mod the player dropped in and expects to
	 * see listed.  fo4d (a seventeen-level mission) and tt in the corpus are
	 * exactly this shape, and both were invisible.  The .bsp probe matters:
	 * a bare maps/ directory, or one holding only .lit or .ent sidecars, is
	 * not a map pack.  uhexen2-3m0h. */
	q_snprintf (path, sizeof(path), "%s/%s/maps", basedir, dir);
	if (Sys_FileType(path) != FS_ENT_DIRECTORY)
		return false;

	findname = Sys_FindFirstFile (&find, path, BSP_GLOB);
	found = (findname != NULL);
	Sys_FindClose (&find);

	return found;
}

/* Start below all mods. Then visit each portals root in mount order:
 * any archive in that root beats the preceding root's loose file, and
 * the root's loose directory beats all its archives. No searchpath is
 * linked into the live game and the loaders report into local flags. */
qboolean FS_ProbeCampaigns (qboolean loose[2])
{
	const char *roots[] = { fs_basedir, host_parms->userdir };
	unsigned int flags = 0;
	qboolean packed = false;
	char dir[MAX_OSPATH], path[MAX_OSPATH], zips[MAX_PK3_PER_DIR][MAX_QPATH];
	int r, i, count;

	if (loose)
	{
		packed = FS_OpenFile_Internal (fs_base_nomp_searchpaths, "progs.dat", NULL, NULL, true, true) >= 0;
		loose[0] = packed && FS_OpenFile_Internal (fs_base_nomp_searchpaths, "progs.dat", NULL, NULL, true, false) >= 0
				&& !file_from_pak;
		loose[1] = loose[0];
	}
	for (r = 0; r < 2; r++)
	{
		searchpath_t entry = {0};
		if (r && !strcmp (roots[0], roots[1]))
			break;
		if (q_snprintf (dir, sizeof(dir), "%s/portals", roots[r]) >= (int)sizeof(dir) ||
		    Sys_FileType (dir) != FS_ENT_DIRECTORY)
			continue;
		count = FS_ListZips (dir, zips);
		for (i = 0; i < 10 + count; i++)
		{
			if (i < 10)
			{
				if ((!loose && i != 3) ||
				    q_snprintf (path, sizeof(path), "%s/pak%i.pak", dir, i) >= (int)sizeof(path))
					continue;
				entry.pack = FS_LoadPackFile (path, i, true, &flags);
			}
			else
			{
				if (q_snprintf (path, sizeof(path), "%s/%s", dir, zips[i - 10]) >= (int)sizeof(path))
					continue;
				entry.zip = FS_LoadZipFile (path, true, &flags);
			}
			if (!entry.pack && !entry.zip)
				continue;
			if (loose && FS_OpenFile_Internal (&entry, "progs.dat", NULL, NULL, true, true) >= 0)
			{
				packed = true;
				loose[1] = false;
			}
			if (entry.pack)
				FS_FreePack (entry.pack);
			else
				FS_FreeZip (entry.zip);
			entry.pack = NULL;
			entry.zip = NULL;
			if (!loose && (flags & GAME_PORTALS))
				return true;
		}
		if (loose && packed)
		{
			q_strlcpy (entry.filename, dir, sizeof(entry.filename));
			if (FS_OpenFile_Internal (&entry, "progs.dat", NULL, NULL, true, false) >= 0)
				loose[1] = true;
		}
	}
	return (flags & GAME_PORTALS) != 0;
}

/*
===========
ListGames
Console tab-completion lister for "game" targets. Unlike the mods
menu, which renders data1 and portals as fixed rows and so leaves
them out of its scan, this offers everything Host_Game_f accepts:
data1 unconditionally (it is accepted without a filesystem probe),
portals when it is installed, and every other game data directory.
===========
*/
int ListGames (const char *prefix, const char **buf, int pos)
{
	char	alldirs[MAX_GAMEDIRS][MAX_QPATH];
	size_t	preLen = (prefix == NULL) ? 0 : strlen(prefix);
	int	numdirs, i;

	FS_FreeNameList ();

	/* fs_basedir, not host_parms->basedir: Host_Game_f resolves its
	 * argument against the former, which -basedir moves.  uhexen2-5mhd. */
	if (!preLen || !q_strncasecmp(prefix, "data1", preLen))
		addListName ("data1");

	if ((!preLen || !q_strncasecmp(prefix, "portals", preLen)) && FS_ProbeCampaigns (NULL))
		addListName ("portals");

	/* Both roots, for the same reason the mods menu walks both: a gamedir
	 * under the userdir mounts exactly as one under the basedir does, and
	 * Host_Game_f accepts it.  addListName de-duplicates case-insensitively,
	 * so a mod present in both is offered once.  The second pass is skipped
	 * where the two are the same directory (every !DO_USERDIRS platform).
	 * uhexen2-3m0h. */
	numdirs = Sys_ListDirectories (fs_basedir, alldirs, MAX_GAMEDIRS);
	if (strcmp(fs_basedir, host_parms->userdir))
		numdirs += Sys_ListDirectories (host_parms->userdir, alldirs + numdirs,
						MAX_GAMEDIRS - numdirs);

	for (i = 0; i < numdirs; i++)
	{
		/* hw holds HexenWorld's data, which only the hwcl/hwsv binaries
		 * can use; the single player client has nothing to do with it */
		if (!q_strcasecmp(alldirs[i], "hw") || !q_strcasecmp(alldirs[i], "portals"))
			continue;
		if (preLen && q_strncasecmp(prefix, alldirs[i], preLen) != 0)
			continue;
		if (!FS_IsGamedir(fs_basedir, alldirs[i]) &&
		    !FS_IsGamedir(host_parms->userdir, alldirs[i]))
			continue;
		if (addListName(alldirs[i]) < 0)
			break;
	}

	return fillMatches (buf, pos);
}

/*
===========
FS_Maplist_f
Prints map filenames to the console
===========
*/
static void FS_Maplist_f (void)
{
	const char	*prefix;
	size_t		preLen;

	if (Cmd_Argc() > 1)
	{
		prefix = Cmd_Argv(1);
		preLen = strlen(prefix);
	}
	else
	{
		preLen = 0;
		prefix = NULL;
	}

	FS_ScanFiles ("maps", ".bsp", prefix, preLen);

	if (!listname_count)
	{
		Con_Printf ("No maps found.\n\n");
		return;
	}

	Con_Printf ("Found %d maps:\n\n", listname_count);
	/* sort the list */
	if (listname_count > 1)
		qsort (listnames, listname_count, sizeof(char *), COM_StrCompare);
	Con_ShowList (listname_count, (const char**)listnames);
	Con_Printf ("\n");

	FS_FreeNameList ();
}


/*
===========
FS_BuildMapList

The scan maplist and randmap already do, exposed so the maps browser menu
can drive it too (uhexen2-a5nn.13).  Sorted, and takes the same optional
name prefix.  Returns the count.

The names live in the shared scan storage, so they stay valid only until
FS_FreeNameList() or the next FS_* scan of any kind -- a caller that keeps
one must copy it.
===========
*/
int FS_BuildMapList (const char *prefix)
{
	FS_ScanFiles ("maps", ".bsp", prefix, (prefix == NULL) ? 0 : strlen(prefix));

	if (listname_count > 1)
		qsort (listnames, listname_count, sizeof(char *), COM_StrCompare);

	return listname_count;
}

const char *FS_MapListName (int i)
{
	if (i < 0 || i >= listname_count)
		return NULL;
	return listnames[i];
}

/*
===========
FS_GetMapTitle

The worldspawn "message" key of maps/<name>.bsp -- what the browser lists
instead of a filename.  Ironwail reads the same key in ExtraMaps_GetMessage.

Only the entity lump is touched, and the header that locates it is identical
in both BSP formats this engine loads: version 29 and BSP2 differ in the
width of node, leaf and edge records, never in the header
(common/bspfile.h:55-92).  So one reader covers both, and an unrecognised
version yields "no title" rather than an error -- a map we cannot summarise
should still be listed and still be loadable.

Reads only the head of the lump, because worldspawn is the first entity and
a whole entity lump can be megabytes; the parse stops at worldspawn's
closing brace so a "message" on some later trigger cannot be mistaken for
the map title.

Returns true if a title was found.  `out' is always NUL-terminated.
===========
*/
static const char *FS_MapTitle_Quoted (const char *p, char *out, size_t outsize)
{
	size_t	n = 0;

	/* stop at '}' so we never walk out of worldspawn into the next entity */
	while (*p && *p != '"' && *p != '}')
		p++;
	if (*p != '"')
		return NULL;
	p++;
	while (*p && *p != '"')
	{
		if (n + 1 < outsize)
			out[n++] = *p;
		p++;
	}
	if (*p != '"')
		return NULL;
	out[n] = '\0';
	return p + 1;
}

qboolean FS_GetMapTitle (const char *mapname, char *out, size_t outsize)
{
	char		path[MAX_QPATH];
	char		buf[8192];
	char		key[64], val[256];
	fshandle_t	fh;
	dheader_t	header;
	const char	*p;
	int		version, ofs, len;
	size_t		got;

	if (!out || outsize == 0)
		return false;
	out[0] = '\0';
	if (!mapname || !*mapname)
		return false;

	q_snprintf (path, sizeof(path), "maps/%s.bsp", mapname);
	if (FS_OpenFileHandle_Silent (path, &fh, NULL) < 0)
		return false;

	if (FS_fread (&header, 1, sizeof(header), &fh) != sizeof(header))
	{
		FS_fclose (&fh);
		return false;
	}

	version = LittleLong (header.version);
	if (version != BSPVERSION && version != BSP2VERSION)
	{
		FS_fclose (&fh);
		return false;
	}

	ofs = LittleLong (header.lumps[LUMP_ENTITIES].fileofs);
	len = LittleLong (header.lumps[LUMP_ENTITIES].filelen);
	if (ofs < 0 || len <= 0)
	{
		FS_fclose (&fh);
		return false;
	}
	if (len > (int)sizeof(buf) - 1)
		len = (int)sizeof(buf) - 1;

	if (FS_fseek (&fh, ofs, SEEK_SET) != 0)
	{
		FS_fclose (&fh);
		return false;
	}
	got = FS_fread (buf, 1, (size_t)len, &fh);
	FS_fclose (&fh);
	if (got == 0)
		return false;
	buf[got] = '\0';

	p = buf;
	while (*p && *p != '{')
		p++;
	if (!*p)
		return false;
	p++;

	while ((p = FS_MapTitle_Quoted (p, key, sizeof(key))) != NULL)
	{
		p = FS_MapTitle_Quoted (p, val, sizeof(val));
		if (!p)
			break;
		if (!q_strcasecmp (key, "message"))
		{
			q_strlcpy (out, val, outsize);
			return out[0] != '\0';
		}
	}

	return false;
}

/*
===========
FS_RandMap_f

Ironwail's randmap: pick one of the installed maps and start it.  Takes the
same optional prefix maplist does, which upstream's does not -- `randmap
romeric` is the difference between a random map and a random map from the
episode you are actually testing.
===========
*/
static void FS_RandMap_f (void)
{
	const char	*prefix;
	size_t		preLen;
	unsigned int	which;

	if (Cmd_Argc() > 1)
	{
		prefix = Cmd_Argv(1);
		preLen = strlen(prefix);
	}
	else
	{
		preLen = 0;
		prefix = NULL;
	}

	FS_ScanFiles ("maps", ".bsp", prefix, preLen);

	if (!listname_count)
	{
		Con_Printf ("No maps found.\n");
		return;
	}

	/* rand() is never seeded anywhere in this engine, and the callers that
	 * matter -- cl_tent.c's debris angles, everything downstream of the
	 * gamecode's RNG -- are written against that determinism.  Seeding it
	 * from a console command would change all of them, which is far outside
	 * what this command is allowed to do.  Mix the clock in locally instead:
	 * two randmaps in one session differ and nothing else is touched. */
	which = ((unsigned int)rand() + (unsigned int)(Sys_DoubleTime() * 1000.0))
			% (unsigned int)listname_count;

	Con_Printf ("Starting map %s...\n", listnames[which]);
	Cbuf_AddText (va("map %s\n", listnames[which]));

	FS_FreeNameList ();
}

/*
===========
FS_Skies_f

Lists the skyboxes `sky` will accept, the way maplist lists maps.

A skybox is not one file but six -- <name>_rt, _bk, _lf, _ft, _up, _dn -- in
either gfx/env/ or skies/, with .png, .tga or .pcx all accepted (gl_sky.c's
Sky_LoadSkyBox tries exactly that set, in that order, in those two places).
Listing the directory would therefore print six rows per skybox with the wrong
names on them.

The dedup falls out of the scan rather than needing a pass of its own: the
`ext` argument of FS_ScanFilesEx is a suffix that must match and is then
stripped, so scanning for "_rt.tga" hands addFileName the base name directly,
and addListName drops the repeats when the other faces, extensions and
directories come round.  That is 36 scans, each a readdir of one small
directory or a walk of the already-open pak directories, for a command a human
runs by hand.
===========
*/
static void FS_Skies_f (void)
{
	/* gl_sky.c's suf[] and its two search directories, restated here
	 * because quakefs.c is renderer-independent and is also compiled into
	 * the software client, which has no gl_sky.c to extern them from. */
	static const char *const skyfaces[6] = { "rt", "bk", "lf", "ft", "up", "dn" };
	static const char *const skyexts[3] = { ".png", ".tga", ".pcx" };
	static const char *const skydirs[2] = { "gfx/env", "skies" };
	const char	*prefix;
	size_t		preLen;
	char		suffix[16];
	qboolean	reset = true;
	int		d, f, e;

	if (Cmd_Argc() > 1)
	{
		prefix = Cmd_Argv(1);
		preLen = strlen(prefix);
	}
	else
	{
		preLen = 0;
		prefix = NULL;
	}

	for (d = 0; d < 2; d++)
	{
		for (f = 0; f < 6; f++)
		{
			for (e = 0; e < 3; e++)
			{
				q_snprintf (suffix, sizeof(suffix), "_%s%s",
					    skyfaces[f], skyexts[e]);
				FS_ScanFilesEx (skydirs[d], suffix, prefix, preLen, reset);
				reset = false;
			}
		}
	}

	if (!listname_count)
	{
		Con_Printf ("No skyboxes found.\n\n");
		return;
	}

	Con_Printf ("Found %d skyboxes:\n\n", listname_count);
	if (listname_count > 1)
		qsort (listnames, listname_count, sizeof(char *), COM_StrCompare);
	Con_ShowList (listname_count, (const char**)listnames);
	Con_Printf ("\n");

	FS_FreeNameList ();
}

/*
===========
FS_Games_f

Prints the gamedirs `game` will accept.  ListGames already knows how to find
them -- it is the tab-completion lister -- and it leaves its results in the
shared name list, so this is the same scan rendered to the console instead of
into a completion buffer.  fillMatches returns early on a NULL buffer, which
is what makes passing NULL here safe.
===========
*/
static void FS_Games_f (void)
{
	const char	*prefix;
	size_t		preLen;

	if (Cmd_Argc() > 1)
	{
		prefix = Cmd_Argv(1);
		preLen = strlen(prefix);
	}
	else
	{
		preLen = 0;
		prefix = NULL;
	}
	(void) preLen;

	ListGames (prefix, NULL, 0);

	if (!listname_count)
	{
		Con_Printf ("No game directories found.\n\n");
		return;
	}

	Con_Printf ("Found %d game directories:\n\n", listname_count);
	if (listname_count > 1)
		qsort (listnames, listname_count, sizeof(char *), COM_StrCompare);
	Con_ShowList (listname_count, (const char**)listnames);
	Con_Printf ("\n");

	FS_FreeNameList ();
}
#endif	/* SERVERONLY */

/*
==============================================================================

INIT

==============================================================================
*/

/*
================
CheckRegistered

Looks for the pop.txt file and verifies it.
Sets the registered flag.
================
*/
static int CheckRegistered (void)
{
	fshandle_t	fh;
	unsigned short	check[128];
	int	i;

	/* Through the handle, not a raw FILE *: an install repacked as a .pk3 --
	 * which is the whole point of uhexen2-pzha -- keeps pop.lmp in a deflated
	 * entry, and FS_OpenFile() hands back a NULL FILE * for those.  Reading it
	 * the old way silently demoted a registered install to shareware. */
	if (FS_OpenFileHandle ("gfx/pop.lmp", &fh, NULL) < 0)
		return -1;

	if (FS_fread (check, 1, sizeof(check), &fh) != sizeof(check))
	{
		FS_fclose (&fh);
		return -1;
	}
	FS_fclose (&fh);

	for (i = 0; i < 128; i++)
	{
		if (pop[i] != (unsigned short)BigShort(check[i]))
		{
			Sys_Printf ("Corrupted data file\n");
			return -1;
		}
	}

	return 0;
}

/*
================
FS_GameNames

What `game` reports, the way Ironwail's COM_GetGameNames(true) does: data1,
then every gamedir above it, bottom to top, joined by ';' -- "data1;portals;
mymod".  Read off the search path rather than kept beside it, so -game at
launch, the mission pack FS_Init folds in and a runtime switch all report
what is actually mounted.  Each gamedir is one path_id (its basedir and
userdir halves share it), and the Quake PAK's path_id 0 is no gamedir.
================
*/
#if !defined(SERVERONLY)
void FS_GameNames (char out[FS_GAMENAMES_LEN])
{
	const char	*names[32];
	unsigned int	ids[32];
	searchpath_t	*search;
	int		n = 0, i;

	for (search = fs_searchpaths; search && n < 32; search = search->next)
	{
		if (search->pack || search->zip || !search->path_id)
			continue;
		for (i = 0; i < n; i++)
		{
			if (ids[i] == search->path_id)
				break;
		}
		if (i < n)
			continue;
		ids[n] = search->path_id;
		names[n++] = COM_SkipPath (search->filename);
	}

	*out = 0;
	while (n--)
	{
		if (*out)
			q_strlcat (out, ";", FS_GAMENAMES_LEN);
		q_strlcat (out, names[n], FS_GAMENAMES_LEN);
	}
}

/* Only the two campaign rows carry a choice. Copy it out of Cmd_Argv
 * before teardown, never as arbitrary command text: Cbuf_Clear discards
 * the old game's commands, and the new config must run before this one. */
static int FS_GameArgs (char *choice, size_t size)
{
	const char *id;
	choice[0] = '\0';
	if (Cmd_Argc () != 4 || strcmp (Cmd_Argv (2), "-gamecode") ||
	    (q_strcasecmp (Cmd_Argv (1), "data1") && q_strcasecmp (Cmd_Argv (1), "portals")))
		return Cmd_Argc ();
	id = Cmd_Argv (3);
	if (id[0] < '0' || id[0] > '0' + GAMECODE_JSHEXEN2 || id[1])
	{
		Con_Printf ("Invalid campaign gamecode\n");
		return 0;
	}
	q_snprintf (choice, size, "sv_gamecode %c\n", id[0]);
	return 2;
}

/*
================
Host_Game_f

"game" prints what is mounted; "game <dir> [<dir>...]" switches to it.
Ironwail's COM_Game_f/COM_SwitchGame, adapted to Hexen II: a "-name"
argument is a mission pack and is mounted first, so "game mymod -portals"
runs mymod over Portal of Praevus.  portals is the base for whatever sits
above it, so it goes first wherever it is named.  The old "game <dir> 1" is
kept: a number after the first argument is the portals flag, and adds
portals only under a mod, and only where it is installed, as it always did.
#1272.
================
*/
static void Host_Game_f (void)
{
	char		dirs[FS_GAME_MAXDIRS][MAX_QPATH];
	char		names[FS_GAMENAMES_LEN], current[FS_GAMENAMES_LEN];
	char		path[MAX_OSPATH];
	const char	*dir, *p;
	int		ndirs = 0, i, j, pri;
	qboolean	legacy_portals = false;
	cvar_t		*var;
	char		choice[32];
	int		argc = FS_GameArgs (choice, sizeof(choice));

	FS_GameNames (current);
	if (!argc)
		return;
	if (argc < 2)
	{
		Con_Printf ("\"game\" is \"%s\"\n", current);
		return;
	}

	for (pri = 0; pri <= 1; pri++)
	{
		for (i = 1; i < argc; i++)
		{
			p = Cmd_Argv(i);
			if (i > 1 && *p && strspn(p, "0123456789") == strlen(p))
			{
				if (pri == 0 && atoi(p) != 0)
					legacy_portals = true;
				continue;
			}
			if (!*p)
				p = "data1";
			if (pri == 0)
			{
				if (*p != '-')
					continue;
				p++;
			}
			else if (*p == '-')
				continue;

			/* ':' too: on Windows "C:foo" is a drive-relative path, which
			 * FS_Gamedir already refuses at launch */
			if (!*p || !strcmp(p, ".") || strstr(p, "..") || strchr(p, '/') ||
			    strchr(p, '\\') || strchr(p, ':') || strlen(p) >= MAX_QPATH)
			{
				Con_Printf ("gamedir should be a single directory name, not a path\n");
				return;
			}
			if (!q_strcasecmp(p, "data1"))
				continue;	/* always there, below everything */
			for (j = 0; j < ndirs; j++)
			{
				if (!q_strcasecmp(dirs[j], p))
					break;
			}
			if (j < ndirs)
				continue;
			if (ndirs == FS_GAME_MAXDIRS)
			{
				Con_Printf ("too many game directories\n");
				return;
			}
			q_strlcpy (dirs[ndirs++], p, MAX_QPATH);
		}
	}

	for (j = 0; j < ndirs; j++)
	{
		if (!q_strcasecmp(dirs[j], "portals"))
			break;
	}
	if (j < ndirs)
	{
		if (!FS_ProbeCampaigns (NULL))
		{
			Con_Printf ("Portal of Praevus data not found\n");
			return;
		}
	}
	else if (legacy_portals && ndirs > 0 && ndirs < FS_GAME_MAXDIRS && FS_ProbeCampaigns (NULL))
		ndirs++;
	if (j < ndirs)
	{
		for (; j > 0; j--)
			memcpy (dirs[j], dirs[j - 1], MAX_QPATH);
		q_strlcpy (dirs[0], "portals", MAX_QPATH);
	}

	q_strlcpy (names, "data1", sizeof(names));
	for (j = 0; j < ndirs; j++)
	{
		q_strlcat (names, ";", sizeof(names));
		q_strlcat (names, dirs[j], sizeof(names));
	}

	if (!q_strcasecmp(names, current))
	{
		Con_Printf ("\"game\" is already \"%s\"\n", current);
		if (choice[0])
			Cbuf_AddText (choice);
		return;
	}

#if !(defined(H2W) && defined(SERVERONLY))
	/* The gate FS_Init applies to -game, at runtime too: only the full game
	 * runs modified content.  The demo used to refuse -game mymod at
	 * startup and accept "game mymod" from the console or the MODS menu.
	 * hwsv is exempt, as it is from the startup check.  GitHub #171. */
	if (ndirs > 0 && !(gameflags & (GAME_REGISTERED|GAME_REGISTERED_OLD)))
	{
		Con_Printf ("You must have the full version of Hexen II to play modified games\n");
		return;
	}
#endif

	/* validate that every directory exists, before anything is torn down */
	for (j = 0; j < ndirs; j++)
	{
		dir = dirs[j];
		/* fs_basedir, not host_parms->basedir: -basedir moves the former and
		 * never touches the latter, so probing host_parms->basedir looks for
		 * mods under the working directory the process happened to start in.
		 * uhexen2-5mhd. */
		q_snprintf (path, sizeof(path), "%s/%s", fs_basedir, dir);
		if (Sys_FileType(path) != FS_ENT_DIRECTORY)
		{
			/* ...or under the userdir.  FS_AddGameDirectory mounts
			 * <basedir>/<dir> and <userdir>/<dir> both and requires
			 * neither to exist, so a mod installed only under
			 * ~/.hexen2/<dir> loads perfectly well -- this probe was the
			 * only thing rejecting it, which made the mod unreachable
			 * from the console and from the mods menu alike.  The menu
			 * now lists both roots, so refusing here would leave it
			 * offering rows that cannot be chosen.  uhexen2-3m0h. */
			q_snprintf (path, sizeof(path), "%s/%s", host_parms->userdir, dir);
			if (Sys_FileType(path) != FS_ENT_DIRECTORY)
			{
				Con_Printf ("Game directory \"%s\" not found\n", dir);
				return;
			}
		}
	}

	/* === FULL ENGINE RESET === */

	/* save config to old mod's directory before switching */
	Host_WriteConfiguration ("config.cfg");

	/* stop everything */
	CL_Disconnect ();
	Host_ShutdownServer (true);

	/* flush all memory (models, sounds, hunk) */
	Host_ClearMemory ();

	/* clear stale client static state — close demo file if open */
	if (cls.demofile)
	{
		fclose (cls.demofile);
		cls.demofile = NULL;
	}
	memset (cls.demos, 0, sizeof(cls.demos));
	cls.demonum = 0;
	cls.demorecording = false;
	cls.demoplayback = false;
	cls.timedemo = false;
	cls.signon = 0;

	/* discard any pending commands from the old mod */
	Cbuf_Clear ();

	/* Reset the filesystem back to the base game before adding new game
	 * paths.  Unwind to fs_base_nomp_searchpaths, NOT fs_base_searchpaths:
	 * the latter includes portals whenever the session was launched with
	 * -game, because FS_Init step 2 folds the mission pack into the base for
	 * mods to read.  Stopping there left pak3 on the path across every later
	 * switch, so "game data1" put the player on base-game maps running
	 * mission-pack content -- maps, models, sounds and progs.dat alike.
	 * Portals is re-added below when the destination actually wants it.
	 * uhexen2-5vb6. */
	FS_UnwindSearchpaths (fs_base_nomp_searchpaths, false);
	fs_base_searchpaths = fs_base_nomp_searchpaths;

	/* The unwind above just took pak3/pak4 off the searchpath, so drop the
	 * flag that says they are on it.  gameflags is accumulate-only -- every
	 * other bit in it describes the paks found at startup and is true forever
	 * -- but GAME_PORTALS is the one bit that also gets read as "portals
	 * content is reachable right now", and a runtime switch away from the
	 * mission pack falsified it with nothing to set it right again.
	 *
	 * It is re-set below the moment portals is genuinely re-added, because
	 * FS_AddGameDirectory -> check_known_paks returns GAME_PORTALS for pak3
	 * of the "portals" gamedir, so this stays self-correcting.
	 *
	 * Left stale it is fatal, not cosmetic: CL_ParseServerInfo calls
	 * CL_LoadInfoStrings whenever the bit is set, and that Host_Errors on a
	 * missing infolist.txt in the middle of a map load.  Reported as
	 * "Host_Error: CL_LoadInfoStrings: couldn't load infolist.txt" on
	 * Blackmarsh -- a data1 map, i.e. exactly the map you reach after
	 * switching away from portals.  The quieter symptoms were the mission
	 * pack's three extra player classes staying in the class menu and
	 * models/succubus.mdl still being precached under data1.  uhexen2-lx4m. */
	gameflags &= ~GAME_PORTALS;

	Cache_Flush ();

	/* mount them bottom to top.  portals under a mod is the base the mod
	 * reads, so the base mark moves above it; portals alone does not. */
	for (j = 0; j < ndirs; j++)
	{
		qboolean	base_fs = !q_strcasecmp(dirs[j], "portals");

		FS_AddGameDirectory (dirs[j], base_fs);
		if (base_fs && j + 1 < ndirs)
			fs_base_searchpaths = fs_searchpaths;
	}
	if (ndirs == 0)
	{
		/* reset gamedir tracking to data1 */
		qerr_strlcpy(__thisfunc__, __LINE__, fs_gamedir_nopath, "data1",
						sizeof(fs_gamedir_nopath));
		FS_MakePath_BUF (FS_BASEDIR, NULL, fs_gamedir, sizeof(fs_gamedir), "data1");
		FS_MakePath_BUF (FS_USERBASE, NULL, fs_userdir, sizeof(fs_userdir), "data1");
	}

	/* one mod's edict limit does not carry into the next (Ironwail's
	 * COM_SwitchGame).  By name: the cvar is the server's (sv_main.c). */
	var = Cvar_FindVar ("max_edicts");
	if (var && var->default_string)
		Cvar_SetQuick (var, var->default_string);

	/* Reload the client's view of the new mod: GL textures, menu/HUD graphics,
	 * music, key-bind list.  Skipped entirely when running dedicated, which
	 * initialised none of it -- Host_Init guards the matching VID_Init /
	 * Draw_Init / S_Init / CL_Init block with the same test.  Draw_ReInit is
	 * the one that used to be fatal: it pulled conchars, the loading disc and
	 * backtile through FS_LoadZoneFile(..., Z_SECZONE) (malloc since #126), and Memory_Init only
	 * creates the secondary zone for a non-dedicated process, so every runtime
	 * "game <dir>" on a dedicated server died on "Z_Malloc: Bad zone id 2".
	 * uhexen2-jjmb. */
	{
		extern qboolean isDedicated;

		if (!isDedicated)
		{
#ifdef GLQUAKE
			{ extern void TexMgr_NewGame (void); TexMgr_NewGame (); }
#endif
			Draw_ReInit ();
			BGM_Stop ();	/* stop music from previous game */

			/* re-read bindlist.lst so the previous mod's Key Setup rows
			 * don't linger */
			M_BuildBindList ();

			/* the new config.cfg may predate gyro_mode's renumbering */
			IN_GyroNewGame ();
		}
	}

	/* clean slate: reload binds, aliases, and configs from new mod.
	 *
	 * The mod's config.cfg carries its own vid_width / vid_height /
	 * vid_fullscreen, and those are archived cvars like any other, so
	 * exec'ing it would hand the incoming mod the player's resolution.  Hold
	 * the mode across the exec and release it behind, which is ericw's
	 * arrangement in QuakeSpasm and Ironwail verbatim.  uhexen2-a5nn.26 */
	VID_Lock ();
	Cbuf_AddText ("unbindall\nunaliasall\n");
	Cbuf_AddText (Cmd_StartupScript ());
	Cbuf_AddText ("vid_unlock\n");
	if (choice[0])
		Cbuf_AddText (choice);
	FS_GameNames (names);
	Con_Printf ("\n\"game\" changed to \"%s\"\n", names);
}
#endif	/* !SERVERONLY */


#if !defined(__EMSCRIPTEN__)
/*
================
FS_TestDataOptIn

-testdata: run on synthetic, project-generated content instead of Raven's
(tools/mk-synth-testgame.py), so CI can exercise the renderer with no game
data anywhere (uhexen2-3vmk: we may not publish Raven content).  It needs the
flag AND basedir/data1/hexenwail-testdata.txt starting with the magic line
AND no pak of any kind recognised in data1 (gameflags 0, which a mod pak
sets too), so no real install can reach it and none changes behaviour.  Nothing else is granted: not registered, not
demo, not -game.  Compiled out of the browser build, which has no CI use.
================
*/
#define	TESTDATA_MARKER	"data1/hexenwail-testdata.txt"
#define	TESTDATA_MAGIC	"HEXENWAIL SYNTHETIC TEST DATA 1\n"

static qboolean FS_TestDataOptIn (void)
{
	char	path[MAX_OSPATH];
	char	head[sizeof(TESTDATA_MAGIC) - 1];
	int	err = 0;
	FILE	*f;
	size_t	got;

	if (!COM_CheckParm ("-testdata") || gameflags != 0)
		return false;
	FS_MakePath_BUF (FS_BASEDIR, &err, path, sizeof(path), TESTDATA_MARKER);
	if (err)
		return false;
	f = FS_FOpen (path, "rb");
	if (!f)
		return false;
	got = fread (head, 1, sizeof(head), f);
	fclose (f);
	return got == sizeof(head) && !memcmp (head, TESTDATA_MAGIC, sizeof(head));
}
#endif	/* !__EMSCRIPTEN__ */

#if !defined(SERVERONLY) && !defined(H2W)
/* Count only the final mounts, after mission pack rollback and -game. */
static void FS_ReportPacks (void)
{
	const searchpath_t *s;
	unsigned int packs = 0, files = 0;

	for (s = fs_searchpaths; s; s = s->next)
	{
		if (s->pack)
			files += s->pack->numfiles;
		else if (s->zip)
			files += s->zip->numfiles;
		else
			continue;
		packs++;
	}
	if (packs)
		Con_Infof (SYS, "Loaded %u pack%s (%s file%s)\n", packs, packs == 1 ? "" : "s",
				Con_Count (files), files == 1 ? "" : "s");
}
#endif

/*
================
FS_Init
================
*/
void FS_Init (void)
{
	qboolean check_portals = false;
	int	i;

	Cvar_RegisterVariable (&oem);
	Cvar_RegisterVariable (&registered);

	Cmd_AddCommand ("path", FS_Path_f);
#if !defined(SERVERONLY)
	Cmd_AddCommand ("maplist", FS_Maplist_f);
	Cmd_AddCommand ("randmap", FS_RandMap_f);
	Cmd_AddCommand ("skies", FS_Skies_f);
	Cmd_AddCommand ("games", FS_Games_f);
	Cmd_AddCommand ("game", Host_Game_f);
#endif

/* -basedir <path> overrides the system supplied base directory */
	i = COM_CheckParm ("-basedir");
	if (i && i < com_argc-1)
	{
		fs_basedir = com_argv[i+1];
		if (!*fs_basedir) Sys_Error("Bad argument to -basedir");
#if !DO_USERDIRS
		host_parms->userdir = com_argv[i+1];
#endif
#if defined(SERVERONLY) || defined(H2W)
		Sys_Printf ("%s: basedir changed to: %s\n", __thisfunc__, fs_basedir);
#endif
	}
	else
	{
		fs_basedir = host_parms->basedir;
	}
#if !defined(SERVERONLY) && !defined(H2W)
	Con_Infof (SYS, "\nGame directory: %s\n", fs_basedir);
	Con_Infof (SYS, "User directory: %s\n", host_parms->userdir);
#endif

/* step 1: start up with data1 by default */
	FS_AddGameDirectory ("data1", true);

	if (gameflags & GAME_REGISTERED0 && gameflags & GAME_REGISTERED1)
		gameflags |= GAME_REGISTERED;
	if (gameflags & GAME_OEM0 && gameflags & GAME_OEM2)
		gameflags |= GAME_OEM;
	if (gameflags & GAME_OLD_CDROM0 && gameflags & GAME_OLD_CDROM1)
		gameflags |= GAME_REGISTERED_OLD;
	if (gameflags & GAME_OLD_OEM0 && gameflags & GAME_OLD_OEM2)
		gameflags |= GAME_OLD_OEM;
	/* check for bad installations (mix'n'match data): */
	if ((gameflags & GAME_REGISTERED0 && gameflags & GAME_OLD_CDROM1) ||
	    (gameflags & GAME_REGISTERED1 && gameflags & GAME_OLD_CDROM0) ||
	    (gameflags & (GAME_OEM2|GAME_OLD_OEM2) && gameflags & (GAME_REGISTERED|GAME_REGISTERED_OLD|GAME_DEMO|GAME_OLD_DEMO)) ||
	    (gameflags & (GAME_REGISTERED1|GAME_OLD_CDROM1) &&
					 gameflags & (GAME_DEMO|GAME_OLD_DEMO|GAME_OEM0|GAME_OLD_OEM0|GAME_OEM2|GAME_OLD_OEM2)))
	{
		Sys_Error ("Bad Hexen II installation: mixed data from incompatible versions");
	}
#if !ENABLE_OLD_DEMO
	if (gameflags & GAME_OLD_DEMO)
		Sys_Error ("Old version of Hexen II demo isn't supported");
#endif	/* OLD_DEMO */
#if !ENABLE_OLD_RETAIL
	/* check if we have 1.11 versions of pak0.pak and pak1.pak */
	if (gameflags & (GAME_OLD_CDROM0|GAME_OLD_CDROM1|GAME_OLD_OEM0|GAME_OLD_OEM2))
		Sys_Error ("You must patch your installation with Raven's 1.11 update");
#endif	/* OLD_RETAIL */

	/* finish the base filesystem setup */
	if (gameflags & (GAME_REGISTERED|GAME_REGISTERED_OLD))
	{
		Cvar_SetROM ("registered", "1");
		Con_Infof (SYS, "Game: Hexen II (registered)\n");
	}
	else if (gameflags & GAME_OEM)
	{
		Cvar_SetROM ("oem", "1");
		Con_Infof (SYS, "Game: Hexen II (OEM, Continent of Blackmarsh)\n");
	}
	else if (gameflags & (GAME_DEMO|GAME_OLD_DEMO))
	{
		Con_Infof (SYS, "Game: Hexen II (demo)\n");
	}
#if !defined(__EMSCRIPTEN__)
	else if (FS_TestDataOptIn ())
	{
		Sys_Printf ("*** TEST DATA MODE: synthetic content, not Hexen II (-testdata) ***\n");
	}
#endif
	else
	{
	/* No proper Raven data.  Still fatal, but this is the first thing a new
	 * user meets and the bare one-line version told them nothing: not what
	 * file was wanted, not where it was looked for, not how to obtain any.
	 * Hexenwail ships no game content and cannot -- see assets/demo/README.md
	 * and uhexen2-3vmk -- so pointing at the fetch helper is the whole of the
	 * answer we can give.  uhexen2-49ep.
	 *
	 * In the browser there is no shell to run a fetch helper from and no
	 * basedir the user can copy files to -- the launcher owns the virtual
	 * filesystem -- so that arm names the launcher's own import controls
	 * and demo button instead of get_demo.sh.  uhexen2-bmj9. */
#ifdef __EMSCRIPTEN__
		Sys_Error ("Unable to find a proper Hexen II installation.\n"
			   "\n"
			   "Wanted a \"data1\" directory containing pak0.pak, but no\n"
			   "game data has been imported into the launcher yet.\n"
			   "\n"
			   "If you own Hexen II (Steam, GOG or the CD), import that\n"
			   "installation's data1 directory with the launcher's import\n"
			   "controls -- loose files or a .zip both work.\n"
			   "\n"
			   "If you don't, the free three-level 1997 demo works. Press\n"
			   "\"Get the free demo (13 MB)\" in the launcher: it downloads\n"
			   "Raven's November 1997 demo, verifies it against known hashes,\n"
			   "and installs it for you."
			   );
#else
		Sys_Error ("Unable to find a proper Hexen II installation.\n"
			   "\n"
			   "Wanted a \"data1\" directory containing pak0.pak, under:\n"
			   "    %s\n"
			   "\n"
			   "If you own Hexen II (Steam, GOG or the CD), copy that\n"
			   "installation's data1 directory to the path above.\n"
			   "\n"
#ifdef PLATFORM_WINDOWS
			   "For the free 1997 demo, extract its data1 folder beside\n"
			   "hexenwail.exe in a separate installation. See BUILD_INFO.txt.",
#else
			   "If you don't, the free three-level 1997 demo works. A\n"
			   "helper that downloads and verifies it ships next to this\n"
			   "executable:\n"
			   "    ./get_demo.sh\n"
			   "\n"
			   "In a source checkout it is scripts/get_demo.sh instead, or\n"
			   "run: nix run .#get-demo -- \"%s\"",
#endif
			   fs_basedir
#ifndef PLATFORM_WINDOWS
			   , fs_basedir
#endif
			   );
#endif	/* __EMSCRIPTEN__ */
	}
	if (gameflags & (GAME_OLD_DEMO|GAME_REGISTERED_OLD|GAME_OLD_OEM))
		Sys_Printf ("Using old/unsupported, pre-1.11 version pak files.\n");
	if (gameflags & (GAME_REGISTERED|GAME_REGISTERED_OLD))
	{
		if (CheckRegistered() != 0)
			Sys_Error ("Unable to verify retail version data.");
	}
#if !(defined(H2W) && defined(SERVERONLY))
	if (gameflags & GAME_MODIFIED && !(gameflags & (GAME_REGISTERED|GAME_REGISTERED_OLD)))
		Sys_Error ("You must have the full version of Hexen II to play modified games");
#endif

/* Mark the end of step 1.  Everything at or below this point is the base
 * game and nothing else; Host_Game_f unwinds here to return to data1.
 * uhexen2-5vb6. */
	fs_base_nomp_searchpaths = fs_searchpaths;

/* step 2: portals directory (mission pack) */
#if defined(H2MP)
	if (! COM_CheckParm ("-noportals"))
		check_portals = true;
	if (check_portals && !(gameflags & (GAME_REGISTERED|GAME_REGISTERED_OLD)))
		Sys_Error ("Portal of Praevus requires registered version of Hexen II");
#elif defined(H2W)
	if (! COM_CheckParm ("-noportals") && gameflags & (GAME_REGISTERED|GAME_REGISTERED_OLD))
		check_portals = true;
#else
	/* Mission pack support.
	 *
	 * Default behavior: when -game/-mod selects a custom directory, fold
	 * portals/ into the searchpath automatically.  Custom mods commonly
	 * depend on shared mission pack assets (sucwp2p.mdl etc.), and any
	 * progs.dat that uses the v1.12 / Mission Pack features assumes the
	 * portals data is present.  Pass -noportals to opt out.
	 *
	 * If portals/ is missing, the rollback path below prints a one-line
	 * warning and continues with data1+gamedir, same as H2MP builds. */
	if (COM_CheckParm ("-noportals"))
	{
		check_portals = false;
	}
	else
	{
		check_portals = (COM_CheckParm ("-portals")) ||
				(COM_CheckParm ("-missionpack")) ||
				(COM_CheckParm ("-h2mp"));
		i = COM_CheckParm ("-game");
		if (i && i < com_argc-1)
			check_portals = true;
		i = COM_CheckParm ("-mod");
		if (i && i < com_argc-1)
			check_portals = true;
	}
	if (check_portals && !(gameflags & (GAME_REGISTERED|GAME_REGISTERED_OLD)))
		Sys_Error ("Portal of Praevus requires registered version of Hexen II");
#endif
#if !defined(H2W)
	if (sv_protocol == PROTOCOL_RAVEN_111 && check_portals)
		Sys_Error ("Old protocol request not compatible with the Mission Pack");
#endif

	if (check_portals)
	{
		searchpath_t	*mark = fs_searchpaths;
		FS_AddGameDirectory ("portals", true);
		if (! (gameflags & GAME_PORTALS))
		{
			/* back out searchpaths from invalid mission pack
			 * installations because the portals directory is
			 * reserved for the mission pack */
			Con_Infof (SYS, "WARNING: Missing or invalid mission pack installation. Using data1.\n");

			FS_UnwindSearchpaths (mark, true);
			/* back to data1.  All three, the way Host_Game_f's own
			 * reset-to-data1 does it: leaving fs_gamedir_nopath on
			 * "portals" while the path holds only data1 makes the
			 * engine misreport which game it is running, and any
			 * gate keyed on that name inherits the lie.
			 * uhexen2-1bmj. */
			qerr_strlcpy(__thisfunc__, __LINE__, fs_gamedir_nopath, "data1",
							sizeof(fs_gamedir_nopath));
			FS_MakePath_BUF (FS_BASEDIR, NULL, fs_gamedir, sizeof(fs_gamedir), "data1");
			FS_MakePath_BUF (FS_USERBASE,NULL, fs_userdir, sizeof(fs_userdir), "data1");
		}
		/* nothing to do on success: the portals entry stays where
		 * FS_AddGameDirectory put it, below fs_base_searchpaths. */
	}

/* step 3: hw directory (hexenworld) */
#if defined(H2W)
	FS_AddGameDirectory ("hw", true);
	/* error out if GAME_HEXENWORLD isn't set */
	if (!(gameflags & GAME_HEXENWORLD))
		Sys_Error ("You must have the HexenWorld data installed");
	/* hw is added ABOVE portals, so a single pointer cannot mark a base that
	 * keeps hw and drops the mission pack.  HexenWorld never rolls back to
	 * data1 at runtime -- FS_Gamedir refuses both "data1" and "portals" -- so
	 * collapse the two marks rather than invent a partial unwind for a path
	 * nothing takes. */
	fs_base_nomp_searchpaths = fs_searchpaths;
#endif	/* H2W */

/* this is the end of our base searchpath:
 * any set gamedirs, such as those from -game commandline
 * arguments, from exec'ed configs or the ones dictated by
 * the server, will be freed up to here upon a new gamedir
 * command */
	fs_base_searchpaths = fs_searchpaths;

	i = COM_CheckParm ("-game");
	if (i == 0)
		i = COM_CheckParm ("-mod");
	if (i != 0)
	{
		/* only registered versions can do -game/-mod */
		if (! (gameflags & (GAME_REGISTERED|GAME_REGISTERED_OLD)))
			Sys_Error ("You must have the full version of Hexen II to play modified games");
		/* add basedir/gamedir as an override game.
		 * Mods depend on shared mission pack models (sucwp2p.mdl etc.),
		 * so portals must sit below the mod in the search path.  Step 2
		 * normally already put it there, *below* fs_base_searchpaths,
		 * where FS_Gamedir will not strip it -- adding it again here
		 * would only burn a second path_id and fd (uhexen2-6h8x).
		 *
		 * And it is not re-added when step 2 rolled it back out.  That
		 * rollback happens for exactly one reason -- the mission pack
		 * failed validation -- because check_portals is what gates step
		 * 2 in the first place, so "step 2 ran but portals is not on
		 * the path" can only mean it was rejected.  Putting the
		 * directory back here would undo a rollback whose whole purpose
		 * is that "the portals directory is reserved for the mission
		 * pack": a broken or partial install would serve files to the
		 * mod anyway, re-scanning the same rejected pak and printing
		 * its warning a second time.  A mod that wanted mission pack
		 * assets does without them, which is what an H2MP build already
		 * does after the same rollback.  uhexen2-ofgb. */
		if (i < com_argc - 1)
			FS_Gamedir (com_argv[i+1]);
	}
#if !defined(SERVERONLY) && !defined(H2W)
	if (!isDedicated)
		FS_ReportPacks ();
#endif
}

#define	FS_NUM_BUFFS	4
#define	FS_BUFFERLEN	1024

static char *get_fs_buffer(void)
{
	static char fs_buffers[FS_NUM_BUFFS][FS_BUFFERLEN];
	static int buffer_idx = 0;
	buffer_idx = (buffer_idx + 1) & (FS_NUM_BUFFS - 1);
	return fs_buffers[buffer_idx];
}

static int init_MakePath (int base, char *buf, size_t siz)
{
	int	len;

	switch (base)
	{
	case FS_USERDIR:
		len = q_strlcpy(buf, fs_userdir, siz);
		break;
	case FS_GAMEDIR:
		len = q_strlcpy(buf, fs_gamedir, siz);
		break;
	case FS_USERBASE:
		len = q_strlcpy(buf, host_parms->userdir, siz);
		break;
	case FS_BASEDIR:
		len = q_strlcpy(buf, fs_basedir, siz);
		break;
	default:
		Sys_Error ("%s: Bad FS_BASE", __thisfunc__);
		return -1;
	}

	if (len >= (int)siz - 1)
		return -1;
	if (len && !IS_DIR_SEPARATOR(buf[len - 1]))
		buf[len++] = DIR_SEPARATOR_CHAR;
	buf[len] = '\0';
	return len;
}

static char *do_MakePath (int base, int *error, char *buf, size_t siz, const char *path)
{
	int	len;

	len = init_MakePath(base, buf, siz);
	if (len < 0) goto _bad;

	len = q_strlcat(buf, path, siz);
	if (len < (int)siz) {
		if (error) *error = 0;
	} else {
	_bad:
		if (error) *error = 1;
		Con_DPrintf("%s: overflow (string truncated)\n", __thisfunc__);
	}

	return buf;
}

static char *do_MakePath_VA (int base, int *error, char *buf, size_t siz,
					const char *format, va_list args)
{
	int	len, ret;

	len = init_MakePath(base, buf, siz);
	if (len < 0) goto _bad;

	ret = q_vsnprintf(&buf[len], siz - len, format, args);
	if (ret < (int)siz - len) {
		if (error) *error = 0;
	} else {
	_bad:
		if (error) *error = 1;
		Con_DPrintf("%s: overflow (string truncated)\n", __thisfunc__);
	}

	return buf;
}

static char *FSERR_MakePath_BUF (const char *caller, int linenum, int base,
				 char *buf, size_t siz, const char *path)
{
	int	err;
	char	*p;

	p = do_MakePath(base, &err, buf, siz, path);

	if (err) Sys_Error("%s: %d: string buffer overflow!", caller, linenum);
	return p;
}

static char *FSERR_MakePath_VABUF (const char *caller, int linenum, int base,
				char *buf, size_t siz, const char *format, ...)
{
	va_list	argptr;
	int	err;
	char	*p;

	va_start (argptr, format);
	p = do_MakePath_VA(base, &err, buf, siz, format, argptr);
	va_end (argptr);

	if (err) Sys_Error("%s: %d: string buffer overflow!", caller, linenum);
	return p;
}

char *FS_MakePath (int base, int *error, const char *path)
{
	return do_MakePath(base, error, get_fs_buffer(), FS_BUFFERLEN, path);
}

char *FS_MakePath_BUF (int base, int *error, char *buf, size_t siz, const char *path)
{
	return do_MakePath(base, error, buf, siz, path);
}

char *FS_MakePath_VA (int base, int *error, const char *format, ...)
{
	va_list	argptr;
	char	*p;

	va_start (argptr, format);
	p = do_MakePath_VA(base, error, get_fs_buffer(), FS_BUFFERLEN, format, argptr);
	va_end (argptr);

	return p;
}

char *FS_MakePath_VABUF (int base, int *error, char *buf, size_t siz, const char *format, ...)
{
	va_list	argptr;
	char	*p;

	va_start (argptr, format);
	p = do_MakePath_VA(base, error, buf, siz, format, argptr);
	va_end (argptr);

	return p;
}

const char *FS_GetBasedir (void)
{
	return fs_basedir;
}

const char *FS_GetUserbase (void)
{
	return host_parms->userdir;
}

const char *FS_GetGamedir (void)
{
	return fs_gamedir;
}

const char *FS_GetUserdir (void)
{
	return fs_userdir;
}

unsigned int FS_GetPortalsPathID (void)
{
	return fs_portals_path_id;
}

/* path_id of the gamedir added last -- the one fs_gamedir names, and in
 * HexenWorld mode the server's (siege above hw, a mod above hw).  0 before
 * any gamedir exists. */
unsigned int FS_GetGamedirPathID (void)
{
	return fs_searchpaths ? fs_searchpaths->path_id : 0;
}

/* The following FS_*() stdio replacements are necessary if one is
 * to perform non-sequential reads on files reopened on pak files
 * because we need the bookkeeping about file start/end positions.
 * Allocating and filling in the fshandle_t structure is the users'
 * responsibility when the file is initially opened. */

size_t FS_fread(void *ptr, size_t size, size_t nmemb, fshandle_t *fh)
{
	long byte_size;
	long bytes_read;
	size_t nmemb_read;

	if (!fh) {
		errno = EBADF;
		return 0;
	}
	if (!ptr) {
		errno = EFAULT;
		return 0;
	}
	if (!size || !nmemb) {	/* no error, just zero bytes wanted */
		errno = 0;
		return 0;
	}

	byte_size = nmemb * size;
	if (byte_size > fh->length - fh->pos)	/* just read to end */
		byte_size = fh->length - fh->pos;
	if (fh->data) {		/* inflated archive entry, already in memory */
		memcpy(ptr, fh->data + fh->pos, (size_t)byte_size);
		bytes_read = byte_size;
	} else {
		bytes_read = fread(ptr, 1, byte_size, fh->file);
	}
	fh->pos += bytes_read;

	/* fread() must return the number of elements read,
	 * not the total number of bytes. */
	nmemb_read = bytes_read / size;
	/* even if the last member is only read partially
	 * it is counted as a whole in the return value. */
	if (bytes_read % size)
		nmemb_read++;

	return nmemb_read;
}

int FS_fseek(fshandle_t *fh, long offset, int whence)
{
/* I don't care about 64 bit off_t or fseeko() here.
 * the quake/hexen2 file system is 32 bits, anyway. */
	int ret;

	if (!fh) {
		errno = EBADF;
		return -1;
	}

	/* the relative file position shouldn't be smaller
	 * than zero or bigger than the filesize. */
	switch (whence)
	{
	case SEEK_SET:
		break;
	case SEEK_CUR:
		offset += fh->pos;
		break;
	case SEEK_END:
		offset = fh->length + offset;
		break;
	default:
		errno = EINVAL;
		return -1;
	}

	if (offset < 0) {
		errno = EINVAL;
		return -1;
	}

	if (offset > fh->length)	/* just seek to end */
		offset = fh->length;

	if (!fh->data) {
		ret = fseek(fh->file, fh->start + offset, SEEK_SET);
		if (ret < 0)
			return ret;
	}

	fh->pos = offset;
	return 0;
}

int FS_fclose(fshandle_t *fh)
{
	if (!fh) {
		errno = EBADF;
		return -1;
	}
	if (fh->data) {
		free(fh->data);
		fh->data = NULL;
		return 0;
	}
	return fclose(fh->file);
}

long FS_ftell(fshandle_t *fh)
{
	if (!fh) {
		errno = EBADF;
		return -1;
	}
	return fh->pos;
}

void FS_rewind(fshandle_t *fh)
{
	if (!fh) return;
	if (!fh->data) {
		clearerr(fh->file);
		fseek(fh->file, fh->start, SEEK_SET);
	}
	fh->pos = 0;
}

int FS_feof(fshandle_t *fh)
{
	if (!fh) {
		errno = EBADF;
		return -1;
	}
	if (fh->pos >= fh->length)
		return -1;
	return 0;
}

int FS_ferror(fshandle_t *fh)
{
	if (!fh) {
		errno = EBADF;
		return -1;
	}
	if (fh->data)	/* a memory-backed handle has no stream to fault */
		return 0;
	return ferror(fh->file);
}

int FS_fgetc(fshandle_t *fh)
{
	if (!fh) {
		errno = EBADF;
		return EOF;
	}
	if (fh->pos >= fh->length)
		return EOF;
	if (fh->data)
		return (int) fh->data[fh->pos++];
	fh->pos += 1;
	return fgetc(fh->file);
}

char *FS_fgets(char *s, int size, fshandle_t *fh)
{
	char *ret;

	if (FS_feof(fh))
		return NULL;

	if (size > (fh->length - fh->pos) + 1)
		size = (fh->length - fh->pos) + 1;

	if (fh->data) {
		/* same contract as fgets(): copy up to and including the first
		 * newline, stop at size-1 bytes, always NUL-terminate. */
		int i = 0;

		if (size < 2)
			return NULL;
		while (i < size - 1 && fh->pos < fh->length) {
			s[i] = (char) fh->data[fh->pos++];
			if (s[i++] == '\n')
				break;
		}
		s[i] = '\0';
		return i ? s : NULL;
	}

	ret = fgets(s, size, fh->file);
	fh->pos = ftell(fh->file) - fh->start;

	return ret;
}

long FS_filelength (fshandle_t *fh)
{
	if (!fh) {
		errno = EBADF;
		return -1;
	}
	return fh->length;
}

