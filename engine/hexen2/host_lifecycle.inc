/* Check the C view of Rust-owned server storage before startup. */
COMPILE_TIME_ASSERT(h2_pvs_capacity, MAX_MAP_LEAFS == 65535);

COMPILE_TIME_ASSERT(inventory_slots, MAX_INVENTORY_EX == 32 && MAX_QPATH == 64);

COMPILE_TIME_ASSERT(quake_stats_slots, MAX_CLIENTS == 16);
/* qboolean is an enum; the Rust reads and writes these members as int */
COMPILE_TIME_ASSERT(sv_main_spawn_qboolean, sizeof (qboolean) == sizeof (int));
COMPILE_TIME_ASSERT(sv_model_name_first, offsetof (qmodel_t, name) == 0);
#ifndef SERVERONLY
COMPILE_TIME_ASSERT(sv_texture_header, offsetof (texture_t, name) == 0 &&
		    offsetof (texture_t, width) == 16 && offsetof (texture_t, height) == 20);
#endif

const size_t SvMain_ServerLayout[5] =
{
	sizeof(server_t), sizeof(server_static_t), sizeof(client_t),
	offsetof(server_t, datagram), offsetof(server_t, signon)
};

extern cvar_t host_framerate, host_timescale;
#ifndef SERVERONLY
void Host_RunFrame (float time);
const char *Host_ClientMapName (void);
void Host_SaveConfig_f (void);
void Host_WriteConfig_f (void);
void Map_Checks_f (cvar_t *var);
void SV_PhysFPS_f (cvar_t *var);
#endif

void Host_InitLocal (void);
void Host_GetConsoleCommands (void);
void Host_MarkLevelMemory (void);

/* Keep only C varargs formatting at the boundary. */
void Host_PrintClient (const char *text);
void Host_PrintAll (const char *text);
void Host_StuffClient (const char *text);

static void Host_FormatText (void (*send)(const char *), const char *fmt, va_list args)
{
	char text[1024];
	q_vsnprintf (text, sizeof(text), fmt, args);
	send (text);
}

void SV_ClientPrintf (unsigned int unused, const char *fmt, ...)
{
	va_list args;
	va_start (args, fmt);
	Host_FormatText (Host_PrintClient, fmt, args);
	va_end (args);
}

void SV_BroadcastPrintf (const char *fmt, ...)
{
	va_list args;
	va_start (args, fmt);
	Host_FormatText (Host_PrintAll, fmt, args);
	va_end (args);
}

void Host_ClientCommands (const char *fmt, ...)
{
	va_list args;
	va_start (args, fmt);
	Host_FormatText (Host_StuffClient, fmt, args);
	va_end (args);
}
