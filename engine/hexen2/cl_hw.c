/*
 * HexenWorld's QuakeWorld-derived connection transport inside Hexenwail.
 *
 * This intentionally owns no renderer or platform loop.  It is driven by the
 * normal Hexenwail client frame and is the first layer of the protocol mode.
 */
#include "quakedef.h"
#include "cl_hw.h"
#include "cl_muzzle.h"
#include "../hexenworld/shared/net.h"
#include "../hexenworld/shared/huffman.h"
#include "../hexenworld/shared/pmove.h"
#include "hw_particle_mapping.h"


#define HW_PORT_CLIENT 26901
#define HW_PORT_SERVER 26950
#define HW_S2C_CONNECTION 'j'
#define HW_A2C_PRINT 'n'
#define HW_CLC_MOVE 3
#define HW_CLC_STRINGCMD 4

/* Keep this protocol namespace separate from Hexen II's protocol.h, which is
 * already included through quakedef.h. */
#define HW_OLD_PROTOCOL_VERSION 24
#define HW_PROTOCOL_VERSION 25
#define HW_PROTOCOL_VERSION_EXT 26
#define HW_PROTOCOL_VERSION_HEXENWAIL_1 100
#define HW_SVC_NOP 1
#define HW_SVC_DISCONNECT 2
#define HW_SVC_UPDATESTAT 3
#define HW_SVC_SETVIEW 5
#define HW_SVC_SOUND 6
#define HW_SVC_TIME 7
#define HW_SVC_PRINT 8
#define HW_SVC_STUFFTEXT 9
#define HW_SVC_SETANGLE 10
#define HW_SVC_SERVERDATA 11
#define HW_SVC_LIGHTSTYLE 12
#define HW_SVC_UPDATEFRAGS 14
#define HW_SVC_STOPSOUND 16
#define HW_SVC_PARTICLE 18
#define HW_SVC_DAMAGE 19
#define HW_SVC_SPAWNSTATIC 20
#define HW_SVC_SPAWNBASELINE 22
#define HW_SVC_TEMP_ENTITY 23
#define HW_SVC_CENTERPRINT 26
#define HW_SVC_KILLEDMONSTER 27
#define HW_SVC_FOUNDSECRET 28
#define HW_SVC_SPAWNSTATICSOUND 29
#define HW_SVC_INTERMISSION 30
#define HW_SVC_FINALE 31
#define HW_SVC_CDTRACK 32
#define HW_SVC_SELLSCREEN 33
#define HW_SVC_SMALLKICK 34
#define HW_SVC_BIGKICK 35
#define HW_SVC_UPDATEPING 36
#define HW_SVC_UPDATEENTERTIME 37
#define HW_SVC_UPDATESTATLONG 38
#define HW_SVC_MUZZLEFLASH 39
#define HW_SVC_UPDATEUSERINFO 40
#define HW_SVC_DOWNLOAD 41
#define HW_SVC_PLAYERINFO 42
#define HW_SVC_NAILS 43
#define HW_SVC_CHOKECOUNT 44
#define HW_SVC_MODELLIST 45
#define HW_SVC_SOUNDLIST 46
#define HW_SVC_PACKETENTITIES 47
#define HW_SVC_DELTAPACKETENTITIES 48
#define HW_SVC_MAXSPEED 49
#define HW_SVC_ENTGRAVITY 50
#define HW_SVC_PLAQUE 51
#define HW_SVC_PARTICLE_EXPLOSION 52
#define HW_SVC_SET_VIEW_TINT 53
#define HW_SVC_START_EFFECT 54
#define HW_SVC_END_EFFECT 55
#define HW_SVC_SET_VIEW_FLAGS 56
#define HW_SVC_CLEAR_VIEW_FLAGS 57
#define HW_SVC_UPDATE_INV 58
#define HW_SVC_PARTICLE2 59
#define HW_SVC_PARTICLE3 60
#define HW_SVC_PARTICLE4 61
#define HW_SVC_TURN_EFFECT 62
#define HW_SVC_UPDATE_EFFECT 63
#define HW_SVC_MULTIEFFECT 64
#define HW_SVC_MIDI_NAME 65
#define HW_SVC_RAINEFFECT 66
#define HW_SVC_PACKMISSILE 67
#define HW_SVC_INDEXED_PRINT 68
#define HW_SVC_TARGETUPDATE 69
#define HW_SVC_NAME_PRINT 70
#define HW_SVC_SOUND_UPDATE_POS 71
#define HW_SVC_UPDATE_PIV 72
#define HW_SVC_PLAYER_SOUND 73
#define HW_SVC_UPDATEPCLASS 74
#define HW_SVC_UPDATEDMINFO 75
#define HW_SVC_UPDATESIEGEINFO 76
#define HW_SVC_UPDATESIEGETEAM 77
#define HW_SVC_UPDATESIEGELOSSES 78
#define HW_SVC_HASKEY 79
#define HW_SVC_NONEHASKEY 80
#define HW_SVC_ISDOC 81
#define HW_SVC_NODOC 82
#define HW_SVC_PLAYERSKIPPED 83
#define HW_SND_VOLUME (1 << 15)
#define HW_SND_ATTENUATION (1 << 14)
#define HWCL_MAX_ENTITIES 768
#define HWCL_MAX_CLIENTS 32

typedef enum
{
	hwcl_disconnected,
	hwcl_connecting,
	hwcl_connected
} hwcl_state_t;

static hwcl_state_t hwcl_state;
static qboolean hwcl_net_initialized;
cvar_t hw_spectator = {"hw_spectator", "", CVAR_NONE};
static netadr_t hwcl_server;
/* The address as given to HWCL_Connect, for the menu's recent-server list. */
static char hwcl_server_name[HW_ADDRESS_MAX + 1];
static netchan_t hwcl_netchan;
static double hwcl_connect_time;
static double hwcl_connect_started;
static int hwcl_connect_tries;	/* connect packets sent; the loading plaque shows retries */
static double hwcl_last_received;
#define HWCL_CONNECT_TIMEOUT 15.0
static qboolean hwcl_received_packet;
static int hwcl_protocol;
static int hwcl_servercount;
static int hwcl_entity_sequence = -1;

/* This is deliberately protocol state rather than cl: Hexen II's cl is tied
 * to its qsocket session and renderer.  Keeping the values here lets the
 * eventual adapter map them deliberately instead of corrupting a concurrent
 * Hexen II connection. */
typedef struct
{
	qboolean active;
	int modelindex;
	int frame;
	int colormap;
	int skinnum;
	int weaponframe;
	int scale;
	int drawflags;
	int abslight;
	int alpha;
	int effects;
	vec3_t origin;
	vec3_t angles;
	vec3_t velocity;
	int playerflags;	/* svc_playerinfo's PF_ bits; players only */
} hwcl_entity_state_t;

#include "cl_hw_clock.inc"

static struct
{
	hwcl_clock_t clock;
	vec3_t viewangles;
	int viewentity;
	int stats[MAX_CL_STATS];
	int cdtrack;
	int chokecount;
	int piv;
	int playerclass[HWCL_MAX_CLIENTS];
	int playerlevel[HWCL_MAX_CLIENTS];
	float maxspeed;
	float entgravity;
	char midi_name[MAX_QPATH];
	hwcl_entity_state_t baselines[HWCL_MAX_ENTITIES];
	hwcl_entity_state_t entities[HWCL_MAX_ENTITIES];
	hwcl_entity_state_t players[HWCL_MAX_CLIENTS];
} hwcl_server_state;

/* Kept separate from scoreboard_t because that type is shared with the
 * Hexen II client protocol, which has no skin name or invalidation state. */
typedef struct
{
	char		skin[MAX_QPATH];
	int		playerclass;
	int		topcolor;
	int		bottomcolor;
	qboolean	translation_dirty;
} hwcl_player_presentation_t;

static hwcl_player_presentation_t hwcl_player_presentation[HWCL_MAX_CLIENTS];

static int HWCL_ClampPlayerClass (int playerclass)
{
	if (playerclass < 1 || playerclass > MAX_PLAYER_CLASS)
		return 1;
	return playerclass;
}

static int HWCL_ClampPlayerColor (int color)
{
	/* gfx/player.lmp has ten colour ramps.  Zero deliberately means the
	 * unmodified ramp; accepting a negative value would address before it. */
	if (color < 0 || color > 10)
		return 0;
	return color;
}

static void HWCL_NormalizeSkinName (char *dst, const char *src)
{
	char *extension;
	char *slash;
	size_t i;

	if (!src || !src[0] || src[0] == '.' || strstr (src, "..") ||
			strchr (src, '\\'))
	{
		q_strlcpy (dst, "base", MAX_QPATH);
		return;
	}

	for (i = 0; src[i] && i < MAX_QPATH - 1; i++)
	{
		unsigned char c = (unsigned char)src[i];

		if (c < 0x20 || c == 0x7f || strchr (":<>\"|?*", c))
		{
			q_strlcpy (dst, "base", MAX_QPATH);
			return;
		}
		dst[i] = c;
	}
	dst[i] = 0;
	if (src[i] || dst[i - 1] == '/')
	{
		q_strlcpy (dst, "base", MAX_QPATH);
		return;
	}

	/* Userinfo carries a skin basename, not a PCX pathname.  Retaining a
	 * subdirectory is compatible with legacy servers, while the download path
	 * validator remains the authority before anything reaches the filesystem. */
	slash = strrchr (dst, '/');
	extension = strrchr (dst, '.');
	if (extension && (!slash || extension > slash))
		*extension = 0;
	if (!dst[0] || (slash && slash[1] == 0))
		q_strlcpy (dst, "base", MAX_QPATH);
}

/* Returns true when a renderer translation must be rebuilt. */
static qboolean HWCL_SetPlayerPresentation (int slot, const char *skin,
		int playerclass, int topcolor, int bottomcolor)
{
	hwcl_player_presentation_t *presentation = &hwcl_player_presentation[slot];
	char normalized_skin[MAX_QPATH];

	HWCL_NormalizeSkinName (normalized_skin, skin);
	playerclass = HWCL_ClampPlayerClass (playerclass);
	topcolor = HWCL_ClampPlayerColor (topcolor);
	bottomcolor = HWCL_ClampPlayerColor (bottomcolor);
	if (!strcmp (presentation->skin, normalized_skin) &&
			presentation->playerclass == playerclass &&
			presentation->topcolor == topcolor &&
			presentation->bottomcolor == bottomcolor)
		return false;

	q_strlcpy (presentation->skin, normalized_skin, sizeof(presentation->skin));
	presentation->playerclass = playerclass;
	presentation->topcolor = topcolor;
	presentation->bottomcolor = bottomcolor;
	presentation->translation_dirty = true;
	return true;
}

typedef struct
{
	vec3_t angles;
	int forwardmove;
	int sidemove;
	int upmove;
	int buttons;
	int impulse;
	int msec;
	int lightlevel;
} hwcl_usercmd_t;

#include "cl_hw_predict.inc"

static hwcl_predict_t hwcl_pred;
/* 0 is the old single-step prediction, kept for A/B and as the fallback. */
static cvar_t hw_predict = {"hw_predict", "1", CVAR_ARCHIVE};
/* Seconds for a prediction correction to fade to 1/e; 0 snaps. */
static cvar_t hw_predict_smooth = {"hw_predict_smooth", "0.1", CVAR_ARCHIVE};
/* One console line per frame and per ack: tools/hw_predict_trace.py reads them. */
static cvar_t hw_predict_trace = {"hw_predict_trace", "0", CVAR_NONE};

static hwcl_usercmd_t hwcl_cmd_history[3];
static qboolean hwcl_have_cmd_history;
/* An impulse waiting for a move packet to carry it: see HWCL_SendCmd. */
static int hwcl_held_impulse;
/* Attack/jump presses (CL_GetButtonBits edges) waiting the same way. */
static int hwcl_held_buttons;
static qboolean hwcl_pmove_ready;
static int hwcl_pmove_oldbuttons;
static qboolean hwcl_predicted_valid;
static vec3_t hwcl_predicted_origin;
static vec3_t hwcl_predicted_velocity;
static qboolean hwcl_predicted_onground;
static int hwcl_local_movetype = MOVETYPE_WALK;
static float hwcl_local_hasted = 1.0f;
static qboolean hwcl_local_dead;
static qboolean hwcl_local_crouched;
/* Until then PM_AirMove ignores the move keys; see HWCL_ParseInventoryUpdate. */
static double hwcl_teleport_until;
static char hwcl_model_names[MAX_MODELS][MAX_QPATH];
static char hwcl_sound_names[MAX_SOUNDS][MAX_QPATH];
static int hwcl_model_count;
static int hwcl_sound_count;
static int hwcl_playernum;
/* Bit 128 of the svc_serverdata player number.  hwsv decides spectator mode
 * at connect and never changes it, and runs PlayerMove with it set. */
static qboolean hwcl_spectator;
/* svc_set/clear_view_flags is local presentation state, not part of the
 * authoritative player record that supplies the rest of the viewmodel. */
static int hwcl_view_drawflags;
/* Players whose spawn we have already announced this signon.  Cleared on every
 * svc_serverdata so a reconnect can be seen happening. */
static qboolean hwcl_players_seen[HWCL_MAX_CLIENTS];

extern qmodel_t *player_models[MAX_PLAYER_CLASS];
/* pmove.c's player box, for other players in the prediction's physents */
extern vec3_t player_mins, player_maxs, player_maxs_crouch;

static void HWCL_SetPlayerClass (int slot, int playerclass);
static void HWCL_PredictFrame (void);
static void HWCL_PredictTrace (void);
/* cl_hw_tent_fx.inc, included further down */
static void HWCL_ClearTempEntities (void);
static void HWCL_PrecacheTEntSounds (void);

static void HWCL_ResetPresentation (void)
{
	hwcl_view_drawflags = 0;
}

static void HWCL_StringCmd (const char *command)
{
	MSG_WriteByte (&hwcl_netchan.message, HW_CLC_STRINGCMD);
	MSG_WriteString (&hwcl_netchan.message, command);
}

/* The encoders live in cl_hw_predict.inc so the ring can store exactly what
 * the server decodes. */
static void HWCL_WriteAngle16 (sizebuf_t *buf, float angle)
{
	MSG_WriteShort (buf, HWCL_PredAngle16 (angle));
}

static int HWCL_QuantizeMove (int move)
{
	return HWCL_PredMoveByte (move);
}

/* The third command in a clc_move is the "long" form: SV_ReadClientMessage
 * reads it with MSG_ReadUsercmd(..., true), which consumes a light_level byte
 * straight after the bits byte.  Omitting it shifts every following field and
 * desynchronises the server's read of the whole packet. */
static void HWCL_WriteUsercmd (sizebuf_t *buf, const hwcl_usercmd_t *cmd,
		qboolean long_msg)
{
	int bits = 0;

	if (cmd->angles[0]) bits |= (1 << 0);
	if (cmd->angles[2]) bits |= (1 << 1);
	if (cmd->forwardmove) bits |= (1 << 2);
	if (cmd->sidemove) bits |= (1 << 3);
	if (cmd->upmove) bits |= (1 << 4);
	if (cmd->buttons) bits |= (1 << 5);
	if (cmd->impulse) bits |= (1 << 6);
	if (cmd->msec) bits |= (1 << 7);

	MSG_WriteByte (buf, bits);
	if (long_msg)
		MSG_WriteByte (buf, cmd->lightlevel);
	if (bits & (1 << 0)) HWCL_WriteAngle16 (buf, cmd->angles[0]);
	HWCL_WriteAngle16 (buf, cmd->angles[1]);
	if (bits & (1 << 1)) HWCL_WriteAngle16 (buf, cmd->angles[2]);
	if (bits & (1 << 2)) MSG_WriteChar (buf, HWCL_QuantizeMove (cmd->forwardmove));
	if (bits & (1 << 3)) MSG_WriteChar (buf, HWCL_QuantizeMove (cmd->sidemove));
	if (bits & (1 << 4)) MSG_WriteChar (buf, HWCL_QuantizeMove (cmd->upmove));
	if (bits & (1 << 5)) MSG_WriteByte (buf, cmd->buttons);
	if (bits & (1 << 6)) MSG_WriteByte (buf, cmd->impulse);
	if (bits & (1 << 7)) MSG_WriteByte (buf, cmd->msec);
}

/* Protocol 24 sends no movevars, and a zeroed movevars_t means no gravity and
 * a maxspeed of zero.  These are hwsv's own cvar defaults (sv_phys.c). */
static void HWCL_DefaultMoveVars (void)
{
	movevars.gravity = 800.0f;
	movevars.stopspeed = 100.0f;
	movevars.maxspeed = 360.0f;
	movevars.spectatormaxspeed = 500.0f;
	movevars.accelerate = 10.0f;
	movevars.airaccelerate = 0.7f;
	movevars.wateraccelerate = 10.0f;
	movevars.friction = 4.0f;
	movevars.waterfriction = 1.0f;
	movevars.entgravity = 1.0f;
}

static qboolean HWCL_ValidProtocol (int protocol)
{
	return protocol == HW_OLD_PROTOCOL_VERSION ||
		protocol == HW_PROTOCOL_VERSION ||
		protocol == HW_PROTOCOL_VERSION_EXT ||
		protocol == HW_PROTOCOL_VERSION_HEXENWAIL_1;
}

/* HexenWorld's strings.txt for indexed prints (obituaries, pickups, "joined
 * the game") and plaques.  Host_LoadHWStrings picks the table, never data1's
 * or portals'.  Per map on the hunk, as the Hexen II path loads its own,
 * because CL_ClearState frees it.  GitHub #214. */
static void HWCL_LoadStrings (void)
{
	if (!Host_LoadHWStrings ())
		Con_Printf ("HexenWorld: no strings.txt for %s; game messages "
				"(obituaries, pickups) will not be shown\n",
				fs_gamedir_nopath);
}

/* Returns false when the world model (index 1) did not load. */
static qboolean HWCL_LoadModels (void)
{
	static const char *player_names[MAX_PLAYER_CLASS] = {
		"models/paladin.mdl", "models/crusader.mdl", "models/necro.mdl",
		"models/assassin.mdl", "models/succubus.mdl"
	};
	qmodel_t *model;
	char mapname[MAX_QPATH];
	int i;

	memset (cl.model_precache, 0, sizeof(cl.model_precache));
	for (i = 1; i < hwcl_model_count; i++)
	{
		if (!hwcl_model_names[i][0])
			continue;
		if (i == 1)
		{
			COM_FileBase (hwcl_model_names[1], mapname, sizeof(mapname));
			SCR_SetLoadingStatus ("Loading map %s", mapname);
		}
		else
			SCR_SetLoadingStatus ("Precaching models %d/%d", i,
					hwcl_model_count - 1);
		SCR_LoadingTick ();
		model = Mod_ForName (hwcl_model_names[i], false);
		/* Index 1 is the world: the caller reports that one and disconnects,
		 * because by here a download has already been attempted for it.
		 * Stop at once: the "*N" brush models right after it are submodels
		 * of that BSP, so without it index 2 always fails, and failing it
		 * here would Host_Error with a generic missing-model message before
		 * the caller could say the map could not be downloaded. */
		if (!model && i == 1)
			return false;
		if (!model)
			Host_Error ("HexenWorld missing model: %s\n"
				"Install hw/pak4.pak and the server's %s mod assets under %s (or %s).\n"
				"Siege additionally needs siege/maps/siege.bsp and its mod assets.",
				hwcl_model_names[i],
				fs_gamedir_nopath, FS_GetBasedir (), FS_GetUserbase ());
		cl.model_precache[i] = model;
	}

	/* Every time, not only when the slot is NULL.  A local game before the
	 * connect leaves these pointing at slots CL_ParseServerInfo reserved
	 * with Mod_FindName.  Mod_ClearAll wipes, name and all, every slot that
	 * is not a cache-held alias model: one reserved and never loaded (the
	 * Demoness's, when the local progs did not precache her), or one held on
	 * the hunk (an enhanced-model substitute).  The stale pointer then
	 * reached Mod_Extradata the first time a Demoness was drawn:
	 * "Mod_LoadModel:  not found" and the client died (#689).  Mod_ForName
	 * returns a loaded slot at once, and NULL for a model that is not
	 * there (succubus.mdl without the mission pack), which every user of
	 * player_models[] already allows for. */
	for (i = 0; i < MAX_PLAYER_CLASS; i++)
		player_models[i] = Mod_ForName (player_names[i], false);

	if (!cl.model_precache[1])
		return false;

	cl.worldmodel = cl_entities[0].model = cl.model_precache[1];
	COM_FileBase (hwcl_model_names[1], cl.mapname, sizeof(cl.mapname));
	SCR_SetLoadingStatus ("Building world");
	SCR_LoadingTick ();
	R_NewMap ();
	HWCL_LoadStrings ();
	return true;
}

static void HWCL_LoadSounds (void)
{
	int i;

	S_ClearPrecache ();
	memset (cl.sound_precache, 0, sizeof(cl.sound_precache));
	S_BeginPrecaching ();
	for (i = 1; i < hwcl_sound_count; i++)
	{
		if (!hwcl_sound_names[i][0])
			continue;
		SCR_SetLoadingStatus ("Precaching sounds %d/%d", i,
				hwcl_sound_count - 1);
		SCR_LoadingTick ();
		cl.sound_precache[i] = S_PrecacheSound (hwcl_sound_names[i]);
	}
	S_EndPrecaching ();
	CL_PrecacheTEntSounds ();
	HWCL_PrecacheTEntSounds ();
}

static void HWCL_FinishSignon (void)
{
	HWCL_StringCmd (va ("begin %d", hwcl_servercount));
	if (!cl.worldmodel)
		Host_Error ("HexenWorld signon without a world map");
	cls.signon = SIGNONS;
	/* Hexen II ends the plaque at signon 4 (CL_SignonReply); this is
	 * HexenWorld's equivalent moment. */
	SCR_EndLoadingPlaque ();
	Con_Printf ("HexenWorld signon complete: %s.\n", cl.mapname);
}

#include "cl_hw_download.inc"

/* Consume a chunked (protocol 26+) or classic precache list and retain its
 * indices.  The chunk command uses zero-based offsets, while wire indices
 * start at one. */
static void HWCL_ParsePrecacheList (qboolean models)
{
	int limit = models ? MAX_MODELS : MAX_SOUNDS;
	int index = 1;
	int next;
	const char *entry;

	/* Protocol 26+ prefixes the chunk with its zero-based start offset.  It
	 * comes straight off the wire, so clamp it before it can be used as a
	 * count: storing is bounds-checked below, but the retained *_count feeds
	 * the HWCL_Load* loops, which index cl.model_precache / cl.sound_precache
	 * directly. */
	if (hwcl_protocol >= HW_PROTOCOL_VERSION_EXT)
	{
		index = MSG_ReadLong () + 1;
		if (index < 1 || index > limit)
		{
			Con_Printf ("HexenWorld %s list offset out of range.\n",
					models ? "model" : "sound");
			HWCL_Disconnect ();
			return;
		}
	}
	for (;;)
	{
		entry = MSG_ReadString ();
		if (!entry[0] || msg_badread)
			break;
		if (index > 0 && index < limit)
		{
			if (models)
				q_strlcpy (hwcl_model_names[index], entry, MAX_QPATH);
			else
				q_strlcpy (hwcl_sound_names[index], entry, MAX_QPATH);
		}
		if (index < limit)
			index++;
	}
	if (msg_badread)
		return;

	if (hwcl_protocol >= HW_PROTOCOL_VERSION_EXT)
	{
		next = MSG_ReadLong ();
		if (msg_badread)
			return;
		if (next)
		{
			HWCL_StringCmd (va ("%slist %d %d", models ? "model" : "sound",
					hwcl_servercount, next));
			return;
		}
	}

	HWCL_CancelDownload ();
	if (models)
	{
		if (index > hwcl_model_count)
			hwcl_model_count = index;
		HWCL_ModelNextDownload ();
	}
	else
	{
		if (index > hwcl_sound_count)
			hwcl_sound_count = index;
		HWCL_SoundNextDownload ();
	}
}

static void HWCL_ParseServerData (void)
{
	int playernum;
	char gamedir[MAX_QPATH];
	const char *server_gamedir;
	char levelname[1024];

	/* A new level invalidates whatever list a download was walking. */
	HWCL_CancelDownload ();
	hwcl_protocol = MSG_ReadLong ();
	if (!HWCL_ValidProtocol (hwcl_protocol))
	{
		Con_Printf ("HexenWorld server returned unsupported protocol %d.\n",
				hwcl_protocol);
		HWCL_Disconnect ();
		return;
	}
	hwcl_servercount = MSG_ReadLong ();
	hwcl_entity_sequence = -1;
	memset (&hwcl_server_state, 0, sizeof(hwcl_server_state));
	memset (hwcl_player_presentation, 0, sizeof(hwcl_player_presentation));
	server_gamedir = MSG_ReadString ();
	if (msg_badread || strlen (server_gamedir) >= sizeof(gamedir))
		Host_Error ("Invalid HexenWorld server game directory");
	q_strlcpy (gamedir, server_gamedir, sizeof(gamedir));
	/* Unconditional, and never FS_Gamedir: this name came off the wire, and
	 * FS_HWGamedir is the one path that validates it before mounting.  It
	 * also rebuilds from the base searchpath every time, so a "-game <mod>"
	 * launch gets its mod unwound and remounted above hw. */
	if (!FS_HWGamedir (gamedir))
		Host_Error ("Invalid HexenWorld server game directory: %s", gamedir);
	Con_Printf ("HexenWorld server set the gamedir to %s\n", gamedir);
	playernum = MSG_ReadByte ();
	q_strlcpy (levelname, MSG_ReadString (), sizeof(levelname));
	HWCL_DefaultMoveVars ();
	if (hwcl_protocol >= HW_PROTOCOL_VERSION)
	{
		/* SV_New_f writes these in movevars_t field order. */
		movevars.gravity = MSG_ReadFloat ();
		movevars.stopspeed = MSG_ReadFloat ();
		movevars.maxspeed = MSG_ReadFloat ();
		movevars.spectatormaxspeed = MSG_ReadFloat ();
		movevars.accelerate = MSG_ReadFloat ();
		movevars.airaccelerate = MSG_ReadFloat ();
		movevars.wateraccelerate = MSG_ReadFloat ();
		movevars.friction = MSG_ReadFloat ();
		movevars.waterfriction = MSG_ReadFloat ();
		movevars.entgravity = MSG_ReadFloat ();
		hwcl_server_state.maxspeed = movevars.maxspeed;
		hwcl_server_state.entgravity = movevars.entgravity;
	}
	if (msg_badread)
		return;

	CL_ClearState ();
	/* Serverdata resets the map, not the connection. Keep SCR_DrawNet's
	 * clock on the accepted packet until the next one arrives. */
	cl.last_received_message = hwcl_last_received;
	/* The table lived on the hunk CL_ClearState just freed; HWCL_LoadModels
	 * loads the new map's.  Until then an indexed print shows nothing
	 * rather than reading freed memory. */
	Host_ClearStrings ();
	HWCL_ResetPresentation ();
	HWCL_ClearTempEntities ();
	cls.signon = 0;
	memset (hwcl_model_names, 0, sizeof(hwcl_model_names));
	memset (hwcl_sound_names, 0, sizeof(hwcl_sound_names));
	/* The static list is NOT part of cl, so CL_ClearState's memset leaves the
	 * previous map's statics (and their now-wiped efrag handles) behind.  Drop
	 * them here; the new map's svc_spawnstatic records re-populate the list. */
	memset (cl_static_entities, 0, sizeof(cl_static_entities));
	memset (hwcl_players_seen, 0, sizeof(hwcl_players_seen));
	/* A new level: no command in the ring was run against this map. */
	HWCL_PredReset (&hwcl_pred);
	hwcl_held_impulse = 0;
	hwcl_held_buttons = 0;
	hwcl_model_count = 1;
	hwcl_sound_count = 1;
	hwcl_playernum = playernum & 127;
	hwcl_spectator = (playernum & 128) != 0;
	hwcl_teleport_until = 0;
	q_strlcpy (cl.levelname, levelname, sizeof(cl.levelname));
	q_strlcpy (cl.mod_name, gamedir, sizeof(cl.mod_name));
	cl.maxclients = HWCL_MAX_CLIENTS;
	cl.scores = (scoreboard_t *)Hunk_AllocName (
			cl.maxclients * sizeof(*cl.scores), "hw_scores");
	memset (cl.scores, 0, cl.maxclients * sizeof(*cl.scores));
	cl.gametype = GAME_DEATHMATCH;
	cl.viewheight = cl.crouch = 50;
	cl.viewentity = hwcl_playernum + 1;
	hwcl_server_state.viewentity = cl.viewentity;
	if (hwcl_playernum >= 0 && hwcl_playernum < HWCL_MAX_CLIENTS)
		HWCL_SetPlayerClass (hwcl_playernum, (int)cl_playerclass.value);

	Con_Printf ("HexenWorld protocol %d, game %s, level %s (player %d%s).\n",
			hwcl_protocol, gamedir, levelname, playernum & 127,
			(playernum & 128) ? ", spectator" : "");
	SCR_SetLoadingStatus ("Receiving sound list");
	HWCL_StringCmd (va ("soundlist %d 0", hwcl_servercount));
}

/* Signon buffers contain baseline records.  Keep them because a full packet
 * delta-compresses each entity from its baseline. */
static void HWCL_ParseBaseline (void)
{
	hwcl_entity_state_t *state;
	int entitynum;
	int i;

	entitynum = MSG_ReadShort ();
	if (entitynum < 0 || entitynum >= HWCL_MAX_ENTITIES)
	{
		/* Consume the record without indexing outside our protocol state. */
		MSG_ReadShort ();
		for (i = 0; i < 6; i++) MSG_ReadByte ();
		for (i = 0; i < 3; i++) { MSG_ReadCoord (); MSG_ReadAngle (); }
		return;
	}
	state = &hwcl_server_state.baselines[entitynum];
	memset (state, 0, sizeof(*state));
	state->active = true;
	state->modelindex = MSG_ReadShort ();
	state->frame = MSG_ReadByte ();
	state->colormap = MSG_ReadByte ();
	state->skinnum = MSG_ReadByte ();
	state->scale = MSG_ReadByte ();
	state->drawflags = MSG_ReadByte ();
	state->abslight = MSG_ReadByte ();
	for (i = 0; i < 3; i++)
	{
		state->origin[i] = MSG_ReadCoord ();
		state->angles[i] = MSG_ReadAngle ();
	}
}

static void HWCL_ParseEntityDelta (const hwcl_entity_state_t *from,
		hwcl_entity_state_t *to, int bits)
{
	bits &= ~511; /* low nine bits are the entity number */
	*to = *from;
	if (bits & (1 << 15)) bits |= MSG_ReadByte ();
	if (bits & (1 << 7)) bits |= MSG_ReadByte () << 16;
	if (bits & (1 << 16))
		to->modelindex = (bits & (1 << 6)) ? MSG_ReadShort () : MSG_ReadByte ();
	if (bits & (1 << 13)) to->frame = MSG_ReadByte ();
	if (bits & (1 << 3)) to->colormap = MSG_ReadByte ();
	if (bits & (1 << 4)) to->skinnum = MSG_ReadByte ();
	if (bits & (1 << 18)) to->drawflags = MSG_ReadByte ();
	if (bits & (1 << 5)) to->effects = MSG_ReadLong ();
	if (bits & (1 << 9)) to->origin[0] = MSG_ReadCoord ();
	if (bits & (1 << 0)) to->angles[0] = MSG_ReadAngle ();
	if (bits & (1 << 10)) to->origin[1] = MSG_ReadCoord ();
	if (bits & (1 << 12)) to->angles[1] = MSG_ReadAngle ();
	if (bits & (1 << 11)) to->origin[2] = MSG_ReadCoord ();
	if (bits & (1 << 1)) to->angles[2] = MSG_ReadAngle ();
	if (bits & (1 << 2)) to->scale = MSG_ReadByte ();
	if (bits & (1 << 19)) to->abslight = MSG_ReadByte ();
	/* SV_WriteDelta writes the protocol-100 alpha extension before U_SOUND.
	 * Keep this order even though U_SOUND has the lower bit number: consuming
	 * sound first turns its high byte into alpha whenever both fields occur in
	 * one delta, and leaves the packet stream one byte out of alignment. */
	if (bits & (1 << 20)) to->alpha = MSG_ReadByte (); /* protocol 100 */
	if (bits & (1 << 17)) MSG_ReadShort (); /* sound index, routed later */
	to->active = true;
}

static void HWCL_ParsePacketEntities (qboolean delta)
{
	hwcl_entity_state_t discard = {0};
	int bits;
	int entitynum;
	int source = -1;
	qboolean apply;

	if (delta)
	{
		source = MSG_ReadByte ();
		apply = hwcl_entity_sequence >= 0 &&
			source == (hwcl_entity_sequence & 255);
	}
	else
	{
		apply = true;
		memset (hwcl_server_state.entities, 0, sizeof(hwcl_server_state.entities));
	}
	for (;;)
	{
		bits = (unsigned short)MSG_ReadShort ();
		if (msg_badread)
			return;
		if (!bits)
			break;
		entitynum = bits & 511;
		if (entitynum >= HWCL_MAX_ENTITIES)
		{
			if (!(bits & (1 << 14)))
				HWCL_ParseEntityDelta (&discard, &discard, bits);
			continue;
		}
		if (bits & (1 << 14))
		{
			if (apply)
				hwcl_server_state.entities[entitynum].active = false;
			continue;
		}
		if (apply)
			HWCL_ParseEntityDelta (delta ? &hwcl_server_state.entities[entitynum] :
					&hwcl_server_state.baselines[entitynum],
					&hwcl_server_state.entities[entitynum], bits);
		else
			HWCL_ParseEntityDelta (&discard, &discard, bits);
		if (msg_badread)
			return;
	}
	if (apply)
		hwcl_entity_sequence = hwcl_netchan.incoming_sequence;
	/* Stamped whether or not the delta applied: the svc_playerinfo records
	 * that precede it in this message are new either way. */
	HWCL_ClockEntityUpdate (&hwcl_server_state.clock, cl.time);
}

static void HWCL_SkipUsercmd (void)
{
	int bits = MSG_ReadByte ();

	if (bits & (1 << 0)) MSG_ReadShort ();
	MSG_ReadShort (); /* angle 2 is always present */
	if (bits & (1 << 1)) MSG_ReadShort ();
	if (bits & (1 << 2)) MSG_ReadChar ();
	if (bits & (1 << 3)) MSG_ReadChar ();
	if (bits & (1 << 4)) MSG_ReadChar ();
	if (bits & (1 << 5)) MSG_ReadByte ();
	if (bits & (1 << 6)) MSG_ReadByte ();
	if (bits & (1 << 7)) MSG_ReadByte ();
}

/*
=================
HWCL_Changing / HWCL_Reconnect

SV_Map_f broadcasts "changing\n" then "reconnect\n" as server commands before
and after it spawns the next level (sv_ccmds.c).  The original HexenWorld
client executes these as console commands; the integrated client has no HW
command namespace, so handle them here.  "reconnect" re-arms the signon dance
by sending the same clc_stringcmd "new" the connect handshake used.
=================
*/
static void HWCL_SendConnectPacket (void);	/* defined below, with HWCL_Connect */

static void HWCL_Changing (void)
{
	/* The original CL_Changing_f ignored "changing" while downloading so a
	 * long transfer survived the map change.  Here the download belongs to
	 * the old level's precache list: the svc_serverdata that follows
	 * "reconnect" restarts the walk against the new list, re-requesting the
	 * file only if the new level still needs it.  Cancelling also keeps a
	 * half-written .tmp from outliving the level. */
	HWCL_CancelDownload ();
	S_StopAllSounds (true);
	cl.intermission = 0;
	hwcl_teleport_until = 0;
	cls.signon = 0;
	cl.worldmodel = NULL;
	HWCL_PredReset (&hwcl_pred);
	hwcl_held_impulse = 0;
	hwcl_held_buttons = 0;
	cls.state = ca_connected;	/* not active anymore, but not disconnected */
	Con_Printf ("\nChanging map...\n");
}

static void HWCL_Reconnect (void)
{
	HWCL_CancelDownload ();
	S_StopAllSounds (true);

	if (hwcl_state == hwcl_connected)
	{
		Con_Printf ("reconnecting...\n");
		HWCL_StringCmd ("new");
		return;
	}

	/* No live connection: redo the whole handshake from the stored address. */
	Con_Printf ("reconnecting...\n");
	HWCL_Disconnect ();
	hwcl_state = hwcl_connecting;
	cls.state = ca_connected;
	hwcl_connect_started = realtime;
	hwcl_connect_tries = 0;
	HWCL_SendConnectPacket ();
}

static void HWCL_ParseSound (void)
{
	int channel;
	int sound_num;
	int volume = 255;
	float attenuation = 1.0f;
	vec3_t origin;
	int i;

	channel = MSG_ReadShort ();
	if (channel & HW_SND_VOLUME)
		volume = MSG_ReadByte ();
	if (channel & HW_SND_ATTENUATION)
		attenuation = MSG_ReadByte () / 32.0f;
	sound_num = MSG_ReadByte ();
	for (i = 0; i < 3; i++)
		origin[i] = MSG_ReadCoord ();
	if (!msg_badread && sound_num > 0 && sound_num < MAX_SOUNDS &&
			cl.sound_precache[sound_num])
		S_StartSound (channel >> 3, channel & 7, cl.sound_precache[sound_num],
				origin, volume / 255.0f, attenuation);
}

/*
=================
HWCL_ParseStatic

HexenWorld sends a static entity's baseline without the entity number that
HWCL_ParseBaseline consumes.  It comes in the prespawn reliable stream, before
"cmd spawn"; failing to consume this record leaves that trailing command in the
reader and prevents signon from ever completing.
=================
*/
static void HWCL_ParseStatic (void)
{
	entity_t *ent;
	int i;

	if (cl.num_statics >= MAX_STATIC_ENTITIES)
	{
		/* Keep the packet reader aligned even when the renderer cannot retain
		 * another static.  The wire record is the v24/25/26 baseline shape. */
		MSG_ReadShort ();
		for (i = 0; i < 6; i++) MSG_ReadByte ();
		for (i = 0; i < 3; i++)
		{
			MSG_ReadCoord ();
			MSG_ReadAngle ();
		}
		Con_Printf ("Too many HexenWorld static entities\n");
		return;
	}

	ent = &cl_static_entities[cl.num_statics++];
	memset (ent, 0, sizeof(*ent));
	ent->baseline.modelindex = MSG_ReadShort ();
	ent->baseline.frame = MSG_ReadByte ();
	ent->baseline.colormap = MSG_ReadByte ();
	ent->baseline.skin = MSG_ReadByte ();
	ent->baseline.scale = MSG_ReadByte ();
	ent->baseline.drawflags = MSG_ReadByte ();
	ent->baseline.abslight = MSG_ReadByte ();
	ent->baseline.alpha = ENTALPHA_DEFAULT;
	for (i = 0; i < 3; i++)
	{
		ent->baseline.origin[i] = MSG_ReadCoord ();
		ent->baseline.angles[i] = MSG_ReadAngle ();
	}
	if (msg_badread)
		return;
	if (ent->baseline.modelindex < 0 || ent->baseline.modelindex >= MAX_MODELS)
	{
		Con_Printf ("HexenWorld static has bad model index %d\n",
				ent->baseline.modelindex);
		return;
	}
	Con_DPrintf ("HexenWorld static %d: model %d frame %d scale %d\n",
			cl.num_statics, ent->baseline.modelindex, ent->baseline.frame,
			ent->baseline.scale);

	ent->model = cl.model_precache[ent->baseline.modelindex];
	ent->frame = ent->baseline.frame;
	ent->colormap = vid.colormap;
	ent->sourcecolormap = vid.colormap;
	ent->skinnum = ent->baseline.skin;
	ent->scale = ent->baseline.scale;
	ent->drawflags = ent->baseline.drawflags;
	ent->abslight = ent->baseline.abslight;
	ent->alpha = ent->baseline.alpha;
	VectorCopy (ent->baseline.origin, ent->origin);
	VectorCopy (ent->baseline.angles, ent->angles);
	if (ent->model && cl.worldmodel)
		R_AddEfrags (ent);
}

static void HWCL_ParseStaticSound (void)
{
	vec3_t origin;
	int sound_num;
	int volume;
	int attenuation;

	origin[0] = MSG_ReadCoord ();
	origin[1] = MSG_ReadCoord ();
	origin[2] = MSG_ReadCoord ();
	sound_num = MSG_ReadByte ();
	volume = MSG_ReadByte ();
	attenuation = MSG_ReadByte ();
	if (!msg_badread && sound_num > 0 && sound_num < MAX_SOUNDS &&
			cl.sound_precache[sound_num])
		S_StaticSound (cl.sound_precache[sound_num], origin, volume / 255.0f,
				attenuation / 32.0f);
}

static void HWCL_ParsePlaque (void)
{
	int index = MSG_ReadShort ();

	if (index > 0 && index <= host_string_count)
		SCR_SetPlaqueMessage (Host_GetString (index - 1));
	else
		SCR_SetPlaqueMessage ("");
}

static void HWCL_ParseParticleExplosion (void)
{
	vec3_t origin;
	int color;
	int radius;
	int counter;

	origin[0] = MSG_ReadCoord ();
	origin[1] = MSG_ReadCoord ();
	origin[2] = MSG_ReadCoord ();
	color = MSG_ReadShort ();
	radius = MSG_ReadShort ();
	counter = MSG_ReadShort ();
	if (!msg_badread)
		R_ColoredParticleExplosion (origin, color, radius, counter);
}

static void HWCL_SkipCoords (int count)
{
	int i;

	for (i = 0; i < count; i++)
		MSG_ReadCoord ();
}

static void HWCL_ReadCoords (vec3_t coords)
{
	int i;

	for (i = 0; i < 3; i++)
		coords[i] = MSG_ReadCoord ();
}

static void HWCL_SkipAngles (int count)
{
	int i;

	for (i = 0; i < count; i++)
		MSG_ReadAngle ();
}

static void HWCL_SkipFloats (int count)
{
	int i;

	for (i = 0; i < count; i++)
		MSG_ReadFloat ();
}

static void HWCL_ParseParticle (void)
{
	vec3_t origin, direction;
	int count, color;
	int i;

	HWCL_ReadCoords (origin);
	for (i = 0; i < 3; i++)
		direction[i] = MSG_ReadChar () * (1.0f / 16.0f);
	count = MSG_ReadByte ();
	color = MSG_ReadByte ();
	if (!msg_badread)
		R_RunParticleEffect (origin, direction, color,
				count == 255 ? 1024 : count);
}

static void HWCL_ParseParticle2 (void)
{
	vec3_t origin, dmin, dmax;
	int color, count;
	ptype_t effect;
	int i;

	HWCL_ReadCoords (origin);
	for (i = 0; i < 3; i++)
		dmin[i] = MSG_ReadFloat ();
	for (i = 0; i < 3; i++)
		dmax[i] = MSG_ReadFloat ();
	color = MSG_ReadShort ();
	count = MSG_ReadByte ();
	effect = HW_H2ParticleMap (MSG_ReadByte ());
	if (!msg_badread)
		R_RunParticleEffect2 (origin, dmin, dmax, color, effect, count);
}

static void HWCL_ParseParticle3 (void)
{
	vec3_t origin, box;
	int color, count;
	ptype_t effect;
	int i;

	HWCL_ReadCoords (origin);
	for (i = 0; i < 3; i++)
		box[i] = MSG_ReadByte ();
	color = MSG_ReadShort ();
	count = MSG_ReadByte ();
	effect = HW_H2ParticleMap (MSG_ReadByte ());
	if (!msg_badread)
		R_RunParticleEffect3 (origin, box, color, effect, count);
}

static void HWCL_ParseParticle4 (void)
{
	vec3_t origin;
	float radius;
	int color, count;
	ptype_t effect;

	HWCL_ReadCoords (origin);
	radius = MSG_ReadByte ();
	color = MSG_ReadShort ();
	count = MSG_ReadByte ();
	effect = HW_H2ParticleMap (MSG_ReadByte ());
	if (!msg_badread)
		R_RunParticleEffect4 (origin, radius, color, effect, count);
}

static void HWCL_ParseRainEffect (void)
{
	vec3_t origin, size;
	int x_dir, y_dir, color, count;

	HWCL_ReadCoords (origin);
	HWCL_ReadCoords (size);
	x_dir = MSG_ReadAngle ();
	y_dir = MSG_ReadAngle ();
	color = MSG_ReadShort ();
	count = MSG_ReadShort ();
	if (!msg_badread)
	{
		/* HexenWorld's svc_raineffect has no Z direction.  Zero retains the
		 * maintained renderer's stock random 256-955 unit fall speed. */
		R_RainEffect (origin, size, x_dir, y_dir, 0, color, count);
	}
}

#include "cl_hw_projectiles.inc"

/* The original HexenWorld client's FindState, for the temp entities that
 * name an entity: where is entity n in the latest packet?  Players are
 * 1..HWCL_MAX_CLIENTS, and the local one is wherever prediction put it, as
 * FindState returned cl.simorg.  One difference: FindState answered for any
 * player slot, active or not; an empty slot has no position worth
 * answering with, so it is "not found" here.  The caller range-checks n. */
static qboolean HWCL_EntityStateOrigin (int ent, vec3_t origin)
{
	const hwcl_entity_state_t *state;

	if (ent <= HWCL_MAX_CLIENTS)
	{
		if (ent == hwcl_playernum + 1 && hwcl_predicted_valid)
		{
			VectorCopy (hwcl_predicted_origin, origin);
			return true;
		}
		state = &hwcl_server_state.players[ent - 1];
	}
	else
		state = &hwcl_server_state.entities[ent];
	if (!state->active)
		return false;
	VectorCopy (state->origin, origin);
	return true;
}

#include "cl_hw_tent.inc"

static qmodel_t *HWCL_PrecacheModelNamed (const char *name)
{
	int i;

	for (i = 1; i < hwcl_model_count; i++)
	{
		if (!q_strcasecmp (hwcl_model_names[i], name))
			return cl.model_precache[i];
	}
	return NULL;
}

/* cl_muzzle_hw (#574): each server message's pooled flyers go to
 * cl_muzzle.c once, missiles first, which follows each from one message to
 * the next and may draw our own new one from the gun.  Nothing happens with
 * the cvar 0. */
static unsigned int hwcl_packed_serial, hwcl_packed_handed;

static void HWCL_PackedMuzzle (qmodel_t *const *raven_models, qmodel_t *const *missile_models)
{
	mz_hwpooled_t pooled[HWCL_MAX_PACKED_MISSILES + HWCL_MAX_PACKED_RAVENS];
	int i, n = 0;

	if (hwcl_packed_handed == hwcl_packed_serial)
		return;
	hwcl_packed_handed = hwcl_packed_serial;
	for (i = 0; i < hwcl_num_packed_missiles; i++, n++)
	{
		VectorCopy (hwcl_packed_missiles[i].origin, pooled[n].origin);
		pooled[n].nails = 0;
		pooled[n].type = hwcl_packed_missiles[i].type;
		pooled[n].model = missile_models[hwcl_packed_missiles[i].type == 1 ? 0 : 1];
	}
	for (i = 0; i < hwcl_num_packed_ravens; i++, n++)
	{
		VectorCopy (hwcl_packed_ravens[i].origin, pooled[n].origin);
		pooled[n].nails = 1;
		pooled[n].type = hwcl_packed_ravens[i].model;
		pooled[n].model = raven_models[hwcl_packed_ravens[i].model];
	}
	CL_Muzzle_HWPool (pooled, n);
}

void HWCL_LinkPackedProjectiles (void)
{
	static entity_t entities[HWCL_MAX_PACKED_RAVENS + HWCL_MAX_PACKED_MISSILES];
	static vec3_t missilestar_angles;
	qmodel_t *raven_models[2];
	qmodel_t *missile_models[2];
	entity_t *ent;
	int entity_count = 0;
	int i, model;

	raven_models[HWCL_RAVEN_MODEL] = HWCL_PrecacheModelNamed ("models/ravproj.mdl");
	raven_models[HWCL_RAVEN2_MODEL] = HWCL_PrecacheModelNamed ("models/vindsht1.mdl");
	missile_models[0] = HWCL_PrecacheModelNamed ("models/ball.mdl");
	missile_models[1] = HWCL_PrecacheModelNamed ("models/newmmis.mdl");

	missilestar_angles[1] += host_frametime * 300.0f;
	missilestar_angles[2] += host_frametime * 400.0f;
	HWCL_PackedMuzzle (raven_models, missile_models);

	for (i = 0; i < hwcl_num_packed_ravens; i++)
	{
		model = hwcl_packed_ravens[i].model;
		if (!raven_models[model])
			continue;
		if (cl_numvisedicts == MAX_VISEDICTS)
			break;
		ent = &entities[entity_count++];
		memset (ent, 0, sizeof(*ent));
		ent->model = raven_models[model];
		ent->colormap = vid.colormap;
		ent->frame = hwcl_packed_ravens[i].frame;
		VectorCopy (hwcl_packed_ravens[i].origin, ent->origin);
		VectorCopy (hwcl_packed_ravens[i].angles, ent->angles);
		CL_Muzzle_HWPoolSlide (hwcl_num_packed_missiles + i, ent);
		cl_visedicts[cl_numvisedicts++] = ent;
	}

	for (i = 0; i < hwcl_num_packed_missiles; i++)
	{
		/* Type 1 is the ice-mace ball; every other server type historically
		 * uses the spinning missile star. */
		model = hwcl_packed_missiles[i].type == 1 ? 0 : 1;
		if (!missile_models[model])
			continue;
		if (cl_numvisedicts == MAX_VISEDICTS)
			break;
		ent = &entities[entity_count++];
		memset (ent, 0, sizeof(*ent));
		ent->model = missile_models[model];
		ent->colormap = vid.colormap;
		ent->scale = model == 0 ? 10 : 50;
		ent->drawflags = SCALE_TYPE_UNIFORM | SCALE_ORIGIN_CENTER;
		VectorCopy (hwcl_packed_missiles[i].origin, ent->origin);
		if (model == 1)
			VectorCopy (missilestar_angles, ent->angles);
		CL_Muzzle_HWPoolSlide (i, ent);
		if (rand() % 10 < 3)
		{
			/* The legacy client passed the not-yet-filled temporary entity's
			 * stale origin here.  Particles belong at the drawn projectile:
			 * the decoded one, or where cl_muzzle_hw slides it. */
			R_RunParticleEffect4 (ent->origin, 7,
					148 + (rand() % 11), pt_grav, 10 + (rand() % 10));
		}
		cl_visedicts[cl_numvisedicts++] = ent;
	}
}

static const char *HWCL_InfoValue (const char *info, const char *key)
{
	static char value[512];
	char current[512];
	const char *p = info;
	int i;

	if (*p == '\\')
		p++;
	while (*p)
	{
		i = 0;
		while (*p && *p != '\\' && i < (int)sizeof(current) - 1)
			current[i++] = *p++;
		current[i] = 0;
		if (*p == '\\')
			p++;
		i = 0;
		while (*p && *p != '\\' && i < (int)sizeof(value) - 1)
			value[i++] = *p++;
		value[i] = 0;
		if (!strcmp (current, key))
			return value;
		if (*p == '\\')
			p++;
	}
	return "";
}

static void HWCL_ApplyPlayerPresentation (int slot, entity_t *ent)
{
	hwcl_player_presentation_t *presentation;

	if (slot < 0 || slot >= HWCL_MAX_CLIENTS || !cl.scores)
		return;
	presentation = &hwcl_player_presentation[slot];
	/* A playerinfo may precede that slot's userinfo on a lossy signon.  Give
	 * the renderer a translated paladin fallback instead of an uninitialised
	 * player texture until the authoritative metadata arrives. */
	if (!presentation->playerclass)
	{
		presentation->playerclass = 1;
		presentation->translation_dirty = true;
	}
	cl.scores[slot].colors = (presentation->topcolor << 4) |
		presentation->bottomcolor;
	cl.scores[slot].playerclass = (float)presentation->playerclass;
	/* The software renderer consumes this palette translation; GL uses the
	 * distinct pointer as the cue to bind playertextures[slot]. */
	ent->colormap = ent->sourcecolormap = cl.scores[slot].translations;
	if (presentation->translation_dirty && ent->model)
	{
		CL_NewTranslation (slot);
		presentation->translation_dirty = false;
	}
}

static void HWCL_SetPlayerClass (int slot, int playerclass)
{
	hwcl_player_presentation_t *presentation;

	if (slot < 0 || slot >= HWCL_MAX_CLIENTS)
		return;
	presentation = &hwcl_player_presentation[slot];
	playerclass = HWCL_ClampPlayerClass (playerclass);
	if (presentation->playerclass != playerclass)
	{
		presentation->playerclass = playerclass;
		presentation->translation_dirty = true;
	}
	hwcl_server_state.playerclass[slot] = playerclass;
	if (cl.scores)
		cl.scores[slot].playerclass = (float)playerclass;
}

static void HWCL_UpdatePlayerPresentation (int slot, const char *userinfo)
{
	hwcl_player_presentation_t *presentation;
	char skin[512];
	int playerclass, topcolor, bottomcolor;

	if (slot < 0 || slot >= HWCL_MAX_CLIENTS)
		return;
	/* HWCL_InfoValue owns one scratch buffer, so copy/convert each value before
	 * asking for the next one. */
	q_strlcpy (skin, HWCL_InfoValue (userinfo, "skin"), sizeof(skin));
	playerclass = atoi (HWCL_InfoValue (userinfo, "playerclass"));
	topcolor = atoi (HWCL_InfoValue (userinfo, "topcolor"));
	bottomcolor = atoi (HWCL_InfoValue (userinfo, "bottomcolor"));
	HWCL_SetPlayerPresentation (slot, skin, playerclass, topcolor, bottomcolor);
	presentation = &hwcl_player_presentation[slot];
	hwcl_server_state.playerclass[slot] = presentation->playerclass;
	if (cl.scores)
	{
		cl.scores[slot].colors = (presentation->topcolor << 4) |
			presentation->bottomcolor;
		cl.scores[slot].playerclass = (float)presentation->playerclass;
	}
	/* A userinfo update can arrive after the player's first playerinfo. */
	HWCL_ApplyPlayerPresentation (slot, &cl_entities[slot + 1]);
}

static void HWCL_ParseDamage (void)
{
	/* HexenWorld's svc_damage payload is the maintained parser's armor,
	 * blood, and inflictor-origin shape.  Keeping it on that path also
	 * retains the HUD flash, view kick, and controller feedback. */
	V_ParseDamage ();
}

static void HWCL_ParseMuzzleFlash (void)
{
	const hwcl_entity_state_t *state;
	vec3_t forward, right, up;
	dlight_t *dl;
	int entitynum = MSG_ReadShort ();

	if (msg_badread || entitynum < 1 || entitynum >= HWCL_MAX_ENTITIES)
		return;
	state = entitynum <= HWCL_MAX_CLIENTS ?
		&hwcl_server_state.players[entitynum - 1] :
		&hwcl_server_state.entities[entitynum];
	if (!state->active)
		return;

	/* svc_muzzleflash is an event, not a persistent entity effect.  Do not
	 * put EF_MUZZLEFLASH in the retained state: the next player update may
	 * omit it, or a packet gap could leave the light on indefinitely. */
#ifdef GLQUAKE
	R_AliasMuzzleFlash (entitynum, true);
#endif
	dl = CL_AllocDlight (entitynum);
	VectorCopy (state->origin, dl->origin);
	if (entitynum == cl.viewentity)
		AngleVectors (cl.viewangles, forward, right, up);
	else
		AngleVectors (cl_entities[entitynum].angles, forward, right, up);
	VectorMA (dl->origin, 18, forward, dl->origin);
	dl->radius = 200 + (rand () & 31);
	dl->minlight = 32;
	dl->die = cl.time + 0.1;
	dl->color[0] = 0.2;
	dl->color[1] = 0.1;
	dl->color[2] = 0.05;
	dl->color[3] = 0.7;
}

static int HWCL_ClampModelFrame (qmodel_t *model, int frame)
{
	if (model && model->numframes > 0 &&
			(frame < 0 || frame >= model->numframes))
		return 0;
	return frame;
}

static void HWCL_ApplyViewModel (const hwcl_entity_state_t *state)
{
	int modelindex = hwcl_server_state.stats[STAT_WEAPON];
	qmodel_t *model = NULL;

	if (modelindex > 0 && modelindex < MAX_MODELS)
		model = cl.model_precache[modelindex];
	if (cl.viewent.model != model)
		cl.viewent.lerpflags |= LERP_RESETANIM;
	cl.viewent.model = model;
	/* HexenWorld mods can change the weapon model and weaponframe on separate
	 * reliable/unreliable paths.  Siege in particular can momentarily pair
	 * models/crossbow.mdl with paladin weapon frames in the 40s/50s; clamp here
	 * so the renderer does not emit a "no such frame" line every draw. */
	cl.viewent.frame = HWCL_ClampModelFrame (model, state->weaponframe);
	cl.viewent.effects = state->effects;
	cl.viewent.scale = state->scale;
	cl.viewent.drawflags = state->drawflags | hwcl_view_drawflags;
	cl.viewent.abslight = state->abslight;
}

/* CE_* wire numbers and the effect readers. */
#include "cl_hw_effects.inc"


static qmodel_t *HWCL_ModelForEntity (const hwcl_entity_state_t *state,
		qboolean player)
{
	int playerclass;

	if (state->modelindex > 0 && state->modelindex < MAX_MODELS)
		return cl.model_precache[state->modelindex];
	if (!player)
		return NULL;

	playerclass = HWCL_ClampPlayerClass (
		hwcl_player_presentation[state - hwcl_server_state.players].playerclass);
	return player_models[playerclass - 1];
}

static void HWCL_CopyEntity (int entitynum, const hwcl_entity_state_t *state,
		qboolean player, qboolean new_update)
{
	entity_t *ent = &cl_entities[entitynum];
	qmodel_t *model;
	qboolean was_on;
	qboolean model_changed;
	qboolean reset;

	model = HWCL_ModelForEntity (state, player);
	was_on = (ent->baseline.flags & BE_ON) != 0;
	model_changed = ent->model != model;
	if (model_changed && ent->efrag)
		R_RemoveEfrags (ent);
	reset = !was_on || model_changed;
	if (reset)
		ent->forcelink = true;

	ent->baseline.flags = BE_ON;
	ent->baseline.modelindex = state->modelindex;
	ent->baseline.frame = state->frame;
	ent->baseline.colormap = state->colormap;
	ent->baseline.skin = state->skinnum;
	ent->baseline.effects = state->effects;
	ent->baseline.scale = state->scale;
	ent->baseline.drawflags = state->drawflags;
	ent->baseline.abslight = state->abslight;
	ent->baseline.alpha = (byte)state->alpha;

	HWCL_ClockPushSample (ent->msg_origins, state->origin, was_on && new_update, reset);
	HWCL_ClockPushSample (ent->msg_angles, state->angles, was_on && new_update, reset);
	ent->msgtime = cl.mtime[0];
	ent->model = model;
	ent->frame = HWCL_ClampModelFrame (model, state->frame);
	if (player)
	{
		int slot = entitynum - 1;

		/* A different model changes the alias-skin dimensions used to build
		 * the GL translation, even when userinfo did not change. */
		if (model_changed)
			hwcl_player_presentation[slot].translation_dirty = true;
		HWCL_ApplyPlayerPresentation (slot, ent);
	}
	else
	{
		ent->colormap = vid.colormap;
		ent->sourcecolormap = vid.colormap;
	}
	ent->skinnum = state->skinnum;
	ent->effects = state->effects;
	ent->scale = state->scale;
	ent->drawflags = state->drawflags;
	ent->abslight = state->abslight;
	ent->alpha = (byte)state->alpha;

	if (model_changed && model && cl.worldmodel)
		R_AddEfrags (ent);
	/* cl_muzzle_hw (#574): a slot first seen, or reused for another model,
	 * holds a new entity, maybe our own shot.  Nothing with the cvar 0. */
	if (reset && !player)
		CL_Muzzle_NewHWEntity (entitynum);
}

static void HWCL_ClearEntity (int entitynum)
{
	entity_t *ent = &cl_entities[entitynum];

	if (ent->efrag)
		R_RemoveEfrags (ent);
	memset (ent, 0, sizeof(*ent));
}

void HWCL_ApplyState (void)
{
	const hwcl_entity_state_t *state;
	int i;
	int highest = 0;
	int viewentity;
	qboolean new_update;

	/* Legacy HW kicks are one-shot svc events, so reproduce the original
	 * client's per-frame recovery rather than leaving a received kick in the
	 * maintained clientdata punchangle forever. */
	V_DecayPunchAngle ();

	/* cl.time is advanced by CL_AdvanceTime only; cl.mtime moves here, once
	 * per received entity update, and HWCL_LerpPoint reads both without
	 * writing either back.  See cl_hw_clock.inc.  #308. */
	new_update = HWCL_ClockLatch (&hwcl_server_state.clock, cl.mtime);

	for (i = 0; i < MAX_CL_STATS; i++)
		cl.stats[i] = hwcl_server_state.stats[i];

	for (i = 1; i < HWCL_MAX_ENTITIES; i++)
	{
		if (i <= HWCL_MAX_CLIENTS)
		{
			int slot = i - 1;
			state = &hwcl_server_state.players[slot];
			if (state->active && !hwcl_players_seen[slot])
			{
				hwcl_players_seen[slot] = true;
				Con_DPrintf ("HexenWorld player %d spawned.\n", slot);
			}
		}
		else
			state = &hwcl_server_state.entities[i];

		if (state->active)
		{
			HWCL_CopyEntity (i, state, i <= HWCL_MAX_CLIENTS, new_update);
			highest = i;
		}
		else if (cl_entities[i].baseline.flags & BE_ON)
			HWCL_ClearEntity (i);
	}

	viewentity = hwcl_server_state.viewentity;
	if (viewentity < 1 || viewentity >= HWCL_MAX_ENTITIES)
		viewentity = hwcl_playernum + 1;
	cl.viewentity = viewentity;
	if (viewentity <= HWCL_MAX_CLIENTS)
	{
		state = &hwcl_server_state.players[viewentity - 1];
		VectorCopy (state->velocity, cl.velocity);
		cl.stats[STAT_WEAPONFRAME] = state->weaponframe;
		/* Keep all viewmodel state separate from player-origin prediction:
		 * prediction owns only cl_entities[viewentity]'s position and velocity,
		 * while these values always come from the last authoritative player
		 * record.  This lets weapon animation continue while movement predicts. */
		HWCL_ApplyViewModel (state);
		/* HW origins are feet, and view height is implied by player flags,
		 * not H2's SU_VIEWHEIGHT. Match the original HW client's camera.
		 * Spectators have no PF_DEAD/PF_CROUCH player payload, and always use
		 * the normal eye height. */
		cl.viewheight = hwcl_spectator ? 50 :
			(hwcl_local_crouched ? 24 : (hwcl_local_dead ? 8 : 50));
	}

	/* _Host_Frame calls CL_SendCmd -- and so HWCL_PredictUsercmd -- before
	 * CL_ReadFromServer, so the HWCL_CopyEntity pass above has just written
	 * the server's origin over the predicted one.  Re-apply it here, last,
	 * or prediction has no effect on what is drawn at all. */
	HWCL_PredictFrame ();
	if (hwcl_predicted_valid && viewentity == hwcl_playernum + 1)
	{
		entity_t *pent = &cl_entities[viewentity];

		/* Both ends: the predicted origin is already this frame's answer,
		 * and lerping it against the last server update would drag the
		 * camera back by up to one update interval. */
		VectorCopy (hwcl_predicted_origin, pent->msg_origins[0]);
		VectorCopy (hwcl_predicted_origin, pent->msg_origins[1]);
		VectorCopy (hwcl_predicted_origin, pent->baseline.origin);
		VectorCopy (hwcl_predicted_velocity, cl.velocity);
		cl.onground = hwcl_predicted_onground;
	}
	HWCL_PredictTrace ();

	cl.num_entities = highest + 1;
	if (cl.num_entities < 1)
		cl.num_entities = 1;
	/* the new packet entities judged, with the whole message in */
	CL_Muzzle_HWEntities ();
}

float HWCL_LerpPoint (void)
{
	return HWCL_ClockLerpFrac (cl.time, cl.mtime, cl_nolerp.integer != 0);
}

static void HWCL_ParseInventoryUpdate (void)
{
	unsigned int sc1 = 0;
	unsigned int sc2 = 0;
	int groups;

	groups = MSG_ReadByte ();
	if (groups & 1) sc1 |= (unsigned int)MSG_ReadByte ();
	if (groups & 2) sc1 |= (unsigned int)MSG_ReadByte () << 8;
	if (groups & 4) sc1 |= (unsigned int)MSG_ReadByte () << 16;
	if (groups & 8) sc1 |= (unsigned int)MSG_ReadByte () << 24;
	if (groups & 16) sc2 |= (unsigned int)MSG_ReadByte ();
	if (groups & 32) sc2 |= (unsigned int)MSG_ReadByte () << 8;
	if (groups & 64) sc2 |= (unsigned int)MSG_ReadByte () << 16;
	if (groups & 128) sc2 |= (unsigned int)MSG_ReadByte () << 24;

	/* These fields drive both the HUD and view code. Discarding health leaves
	 * the live player at zero HP and V_CalcViewRoll tilts the camera 80 degrees. */
	if (sc1 & (1u << 0)) cl.v.health = MSG_ReadShort ();
	if (sc1 & (1u << 1)) cl.v.level = MSG_ReadByte ();
	if (sc1 & (1u << 2)) cl.v.intelligence = MSG_ReadByte ();
	if (sc1 & (1u << 3)) cl.v.wisdom = MSG_ReadByte ();
	if (sc1 & (1u << 4)) cl.v.strength = MSG_ReadByte ();
	if (sc1 & (1u << 5)) cl.v.dexterity = MSG_ReadByte ();
	/* Bit 6 is SC1_TELEPORT_TIME, with no payload.  hwsv queues it on the
	 * reliable stream every frame the player's .teleport_time is ahead, and
	 * while it is PM_AirMove ignores the move keys (after a teleporter, a
	 * water jump, a freeze).  The value itself is never sent, so this holds
	 * the lock for 2 s, as Raven's client did, and HWCL_Frame ends it early
	 * at the first reliable message that comes without the bit: one built
	 * while the lock was on always has it.  The reliable part leads the
	 * packet, so the svc_playerinfo after it acks with this settled.
	 * GitHub #652. */
	if (sc1 & (1u << 6))
		hwcl_teleport_until = realtime + HWCL_PRED_TELEPORT_HOLD;
	if (sc1 & (1u << 7)) cl.v.bluemana = MSG_ReadByte ();
	if (sc1 & (1u << 8)) cl.v.greenmana = MSG_ReadByte ();
	if (sc1 & (1u << 9)) cl.v.experience = MSG_ReadLong ();
	if (sc1 & (1u << 10)) cl.v.cnt_torch = MSG_ReadByte ();
	if (sc1 & (1u << 11)) cl.v.cnt_h_boost = MSG_ReadByte ();
	if (sc1 & (1u << 12)) cl.v.cnt_sh_boost = MSG_ReadByte ();
	if (sc1 & (1u << 13)) cl.v.cnt_mana_boost = MSG_ReadByte ();
	if (sc1 & (1u << 14)) cl.v.cnt_teleport = MSG_ReadByte ();
	if (sc1 & (1u << 15)) cl.v.cnt_tome = MSG_ReadByte ();
	if (sc1 & (1u << 16)) cl.v.cnt_summon = MSG_ReadByte ();
	if (sc1 & (1u << 17)) cl.v.cnt_invisibility = MSG_ReadByte ();
	if (sc1 & (1u << 18)) cl.v.cnt_glyph = MSG_ReadByte ();
	if (sc1 & (1u << 19)) cl.v.cnt_haste = MSG_ReadByte ();
	if (sc1 & (1u << 20)) cl.v.cnt_blast = MSG_ReadByte ();
	if (sc1 & (1u << 21)) cl.v.cnt_polymorph = MSG_ReadByte ();
	if (sc1 & (1u << 22)) cl.v.cnt_flight = MSG_ReadByte ();
	if (sc1 & (1u << 23)) cl.v.cnt_cubeofforce = MSG_ReadByte ();
	if (sc1 & (1u << 24)) cl.v.cnt_invincibility = MSG_ReadByte ();
	if (sc1 & (1u << 25)) cl.v.artifact_active = MSG_ReadByte ();
	if (sc1 & (1u << 26)) cl.v.artifact_low = MSG_ReadByte ();
	if (sc1 & (1u << 27)) cl.v.movetype = hwcl_local_movetype = MSG_ReadByte ();
	if (sc1 & (1u << 28)) cl.v.cameramode = MSG_ReadByte ();
	if (sc1 & (1u << 29)) cl.v.hasted = hwcl_local_hasted = MSG_ReadFloat ();
	if (sc1 & (1u << 30)) cl.v.inventory = MSG_ReadByte ();
	if (sc1 & (1u << 31)) cl.v.rings_active = MSG_ReadByte ();

	if (sc2 & (1u << 0)) cl.v.rings_low = MSG_ReadByte ();
	if (sc2 & (1u << 1)) cl.v.armor_amulet = MSG_ReadByte ();
	if (sc2 & (1u << 2)) cl.v.armor_bracer = MSG_ReadByte ();
	if (sc2 & (1u << 3)) cl.v.armor_breastplate = MSG_ReadByte ();
	if (sc2 & (1u << 4)) cl.v.armor_helmet = MSG_ReadByte ();
	if (sc2 & (1u << 5)) cl.v.ring_flight = MSG_ReadByte ();
	if (sc2 & (1u << 6)) cl.v.ring_water = MSG_ReadByte ();
	if (sc2 & (1u << 7)) cl.v.ring_turning = MSG_ReadByte ();
	if (sc2 & (1u << 8)) cl.v.ring_regeneration = MSG_ReadByte ();
	/* Bits 9 and 10 are declared but not serialized by this server. */
	if (sc2 & (1u << 11)) MSG_ReadString (); /* puzzle_inv1 */
	if (sc2 & (1u << 12)) MSG_ReadString (); /* puzzle_inv2 */
	if (sc2 & (1u << 13)) MSG_ReadString (); /* puzzle_inv3 */
	if (sc2 & (1u << 14)) MSG_ReadString (); /* puzzle_inv4 */
	if (sc2 & (1u << 15)) MSG_ReadString (); /* puzzle_inv5 */
	if (sc2 & (1u << 16)) MSG_ReadString (); /* puzzle_inv6 */
	if (sc2 & (1u << 17)) MSG_ReadString (); /* puzzle_inv7 */
	if (sc2 & (1u << 18)) MSG_ReadString (); /* puzzle_inv8 */
	if (sc2 & (1u << 19)) cl.v.max_health = MSG_ReadShort ();
	if (sc2 & (1u << 20)) cl.v.max_mana = MSG_ReadByte ();
	if (sc2 & (1u << 21)) cl.v.flags = MSG_ReadFloat ();
	Sbar_Changed ();
	SB_InvChanged ();
}

static void HWCL_LocalPredFlags (hwcl_pred_flags_t *flags)
{
	flags->dead = hwcl_local_dead;
	flags->crouched = hwcl_local_crouched;
	flags->spectator = hwcl_spectator;
	flags->movetype = hwcl_local_movetype;
	/* hasted multiplies maxspeed, so it is 1 and never 0 when unset. */
	flags->hasted = (hwcl_local_hasted > 0) ? hwcl_local_hasted : 1.0f;
	flags->teleported = realtime < hwcl_teleport_until;
}

static void HWCL_ParsePlayerInfo (void)
{
	hwcl_entity_state_t discard = {0};
	hwcl_entity_state_t *state;
	int flags;
	int playernum;
	int i;

	playernum = MSG_ReadByte ();
	state = playernum >= 0 && playernum < HWCL_MAX_CLIENTS ?
		&hwcl_server_state.players[playernum] : &discard;
	flags = (unsigned short)MSG_ReadShort ();
	state->active = true;
	state->playerflags = flags;
	for (i = 0; i < 3; i++)
		state->origin[i] = MSG_ReadCoord ();
	state->frame = MSG_ReadByte ();
	/* PF_DEAD and PF_CROUCH carry no payload, but PlayerMove needs both:
	 * dead stops movement input and crouched selects the short hull. */
	if (playernum == hwcl_playernum)
	{
		hwcl_local_dead = (flags & (1 << 9)) != 0;
		hwcl_local_crouched = (flags & (1 << 10)) != 0;
	}
	if (flags & (1 << 0)) MSG_ReadByte (); /* msec */
	if (flags & (1 << 1)) HWCL_SkipUsercmd ();
	for (i = 0; i < 3; i++)
	{
		if (flags & (1 << (2 + i)))
			state->velocity[i] = MSG_ReadShort ();
		else
			state->velocity[i] = 0;
	}
	if (flags & (1 << 5)) state->modelindex = MSG_ReadShort ();
	if (flags & (1 << 6)) state->skinnum = MSG_ReadByte ();
	if (flags & (1 << 7)) state->effects = MSG_ReadByte ();
	else state->effects = 0;
	if (flags & (1 << 11)) state->effects |= MSG_ReadByte () << 8;
	if (flags & (1 << 8)) state->weaponframe = MSG_ReadByte ();
	else state->weaponframe = 0;
	if (flags & (1 << 12)) state->drawflags = MSG_ReadByte ();
	else state->drawflags = 0;
	if (flags & (1 << 13)) state->scale = MSG_ReadByte ();
	else state->scale = 0;
	if (flags & (1 << 14)) state->abslight = MSG_ReadByte ();
	else state->abslight = 0;
	if (flags & (1 << 15)) MSG_ReadShort (); /* weapon-channel sound */

	if (playernum == hwcl_playernum && !msg_badread)
	{
		hwcl_pred_flags_t pflags;

		HWCL_LocalPredFlags (&pflags);
		HWCL_PredAck (&hwcl_pred, hwcl_netchan.incoming_acknowledged,
				state->origin, state->velocity, &pflags,
				hwcl_pmove_oldbuttons, realtime, HWCL_PRED_SNAP_DIST);
		if (hw_predict_trace.integer)
		{
			if (hwcl_pred.error_valid)
				Con_Printf ("hwpredack %.4f ack %d out %d err %.3f %.3f %.3f\n",
						realtime, hwcl_netchan.incoming_acknowledged,
						hwcl_netchan.outgoing_sequence,
						hwcl_pred.error[0], hwcl_pred.error[1],
						hwcl_pred.error[2]);
			else
				Con_Printf ("hwpredack %.4f ack %d out %d err none\n",
						realtime, hwcl_netchan.incoming_acknowledged,
						hwcl_netchan.outgoing_sequence);
		}
	}
}

/* The three HexenWorld print messages share the original client's handling:
 * PRINT_CHAT plays the talk sound and highlights the text.  Text arrives
 * raw, with no leading colour byte for Con_Printf to act on. */
#define HWCL_PRINT_CHAT	3
static void HWCL_Print (int level, const char *text)
{
	if (level == HWCL_PRINT_CHAT)
	{
		S_LocalSound ("misc/talk.wav");
		con_ormask = 256;
	}
	Con_Printf ("%s", text);
	con_ormask = 0;
}

static void HWCL_ParseServerMessage (void)
{
	int command;
	int level;
	const char *text;

	/* These compact records describe only the current network update.  Keep
	 * them out of cl_entities and replace the presentation set atomically per
	 * server message, as the original HexenWorld client did. */
	hwcl_num_packed_ravens = 0;
	hwcl_num_packed_missiles = 0;
	hwcl_packed_serial++;

	while (msg_readcount < hw_net_message.cursize)
	{
		command = MSG_ReadByte ();
		switch (command)
		{
		case HW_SVC_NOP:
			break;
		case HW_SVC_PRINT:
			level = MSG_ReadByte ();
			text = MSG_ReadString ();
			if (!msg_badread)
				HWCL_Print (level, text);
			break;
		case HW_SVC_DISCONNECT:
			Con_Printf ("HexenWorld server disconnected.\n");
			HWCL_Disconnect ();
			return;
		case HW_SVC_UPDATESTAT:
			command = MSG_ReadByte ();
			if (command >= 0 && command < MAX_CL_STATS)
				hwcl_server_state.stats[command] = MSG_ReadByte ();
			else
				MSG_ReadByte ();
			break;
		case HW_SVC_SETVIEW:
			hwcl_server_state.viewentity = MSG_ReadShort ();
			break;
		case HW_SVC_SERVERDATA:
			HWCL_ParseServerData ();
			break;
		case HW_SVC_TIME:
			/* A resync of the Siege timer, not of the clock: moving
			 * cl.mtime here is what froze cl.time at T+0.1.  #308. */
			HWCL_ClockServerTime (&hwcl_server_state.clock,
					MSG_ReadFloat (), cl.time);
			break;
		case HW_SVC_SETANGLE:
			hwcl_server_state.viewangles[0] = MSG_ReadAngle ();
			hwcl_server_state.viewangles[1] = MSG_ReadAngle ();
			hwcl_server_state.viewangles[2] = MSG_ReadAngle ();
			VectorCopy (hwcl_server_state.viewangles, cl.viewangles);
			CL_LatchFixAngle ();
			break;
		case HW_SVC_LIGHTSTYLE:
			{
				int style = MSG_ReadByte ();
				const char *map = MSG_ReadString ();
				if (style >= 0 && style < MAX_LIGHTSTYLES)
				{
					q_strlcpy (cl_lightstyle[style].map, map,
							sizeof(cl_lightstyle[style].map));
					cl_lightstyle[style].length = strlen (
						cl_lightstyle[style].map);
					CL_SetLightstyleLevels (&cl_lightstyle[style]);
				}
			}
			break;
		case HW_SVC_SOUND:
			HWCL_ParseSound ();
			break;
		case HW_SVC_UPDATEFRAGS:
			{
				int slot = MSG_ReadByte ();
				int frags = MSG_ReadShort ();
				if (slot >= 0 && slot < cl.maxclients && cl.scores)
					cl.scores[slot].frags = frags;
			}
			break;
		case HW_SVC_STOPSOUND:
			{
				int channel = MSG_ReadShort ();
				S_StopSound (channel >> 3, channel & 7);
			}
			break;
		case HW_SVC_PARTICLE:
			HWCL_ParseParticle ();
			break;
		case HW_SVC_DAMAGE:
			HWCL_ParseDamage ();
			break;
		case HW_SVC_SPAWNSTATIC:
			HWCL_ParseStatic ();
			break;
		case HW_SVC_SET_VIEW_TINT:
			cl.viewent.colorshade = MSG_ReadByte ();
			break;
		case HW_SVC_SET_VIEW_FLAGS:
			hwcl_view_drawflags |= MSG_ReadByte ();
			break;
		case HW_SVC_CLEAR_VIEW_FLAGS:
			hwcl_view_drawflags &= ~MSG_ReadByte ();
			break;
		case HW_SVC_START_EFFECT:
			if (!HWCL_ParseStartEffect ())
				return;
			break;
		case HW_SVC_END_EFFECT:
			command = MSG_ReadByte ();
			if (msg_badread)
				return;
			CL_EndHWEffect (command);
			break;
		case HW_SVC_CENTERPRINT:
			SCR_CenterPrint (MSG_ReadString ());
			break;
		case HW_SVC_KILLEDMONSTER:
		case HW_SVC_FOUNDSECRET:
		case HW_SVC_SELLSCREEN:
			break;
		case HW_SVC_SMALLKICK:
			V_SetPunchAngle (-2);
			break;
		case HW_SVC_BIGKICK:
			V_SetPunchAngle (-4);
			break;
		case HW_SVC_SPAWNSTATICSOUND:
			HWCL_ParseStaticSound ();
			break;
		case HW_SVC_INTERMISSION:
			HWCL_SkipCoords (3);
			HWCL_SkipAngles (3);
			break;
		case HW_SVC_FINALE:
			SCR_CenterPrint (MSG_ReadString ());
			break;
		case HW_SVC_CDTRACK:
			hwcl_server_state.cdtrack = MSG_ReadByte ();
			break;
		case HW_SVC_MIDI_NAME:
			q_strlcpy (hwcl_server_state.midi_name, MSG_ReadString (),
					sizeof(hwcl_server_state.midi_name));
			break;
		case HW_SVC_UPDATEPING:
			MSG_ReadByte ();
			MSG_ReadShort ();
			break;
		case HW_SVC_UPDATEENTERTIME:
			{
				int slot = MSG_ReadByte ();
				float entertime = MSG_ReadFloat ();
				if (slot >= 0 && slot < cl.maxclients && cl.scores)
					cl.scores[slot].entertime = entertime;
			}
			break;
		case HW_SVC_UPDATESTATLONG:
			command = MSG_ReadByte ();
			if (command >= 0 && command < MAX_CL_STATS)
				hwcl_server_state.stats[command] = MSG_ReadLong ();
			else
				MSG_ReadLong ();
			break;
		case HW_SVC_MUZZLEFLASH:
			HWCL_ParseMuzzleFlash ();
			break;
		case HW_SVC_UPDATEUSERINFO:
			{
				int slot = MSG_ReadByte ();
				int uid = MSG_ReadLong ();
				const char *userinfo = MSG_ReadString ();
				const char *name;
				(void)uid;
				if (slot >= 0 && slot < cl.maxclients && cl.scores)
				{
					name = HWCL_InfoValue (userinfo, "name");
					q_strlcpy (cl.scores[slot].name, name,
							sizeof(cl.scores[slot].name));
					HWCL_UpdatePlayerPresentation (slot, userinfo);
				}
			}
			break;
		case HW_SVC_DOWNLOAD:
			HWCL_ParseDownload ();
			break;
		case HW_SVC_PLAYERINFO:
			{
				int slot = hwcl_server_state.viewentity - 1;
				HWCL_ParsePlayerInfo ();
				if (slot >= 0 && slot < HWCL_MAX_CLIENTS &&
					hwcl_server_state.players[slot].active)
				{
					entity_t *ent = &cl_entities[cl.viewentity];
					const hwcl_entity_state_t *state =
						&hwcl_server_state.players[slot];
					VectorCopy (state->origin, ent->baseline.origin);
					ent->baseline.flags |= BE_ON;
				}
			}
			break;
		case HW_SVC_NAILS:
			HWCL_ParseNails ();
			break;
		case HW_SVC_PACKETENTITIES:
			HWCL_ParsePacketEntities (false);
			break;
		case HW_SVC_DELTAPACKETENTITIES:
			HWCL_ParsePacketEntities (true);
			break;
		case HW_SVC_CHOKECOUNT:
			hwcl_server_state.chokecount = MSG_ReadByte ();
			break;
		case HW_SVC_MAXSPEED:
			hwcl_server_state.maxspeed = MSG_ReadFloat ();
			movevars.maxspeed = hwcl_server_state.maxspeed;
			break;
		case HW_SVC_ENTGRAVITY:
			hwcl_server_state.entgravity = MSG_ReadFloat ();
			movevars.entgravity = hwcl_server_state.entgravity;
			break;
		case HW_SVC_PLAQUE:
			HWCL_ParsePlaque ();
			break;
		case HW_SVC_PARTICLE_EXPLOSION:
			HWCL_ParseParticleExplosion ();
			break;
		case HW_SVC_UPDATE_INV:
			HWCL_ParseInventoryUpdate ();
			break;
		case HW_SVC_PARTICLE2:
			HWCL_ParseParticle2 ();
			break;
		case HW_SVC_PARTICLE3:
			HWCL_ParseParticle3 ();
			break;
		case HW_SVC_PARTICLE4:
			HWCL_ParseParticle4 ();
			break;
		case HW_SVC_TURN_EFFECT:
			if (!HWCL_ParseTurnEffect ())
				return;
			break;
		case HW_SVC_UPDATE_EFFECT:
			if (!HWCL_ParseUpdateEffect ())
				return;
			break;
		case HW_SVC_MULTIEFFECT:
			if (!HWCL_ParseMultiEffect ())
				return;
			break;
		case HW_SVC_RAINEFFECT:
			HWCL_ParseRainEffect ();
			break;
		case HW_SVC_TEMP_ENTITY:
			if (!HWCL_ParseTempEntity ())
				return;
			break;
		case HW_SVC_PACKMISSILE:
			HWCL_ParsePackedMissiles ();
			break;
		case HW_SVC_TARGETUPDATE:
			MSG_ReadByte ();
			MSG_ReadByte ();
			MSG_ReadByte ();
			break;
		case HW_SVC_INDEXED_PRINT:
			level = MSG_ReadByte ();
			command = MSG_ReadShort (); /* strings.txt index, 1-based */
			if (!msg_badread && command > 0 && command <= host_string_count)
				HWCL_Print (level, Host_GetString (command - 1));
			break;
		case HW_SVC_NAME_PRINT:
			level = MSG_ReadByte ();
			command = MSG_ReadByte (); /* player slot */
			if (!msg_badread && cl.scores &&
			    command >= 0 && command < cl.maxclients)
				HWCL_Print (level, cl.scores[command].name);
			break;
		case HW_SVC_SOUND_UPDATE_POS:
			{
				vec3_t origin;
				int channel = MSG_ReadShort ();
				HWCL_ReadCoords (origin);
				if (!msg_badread)
					S_UpdateSoundPos (channel >> 3, channel & 7, origin);
			}
			break;
		case HW_SVC_UPDATE_PIV:
			hwcl_server_state.piv = MSG_ReadLong ();
			break;
		case HW_SVC_PLAYER_SOUND:
			{
				vec3_t origin;
				int slot = MSG_ReadByte ();
				int sound_num;
				HWCL_ReadCoords (origin);
				sound_num = MSG_ReadShort ();
				if (!msg_badread && slot >= 0 && slot < cl.maxclients &&
						sound_num > 0 && sound_num < MAX_SOUNDS &&
						cl.sound_precache[sound_num])
					S_StartSound (slot + 1, 2, cl.sound_precache[sound_num],
							origin, 1.0f, 1.0f);
			}
			break;
		case HW_SVC_UPDATEPCLASS:
			{
				int slot = MSG_ReadByte ();
				int packed = MSG_ReadByte ();
				if (slot >= 0 && slot < HWCL_MAX_CLIENTS && cl.scores)
				{
					HWCL_SetPlayerClass (slot, (packed >> 5) & 7);
					hwcl_server_state.playerlevel[slot] = packed & 31;
					HWCL_ApplyPlayerPresentation (slot, &cl_entities[slot + 1]);
				}
			}
			break;
		case HW_SVC_HASKEY:
		case HW_SVC_NONEHASKEY:
		case HW_SVC_ISDOC:
		case HW_SVC_NODOC:
			MSG_ReadByte ();
			MSG_ReadByte ();
			break;
		case HW_SVC_PLAYERSKIPPED:
			MSG_ReadByte ();
			break;
		case HW_SVC_UPDATEDMINFO:
			MSG_ReadByte ();
			MSG_ReadShort ();
			MSG_ReadByte ();
			break;
		case HW_SVC_UPDATESIEGEINFO:
			MSG_ReadByte ();
			MSG_ReadByte ();
			break;
		case HW_SVC_UPDATESIEGETEAM:
		case HW_SVC_UPDATESIEGELOSSES:
			MSG_ReadByte ();
			MSG_ReadByte ();
			break;
		case HW_SVC_SOUNDLIST:
			HWCL_ParsePrecacheList (false);
			break;
		case HW_SVC_MODELLIST:
			HWCL_ParsePrecacheList (true);
			break;
		case HW_SVC_SPAWNBASELINE:
			HWCL_ParseBaseline ();
			break;
		case HW_SVC_STUFFTEXT:
			text = MSG_ReadString ();
			if (!msg_badread)
			{
				Con_DPrintf ("HexenWorld server command: %s", text);
				/* This is a server-directed signon request, not console text: the
				 * Hexen II command buffer uses a different transport.  Restrict it
				 * to the three documented handshake commands. */
				if (!q_strncasecmp (text, "cmd prespawn ", 13) ||
					!q_strncasecmp (text, "cmd spawn ", 10) ||
					!q_strncasecmp (text, "cmd begin", 9))
				{
					if (!q_strncasecmp (text, "cmd spawn ", 10))
						SCR_SetLoadingStatus ("Spawning");
					HWCL_StringCmd (text + 4);
				}
				else if (!q_strcasecmp (text, "skins\n"))
				{
					/* This is the legacy skin-download phase.  It uses the same
					 * bounded, path-validated transfer as models and sounds. */
					HWCL_SkinNextDownload ();
				}
				else if (!q_strcasecmp (text, "changing\n"))
				{
					/* Broadcast before the new level is spawned. */
					HWCL_Changing ();
				}
				else if (!q_strcasecmp (text, "reconnect\n"))
				{
					/* Broadcast after the new level is spawned; re-enter signon. */
					HWCL_Reconnect ();
				}
			}
			break;
		default:
			/* Do not desynchronise the reader by guessing unknown message sizes.
			 * Baselines, entities, and presentation messages are parsed by the
			 * next client-state adapter layer. */
			Con_DPrintf ("HexenWorld server message %d awaits state adapter.\n",
					command);
			return;
		}
		/* A handler may have dropped the connection (missing world, bad
		 * download block); the rest of this packet belongs to it. */
		if (hwcl_state == hwcl_disconnected)
			return;
		if (msg_badread)
		{
			Con_Printf ("Malformed HexenWorld server message.\n");
			return;
		}
	}
}

static void HWCL_InitNet (void)
{
	int port = HW_PORT_CLIENT;
	int i;

	if (hwcl_net_initialized)
		return;

	/* Allow several headless clients on one host (smoke tests, bots) by
	 * giving each its own UDP source port.  The default matches the original
	 * HexenWorld client. */
	i = COM_CheckParm ("-hwport");
	if (i && i < com_argc - 1)
		port = atoi (com_argv[i + 1]);

	HuffInit ();
	HWNetchan_Init ();
	HWNET_Init (port);
	hwcl_net_initialized = true;
}

/* Userinfo values ride inside a backslash-delimited info string, and setinfo
 * values inside a quoted string command, so neither may carry '\' or '"'. */
static void HWCL_CleanInfoValue (char *dst, const char *src, size_t size)
{
	size_t i = 0;

	for ( ; *src && i < size - 1; src++)
	{
		if (*src == '\\' || *src == '"')
			continue;
		dst[i++] = *src;
	}
	dst[i] = 0;
}

static void HWCL_SendConnectPacket (void)
{
	char data[512];
	char name[32];
	char value[48];
	char spectator[64];
	int portals;

	portals = ((gameflags & GAME_PORTALS) == GAME_PORTALS);
	HWCL_CleanInfoValue (name, cl_name.string, sizeof(name));
	spectator[0] = 0;
	if (hw_spectator.string[0] && strcmp (hw_spectator.string, "0"))
	{
		HWCL_CleanInfoValue (value, hw_spectator.string, sizeof(value));
		q_snprintf (spectator, sizeof(spectator), "\\spectator\\%s", value);
	}
	/* topcolor/bottomcolor are what svc_updateuserinfo hands every other
	 * client for this player's scoreboard colours. */
	q_snprintf (data, sizeof(data),
			"%c%c%c%cconnect %d \"\\name\\%s\\playerclass\\%d"
			"\\topcolor\\%d\\bottomcolor\\%d%s\\*cap\\A\"\n",
			255, 255, 255, 255, portals, name,
			(int)cl_playerclass.value,
			(cl_color.integer >> 4) & 15, cl_color.integer & 15,
			spectator);
	HWNET_SendPacket (strlen(data), data, &hwcl_server);
	hwcl_connect_time = realtime;
	Con_Printf ("Connecting to HexenWorld server %s...\n",
			HWNET_AdrToString (&hwcl_server));
	if (hwcl_connect_tries++)
		SCR_SetLoadingRetry ("Connecting to %s... (retry %d)",
				HWNET_AdrToString (&hwcl_server), hwcl_connect_tries - 1);
	else
		SCR_SetLoadingStatus ("Connecting to %s...",
				HWNET_AdrToString (&hwcl_server));
}

qboolean HWCL_Connect (const char *host)
{
	HWCL_InitNet ();
	HWCL_Disconnect ();

	if (!HWNET_StringToAdr (host, &hwcl_server))
	{
		Con_Printf ("Bad HexenWorld server address: %s\n", host);
		return false;
	}
	if (!hwcl_server.port)
		hwcl_server.port = BigShort (HW_PORT_SERVER);
	q_strlcpy (hwcl_server_name, host, sizeof(hwcl_server_name));

	CL_ClearState ();
	/* The table lived on the hunk CL_ClearState just freed; HWCL_LoadModels
	 * loads the new map's.  Until then an indexed print shows nothing
	 * rather than reading freed memory. */
	Host_ClearStrings ();
	HWCL_ResetPresentation ();
	cls.state = ca_connected;
	hwcl_state = hwcl_connecting;
	cls.demonum = -1;
	hwcl_connect_started = realtime;
	hwcl_connect_tries = 0;
	HWCL_SendConnectPacket ();
	return true;
}

qboolean HWCL_Active (void)
{
	return hwcl_state != hwcl_disconnected;
}

/* cl_muzzle_hw's round trip (#574): the sequence the next packet goes out
 * with, and the newest one the server has acknowledged. */
int HWCL_OutgoingSequence (void)
{
	return hwcl_netchan.outgoing_sequence;
}

int HWCL_IncomingAcknowledged (void)
{
	return hwcl_netchan.incoming_acknowledged;
}

/* cl_muzzle_hw (#574): explosion slot still holds allocation gen. */
qboolean HWCL_TEntLive (int slot, unsigned int gen)
{
	return slot >= 0 && slot < HWCL_MAX_EXPLOSIONS &&
	       hwcl_explosion_gen[slot] == gen && hwcl_explosions[slot].model != NULL;
}

qboolean HWCL_ViewModelVisible (void)
{
	/* The original HW view hides a dead player's weapon, but spectators keep
	 * their normal first-person presentation and eye height. */
	return !hwcl_local_dead;
}

/* Userinfo changed while connected -- name, playerclass, colours -- goes to
 * hwsv as setinfo, which is how the original client relayed its
 * CVAR_USERINFO cvars.  The Hexen II path would forward the name/color/
 * playerclass command itself into cls.message, which nothing sends while
 * HexenWorld owns the connection.  Before the netchan is up there is nothing
 * to send to: the next connect packet reads the cvars afresh. */
void HWCL_SetInfo (const char *key, const char *value)
{
	char clean[64];

	if (hwcl_state != hwcl_connected)
		return;
	HWCL_CleanInfoValue (clean, value, sizeof(clean));
	HWCL_StringCmd (va ("setinfo \"%s\" \"%s\"", key, clean));
}

/* Cmd_ForwardToServer's HexenWorld arm: the command line goes out as a
 * clc_stringcmd on the reliable netchan stream, which is what hwsv's
 * SV_ExecuteClientMessage reads "say", "kill" and the rest from.  The
 * Hexen II path writes cls.message instead, and nothing sends that while
 * HexenWorld owns the connection.  GitHub #212. */
qboolean HWCL_ForwardCommand (const char *text)
{
	if (hwcl_state != hwcl_connected)
		return false;
	HWCL_StringCmd (text);
	return true;
}

void HWCL_Init (void)
{
	Cvar_RegisterVariable (&hw_spectator);
	Cvar_RegisterVariable (&hw_predict);
	Cvar_RegisterVariable (&hw_predict_smooth);
	Cvar_RegisterVariable (&hw_predict_trace);
}

static int HWCL_LocalPlayerSlot (void)
{
	int viewentity = hwcl_server_state.viewentity;
	if (viewentity < 1 || viewentity > HWCL_MAX_CLIENTS)
		return -1;
	return viewentity - 1;
}

/*
 * Local movement prediction.
 *
 * This runs hexenworld/shared/pmove.c -- the same PlayerMove() hwsv runs from
 * SV_RunCmd -- rather than an approximation of it.  Anything hand-rolled here
 * diverges from the server by construction: acceleration, friction, water,
 * stairs, the class hulls and the crouch box are all decisions pmove already
 * makes, and it makes them the way the authority does.
 *
 * Every rendered frame HWCL_PredictFrame starts from the local player's last
 * server record and re-runs every command the server had not received when it
 * wrote that record (cl_hw_predict.inc has the ring and how the ack is
 * known), then the newest command's input for the part of a tick the frame is
 * into.  GitHub #650: seeding from the server record and running only the
 * command being sent moved the camera only when a packet arrived.
 * HWCL_PredictUsercmd keeps that single step for when no replay is possible
 * (no ack yet, the ring overrun, a tracked view, hw_predict 0).
 */
static qboolean hwcl_pred_replay_ok;
static int hwcl_pred_trace_ran;		/* commands the last replay ran */
static int hwcl_pred_trace_part;	/* msec of its partial step */
static int hwcl_pred_trace_solids;	/* physents besides the world */

/* The replay's world: [0] the map, then the solids HWCL_PredBuildSolids
 * picked this frame.  Copied into pmove for every command. */
static physent_t hwcl_pred_physents[MAX_PHYSENTS];
static int hwcl_pred_numphysents;

static void HWCL_PmoveReady (void)
{
	if (!hwcl_pmove_ready)
	{
		Pmove_Init ();
		hwcl_pmove_ready = true;
	}
}

static void HWCL_PredWorldOnly (void)
{
	memset (&hwcl_pred_physents[0], 0, sizeof(hwcl_pred_physents[0]));
	hwcl_pred_physents[0].model = cl.worldmodel;
	hwcl_pred_numphysents = 1;
}

/* What hwsv's AddLinksToPmove would hand PlayerMove, from what the client
 * has: brush-model entities (doors, plats, trains -- the client cannot see
 * .solid, so every inline brush model it is sent counts, as in QuakeWorld's
 * CL_SetSolidEntities) and the other living players as boxes. */
static void HWCL_PredBuildSolids (const vec3_t center, float reach)
{
	static hwcl_pred_solid_t cand[HWCL_MAX_ENTITIES];
	static int pick[MAX_PHYSENTS];
	int n = 0;
	int picked;
	int i;
	int k;

	HWCL_PredWorldOnly ();

	for (i = HWCL_MAX_CLIENTS + 1; i < HWCL_MAX_ENTITIES; i++)
	{
		const hwcl_entity_state_t *e = &hwcl_server_state.entities[i];
		qmodel_t *m;

		if (!e->active || e->modelindex <= 0 || e->modelindex >= MAX_MODELS)
			continue;
		m = cl.model_precache[e->modelindex];
		if (!m || m->type != mod_brush || m->name[0] != '*')
			continue;
		memset (&cand[n], 0, sizeof(cand[n]));
		cand[n].info = i;
		cand[n].model = m;
		VectorCopy (e->origin, cand[n].origin);
		VectorCopy (e->angles, cand[n].angles);
		for (k = 0; k < 3; k++)
		{
			if (e->angles[0] || e->angles[1] || e->angles[2])
			{
				cand[n].absmin[k] = e->origin[k] - m->radius;
				cand[n].absmax[k] = e->origin[k] + m->radius;
			}
			else
			{
				cand[n].absmin[k] = e->origin[k] + m->mins[k];
				cand[n].absmax[k] = e->origin[k] + m->maxs[k];
			}
		}
		n++;
	}
	for (i = 0; i < HWCL_MAX_CLIENTS; i++)
	{
		const hwcl_entity_state_t *e = &hwcl_server_state.players[i];

		/* PF_DEAD: a corpse is not solid to the living */
		if (i == hwcl_playernum || !e->active || (e->playerflags & (1 << 9)))
			continue;
		memset (&cand[n], 0, sizeof(cand[n]));
		cand[n].info = i + 1;
		VectorCopy (e->origin, cand[n].origin);
		VectorCopy (player_mins, cand[n].mins);
		/* PF_CROUCH */
		VectorCopy ((e->playerflags & (1 << 10)) ? player_maxs_crouch :
				player_maxs, cand[n].maxs);
		for (k = 0; k < 3; k++)
		{
			cand[n].absmin[k] = e->origin[k] + cand[n].mins[k];
			cand[n].absmax[k] = e->origin[k] + cand[n].maxs[k];
		}
		n++;
	}

	picked = HWCL_PredSelectSolids (cand, n, center, reach,
			MAX_PHYSENTS - 1, pick);
	for (i = 0; i < picked; i++)
	{
		const hwcl_pred_solid_t *c = &cand[pick[i]];
		physent_t *pe = &hwcl_pred_physents[hwcl_pred_numphysents++];

		memset (pe, 0, sizeof(*pe));
		pe->model = (qmodel_t *)c->model;
		VectorCopy (c->origin, pe->origin);
		VectorCopy (c->angles, pe->angles);
		VectorCopy (c->mins, pe->mins);
		VectorCopy (c->maxs, pe->maxs);
		pe->info = c->info;
	}
	hwcl_pred_trace_solids = picked;
}

static void HWCL_PredStepPmove (hwcl_pred_state_t *state,
		const hwcl_pred_flags_t *flags, const hwcl_usercmd_t *cmd,
		void *ctx)
{
	(void) ctx;

	memset (&pmove, 0, sizeof(pmove));
	VectorCopy (state->origin, pmove.origin);
	VectorCopy (state->velocity, pmove.velocity);
	/* SV_RunCmd: pmove.angles is v_angle, which is the command's angles. */
	VectorCopy (cmd->angles, pmove.angles);
	pmove.oldbuttons = state->oldbuttons;
	pmove.dead = flags->dead;
	pmove.crouched = flags->crouched;
	pmove.movetype = flags->movetype;
	pmove.hasted = flags->hasted;
	pmove.spectator = flags->spectator;
	pmove.waterjumptime = state->waterjumptime;
	/* PM_AirMove compares it with realtime; any time ahead locks.  As a
	 * float it must outlast its own rounding. */
	pmove.teleport_time = flags->teleported ? (float)(realtime + 10.0) : 0;

	if (hwcl_pred_numphysents < 1)
		HWCL_PredWorldOnly ();
	pmove.numphysent = hwcl_pred_numphysents;
	memcpy (pmove.physents, hwcl_pred_physents,
			hwcl_pred_numphysents * sizeof(physent_t));

	pmove.cmd.msec = (byte)cmd->msec;
	VectorCopy (cmd->angles, pmove.cmd.angles);
	pmove.cmd.forwardmove = (short)cmd->forwardmove;
	pmove.cmd.sidemove = (short)cmd->sidemove;
	pmove.cmd.upmove = (short)cmd->upmove;
	pmove.cmd.buttons = (byte)cmd->buttons;
	pmove.cmd.impulse = (byte)cmd->impulse;
	pmove.cmd.light_level = (byte)cmd->lightlevel;

	PlayerMove ();

	VectorCopy (pmove.origin, state->origin);
	VectorCopy (pmove.velocity, state->velocity);
	state->oldbuttons = pmove.oldbuttons;
	state->waterjumptime = pmove.waterjumptime;
	state->onground = (onground != -1);
}

static int HWCL_FrameMsec (double seconds)
{
	int msec = (int)(seconds * 1000.0 + 0.5);

	if (msec < 1)
		msec = 1;
	if (msec > 255)
		msec = 255;
	return msec;
}

/* Called from HWCL_ApplyState, every rendered frame, after the packets that
 * arrived this frame were parsed. */
static void HWCL_PredictFrame (void)
{
	hwcl_pred_state_t base;
	hwcl_pred_state_t drawn;
	int slot;
	int ran;
	int msec;

	hwcl_pred_replay_ok = false;
	slot = HWCL_LocalPlayerSlot ();
	if (slot < 0 || slot != hwcl_playernum || !cl.worldmodel ||
			cls.signon != SIGNONS ||
			!hwcl_server_state.players[slot].active ||
			!cl_entities[hwcl_server_state.viewentity].model)
	{
		/* Nothing of ours to draw: never leave a stale origin around. */
		hwcl_predicted_valid = false;
		HWCL_PredSnap (&hwcl_pred);
		return;
	}
	/* hw_predict 0: the single step in HWCL_PredictUsercmd draws. */
	if (!hw_predict.integer)
	{
		HWCL_PredSnap (&hwcl_pred);
		return;
	}

	HWCL_PmoveReady ();
	HWCL_PredBuildSolids (hwcl_pred.ack_state.origin,
			HWCL_PredReach (&hwcl_pred));
	ran = HWCL_PredReplay (&hwcl_pred, HWCL_PredStepPmove, NULL, &base);
	if (ran < 0)
		return;
	/* The replay stood down after repeated errors (something solid we
	 * cannot see): the single step draws.  The replay above still ran, so
	 * the next acks keep measuring, and the stand-down lasts as long as the
	 * errors do. */
	if (HWCL_PredClamped (&hwcl_pred, realtime))
	{
		HWCL_PredSnap (&hwcl_pred);
		return;
	}

	msec = (int)(host_tick_remainder * 1000.0 + 0.5);
	HWCL_PredPartial (&hwcl_pred, &base, msec, HWCL_PredStepPmove, NULL,
			&drawn);
	HWCL_PredDecay (&hwcl_pred, host_frametime, hw_predict_smooth.value);

	VectorAdd (drawn.origin, hwcl_pred.offset, hwcl_predicted_origin);
	VectorCopy (drawn.velocity, hwcl_predicted_velocity);
	hwcl_predicted_onground = drawn.onground;
	hwcl_predicted_valid = true;
	hwcl_pred_replay_ok = true;
	hwcl_pred_trace_ran = ran;
	hwcl_pred_trace_part = hwcl_pred.choked ? hwcl_pred.held_partial_msec : msec;
}

/* One line per rendered frame for tools/hw_predict_trace.py: what was drawn,
 * by which path, against the newest server record. */
static void HWCL_PredictTrace (void)
{
	int slot = HWCL_LocalPlayerSlot ();
	const hwcl_entity_state_t *srv;

	if (!hw_predict_trace.integer || slot < 0 || !hwcl_predicted_valid)
		return;
	srv = &hwcl_server_state.players[slot];
	Con_Printf ("hwpred %.4f %s ran %d part %d ack %d out %d "
			"org %.3f %.3f %.3f off %.3f %.3f %.3f srv %.3f %.3f %.3f "
			"solids %d\n",
			realtime, hwcl_pred_replay_ok ? "replay" : "single",
			hwcl_pred_replay_ok ? hwcl_pred_trace_ran : -1,
			hwcl_pred_replay_ok ? hwcl_pred_trace_part : -1,
			hwcl_pred.ack, hwcl_netchan.outgoing_sequence,
			hwcl_predicted_origin[0], hwcl_predicted_origin[1],
			hwcl_predicted_origin[2],
			hwcl_pred.offset[0], hwcl_pred.offset[1], hwcl_pred.offset[2],
			srv->origin[0], srv->origin[1], srv->origin[2],
			hwcl_pred_replay_ok ? hwcl_pred_trace_solids : -1);
}

/* The single-step fallback: the last server state advanced by the command
 * being sent, against the static world only, exactly as before #650.  Runs
 * once per tick, from CL_SendCmd, only when the last frame could not replay,
 * and only for our own player: our commands say nothing about anyone we are
 * tracking. */
void HWCL_PredictUsercmd (const usercmd_t *cmd, int buttons, int impulse)
{
	const hwcl_entity_state_t *state;
	hwcl_pred_state_t pstate;
	hwcl_pred_flags_t flags;
	hwcl_usercmd_t ucmd;
	entity_t *ent;
	int slot;

	if (hwcl_pred_replay_ok)
		return;
	slot = HWCL_LocalPlayerSlot ();
	if (slot < 0 || slot != hwcl_playernum || !cl.worldmodel ||
			cls.signon != SIGNONS)
		return;
	state = &hwcl_server_state.players[slot];
	if (!state->active)
		return;
	ent = &cl_entities[hwcl_server_state.viewentity];
	if (!ent->model)
		return;

	HWCL_PmoveReady ();
	HWCL_PredWorldOnly ();
	HWCL_LocalPredFlags (&flags);

	memset (&ucmd, 0, sizeof(ucmd));
	VectorCopy (cl.viewangles, ucmd.angles);
	ucmd.forwardmove = (int)cmd->forwardmove;
	ucmd.sidemove = (int)cmd->sidemove;
	ucmd.upmove = (int)cmd->upmove;
	ucmd.buttons = buttons;
	ucmd.impulse = impulse;
	ucmd.lightlevel = cmd->lightlevel;
	ucmd.msec = HWCL_FrameMsec (host_frametime);

	HWCL_PredSingle (state->origin, state->velocity, hwcl_pmove_oldbuttons,
			&flags, &ucmd, HWCL_PredStepPmove, NULL, &pstate);

	hwcl_pmove_oldbuttons = pstate.oldbuttons;

	VectorCopy (pstate.origin, hwcl_predicted_origin);
	VectorCopy (pstate.velocity, hwcl_predicted_velocity);
	hwcl_predicted_onground = pstate.onground;
	hwcl_predicted_valid = true;

	cl.onground = hwcl_predicted_onground;
	VectorCopy (hwcl_predicted_velocity, cl.velocity);
	VectorCopy (hwcl_predicted_origin, ent->msg_origins[0]);
	VectorCopy (hwcl_predicted_origin, ent->baseline.origin);
	ent->msgtime = cl.mtime[0];
}

/* buttons and impulse are sampled by the caller and passed in: CL_GetButtonBits
 * clears the edge-triggered bit of in_attack/in_jump and CL_GetImpulse zeroes
 * in_impulse, so calling either twice in a frame loses the input.  edges are
 * the bits of buttons that a press since the last sample set. */
void HWCL_SendCmd (const usercmd_t *cmd, int buttons, int edges, int impulse)
{
	hwcl_usercmd_t current;
	hwcl_usercmd_t oldest;
	hwcl_usercmd_t oldcmd;
	sizebuf_t buf;
	byte data[128];
	int i;
	int sequence;

	if (hwcl_state != hwcl_connected || hwcl_protocol == 0)
		return;
	/* CL_GetImpulse has already cleared in_impulse, so an impulse sampled on
	 * a tick the netchan chokes would be lost: hold it until a packet
	 * carrying it leaves (GitHub #570).  A newer impulse replaces it, as two
	 * in one frame always did. */
	if (impulse)
		hwcl_held_impulse = impulse;
	/* The same for a press: an attack or jump tapped inside a choked window
	 * is up again by the next sample (GitHub #659).  Only the press is held;
	 * buttons is the level and stays this tick's. */
	hwcl_held_buttons |= edges;
	if (!HWNetchan_CanPacket (&hwcl_netchan))
	{
		HWCL_PredChoke (&hwcl_pred);
		return;
	}

	memset (&current, 0, sizeof(current));
	VectorCopy (cl.viewangles, current.angles);
	current.forwardmove = (int)cmd->forwardmove;
	current.sidemove = (int)cmd->sidemove;
	current.upmove = (int)cmd->upmove;
	current.buttons = buttons | hwcl_held_buttons;
	current.impulse = hwcl_held_impulse;
	current.lightlevel = cmd->lightlevel;
	current.msec = HWCL_FrameMsec (host_frametime);

	if (!hwcl_have_cmd_history)
	{
		hwcl_cmd_history[0] = current;
		hwcl_cmd_history[1] = current;
		hwcl_cmd_history[2] = current;
		hwcl_have_cmd_history = true;
	}

	/* history[2] is the previous frame's command and history[1] the one
	 * before it -- SV_ReadClientMessage replays oldest at net_drop > 1 and
	 * oldcmd at net_drop > 0, so these must be cmd[n-2] and cmd[n-1].
	 * Reading [0]/[1] here skipped the most recent backup, which is exactly
	 * the command a single dropped packet needs to recover. */
	oldest = hwcl_cmd_history[1];
	oldcmd = hwcl_cmd_history[2];
	/* Impulses are one-shot commands.  Replaying them from the two backup
	 * commands would fire a weapon or select an item multiple times. */
	oldest.impulse = 0;
	oldcmd.impulse = 0;

	SZ_Init (&buf, data, sizeof(data));
	MSG_WriteByte (&buf, HW_CLC_MOVE);
	HWCL_WriteUsercmd (&buf, &oldest, false);
	HWCL_WriteUsercmd (&buf, &oldcmd, false);
	HWCL_WriteUsercmd (&buf, &current, true);
	sequence = hwcl_netchan.outgoing_sequence;
	/* Only a command that left is one the server will run, and it runs
	 * what MSG_ReadUsercmd decodes, not what we had.  A reliable message
	 * that fills the packet leaves the move out but still spends the
	 * sequence (GitHub #652): for the ring that tick was choked. */
	if (HWNetchan_Transmit (&hwcl_netchan, buf.cursize, buf.data))
	{
		hwcl_usercmd_t sent;

		HWCL_PredWireCmd (&current, &sent);
		HWCL_PredRecord (&hwcl_pred, sequence, &sent);
		hwcl_held_impulse = 0;
		hwcl_held_buttons = 0;
	}
	else
		HWCL_PredChoke (&hwcl_pred);

	for (i = 0; i < 2; i++)
		hwcl_cmd_history[i] = hwcl_cmd_history[i + 1];
	hwcl_cmd_history[2] = current;
}

void HWCL_Disconnect (void)
{
	static const byte drop[] = {HW_CLC_STRINGCMD, 'd', 'r', 'o', 'p', 0};

	HWCL_CancelDownload ();
	HWCL_ClearTempEntities ();
	hwcl_protocol = 0;
	hwcl_servercount = 0;
	hwcl_entity_sequence = -1;
	hwcl_have_cmd_history = false;
	hwcl_pmove_oldbuttons = 0;
	hwcl_predicted_valid = false;
	hwcl_pred_replay_ok = false;
	HWCL_PredReset (&hwcl_pred);
	hwcl_held_impulse = 0;
	hwcl_held_buttons = 0;
	hwcl_local_movetype = MOVETYPE_WALK;
	hwcl_local_hasted = 1.0f;
	hwcl_local_dead = false;
	hwcl_local_crouched = false;
	hwcl_teleport_until = 0;
	hwcl_spectator = false;
	memset (hwcl_cmd_history, 0, sizeof(hwcl_cmd_history));
	memset (&hwcl_server_state, 0, sizeof(hwcl_server_state));
	cls.signon = 0;
	if (hwcl_state == hwcl_connected)
	{
		HWNetchan_Transmit (&hwcl_netchan, sizeof(drop), (byte *)drop);
		HWNetchan_Transmit (&hwcl_netchan, sizeof(drop), (byte *)drop);
		HWNetchan_Transmit (&hwcl_netchan, sizeof(drop), (byte *)drop);
	}
	/* CL_Disconnect calls this unconditionally, so only touch cls.state when
	 * HexenWorld actually owned the connection.  Clearing it for a plain
	 * Hexen II session skips CL_Disconnect's own ca_connected block, which is
	 * what sends clc_disconnect, closes the qsocket, shuts down a listen
	 * server and removes the .gip files. */
	if (hwcl_state != hwcl_disconnected)
	{
		cls.state = ca_disconnected;
		S_StopAllSounds (true);
		cl.worldmodel = NULL;
		FS_HWRestore ();
		/* A connect or signon that fails leaves the plaque up, freezing the
		 * screen until the 25 second "load timeout". */
		SCR_EndLoadingPlaque ();
	}
	hwcl_state = hwcl_disconnected;
	hwcl_received_packet = false;
}

static void HWCL_ConnectionlessPacket (void)
{
	int command;

	/* Do not accept an unsolicited handshake/print from another endpoint. */
	if (!HWNET_CompareAdr (&hw_net_from, &hwcl_server))
		return;
	MSG_BeginReadingFrom (&hw_net_message);
	MSG_ReadLong (); /* connectionless -1 marker */
	command = MSG_ReadByte ();

	if (command == HW_S2C_CONNECTION)
	{
		if (hwcl_state != hwcl_connecting)
			return;

		HWNetchan_Setup (&hwcl_netchan, &hw_net_from);
		MSG_WriteChar (&hwcl_netchan.message, HW_CLC_STRINGCMD);
		MSG_WriteString (&hwcl_netchan.message, "new");
		HWNetchan_Transmit (&hwcl_netchan, 0, NULL);
		hwcl_state = hwcl_connected;
		hwcl_last_received = realtime;
		Con_Printf ("HexenWorld connection accepted.\n");
		SCR_SetLoadingStatus ("Waiting for server info");
		/* Recorded only once a server has answered, so a mistyped or dead
		 * address never reaches the menu's list. */
		M_HW_RememberServer (hwcl_server_name);
		return;
	}

	if (command == HW_A2C_PRINT)
	{
		/* NET_GetPacket sets cursize from the Huffman decode and never
		 * terminates the buffer, so the payload must be read through the
		 * bounds-checked reader rather than as a bare C string. */
		const char *text = MSG_ReadString ();
		if (!msg_badread)
			Con_Printf ("%s", text);
	}
}

/* HWCL_Frame's empty packet, which drives acknowledgements and reliable
 * retransmission when no move goes out.  Before signon it is the only traffic:
 * sequence zero is rejected by the historical receiver, so the queued "new"
 * command must advance to sequence one on the following frame.
 *
 * Once signed on, CL_SendCmd sends a move every tick and each one carries the
 * same header, so an empty packet adds nothing but a sequence number.  And
 * that number does harm: hwsv's SV_ExecuteClientMessage counts net_drop in
 * packets and recovers a lost move from the next move's backups by that
 * count.  A lost empty packet made it re-run oldcmd, a command it had already
 * run; a lost move followed by an empty packet that arrived left net_drop at 0
 * for the next move, so the lost command never ran.  With moves alone on the
 * wire the count is in moves again, as QuakeWorld's protocol assumes, which
 * fixes this against every HexenWorld server.  GitHub #652. */
static qboolean HWCL_KeepaliveDue (qboolean connected, qboolean signed_on,
		qboolean can_packet)
{
	return connected && !signed_on && can_packet;
}

void HWCL_Frame (void)
{
	if (!hwcl_net_initialized || hwcl_state == hwcl_disconnected)
		return;

	if (hwcl_state == hwcl_connecting &&
	    realtime - hwcl_connect_started > HWCL_CONNECT_TIMEOUT)
		Host_Error ("No HexenWorld response after 15 seconds; check server address, port and firewall");
	if (hwcl_state == hwcl_connected &&
	    realtime - hwcl_last_received > Cvar_VariableValue ("net_messagetimeout"))
		Host_Error ("HexenWorld server connection timed out");
	if (hwcl_state == hwcl_connecting && realtime - hwcl_connect_time > 5.0)
	{
		/* No answer yet: resend.  The plaque stays up and its status line
		 * counts the retry (GitHub #571). */
		HWCL_SendConnectPacket ();
	}

	while (HWNET_GetPacket ())
	{
		int reliable_before;

		if (hw_net_message.cursize >= 4 &&
		    hw_net_message.data[0] == 255 && hw_net_message.data[1] == 255 &&
		    hw_net_message.data[2] == 255 && hw_net_message.data[3] == 255)
		{
			HWCL_ConnectionlessPacket ();
			continue;
		}

		if (hwcl_state != hwcl_connected ||
		    !HWNET_CompareAdr (&hw_net_from, &hwcl_netchan.remote_address))
			continue;
		reliable_before = hwcl_netchan.incoming_reliable_sequence;
		if (!HWNetchan_Process (&hwcl_netchan))
			continue;
		/* A reliable message, parsed first: no SC1_TELEPORT_TIME in it
		 * means the lock is off (HWCL_ParseInventoryUpdate). */
		if (hwcl_netchan.incoming_reliable_sequence != reliable_before)
			hwcl_teleport_until = 0;

		hwcl_last_received = realtime;
		/* SCR_DrawNet reads this, and only CL_ReadFromServer's qsocket loop
		 * used to set it, so a live HexenWorld session showed the
		 * disconnected-net icon the whole time.  GitHub #211. */
		cl.last_received_message = realtime;
		if (!hwcl_received_packet)
		{
			Con_Printf ("HexenWorld netchan established (%d payload bytes).\n",
					hw_net_message.cursize - msg_readcount);
			hwcl_received_packet = true;
		}
		HWCL_ParseServerMessage ();
	}

	if (HWCL_KeepaliveDue (hwcl_state == hwcl_connected,
			cls.signon == SIGNONS, HWNetchan_CanPacket (&hwcl_netchan)))
		HWNetchan_Transmit (&hwcl_netchan, 0, NULL);

	/* More reliable data queued in one round trip than the netchan holds
	 * (HWNET_MAX_MSGLEN): an exec or paste of many forwarded commands can do
	 * it since #212.  HWNetchan_Transmit then refuses every packet, moves
	 * included, and the session would sit dead until the server timed it
	 * out.  Drop the overflowed buffer so HWCL_Disconnect's "drop" can
	 * still go out, and say why. */
	if (hwcl_state == hwcl_connected && hwcl_netchan.fatal_error)
	{
		SZ_Clear (&hwcl_netchan.message);
		hwcl_netchan.fatal_error = false;
		Host_Error ("HexenWorld: too many commands queued for the server "
				"(outgoing message overflow)");
	}
}

void HWCL_Shutdown (void)
{
	HWCL_Disconnect ();
	if (hwcl_net_initialized)
	{
		HWNET_Shutdown ();
		hwcl_net_initialized = false;
	}
}
