/* HexenWorld client networking integrated into Hexenwail. */
#ifndef HX2_CL_HW_H
#define HX2_CL_HW_H

#if defined(H2W_INTEGRATED)
/* Reserve the hw:// prefix within the MAX_QPATH connect argument. */
#define HW_ADDRESS_MAX	(MAX_QPATH - 1 - 5)
#define HW_MAX_SERVERS 8
qboolean HWCL_NormalizeAddress (char *dst, const char *src);
int HWCL_RecentServers (char list[HW_MAX_SERVERS][HW_ADDRESS_MAX + 1],
		const char *address, const char *const previous[HW_MAX_SERVERS]);

/* menu.c: add an address the client reached to the HexenWorld server list. */
void M_HW_RememberServer (const char *address);

/* Userinfo "spectator": empty or "0" joins as a player, anything else as a
 * spectator (the value doubles as the spectator password).  hwsv reads it
 * only at connect. */
extern cvar_t hw_spectator;

void HWCL_Init (void);
/* Match SignonAction in cl_hw_serverdata.rs. Lifecycle actions yielded
 * by the packet reader must not collide with any byte on the wire. */
typedef enum {
	HWCL_IGNORE, HWCL_FORWARD, HWCL_SPAWN, HWCL_SKINS = 256, HWCL_CHANGING, HWCL_RECONNECT
} hwcl_signon_action_t;
int HWCL_TrySignonCommand (sizebuf_t *message, hwcl_signon_action_t *action);
void HWCL_CancelDownload (void);
void HWCL_ResetPrecache (char models[MAX_MODELS][MAX_QPATH], char sounds[MAX_SOUNDS][MAX_QPATH],
		int *model_count, int *sound_count, int *models_dirty);
typedef struct {
	char (*names)[MAX_QPATH];
	int limit;
	int *count;
} hwcl_precache_list_t;
/* Sound and model tables, in that order. Publish the returned count only
 * after canceling the previous walk. Negative means disconnect. */
int HWCL_TryPrecacheList (const hwcl_precache_list_t lists[2], int models, int protocol,
		int *models_dirty, int server, sizebuf_t *message, int *completed);

/* Stack storage shared with cl_hw_serverdata.rs. The mount must run
 * between the reads, outside Rust, since it may abort the current frame. */
typedef struct {
	char gamedir[MAX_QPATH], levelname[1024];
	int player, spectator;
} hwcl_serverdata_t;
/* NULL requests reset only, before a checked directory error. */
qboolean HWCL_MountServerDirectory (const char *dir);
int Host_TryHWMount (const char *dir, int *mounted);
void HWCL_PrepareTransition (qboolean changing);
int Host_TryHWTransition (qboolean changing);
/* On success, status is zero for unsupported protocols; msg_badread rejects partial player data. */
int HWCL_TryReadServerData (hwcl_serverdata_t *data, int *protocol, int *servercount, int *status);
int HWCL_ParseServerData (const hwcl_serverdata_t *data);
int Host_TryHWLevel (const hwcl_serverdata_t *data, int *requested_class);
void HWCL_ReadMoveVar (int service);
typedef struct {
	double started, sent;
	int attempts;
} hwcl_handshake_t;
typedef struct {
	const char *name, *spectator;
	int portals, playerclass, colors;
} hwcl_connect_info_t;
/* Checked host status, including handshake timeout. */
int HWCL_TryHandshake (hwcl_handshake_t *state, double now, qboolean start,
		hwcl_connect_info_t (*info)(void), void (*send_connect)(int, char *),
		const char *(*address)(void));
/* Checked host status. Only a pending acceptance opens and records a channel. */
int HWCL_TryReply (qboolean connecting, void (*accept_channel)(void), void (*remember)(void));
sizebuf_t *HWCL_ReliableMessage (void);
void HWCL_SetInfo (const char *key, const char *value);
void HWCL_SetInfoNumber (const char *key, int value);
/* Send a console command line to the HexenWorld server.  False when not
 * connected (still handshaking, or no HexenWorld session at all). */
qboolean HWCL_ForwardCommand (const char *text);
qboolean HWCL_Connect (const char *host);
void HWCL_SendCmd (const usercmd_t *cmd, int buttons, int edges, int impulse);
void HWCL_ApplyState (void);
void HWCL_LinkPackedProjectiles (void);
/* HexenWorld temp-entity explosions: advance them and link their entities.
 * After CL_RelinkEntities, while HWCL_Active. */
void HWCL_UpdateTempEntities (void);
/* CL_LerpPoint for a HexenWorld session: reads cl.time and cl.mtime, and
 * never writes the clock back.  GitHub #308. */
float HWCL_LerpPoint (void);
void HWCL_PredictUsercmd (const usercmd_t *cmd, int buttons, int impulse);
qboolean HWCL_Active (void);
struct hwcl_download_packet_s;
void HWCL_ApplyServerCommand (int command, const struct hwcl_download_packet_s *block);
qboolean HWCL_ViewModelVisible (void);
int HWCL_OutgoingSequence (void);
int HWCL_IncomingAcknowledged (void);
qboolean HWCL_TEntLive (int slot, unsigned int gen);
void HWCL_Disconnect (void);
void HWCL_Frame (void);
void HWCL_Shutdown (void);
#endif

#endif /* HX2_CL_HW_H */
