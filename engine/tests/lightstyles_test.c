/* Exercise lightstyle setup and the shared renderer's 8.8 output (#1053). */
#include <assert.h>
#include "quakedef.h"

client_state_t cl;
const double *const r_lightstyle_time = &cl.time;
lightstyle_t cl_lightstyle[MAX_LIGHTSTYLES];
int d_lightstylevalue[256];

static void SetStyle (int index, const char *map)
{
	lightstyle_t *ls = &cl_lightstyle[index];
	strcpy (ls->map, map);
	ls->length = strlen (map);
	CL_SetLightstyleLevels (ls);
}

static void Sample (double time, int lerp, int flat)
{
	cl.time = time;
	r_lerplightstyles.integer = lerp;
	r_flatlightstyles.integer = flat;
	R_AnimateLight ();

	assert (d_lightstylevalue[5] == 256);
	assert (d_lightstylevalue[6] == 256);
	assert (d_lightstylevalue[7] == 256);
	assert (d_lightstylevalue[8] == 256);
	assert (d_lightstylevalue[9] == 264);
	assert (d_lightstylevalue[MAX_LIGHTSTYLES - 1] == 550);
}

int main (void)
{
	int i;
	SetStyle (0, "agmq");
	SetStyle (1, "1agmq");
	SetStyle (2, "2agmq");
	SetStyle (3, "3agmq");
	SetStyle (4, "az");
	SetStyle (5, "");
	SetStyle (6, "1");
	SetStyle (7, "2");
	SetStyle (8, "3");
	SetStyle (9, "m");
	SetStyle (MAX_LIGHTSTYLES - 1, "3z");

	/* Frames 1.25, 2.5 and 3.75: 30 Hz blends back to the first letter. */
	Sample (0.125, 1, 0);
	assert (d_lightstylevalue[0] == 165);
	assert (d_lightstylevalue[1] == 165);
	assert (d_lightstylevalue[2] == 308);
	assert (d_lightstylevalue[3] == 88);
	assert (d_lightstylevalue[4] == 412); /* abrupt change, truncate after blending */

	Sample (0.125, 0, 0);
	assert (d_lightstylevalue[0] == 132);
	assert (d_lightstylevalue[1] == 132);
	assert (d_lightstylevalue[2] == 264);
	assert (d_lightstylevalue[3] == 352);
	assert (d_lightstylevalue[4] == 550);

	Sample (0.4, 1, 0);
	for (i = 0; i <= 4; i++)
		assert (d_lightstylevalue[i] == 0);

	Sample (0.125, 1, 1);
	for (i = 0; i <= 3; i++)
		assert (d_lightstylevalue[i] == 176);
	assert (d_lightstylevalue[4] == 264); /* mean letter, not mean scaled level */
	Sample (0.125, 0, 2);
	for (i = 0; i <= 3; i++)
		assert (d_lightstylevalue[i] == 352);
	assert (d_lightstylevalue[4] == 550);

	/* Neither a negative index nor a negative blend fraction is valid. */
	SetStyle (0, "ma");
	SetStyle (3, "3ma");
	Sample (-0.125, 1, 0);
	assert (d_lightstylevalue[0] == 264 && d_lightstylevalue[3] == 264);
	Sample (-0.01, 1, 0);
	assert (d_lightstylevalue[0] == 264 && d_lightstylevalue[3] == 264);
	Sample (3.0e9, 1, 0);
	assert (d_lightstylevalue[0] == 264 && d_lightstylevalue[3] == 264);
	Sample (NAN, 1, 0);
	assert (d_lightstylevalue[0] == 264 && d_lightstylevalue[3] == 264);
	/* The clock is rounded to float after multiplying in double; 2^31
	 * is outside the signed frame range, even though (float)INT_MAX equals it. */
	SetStyle (0, "azm");
	Sample (0.094, 1, 0);
	assert (d_lightstylevalue[0] == 517); /* early clock rounding or double blending gives 516 */
	Sample (0.099999999, 1, 0);
	assert (d_lightstylevalue[0] == 550);
	Sample (214748364.8, 1, 0);
	assert (d_lightstylevalue[0] == 0);

	/* Dropping the highest style must clear the previous map's value
	 * without skipping the last remaining style. */
	SetStyle (MAX_LIGHTSTYLES - 1, "");
	R_AnimateLight ();
	assert (d_lightstylevalue[9] == 264);
	for (i = 10; i < MAX_LIGHTSTYLES; i++)
		assert (d_lightstylevalue[i] == 256);
	memset (cl_lightstyle, 0, sizeof(cl_lightstyle));
	R_AnimateLight ();
	for (i = 0; i < MAX_LIGHTSTYLES; i++)
		assert (d_lightstylevalue[i] == 256);
	return 0;
}
