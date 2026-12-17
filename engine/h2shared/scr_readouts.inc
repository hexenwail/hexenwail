/* Bottom-right readouts for gl_screen.c and screen.c. The caller supplies
 * the corner above the status bar in the current canvas. Consume one row
 * per string actually drawn, including the extra wall-clock line (#895). */
static void SCR_ReadoutLine (int right, int *bottom, const char *text)
{
	*bottom -= 8;
	Draw_String (right - (int)strlen(text) * 8 - 8, *bottom, text);
}

static void SCR_DrawFPS (int right, int *bottom)
{
	static double oldtime, lastfps;
	static int oldframecount;
	double elapsed = realtime - oldtime;
	int frames = r_framecount - oldframecount;
	char text[16];

	if (elapsed < 0 || frames < 0)
	{
		oldtime = realtime;
		oldframecount = r_framecount;
		return;
	}
	if (elapsed > 0.75)
	{
		lastfps = frames / elapsed;
		oldtime = realtime;
		oldframecount = r_framecount;
	}
	q_snprintf (text, sizeof(text), "%4.0f FPS", lastfps);
	SCR_ReadoutLine (right, bottom, text);
}

static void SCR_DrawClock (int right, int *bottom, int mode)
{
	char text[16];
	int minutes, seconds;

	if (mode >= 2)
	{
		time_t now = time (NULL);
		struct tm *ti = localtime (&now);
		if (!ti)
			return;
		if (mode == 3)
			q_snprintf (text, sizeof(text), "%02d:%02d:%02d", ti->tm_hour, ti->tm_min, ti->tm_sec);
		else
			q_snprintf (text, sizeof(text), "%02d:%02d", ti->tm_hour, ti->tm_min);
		SCR_ReadoutLine (right, bottom, text);
	}

	/* Level time in game-clock mode, host uptime above the wall clock. */
	seconds = (int)(mode >= 2 ? realtime : cl.time);
	minutes = seconds / 60;
	seconds %= 60;
	if (minutes >= 60)
		q_snprintf (text, sizeof(text), "%d:%02d:%02d", minutes / 60, minutes % 60, seconds);
	else
		q_snprintf (text, sizeof(text), "%d:%02d", minutes, seconds);
	SCR_ReadoutLine (right, bottom, text);
}

static void SCR_DrawSpeed (int right, int *bottom)
{
	static float display_speed = -1, maxspeed;
	static double lasttime;
	vec3_t vel;
	float speed;
	char text[12];

	/* Peak horizontal speed over each tenth of a second. */
	vel[0] = cl.velocity[0];
	vel[1] = cl.velocity[1];
	vel[2] = 0;
	speed = VectorLength (vel);
	if (speed > maxspeed)
		maxspeed = speed;
	if (realtime - lasttime >= 0.1)
	{
		display_speed = maxspeed;
		maxspeed = 0;
		lasttime = realtime;
	}
	if (display_speed < 0)
		return;
	q_snprintf (text, sizeof(text), "%d", (int)display_speed);
	SCR_ReadoutLine (right, bottom, text);
}

static int SCR_DrawReadouts (int right, int bottom, int fps, int clockmode, int speed)
{
	if (fps)
		SCR_DrawFPS (right, &bottom);
	if (clockmode)
		SCR_DrawClock (right, &bottom, clockmode);
	if (speed && cls.state == ca_active)
		SCR_DrawSpeed (right, &bottom);
	return bottom;
}
