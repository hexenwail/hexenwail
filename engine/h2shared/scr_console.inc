/* Shared by gl_screen.c and screen.c.  Hexen II measures speed in pixels
 * per second, independent of the window height. */
static cvar_t scr_conspeed = {"scr_conspeed", "2000", CVAR_ARCHIVE};

static void SCR_UpdateConsoleHeight (qboolean open)
{
	double step;

	scr_conlines = con_forcedup ? vid.height : (open ? vid.height / 2 : 0);
	if (scr_con_current == scr_conlines)
		return;

	/* IS_NAN also catches infinity under -ffast-math.  The draw paths
	 * convert the height to an integer number of rows. */
	if (con_forcedup || cls.timedemo || scr_conspeed.value <= 0 ||
	    IS_NAN (scr_conspeed.value) || IS_NAN ((float)host_frametime))
	{
		scr_con_current = scr_conlines;
		return;
	}

	/* A smaller framebuffer can put the old height off screen. */
	scr_con_current = q_min (scr_con_current, vid.height);
	if (host_frametime <= 0)
		return;

	step = scr_conspeed.value * host_frametime;
	if (scr_con_current < scr_conlines)
		scr_con_current = q_min (scr_con_current + step, scr_conlines);
	else
		scr_con_current = q_max (scr_con_current - step, scr_conlines);
}

/* Both protocols publish signon to the same client state. A map-load error
 * can leave key_dest at key_game with the console forced up, so resync text
 * input here rather than waiting for another Key_SetDest. */
static inline qboolean SCR_PrepareConsole (qboolean loading)
{
	Con_CheckResize ();
	if (loading)
		return false;
	con_forcedup = !cl.worldmodel || cls.signon != SIGNONS;
	Key_UpdateTextInputMode ();
	SCR_UpdateConsoleHeight (Key_GetDest () == key_console);
	return true;
}
