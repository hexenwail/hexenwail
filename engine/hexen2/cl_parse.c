/*
 * cl_parse.c -- parse a message received from the server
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
#include "game_rules.h"
#include "bgmusic.h"
#include "cdaudio.h"
#include "cl_baseline.h"
#include "cl_particles.h"
#include "cl_muzzle.h"
#include "cl_steplerp.h"
#include "quake_stats.h"
#if defined(GLQUAKE)
#include "gl_postprocess.h"
#endif

/* svc_fog handler, supplied by the active renderer: gl_fog.c on GL,
 * r_soft_web.c in the web software build. */
void Fog_ParseServerMessage (void);
/* gl_sky.c */
void Sky_LoadSkyBox (const char *name);

static const char *svc_strings[] =
{
	"svc_bad",
	"svc_nop",
	"svc_disconnect",
	"svc_updatestat",
	"svc_version",		// [long] server version
	"svc_setview",		// [short] entity number
	"svc_sound",		// <see code>
	"svc_time",		// [float] server time
	"svc_print",		// [string] null terminated string
	"svc_stufftext",	// [string] stuffed into client's console buffer
				// the string should be \n terminated
	"svc_setangle",		// [vec3] set the view angle to this absolute value

	"svc_serverinfo",	// [long] version
				// [string] signon string
				// [string]..[0]model cache [string]...[0]sounds cache
				// [string]..[0]item cache
	"svc_lightstyle",	// [byte] [string]
	"svc_updatename",	// [byte] [string]
	"svc_updatefrags",	// [byte] [short]
	"svc_clientdata",	// <shortbits + data>
	"svc_stopsound",	// <see code>
	"svc_updatecolors",	// [byte] [byte]
	"svc_particle",		// [vec3] <variable>
	"svc_damage",		// [byte] impact [byte] blood [vec3] from

	"svc_spawnstatic",
	"svc_raineffect",
	"svc_spawnbaseline",

	"svc_temp_entity",	// <variable>
	"svc_setpause",
	"svc_signonnum",
	"svc_centerprint",
	"svc_killedmonster",
	"svc_foundsecret",
	"svc_spawnstaticsound",
	"svc_intermission",
	"svc_finale",		// [string] music [string] text
	"svc_cdtrack",		// [byte] track [byte] looptrack
	"svc_sellscreen",
	"svc_particle2",	// [vec3] <variable>
	"svc_cutscene",
	"svc_midi_name",
	"svc_updateclass",	// [byte] client [byte] class
	"svc_particle3",
	"svc_particle4",
	"svc_set_view_flags",
	"svc_clear_view_flags",
	"svc_start_effect",
	"svc_end_effect",
	"svc_plaque",
	"svc_particle_explosion",
	"svc_set_view_tint",
	"svc_reference",
	"svc_clear_edicts",
	"svc_update_inv",
	"svc_setangle_interpolate",
	"svc_update_kingofhill",
	"svc_toggle_statbar",
	"svc_sound_update_pos",
	"svc_mod_name",	// UQE v1.13 by Korax, music file name
	"svc_skybox",	// UQE v1.13 by Korax, skybox name
	"svc_fog",
	"svc_stopsound_large",		// 57, protocol 100 (GitHub #411)
	"svc_sound_update_pos_large"	// 58
};
#define	NUM_SVC_STRINGS	(sizeof(svc_strings) / sizeof(svc_strings[0]))

int		cl_protocol;	/* protocol version used by the server */
int		LastServerMessageSize;

/* The .dem framing and protocol number are identical. Never guess the
 * dialect from angle bytes: only offer this hint on a parse failure. */
static const char *CL_Protocol19Hint (void)
{
	if (cl_protocol != PROTOCOL_RAVEN_112)
		return "";
	if (H2_JSProtocol19 (cl_protocol))
		return "\njsHexen2 protocol 19 requires float angles. Omit -jsprotocol19 for Raven.";
	return "\nRaven protocol 19 requires byte angles. "
	       "For jsHexen2 float angles, restart with -jsprotocol19.";
}

/* Whether this stream's svc_update_inv ends in the extended-inventory pages.
 * A property of the server that wrote the stream, so a demo recorded from a
 * protocol 21/100 server has them exactly as the live game did.  Keying the
 * read on cls.demoplayback instead left every such demo one byte short at its
 * first svc_update_inv (#579).  The streams without them are SoT's shipped
 * menu.dem/t9.dem: labelled 21, but no gametype byte in the serverinfo and no
 * svc_mod_name/svc_skybox either, i.e. a pre-release 1.14 server.  Set by
 * CL_ParseServerInfo. */
static qboolean	cl_update_inv_ex;

qmodel_t	*player_models[MAX_PLAYER_CLASS];

extern	cvar_t	precache;
extern	qboolean menu_disabled_mouse;


//=============================================================================

/*
===============
CL_SetLightstyleLevels

Precompute the constant levels r_flatlightstyles holds a style at: the mean of
its frames and the brightest of them.  Ironwail computes these where the style
arrives, and so does this, because they change only when the style does.

The first character needs care that upstream's does not.  This engine gives a
style an explicit animation rate by prefixing '1', '2' or '3' (10/20/30 Hz, see
R_AnimateLight); that character is a rate selector, not a light level, and
averaging it in would drag the level towards ('1' - 'a') -- a large negative
number -- for every style that uses one.
===============
*/
void CL_SetLightstyleLevels (lightstyle_t *ls)
{
	const char	*map = ls->map;
	int		len = ls->length;
	int		total = 0, i;
	char		peak;

	if (CL_LightstyleHasRate (ls))
	{
		map++;
		len--;
	}

	if (len <= 0)
	{	/* No frames. R_AnimateLight uses 256 directly, even in flat modes. */
		ls->average = ls->peak = 'a' + (256 / 22);
		return;
	}

	peak = map[0];
	for (i = 0; i < len; i++)
	{
		total += map[i];
		if (map[i] > peak)
			peak = map[i];
	}

	ls->average = (char)(total / len);
	ls->peak = peak;
}

/*
===============
CL_EntityNum

This error checks and tracks the total number of entities
===============
*/
static entity_t *CL_EntityNum (int num)
{
	/* Entity numbers arrive as signed shorts (or -1 from a truncated
	 * packet); only the upper bound was checked, so a negative number
	 * indexed before cl_entities[]. */
	if (num < 0)
		Host_Error ("%s: %i is an invalid number%s", __thisfunc__, num, CL_Protocol19Hint ());
	if (num >= cl.num_entities)
	{
		if (num >= MAX_EDICTS)
			Host_Error ("%s: %i is an invalid number%s", __thisfunc__, num, CL_Protocol19Hint ());
		while (cl.num_entities <= num)
		{
			cl_entities[cl.num_entities].colormap = vid.colormap;
			cl.num_entities++;
		}
	}

	return &cl_entities[num];
}


/*
==================
CL_ParseStartSoundPacket
==================
*/
static void CL_ParseStartSoundPacket(void)
{
	vec3_t	pos;
	int		channel, ent;
	int		sound_num, volume, field_mask;
	float	attenuation;
	int		i;

	field_mask = MSG_ReadByte();

	if (field_mask & SND_VOLUME)
		volume = MSG_ReadByte ();
	else	volume = DEFAULT_SOUND_PACKET_VOLUME;

	if (field_mask & SND_ATTENUATION)
		attenuation = MSG_ReadByte () / 64.0;
	else	attenuation = DEFAULT_SOUND_PACKET_ATTENUATION;

	/* Packed (ent<<3)|channel, read UNSIGNED: as a signed short every
	 * entity from 4096 up came out negative (QuakeSpasm's fix).  Protocol
	 * 100 sends entities past the packed range whole (GitHub #411). */
	if (field_mask & SND_LARGEENTITY)
	{
		ent = (unsigned short) MSG_ReadShort ();
		channel = MSG_ReadByte ();
	}
	else
	{
		channel = (unsigned short) MSG_ReadShort ();
		ent = channel >> 3;
		channel &= 7;
	}
	sound_num = MSG_ReadByte ();
	/* The index is split across the byte and the two overflow mask bits;
	 * on protocol 21 both bits may be set at once (=> +768).  This used to
	 * bail out on SND_OVERFLOW2 *before* reading the coords below, which
	 * left three coords in the buffer and desynced the rest of the packet. */
	if (field_mask & SND_OVERFLOW)
		sound_num += MAX_SOUNDS_OLD;	/* +256 */
	if (field_mask & SND_OVERFLOW2)
		sound_num += MAX_SOUNDS_H2MP;	/* +512 */

	if (ent >= MAX_EDICTS)
		Host_Error ("%s: ent = %i", __thisfunc__, ent);

	for (i = 0; i < 3; i++)
		pos[i] = MSG_ReadCoord ();

	/* Drain first, validate second: a hostile or mismatched server must not
	 * be able to index past cl.sound_precache[]. */
	if (sound_num < 0 || sound_num >= MAX_SOUNDS)
	{
		Con_DPrintf("%s: sound_num %i out of range\n", __thisfunc__, sound_num);
		return;
	}

	S_StartSound (ent, channel, cl.sound_precache[sound_num], pos, volume/255.0, attenuation);
}

/*
==================
CL_KeepaliveMessage

When the client is taking a long time to load stuff, send keepalive messages
so the server doesn't disconnect.
==================
*/
static void CL_KeepaliveMessage (void)
{
	float	time;
	static float lastmsg;
	int		ret;
	sizebuf_t	old;
	byte		olddata[NET_MAXMESSAGE];

	if (sv.active)
		return;		// no need if server is local
	if (cls.demoplayback)
		return;

// read messages from server, should just be nops
	old = net_message;
	memcpy (olddata, net_message.data, net_message.cursize);

	do
	{
		ret = CL_GetMessage ();
		switch (ret)
		{
		default:
			Host_Error ("%s: CL_GetMessage failed", __thisfunc__);
		case 0:
			break;	// nothing waiting
		case 1:
			Host_Error ("%s: received a message", __thisfunc__);
			break;
		case 2:
			if (MSG_ReadByte() != svc_nop)
				Host_Error ("%s: datagram wasn't a nop", __thisfunc__);
			break;
		}
	} while (ret);

	net_message = old;
	memcpy (net_message.data, olddata, net_message.cursize);

// check time
	time = Sys_DoubleTime ();
	if (time - lastmsg < 5)
		return;
	lastmsg = time;

// write out a nop
	Con_Tracef ("Sending keepalive to server\n");

	MSG_WriteByte (&cls.message, clc_nop);
	NET_SendMessage (cls.netcon, &cls.message);
	SZ_Clear (&cls.message);
}

/* True from svc_serverinfo until its svc_midi_name: the svc_cdtrack in
 * between is the map's music, which svc_midi_name starts with both names.
 * Any other svc_cdtrack is a mid-level track change from progs.  A flag and
 * not cls.signon, because demo playback crosses a changelevel without
 * dropping the signon (Host_Reconnect_f).  #819. */
static qboolean	cl_music_from_serverinfo;

static qboolean CL_ForcedMusicTrack (void)
{
	return (cls.demoplayback || cls.demorecording) && cls.forcetrack != -1;
}

/* Use the same demo override on signon and after a Music Type change. */
void CL_PlayMapMusic (void)
{
	int track = CL_ForcedMusicTrack () ? cls.forcetrack : cl.cdtrack;
	BGM_PlayMapMusic (cl.midi_name, (byte)track, true);
}

/* Quake's player code breaks centerprint lines with '\n', where Hexen II's
 * writes '@' (FindTextBreaks); Quake's SCR_DrawCenterString starts a new
 * line at each.  Translated here so the shared layout code stays Hexen II's.
 * #997 */
static void CL_QuakeCenterPrint (const char *str)
{
	char	buf[1024];
	char	*p;

	q_strlcpy (buf, str, sizeof(buf));
	for (p = buf; *p; p++)
	{
		if (*p == '\n')
			*p = '@';
	}
	SCR_CenterPrint (buf);
}

/*
==================
CL_ParseServerInfo
==================
*/
static void CL_ParseServerInfo (void)
{
	const char	*str;
	int		i, j;

	cl_music_from_serverinfo = true;
	int		nummodels, numsounds, numfx, numitems;
	int		maxsounds;
	/* static, not automatic: 2048 models + 1024 sounds at MAX_QPATH each is
	 * a 192 KB stack frame, which is a lot to ask of a 1 MB main thread. */
	static char	model_precache[MAX_MODELS][MAX_QPATH];
	static char	sound_precache[MAX_SOUNDS][MAX_QPATH];

	// Initialize arrays to prevent crashes on bad data
	memset(model_precache, 0, sizeof(model_precache));
	memset(sound_precache, 0, sizeof(sound_precache));
// rjr	edict_t		*ent;

	/* A local map starts its report before the server loads the world. */
	if (!sv.active)
		Con_ResetReport (CON_REPORT_MAP);
	Con_Tracef ("Server info: %d bytes, offset %d\n",
		net_message.cursize, msg_readcount);

// bring up loading plaque for map changes within a demo.
// it will be hidden in CL_SignonReply() -- ericw
	if (cls.demoplayback)
		SCR_BeginLoadingPlaque();

//
// wipe the client_state_t struct
//
	CL_ClearState ();

// parse protocol version number
	cl_protocol = MSG_ReadLong ();
	switch (cl_protocol)
	{
	case PROTOCOL_RAVEN_111:
	case PROTOCOL_RAVEN_112:
	case PROTOCOL_UQE_113:
	case PROTOCOL_UH2_114:
	case PROTOCOL_HEXENWAIL_1:
		Con_Diagf (MAP, "Server protocol: %i%s\n", cl_protocol,
			   H2_JSProtocol19 (cl_protocol) ? " (jsHexen2)" : "");
		break;
	default:
		Con_Printf ("Server returned version %i, not %i, %i, %i or %i\n",
				cl_protocol, PROTOCOL_RAVEN_112, PROTOCOL_UQE_113,
				PROTOCOL_UH2_114, PROTOCOL_HEXENWAIL_1);
		return;
	}

// parse maxclients
	cl.maxclients = MSG_ReadByte ();
	if (cl.maxclients < 1 || cl.maxclients > MAX_CLIENTS)
	{
		Con_Printf("Bad maxclients (%d) from server\n", cl.maxclients);
		return;
	}
	cl.scores = (scoreboard_t *) Hunk_AllocName (cl.maxclients*sizeof(*cl.scores), "scores");

// parse gametype (but first check if this byte looks valid)
	{
		int peek_byte = MSG_ReadByte ();
		qboolean old_format = false;
		unsigned char *maps_ptr = NULL;
		int search_start;

		// If the byte is not a valid gametype (0=COOP, 1=DEATHMATCH),
		// it might be old demo format OR the start of levelname
		if (peek_byte != GAME_COOP && peek_byte != GAME_DEATHMATCH)
		{
			// Put the byte back
			msg_readcount--;

			// Search for "maps/" pattern in the message buffer
			search_start = msg_readcount;
			for (i = search_start; i < net_message.cursize - 5; i++)
			{
				if (net_message.data[i] == 'm' &&
				    net_message.data[i+1] == 'a' &&
				    net_message.data[i+2] == 'p' &&
				    net_message.data[i+3] == 's' &&
				    net_message.data[i+4] == '/')
				{
					maps_ptr = &net_message.data[i];
					break;
				}
			}

			if (maps_ptr)
			{
				// Found it! Work backwards to find the start of levelname
				// The levelname is before "maps/", may have null bytes between
				unsigned char *name_end = maps_ptr - 2;  // Skip back past ".bsp" if present

				// Skip null bytes to find end of levelname
				while (name_end > &net_message.data[msg_readcount] && *name_end == 0)
					name_end--;

				// Now find the start (preceded by null or non-printable)
				unsigned char *name_start = name_end;
				while (name_start > &net_message.data[msg_readcount])
				{
					// Check the character BEFORE name_start
					unsigned char prev = name_start[-1];
					// Stop at null, maxclients value (small), or control characters
					if (prev == 0 || prev < 32 || prev >= 127)
						break;
					name_start--;
				}

				// Extract name
				int name_len = name_end - (unsigned char*)name_start + 1;
				if (name_len > 0 && name_len < sizeof(cl.levelname))
				{
					memcpy(cl.levelname, name_start, name_len);
					cl.levelname[name_len] = 0;
				}
				else
				{
					q_strlcpy(cl.levelname, "keep_demo", sizeof(cl.levelname));  // Fallback
				}

				// Advance msg_readcount to "maps/" for model precache reading
				msg_readcount = maps_ptr - net_message.data;

				cl.gametype = GAME_COOP;
				old_format = true;
			}
			else
			{
				cl.gametype = GAME_COOP;
				str = MSG_ReadString ();
				q_strlcpy(cl.levelname, str, sizeof(cl.levelname));
				old_format = true;
			}
		}
		else
		{
			// New format - this byte is the gametype
			cl.gametype = peek_byte;
		}

		cl_update_inv_ex = (cl_protocol >= PROTOCOL_UH2_114 && !old_format);

		// Skip reading levelname below if we already read it
		if (!old_format)
		{
			// Need to read kingofhill first, then levelname
			if (cl.gametype == GAME_DEATHMATCH && cl_protocol > PROTOCOL_RAVEN_111)
				sv_kingofhill = MSG_ReadShort ();

			// parse signon message (levelname)
			str = MSG_ReadString ();
			q_strlcpy (cl.levelname, str, sizeof(cl.levelname));
		}
	}

	/* The title's color code must be the first byte of its own print. */
	Con_Printf ("\n");
	Con_Printf ("%c%s\n", 2, cl.levelname);

//
// first we go through and touch all of the precache data that still
// happens to be in the cache, so precaching something else doesn't
// needlessly purge it
//

// precache models
	memset (cl.model_precache, 0, sizeof(cl.model_precache));

	for (nummodels = 1 ; ; nummodels++)
	{
		str = MSG_ReadString ();
		if (!str[0])
			break;
		if (nummodels == MAX_MODELS)
		{
			Con_Printf ("Server sent too many model precaches\n");
			return;
		}
		q_strlcpy (model_precache[nummodels], str, MAX_QPATH);
		Mod_TouchModel (str);
	}
	Con_Diagf (MAP, "World model: %s\n", model_precache[1]);

// precache sounds
	memset (cl.sound_precache, 0, sizeof(cl.sound_precache));
	for (numsounds = 1 ; ; numsounds++)
	{
		str = MSG_ReadString ();
		if (!str[0])
			break;
		if (numsounds == MAX_SOUNDS)
		{
			Con_Printf ("Server sent too many sound precaches\n");
			return;
		}
		q_strlcpy (sound_precache[numsounds], str, MAX_QPATH);
		S_TouchSound (str);
	}

	/* Report the headroom, not just the count: large mod hubs are authored
	 * around these ceilings (uhexen2-dv19) and "Server sent too many ...
	 * precaches" is the only other signal, which arrives too late to plan
	 * around.  Same shape as the "Lightmaps: n/m pages" line.
	 * The sound ceiling is the one svc_sound can address on the protocol we
	 * actually negotiated, not the array bound -- quoting 1023 to a mod
	 * author on a protocol-19 server would be a lie worth 511 sounds. */
	maxsounds = (cl_protocol <= PROTOCOL_RAVEN_111) ? MAX_SOUNDS_OLD :
		    (cl_protocol <  PROTOCOL_UH2_114)  ? MAX_SOUNDS_H2MP :
							 MAX_SOUNDS_UH2;
	Con_Diagf (MAP, "Precache: %d/%d models, %d/%d sounds\n",
		   nummodels - 1, MAX_MODELS - 1, numsounds - 1, maxsounds - 1);

//
// now we try to load everything else until a cache allocation fails
//

	if (precache.integer)
	{
		total_loading_size = nummodels + numsounds;
		current_loading_size = 1;
		loading_stage = 2;
	}

	// copy the naked name of the map file to the cl structure
	COM_FileBase (model_precache[1], cl.mapname, sizeof(cl.mapname));

	//always precache the world!!!
	if (!model_precache[1][0])
	{
		// Demo file has corrupt/missing model data - this can happen with
		// old demos recorded with different engine versions or mod setups
		if (cls.demoplayback)
		{
			Con_Printf("Warning: Demo has corrupt model list, skipping to next demo\n");
			CL_StopPlayback();  // Stop this demo
			CL_NextDemo();      // Try next demo
			return;
		}
		Con_Printf("ERROR: World model name is empty! Cannot load map.\n");
		return;
	}
	SCR_SetLoadingStatus ("Loading map %s", cl.mapname);
	SCR_LoadingTick ();
	cl.model_precache[1] = Mod_ForName (model_precache[1], false);
	for (i = 2; i < nummodels; i++)
	{
		// Skip empty model names to prevent Mod_FindName crashes
		if (!model_precache[i][0])
		{
			Con_DPrintf("Warning: Empty model name at index %d, skipping\n", i);
			continue;
		}

		SCR_SetLoadingStatus ("Precaching models %d/%d", i, nummodels - 1);
		SCR_LoadingTick ();
		if (precache.integer)
		{
			cl.model_precache[i] = Mod_ForName (model_precache[i], false);
			current_loading_size++;
			D_ShowLoadingSize();
		}
		else
			cl.model_precache[i] = (qmodel_t *)Mod_FindName (model_precache[i]);

		if (cl.model_precache[i] == NULL)
		{
			Host_Error("Model %s not found", model_precache[i]);
			return;
		}
		CL_KeepaliveMessage ();
	}

	for (i = 0; i < MAX_PLAYER_CLASS; i++)
		player_models[i] = Game_ClassAvailable (i + 1) ?
			(qmodel_t *)Mod_FindName (game_classes[i].model) : NULL;

	/* Always init the 15 standard inventory items — needed for
	 * the ex_inventory-based HUD regardless of protocol version */
	if (cl.ex_items == NULL)
	{
		cl.ex_items = (ex_item_t *)Hunk_AllocName(MAX_ITEMS_EX * sizeof(ex_item_t), "ex_items_cl");
		cl.num_ex_items = 0;
		for (i = 0; i < 15; i++)
		{
			cl.num_ex_items += 1;
			cl.ex_items[i].id = (int)(i + 1);
			q_strlcpy(cl.ex_items[i].icon, va("gfx/arti%02d.lmp", i), MAX_QPATH);
		}
	}

	if (cl_protocol >= PROTOCOL_UH2_114)
	{
		// load model fx from server
		for (numfx = 1; ; numfx++)
		{
			str = MSG_ReadString();
			if (!str[0])
				break;
			if (numfx == MAX_MODELS)
			{
				Con_Printf("Server sent too many model effects\n");
				return;
			}
			for (j = 2; j < nummodels; j++)
			{
				if (!strcmp(cl.model_precache[j]->name, str))
				{
					#ifdef GLQUAKE
					cl.model_precache[j]->ex_flags = MSG_ReadShort();
					cl.model_precache[j]->glow_settings[COLOR_R] = MSG_ReadFloat();
					cl.model_precache[j]->glow_settings[COLOR_G] = MSG_ReadFloat();
					cl.model_precache[j]->glow_settings[COLOR_B] = MSG_ReadFloat();
					cl.model_precache[j]->glow_settings[COLOR_A] = MSG_ReadFloat();
					#endif
				}
			}
		}

		// read extended item icon overrides from server
		for (numitems = 0; ; numitems++)
		{
			j = MSG_ReadByte();

			if (j == 0)
				break;

			str = MSG_ReadString();
			for (i = 0; i < MAX_ITEMS_EX; i++)
			{
				if ((cl.ex_items[i].id == 0) || (cl.ex_items[i].id == j))
					break;
			}

			if (i >= MAX_ITEMS_EX)
			{
				Con_Printf("Server sent too many item defs\n");
				return;
			}
			cl.ex_items[i].id = j;
			q_strlcpy(cl.ex_items[i].icon, str, MAX_QPATH);
			cl.num_ex_items += 1;
		}

		if (precache.integer)
		{
			total_loading_size = nummodels + numsounds + numfx + numitems;
		}
	}

	/* Release the previous map's sound names before taking this map's, or the
	 * table grows for the whole process and a long playthrough dies on
	 * "S_FindName: out of sfx_t".  uhexen2-2die. */
	S_ClearPrecache ();

	S_BeginPrecaching ();
	for (i = 1; i < numsounds; i++)
	{
		SCR_SetLoadingStatus ("Precaching sounds %d/%d", i, numsounds - 1);
		SCR_LoadingTick ();
		cl.sound_precache[i] = S_PrecacheSound (sound_precache[i]);
		if (precache.integer)
		{
			current_loading_size++;
			D_ShowLoadingSize();
		}

		CL_KeepaliveMessage ();
	}
	S_EndPrecaching ();

	/* S_ClearPrecache above invalidated the temp-entity sound handles, which are
	 * file-static in cl_tent.c and are not part of cl.sound_precache, so the
	 * loop above did not rebuild them.  Re-take them now. */
	CL_PrecacheTEntSounds ();

	total_loading_size = 0;
	loading_stage = 0;

// local state
	cl_entities[0].model = cl.worldmodel = cl.model_precache[1];

	SCR_SetLoadingStatus ("Building world");
	SCR_LoadingTick ();
	R_NewMap ();

	if (!sv.active)
		Host_LoadStrings();
	CL_LoadPuzzleStrings();
	// mission pack, objectives strings
	if (Game_HasPortals ())
		CL_LoadInfoStrings();

	Hunk_Check ();		// make sure nothing is hurt

// we connected to the server, make sure the mouse is going - S.A.
	menu_disabled_mouse = false;
	IN_ActivateMouse();
}


/* Shared by the applying and skipping paths, before signon or entity
 * changes. Bit 20 is not an alpha byte on Raven's wire. jsHexen2 uses
 * it for an interpolation deadline BEFORE scale, not after it (#904). */
static int CL_ReadUpdateBits (int bits)
{
	if (bits & U_MOREBITS)
	{
		int b = MSG_ReadByte ();
		if (b < 0)
			Host_Error ("Truncated entity update%s", CL_Protocol19Hint ());
		bits |= b << 8;
	}
	if (bits & U_MOREBITS2)
	{
		int b = MSG_ReadByte ();
		if (b < 0)
			Host_Error ("Truncated entity update%s", CL_Protocol19Hint ());
		bits |= b << 16;
		if ((bits & U_ALPHA) && cl_protocol != PROTOCOL_HEXENWAIL_1 && !H2_JSProtocol19 (cl_protocol))
			Host_Error ("Unsupported entity update bit 20 on protocol %i%s",
				    cl_protocol, CL_Protocol19Hint ());
	}
	return bits;
}

/*
==================
CL_ParseUpdate

Parse an entity update message from the server
If an entities model or origin changes from frame to frame, it must be
relinked.  Other attributes can change without relinking.
==================
*/
static void CL_ParseUpdate (int bits)
{
	int		i;
	qmodel_t	*model;
	int		modnum;
	qboolean	forcelink;
	entity_t	*ent;
	int		num;
	entity_state2_t *ref_ent, *set_ent, build_ent, dummy;
	qmodel_t	*oldmodel;
	int		oldframe;
	qboolean	removed;

	if (cls.signon == SIGNONS - 1)
	{	// first update is the final signon stage
		cls.signon = SIGNONS;
		CL_SignonReply ();
	}

	if (bits & U_LONGENTITY)
		num = MSG_ReadShort ();
	else	num = MSG_ReadByte ();

	ent = CL_EntityNum (num);
	ent->baseline.flags |= BE_ON;
	ref_ent = NULL;

	for (i = 0; i < cl.frames[0].count; i++)
	{
		if (cl.frames[0].states[i].index == num)
		{
			ref_ent = &cl.frames[0].states[i];
			break;
		}
	}
	if (!ref_ent)
	{
		ref_ent = &build_ent;

		build_ent.index = num;
		build_ent.origin[0] = ent->baseline.origin[0];
		build_ent.origin[1] = ent->baseline.origin[1];
		build_ent.origin[2] = ent->baseline.origin[2];
		build_ent.angles[0] = ent->baseline.angles[0];
		build_ent.angles[1] = ent->baseline.angles[1];
		build_ent.angles[2] = ent->baseline.angles[2];
		build_ent.modelindex = ent->baseline.modelindex;
		build_ent.frame = ent->baseline.frame;
		build_ent.colormap = ent->baseline.colormap;
		build_ent.skin = ent->baseline.skin;
		build_ent.effects = ent->baseline.effects;
		build_ent.scale = ent->baseline.scale;
		build_ent.drawflags = ent->baseline.drawflags;
		build_ent.abslight = ent->baseline.abslight;
		build_ent.alpha = ent->baseline.alpha;
	}

	if (cl.need_build && cl.frames[1].count < MAX_CLIENT_STATES*2)
	{	// new sequence, first valid frame
		set_ent = &cl.frames[1].states[cl.frames[1].count];
		cl.frames[1].count++;
	}
	/* Past capacity the state is dropped into dummy: a server that
	 * never sends svc_reference must not walk count off the array.
	 * The entity itself is still updated below. */
	else
		set_ent = &dummy;

	/* For cl_muzzle: the model before U_CLEAR_ENT wipes the slot.  The
	 * server repeats that bit on a new entity's first updates until the
	 * client acknowledges one, and a repeat is the same entity. */
	oldmodel = ent->model;
	oldframe = ent->frame;
	removed = CL_Muzzle_TakeRemoved (num);

	if (bits & U_CLEAR_ENT)
	{
		memset(ent, 0, sizeof(entity_t));
		memset(ref_ent, 0, sizeof(*ref_ent));
		ref_ent->index = num;
	}

	*set_ent = *ref_ent;

	/* No previous frame to lerp from only when the client holds no copy:
	 * a fresh or U_CLEAR_ENT slot (no model), or one CL_RelinkEntities
	 * dropped (forcelink).  Not msgtime != cl.mtime[1] as in Quake: the
	 * server skips an unchanged entity, so missing from the last message
	 * means held there, and its msg_origins[0] is where it stood (#494). */
	forcelink = (ent->model == NULL || ent->forcelink);

	ent->msgtime = cl.mtime[0];

	if (bits & U_MODEL)
	{
		modnum = MSG_ReadShort ();
		if (modnum < 0 || modnum >= MAX_MODELS)
			Host_Error ("%s: bad modnum%s", __thisfunc__, CL_Protocol19Hint ());
	}
	else	modnum = ref_ent->modelindex;

	model = cl.model_precache[modnum];
	set_ent->modelindex = modnum;
	if (model != ent->model)
	{
		ent->model = model;
		// automatic animation (torches, etc) can
		// be either all together or randomized
		if (model)
		{
			if (model->synctype == ST_RAND)
				ent->syncbase = rand() * (1.0 / RAND_MAX);
			else	ent->syncbase = 0.0;
		}
		else	forcelink = true;	// hack to make null model players work
#ifdef GLQUAKE
		if (num > 0 && num <= cl.maxclients)
			R_TranslatePlayerSkin (num - 1);
#endif
		ent->lerpflags |= LERP_RESETANIM;	// no pose lerp across models
	}

	if (bits & U_FRAME)
	{
		/* Pose-driven anim lerp (Ironwail port): R_AliasResolveLerp at
		 * render time tracks pose changes against e->currentpose and
		 * starts a new lerp when the resolved pose differs.  No client
		 * bookkeeping needed when the frame index changes here. */
		int newframe = MSG_ReadByte ();
		set_ent->frame = ent->frame = newframe;
	}
	else	ent->frame = ref_ent->frame;

	if (bits & U_COLORMAP)
		set_ent->colormap = i = MSG_ReadByte();
	else	i = ref_ent->colormap;

	/* Quake's player colormap is a slot, not a Hexen II color shade. */
	if (model && !model->path_id)
	{
		i = 0;
		ent->sourcecolormap = vid.colormap;
	}
	else if (num && num <= cl.maxclients)
		ent->colormap = ent->sourcecolormap = cl.scores[num-1].translations;
	else	ent->sourcecolormap = vid.colormap;

	if (!i)
	{
		ent->colorshade = i;
		ent->colormap = ent->sourcecolormap;
	}
	else
	{
		ent->colorshade = i;
#ifdef GLQUAKE
//		ent->colormap = vid.colormap;
		ent->colormap = globalcolormap;
#else
		ent->colormap = globalcolormap;
#endif
	}

	if (bits & U_SKIN)
	{
		set_ent->skin = ent->skinnum = MSG_ReadByte();
		set_ent->drawflags = ent->drawflags = MSG_ReadByte();
	}
	else
	{
		ent->skinnum = ref_ent->skin;
		ent->drawflags = ref_ent->drawflags;
	}

	if (bits & U_EFFECTS)
		set_ent->effects = ent->effects = MSG_ReadByte();
	else	ent->effects = ref_ent->effects;

// shift the known values for interpolation
	VectorCopy (ent->msg_origins[0], ent->msg_origins[1]);
	VectorCopy (ent->msg_angles[0], ent->msg_angles[1]);

	if (bits & U_ORIGIN1)
		set_ent->origin[0] = ent->msg_origins[0][0] = MSG_ReadCoord ();
	else	ent->msg_origins[0][0] = ref_ent->origin[0];

	if (bits & U_ANGLE1)
		set_ent->angles[0] = ent->msg_angles[0][0] = H2_ReadAngle (cl_protocol);
	else	ent->msg_angles[0][0] = ref_ent->angles[0];

	if (bits & U_ORIGIN2)
		set_ent->origin[1] = ent->msg_origins[0][1] = MSG_ReadCoord ();
	else	ent->msg_origins[0][1] = ref_ent->origin[1];

	if (bits & U_ANGLE2)
		set_ent->angles[1] = ent->msg_angles[0][1] = H2_ReadAngle (cl_protocol);
	else	ent->msg_angles[0][1] = ref_ent->angles[1];

	if (bits & U_ORIGIN3)
		set_ent->origin[2] = ent->msg_origins[0][2] = MSG_ReadCoord ();
	else	ent->msg_origins[0][2] = ref_ent->origin[2];

	if (bits & U_ANGLE3)
		set_ent->angles[2] = ent->msg_angles[0][2] = H2_ReadAngle (cl_protocol);
	else	ent->msg_angles[0][2] = ref_ent->angles[2];

	if ((bits & U_LERPFINISH) && H2_JSProtocol19 (cl_protocol))
	{
		ent->lerpfinish = ent->msgtime + MSG_ReadByte () / 255.0;
		ent->lerpflags |= LERP_FINISH;
	}
	else
		ent->lerpflags &= ~LERP_FINISH;

	if (bits & U_SCALE)
	{
		set_ent->scale = ent->scale = MSG_ReadByte();
		set_ent->abslight = ent->abslight = MSG_ReadByte();
	}
	else
	{
		ent->scale = ref_ent->scale;
		ent->abslight = ref_ent->abslight;
	}

	if ((bits & U_ALPHA) && cl_protocol == PROTOCOL_HEXENWAIL_1)
		set_ent->alpha = ent->alpha = MSG_ReadByte();
	else
		ent->alpha = ref_ent->alpha;

	if (bits & U_NOLERP)
	{
		// U_NOLERP marks MOVETYPE_STEP entities (monsters, doors, plats).
		// Hexen II's protocol uses U_NOLERP the way Quake uses U_STEP.
		// Pre-r_lerpmove behavior was to forcelink (snap on every update),
		// producing visible 20 Hz stutter on the entities the player
		// looks at most.  With r_lerpmove on, hand them to the render-
		// time fixed-window lerp branch in CL_RelinkEntities by raising
		// LERP_MOVESTEP; the msg_origins per-tick path is bypassed.
		/* A wall spider falls as MOVETYPE_TOSS.  On landing, neither
		 * the old step endpoints nor the time spent falling belong
		 * to the new walk cycle. */
		if (!(ent->lerpflags & LERP_MOVESTEP))
		{
			ent->lerpflags |= LERP_RESETMOVE;
			ent->movethinktime = 0;
		}
		ent->lerpflags |= LERP_MOVESTEP;
		if (!r_lerpmove.integer)
			ent->forcelink = true;
		else if (!forcelink && (ent->frame != oldframe ||
			 !VectorCompare (ent->msg_origins[0], ent->msg_origins[1]) ||
			 !VectorCompare (ent->msg_angles[0], ent->msg_angles[1])))
			ent->movelerptime = CL_StepThinkInterval (&ent->movethinktime,
							ent->movelerptime, ent->msgtime);
	}
	else
		ent->lerpflags &= ~LERP_MOVESTEP;

	if (forcelink)
	{	// didn't have an update last message
		VectorCopy (ent->msg_origins[0], ent->msg_origins[1]);
		VectorCopy (ent->msg_origins[0], ent->origin);
		VectorCopy (ent->msg_angles[0], ent->msg_angles[1]);
		VectorCopy (ent->msg_angles[0], ent->angles);
		ent->forcelink = true;
	}

	/* New to the client: no previous frame, and a model it did not
	 * have, or the slot was removed on the wire since (svc_clear_edicts:
	 * a new edict can come back with the old one's model). */
	if (ent->model && forcelink && (ent->model != oldmodel || removed))
		CL_Muzzle_NewEntity (num);
}

static void CL_ParseUpdate2 (int bits)
{
	if (bits & U_LONGENTITY)
		MSG_ReadShort ();
	else	MSG_ReadByte ();
	if (bits & U_MODEL)
		MSG_ReadShort ();
	if (bits & U_FRAME)
		MSG_ReadByte ();
	if (bits & U_COLORMAP)
		MSG_ReadByte();
	if (bits & U_SKIN)
	{
		MSG_ReadByte();
		MSG_ReadByte();
	}
	if (bits & U_EFFECTS)
		MSG_ReadByte();
	if (bits & U_ORIGIN1)
		MSG_ReadCoord ();
	if (bits & U_ANGLE1)
		H2_ReadAngle (cl_protocol);
	if (bits & U_ORIGIN2)
		MSG_ReadCoord ();
	if (bits & U_ANGLE2)
		H2_ReadAngle (cl_protocol);
	if (bits & U_ORIGIN3)
		MSG_ReadCoord ();
	if (bits & U_ANGLE3)
		H2_ReadAngle (cl_protocol);
	if ((bits & U_LERPFINISH) && H2_JSProtocol19 (cl_protocol))
		MSG_ReadByte ();
	if (bits & U_SCALE)
	{
		MSG_ReadByte();
		MSG_ReadByte();
	}
	if ((bits & U_ALPHA) && cl_protocol == PROTOCOL_HEXENWAIL_1)
		MSG_ReadByte();
}

/*
==================
CL_ParseBaseline
==================
*/
static void CL_ParseBaseline (entity_t *ent)
{
	ent->baseline.modelindex = CL_ReadBaselineModel ();
	/* Checked here rather than at each use: CL_ParseStatic indexes
	 * model_precache[] with it directly, and an entity update without
	 * U_MODEL (CL_ParseUpdate) or a svc_reference state inherits it the
	 * same way.  A hostile server or demo sends -1 or 0xffff. */
	if (ent->baseline.modelindex < 0 ||
	    ent->baseline.modelindex >= MAX_MODELS)
		Host_Error ("%s: bad modelindex %i%s", __thisfunc__,
			    ent->baseline.modelindex, CL_Protocol19Hint ());
	CL_ReadEntityBaselineFields (&ent->baseline, BASELINE_H2);
}


/*
==================
CL_ParseClientdata

Server information pertaining to this client only
==================
*/
static void CL_ParseClientdata (int bits)
{
	int	i;

	if (bits & SU_VIEWHEIGHT)
	{
		float oldheight = cl.viewheight;
		cl.viewheight = MSG_ReadChar ();
		/* Initialize smooth crouch on first set */
		if (oldheight == 0 && cl.crouch == 0)
			cl.crouch = cl.viewheight;
	}
//rjr	else	cl.viewheight = DEFAULT_VIEWHEIGHT;

	if (bits & SU_IDEALPITCH)
		cl.idealpitch = MSG_ReadChar ();

	if (bits & SU_IDEALROLL)
		cl.idealroll = MSG_ReadChar ();
//rjr	else	cl.idealroll = 0;

	VectorCopy (cl.mvelocity[0], cl.mvelocity[1]);
	for (i = 0; i < 3; i++)
	{
		if (bits & (SU_PUNCH1<<i))
			cl.punchangle[i] = MSG_ReadChar();
//rjr		else	cl.punchangle[i] = 0;
		if (bits & (SU_VELOCITY1<<i))
			cl.mvelocity[0][i] = MSG_ReadChar()*16;
//rjr		else	cl.mvelocity[0][i] = 0;
	}

	/* Keep the last two punchangle values so V_CalcRefdef can blend
	 * between them.  Ported from Ironwail / QuakeSpasm (johnfitz), whose
	 * CL_ParseClientdata does exactly this.  punchangle arrives as whole
	 * degrees in a char, so without the blend the view snaps in integer
	 * steps.  uhexen2-g7a9 */
	if (v_punchangles[0][0] != cl.punchangle[0] ||
	    v_punchangles[0][1] != cl.punchangle[1] ||
	    v_punchangles[0][2] != cl.punchangle[2])
	{
		VectorCopy (v_punchangles[0], v_punchangles[1]);
		VectorCopy (cl.punchangle, v_punchangles[0]);
		cl.punchtime = cl.time;
	}

	/* No SU_ITEMS on the wire any more (the bit was recycled); the
	 * old compare/flash block here read the punchangle loop counter
	 * and forced cl.items = 3 on every packet.  Removed. */

	cl.onground = ((bits & SU_ONGROUND) != 0);
	cl.inwater  = ((bits & SU_INWATER)  != 0);

	if (bits & SU_WEAPONFRAME)
		cl.stats[STAT_WEAPONFRAME] = MSG_ReadByte ();
//rjr	else	cl.stats[STAT_WEAPONFRAME] = 0;

	if (bits & SU_ARMOR)
	{
		cl.stats[STAT_ARMOR] = MSG_ReadByte ();
		//Sbar_Changed();
	}

	if (bits & SU_WEAPON)
	{
		cl.stats[STAT_WEAPON] = MSG_ReadShort ();
		//Sbar_Changed();
	}

	/*
	sc1 = sc2 = 0;

	if (bits & SU_SC1)
		sc1 = MSG_ReadLong ();
	if (bits & SU_SC2)
		sc2 = MSG_ReadLong ();

	if (sc1 & SC1_HEALTH)
		cl.v.health = MSG_ReadShort();
	if (sc1 & SC1_LEVEL)
		cl.v.level = MSG_ReadByte();
	if (sc1 & SC1_INTELLIGENCE)
		cl.v.intelligence = MSG_ReadByte();
	if (sc1 & SC1_WISDOM)
		cl.v.wisdom = MSG_ReadByte();
	if (sc1 & SC1_STRENGTH)
		cl.v.strength = MSG_ReadByte();
	if (sc1 & SC1_DEXTERITY)
		cl.v.dexterity = MSG_ReadByte();
	if (sc1 & SC1_WEAPON)
		cl.v.weapon = MSG_ReadByte();
	if (sc1 & SC1_BLUEMANA)
		cl.v.bluemana = MSG_ReadByte();
	if (sc1 & SC1_GREENMANA)
		cl.v.greenmana = MSG_ReadByte();
	if (sc1 & SC1_EXPERIENCE)
		cl.v.experience = MSG_ReadLong();
	if (sc1 & SC1_CNT_TORCH)
		cl.v.cnt_torch = MSG_ReadByte();
	if (sc1 & SC1_CNT_H_BOOST)
		cl.v.cnt_h_boost = MSG_ReadByte();
	if (sc1 & SC1_CNT_SH_BOOST)
		cl.v.cnt_sh_boost = MSG_ReadByte();
	if (sc1 & SC1_CNT_MANA_BOOST)
		cl.v.cnt_mana_boost = MSG_ReadByte();
	if (sc1 & SC1_CNT_TELEPORT)
		cl.v.cnt_teleport = MSG_ReadByte();
	if (sc1 & SC1_CNT_TOME)
		cl.v.cnt_tome = MSG_ReadByte();
	if (sc1 & SC1_CNT_SUMMON)
		cl.v.cnt_summon = MSG_ReadByte();
	if (sc1 & SC1_CNT_INVISIBILITY)
		cl.v.cnt_invisibility = MSG_ReadByte();
	if (sc1 & SC1_CNT_GLYPH)
		cl.v.cnt_glyph = MSG_ReadByte();
	if (sc1 & SC1_CNT_HASTE)
		cl.v.cnt_haste = MSG_ReadByte();
	if (sc1 & SC1_CNT_BLAST)
		cl.v.cnt_blast = MSG_ReadByte();
	if (sc1 & SC1_CNT_POLYMORPH)
		cl.v.cnt_polymorph = MSG_ReadByte();
	if (sc1 & SC1_CNT_FLIGHT)
		cl.v.cnt_flight = MSG_ReadByte();
	if (sc1 & SC1_CNT_CUBEOFFORCE)
		cl.v.cnt_cubeofforce = MSG_ReadByte();
	if (sc1 & SC1_CNT_INVINCIBILITY)
		cl.v.cnt_invincibility = MSG_ReadByte();
	if (sc1 & SC1_ARTIFACT_ACTIVE)
		cl.v.artifact_active = MSG_ReadFloat();
	if (sc1 & SC1_ARTIFACT_LOW)
		cl.v.artifact_low = MSG_ReadFloat();
	if (sc1 & SC1_MOVETYPE)
		cl.v.movetype = MSG_ReadByte();
	if (sc1 & SC1_CAMERAMODE)
		cl.v.cameramode = MSG_ReadByte();
	if (sc1 & SC1_HASTED)
		cl.v.hasted = MSG_ReadFloat();
	if (sc1 & SC1_INVENTORY)
		cl.v.inventory = MSG_ReadByte();
	if (sc1 & SC1_RINGS_ACTIVE)
		cl.v.rings_active = MSG_ReadFloat();

	if (sc2 & SC2_RINGS_LOW)
		cl.v.rings_low = MSG_ReadFloat();
	if (sc2 & SC2_AMULET)
		cl.v.armor_amulet = MSG_ReadByte();
	if (sc2 & SC2_BRACER)
		cl.v.armor_bracer = MSG_ReadByte();
	if (sc2 & SC2_BREASTPLATE)
		cl.v.armor_breastplate = MSG_ReadByte();
	if (sc2 & SC2_HELMET)
		cl.v.armor_helmet = MSG_ReadByte();
	if (sc2 & SC2_FLIGHT_T)
		cl.v.ring_flight = MSG_ReadByte();
	if (sc2 & SC2_WATER_T)
		cl.v.ring_water = MSG_ReadByte();
	if (sc2 & SC2_TURNING_T)
		cl.v.ring_turning = MSG_ReadByte();
	if (sc2 & SC2_REGEN_T)
		cl.v.ring_regeneration = MSG_ReadByte();
	if (sc2 & SC2_HASTE_T)
		cl.v.haste_time = MSG_ReadFloat();
	if (sc2 & SC2_TOME_T)
		cl.v.tome_time = MSG_ReadFloat();
	if (sc2 & SC2_PUZZLE1)
		q_snprintf(cl.puzzle_pieces[0], sizeof(cl.puzzle_pieces[0]), "%.9s", MSG_ReadString());
	if (sc2 & SC2_PUZZLE2)
		q_snprintf(cl.puzzle_pieces[1], sizeof(cl.puzzle_pieces[0]), "%.9s", MSG_ReadString());
	if (sc2 & SC2_PUZZLE3)
		q_snprintf(cl.puzzle_pieces[2], sizeof(cl.puzzle_pieces[0]), "%.9s", MSG_ReadString());
	if (sc2 & SC2_PUZZLE4)
		q_snprintf(cl.puzzle_pieces[3], sizeof(cl.puzzle_pieces[0]), "%.9s", MSG_ReadString());
	if (sc2 & SC2_PUZZLE5)
		q_snprintf(cl.puzzle_pieces[4], sizeof(cl.puzzle_pieces[0]), "%.9s", MSG_ReadString());
	if (sc2 & SC2_PUZZLE6)
		q_snprintf(cl.puzzle_pieces[5], sizeof(cl.puzzle_pieces[0]), "%.9s", MSG_ReadString());
	if (sc2 & SC2_PUZZLE7)
		q_snprintf(cl.puzzle_pieces[6], sizeof(cl.puzzle_pieces[0]), "%.9s", MSG_ReadString());
	if (sc2 & SC2_PUZZLE8)
		q_snprintf(cl.puzzle_pieces[7], sizeof(cl.puzzle_pieces[0]), "%.9s", MSG_ReadString());
	if (sc2 & SC2_MAXHEALTH)
		cl.v.max_health = MSG_ReadShort();
	if (sc2 & SC2_MAXMANA)
		cl.v.max_mana = MSG_ReadByte();
	if (sc2 & SC2_FLAGS)
		cl.v.flags = MSG_ReadFloat();

	if ((sc1 & SC1_STAT_BAR) || (sc2 & SC2_STAT_BAR))
		Sbar_Changed();

	if ((sc1 & SC1_INV) || (sc2 & SC2_INV))
		SB_InvChanged();
	*/
}

/*
=====================
CL_NewTranslation
=====================
*/
void CL_NewTranslation (int slot)
{
#ifndef GLQUAKE
	int	i, j;
	int	top, bottom;
	byte	*dest, *source, *sourceA, *sourceB, *colorA, *colorB;
#endif

	if (slot < 0 || slot >= cl.maxclients)
		Sys_Error ("%s: slot > cl.maxclients", __thisfunc__);
	if (!cl.scores[slot].playerclass)
		return;

#ifdef GLQUAKE
	R_TranslatePlayerSkin (slot);
	return;
#else

	dest = cl.scores[slot].translations;
	source = vid.colormap;
	memcpy (dest, vid.colormap, sizeof(cl.scores[slot].translations));
	top = (cl.scores[slot].colors & 0xf0) >> 4;
	bottom = (cl.scores[slot].colors & 15);

	if (top > 11 || bottom > 11)
		Con_Printf("Invalid Player Color: %d,%d\n", top, bottom);
	if (top > 10)
		top = 0;
	if (bottom > 10)
		bottom = 0;
	top -= 1;
	bottom -= 1;

//	Con_Printf("Class is %d for slot %d\n",(int)cl.scores[slot].playerclass,slot);
	for (i = 0; i < VID_GRADES; i++, dest += 256, source += 256)
	{
		colorA = playerTranslation + 256 + color_offsets[(int)cl.scores[slot].playerclass-1];
		colorB = colorA + 256;
		sourceA = colorB + 256 + (top * 256);
		sourceB = colorB + 256 + (bottom * 256);
		for (j = 0; j < 256; j++, colorA++, colorB++, sourceA++, sourceB++)
		{
			if (top >= 0 && (*colorA != 255))
				dest[j] = source[*sourceA];
			if (bottom >= 0 && (*colorB != 255))
				dest[j] = source[*sourceB];
		}
	}
#endif
}

/*
=====================
CL_ParseStatic
=====================
*/
static void CL_ParseStatic (void)
{
	entity_t *ent;
	int	i;

	i = cl.num_statics;
	if (i >= MAX_STATIC_ENTITIES)
	{
		static entity_t	dummy;
		Con_Printf ("Too many static entities\n");
		CL_ParseBaseline (&dummy);
		return;
	}
	ent = &cl_static_entities[i];
	cl.num_statics++;
	CL_ParseBaseline (ent);

// copy it to the current state (CL_ParseBaseline bounded modelindex)
	ent->model = cl.model_precache[ent->baseline.modelindex];
	ent->frame = ent->baseline.frame;
	ent->colormap = vid.colormap;
	ent->skinnum = ent->baseline.skin;
	ent->scale = ent->baseline.scale;
	ent->effects = ent->baseline.effects;
	ent->drawflags = ent->baseline.drawflags;
	ent->abslight = ent->baseline.abslight;
	ent->alpha = ent->baseline.alpha;

	VectorCopy (ent->baseline.origin, ent->origin);
	VectorCopy (ent->baseline.angles, ent->angles);
	R_AddEfrags (ent);
}

static void CL_ParseParticleEffect (void)
{
	vec3_t org, direction;
	int color, count;

	count = CL_ReadParticleEffect (org, direction, &color);
	R_RunParticleEffect (org, direction, color, count);
}

static void CL_ParseParticleEffect2 (void)
{
	vec3_t org, dmin, dmax;
	int color, count, effect;

	CL_ReadParticleEffect2 (org, dmin, dmax, &color, &count, &effect);
	R_RunParticleEffect2 (org, dmin, dmax, color, (ptype_t) effect, count);
}

static void CL_ParseParticleEffect3 (void)
{
	vec3_t org, box;
	int color, count, effect;

	CL_ReadParticleEffect3 (org, box, &color, &count, &effect);
	R_RunParticleEffect3 (org, box, color, (ptype_t) effect, count);
}

static void CL_ParseParticleEffect4 (void)
{
	vec3_t org;
	float radius;
	int color, count, effect;

	CL_ReadParticleEffect4 (org, &radius, &color, &count, &effect);
	R_RunParticleEffect4 (org, radius, color, (ptype_t) effect, count);
}

/*
===================
CL_ParseStaticSound
===================
*/
static void CL_ParseStaticSound (void)
{
	vec3_t	org;
	int	sound_num, vol, atten;
	int	i;

	for (i = 0; i < 3; i++)
		org[i] = MSG_ReadCoord ();

	if (cl_protocol == PROTOCOL_RAVEN_111)
		sound_num = MSG_ReadByte ();
	else	sound_num = MSG_ReadShort();
	vol = MSG_ReadByte ();
	atten = MSG_ReadByte ();

	if (sound_num < 0 || sound_num >= MAX_SOUNDS)
	{
		Con_DPrintf("%s: sound_num %i out of range\n", __thisfunc__, sound_num);
		return;
	}

	S_StaticSound (cl.sound_precache[sound_num], org, vol, atten);
}


static void CL_Plaque(void)
{
	int	idx;

	idx = MSG_ReadShort ();

	if (idx > 0 && idx <= host_string_count)
		SCR_SetPlaqueMessage (Host_GetString(idx - 1));
	else	SCR_SetPlaqueMessage ("");
}

static void CL_ParticleExplosion(void)
{
	vec3_t	org;
	short	color, radius, counter;

	org[0] = MSG_ReadCoord();
	org[1] = MSG_ReadCoord();
	org[2] = MSG_ReadCoord();
	color = MSG_ReadShort();
	radius = MSG_ReadShort();
	counter = MSG_ReadShort();

	R_ColoredParticleExplosion(org,color,radius,counter);
}

static void CL_ParseRainEffect(void)
{
	vec3_t	org, e_size;
	short	color,count;
	int	x_dir, y_dir;

	org[0] = MSG_ReadCoord();
	org[1] = MSG_ReadCoord();
	org[2] = MSG_ReadCoord();
	e_size[0] = MSG_ReadCoord();
	e_size[1] = MSG_ReadCoord();
	e_size[2] = MSG_ReadCoord();
	x_dir = H2_ReadAngle (cl_protocol);
	y_dir = H2_ReadAngle (cl_protocol);
	color = MSG_ReadShort();
	count = MSG_ReadShort();

	/* svc_raineffect carries no Z direction, so this one-shot path has no
	 * mapper-chosen fall speed to pass on -- 0 keeps the stock spread. */
	R_RainEffect(org,e_size,x_dir,y_dir,0,color,count);
}


#if 0	/* for debugging. from fteqw. */
static void CL_DumpPacket (void)
{
	int			i, pos;
	unsigned char	*packet = net_message.data;

	Con_Printf("%s, BEGIN:\n", __thisfunc__);
	pos = 0;
	while (pos < net_message.cursize)
	{
		Con_Printf("%5i ", pos);
		for (i = 0; i < 16; i++)
		{
			if (pos >= net_message.cursize)
				Con_Printf(" X ");
			else	Con_Printf("%2x ", packet[pos]);
			pos++;
		}
		pos -= 16;
		for (i = 0; i < 16; i++)
		{
			if (pos >= net_message.cursize)
				Con_Printf("X");
			else if (packet[pos] == 0)
				Con_Printf(".");
			else	Con_Printf("%c", packet[pos]);
			pos++;
		}
		Con_Printf("\n");
	}

	Con_Printf("%s, --- END ---\n", __thisfunc__);
}
#endif	/* CL_DumpPacket */

/*
===============
CL_DumpMessageContext

Hex and ASCII of the bytes around a parse failure, bounded to a window rather
than the whole packet (which can be NET_MAXMESSAGE and would scroll the console
away from the thing worth reading).  The failing offset is marked.

The ASCII column is the point.  A desynchronised parser reads the middle of a
string payload as command bytes, so the dump of a genuine desync reads as
plain English text -- which is what tells you the stream slipped rather than
that the server sent something exotic.
===============
*/
static void CL_DumpMessageContext (int badpos)
{
	const unsigned char	*packet = (const unsigned char *) net_message.data;
	int	start, end, pos, i;

	start = (badpos - 32) & ~15;
	if (start < 0)
		start = 0;
	end = badpos + 32;
	if (end > net_message.cursize)
		end = net_message.cursize;

	Con_Printf ("  packet is %d bytes; showing %d..%d\n",
		    net_message.cursize, start, end - 1);

	for (pos = start; pos < end; pos += 16)
	{
		Con_Printf ("  %5i ", pos);
		for (i = 0; i < 16; i++)
		{
			if (pos + i >= end)
				Con_Printf ("   ");
			else if (pos + i == badpos)
				Con_Printf (">%02x", packet[pos + i]);
			else
				Con_Printf (" %02x", packet[pos + i]);
		}
		Con_Printf ("  ");
		for (i = 0; i < 16; i++)
		{
			if (pos + i >= end)
				break;
			if (packet[pos + i] >= 32 && packet[pos + i] < 127)
				Con_Printf ("%c", packet[pos + i]);
			else
				Con_Printf (".");
		}
		Con_Printf ("\n");
	}
}

#define SHOWNET(S)						\
do {								\
	if (cl_shownet.integer == 2)				\
		Con_Printf ("%3i:%s\n", msg_readcount-1, (S));	\
} while (0)

/*
=====================
CL_ParseServerMessage
=====================
*/
void CL_ParseServerMessage (void)
{
	int		cmd;
	int		i, j, k;
	int		EntityCount = 0;
	int		EntitySize = 0;
	int		before;
	/* The message parsed immediately before the current one, kept so that a
	 * parse failure can name what ran off the rails.  A desync is always the
	 * fault of the PRECEDING message reading the wrong number of bytes, so the
	 * failing command byte on its own points at the wrong place. */
	int		prev_cmd = -1, prev_pos = 0;
	int		cur_cmd = -1, cur_pos = 0;
	static		double lasttime;
	static		qboolean packet_loss = false;
	entity_t	*ent;
	qmodel_t	*model;
	int		sc1, sc2, sc3 = 0;
	byte		test;
	float		compangles[2][3];
	vec3_t		deltaangles;
	const char	*str;

// if recording demos, copy the message out
	if (net_message.cursize > LastServerMessageSize)
	{
		LastServerMessageSize = net_message.cursize;
	}

	if (cl_shownet.integer == 1)
	{
		Con_Printf ("Time: %2.2f Pck: %i ", realtime - lasttime, net_message.cursize);
		lasttime = realtime;
	}
	else if (cl_shownet.integer == 2)
	{
		Con_Printf ("------------------\n");
	}

	cl.onground = false;	// unless the server says otherwise

// parse the message
	MSG_BeginReading ();

	while (1)
	{
		if (msg_badread)
			Host_Error ("%s: Bad server message%s", __thisfunc__, CL_Protocol19Hint ());

		prev_cmd = cur_cmd;
		prev_pos = cur_pos;
		cur_pos = msg_readcount;

		cmd = MSG_ReadByte ();
		cur_cmd = cmd;

		if (cmd == -1)
		{
			if (cl_shownet.integer == 1)
				Con_Printf ("Ent: %i (%i bytes)", EntityCount, EntitySize);
			SHOWNET("END OF MESSAGE");
			return; // end of message
		}

	// if the high bit of the command byte is set, it is a fast update
		if (cmd & 128)
		{
			int bits;
			before = msg_readcount;
			/* not an svc code -- flag it so a later parse failure reports
			 * "entity fast update" rather than a meaningless byte value */
			cur_cmd = -2;
			SHOWNET("fast update");
			bits = CL_ReadUpdateBits (cmd & 127);
			if (packet_loss)
				CL_ParseUpdate2 (bits);
			else	CL_ParseUpdate (bits);

			EntityCount++;
			EntitySize += msg_readcount - before + 1;
			continue;
		}

		if (cmd < (int)NUM_SVC_STRINGS) {
			SHOWNET(svc_strings[cmd]);
		}

	// other commands
		switch (cmd)
		{
		default:
			/* There is no such thing as an unknown-but-skippable message, and
			 * the code that used to be here made things strictly worse.  It read
			 * and discarded one byte for cmd 0, cmd 33 and anything >= 80, under
			 * a comment claiming those were "SoT custom protocol messages"
			 * (0, 33, 80, 84, 89, 97-101, 105, 108, 110, 115-117, 121).
			 *
			 * Decode that list as ASCII and it reads: NUL ! P T Y a b c d e i l
			 * n s t u y.  Those are letters -- the common ones, plus a string
			 * terminator and some capitals.  They are not a protocol.  They are
			 * what a parser sees when it has slipped into the middle of a string
			 * payload and is reading English text as command bytes.  This
			 * engine's svc space stops at svc_fog (56) and its server emits
			 * nothing above that, so a byte >= 80 arriving here can only be
			 * garbage.
			 *
			 * So the "graceful" skip was inventing a one-byte payload for a
			 * message that does not exist, guaranteeing the stream stayed
			 * desynchronised for the rest of the packet -- silently misapplied
			 * entity state instead of a diagnosable error.  The desync that
			 * produced the observed bytes was uhexen2-6ugh (svc_clear_edicts
			 * count width), fixed in f048c3394.  uhexen2-48vd.
			 *
			 * Fail loudly, and say enough to find the real culprit: the command
			 * that ran off the rails is the one BEFORE this byte, not this byte.
			 */
			Con_Printf ("Illegible server message: %d (0x%02x) at offset %d\n",
				    cmd, cmd, cur_pos);
			if (prev_cmd >= 0)
				Con_Printf ("  previous message: %s (%d) at offset %d, %d bytes\n",
					    (prev_cmd < (int)NUM_SVC_STRINGS) ?
						svc_strings[prev_cmd] : "<unnamed>",
					    prev_cmd, prev_pos, cur_pos - prev_pos);
			else if (prev_cmd == -2)
				Con_Printf ("  previous message: entity fast update at offset %d\n",
					    prev_pos);
			CL_DumpMessageContext (cur_pos);
			Host_Error ("%s: Illegible server message %d%s", __thisfunc__, cmd,
				    CL_Protocol19Hint ());
			break;

		case svc_nop:
		//	Con_Printf ("svc_nop\n");
			break;

		case svc_time:
			cl.mtime[1] = cl.mtime[0];
			cl.mtime[0] = MSG_ReadFloat ();
			break;

		case svc_clientdata:
			i = MSG_ReadShort ();
			CL_ParseClientdata (i);
			break;

		case svc_version:
			cl_protocol = MSG_ReadLong ();
			switch (cl_protocol)
			{
			case PROTOCOL_RAVEN_111:
			case PROTOCOL_RAVEN_112:
			case PROTOCOL_UQE_113:
			case PROTOCOL_UH2_114:
			case PROTOCOL_HEXENWAIL_1:
				Con_Diagf (MAP, "Server protocol: %i%s\n", cl_protocol,
					   H2_JSProtocol19 (cl_protocol) ? " (jsHexen2)" : "");
				break;
			default:
				Host_Error ("%s: Server is protocol %i instead of %i, %i, %i or %i",
						__thisfunc__, cl_protocol,
						PROTOCOL_RAVEN_112, PROTOCOL_UQE_113,
						PROTOCOL_UH2_114, PROTOCOL_HEXENWAIL_1);
			}
			break;

		case svc_disconnect:
			Host_EndGame ("Server disconnected\n");
			break;

		case svc_print:
			/* A rewind re-parses up to a second of demo in one frame; its
			 * prints, centerprints and stuffed commands already happened
			 * once and would all land at once.  GitHub #76. */
			if (intro_playing || cls.demoseeking) {
				MSG_ReadString ();
				break;
			}
			str = MSG_ReadString ();
			/* SV_SendServerinfo sends a colored banner without a trailing
			 * newline immediately before svc_serverinfo. Leave the wire and
			 * all other game, chat and demo prints alone. */
			if (!strncmp (str, "\002\nVERSION ", 10) &&
			    msg_readcount < net_message.cursize &&
			    net_message.data[msg_readcount] == svc_serverinfo)
			{
				if (sv.active && svs.maxclients == 1 && !cls.demoplayback &&
				    NET_IsLocalConnection (cls.netcon))
					Con_Diagf (MAP, "Server: Hexen II %.2f (gamecode CRC %u)\n",
						   ENGINE_VERSION, pr_crc);
				else
					Con_Printf ("%s\n", str);
			}
			else
				Con_Printf ("%s", str);
			break;

		case svc_centerprint:
			str = MSG_ReadString ();
			if (cls.demoseeking)
				break;
			if (cl.stats[STAT_QUAKEHUD])
				CL_QuakeCenterPrint (str);
			else
				SCR_CenterPrint (str);
			break;

		case svc_stufftext:
			str = MSG_ReadString ();
			if (!cls.demoseeking)
				Cbuf_AddText (str);
			break;

		case svc_damage:
			V_ParseDamage ();
			break;

		case svc_serverinfo:
			CL_ParseServerInfo ();
			vid.recalc_refdef = true;	// leave intermission full screen
			GL_PostProcess_ResetWaterwarpPreview();	// clear waterwarp preview on level change
			break;

		case svc_setangle:
			for (i = 0; i < 3; i++)
				cl.viewangles[i] = H2_ReadAngle (cl_protocol);
			CL_LatchFixAngle ();
			break;

		case svc_setangle_interpolate:
			for (i = 0; i < 3; i++)
				compangles[0][i] = H2_ReadAngle (cl_protocol);
			for (i = 0; i < 3; i++)
			{
				compangles[1][i] = cl.viewangles[i];
				for (j = 0; j < 2; j++)
				{//standardize both old and new angles to +-180
					if (compangles[j][i] >= 360)
						compangles[j][i] -= 360*((int)(compangles[j][i]/360));
					else if (compangles[j][i] <= 360)
						compangles[j][i] += 360*(1+(int)(-compangles[j][i]/360));
					if (compangles[j][i] > 180)
						compangles[j][i] = -360 + compangles[j][i];
					else if (compangles[j][i] < -180)
						compangles[j][i] = 360 + compangles[j][i];
				}
				//get delta
				deltaangles[i] = compangles[0][i] - compangles[1][i];
				//cap delta to <=180,>=-180
				if (deltaangles[i] > 180)
					deltaangles[i] += -360;
				else if (deltaangles[i] < -180)
					deltaangles[i] += 360;
				//add the delta
				cl.viewangles[i]+=(deltaangles[i]/8);//8 step interpolation
				//cap newangles to +-180
				if (cl.viewangles[i] >= 360)
					cl.viewangles[i] -= 360*((int)(cl.viewangles[i]/360));
				else if (cl.viewangles[i] <= 360)
					cl.viewangles[i] += 360*(1+(int)(-cl.viewangles[i]/360));
				if (cl.viewangles[i] > 180)
					cl.viewangles[i] += -360;
				else if (cl.viewangles[i] < -180)
					cl.viewangles[i] += 360;
			}
			/* Latch here too: each message advances the 1/8 step, and
			 * holding the result between them keeps render-rate mouse
			 * input from fighting the interpolation.  uhexen2-g8lb */
			CL_LatchFixAngle ();
			break;

		case svc_setview:
			i = MSG_ReadShort ();
			/* Dereferenced every frame; clamp like the HW client. */
			if (i >= 0 && i < MAX_EDICTS)
				cl.viewentity = i;
			break;

		case svc_lightstyle:
			i = MSG_ReadByte ();
			if (i < 0 || i >= MAX_LIGHTSTYLES)
				Sys_Error ("svc_lightstyle > MAX_LIGHTSTYLES");
			q_strlcpy (cl_lightstyle[i].map, MSG_ReadString(), MAX_STYLESTRING);
			cl_lightstyle[i].length = strlen(cl_lightstyle[i].map);
			CL_SetLightstyleLevels (&cl_lightstyle[i]);
			break;

		case svc_sound:
			CL_ParseStartSoundPacket();
			break;

		case svc_sound_update_pos:
		case svc_sound_update_pos_large:
		  {	// FIXME: put a field on the entity that lists the channels
			// it should update when it moves- if a certain flag
			// is on the ent, this update_channels field could
			// be set automatically by each sound and stopSound
			// called for this ent?
			vec3_t	pos;
			int	channel, ent_num;

			if (cmd == svc_sound_update_pos_large)
			{
				ent_num = (unsigned short) MSG_ReadShort ();
				channel = MSG_ReadByte ();
			}
			else
			{
				channel = (unsigned short) MSG_ReadShort ();
				ent_num = channel >> 3;
				channel &= 7;
			}

			if (ent_num >= MAX_EDICTS)
				Host_Error ("svc_sound_update_pos: ent = %i", ent_num);

			for (i = 0; i < 3; i++)
				pos[i] = MSG_ReadCoord ();

			S_UpdateSoundPos (ent_num, channel, pos);
		  }	break;

		case svc_stopsound:
			i = (unsigned short) MSG_ReadShort();	/* see CL_ParseStartSoundPacket */
			S_StopSound(i>>3, i&7);
			break;

		case svc_stopsound_large:
			i = (unsigned short) MSG_ReadShort();
			S_StopSound(i, MSG_ReadByte() & 7);
			break;

		case svc_updatename:
			Sbar_Changed();
			i = MSG_ReadByte ();
			if (i < 0 || i >= cl.maxclients)
				Host_Error ("%s: svc_updatename > MAX_CLIENTS", __thisfunc__);
			q_strlcpy (cl.scores[i].name, MSG_ReadString(), MAX_SCOREBOARDNAME);
			break;

		case svc_updateclass:
			Sbar_Changed();
			i = MSG_ReadByte ();
			if (i < 0 || i >= cl.maxclients)
				Host_Error ("%s: svc_updateclass > MAX_CLIENTS", __thisfunc__);
			cl.scores[i].playerclass = (float)MSG_ReadByte();
			CL_NewTranslation(i); // update the color
			break;

		case svc_updatefrags:
			Sbar_Changed();
			i = MSG_ReadByte ();
			if (i < 0 || i >= cl.maxclients)
				Host_Error ("%s: svc_updatefrags > MAX_CLIENTS", __thisfunc__);
			cl.scores[i].frags = MSG_ReadShort ();
			break;

		case svc_update_kingofhill:
			sv_kingofhill = MSG_ReadShort() - 1;
			break;

		case svc_updatecolors:
			Sbar_Changed();
			i = MSG_ReadByte ();
			if (i < 0 || i >= cl.maxclients)
				Host_Error ("%s: svc_updatecolors > MAX_CLIENTS", __thisfunc__);
			cl.scores[i].colors = MSG_ReadByte ();
			CL_NewTranslation (i);
			break;

		case svc_particle:
			CL_ParseParticleEffect ();
			break;

		case svc_particle2:
			CL_ParseParticleEffect2 ();
			break;
		case svc_particle3:
			CL_ParseParticleEffect3 ();
			break;
		case svc_particle4:
			CL_ParseParticleEffect4 ();
			break;

		case svc_spawnbaseline:
			i = MSG_ReadShort ();
			// must use CL_EntityNum() to force cl.num_entities up
			CL_ParseBaseline (CL_EntityNum(i));
			break;
		case svc_spawnstatic:
			CL_ParseStatic ();
			/* A static spawned mid-demo links efrags and statics no
			 * keyframe can unlink, and replaying it would link them twice;
			 * rewind may not cross it, as it may not cross a level change.
			 * GitHub #76. */
			if (cls.demoplayback && cls.signon == SIGNONS)
				CL_DemoKeys_Clear ();
			break;

		case svc_raineffect:
			CL_ParseRainEffect();
			break;

		case svc_temp_entity:
			CL_ParseTEnt ();
			break;

		case svc_setpause:
			cl.paused = MSG_ReadByte ();
			if (cl.paused)
			{
				CDAudio_Pause ();
				BGM_Pause ();
				VID_HandlePause (true);
			}
			else
			{
				CDAudio_Resume ();
				BGM_Resume ();
				VID_HandlePause (false);
			}
			break;

		case svc_signonnum:
			i = MSG_ReadByte ();
			if (i <= cls.signon)
				Host_Error ("Received signon %i when at %i", i, cls.signon);
			cls.signon = i;
			CL_SignonReply ();
			break;

		case svc_killedmonster:
			cl.stats[STAT_MONSTERS]++;
			break;

		case svc_foundsecret:
			cl.stats[STAT_SECRETS]++;
			break;

		case svc_updatestat:
			i = MSG_ReadByte ();
			if (i < 0 || i >= MAX_CL_STATS)
				Sys_Error ("svc_updatestat: %i is invalid", i);
			{
				int	old = cl.stats[i];

				cl.stats[i] = MSG_ReadLong ();
				SbarQ_StatChanged (i, old, cl.stats[i]);
			}
			break;

		case svc_spawnstaticsound:
			CL_ParseStaticSound ();
			if (cls.demoplayback && cls.signon == SIGNONS)
				CL_DemoKeys_Clear ();	/* as svc_spawnstatic, #76 */
			break;

		case svc_cdtrack:
			cl.cdtrack = MSG_ReadByte ();
			cl.looptrack = MSG_ReadByte ();
			/* In the serverinfo nothing starts here: every server sends
			 * svc_midi_name right after this, and the music is chosen
			 * there with both names known, so either one can stand in for
			 * the other (BGM_PlayMapMusic).  Starting the CD track here
			 * used to be undone at once: svc_midi_name's BGM_Stop under CD
			 * ONLY closed the trackNN stream this had just opened.
			 *
			 * Mid-level, from progs that switch music for a fight, no
			 * svc_midi_name follows. Only numbered modes follow changes;
			 * don't interrupt a forced demo track. #819, #904. */
			if (cls.demoseeking || cl_music_from_serverinfo)
				break;
			if (!CL_ForcedMusicTrack () && (!q_strcasecmp(bgmtype.string, "cd") ||
							!q_strcasecmp(bgmtype.string, "mp3")))
				CL_PlayMapMusic ();
			break;

		case svc_midi_name:
			q_strlcpy (cl.midi_name, MSG_ReadString(), sizeof(cl.midi_name));
			cl_music_from_serverinfo = false;
			if (cls.demoseeking)
				break;	/* the music is state; restarting it is not (#76) */
			CL_PlayMapMusic ();
			break;

		case svc_toggle_statbar:
			break;

		case svc_intermission:
			/* Quake's player code sends Quake's message: no payload.
			 * On Hexen II's maps Hexen II's world sends its own. */
			if (cl.stats[STAT_QUAKEHUD] == QHUD_QUAKE)
			{
				SbarQ_Intermission ();
				break;
			}
			CL_SetupIntermission (MSG_ReadByte());
			vid.recalc_refdef = true;	// go to full screen
			break;

		/* Quake-only messages: Hexen II's own servers never send them, and
		 * the Raven client had them commented out below. */
		case svc_finale:
			/* and the engine's Shub-Niggurath in the Quake maps
			 * mode, where the HUD is Hexen II's (#1275) */
			if (cl.stats[STAT_QUAKEHUD] != QHUD_QUAKE)
			{
				if (FS_QuakeMode () != FS_QUAKE_MAPS)
					Host_Error ("CL_ParseServerMessage: svc_finale from Hexen II gamecode");
				SbarQ_FinaleQuakeMaps (MSG_ReadString ());
				break;
			}
			SbarQ_Finale (MSG_ReadString ());
			break;

		case svc_sellscreen:
			/* Quake opens its help screens; Hexenwail has no Quake ones to
			 * show, and Hexen II's would be the wrong game's. */
			if (cl.stats[STAT_QUAKEHUD] != QHUD_QUAKE)
				Host_Error ("CL_ParseServerMessage: svc_sellscreen from Hexen II gamecode");
			break;

		/*
		case svc_finale:
			cl.intermission = 2;
			cl.completed_time = cl.time;
			vid.recalc_refdef = true;	// go to full screen
			SCR_CenterPrint (MSG_ReadString ());
			break;

		case svc_cutscene:
			cl.intermission = 3;
			cl.completed_time = cl.time;
			vid.recalc_refdef = true;	// go to full screen
			SCR_CenterPrint (MSG_ReadString ());
			break;

		case svc_sellscreen:
			Cmd_ExecuteString ("help", src_command);
			break;
		*/

		case svc_set_view_flags:
			cl.viewent.drawflags |= MSG_ReadByte();
			break;

		case svc_clear_view_flags:
			cl.viewent.drawflags &= ~MSG_ReadByte();
			break;

		case svc_start_effect:
			CL_ParseEffect();
			break;
		case svc_end_effect:
			CL_EndEffect();
			break;

		case svc_plaque:
			CL_Plaque();
			break;

		case svc_particle_explosion:
			CL_ParticleExplosion();
			break;

		case svc_set_view_tint:
			i = MSG_ReadByte();
			cl.viewent.colorshade = i;
			break;

		case svc_reference:
		  {	short RemovePlace, OrigPlace, NewPlace, AddedIndex;

			packet_loss = false;
			cl.last_frame = cl.current_frame;
			cl.last_sequence = cl.current_sequence;
			cl.current_frame = MSG_ReadByte();
			cl.current_sequence = MSG_ReadByte();
			if (cl.need_build == 2)
			{
			//	Con_Printf("CL: NB2 CL(%d,%d) R(%d)\n",
			//		cl.current_sequence, cl.current_frame, cl.reference_frame);
				cl.frames[0].count = cl.frames[1].count = cl.frames[2].count = 0;
				cl.need_build = 1;
				cl.reference_frame = cl.current_frame;
			}
			else if (cl.last_sequence != cl.current_sequence)
			{
			//	Con_Printf("CL: Sequence CL(%d,%d) R(%d)\n",
			//		cl.current_sequence, cl.current_frame, cl.reference_frame);
				if (cl.reference_frame >= 1 && cl.reference_frame <= MAX_FRAMES)
				{
					/* The merge is bounded by frames[2]'s capacity,
					 * not by num_entities (up to 32000): a hostile
					 * server or demo can fill frames[0] and frames[1]
					 * with 16384 disjoint states each.  Past capacity
					 * the rest are dropped, as CL_ParseUpdate drops
					 * them into its dummy.  And OrigPlace/NewPlace
					 * reach their counts, so the advance below reads
					 * states[] only under them. */
					RemovePlace = OrigPlace = NewPlace = AddedIndex = 0;
					for (i = 0; i < cl.num_entities; i++)
					{
						if (AddedIndex >= MAX_CLIENT_STATES*2)
							break;
						if (RemovePlace >= cl.NumToRemove ||
						    cl.RemoveList[RemovePlace] != i)
						{
							if (NewPlace < cl.frames[1].count &&
							    cl.frames[1].states[NewPlace].index == i)
							{
								cl.frames[2].states[AddedIndex] =
									cl.frames[1].states[NewPlace];
								AddedIndex++;
								cl.frames[2].count++;
							}
							else if (OrigPlace < cl.frames[0].count &&
								 cl.frames[0].states[OrigPlace].index == i)
							{
								cl.frames[2].states[AddedIndex] =
									cl.frames[0].states[OrigPlace];
								AddedIndex++;
								cl.frames[2].count++;
							}
						}
						else	RemovePlace++;

						if (OrigPlace < cl.frames[0].count &&
						    cl.frames[0].states[OrigPlace].index == i)
							OrigPlace++;
						if (NewPlace < cl.frames[1].count &&
						    cl.frames[1].states[NewPlace].index == i)
							NewPlace++;
					}
					cl.frames[0] = cl.frames[2];
				}
				cl.frames[1].count = cl.frames[2].count = 0;
				cl.need_build = 1;
				cl.reference_frame = cl.current_frame;
			}
			else
			{
			//	Con_Printf("CL: Normal CL(%d,%d) R(%d)\n",
			//		cl.current_sequence, cl.current_frame,cl.reference_frame);
				cl.need_build = 0;
			}

			for (i = 1, ent = cl_entities+1; i < cl.num_entities; i++, ent++)
				ent->baseline.flags &= ~BE_ON;
			for (i = 0; i < cl.frames[0].count; i++)
			{
				ent = CL_EntityNum (cl.frames[0].states[i].index);
				model = cl.model_precache[cl.frames[0].states[i].modelindex];
				/* Now that a held entity's lerp survives, it must not
				 * carry pose indices from another model into this one. */
				if (ent->model != model)
					ent->lerpflags |= LERP_RESETANIM;
				ent->model = model;
				ent->baseline.flags |= BE_ON;
			}
		  }	break;

		case svc_clear_edicts:
			j = MSG_ReadByte();
			if (cl.need_build)
				cl.NumToRemove = j;
			for (i = 0; i < j; i++)
			{
				k = MSG_ReadShort();
				if (cl.need_build)
					cl.RemoveList[i] = k;
				if (k < 0 || k >= MAX_EDICTS)
					Host_Error("%s: Entity %d exceeds MAX_EDICTS (%d)", __thisfunc__, k, MAX_EDICTS);
				ent = CL_EntityNum (k);
				ent->baseline.flags &= ~BE_ON;
				/* Removed on the wire: whatever comes back is new, even
				 * if it is re-sent before a relink gets to drop it. */
				ent->forcelink = true;
				CL_Muzzle_Removed (k);
			}
			break;

		case svc_update_inv:
			sc1 = sc2 = 0;

			test = MSG_ReadByte();
			if (test & 1)
				sc1 |= ((int)MSG_ReadByte());
			if (test & 2)
				sc1 |= ((int)MSG_ReadByte())<<8;
			if (test & 4)
				sc1 |= ((int)MSG_ReadByte())<<16;
			if (test & 8)
				sc1 |= ((int)MSG_ReadByte())<<24;
			if (test & 16)
				sc2 |= ((int)MSG_ReadByte());
			if (test & 32)
				sc2 |= ((int)MSG_ReadByte())<<8;
			if (test & 64)
				sc2 |= ((int)MSG_ReadByte())<<16;
			if (test & 128)
				sc2 |= ((int)MSG_ReadByte())<<24;

			if (sc1 & SC1_HEALTH)
				cl.v.health = MSG_ReadShort();
			if (sc1 & SC1_LEVEL)
				cl.v.level = MSG_ReadByte();
			if (sc1 & SC1_INTELLIGENCE)
				cl.v.intelligence = MSG_ReadByte();
			if (sc1 & SC1_WISDOM)
				cl.v.wisdom = MSG_ReadByte();
			if (sc1 & SC1_STRENGTH)
				cl.v.strength = MSG_ReadByte();
			if (sc1 & SC1_DEXTERITY)
				cl.v.dexterity = MSG_ReadByte();
			if (sc1 & SC1_WEAPON)
				cl.v.weapon = MSG_ReadByte();
			if (sc1 & SC1_BLUEMANA)
				cl.v.bluemana = MSG_ReadByte();
			if (sc1 & SC1_GREENMANA)
				cl.v.greenmana = MSG_ReadByte();
			if (sc1 & SC1_EXPERIENCE)
				cl.v.experience = MSG_ReadLong();
			if (sc1 & SC1_CNT_TORCH)
				cl.v.cnt_torch = MSG_ReadByte(), INV_UpdateExItem(cl.ex_inventory, 1, (int)cl.v.cnt_torch, false);
			if (sc1 & SC1_CNT_H_BOOST)
				cl.v.cnt_h_boost = MSG_ReadByte(), INV_UpdateExItem(cl.ex_inventory, 2, (int)cl.v.cnt_h_boost, false);
			if (sc1 & SC1_CNT_SH_BOOST)
				cl.v.cnt_sh_boost = MSG_ReadByte(), INV_UpdateExItem(cl.ex_inventory, 3, (int)cl.v.cnt_sh_boost, false);
			if (sc1 & SC1_CNT_MANA_BOOST)
				cl.v.cnt_mana_boost = MSG_ReadByte(), INV_UpdateExItem(cl.ex_inventory, 4, (int)cl.v.cnt_mana_boost, false);
			if (sc1 & SC1_CNT_TELEPORT)
				cl.v.cnt_teleport = MSG_ReadByte(), INV_UpdateExItem(cl.ex_inventory, 5, (int)cl.v.cnt_teleport, false);
			if (sc1 & SC1_CNT_TOME)
				cl.v.cnt_tome = MSG_ReadByte(), INV_UpdateExItem(cl.ex_inventory, 6, (int)cl.v.cnt_tome, false);
			if (sc1 & SC1_CNT_SUMMON)
				cl.v.cnt_summon = MSG_ReadByte(), INV_UpdateExItem(cl.ex_inventory, 7, (int)cl.v.cnt_summon, false);
			if (sc1 & SC1_CNT_INVISIBILITY)
				cl.v.cnt_invisibility = MSG_ReadByte(), INV_UpdateExItem(cl.ex_inventory, 8, (int)cl.v.cnt_invisibility, false);
			if (sc1 & SC1_CNT_GLYPH)
				cl.v.cnt_glyph = MSG_ReadByte(), INV_UpdateExItem(cl.ex_inventory, 9, (int)cl.v.cnt_glyph, false);
			if (sc1 & SC1_CNT_HASTE)
				cl.v.cnt_haste = MSG_ReadByte(), INV_UpdateExItem(cl.ex_inventory, 10, (int)cl.v.cnt_haste, false);
			if (sc1 & SC1_CNT_BLAST)
				cl.v.cnt_blast = MSG_ReadByte(), INV_UpdateExItem(cl.ex_inventory, 11, (int)cl.v.cnt_blast, false);
			if (sc1 & SC1_CNT_POLYMORPH)
				cl.v.cnt_polymorph = MSG_ReadByte(), INV_UpdateExItem(cl.ex_inventory, 12, (int)cl.v.cnt_polymorph, false);
			if (sc1 & SC1_CNT_FLIGHT)
				cl.v.cnt_flight = MSG_ReadByte(), INV_UpdateExItem(cl.ex_inventory, 13, (int)cl.v.cnt_flight, false);
			if (sc1 & SC1_CNT_CUBEOFFORCE)
				cl.v.cnt_cubeofforce = MSG_ReadByte(), INV_UpdateExItem(cl.ex_inventory, 14, (int)cl.v.cnt_cubeofforce, false);
			if (sc1 & SC1_CNT_INVINCIBILITY)
				cl.v.cnt_invincibility = MSG_ReadByte(), INV_UpdateExItem(cl.ex_inventory, 15, (int)cl.v.cnt_invincibility, false);
			if (sc1 & SC1_ARTIFACT_ACTIVE)
				cl.v.artifact_active = MSG_ReadFloat();
			if (sc1 & SC1_ARTIFACT_LOW)
				cl.v.artifact_low = MSG_ReadFloat();
			if (sc1 & SC1_MOVETYPE)
				cl.v.movetype = MSG_ReadByte();
			if (sc1 & SC1_CAMERAMODE)
				cl.v.cameramode = MSG_ReadByte();
			if (sc1 & SC1_HASTED)
				cl.v.hasted = MSG_ReadFloat();
			if (sc1 & SC1_INVENTORY)
				cl.v.inventory = MSG_ReadByte();
			if (sc1 & SC1_RINGS_ACTIVE)
				cl.v.rings_active = MSG_ReadFloat();

			if (sc2 & SC2_RINGS_LOW)
				cl.v.rings_low = MSG_ReadFloat();
			if (sc2 & SC2_AMULET)
				cl.v.armor_amulet = MSG_ReadByte();
			if (sc2 & SC2_BRACER)
				cl.v.armor_bracer = MSG_ReadByte();
			if (sc2 & SC2_BREASTPLATE)
				cl.v.armor_breastplate = MSG_ReadByte();
			if (sc2 & SC2_HELMET)
				cl.v.armor_helmet = MSG_ReadByte();
			if (sc2 & SC2_FLIGHT_T)
				cl.v.ring_flight = MSG_ReadByte();
			if (sc2 & SC2_WATER_T)
				cl.v.ring_water = MSG_ReadByte();
			if (sc2 & SC2_TURNING_T)
				cl.v.ring_turning = MSG_ReadByte();
			if (sc2 & SC2_REGEN_T)
				cl.v.ring_regeneration = MSG_ReadByte();
			if (sc2 & SC2_HASTE_T)
				cl.v.haste_time = MSG_ReadFloat();
			if (sc2 & SC2_TOME_T)
				cl.v.tome_time = MSG_ReadFloat();
			if (sc2 & SC2_PUZZLE1)
				q_snprintf(cl.puzzle_pieces[0], sizeof(cl.puzzle_pieces[0]), "%.9s", MSG_ReadString());
			if (sc2 & SC2_PUZZLE2)
				q_snprintf(cl.puzzle_pieces[1], sizeof(cl.puzzle_pieces[0]), "%.9s", MSG_ReadString());
			if (sc2 & SC2_PUZZLE3)
				q_snprintf(cl.puzzle_pieces[2], sizeof(cl.puzzle_pieces[0]), "%.9s", MSG_ReadString());
			if (sc2 & SC2_PUZZLE4)
				q_snprintf(cl.puzzle_pieces[3], sizeof(cl.puzzle_pieces[0]), "%.9s", MSG_ReadString());
			if (sc2 & SC2_PUZZLE5)
				q_snprintf(cl.puzzle_pieces[4], sizeof(cl.puzzle_pieces[0]), "%.9s", MSG_ReadString());
			if (sc2 & SC2_PUZZLE6)
				q_snprintf(cl.puzzle_pieces[5], sizeof(cl.puzzle_pieces[0]), "%.9s", MSG_ReadString());
			if (sc2 & SC2_PUZZLE7)
				q_snprintf(cl.puzzle_pieces[6], sizeof(cl.puzzle_pieces[0]), "%.9s", MSG_ReadString());
			if (sc2 & SC2_PUZZLE8)
				q_snprintf(cl.puzzle_pieces[7], sizeof(cl.puzzle_pieces[0]), "%.9s", MSG_ReadString());
			if (sc2 & SC2_MAXHEALTH)
				cl.v.max_health = MSG_ReadShort();
			if (sc2 & SC2_MAXMANA)
				cl.v.max_mana = MSG_ReadByte();
			if (sc2 & SC2_FLAGS)
				cl.v.flags = MSG_ReadFloat();

			/* SC2_OBJ, SC2_OBJ2: mission pack objectives
			 * With protocol 18 (PROTOCOL_RAVEN_111), these
			 * bits get set somehow (?!): let's avoid them. */
			if (cl_protocol > PROTOCOL_RAVEN_111)
			{
				if (sc2 & SC2_OBJ)
					cl.info_mask = MSG_ReadLong();
				if (sc2 & SC2_OBJ2)
					cl.info_mask2 = MSG_ReadLong();
			}

			// extended inventory
			if (cl_update_inv_ex)
			{
				ex_inventory_page_t *page = cl.ex_inventory;
				qboolean bContinue = true;

				// Read all test bytes the server sends, even if we don't have pages
				// to store them. Must consume all bytes to stay synchronized.
				while (bContinue)
				{
					sc3 = 0;
					test = MSG_ReadByte();
					if (test & 1)
						sc3 |= ((int)MSG_ReadByte());
					if (test & 2)
						sc3 |= ((int)MSG_ReadByte()) << 8;
					if (test & 4)
						sc3 |= ((int)MSG_ReadByte()) << 16;
					if (test & 8)
						sc3 |= ((int)MSG_ReadByte()) << 24;
					/* Past the end MSG_ReadByte gives -1, which has the
					 * continue bit: stop, and let the caller's msg_badread
					 * check raise "Bad server message". */
					if (msg_badread)
						break;
					if (test & 16)
						bContinue = true;
					else
						bContinue = false;

					// Read inventory item bytes
					if (sc3)
					{
						for (i = 0; i < MAX_INVENTORY_EX; i++)
						{
							if (sc3 & (1 << i))
							{
								int item_cnt = MSG_ReadByte();
								if (item_cnt & 128)
								{
									int item_id = MSG_ReadByte();
									if (page)
									{
										page->item_id[i] = item_id;
										page->item_cnt[i] = item_cnt & 127;
									}
								}
								else if (page)
								{
									page->item_cnt[i] = item_cnt;
								}
							}
						}
					}

					if (page && bContinue)
					{
						if (page->next == NULL)
						{
							// Find first empty inventory page AFTER the current page
							// to avoid creating a self-loop
							int current_idx = page - cl.ex_inventory;
							for (j = current_idx + 1; ((j < MAX_INVENTORY_EX_PAGES) && (cl.ex_inventory[j].id != 0)); j++);
							if (j < MAX_INVENTORY_EX_PAGES)
								page->next = &cl.ex_inventory[j];
						}
					}

					if (page && page->id == 0)
						page->id = ++cl.next_page_id;

					if (page)
						page = page->next;
				}
			}

			if ((sc1 & SC1_STAT_BAR) || (sc2 & SC2_STAT_BAR))
				Sbar_Changed();

			if ((sc1 & SC1_INV) || (sc2 & SC2_INV) || (sc3))
				SB_InvChanged();
			break;

		case svc_mod_name:
			q_strlcpy (cl.mod_name, MSG_ReadString(), sizeof(cl.mod_name));
			if (cl.mod_name[0])
				Con_DPrintf ("Server gamedir: %s\n", cl.mod_name);
			break;

		case svc_skybox:
			/* Arrives during signon, AFTER CL_ParseServerInfo has run
			 * R_NewMap -> Sky_NewMap and loaded the sky from worldspawn.
			 * An empty string means the server has nothing to declare,
			 * NOT "clear the sky" -- applying it would wipe a correctly
			 * loaded skybox, and on hub revisit it would also stomp the
			 * per-map recall that uhexen2-7gl5 added.  Ignore it.
			 * A non-empty name that matches is a no-op inside
			 * Sky_LoadSkyBox, which is the listen-server case. */
			str = MSG_ReadString();
			if (str[0])
				Sky_LoadSkyBox (str);
			break;

		case svc_fog:
			Fog_ParseServerMessage();
			break;
		}
	}
}

