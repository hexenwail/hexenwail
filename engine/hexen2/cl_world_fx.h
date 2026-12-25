/* SPDX-License-Identifier: GPL-2.0-or-later */
/* cl_world_fx.h -- rain and colored explosion payloads shared by H2 and HW */
#ifndef CL_WORLD_FX_H
#define CL_WORLD_FX_H

typedef enum { CL_FX_H2, CL_FX_HW } cl_fx_wire_t;

static inline void CL_ReadParticleExplosion (vec3_t origin, int *color,
		int *radius, int *counter)
{
	int i;

	for (i = 0; i < 3; i++)
		origin[i] = MSG_ReadCoord ();
	*color = MSG_ReadShort ();
	*radius = MSG_ReadShort ();
	*counter = MSG_ReadShort ();
}

static inline void CL_ReadRainEffect (vec3_t origin, vec3_t size,
		int *x_dir, int *y_dir, int *color, int *count, cl_fx_wire_t wire)
{
	int i;

	for (i = 0; i < 3; i++)
		origin[i] = MSG_ReadCoord ();
	for (i = 0; i < 3; i++)
		size[i] = MSG_ReadCoord ();
	*x_dir = wire == CL_FX_HW ? MSG_ReadAngle () : H2_ReadAngle (cl_protocol);
	*y_dir = wire == CL_FX_HW ? MSG_ReadAngle () : H2_ReadAngle (cl_protocol);
	*color = MSG_ReadShort ();
	*count = MSG_ReadShort ();
}

#endif /* CL_WORLD_FX_H */
