/*
 * gl_waterreflect.h -- planar water reflections (#30), GL and SDL_GPU
 *
 * One reflection a frame, for the level water plane that covers the most of
 * the view.  R_RenderView, between the view's R_RenderScene and its liquids:
 *
 *   R_WaterReflect_Choose     picks the plane from the liquid chains the
 *                             view's world walk left for R_DrawWaterSurfaces
 *   R_WaterReflect_Stash      sets those chains aside: the mirrored pass
 *                             re-links the same surfaces, and the links are
 *                             intrusive
 *   R_WaterReflect_Begin      binds and clears the target; r_waterpass on
 *     ... R_RenderScene from the mirrored eye (gl_rmain.c) ...
 *   R_WaterReflect_End        r_waterpass off, the previous framebuffer back
 *   R_WaterReflect_Unstash    the view's liquid chains back, in order
 *
 * During the pass R_SetupGL takes the target's viewport
 * (R_WaterReflect_Viewport), flips like a floor mirror and, last, swaps the
 * projection's depth row for the oblique near plane (R_WaterReflect_Oblique);
 * the GPU world cull, the Hi-Z history, SSAO and the shadow maps stay the
 * view's.  Then EmitWaterPolys asks R_WaterReflect_Surface for each liquid
 * face and draws the chosen plane's water faces through the WATER_REFLECTION
 * programs with the texture on u_watertex's unit (waterreflect.inc).
 *
 * r_water_planar is 0 by default: off, every frame as it was.
 *
 * Copyright (C) 2026  Hexenwail contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#ifndef GL_WATERREFLECT_H
#define GL_WATERREFLECT_H

extern cvar_t	r_water_planar;

/* r_waterpass (glquake.h, beside `mirror') is true only while the mirrored
 * view renders. */

void	R_WaterReflect_Init (void);	/* the cvar, from R_Init */
void	R_WaterReflect_Shutdown (void);	/* the target, before the context goes */

/* Forget last frame's reflection: from R_RenderView, before anything draws,
 * so no liquid samples a texture this frame did not render. */
void	R_WaterReflect_BeginFrame (void);

/*
 * The plane to reflect in, from the liquid chains the view's world walk
 * built: the level water plane under the eye with the largest
 * WaterReflect_PolyScore, world faces only.  False when r_water_planar is 0
 * or nothing qualifies; else *height, the target scale and whether
 * entities are drawn.
 */
qboolean R_WaterReflect_Choose (const float eye[3], float *height, float *scale, int *entities);

void	R_WaterReflect_Stash (void);
void	R_WaterReflect_Unstash (void);

/* Size the target to the framebuffer being drawn into, bind and clear it.
 * False, with nothing bound, when the target cannot be made. */
qboolean R_WaterReflect_Begin (void);
void	R_WaterReflect_End (void);

/* R_SetupGL, during the pass: the view's viewport, scaled into the target. */
void	R_WaterReflect_Viewport (int x, int y, int w, int h);
/* R_SetupGL's last step during the pass: the water as the near plane. */
void	R_WaterReflect_Oblique (void);

/* EmitWaterPolys, during the pass: the reflecting plane's own faces, which
 * the clip plane a unit under them does not remove. */
qboolean R_WaterReflect_Hidden (const msurface_t *fa);

/*
 * EmitWaterPolys: whether this liquid face shows the reflection, and if so
 * binds the texture and writes FragParams' water lanes.  Pair a true return
 * with R_WaterReflect_Release after the face's draw.
 */
qboolean R_WaterReflect_Surface (const msurface_t *fa);
void	R_WaterReflect_Release (void);

#endif	/* GL_WATERREFLECT_H */
