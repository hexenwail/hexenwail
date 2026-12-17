/* gl_display_math.h -- jsHexen2 display geometry (GL and ES) */
#ifndef GL_DISPLAY_MATH_H
#define GL_DISPLAY_MATH_H

#include <math.h>

/* Start with the player's projection, including Hor+ and zoom. The two
 * oscillations narrow opposite axes half a cycle apart. Keep both positive
 * even in very narrow windows or at maximum zoom. */
static inline void JS_DeformProjection (double time, double amount, double fov_y,
					double znear, double *xmax, double *ymax)
{
	const double pi = 3.14159265358979323846;
	double phase, aspect;

	if (amount <= 0)
		return;
	if (amount > 5)
		amount = 5;
	phase = sin (time * 0.27 * pi);
	aspect = *xmax / *ymax;
	aspect = fmax (0.1 * aspect, aspect - 0.05 * amount * (1 - phase));
	fov_y = fmax (0.1 * fov_y, fov_y - amount * (1 + phase));
	*ymax = znear * tan (fov_y * pi / 360);
	*xmax = *ymax * aspect;
}

/* The old square workspace was a power of two limited by the smaller
 * screen backing texture. Allocate only the part occupied by the view. */
static inline void JS_BloomSize (float requested, int screen_w, int screen_h,
				 int view_w, int view_h, int *w, int *h)
{
	int edge = 32;
	while (edge < requested && edge < screen_w && edge < screen_h)
		edge *= 2;
	if (view_w >= view_h)
	{
		*w = edge;
		*h = edge * view_h / view_w;
		if (*h < 1) *h = 1;
	}
	else
	{
		*h = edge;
		*w = edge * view_w / view_h;
		if (*w < 1) *w = 1;
	}
}

#endif /* GL_DISPLAY_MATH_H */
