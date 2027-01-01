/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2009 John Fitzgibbons and others
Copyright (C) 2007-2008 Kristian Duske
Copyright (C) 2010-2014 QuakeSpasm developers

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/

#ifndef GL_SKY_H
#define GL_SKY_H

extern char skybox_name[32];
extern float sky_wind_uv[2];	/* per-skybox wind UV offset (uhexen2-typa) */
extern float sky_wind_vec[3];	/* the same wind as a cubemap direction offset (uhexen2-ctk9) */
extern float sky_box_rot;	/* r_skybox_speed as a yaw angle for the cubemap (uhexen2-ctk9) */
extern cvar_t gl_farclip;	/* projection far plane; defined here because the
				 * ported sky code needed the name.  Read by
				 * R_SetupGL (uhexen2-li13). */
extern cvar_t r_fastsky;

void Sky_Init (void);
void Sky_NewMap (void);
void Sky_DrawSky (void);
void Sky_LoadTexture (texture_t *mt);
/* Swap the classic sky layers R_InitSky just built for <skyname>_solid /
 * <skyname>_alpha when a pack ships both (gl_warp.c, #785). */
void R_InitSkyReplacement (const char *skyname, const char *modelname);
void Sky_LoadSkyBox (const char *name);
/* The active skybox as one cubemap, 0 when the sky is not a skybox or its
 * faces would not make one.  The cubemap chrome reflects it (#31). */
GLuint Sky_EnvCubemap (void);
void Sky_LoadWindCfg (const char *name);
void Sky_UpdateWind (void);
void Sky_ProcessPoly (glpoly_t *p);
void Sky_CacheFlush (void);
/* vid_restart context teardown/rebuild.  Not Sky_CacheFlush: that deletes GL
 * names the new context has already reissued (issue #205). */
void Sky_ContextLost (void);
void Sky_ContextRestored (void);

/* Skyrooms (#1304 S1): a second scene rendered from a camera inside the map
 * (worldspawn _skyroom / skyroom key or `skyroom` cvar) behind sky surfaces. */
extern cvar_t r_skyroom;
extern cvar_t skyroom;
extern qboolean r_skyroom_pass;
extern qboolean r_skyroom_active;
qboolean Sky_SkyroomEnabled (void);
qboolean Sky_SkyroomCamera (const float vieworg[3], const float viewangles[3],
			    double time, float out_org[3], float out_angles[3]);

#endif /* GL_SKY_H */
