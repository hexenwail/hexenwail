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

/* Only layout facts and infallible field accessors below this point may
 * run under Rust. No console, arena, renderer or network entry on that
 * stack: the parser returns to CL_ParseServerMessage for every such call. */
#ifdef GLQUAKE
#define PARSE_GL 1
#else
#define PARSE_GL 0
#endif

_Static_assert(sizeof(entity_state2_t) == 40 && offsetof(entity_state2_t, origin) == 4 &&
	       offsetof(entity_state3_t, origin) == 4 && sizeof(entity_state3_t) == 40 &&
	       offsetof(entity_state2_t, alpha) == 37 && offsetof(entity_state3_t, alpha) == 37 &&
	       sizeof(qboolean) == 4 && sizeof(ex_item_t) == 68 &&
	       offsetof(ex_inventory_page_t, next) == 528,
	       "H2 protocol records");
_Static_assert(MAX_EDICTS == 32000 && MAX_STATIC_ENTITIES == 2048 && MAX_MODELS == 2048 &&
	       MAX_SOUNDS == 1024 && MAX_CLIENT_STATES == 8192 && MAX_FRAMES == 5 &&
	       MAX_LIGHTSTYLES == 256 && MAX_CLIENTS == 16 && MAX_CL_STATS == 32 &&
	       MAX_QPATH == 64 && MAX_ITEMS_EX == 256 && MAX_INVENTORY_EX_PAGES == 8 &&
	       MAX_INVENTORY_EX == 32 && sizeof(cl.levelname) == 40 &&
	       sizeof(cl.midi_name) == 128 && sizeof(cl.mod_name) == 128 &&
	       sizeof(cl.puzzle_pieces[0]) == 10, "H2 parser limits");

const struct {
	const qboolean *js;
	const int *shownet, *lerpmove;
	const qboolean *playback, *seeking;
	int *signon;
	const qboolean *active;
	const int *precache;
	int gl;
	int *stats;
	vec3_t *viewangles, *velocity, *punch;
	double *punchtime, *time, *mtime;
	float *viewheight, *crouch, *pitch, *roll;
	qboolean *ground, *water, *paused;
	int *viewentity, *drawflags;
	byte *tint;
	int *track, *looptrack;
	char *midi, *mod_name, *level;
	int *maxclients, *gametype, *num_entities, *num_statics;
	qmodel_t **models, **world;
	ex_item_t **items;
	int *num_items;
	ex_inventory_page_t *pages;
	int *next_page;
	char (*puzzles)[10];
	unsigned *objectives, *objectives2;
	int *camera;
	float *vars[46];
	byte *current_frame, *last_frame, *reference, *sequence, *last_sequence, *build;
	client_frames2_t *frames;
	short *removals, *num_remove;
	entity_t *entities, *statics;
	size_t stride, offsets[23];
} H2_ParseFields = {
	&svs.js_protocol19, &cl_shownet.integer, &r_lerpmove.integer, &cls.demoplayback,
	&cls.demoseeking, &cls.signon, &sv.active, &precache.integer, PARSE_GL,
	cl.stats, &cl.viewangles, cl.mvelocity, &cl.punchangle, &cl.punchtime, &cl.time, cl.mtime,
	&cl.viewheight, &cl.crouch, &cl.idealpitch, &cl.idealroll,
	&cl.onground, &cl.inwater, &cl.paused, &cl.viewentity, &cl.viewent.drawflags,
	&cl.viewent.colorshade, &cl.cdtrack, &cl.looptrack, cl.midi_name, cl.mod_name, cl.levelname,
	&cl.maxclients, &cl.gametype, &cl.num_entities, &cl.num_statics,
	cl.model_precache, &cl.worldmodel, &cl.ex_items, &cl.num_ex_items,
	cl.ex_inventory, &cl.next_page_id, cl.puzzle_pieces, &cl.info_mask, &cl.info_mask2,
	&cl.v.cameramode, {
		&cl.v.health, &cl.v.level, &cl.v.intelligence, &cl.v.wisdom,
		&cl.v.strength, &cl.v.dexterity, &cl.v.weapon, &cl.v.bluemana,
		&cl.v.greenmana, &cl.v.experience, &cl.v.cnt_torch, &cl.v.cnt_h_boost,
		&cl.v.cnt_sh_boost, &cl.v.cnt_mana_boost, &cl.v.cnt_teleport, &cl.v.cnt_tome,
		&cl.v.cnt_summon, &cl.v.cnt_invisibility, &cl.v.cnt_glyph, &cl.v.cnt_haste,
		&cl.v.cnt_blast, &cl.v.cnt_polymorph, &cl.v.cnt_flight, &cl.v.cnt_cubeofforce,
		&cl.v.cnt_invincibility, &cl.v.artifact_active, &cl.v.artifact_low, &cl.v.movetype,
		NULL, &cl.v.hasted, &cl.v.inventory, &cl.v.rings_active,
		&cl.v.rings_low, &cl.v.armor_amulet, &cl.v.armor_bracer, &cl.v.armor_breastplate,
		&cl.v.armor_helmet, &cl.v.ring_flight, &cl.v.ring_water, &cl.v.ring_turning,
		&cl.v.ring_regeneration, &cl.v.haste_time, &cl.v.tome_time, &cl.v.max_health,
		&cl.v.max_mana, &cl.v.flags,
	},
	&cl.current_frame, &cl.last_frame, &cl.reference_frame,
	&cl.current_sequence, &cl.last_sequence, &cl.need_build,
	cl.frames, cl.RemoveList, &cl.NumToRemove,
	cl_entities, cl_static_entities, sizeof(entity_t), {
	offsetof(entity_t, baseline), offsetof(entity_t, forcelink), offsetof(entity_t, msgtime),
	offsetof(entity_t, msg_origins), offsetof(entity_t, msg_angles), offsetof(entity_t, origin),
	offsetof(entity_t, angles), offsetof(entity_t, model), offsetof(entity_t, frame),
	offsetof(entity_t, syncbase), offsetof(entity_t, colormap), offsetof(entity_t, sourcecolormap),
	offsetof(entity_t, colorshade), offsetof(entity_t, effects), offsetof(entity_t, skinnum),
	offsetof(entity_t, scale), offsetof(entity_t, drawflags), offsetof(entity_t, abslight),
	offsetof(entity_t, alpha), offsetof(entity_t, movelerptime), offsetof(entity_t, movethinktime),
	offsetof(entity_t, lerpflags), offsetof(entity_t, lerpfinish),
	}
};

byte *H2_ParseColors (int slot)
{
	if (slot < 0) return globalcolormap;
	return slot ? cl.scores[slot - 1].translations : vid.colormap;
}

void H2_ParseSetScore (int slot, int field, int value, const char *name)
{
	scoreboard_t *score = &cl.scores[slot];
	switch (field)
	{
	case 0: q_strlcpy (score->name, name, sizeof(score->name)); break;
	case 1: score->frags = value; break;
	case 2: score->playerclass = (float)value; break;
	case 3: score->colors = value; break;
	}
}

const char *H2_ParseModelName (int index) { return cl.model_precache[index]->name; }
int H2_ParseQuakeModel (const qmodel_t *model) { return !model->path_id; }
float H2_ParseSync (const qmodel_t *model)
{
	return model->synctype == ST_RAND ? rand() * (1.0 / RAND_MAX) : 0;
}
void H2_ParseGlow (int index, int flags, const float *rgba)
{
	qmodel_t *model = cl.model_precache[index];
	model->ex_flags = flags;
	model->glow_settings[COLOR_R] = rgba[0];
	model->glow_settings[COLOR_G] = rgba[1];
	model->glow_settings[COLOR_B] = rgba[2];
	model->glow_settings[COLOR_A] = rgba[3];
}
float H2_ParseInterval (double *last, float window, double time)
{
	return CL_StepThinkInterval (last, window, time);
}
int H2_ParseNumberedMusic (void)
{
	return !CL_ForcedMusicTrack () && (!q_strcasecmp (bgmtype.string, "cd") ||
					 !q_strcasecmp (bgmtype.string, "mp3"));
}

/* Match Action and Packet in cl_parse_h2.rs. The arrays for precache names
 * and the map/demo flags live in Rust and outlast a single invocation. */
typedef enum {
	HP_Done, HP_PacketStart, HP_Show, HP_End, HP_BadRead,
	HP_Unknown, HP_Disconnect, HP_Protocol, HP_BadVersion, HP_Signon,
	HP_BadSignon, HP_BadStat, HP_Stat, HP_BadStyle, HP_Style,
	HP_Pause, HP_Print, HP_Banner, HP_Center, HP_Stuff,
	HP_Latch, HP_ScoreStart, HP_BadSlot, HP_Translate, HP_Music,
	HP_Intermission, HP_QuakeIntermission, HP_Finale, HP_MapsFinale, HP_BadFinale,
	HP_BadSell, HP_Damage, HP_Temp, HP_StartEffect, HP_EndEffect,
	HP_Fog, HP_Sky, HP_ModName, HP_Plaque, HP_Sound,
	HP_BadSoundEntity, HP_BadSoundIndex, HP_StaticSound, HP_BadStaticSound, HP_UpdateSound,
	HP_BadUpdateEntity, HP_StopSound, HP_Particle, HP_Particle2, HP_Particle3,
	HP_Particle4, HP_Explosion, HP_Rain, HP_Static, HP_FullStatics,
	HP_DemoBarrier, HP_BadBaseline, HP_BadEntity, HP_BadModel, HP_Truncated,
	HP_Unsupported, HP_Skin, HP_NewEntity, HP_Removed, HP_BadRemoval,
	HP_InventoryCount, HP_InventoryChanged, HP_BeginInfo, HP_WrongProtocol, HP_BadClients,
	HP_Scores, HP_Title, HP_TouchModel, HP_WorldName, HP_TouchSound,
	HP_TooMany, HP_Report, HP_FileBase, HP_NoWorld, HP_SkipDemo,
	HP_LoadWorld, HP_ModelStatus, HP_LoadModel, HP_FindModel, HP_MissingModel,
	HP_PlayerModels, HP_AllocateItems, HP_ItemIcons, HP_BeginSounds, HP_LoadSound,
	HP_Progress, HP_EndSounds, HP_BuildWorld, HP_FinishInfo, HP_SaveMessage,
	HP_PollMessage, HP_InvalidMessage, HP_ReliableMessage, HP_NotNop, HP_RestoreMessage,
	HP_SendNop,
} parse_action_t;
typedef struct {
	int resume, cmd, pos, prev, prev_pos, entities, bytes;
	int bits, num, oldframe, force, removed;
	qmodel_t *oldmodel;
	entity_state2_t *state;
	float values[9];
	int sc1, sc2, sc3, bit, models, sounds, index, loading_sounds;
	int x, y, z, w;
	vec3_t origin, a, b;
	const char *s;
	double clock;
} parse_packet_t;
extern parse_action_t H2_ParseNext (parse_packet_t *packet);

void CL_ParseServerMessage (void)
{
	parse_packet_t p = {0};
	static byte saved_data[NET_MAXMESSAGE];
	sizebuf_t saved = {0};
	int i;

	for (;;)
	{
		switch (H2_ParseNext (&p))
		{
		case HP_Done: /* internal continuation */
			return;
		case HP_PacketStart:
			if (cl_shownet.integer == 1)
				Con_Printf ("Time: %2.2f Pck: %i ", p.clock, net_message.cursize);
			else if (cl_shownet.integer == 2)
				Con_Printf ("------------------\n");
			break;
		case HP_Show:
			if (p.cmd & 128) SHOWNET("fast update");
			else if (p.cmd < (int)NUM_SVC_STRINGS) SHOWNET(svc_strings[p.cmd]);
			break;
		case HP_End:
			if (cl_shownet.integer == 1) Con_Printf ("Ent: %i (%i bytes)", p.entities, p.bytes);
			SHOWNET("END OF MESSAGE");
			return;
		case HP_BadRead:
			Host_Error ("%s: Bad server message%s", __thisfunc__, CL_Protocol19Hint ());
		case HP_Unknown:
			Con_Printf ("Illegible server message: %d (0x%02x) at offset %d\n", p.cmd, p.cmd, p.pos);
			if (p.prev >= 0)
				Con_Printf ("  previous message: %s (%d) at offset %d, %d bytes\n",
					p.prev < (int)NUM_SVC_STRINGS ? svc_strings[p.prev] : "<unnamed>",
					p.prev, p.prev_pos, p.pos - p.prev_pos);
			else if (p.prev == -2)
				Con_Printf ("  previous message: entity fast update at offset %d\n", p.prev_pos);
			CL_DumpMessageContext (p.pos);
			Host_Error ("%s: Illegible server message %d%s", __thisfunc__, p.cmd, CL_Protocol19Hint ());
		case HP_Disconnect: Host_EndGame ("Server disconnected\n"); break;
		case HP_Protocol:
			Con_Diagf (MAP, "Server protocol: %i%s\n", cl_protocol,
				H2_JSProtocol19 (cl_protocol) ? " (jsHexen2)" : "");
			break;
		case HP_BadVersion:
			Host_Error ("%s: Server is protocol %i instead of %i, %i, %i or %i", __thisfunc__,
				cl_protocol, PROTOCOL_RAVEN_112, PROTOCOL_UQE_113, PROTOCOL_UH2_114, PROTOCOL_HEXENWAIL_1);
		case HP_Signon: CL_SignonReply (); break;
		case HP_BadSignon: Host_Error ("Received signon %i when at %i", p.x, cls.signon);
		case HP_BadStat: Sys_Error ("svc_updatestat: %i is invalid", p.x);
		case HP_Stat: SbarQ_StatChanged (p.x, p.y, cl.stats[p.x]); break;
		case HP_BadStyle: Sys_Error ("svc_lightstyle > MAX_LIGHTSTYLES");
		case HP_Style:
			q_strlcpy (cl_lightstyle[p.x].map, p.s, MAX_STYLESTRING);
			cl_lightstyle[p.x].length = strlen(cl_lightstyle[p.x].map);
			CL_SetLightstyleLevels (&cl_lightstyle[p.x]);
			break;
		case HP_Pause:
			if (cl.paused) { CDAudio_Pause (); BGM_Pause (); VID_HandlePause (true); }
			else { CDAudio_Resume (); BGM_Resume (); VID_HandlePause (false); }
			break;
		case HP_Print: Con_Printf ("%s", p.s); break;
		case HP_Banner:
			if (sv.active && svs.maxclients == 1 && !cls.demoplayback && NET_IsLocalConnection (cls.netcon))
				Con_Diagf (MAP, "Server: Hexen II %.2f (gamecode CRC %u)\n", ENGINE_VERSION, pr_crc);
			else Con_Printf ("%s\n", p.s);
			break;
		case HP_Center: SCR_CenterPrint (p.s); break;
		case HP_Stuff: Cbuf_AddText (p.s); break;
		case HP_Latch: CL_LatchFixAngle (); break;
		case HP_ScoreStart: Sbar_Changed (); break;
		case HP_BadSlot: Host_Error ("%s: %s > MAX_CLIENTS", __thisfunc__, svc_strings[p.cmd]);
		case HP_Translate: CL_NewTranslation (p.x); break;
		case HP_Music: CL_PlayMapMusic (); break;
		case HP_Intermission: CL_SetupIntermission (p.x); vid.recalc_refdef = true; break;
		case HP_QuakeIntermission: SbarQ_Intermission (); break;
		case HP_Finale: SbarQ_Finale (p.s); break;
		case HP_MapsFinale: SbarQ_FinaleQuakeMaps (p.s); break;
		case HP_BadFinale: Host_Error ("CL_ParseServerMessage: svc_finale from Hexen II gamecode");
		case HP_BadSell: Host_Error ("CL_ParseServerMessage: svc_sellscreen from Hexen II gamecode");
		case HP_Damage: V_ParseDamage (); break;
		case HP_Temp: CL_ParseTEnt (); break;
		case HP_StartEffect: CL_ParseEffect (); break;
		case HP_EndEffect: CL_EndEffect (); break;
		case HP_Fog: Fog_ParseServerMessage (); break;
		case HP_Sky: Sky_LoadSkyBox (p.s); break;
		case HP_ModName: Con_DPrintf ("Server gamedir: %s\n", cl.mod_name); break;
		case HP_Plaque: SCR_SetPlaqueMessage (p.x >= 0 ? Host_GetString (p.x) : ""); break;
		case HP_Sound: S_StartSound (p.x, p.y, cl.sound_precache[p.z], p.origin, p.a[0], p.a[1]); break;
		case HP_BadSoundEntity: Host_Error ("CL_ParseStartSoundPacket: ent = %i", p.x);
		case HP_BadSoundIndex: Con_DPrintf ("CL_ParseStartSoundPacket: sound_num %i out of range\n", p.z); break;
		case HP_StaticSound: S_StaticSound (cl.sound_precache[p.z], p.origin, p.x, p.y); break;
		case HP_BadStaticSound: Con_DPrintf ("CL_ParseStaticSound: sound_num %i out of range\n", p.z); break;
		case HP_UpdateSound: S_UpdateSoundPos (p.x, p.y, p.origin); break;
		case HP_BadUpdateEntity: Host_Error ("svc_sound_update_pos: ent = %i", p.x);
		case HP_StopSound: S_StopSound (p.x, p.y); break;
		case HP_Particle: R_RunParticleEffect (p.origin, p.a, p.x, p.y); break;
		case HP_Particle2: R_RunParticleEffect2 (p.origin, p.a, p.b, p.x, (ptype_t)p.z, p.y); break;
		case HP_Particle3: R_RunParticleEffect3 (p.origin, p.a, p.x, (ptype_t)p.z, p.y); break;
		case HP_Particle4: R_RunParticleEffect4 (p.origin, p.a[0], p.x, (ptype_t)p.z, p.y); break;
		case HP_Explosion: R_ColoredParticleExplosion (p.origin, p.x, p.y, p.z); break;
		case HP_Rain: R_RainEffect (p.origin, p.a, p.x, p.y, 0, p.z, p.w); break;
		case HP_Static: R_AddEfrags (&cl_static_entities[p.x]); break;
		case HP_FullStatics: Con_Printf ("Too many static entities\n"); break;
		case HP_DemoBarrier: CL_DemoKeys_Clear (); break;
		case HP_BadBaseline: Host_Error ("CL_ParseBaseline: bad modelindex %i%s", p.y, CL_Protocol19Hint ());
		case HP_BadEntity: Host_Error ("CL_EntityNum: %i is an invalid number%s", p.num, CL_Protocol19Hint ());
		case HP_BadModel: Host_Error ("CL_ParseUpdate: bad modnum%s", CL_Protocol19Hint ());
		case HP_Truncated: Host_Error ("Truncated entity update%s", CL_Protocol19Hint ());
		case HP_Unsupported: Host_Error ("Unsupported entity update bit 20 on protocol %i%s", cl_protocol, CL_Protocol19Hint ());
		case HP_Skin:
#ifdef GLQUAKE
			R_TranslatePlayerSkin (p.num - 1);
#endif
			break;
		case HP_NewEntity: CL_Muzzle_NewEntity (p.num); break;
		case HP_Removed: CL_Muzzle_Removed (p.num); break;
		case HP_BadRemoval: Host_Error ("%s: Entity %d exceeds MAX_EDICTS (%d)", __thisfunc__, p.num, MAX_EDICTS);
		case HP_InventoryCount: INV_UpdateExItem (cl.ex_inventory, p.x, p.y, false); break;
		case HP_InventoryChanged:
			if (p.x) Sbar_Changed ();
			if (p.y) SB_InvChanged ();
			break;
		case HP_BeginInfo:
			if (!sv.active) Con_ResetReport (CON_REPORT_MAP);
			Con_Tracef ("Server info: %d bytes, offset %d\n", net_message.cursize, msg_readcount);
			if (cls.demoplayback) SCR_BeginLoadingPlaque ();
			CL_ClearState ();
			break;
		case HP_WrongProtocol:
			Con_Printf ("Server returned version %i, not %i, %i, %i or %i\n", cl_protocol,
				PROTOCOL_RAVEN_112, PROTOCOL_UQE_113, PROTOCOL_UH2_114, PROTOCOL_HEXENWAIL_1);
			break;
		case HP_BadClients: Con_Printf ("Bad maxclients (%d) from server\n", cl.maxclients); break;
		case HP_Scores: cl.scores = Hunk_AllocName (cl.maxclients*sizeof(*cl.scores), "scores"); break;
		case HP_Title:
			Con_Printf ("\n");
			Con_Printf ("%c%s\n", 2, cl.levelname);
			memset (cl.model_precache, 0, sizeof(cl.model_precache));
			break;
		case HP_TouchModel: Mod_TouchModel (p.s); break;
		case HP_WorldName:
			Con_Diagf (MAP, "World model: %s\n", p.s);
			memset (cl.sound_precache, 0, sizeof(cl.sound_precache));
			break;
		case HP_TouchSound: S_TouchSound (p.s); break;
		case HP_TooMany: Con_Printf ("Server sent too many %s\n", p.s); break;
		case HP_Report:
			Con_Diagf (MAP, "Precache: %d/%d models, %d/%d sounds\n",
				p.models - 1, MAX_MODELS - 1, p.sounds - 1, p.x - 1);
			break;
		case HP_FileBase: COM_FileBase (p.s, cl.mapname, sizeof(cl.mapname)); break;
		case HP_NoWorld: Con_Printf ("ERROR: World model name is empty! Cannot load map.\n"); break;
		case HP_SkipDemo:
			Con_Printf ("Warning: Demo has corrupt model list, skipping to next demo\n");
			CL_StopPlayback ();
			CL_NextDemo ();
			break;
		case HP_LoadWorld:
			SCR_SetLoadingStatus ("Loading map %s", cl.mapname);
			SCR_LoadingTick ();
			cl.model_precache[1] = Mod_ForName (p.s, false);
			break;
		case HP_ModelStatus:
			SCR_SetLoadingStatus ("Precaching models %d/%d", p.index, p.models - 1);
			SCR_LoadingTick ();
			break;
		case HP_LoadModel: cl.model_precache[p.index] = Mod_ForName (p.s, false); break;
		case HP_FindModel: cl.model_precache[p.index] = Mod_FindName (p.s); break;
		case HP_MissingModel: Host_Error ("Model %s not found", p.s);
		case HP_PlayerModels:
			for (i = 0; i < MAX_PLAYER_CLASS; i++)
				player_models[i] = Game_ClassAvailable (i + 1) ? Mod_FindName (game_classes[i].model) : NULL;
			break;
		case HP_AllocateItems: cl.ex_items = Hunk_AllocName (MAX_ITEMS_EX * sizeof(ex_item_t), "ex_items_cl"); break;
		case HP_ItemIcons:
			for (i = 0; i < cl.num_ex_items; i++)
				q_strlcpy (cl.ex_items[i].icon, va("gfx/arti%02d.lmp", i), MAX_QPATH);
			break;
		case HP_BeginSounds: S_ClearPrecache (); S_BeginPrecaching (); break;
		case HP_LoadSound:
			SCR_SetLoadingStatus ("Precaching sounds %d/%d", p.index, p.sounds - 1);
			SCR_LoadingTick ();
			cl.sound_precache[p.index] = S_PrecacheSound (p.s);
			break;
		case HP_Progress: D_ShowLoadingSize (); break;
		case HP_EndSounds: S_EndPrecaching (); CL_PrecacheTEntSounds (); break;
		case HP_BuildWorld:
			SCR_SetLoadingStatus ("Building world");
			SCR_LoadingTick ();
			R_NewMap ();
			if (!sv.active) Host_LoadStrings ();
			CL_LoadPuzzleStrings ();
			if (Game_HasPortals ()) CL_LoadInfoStrings ();
			Hunk_Check ();
			menu_disabled_mouse = false;
			IN_ActivateMouse ();
			break;
		case HP_FinishInfo:
			vid.recalc_refdef = true;
			GL_PostProcess_ResetWaterwarpPreview ();
			break;
		case HP_SaveMessage:
			saved = net_message;
			memcpy (saved_data, saved.data, saved.cursize);
			break;
		case HP_PollMessage: p.x = CL_GetMessage (); break;
		case HP_InvalidMessage: Host_Error ("CL_KeepaliveMessage: CL_GetMessage failed");
		case HP_ReliableMessage: Host_Error ("CL_KeepaliveMessage: received a message");
		case HP_NotNop: Host_Error ("CL_KeepaliveMessage: datagram wasn't a nop");
		case HP_RestoreMessage:
			net_message = saved;
			memcpy (saved.data, saved_data, saved.cursize);
			p.clock = Sys_DoubleTime ();
			break;
		case HP_SendNop:
			Con_Tracef ("Sending keepalive to server\n");
			MSG_WriteByte (&cls.message, clc_nop);
			NET_SendMessage (cls.netcon, &cls.message);
			SZ_Clear (&cls.message);
			break;
		}
	}
}
