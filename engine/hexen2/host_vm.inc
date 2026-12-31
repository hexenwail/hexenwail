/* SPDX-License-Identifier: GPL-2.0-or-later
 * Only the listen host recovers after a fatal QC callback. A C callback
 * entered from Rust installs its own landing pad. On failure, return through
 * the Rust caller before unwinding any more C frames. Delay shutdown until
 * the outermost return: ClientDisconnect can itself enter the interpreter.
 */
enum host_failure { HOST_OK, HOST_END_GAME, HOST_ERROR };
static enum host_failure host_failure;
static char host_diagnostic[1024];
static jmp_buf *host_callback;

static void Host_RecordFailure (enum host_failure kind, const char *message)
{
	if (!host_failure)
	{
		host_failure = kind;
		q_strlcpy (host_diagnostic, message, sizeof(host_diagnostic));
	}
}

/* A checked Rust operation returns cancellation itself; never longjmp here. */
void Host_RecordError (const char *message)
{
	Host_RecordFailure (HOST_ERROR, message);
}

static void Host_DeferAbort (enum host_failure kind, const char *message)
{
	if (!host_callback)
		return;
	Host_RecordFailure (kind, message);
	longjmp (*host_callback, 1);
}

void Host_Propagate (int failed)
{
	enum host_failure kind;
	if (!failed)
		return;
	if (host_callback)
		longjmp (*host_callback, 1);
	kind = host_failure;
	host_failure = HOST_OK;
	if (kind == HOST_END_GAME)
		Host_EndGame ("%s", host_diagnostic);
	if (kind != HOST_ERROR)
		Sys_Error ("VM callback cancelled without a diagnostic");
	Host_Error ("%s", host_diagnostic);
}

/* setjmp must live in the C frame that actually makes the call. Neither
 * the saved pointer nor the function arguments are modified across it.
 * A registered Rust command may also return early with an inner failure. */
#define HOST_CALLBACK(call) do { \
	jmp_buf env, *parent = host_callback; \
	host_callback = &env; \
	if (!setjmp(env)) { call; } \
	host_callback = parent; \
	return host_failure != HOST_OK; \
} while (0)

int PR_TryExecuteProgram (func_t function, const char *name)
{
	HOST_CALLBACK (PR_ExecuteProgram (function, name));
}
int Cmd_TryInvoke (xcommand_t command)
{
	HOST_CALLBACK (command ());
}
int ED_TryLoadFromFile (const char *data)
{
	HOST_CALLBACK (ED_LoadFromFile (data));
}
int Host_TryLoadModel (const char *name, qmodel_t **model)
{
	HOST_CALLBACK (*model = Mod_ForName (name, false));
}
int Host_TryRequiredModel (const char *name, qmodel_t **model)
{
	HOST_CALLBACK (*model = Mod_ForName (name, true));
}
int Host_TryText (void (*callback)(const char *), const char *text)
{
	HOST_CALLBACK (callback (text));
}
int Host_TryIndex (void (*callback)(int), int index)
{
	HOST_CALLBACK (callback (index));
}
int Host_TryFindModel (const char *name, qmodel_t **out)
{
	HOST_CALLBACK (*out = Mod_FindName (name));
}
#include "host_save.h"
int Host_TryUpdateEffects (sizebuf_t *msg)
{
	HOST_CALLBACK (SV_UpdateEffects (msg));
}
int Host_TryRemoveEfrags (entity_t *entity)
{
	if (!entity->efrag)
		return 0;
	HOST_CALLBACK (R_RemoveEfrags (entity));
}
int Host_TryAddEfrags (entity_t *entity) { HOST_CALLBACK (R_AddEfrags (entity)); }
int Host_TryNetConnect (const char *name, struct qsocket_s **socket)
{
	HOST_CALLBACK (*socket = NET_Connect (name));
}
#ifdef H2W_INTEGRATED
int Host_TryHWConnect (const char *name, int *connected)
{
	HOST_CALLBACK (*connected = HWCL_Connect (name));
}
int Host_TryHWMount (const char *dir, int *mounted)
{
	HOST_CALLBACK (*mounted = HWCL_MountServerDirectory (dir));
}
int Host_TryHWTransition (qboolean changing)
{
	HOST_CALLBACK (HWCL_PrepareTransition (changing));
}
int Host_TryHWLevel (const hwcl_serverdata_t *data, int *requested_class)
{
	HOST_CALLBACK (*requested_class = HWCL_ParseServerData (data));
}
int Host_TryHWStrings (int *loaded)
{
	HOST_CALLBACK (*loaded = Host_LoadHWStrings ());
}
int Host_TryHWFileExists (const char *name, int *found)
{
	HOST_CALLBACK (*found = FS_FileExists (name, NULL));
}
int Host_TryHWCancelDownload (void)
{
	HOST_CALLBACK (HWCL_CancelDownload ());
}
int Host_TryHWDisconnect (void)
{
	HOST_CALLBACK (HWCL_Disconnect ());
}
int Host_TryHWWriteBlock (int offset, int size, int *written)
{
	HOST_CALLBACK (*written = HWCL_WriteBlock (offset, size));
}
int Host_TryHWApplyDownload (hwcl_download_packet_t block)
{
	HOST_CALLBACK (HWCL_ApplyDownload (block));
}
int Host_TryHWInstallDownload (void)
{
	HOST_CALLBACK (HWCL_InstallDownload ());
}
int Host_TryHWRequestNextDownload (hwcl_dltype_t list)
{
	HOST_CALLBACK (HWCL_RequestNextDownload (list));
}
int Host_TryHWRestartHandshake (void)
{
	HOST_CALLBACK (HWCL_RestartHandshake ());
}
#endif
int Host_TryAllocEdict (edict_t **out)
{
	HOST_CALLBACK (*out = ED_Alloc ());
}
qmodel_t **Host_ModelSlots (void)
{
	return cl.model_precache;
}
int Host_AliasFrames (qmodel_t *model)
{
	return model->type == mod_alias ? model->numframes : 0;
}
int Host_TryFrameName (qmodel_t *model, int frame, const char **name)
{
	aliashdr_t *hdr;
	HOST_CALLBACK (hdr = (aliashdr_t *)Mod_Extradata (model);
		       *name = hdr ? hdr->frames[frame].name : NULL);
}
#ifdef H2W_INTEGRATED
#include "cl_muzzle.h"
int Host_TryHWMove (const usercmd_t *cmd, int buttons, int edges, int impulse)
{
	HOST_CALLBACK (HWCL_PredictUsercmd (cmd, buttons, impulse);
		       CL_Muzzle_HWSent (HWCL_OutgoingSequence ());
		       HWCL_SendCmd (cmd, buttons, edges, impulse));
}
#endif
int Host_TryAccept (void) { HOST_CALLBACK (SV_CheckForNewClients ()); }
int Host_TryGates (void) { HOST_CALLBACK (SV_QuakeTeleportGates ()); }
int Host_TryFixtures (void) { HOST_CALLBACK (SV_QuakeFixturesFrame ()); }
int Host_TryTrace (void) { HOST_CALLBACK (SV_EntTrace ()); }
int Host_TrySendQuake (void) { HOST_CALLBACK (SV_SendClientMessagesQuake ()); }
int Host_TryEvents (void)
{
	HOST_CALLBACK (Sys_SendKeyEvents (); IN_Commands ());
}
int Host_TryInput (double hold)
{
	/* Stick state outlives a tick, but not a frame in which the menu
	 * prevents sampling. Movement deltas still accumulate under fixangle. */
	cl.analogmove.forwardmove = cl.analogmove.sidemove = cl.analogmove.upmove = 0;
	if (cls.signon != SIGNONS || Key_GetDest () != key_game)
		return 0;
	HOST_CALLBACK (CL_AdjustAngles ();
		       IN_Move (&cl.pendingcmd);
		       CL_RestoreFixAngle (hold));
}
int Host_TryScreen (void) { HOST_CALLBACK (SCR_UpdateScreen ()); }
int Host_TryModalMessage (const char *text, float timeout, int *out)
{
	/* Both redraws and the event pump may abort the calling command. */
	HOST_CALLBACK (int answer = SCR_ModalMessage (text, timeout);
		       if (host_failure == HOST_OK) *out = answer);
}
int Host_TryAudio (void)
{
	HOST_CALLBACK (BGM_Update ();
		       if (cls.signon == SIGNONS) {
			       S_Update (r_origin, vpn, vright, vup);
			       CL_DecayLights ();
		       } else {
			       S_Update (vec3_origin, vec3_origin, vec3_origin, vec3_origin);
		       }
		       CDAudio_Update ());
}
int Host_TryRocketTrail (vec3_t start, vec3_t end, int type)
{
	HOST_CALLBACK (R_RocketTrail (start, end, type));
}
int Host_TryPacketPrint (const char *text)
{
	HOST_CALLBACK (Con_Printf ("%s", text));
}
#ifdef H2W_INTEGRATED
int Host_TryDownloadProgress (const char *text, int *ended)
{
	HOST_CALLBACK (
		if (ended) *ended = CON_EndProgress ("%s", text);
		else CON_Progressf ("%s", text);
	);
}
#endif
int Host_PacketError (int kind, const char *message)
{
	/* packet_error::Disposition. Only fatal protocol errors exit here. */
	if (kind == 2) Sys_Error ("%s", message);
	Host_RecordFailure (kind == 3 ? HOST_END_GAME : HOST_ERROR, message);
	return 1;
}
#include "cl_packet_boundary.inc"
#include "cl_effect_boundary.inc"
#include "cl_csqc_boundary.inc"
#include "cl_builtin_boundary.inc"
#undef HOST_CALLBACK

/* Preserve the engine ABI for C callers. Out parameters are valid only on
 * success. Rust-to-Rust calls use Result or the checked symbol directly. */
#define HOST_VOID(name, checked, args, pass) \
	 extern int checked args; \
	 void name args { Host_Propagate (checked pass); }
#define HOST_RESULT(type, name, checked, args, signature, pass) \
	 extern int checked signature; \
	 type name args { type result; Host_Propagate (checked pass); return result; }

HOST_VOID (Cbuf_Execute, Cbuf_TryExecute, (void), ())
HOST_VOID (Host_Quit_f, Host_TryQuit, (void), ())
HOST_VOID (Host_Savegame_f, Host_TrySavegame, (void), ())
HOST_VOID (Host_Loadgame_f, Host_TryLoadgame, (void), ())
HOST_VOID (Host_DeleteSave_f, Host_TryDeleteSave, (void), ())
HOST_VOID (Host_Reconnect_f, Host_TryReconnect, (void), ())
HOST_VOID (CL_NextDemo, CL_TryNextDemo, (void), ())
HOST_VOID (CL_Disconnect, CL_TryDisconnect, (void), ())
HOST_VOID (CL_ClearState, CL_TryClearState, (void), ())
HOST_VOID (CL_ParseServerMessage, CL_TryParseServerMessage, (void), ())
HOST_VOID (CL_ParseEffect, CL_TryParseEffect, (void), ())
HOST_VOID (CL_ParseTEnt, CL_TryParseTEnt, (void), ())
HOST_VOID (CL_PrecacheTEntSounds, CL_TryPrecacheTEntSounds, (void), ())
HOST_VOID (CL_UpdateEffects, CL_TryUpdateEffects, (void), ())
HOST_VOID (CL_SignonReply, CL_TrySignonReply, (void), ())
HOST_VOID (CL_SetupIntermission, CL_TrySetupIntermission, (int num), (num))
HOST_VOID (Host_ClearMemory, Host_TryClearMemory, (void), ())
HOST_VOID (Host_ShutdownServer, Host_TryShutdownServer, (qboolean crash), (crash))
HOST_VOID (SV_DropClient, SV_TryDropClient, (qboolean crash), (crash))
HOST_VOID (SV_SendClientMessages, SV_TrySendClientMessages, (void), ())
HOST_VOID (Cmd_ExecuteString, Cmd_TryExecuteString, (const char *s, cmd_source_t src), (s, src))
HOST_VOID (SV_SendReconnect, SV_TrySendReconnect, (void), ())
HOST_VOID (SV_ReserveSignonSpace, SV_TryReserveSignonSpace, (int length), (length))
HOST_VOID (SV_StartSound, SV_TryStartSound,
	(edict_t *ent, int channel, const char *sample, int volume, float attenuation),
	(ent, channel, sample, volume, attenuation))
HOST_VOID (SV_SpawnServer, SV_TrySpawnServer, (const char *s, const char *spot), (s, spot))
HOST_VOID (SV_LinkEdict, World_TryLinkEdict, (edict_t *e, qboolean touch), (e, touch))
HOST_VOID (SV_MoveToGoal, Move_TryMoveToGoal, (void), ())
HOST_RESULT (qboolean, SV_movestep, Move_TryStep,
	(edict_t *e, vec3_t v, qboolean link, qboolean ignore, qboolean trace),
	(edict_t *, vec3_t, int, int, int, qboolean *), (e, v, link, ignore, trace, &result))
HOST_RESULT (int, SV_PursueGoal, Move_TryPursueGoal,
	(edict_t *e, edict_t *enemy, float dist, int visible, const float *dest),
	(edict_t *, edict_t *, float, int, const float *, int *), (e, enemy, dist, visible, dest, &result))
HOST_VOID (SV_Physics, Phys_TryPhysics, (void), ())
HOST_VOID (SV_Impact, Phys_TryImpact, (edict_t *a, edict_t *b), (a, b))
HOST_VOID (SV_PushMove, Phys_TryPushMove, (edict_t *e, float t, qboolean update), (e, t, update))
HOST_VOID (SV_PushRotate, Phys_TryPushRotate, (edict_t *e, float t), (e, t))
HOST_VOID (SV_Physics_Client, Phys_TryPhysics_Client, (edict_t *e, int num), (e, num))
HOST_RESULT (qboolean, SV_RunThink, Phys_TryRunThink, (edict_t *e), (edict_t *, qboolean *), (e, &result))
HOST_RESULT (int, SV_FlyMove, Phys_TryFlyMove, (edict_t *e, float t, trace_t *s),
	(edict_t *, float, trace_t *, int *), (e, t, s, &result))
HOST_RESULT (trace_t, SV_PushEntity, Phys_TryPushEntity, (edict_t *e, vec3_t v),
	(edict_t *, vec3_t, trace_t *), (e, v, &result))
HOST_RESULT (int, SV_TryUnstick, Phys_TryUnstick, (edict_t *e, vec3_t v),
	(edict_t *, vec3_t, int *), (e, v, &result))
#define HOST_PHYS(name) HOST_VOID (SV_##name, Phys_Try##name, (edict_t *e), (e))
HOST_PHYS (CheckStuck)
HOST_PHYS (WalkMove)
HOST_PHYS (Physics_Pusher)
HOST_PHYS (Physics_None)
HOST_PHYS (Physics_Noclip)
HOST_PHYS (Physics_Toss)
HOST_PHYS (Physics_Step)
#undef HOST_PHYS
#undef HOST_RESULT
#undef HOST_VOID
