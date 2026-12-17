/* Check the strings and positions sent to the HUD, not just the number
 * of enabled cvars: wall-clock modes draw two lines (#895). */
#include <assert.h>
#include <time.h>
#include "quakedef.h"
#include "scr_readouts.inc"

client_state_t cl;
client_static_t cls;
double realtime;
int r_framecount;

static int right, bottom;
static int rows;
static char labels[4][32];

void Draw_String (int x, int y, const char *text)
{
	assert (rows < 4);
	assert (x + (int)strlen(text)*8 == right - 8);
	assert (y == bottom - (rows + 1)*8);
	assert (strlen(text) < sizeof(labels[0]));
	strcpy (labels[rows++], text);
}

static void check_corner (int w, int h, int screenw, int screenh, int barw, int barh,
			  int occupied, int expected)
{
	scr_readouts_t corner = SCR_ReadoutCorner (w, h, screenw, screenh, barw, barh, occupied);
	right = w;
	bottom = expected;
	rows = 0;
	SCR_DrawReadouts (&corner, 1, 0, 0);
	assert (rows == 1 && corner.bottom == expected - 8);
}

int main (void)
{
	int fps, clockmode, speed;
	scr_readouts_t corner;
	const int barh = UI_SBAR_CANVAS_HEIGHT;

	cls.state = ca_active;
	cl.time = 125;
	cl.velocity[0] = 30;
	cl.velocity[1] = 40;
	cl.velocity[2] = 500;
	/* No speed sample yet: don't reserve a blank line above the clock. */
	right = 320;
	bottom = 171;
	corner = SCR_ReadoutCorner (320, 240, 320, 240, 320, barh, 69);
	SCR_DrawReadouts (&corner, 0, 1, 1);
	assert (corner.bottom == bottom - 8);
	assert (rows == 1 && !strcmp (labels[0], "2:05"));
	realtime = 3723;
	r_framecount = 60 * 3723;
	/* FPS needs 64 units plus its 8-unit right margin. */
	check_corner (320, 240, 320, 240, 320, barh, 69, 171);
	check_corner (320, 240, 320, 240, 320, barh, 167, 73);
	check_corner (320, 240, 320, 240, 320, barh, 193, 47);
	check_corner (320, 240, 320, 240, 320, barh, 30, 210);
	check_corner (320, 240, 320, 240, 320, barh, 0, 240);
	check_corner (462, 300, 462, 300, 320, barh, 69, 231);
	check_corner (463, 300, 463, 300, 320, barh, 69, 300);
	check_corner (400, 300, 800, 600, 640, 2*barh, 69, 231);
	/* Expanded bar at 2x: clear its skulls and the open inventory. */
	check_corner (400, 300, 800, 600, 640, 2*barh, 167, 133);
	check_corner (400, 300, 800, 600, 640, 2*barh, 193, 107);
	check_corner (400, 300, 800, 600, 320, barh, 69, 300);
	check_corner (320, 240, 800, 600, 640, 2*barh, 69, 184);
	/* Fractional clearance must round 69/2 up to 35, not down to 34. */
	check_corner (320, 240, 640, 480, 480, barh, 69, 205);
	right = 320;
	bottom = 171;
	for (fps = 0; fps <= 1; fps++)
	for (clockmode = 0; clockmode <= 3; clockmode++)
	for (speed = 0; speed <= 1; speed++)
	{
		int i = 0;
		rows = 0;
		corner = SCR_ReadoutCorner (320, 240, 320, 240, 320, barh, 69);
		SCR_DrawReadouts (&corner, fps, clockmode, speed);
		if (fps)
			assert (strstr (labels[i++], "60 FPS"));
		if (clockmode == 1)
			assert (!strcmp (labels[i++], "2:05"));
		else if (clockmode >= 2)
		{
			assert (strlen (labels[i++]) == (clockmode == 3 ? 8 : 5));
			assert (!strcmp (labels[i++], "1:02:03"));
		}
		if (speed)
			assert (!strcmp (labels[i++], "50"));
		assert (rows == i && corner.bottom == (i ? bottom - 8*i : 240));
	}
	cls.state = ca_disconnected;
	rows = 0;
	corner = SCR_ReadoutCorner (320, 240, 320, 240, 320, barh, 69);
	SCR_DrawReadouts (&corner, 0, 0, 1);
	assert (corner.bottom == 240);
	assert (rows == 0);
	return 0;
}
