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

enum { RIGHT = 320, BOTTOM = 240 - 46 - 23 };
static int expected_right = RIGHT, expected_bottom = BOTTOM;
static int rows;
static char labels[4][32];

void Draw_String (int x, int y, const char *text)
{
	assert (rows < 4);
	assert (x + (int)strlen(text)*8 == expected_right - 8);
	assert (y == expected_bottom - (rows + 1)*8);
	assert (strlen(text) < sizeof(labels[0]));
	strcpy (labels[rows++], text);
}

int main (void)
{
	int fps, clockmode, speed;
	scr_corner_t corner = {RIGHT, 240, 0, 0};
	scr_corner_t initial;

	SCR_ReserveBar (&corner, 320, 240, 320, 167, 69);
	initial = corner;

	cls.state = ca_active;
	cl.time = 125;
	cl.velocity[0] = 30;
	cl.velocity[1] = 40;
	cl.velocity[2] = 500;
	/* No speed sample yet: don't reserve a blank line above the clock. */
	SCR_DrawReadouts (&corner, 0, 1, 1);
	assert (corner.bottom == BOTTOM - 8);
	assert (rows == 1 && !strcmp (labels[0], "2:05"));
	realtime = 3723;
	r_framecount = 60 * 3723;
	for (fps = 0; fps <= 1; fps++)
	for (clockmode = 0; clockmode <= 3; clockmode++)
	for (speed = 0; speed <= 1; speed++)
	{
		int i = 0;
		rows = 0;
		corner = initial;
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
		assert (rows == i && corner.bottom == (i ? BOTTOM - 8*i : 240));
	}
	cls.state = ca_disconnected;
	rows = 0;
	corner = initial;
	SCR_DrawReadouts (&corner, 0, 0, 1);
	assert (corner.bottom == 240);
	assert (rows == 0);

	/* 2x info over a 1x bar: the FPS line fits alongside, even with
	 * a bar drawn at viewsize 110. */
	expected_right = 400;
	expected_bottom = 300;
	corner = (scr_corner_t){400, 300, 0, 0};
	SCR_ReserveBar (&corner, 800, 600, 320, 167, 69);
	SCR_DrawReadouts (&corner, 1, 0, 0);
	assert (rows == 1);

	/* A 2x expanded bar must clear the same text. */
	rows = 0;
	expected_bottom = 300 - 167;
	corner = (scr_corner_t){400, 300, 0, 0};
	SCR_ReserveBar (&corner, 800, 600, 640, 334, 167);
	SCR_DrawReadouts (&corner, 1, 0, 0);
	assert (rows == 1);

	/* Odd scales: 69/2 rounds up to 35, not down to 34. */
	rows = 0;
	expected_right = 320;
	expected_bottom = 240 - 35;
	corner = (scr_corner_t){320, 240, 0, 0};
	SCR_ReserveBar (&corner, 640, 480, 480, 167, 69);
	SCR_DrawReadouts (&corner, 1, 0, 0);
	assert (rows == 1);

	/* A hidden or replaced HUD does not reserve stale space. */
	rows = 0;
	expected_bottom = 240;
	corner = (scr_corner_t){320, 240, 0, 0};
	SCR_DrawReadouts (&corner, 1, 0, 0);
	assert (rows == 1);
	return 0;
}
