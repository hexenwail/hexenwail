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
	int	i, frame[3];
	float	frac[3];
	int	mode = r_flatlightstyles.integer;
	qboolean flat = mode == 1 || mode == 2;

	/* Keep GL's float frame boundaries at 10, 20 and 30 Hz. Before the
	 * start, or with an invalid clock, stay on the first frame. */
	if (!flat)
	{
		for (i = 0; i < 3; i++)
		{
			float ticks = cl.time * (10 * (i + 1));
			if (IS_NAN (ticks) || ticks < 0 || (double)ticks > INT_MAX)
				ticks = 0;
			frame[i] = (int)ticks;
			frac[i] = r_lerplightstyles.integer ? ticks - frame[i] : 0;
		}
	}

	for (i = 0; i < MAX_LIGHTSTYLES; i++)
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
			int pos = frame[rate] % len;
			int level = (map[pos] - 'a') * 22;

			if (frac[rate])
			{
				int next = (map[pos + 1 == len ? 0 : pos + 1] - 'a') * 22;
				level = (int)(level + (next - level) * frac[rate]);
			}
			d_lightstylevalue[i] = level;
		}
	}
}
