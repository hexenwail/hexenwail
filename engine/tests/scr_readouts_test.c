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

enum { RIGHT = 320, BOTTOM = 194 };
static int rows;
static char labels[4][32];

void Draw_String (int x, int y, const char *text)
{
	assert (rows < 4);
	assert (x + (int)strlen(text)*8 == RIGHT - 8);
	assert (y == BOTTOM - (rows + 1)*8);
	assert (strlen(text) < sizeof(labels[0]));
	strcpy (labels[rows++], text);
}

int main (void)
{
	int fps, clockmode, speed;

	cls.state = ca_active;
	cl.time = 125;
	cl.velocity[0] = 30;
	cl.velocity[1] = 40;
	cl.velocity[2] = 500;
	/* No speed sample yet: don't reserve a blank line above the clock. */
	assert (SCR_DrawReadouts (RIGHT, BOTTOM, 0, 1, 1) == BOTTOM - 8);
	assert (rows == 1 && !strcmp (labels[0], "2:05"));
	realtime = 3723;
	r_framecount = 60 * 3723;
	for (fps = 0; fps <= 1; fps++)
	for (clockmode = 0; clockmode <= 3; clockmode++)
	for (speed = 0; speed <= 1; speed++)
	{
		int bottom, i = 0;
		rows = 0;
		bottom = SCR_DrawReadouts (RIGHT, BOTTOM, fps, clockmode, speed);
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
		assert (rows == i && bottom == BOTTOM - 8*i);
	}
	cls.state = ca_disconnected;
	rows = 0;
	assert (SCR_DrawReadouts (RIGHT, BOTTOM, 0, 0, 1) == BOTTOM);
	assert (rows == 0);
	return 0;
}
