/* SPDX-License-Identifier: GPL-2.0-or-later */
/* cl_particles.h -- particle packet payloads shared by H2 and HW */
#ifndef CL_PARTICLES_H
#define CL_PARTICLES_H

static inline void CL_ReadParticleCoords (vec3_t coords)
{
	int i;

	for (i = 0; i < 3; i++)
		coords[i] = MSG_ReadCoord ();
}

static inline int CL_ReadParticleEffect (vec3_t origin, vec3_t direction, int *color)
{
	int i, count;

	CL_ReadParticleCoords (origin);
	for (i = 0; i < 3; i++)
		direction[i] = MSG_ReadChar () * (1.0f / 16.0f);
	count = MSG_ReadByte ();
	*color = MSG_ReadByte ();
	return count == 255 ? 1024 : count;
}

static inline void CL_ReadParticleEffect2 (vec3_t origin, vec3_t dmin, vec3_t dmax,
		int *color, int *count, int *effect)
{
	int i;

	CL_ReadParticleCoords (origin);
	for (i = 0; i < 3; i++)
		dmin[i] = MSG_ReadFloat ();
	for (i = 0; i < 3; i++)
		dmax[i] = MSG_ReadFloat ();
	*color = MSG_ReadShort ();
	*count = MSG_ReadByte ();
	*effect = MSG_ReadByte ();
}

static inline void CL_ReadParticleEffect3 (vec3_t origin, vec3_t box,
		int *color, int *count, int *effect)
{
	int i;

	CL_ReadParticleCoords (origin);
	for (i = 0; i < 3; i++)
		box[i] = MSG_ReadByte ();
	*color = MSG_ReadShort ();
	*count = MSG_ReadByte ();
	*effect = MSG_ReadByte ();
}

static inline void CL_ReadParticleEffect4 (vec3_t origin, float *radius,
		int *color, int *count, int *effect)
{
	CL_ReadParticleCoords (origin);
	*radius = MSG_ReadByte ();
	*color = MSG_ReadShort ();
	*count = MSG_ReadByte ();
	*effect = MSG_ReadByte ();
}

#endif /* CL_PARTICLES_H */
