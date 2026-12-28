/* SPDX-License-Identifier: GPL-2.0-or-later
 * Client pools owned by the entity and viewmodel replay drivers.
 */
typedef struct { void *data; size_t size; } cl_reset_region_t;
const struct {
	const qboolean *active;
	cl_reset_region_t client;
	entity_t *statics;
	const int *count;
	size_t stride;
	sizebuf_t *message;
	cl_reset_region_t frags, entities, lights, styles;
	efrag_t **free;
	byte *frame, *sequence, *reference, *last, *last_sequence, *build;
} CL_ResetFields = {
	&sv.active, { &cl, sizeof(cl) }, cl_static_entities, &cl.num_statics, sizeof(entity_t), &cls.message,
	{ cl_efrags, sizeof(cl_efrags) }, { cl_entities, sizeof(cl_entities) },
	{ cl_dlights, sizeof(cl_dlights) }, { cl_lightstyle, sizeof(cl_lightstyle) },
	&cl.free_efrags, &cl.current_frame, &cl.current_sequence, &cl.reference_frame,
	&cl.last_frame, &cl.last_sequence, &cl.need_build
};
