/*
 * cl_steplerp.h -- the lerp window for step-moving entities (#1196)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#ifndef CL_STEPLERP_H
#define CL_STEPLERP_H

/* A step mover (U_NOLERP: MOVETYPE_STEP monsters) only moves when it thinks,
 * so r_lerpmove blends each new position over one think interval.  Ironwail
 * gets that interval from the server: a fixed 0.1 s, or the U_LERPFINISH
 * byte SV_RunThink derives from nextthink (Ironwail origin/master d5979e28,
 * Quake/r_alias.c R_SetupEntityTransform, Quake/sv_phys.c SV_RunThink).  The
 * Hexen II protocols carry no such byte outside protocol 19, and Hexen II
 * monsters think at 0.05 s where Quake's think at 0.1 s, so the client
 * measures the interval instead.
 *
 * It used to measure the time between two origin changes.  A think that
 * does not move the entity is not an origin change: Quake's walk cycles
 * have zero-distance frames (army, dog, ogre, ...), so the measurement
 * spanned two thinks, the next step was blended over twice its interval,
 * fell half short, and the step after it had to catch up -- the stop-go
 * judder of #1196.  A think shows on the wire as a change of origin, angles
 * or frame, and the frame changes on every think of an animating monster,
 * so this measures between thinks, at the server times the updates carry
 * (msgtime), not at the render frame that first noticed them.
 *
 * lastthink: msgtime of the previous think, 0 for none; window: the current
 * interval.  Returns the new interval.  Gaps outside (0, 0.5] s -- a second
 * update in one message, or an entity back from a PVS gap -- keep the old
 * interval, as the origin-change measurement did. */
#define	STEPLERP_DEFAULT	0.1f
#define	STEPLERP_MAX		0.5

static inline float CL_StepThinkInterval (double *lastthink, float window, double msgtime)
{
	if (*lastthink > 0.0)
	{
		double	gap = msgtime - *lastthink;

		if (gap > 0.0 && gap <= STEPLERP_MAX)
			window = (float)gap;
	}
	*lastthink = msgtime;
	return window > 0.0f ? window : STEPLERP_DEFAULT;
}

#endif	/* CL_STEPLERP_H */
