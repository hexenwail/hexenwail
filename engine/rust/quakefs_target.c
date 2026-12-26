/*
 * quakefs_target.c -- the per-target facts and behaviour hooks the Rust
 * quakefs port needs.
 *
 * The mechanism is the per-target C shim decided on #233 (option (a)) and
 * already carried by zone_target.c and cmd_target.c.  One static library is
 * linked into hexenwail, h2ded and hwsv alike, but quakefs.c's client half
 * calls symbols that exist in no dedicated binary at all -- Host_ClearMemory,
 * CL_Disconnect, Draw_ReInit, TexMgr_NewGame, BGM_Stop, M_BuildBindList,
 * VID_Lock, Cmd_StartupScript, Con_ShowList and the client_state_t `cls` -- so
 * a Rust translation that named them directly would be one archive with
 * undefined references in h2ded and hwsv.  Every one of those sites is a
 * small localised statement, so each gets a hook here: this file is compiled
 * per target with that target's own defines and may name target-only symbols
 * freely, and the Rust module calls the hook instead.
 *
 * Which sites, exactly (history/rust_phase6_quakefs_ownership.md has the full
 * matrix): Host_Game_f's client-only tail (quakefs.c:3146-3170 and :3239-3266),
 * the four console listers that print through Con_ShowList (:2696, :2973,
 * :3018) and the two predicates the Rust needs to know which target it is
 * compiled into.  Cache_Flush and Cache_Alloc are deliberately NOT hooked:
 * they are the zone port's Rust symbols now and are defined in every binary,
 * and on an empty cache a flush is a no-op, so the dedicated targets'
 * "compiled out" arms stay inert rather than needing a shim.
 *
 * A migration tool like the C originals the harnesses keep; it goes away in
 * Phase 11 of #61 or when #233 is settled permanently.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 2026 Hexenwail contributors.
 */

/* The same includes quakefs.c takes, minus the platform ones: the hooks below
 * name symbols quakedef.h does not pull in on its own (BGM_Stop lives in
 * bgmusic.h), and the predicates are written against the same world the file
 * they stand in for is compiled in. */
#include "quakedef.h"
#include "pakfile.h"
#include "bgmusic.h"
#include "filenames.h"

/*============================================================================
 * predicates
 *==========================================================================*/

/* Whether this target is the H2W build -- hwsv, and only hwsv in this tree:
 * hexenwail is GLQUAKE + H2W_INTEGRATED and never H2W. */
#if defined(H2W)

int QuakeFS_TargetIsH2W (void)
{
	return 1;
}

#else

int QuakeFS_TargetIsH2W (void)
{
	return 0;
}

#endif	/* H2W */

/* Whether this target compiles the client-only command surface -- the four
 * listers and their registrations, which are !SERVERONLY in quakefs.c.  A
 * command that exists in one target and not another is observable through
 * Cmd_Exists, so the Rust registers them only where this says so. */
#if defined(SERVERONLY)

int QuakeFS_TargetHasClientCommands (void)
{
	return 0;
}

#else

int QuakeFS_TargetHasClientCommands (void)
{
	return 1;
}

#endif	/* SERVERONLY */

/* Whether this target is the H2W-integrated *client* -- H2W_INTEGRATED and
 * neither H2W nor SERVERONLY, which in this tree means native hexenwail alone.
 * The wasm client does not define it either: CLIENT_DEFINITIONS only gains
 * H2W_INTEGRATED under USE_HEXENWORLD_CLIENT with the Emscripten build
 * excluded, so the web client takes quakefs.c's plain-Hexen II branch in
 * FS_Gamedir and in the FS_Init rollback.  Distinct from
 * QuakeFS_TargetHasClientCommands, which is every non-SERVERONLY target
 * including the web client. */
#if defined(H2W_INTEGRATED)

int QuakeFS_TargetIsH2WIntegrated (void)
{
	return 1;
}

#else

int QuakeFS_TargetIsH2WIntegrated (void)
{
	return 0;
}

#endif	/* H2W_INTEGRATED */

/* Whether the operator asked for the pre-1.11 wire protocol, which the
 * mission pack cannot speak.  The C guards this on `!defined(H2W)` because
 * `sv_protocol` is defined in engine/hexen2/sv_main.c, which no HexenWorld
 * target compiles -- so the same guard belongs here: on hwsv the question
 * cannot be asked, and the answer is 0.  Referencing the global directly from
 * Rust would be an undefined symbol in hwsv, which is exactly the trap this
 * shim exists to avoid. */
#if defined(H2W)

int QuakeFS_TargetOldProtocolRequest (void)
{
	return 0;
}

#else

int QuakeFS_TargetOldProtocolRequest (void)
{
	return (sv_protocol == PROTOCOL_RAVEN_111);
}

#endif	/* H2W */

/* The hwsv-only serverinfo write: `Info_SetValueForStarKey (svs.info,
 * "*gamedir", dir, ...)`, which names the `svs` global that exists in no other
 * binary.  Info_SetValueForStarKey itself is the info_str port and so is in
 * the archive everywhere; only the global needs this. */
#if defined(H2W) && defined(SERVERONLY)

void QuakeFS_TargetSetHwServerinfo (const char *dir)
{
	Info_SetValueForStarKey (svs.info, "*gamedir", dir, MAX_SERVERINFO_STRING);
}

#else

void QuakeFS_TargetSetHwServerinfo (const char *dir) { (void)dir; }

#endif	/* H2W && SERVERONLY */

/*============================================================================
 * behaviour hooks.  Each wraps one contiguous client-only statement group;
 * the dedicated builds, where the C has no such code at all, get a no-op.
 *==========================================================================*/

/* Quake's data on a server, whose Quake PAK comes from the command line */
#define	QUAKEFS_SERVER_QUAKE_HINT	"start the server with -quakemaps <that folder>/pak0.pak instead"

#if defined(SERVERONLY)

void QuakeFS_TargetClientReset (void) { }
void QuakeFS_TargetClientClearState (void) { }
void QuakeFS_TargetClientReinit (void) { }
void QuakeFS_TargetVidLock (void) { }
const char *QuakeFS_TargetStartupScript (void) { return ""; }
int QuakeFS_TargetGameArgs (char *choice, size_t size)
{
	(void)choice; (void)size;
	return 0;	/* no game command on servers */
}
void QuakeFS_TargetShowList (int num, const char **list) { (void)num; (void)list; }
void QuakeFS_TargetBeginDisc (void) { }
void QuakeFS_TargetEndDisc (void) { }
const char *QuakeFS_TargetGameUnusable (void) { return NULL; }
/* the servers' console is the terminal, there from the start */
int QuakeFS_TargetHasConsole (void) { return 0; }
/* a server has no quake_path or Mods menu: its Quake PAK comes from the
 * command line (#1244) */
const char *QuakeFS_TargetQuakeDataHint (void)
{
	return QUAKEFS_SERVER_QUAKE_HINT;
}

#else	/* !SERVERONLY */

/* quakefs.c:3146-3154 -- save the config into the outgoing mod's directory,
 * then stop the client and the server and drop every allocated buffer. */
void QuakeFS_TargetClientReset (void)
{
	Host_WriteConfiguration ("config.cfg");
	CL_Disconnect ();
	Host_ShutdownServer (true);
	Host_ClearMemory ();
}

/* quakefs.c:3156-3168 -- clear the stale client static state, closing a demo
 * file if one was open.  Kept as one hook because the whole block is client
 * state that no dedicated target has. */
void QuakeFS_TargetClientClearState (void)
{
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
}

/* quakefs.c:3239-3255 -- reload the client's view of the new mod.  Skipped
 * entirely when running dedicated, which initialised none of it; Draw_ReInit
 * is the one that used to be fatal, because it pulled the loading disc and
 * backtile through FS_LoadZoneFile (..., Z_SECZONE) (malloc since #126) and Memory_Init only
 * creates the secondary zone for a non-dedicated process.  uhexen2-jjmb. */
void QuakeFS_TargetClientReinit (void)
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

/* quakefs.c:3263 -- hold the video mode across the config exec that follows,
 * the arrangement QuakeSpasm and Ironwail use.  uhexen2-a5nn.26 */
void QuakeFS_TargetVidLock (void)
{
	VID_Lock ();
}

/* quakefs.c:3265 -- the startup script Cbuf_AddText() is fed next. */
const char *QuakeFS_TargetStartupScript (void)
{
	return Cmd_StartupScript ();
}

/* Only the two campaign rows carry a choice. Copy it out of Cmd_Argv
 * before teardown, never as arbitrary command text: Cbuf_Clear discards
 * the old game's commands, and the new config must run before this one. */
int QuakeFS_TargetGameArgs (char *choice, size_t size)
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

/* quakefs.c:2696, :2973, :3018 -- the listers print through the console's
 * paged list, which only the client has. */
void QuakeFS_TargetShowList (int num, const char **list)
{
	Con_ShowList (num, list);
}

/* quakefs.c:1982,:1985,:2028,:2038 -- the loading-disc busy indicator around
 * the read and the inflate.  The C compiles them to nothing under SERVERONLY
 * (:1919-1920), so a dedicated target does the same here. */
void QuakeFS_TargetBeginDisc (void)
{
	Draw_BeginDisc ();
}

void QuakeFS_TargetEndDisc (void)
{
	Draw_EndDisc ();
}

/* The gfx.wad lumps the client fetches by name.  W_GetLumpinfo is a
 * Sys_Error for any one that is missing, so a game whose gfx.wad lacks one
 * cannot be switched to.  Quake's own gfx.wad has every one but tinyfont,
 * which is how a Quake id1 copied in as a mod used to be fatal (#1238). */
static const char *const quakefs_wad_lumps[] =
{
	"tinyfont",				/* Draw_Init */
	"num_0", "num_1", "num_2", "num_3", "num_4",
	"num_5", "num_6", "num_7", "num_8", "num_9",
	"num_minus", "num_colon", "num_slash",	/* Sbar_Init */
	"ram", "net", "turtle"			/* SCR_Init */
};

/* A 16-byte lump name, as W_CleanupName folds it, against `want`. */
static qboolean QuakeFS_LumpIs (const byte *name, const char *want)
{
	int	k, c;

	for (k = 0; k < 16; k++)
	{
		c = name[k];
		if (c >= 'A' && c <= 'Z')
			c += 'a' - 'A';
		if (c != (byte)want[k])
			return false;
		if (!c)
			return true;
	}
	return true;
}

/* What W_LoadWadFile and W_GetLumpinfo would die of, for a gfx.wad of `len`
 * bytes: a reason, or NULL when every lump above is there.  Never reads past
 * `len`.  Lump names compare as W_CleanupName leaves them, case-folded. */
static const char *QuakeFS_WadUnusable (const byte *wad, size_t len)
{
	static char	reason[64];
	int		numlumps, infotableofs, i, j;

	if (!wad || len < 12 || memcmp (wad, "WAD2", 4) != 0)
		return "its gfx.wad is not a WAD2 file";
	numlumps = wad[4] | (wad[5] << 8) | (wad[6] << 16) | ((unsigned int)wad[7] << 24);
	infotableofs = wad[8] | (wad[9] << 8) | (wad[10] << 16) | ((unsigned int)wad[11] << 24);
	if (numlumps < 0 || infotableofs < 0 || (size_t)infotableofs > len ||
	    (size_t)numlumps > (len - (size_t)infotableofs) / 32)
		return "its gfx.wad is truncated";

	for (i = 0; i < (int)(sizeof(quakefs_wad_lumps) / sizeof(quakefs_wad_lumps[0])); i++)
	{
		const char	*want = quakefs_wad_lumps[i];

		for (j = 0; j < numlumps; j++)
		{
			if (QuakeFS_LumpIs (wad + infotableofs + j * 32 + 16, want))
				break;
		}
		if (j == numlumps)
		{
			q_snprintf (reason, sizeof(reason), "its gfx.wad has no %s", want);
			return reason;
		}
	}
	return NULL;
}

/* Host_Game_f asks this with the new game mounted and the old one already
 * torn down: a reason the client cannot run it, or NULL. */
const char *QuakeFS_TargetGameUnusable (void)
{
	extern qboolean isDedicated;
	const char	*why;
	byte		*wad;

	if (isDedicated)
		return NULL;
	wad = FS_LoadMallocFile ("gfx.wad", NULL);
	if (!wad)
		return "it has no gfx.wad";
	why = QuakeFS_WadUnusable (wad, (size_t)fs_filesize);
	free (wad);
	return why;
}

/* FS_Init runs before Con_Init: the client prints FS_Init's startup notice
 * itself, once its console is up (host.c, FS_PrintStartupNotice). */
int QuakeFS_TargetHasConsole (void)
{
	return 1;
}

/* the client's own way in, unless it runs as a dedicated server (#1244) */
const char *QuakeFS_TargetQuakeDataHint (void)
{
	extern qboolean isDedicated;

	if (isDedicated)
		return QUAKEFS_SERVER_QUAKE_HINT;
	return "point quake_path at it and pick a mode from Mods > Quake";
}

#endif	/* !SERVERONLY */

/*============================================================================
 * the mission pack's config.cfg is data1's
 *==========================================================================*/

#include "cfgshare.h"

/* Portal of Praevus keeps its config.cfg in data1's directory, so binds and
 * settings made in either game hold in both; the rules, and the bug behind
 * them, are in cfgshare.h.  Returns 1 and fills buf with the OS path to use
 * when `name' is redirected, 0 when the caller should do what it always did
 * (write into fs_userdir, or read through the searchpath).
 *
 * C, not Rust, and here rather than in quakefs.rs: it is client policy built
 * entirely on the FS's public surface, and this file is already compiled into
 * every binary the Rust archive links into, so cmd.rs can call it from h2ded
 * and hwsv as well, where it is a constant 0.
 *
 * Writing: only in the mission pack, always to data1 under the user
 * directory, which is where the base game writes it too.
 *
 * Reading: data1's file as the base game would find it (the userdir copy,
 * else a basedir one) in the mission pack, and in any gamedir whose ordinary
 * lookup would land on a portals/config.cfg -- a mod launched on top of the
 * mission pack with no config.cfg of its own.  The searchpath alone cannot do
 * this: portals sits above data1 on it, so <userdir>/portals/config.cfg, or a
 * loose <basedir>/portals/config.cfg, shadows data1's for good. */
#if defined(SERVERONLY) || defined(H2W)

int FS_SharedConfigPath (const char *name, int for_write, char *buf, size_t size)
{
	(void) name; (void) for_write; (void) buf; (void) size;
	return 0;	/* no config.cfg is read or written by a dedicated server */
}

#else

int FS_SharedConfigPath (const char *name, int for_write, char *buf, size_t size)
{
	char		path[MAX_OSPATH];
	const char	*own_path = NULL;
	int		have_base = 0;
	int		err = 0;

	if (!CfgShare_IsConfigName (name))
		return 0;
	if (for_write && !CfgShare_GamedirUsesBase (fs_gamedir_nopath))
		return 0;

	FS_MakePath_BUF (FS_USERBASE, &err, path, sizeof(path), "data1/config.cfg");
	if (err)
		return 0;

	if (for_write)
	{
		q_strlcpy (buf, path, size);
		return 1;
	}

	if (Sys_FileType (path) & FS_ENT_FILE)
		have_base = 1;
	else
	{
		err = 0;
		FS_MakePath_BUF (FS_BASEDIR, &err, path, sizeof(path), "data1/config.cfg");
		if (!err && (Sys_FileType (path) & FS_ENT_FILE))
			have_base = 1;
	}
	if (!have_base)
		return 0;	/* nothing to share yet: the ordinary lookup stands */

	/* What the ordinary lookup reads.  Silent: a miss is normal here. */
	if (FS_OpenFile_Silent (name, NULL, NULL) >= 0 && !file_from_pak)
		own_path = FS_LastFileSource ();

	if (!CfgShare_ReadBase (fs_gamedir_nopath, have_base, own_path))
		return 0;

	if (own_path && CfgShare_PathInPortals (own_path))
		Con_DPrintf ("%s: reading %s, the base game's; %s is no longer used\n",
			     name, path, own_path);
	q_strlcpy (buf, path, size);
	return 1;
}

#endif	/* SERVERONLY || H2W */
