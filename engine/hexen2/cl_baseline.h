/* SPDX-License-Identifier: GPL-2.0-or-later */
/* cl_baseline.h -- svc_spawnbaseline (after its entity number) and svc_spawnstatic */
#ifndef CL_BASELINE_H
#define CL_BASELINE_H

/* H2 validates this signed short before consuming any more of the record.
 * HexenWorld always consumes the rest, even for discarded entities. */
static inline int CL_ReadBaselineModel (void)
{
	return MSG_ReadShort ();
}

/* Keep MSG_ReadByte's -1 on short reads until the destination is known:
 * HW packet baselines store ints, renderer baselines store bytes. */
typedef struct
{
	int frame, colormap, skin, scale, drawflags, abslight;
} cl_baseline_fields_t;

typedef enum { BASELINE_H2, BASELINE_HW } cl_baseline_wire_t;

static inline cl_baseline_fields_t CL_ReadBaselineFields (vec3_t origin,
		vec3_t angles, cl_baseline_wire_t wire)
{
	cl_baseline_fields_t fields;
	int i;

	fields.frame = MSG_ReadByte ();
	fields.colormap = MSG_ReadByte ();
	fields.skin = MSG_ReadByte ();
	fields.scale = MSG_ReadByte ();
	fields.drawflags = MSG_ReadByte ();
	fields.abslight = MSG_ReadByte ();
	for (i = 0; i < 3; i++)
	{
		origin[i] = MSG_ReadCoord ();
		angles[i] = wire == BASELINE_HW ? MSG_ReadAngle () : H2_ReadAngle (cl_protocol);
	}
	return fields;
}

static inline void CL_ReadEntityBaselineFields (entity_state3_t *base, cl_baseline_wire_t wire)
{
	cl_baseline_fields_t fields = CL_ReadBaselineFields (base->origin, base->angles, wire);

	base->frame = fields.frame;
	base->colormap = fields.colormap;
	base->skin = fields.skin;
	base->scale = fields.scale;
	base->drawflags = fields.drawflags;
	base->abslight = fields.abslight;
}

#endif /* CL_BASELINE_H */
