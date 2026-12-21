/* r_lightstyles.c -- lightstyle animation for GL and software renderers
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#include <limits.h>
#include "quakedef.h"
#if defined(WEBSOFT)
#include "r_local.h"
#endif

cvar_t	r_lerplightstyles = {"r_lerplightstyles", "1", CVAR_ARCHIVE};	/* 0 steps, 1 smooth */
cvar_t	r_flatlightstyles = {"r_flatlightstyles", "0", CVAR_NONE};	/* 0 animate, 1 mean, 2 peak */

void R_AnimateLight (void)
{
	int	i, frame[3] = {-1, -1, -1};
	float	frac[3];
	int	mode = r_flatlightstyles.integer;
	qboolean flat = mode == 1 || mode == 2;

	int count = MAX_LIGHTSTYLES;

	/* Most maps use only the low slots. Reset the unused tail even
	 * when the previous map animated those slots. */
	while (count && !cl_lightstyle[count - 1].length)
		d_lightstylevalue[--count] = 256;

	for (i = 0; i < count; i++)
	{
		const lightstyle_t *ls = &cl_lightstyle[i];
		int first = CL_LightstyleHasRate (ls);
		int len = ls->length - first;

		if (!len)
			d_lightstylevalue[i] = 256;	/* empty or prefix only */
		else if (flat)
			d_lightstylevalue[i] = ((mode == 2 ? ls->peak : ls->average) - 'a') * 22;
		else if (len == 1)
			d_lightstylevalue[i] = (ls->map[first] - 'a') * 22;
		else
		{
			const char *map = ls->map + first;
			int rate = first ? ls->map[0] - '1' : 0;
			int pos, level;

			/* Only animated styles need a clock. Share the first
			 * conversion at each rate among its users this frame. */
			if (frame[rate] < 0)
			{
				float ticks = cl.time * (10 * (rate + 1));
				if (IS_NAN (ticks) || ticks < 0 || (double)ticks > INT_MAX)
					ticks = 0;
				frame[rate] = (int)ticks;
				frac[rate] = r_lerplightstyles.integer ? ticks - frame[rate] : 0;
			}
			pos = frame[rate] % len;
			level = (map[pos] - 'a') * 22;

			if (frac[rate])
			{
				int next = (map[pos + 1 == len ? 0 : pos + 1] - 'a') * 22;
				level = (int)(level + (next - level) * frac[rate]);
			}
			d_lightstylevalue[i] = level;
		}
	}
}
