/* SPDX-License-Identifier: GPL-2.0-or-later
 * Native renderer and host boundary for persistent client effects.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 */
extern int CL_BeginEffect (int override_type, int hw, int protocol, int js, byte *map);

void CL_PuffVelocity (int i, vec3_t velocity)
{
	float s, c;
	q_sincosdeg (i * 45, &s, &c);
	velocity[0] = 10 * c;
	velocity[1] = 10 * s;
	velocity[2] = 0;
}

static void CL_ParseEffectInternal (int override_type, qboolean hexenworld)
{
	if (CL_BeginEffect (override_type, hexenworld, cl_protocol,
	                    H2_JSProtocol19 (cl_protocol), vid.colormap) < 0)
		Host_Error ("%s: bad type", __thisfunc__);
}

void CL_ParseEffect (void)
{
	CL_ParseEffectInternal (-1, false);
}

void CL_ParseHWEffect (int type)
{
	CL_ParseEffectInternal (type, true);
}

/* Preserve the native argument evaluation order of the two random draws. */
void CL_SheepParticles (vec3_t origin)
{
	R_RunParticleEffect4 (origin, 7, 144 + rand() % 15, pt_explode2, 1 + rand() % 5);
}
