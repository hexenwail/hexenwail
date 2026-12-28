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

/* Client slots survive map changes on both Hexen II hosts. */
static int Host_MultiplayerClients (int parm)
{
	int count = 0;

	if (parm && parm < com_argc - 1)
		count = atoi (com_argv[parm + 1]);
	return count < 2 ? 8 : count;
}

static void Host_FindMaxClients (void)
{
	int dedicated = COM_CheckParm ("-dedicated");
#ifdef SERVERONLY
	svs.maxclients = Host_MultiplayerClients (dedicated);
#else
	int listen_parm;

	cls.state = dedicated ? ca_dedicated : ca_disconnected;
	svs.maxclients = dedicated ? Host_MultiplayerClients (dedicated) : 1;
	listen_parm = COM_CheckParm ("-listen");
	if (listen_parm)
	{
		if (dedicated)
			Sys_Error ("Only one of -dedicated or -listen can be specified");
		svs.maxclients = Host_MultiplayerClients (listen_parm);
	}
#endif

	if (svs.maxclients > MAX_CLIENTS)
		svs.maxclients = MAX_CLIENTS;
	svs.maxclientslimit = svs.maxclients;
	if (svs.maxclientslimit < 4)
		svs.maxclientslimit = 4;
	svs.clients = (client_t *) Hunk_AllocName (svs.maxclientslimit*sizeof(client_t), "clients");

#ifdef SERVERONLY
	Cvar_Set ("deathmatch", "1");
#else
	Cvar_SetQuick (&deathmatch, svs.maxclients > 1 ? "1" : "0");
#endif
}

/* Release level resources before rewinding the hunk to the startup mark. */
void Host_ClearMemory (void)
{
	Con_DPrintf ("Clearing memory\n");
#ifndef SERVERONLY
	/* The listen server can rewind the hunk before CL_ClearState runs.
	 * Shutdown must still see the old CSQC statements and globals. */
	CL_ShutdownCSProgs ();
	D_FlushCaches ();
#endif
	Mod_ClearAll ();
#ifndef SERVERONLY
	Host_ClearStrings ();
	CL_ClearStrings ();
#endif
	Hunk_FreeToLowMark (host_hunklevel);

#ifndef SERVERONLY
	cls.signon = 0;
#endif
	memset (&sv, 0, sizeof(sv));
#ifndef SERVERONLY
	memset (&cl, 0, sizeof(cl));
#endif
}
