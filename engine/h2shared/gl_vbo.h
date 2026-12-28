/* gl_vbo.h -- VBO/VAO helpers and streaming immediate-mode replacement
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#ifndef GL_VBO_H
#define GL_VBO_H

/* Maximum vertices per GL_Imm batch */
#define GL_IMM_MAX_VERTS	8192

/* Streaming immediate-mode replacement.
 * Usage:
 *   GL_ImmBegin();
 *   for each vertex:
 *     GL_ImmTexCoord2f(s, t);
 *     GL_ImmColor4f(r, g, b, a);
 *     GL_ImmVertex3f(x, y, z);     // must be last — commits vertex
 *   GL_ImmEnd(GL_TRIANGLES, &gl_shader_flat);
 */

int	GL_ImmCount (void);
void	GL_ImmInvalidateState (void);	/* drop cached uniform state (after vid_restart, etc) */
/* R_BindVertexArray (0), for the draw loops that tidy up after whatever VAO
 * an entity left bound. */
void	GL_UnbindVertexArray (void);
/* The indexed draws (#340 P2d), from the bound VAO's element buffer: GL's
 * signatures, each GL arm the bare call, the -gpu arm rg_frame.c's
 * RG_DrawIndexed.  The buffer and vertex-array seams they read are in
 * gl_buffer.c (glquake.h). */
void	R_DrawElements (GLenum mode, GLsizei count, GLenum type, const void *indices);
void	R_DrawElementsInstanced (GLenum mode, GLsizei count, GLenum type, const void *indices,
				 GLsizei instancecount);
/* glDrawArrays (#340 P4e).  Under -gpu only a draw from a VAO with no
 * enabled attribute is routed (a bufferless fullscreen pass); anything else is
 * counted and dropped. */
void	R_DrawArrays (GLenum mode, GLint first, GLsizei count);
#ifndef USE_GLES
void	R_DrawElementsIndirect (GLenum mode, GLenum type, const void *indirect);
/* glMultiDrawElements (#340 P6a): the shadow maps' world and brush-entity
 * runs, and the world's texture-chain batches (P6h).  Desktop only, as WebGL2
 * has none.  Under -gpu one recorded draw and its runs (RG_MultiDrawIndexed,
 * #340 P6h; one RG_DrawIndexed per run before). */
void	R_MultiDrawElements (GLenum mode, const GLsizei *counts, GLenum type,
			     const void *const *offsets, GLsizei drawcount);
#endif
void	GL_ImmBegin (void);
/* For a batch of triangle fans, call before each fan's vertices, then
 * GL_ImmEnd (GL_TRIANGLES, ...). The batch must fit GL_IMM_MAX_VERTS. */
void	GL_ImmFan (int numverts);
void	GL_ImmVertex3f (float x, float y, float z);
void	GL_ImmColoredVertex (const float xyz[3], const float st[2], const float rgba[4]);
void	GL_ImmWaterVertex (float x, float y, float z, float s, float t);
void	GL_ImmParticleTriangle (const float *org, const float *up, const float *right,
				float scale, const float uv[3][2]);
void	GL_ImmParticleQuad (const float *org, const float *up, const float *right,
			    float scale, const float uv[4][2]);
void	GL_ImmVertex2f (float x, float y);
void	GL_ImmQuad2f (float x0, float y0, float x1, float y1,
		      float s0, float t0, float s1, float t1);
void	GL_ImmTexCoord2f (float s, float t);
void	GL_ImmLMCoord2f (float s, float t);
void	GL_ImmColor4f (float r, float g, float b, float a);
void	GL_ImmColor3f (float r, float g, float b);
void	GL_ImmColor4ubv (const unsigned char *c);
void	GL_ImmColor3ubv (const unsigned char *c);

struct glprogram_s;
void	GL_ImmEnd (GLenum mode, const struct glprogram_s *shader);
/* Draw a world VAO with the current immediate colour and shader state.
 * NULL indices: use the VAO's own element buffer at first. */
void	GL_ImmDrawBrush (const struct glprogram_s *shader, GLuint vao, GLuint ibo,
			 int first, int count, const unsigned int *indices);
void	GL_ImmDraw (GLenum mode);	/* draw without changing shader (caller manages program) */

/* Set alpha threshold for subsequent draws (0 = no discard, 0.666 = standard) */
void	GL_SetAlphaThreshold (float threshold);
/* Current threshold, so callers that must clobber it can restore the caller's
 * value rather than guessing the engine default.  uhexen2-nudx. */
float	GL_GetAlphaThreshold (void);
/* Force fragColor.a = 1.0 for confirmed-opaque draws.  v=1 to force, v=0 to
 * preserve color.a (ENTALPHA / DRF_TRANSLUCENT translucent paths).  Negative
 * leaves shader default.  uhexen2-khsa r13. */
void	GL_SetForceOpaqueAlpha (float v);
/* Current value, for the same reason GL_GetAlphaThreshold exists: a draw path
 * that sets its uniforms by hand must apply what the caller decided, not the
 * shader default.  uhexen2-7ok0.3. */
float	GL_GetForceOpaqueAlpha (void);
/* Underwater caustics for subsequent alias batches.  intensity 0 = off (the
 * default, and what every non-alias user of gl_shader_alias leaves it at).
 * The model matrix is the entity's model-only transform; salias_vert needs it
 * to recover world XY because u_modelview is view*model.  uhexen2-0gn3. */
void	GL_SetAliasCaustics (float intensity, float time);
/* Clustered dynamic lighting for the alias family, per batch (uhexen2-waum).
 * Converts blocklight units to the vertex-colour scale the alias programs work
 * in (R_AliasLightScale's /200 and the overbright boost); 0 switches the path
 * off.  Zero at rest -- every batch that is not an alias model needs it that
 * way, since gl_shader_alias is also the sprite / particle / warp-poly /
 * unlit-brush-poly program. */
void	GL_SetAliasDlight (float scale);
/* 0 amplitude is the resting state every batch but a liquid's must see.  The
 * world draw paths that bypass GL_ImmEnd pass 0 to R_SetWorldFrag themselves,
 * so lit water needs no program-side clear any more (#450 W2). */
void	GL_SetTurb (float amplitude, float time);	/* uhexen2-9o7u */
void	GL_SetAliasModelMatrix (const float *m);	/* 16 floats, column-major */
/* Read back the current values, for draw paths that bypass GL_ImmEnd and must
 * apply the identical state by hand (the PV_IQM skeletal path, uhexen2-7ok0.3). */
void	GL_GetAliasModelMatrix (float *out);		/* 16 floats */
void	GL_GetAliasCaustics (float *out2);
/* Material maps on alias skins (uhexen2-4kcb).  Both intensities 0 is the
 * resting state and disables the path; dir3 is the light direction in the
 * frame that program's v_matpos uses. */
void	GL_SetAliasMaterial (float nrm, float gloss, float glossexp, qboolean orm);
void	GL_SetAliasLightDir (const float *dir3);
void	GL_GetAliasMaterial (float *out4);
void	GL_GetAliasLightDir (float *out3);		/* 2 floats: intensity, time */
float	GL_GetAliasDlight (void);		/* uhexen2-waum */
/* Soft-particle depth fade for subsequent sprite batches (uhexen2-mf9u).
 * inv_dist is the reciprocal of the fade distance in world units, 0 = off
 * (the default, and what every non-sprite user of gl_shader_alias leaves it
 * at).  za/zb linearize a window-space depth to a view-space distance as
 * z = zb / (za - d); R_SoftParticleParams derives them from the live
 * projection matrix and depth range. */
void	GL_SetSoftParticles (float inv_dist, float za, float zb);

/* Init / shutdown */
void	GL_VBO_Init (void);
void	GL_VBO_Shutdown (void);

#endif /* GL_VBO_H */
