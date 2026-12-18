/* Console slide, resize and instant transitions in both renderers (#1043). */
#include <assert.h>
#include "quakedef.h"
#include "scr_console.inc"

viddef_t vid;
client_static_t cls;
qboolean con_forcedup;
double host_frametime;
float scr_con_current, scr_conlines;

static void frame (qboolean open, float target, float expected)
{
	SCR_UpdateConsoleHeight (open);
	assert (scr_conlines == target);
	assert (!IS_NAN (scr_con_current) && scr_con_current == expected);
}

static void instant (float speed)
{
	scr_conspeed.value = speed;
	frame (true, 120, 120);
	frame (false, 0, 0);
}

int main (void)
{
	vid.height = 481;
	scr_conspeed.value = 300;
	host_frametime = 0.125;
	frame (true, 240, 37.5f);
	frame (true, 240, 75);
	frame (false, 0, 37.5f);
	host_frametime = 1;
	frame (false, 0, 0);
	frame (true, 240, 240);

	/* Forced consoles follow the window immediately. After release,
	 * start sliding from the new screen edge, not the old height. */
	con_forcedup = true;
	host_frametime = 0.125;
	frame (false, 481, 481);
	vid.height = 600;
	frame (true, 600, 600);
	con_forcedup = false;
	vid.height = 240;
	frame (true, 120, 202.5f);
	frame (true, 120, 165);
	frame (true, 120, 127.5f);
	frame (true, 120, 120);
	frame (false, 0, 82.5f);

	instant (0);
	instant (-300);
	instant (NAN);
	scr_conspeed.value = 300;
	host_frametime = 0;
	frame (true, 120, 0);
	cls.timedemo = true;
	instant (300);
	return 0;
}
