/* SPDX-License-Identifier: GPL-2.0-or-later
 * Packet sinks shared by the listen host and the frozen-trace replay.
 * Only typed values cross this boundary, never parser state. */
#include "game_rules.h"
#include "cdaudio.h"
#ifdef GLQUAKE
#include "gl_postprocess.h"
#endif

_Static_assert(NET_MAXMESSAGE == 32768, "parser keepalive storage");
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
	       MAX_PLAYER_CLASS == 5 && MAX_INVENTORY_EX == 32 && sizeof(cl.levelname) == 40 &&
	       sizeof(cl.midi_name) == 128 && sizeof(cl.mod_name) == 128 &&
	       sizeof(cl.puzzle_pieces[0]) == 10, "H2 parser limits");

_Static_assert(MAX_SCOREBOARDNAME == 32 && VID_GRADES == 64 && sizeof(scoreboard_t) == 16432,
               "H2 scoreboard ABI");
_Static_assert(COLOR_R == 0 && COLOR_G == 1 && COLOR_B == 2 && COLOR_A == 3 &&
               ST_RAND == 1 && sizeof(synctype_t) == 4, "H2 model fields");
#include "cl_parse_renderer.h"
const cl_parse_renderer_t H2_ParseRenderer = {
	&vid.colormap, globalcolormap, offsetof(qmodel_t, name), offsetof(qmodel_t, path_id),
	offsetof(qmodel_t, numframes),
	offsetof(qmodel_t, synctype), offsetof(qmodel_t, ex_flags), offsetof(qmodel_t, glow_settings), RAND_MAX,
#ifdef GLQUAKE
	NULL, NULL
#else
	&playerTranslation, color_offsets
#endif
};

int Host_TryPacketAlloc (int bytes, const char *name, void **out)
{
	HOST_CALLBACK (*out = Hunk_AllocName (bytes, name));
}
int Host_TryLoadingStatus (const char *text)
{
	HOST_CALLBACK (SCR_SetLoadingStatus ("%s", text));
}
int Host_TryConnecting (const char *name)
{
	HOST_CALLBACK (SCR_SetLoadingStatus ("Connecting to %s...", name));
}
int Host_TryConnected (const char *name)
{
	HOST_CALLBACK (Con_DPrintf ("CL_EstablishConnection: connected to %s\n", name));
}
int Host_TryWaitingForServer (void)
{
	HOST_CALLBACK (SCR_SetLoadingStatus ("Waiting for server info"));
}
#ifdef H2W_INTEGRATED
int Host_TrySendConnect (void (*send_connect)(int, char *), int length, char *data)
{
	HOST_CALLBACK (send_connect (length, data));
}
int Host_TryLoadingRetry (const char *text)
{
	HOST_CALLBACK (SCR_SetLoadingRetry ("%s", text));
}
#endif
int Host_TryPacketMap (const char *text) { HOST_CALLBACK (Con_Diagf (MAP, "%s", text)); }
int Host_TryPacketDebug (const char *text) { HOST_CALLBACK (Con_DPrintf ("%s", text)); }
int Host_TryPacketTrace (const char *text) { HOST_CALLBACK (Con_Tracef ("%s", text)); }
int Host_TryResetMapReport (void) { HOST_CALLBACK (Con_ResetReport (CON_REPORT_MAP)); }
int Host_TryServerBanner (const char *text, int local)
{
	HOST_CALLBACK (
		if (local && svs.maxclients == 1 && NET_IsLocalConnection (cls.netcon))
			Con_Diagf (MAP, "Server: Hexen II %.2f (gamecode CRC %u)\n", ENGINE_VERSION, pr_crc);
		else Con_Printf ("%s\n", text);
	);
}
int Host_TryStatChanged (int stat, int oldval, int newval)
{
	HOST_CALLBACK (SbarQ_StatChanged (stat, oldval, newval));
}
int Host_TryInventoryCount (int id, int count)
{
	HOST_CALLBACK (INV_UpdateExItem (cl.ex_inventory, id, count, false));
}
int Host_TryPlaque (int index)
{
	HOST_CALLBACK (SCR_SetPlaqueMessage (index >= 0 ? Host_GetString (index) : ""));
}
#ifdef H2W_INTEGRATED
/* The mask must also be cleared when a console callback aborts. */
static int Host_HWPrint (int level, const char *text, int index)
{
	HOST_CALLBACK (
		if (index >= 0) text = Host_GetString (index);
		if (level == 3) { /* PRINT_CHAT */
			S_LocalSound ("misc/talk.wav");
			con_ormask = 256;
		}
		Con_Printf ("%s", text));
}
int Host_TryHWPrint (int level, const char *text, int index)
{
	int status = Host_HWPrint (level, text, index);
	con_ormask = 0;
	return status;
}
#endif
int Host_TryPlayerSkin (int slot)
{
#ifdef GLQUAKE
	HOST_CALLBACK (R_TranslatePlayerSkin (slot));
#else
	Sys_Error ("Unexpected player skin action: %d", slot);
#endif
}
void CL_RecalcView (void) { vid.recalc_refdef = true; }
void CL_PacketPause (int paused) { VID_HandlePause (paused); }
const char *CL_ClassModel (int index) { return game_classes[index].model; }
int Host_TryPollMessage (int *result) { HOST_CALLBACK (*result = CL_GetMessage ()); }
int Host_TrySendNop (void)
{
	HOST_CALLBACK (MSG_WriteByte (&cls.message, clc_nop);
	               NET_SendMessage (cls.netcon, &cls.message);
	               SZ_Clear (&cls.message));
}
