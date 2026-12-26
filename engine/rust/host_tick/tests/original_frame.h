/* H2 server operations for one host tick. Each host owns its clock. */
#ifndef H2_HOST_SERVERFRAME_H
#define H2_HOST_SERVERFRAME_H

static int Host_ServerStep (void)
{
#ifdef VM_CALLBACKS
	if (SV_TryRunClients ())
		return 1;
#else
	SV_RunClients ();
#endif

	/* Client commands can change the pause state in this very step. */
	if (sv.paused)
		return 0;
#ifndef SERVERONLY
	if (svs.maxclients <= 1 && Key_GetDest() != key_game)
		return 0;
	SV_QuakeTeleportGates ();
#endif
#ifdef VM_CALLBACKS
	if (Phys_TryPhysics ())
		return 1;
#else
	SV_Physics ();
#endif
#ifndef SERVERONLY
	SV_QuakeFixturesFrame ();
	SV_EntTrace ();
#endif
	return 0;
}

#ifdef VM_CALLBACKS
static int Host_TryServerFrame (void)
#else
static void Host_ServerFrame (void)
#endif
{
	int cancelled = 0;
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
			cancelled = Host_ServerStep ();
			if (cancelled)
				break;
		}
		host_frametime = saved;
	}
#else
	cancelled = Host_ServerStep ();
#endif

	if (!cancelled)
	{
		SV_UpdateQuakeStats ();
		SV_SendClientMessagesQuake ();
#ifndef SERVERONLY
		Host_CheckAutosave ();
#endif
	}
#ifdef VM_CALLBACKS
	return cancelled;
#endif
}

#endif /* H2_HOST_SERVERFRAME_H */
