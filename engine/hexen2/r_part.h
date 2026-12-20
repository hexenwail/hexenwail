/* r_part.h -- exported functions from r_part.c
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#ifndef __R_PART_H
#define __R_PART_H

/* Map leak path from maps/<map>.pts, loaded by the `pointfile` command and
 * drawn as direction arrows by R_ShowPointFile (Ironwail 26902e0e2).  The
 * cap is on stored points, which R_ReadPointFile_f has already collapsed
 * along straight runs, so it bounds direction changes rather than raw file
 * lines.  Stored by r_part.c, which every renderer compiles; only the
 * drawing side is GL-specific. */
#define MAX_POINTFILE_POINTS	16384
extern vec3_t	r_pointfile[MAX_POINTFILE_POINTS];
extern int	r_numpointfile;
/* True only for the `pointfile leak` auto-load R_NewMap issues on a world
 * with no visdata, i.e. when the path is known to be a real leak rather than
 * a stale .pts a mapper asked for by hand.  Gates the on-screen label. */
extern qboolean	r_pointfile_isleak;

void R_DrawParticles (void);
void R_DrawParticles_ShowTris (void);	/* GL: r_showtris's pass, GitHub #81 */
void R_InitParticles (void);
void R_ClearParticles (void);
#ifdef GLQUAKE
void R_GPU_Particles_Shutdown (void);

typedef enum { DECAL_IMPACT, DECAL_BLOOD, DECAL_SCORCH } decal_kind_t;
void R_InitDecals (void);
void R_InitDecalTexture (void);
void R_ClearDecals (void);
void R_AddDecal (const vec3_t origin, decal_kind_t kind);
void R_DrawDecals (void);
#endif
void R_UpdateParticles (void);

void R_ParseParticleEffect (void);
void R_ParseParticleEffect2 (void);
void R_ParseParticleEffect3 (void);
void R_ParseParticleEffect4 (void);

void R_RunParticleEffect (vec3_t org, vec3_t dir, int color, int count);
void R_RunParticleEffect2 (vec3_t org, vec3_t dmin, vec3_t dmax, int color, ptype_t effect, int count);
void R_RunParticleEffect3 (vec3_t org, vec3_t box, int color, ptype_t effect, int count);
void R_RunParticleEffect4 (vec3_t org, float radius, int color, ptype_t effect, int count);
					/* for ptype_t, d_iface.h or glquake.h must be included before. */

void R_ParticleExplosion (vec3_t org);
void R_ParticleExplosion2 (vec3_t org, int colorStart, int colorLength);
void R_ColoredParticleExplosion (vec3_t org, int color, int radius, int counter);
void R_BlobExplosion (vec3_t org);

void R_RocketTrail (vec3_t start, vec3_t end, int type);
void R_SunStaffTrail (vec3_t source, vec3_t dest);

void R_LavaSplash (vec3_t org);
void R_TeleportSplash (vec3_t org);

/* z_dir: fall speed in units/sec, 0 for the stock random 256-955 spread */
void R_RainEffect (vec3_t org, vec3_t e_size, int x_dir, int y_dir, int z_dir, int color, int count);
void R_SnowEffect (vec3_t org1, vec3_t org2, int flags, vec3_t alldir, int count);

void R_RunQuakeEffect (vec3_t org, float distance);

void RiderParticle (int count, vec3_t origin);
void GravityWellParticle (int count, vec3_t origin, int color);
void R_DarkFieldParticles (entity_t *ent);

void R_EntityParticles (entity_t *ent);

/* r_partscript.c: r_particledesc, FTEQW-syntax scripted effects (#1304 R1).
 * r_partscript_live is 0 unless a config defined at least one effect; every
 * hook tests it first, so with r_particledesc "" none of them do anything.
 * Each R_PartScript_* that returns qboolean is true when a scripted effect
 * took the call, and the built-in effect must then not run. */
extern int	r_partscript_live;
void	R_PartScript_Init (void);
void	R_PartScript_Clear (void);
void	R_PartScript_Update (float frametime);
qboolean R_PartScript_Effect (const char *name, const vec3_t org, const vec3_t dir, float count, int color);
qboolean R_PartScript_ColorEffect (const char *prefix, const vec3_t org, const vec3_t dir, float count, int color);
qboolean R_PartScript_RunParticleEffect (const vec3_t org, const vec3_t dir, int color, int count);
qboolean R_PartScript_RunParticleEffectN (int kind, const vec3_t org, const vec3_t a, const vec3_t b,
					  float radius, int color, int effect, int count);
qboolean R_PartScript_Trail (const vec3_t start, const vec3_t end, int type);
qboolean R_PartScript_Weather (const char *prefix, const vec3_t mins, const vec3_t maxs, const vec3_t dir,
			       int count, int color);
#ifdef GLQUAKE
void	R_PartScript_Draw (qboolean showtris);
void	R_PartScript_TexturesPurged (void);	/* from D_ClearOpenGLTextures */
#else
void	R_PartScript_DrawSoft (void);
#endif

/*
 * NOTES: R_EntityParticles and R_ParticleExplosion2
 *	actually are not used; R_BlobExplosion draws Quake's tarbaby (#1213).
 */

#endif	/* __R_PART_H */

