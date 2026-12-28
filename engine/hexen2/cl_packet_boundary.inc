/* SPDX-License-Identifier: GPL-2.0-or-later
 * Packet sinks shared by the listen host and the frozen-trace replay.
 * Only typed values cross this boundary, never parser state. */
#include "game_rules.h"
#include "cdaudio.h"
#ifdef GLQUAKE
#include "gl_postprocess.h"
#endif

int Host_TryPacketAlloc (int bytes, const char *name, void **out)
{
	HOST_CALLBACK (*out = Hunk_AllocName (bytes, name));
}
int Host_TryLoadingStatus (const char *text)
{
	HOST_CALLBACK (SCR_SetLoadingStatus ("%s", text));
}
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
int Host_TryPlayerSkin (int slot)
{
#ifdef GLQUAKE
	HOST_CALLBACK (R_TranslatePlayerSkin (slot));
#else
	Sys_Error ("Unexpected player skin action: %d", slot);
#endif
}
void CL_PacketStyle (int index, const char *map) { CL_SetLightstyle (&cl_lightstyle[index], map); }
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
