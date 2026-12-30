/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CL_PARSE_RENDERER_H
#define CL_PARSE_RENDERER_H

/* Renderer bindings for cl_parse_h2.rs and its standalone packet callers. */
typedef struct {
	byte *const *colors;
	byte *global;
	size_t name, path, numframes, sync, flags, glow;
	int rand_max;
	byte *const *translation;
	const int *offsets;
} cl_parse_renderer_t;

#endif
