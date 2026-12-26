/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "scenarios.inc"

#ifdef STANDALONE
int main (void)
{
	scenarios(stdout);
	return fflush(stdout) || ferror(stdout);
}
#else
int input_trace (char *buffer, size_t size)
{
	FILE *out = fmemopen(buffer, size, "w");
	if (!out) return -1;
	scenarios(out);
	int ok = !fflush(out) && !ferror(out);
	long length = ftell(out);
	return fclose(out) || !ok ? -1 : (int)length;
}

/* Supply SDL and client state to the independent Rust policy grids. */
void input_start (void)
{
	start_pad();
	mwheelthreshold.value = 120;
}

void input_event (input_event_t *e, size_t size, size_t alignment, Uint32 type,
                  Uint32 scan, Uint32 sym, float wheel_y)
{
	assert(size == sizeof(*e) && alignment == _Alignof(input_event_t));
	*e = (input_event_t){.type = type, .code = scan, .which = sym,
	                     .down = type == SDL_EVENT_KEY_DOWN, .wheel = wheel_y};
}

void input_pointer (int destination, int enabled, float x, float y)
{
	dest = destination;
	ui_mouse.integer = enabled;
	px = x;
	py = y;
}

void input_sample (Sint16 x, Sint16 y, double dt, int swap, int invert, float *result)
{
	joy_swapmovelook.integer = swap;
	joy_invert.integer = invert;
	axes[0] = axes[3] = x;
	axes[1] = axes[2] = y;
	host_frametime = dt;
	cl.viewangles[YAW] = cl.viewangles[PITCH] = 0;
	move();
	result[0] = cl.analogmove.sidemove;
	result[1] = cl.analogmove.forwardmove;
	result[2] = cl.viewangles[YAW];
	result[3] = cl.viewangles[PITCH];
}
#endif
