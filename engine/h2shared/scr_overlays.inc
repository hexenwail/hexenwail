/* Both renderers consume the same decoded client state, including during
 * an integrated HexenWorld connection. Keep drawing primitives in the backend. */
static void SCR_DrawNet (void)
{
	if (realtime - cl.last_received_message < 0.3 || cls.demoplayback)
		return;
	Draw_Pic (scr_vrect.x + 64, scr_vrect.y, scr_net);
}

static void SCR_DrawObjectives (void)
{
	static char message[1024];
	unsigned int i;

	if (!info_up)
		return;
	q_strlcpy (message, "Objectives:", sizeof(message));
	if (info_string_count)
	{
		for (i = 0; i < 64; i++)
		{
			unsigned int mask = i < 32 ? cl.info_mask : cl.info_mask2;
			if (!(mask & (1U << (i & 31))))
				continue;
			q_strlcat (message, "@@", sizeof(message));
			q_strlcat (message, CL_GetInfoString (i), sizeof(message));
		}
	}
	Info_Plaque_Draw (message);
}

static void SCR_DrawIntermission (void)
{
	/* Quake's player code gets Quake's screens (sbar_quake.c). */
	if (SbarQ_Screens ())
		SbarQ_IntermissionScreen ();
	else
		SB_IntermissionOverlay ();
	SCR_DrawDemoBar ();
	if (!(cl.intermission_flags & INTERMISSION_NO_MENUS))
	{
		SCR_DrawConsole ();
		M_Draw ();
	}
	if (scr_drawloading)
		SCR_DrawLoading ();
}
