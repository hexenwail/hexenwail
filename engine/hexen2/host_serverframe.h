/* H2 server operations for one host tick. Each host owns its clock. */
#ifndef H2_HOST_SERVERFRAME_H
#define H2_HOST_SERVERFRAME_H

static void Host_ServerStep (void)
{
	SV_RunClients ();

	/* Client commands can change the pause state in this very step. */
	if (sv.paused)
		return;
#ifndef SERVERONLY
	if (svs.maxclients <= 1 && Key_GetDest() != key_game)
		return;
	SV_QuakeTeleportGates ();
#endif
	SV_Physics ();
#ifndef SERVERONLY
	SV_QuakeFixturesFrame ();
	SV_EntTrace ();
#endif
}

static void Host_ServerFrame (void)
{
	*sv_globals.frametime = host_frametime;
	SV_ClearDatagram ();
	SV_CheckForNewClients ();

#if defined(FPS_20) && !defined(SERVERONLY)
	/* Raven's alternate listen path splits only commands and simulation.
	 * Keep the float remainder and leave QC on the last substep at send. */
	{
		float saved = host_frametime;
		float remaining = saved;

		while (remaining > 1.0 / 72.0)
		{
			host_frametime = remaining > 0.05 ? 0.05 : remaining;
			remaining -= host_frametime;
			*sv_globals.frametime = host_frametime;
			Host_ServerStep ();
		}
		host_frametime = saved;
	}
#else
	Host_ServerStep ();
#endif

	SV_UpdateQuakeStats ();
	SV_SendClientMessagesQuake ();
#ifndef SERVERONLY
	Host_CheckAutosave ();
#endif
}

#endif /* H2_HOST_SERVERFRAME_H */
