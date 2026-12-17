/* Readouts are right-aligned on the info canvas. The centered status bar
 * can have a different scale and overlaps the view at viewsize 110, so
 * sb_lines (the 3D viewport reservation) cannot tell us where it ends. */
typedef struct
{
	int right, bottom;
	int bar_right, bar_top;
} scr_readouts_t;

static scr_readouts_t SCR_ReadoutCorner (int w, int h, int screenw, int screenh,
					int barw, int barh, int occupied)
{
	scr_readouts_t corner = {w, h, 0, h};
	if (occupied > 0)
	{
		int end = (screenw - barw) / 2 + barw;
		/* Round outward, including fractional scales and odd gutters. */
		corner.bar_right = (int)ceil ((double)end * w / screenw);
		corner.bar_top = h - (int)ceil ((double)occupied * barh * h /
						(UI_SBAR_CANVAS_HEIGHT * (double)screenh));
	}
	return corner;
}

static void SCR_ReadoutLine (scr_readouts_t *corner, const char *text)
{
	int x = corner->right - (int)strlen(text) * 8 - 8;
	if (x < corner->bar_right && corner->bottom > corner->bar_top)
		corner->bottom = corner->bar_top;
	corner->bottom -= 8;
	Draw_String (x, corner->bottom, text);
}

static void SCR_DrawFPS (scr_readouts_t *corner)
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
	SCR_ReadoutLine (corner, text);
}

static void SCR_DrawClock (scr_readouts_t *corner, int mode)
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
		SCR_ReadoutLine (corner, text);
	}

	/* Level time in game-clock mode, host uptime above the wall clock. */
	seconds = (int)(mode >= 2 ? realtime : cl.time);
	minutes = seconds / 60;
	seconds %= 60;
	if (minutes >= 60)
		q_snprintf (text, sizeof(text), "%d:%02d:%02d", minutes / 60, minutes % 60, seconds);
	else
		q_snprintf (text, sizeof(text), "%d:%02d", minutes, seconds);
	SCR_ReadoutLine (corner, text);
}

static void SCR_DrawSpeed (scr_readouts_t *corner)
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
	SCR_ReadoutLine (corner, text);
}

static void SCR_DrawReadouts (scr_readouts_t *corner, int fps, int clockmode, int speed)
{
	if (fps)
		SCR_DrawFPS (corner);
	if (clockmode)
		SCR_DrawClock (corner, clockmode);
	if (speed && cls.state == ca_active)
		SCR_DrawSpeed (corner);
}
