/* HexenWorld clock from engine/hexen2/cl_hw_clock.inc before #2136.
 * Copyright (C) 2026 Hexenwail contributors.
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */
/* Parse time: a complete entity update was read. */
static void HWCL_ClockEntityUpdate (hwcl_clock_t *clock, double now)
{
	clock->update_pending = true;
	clock->update_time = now;
}

static void HWCL_ClockServerTime (hwcl_clock_t *clock, double server_time,
		double now)
{
	clock->server_time_offset = server_time - now;
}

/* Once per rendered frame, before the entities are copied: if an update
 * arrived, shift it into mtime[].  Several updates inside one frame count
 * once; the entity copies only ever see the newest of them.  Returns true
 * when the caller must shift its own msg_origins/msg_angles history. */
static qboolean HWCL_ClockLatch (hwcl_clock_t *clock, double mtime[2])
{
	if (!clock->update_pending)
		return false;
	clock->update_pending = false;
	mtime[1] = mtime[0];
	mtime[0] = clock->update_time;
	return true;
}

/* An entity's msg_origins or msg_angles, [0] newest.  HWCL_ApplyState
 * runs every rendered frame, so the history may only move when an update
 * arrived: shifting it every frame, as the first port did, left [1] == [0]
 * from the second frame on and nothing ever interpolated.
 *
 * reset is first sight of the entity in this slot (new, back in view, or a
 * different model): there is no previous sample, so both ends take the new
 * one, as CL_ParseUpdate's forcelink does for a new or dropped entity in
 * Hexen II and Quake.  Without
 * it [1] kept whatever the slot held -- zero after HWCL_ClearEntity -- and
 * once the forcelink frame had snapped the entity to [0], the frames after
 * it slid it back toward that stale point until the next update (#567). */
static void HWCL_ClockPushSample (vec3_t history[2], const vec3_t value,
		qboolean new_update, qboolean reset)
{
	if (new_update)
		VectorCopy (history[0], history[1]);
	VectorCopy (value, history[0]);
	if (reset)
		VectorCopy (value, history[1]);
}

/* The fraction between msg_origins[1] and msg_origins[0] to draw at time
 * now.  Unlike CL_LerpPoint it never writes the clock back. */
static float HWCL_ClockLerpFrac (double now, const double mtime[2],
		qboolean nolerp)
{
	double f = mtime[0] - mtime[1];
	double frac;

	if (nolerp || f <= 0)
		return 1;
	/* Same bound as CL_LerpPoint: after a stall or the first update of a
	 * level, catch up within 0.1 s instead of sliding across the gap. */
	if (f > 0.1)
		f = 0.1;
	frac = (now - mtime[0]) / f;
	if (frac < 0)
		return 0;
	if (frac > 1)
		return 1;
	return (float)frac;
}
