/* gl_envmap.h -- cubemap chrome on alias models (#31), GL and SDL_GPU
 *
 * r_skychrome (0, off by default) is the strength.  A model reflects when its
 * skin ships a DarkPlaces-style "<skin>_reflect" mask, or a misc_modelpimp
 * granted it with spawnflag 128 (XF_ENVMAP; the skin's _gloss, else white,
 * is the mask then).  The cube is the current skybox's (gl_sky.c) or, when
 * the map's sky is not a skybox, a small grey-blue sky-over-ground gradient.
 *
 * It rides the TextEff chrome programs (gl_shader.c GLSL_TEXEFF), which
 * R_AliasProgram picks only for a chromed entity: their u_chrometex unit
 * carries the mask, a samplerCube at ENVMAP_TMU the cube, and the lmcoord
 * slot of the immediate vertex the octahedral eye-space normal.  An entity
 * that would get both cubemap chrome and jsHexen2's sphere-map chrome gets
 * the cubemap only, because both want that slot.  Never the instanced path,
 * whose records carry no normal: a chromed entity draws immediate, as
 * TextEff chrome does.  Desktop GL, GLES/WebGL2 and -gpu alike; the
 * software renderer has none of this (envmap.h's flag is still parsed).
 *
 * Copyright (C) 2026  Hexenwail contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#ifndef GL_ENVMAP_H
#define GL_ENVMAP_H

/* Units 0-17 are spoken for (gl_texteff.h); the cube is 18, and
 * RT_MAX_TEXTURE_UNITS (gl_texbind.h) covers it.  Its own unit, because a
 * cube and a 2D sampler must never read one unit in the same draw. */
#define ENVMAP_TMU	18

extern cvar_t	r_skychrome;
extern cvar_t	r_envmap_dynamic;
extern cvar_t	r_envmap_size;
extern cvar_t	r_envmap_faces;

void	R_EnvMap_Init (void);
void	R_EnvMap_Shutdown (void);
void	R_EnvMap_NewMap (void);
/* Point a freshly linked program's u_envmap at ENVMAP_TMU. */
void	R_EnvMap_InitProgram (GLuint program);
/* The fallback cube's lifetime, beside the other sentinels in gl_shader.c. */
void	R_EnvMap_CreateFallback (void);
void	R_EnvMap_DeleteFallback (void);
/* The cube a reflection samples this frame: the dynamic cube when active,
 * else the skybox's, else the fallback. */
GLuint	R_EnvMap_Cube (void);

/* Real-time dynamic cubemap capture (#185): off by default (r_envmap_dynamic 0).
 * BeginDynamic ensures the cubemap FBO, schedules 1..6 faces (all 6 on first
 * capture, resize, map change, or probe jump > ENVMAP_DYN_SNAP_DIST), binds
 * the FBO and sets capturing state.  BindFace attaches and clears one face.
 * EndDynamic restores the previous draw/read framebuffers and marks the cube
 * live for R_EnvMap_Cube() and R_EnvMap_BindAlias(). */
qboolean	R_EnvMap_Capturing (void);
qboolean	R_EnvMap_DynamicActive (void);
int		R_EnvMap_DynamicSize (void);
void		R_EnvMap_DisableDynamic (void);
qboolean	R_EnvMap_BeginDynamic (const float probe_org[3], int faces_out[6],
				       int *num_faces, int *size_out);
void		R_EnvMap_BindFace (int face);
void		R_EnvMap_EndDynamic (const float probe_org[3]);

/* Whether an entity of model `m` with pimp flags `pimpflags` may draw with
 * cubemap chrome; the instanced collector sends those to R_DrawAliasModel. */
qboolean	R_EnvMap_Wanted (const struct qmodel_s *m, int pimpflags);
/* Arm this entity's chrome for the base pass: true when it reflects.  mask
 * is its skin's _reflect (0 for none), gloss/orm its specular sidecar.
 * Clears the entity's TextEff chrome when it arms (see above). */
qboolean	R_EnvMap_SetAlias (qboolean pimp_granted, GLuint mask, GLuint gloss, qboolean orm);
void	R_EnvMap_ClearAlias (void);
qboolean	R_EnvMap_AliasOn (void);
/* The units and AliasFrag members, from R_SetAliasCausticsU, which every
 * alias-family draw path calls before its flush. */
void	R_EnvMap_BindAlias (void);

#endif /* GL_ENVMAP_H */
