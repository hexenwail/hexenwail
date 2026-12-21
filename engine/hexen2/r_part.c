/* r_part.c -- particles rendering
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

#include "quakedef.h"
#include "particle_profile.h"
#if defined(WEBSOFT)
#include "r_local.h"	/* D_DrawParticle and the software particle state */
#endif
#ifdef GLQUAKE
#include "gl_shader.h"
#include "gl_pipeline.h"
#include "gl_vbo.h"
#include "gl_matrix.h"
#include "gl_postprocess.h"
#ifdef USE_SDL_GPU
#include "rg_device.h"	/* R_GPU(): -gpu makes no GPU particle buffers */
#endif

/* ------------------------------------------------------------------ */
/* GPU particle SSBO rendering                                         */
/* ------------------------------------------------------------------ */

/* Not built on the ES tier: shader storage buffers are GLSL ES 3.10 and absent
 * from WebGL2 entirely, so GL_SHADER_STORAGE_BUFFER is not a valid buffer
 * target there and the consuming program (gl_shader_particle_gpu) is not
 * compiled either -- this only bound an invalid target, raised a GL error and
 * reserved 1 MB of buffer plus 1 MB of BSS that nothing on the tier could
 * reach.  The BSS is the part that matters: it is carried in the WASM module's
 * linear memory.  uhexen2-0py6 made the tier reachable on the desktop, which
 * is how this surfaced.  See also the bead on the path being unreferenced on
 * every tier (uhexen2-vp8t). */
#ifndef USE_GLES

typedef struct {
    float   pos[3];
    float   die;
    float   r, g, b, a;
} gpu_particle_t;

#define GPU_MAX_PARTICLES   32768

static gpu_particle_t   gpu_particle_buf[GPU_MAX_PARTICLES];
static GLuint           gpu_particle_ssbo;
static GLuint           gpu_particle_vao;

static void R_GPU_Particles_Init (void)
{
#ifdef USE_SDL_GPU
	/* Nothing draws from these on any tier, and under -gpu they would be
	 * raw GL into the null table (#340 P3a). */
	if (R_GPU ())
		return;
#endif
	GL_CreateParticleResources (&gpu_particle_ssbo, &gpu_particle_vao,
				    GPU_MAX_PARTICLES * sizeof(gpu_particle_t));

	Con_SafePrintf("GPU particles: SSBO ready (%d slots, %u KB)\n",
		       GPU_MAX_PARTICLES,
		       (unsigned)(GPU_MAX_PARTICLES * sizeof(gpu_particle_t) / 1024));
}

void R_GPU_Particles_Shutdown (void)
{
	/* GL_ForgetBuffer and GL_DeleteParticleResources both no-op on a zero
	 * name, so this stays correct if only one of the pair is set. */
	if (gpu_particle_ssbo)
		GL_ForgetBuffer(gpu_particle_ssbo);
	GL_DeleteParticleResources(gpu_particle_ssbo, gpu_particle_vao);
	gpu_particle_ssbo = 0;
	gpu_particle_vao = 0;
}

#else	/* USE_GLES */

/* Kept as symbols so the r_part.h prototype and gl_vidsdl.c's unconditional
 * shutdown call need no guards of their own. */
static void R_GPU_Particles_Init (void) { }
void R_GPU_Particles_Shutdown (void) { }

#endif	/* USE_GLES */
#endif


#define	SFL_FLUFFY		1	// All largish flakes
#define	SFL_MIXED		2	// Mixed flakes
#define	SFL_HALF_BRIGHT		4	// All flakes start darker
#define	SFL_NO_MELT		8	// Flakes don't melt when his surface, just go away
#define	SFL_IN_BOUNDS		16	// Flakes cannot leave the bounds of their box
#define	SFL_NO_TRANS		32	// All flakes start non-translucent
#define	SFL_64			64
#define	SFL_128			128

/* Raised from Raven's 32768.  SoT's map-scale snow already peaked at ~17.5k of
 * the old pool at the stock counts, so the intensity multipliers below had no
 * headroom to multiply into: snow at 2x would run the list dry and starve
 * blood, sparks and spell impacts, which allocate from the same free list and
 * simply stop appearing when it is empty.  Costs ~2.4 MB more of a >=64 MB
 * heap.  gpu_particle_buf is deliberately NOT resized to match -- that path is
 * unreferenced on every tier (uhexen2-vp8t), so GPU_MAX_PARTICLES constrains
 * nothing at runtime and doubling it would only waste 1 MB of .bss. */
#define	MAX_PARTICLES		65536	// default max # of particles at one time
#define	ABSOLUTE_MIN_PARTICLES	512	// no fewer than this no matter what's
					// on the command line

//=============================================================================

static int ramp1[8]  = { 416,   416+2, 416+4, 416+6,  416+8,  416+10, 416+12, 416+14 };
static int ramp2[8]  = { 384+4, 384+6, 384+8, 384+10, 384+12, 384+13, 384+14, 384+15 };
static int ramp3[8]  = { 0x6d, 0x6b, 6, 5, 4, 3 };
static int ramp4[16] = { 416, 416+1, 416+2, 416+3, 416+4, 416+5, 416+6, 416+7, 416+8, 416+9, 416+10, 416+11, 416+12, 416+13, 416+14, 416+15 };
static int ramp5[16] = { 400, 400+1, 400+2, 400+3, 400+4, 400+5, 400+6, 400+7, 400+8, 400+9, 400+10, 400+11, 400+12, 400+13, 400+14, 400+15 };
static int ramp6[16] = { 256, 256+1, 256+2, 256+3, 256+4, 256+5, 256+6, 256+7, 256+8, 256+9, 256+10, 256+11, 256+12, 256+13, 256+14, 256+15 };
static int ramp7[16] = { 384, 384+1, 384+2, 384+3, 384+4, 384+5, 384+6, 384+7, 384+8, 384+9, 384+10, 384+11, 384+12, 384+13, 384+14, 384+15 };
static int ramp8[16] = { 175, 174, 173, 172, 171, 170, 169, 168, 167, 166, 13, 14, 15, 16, 17, 18 };
//static int ramp9[16] ={272, 272+1, 272+2, 272+3, 272+4, 272+5, 272+6, 272+7, 272+8, 272+9, 272+10, 272+11, 272+12, 272+13, 272+14, 272+15 };
static int ramp9[16] = { 416, 416+1, 416+2, 416+3, 416+4, 416+5, 416+6, 416+7, 416+8, 416+9, 416+10, 416+11, 416+12, 416+13, 416+14, 416+15 };
/* MISSION PACK */
static int ramp10[16] ={ 432, 432+1, 432+2, 432+3, 432+4, 432+5, 432+6, 432+7, 432+8, 432+9, 432+10, 432+11, 432+12, 432+13, 432+14, 432+15 };
static int ramp11[8] = { 424, 424+1, 424+2, 424+3, 424+4, 424+5, 424+6, 424+7 };
static int ramp12[8] = { 136, 137, 138, 139, 140, 141, 142, 143 };
/* HexenWorld */
static int ramp13[16] ={ 144, 145, 146, 147, 148, 149, 150, 151, 152, 153, 154, 155, 156, 157, 158, 159 };

//=============================================================================

particle_t	*active_particles, *free_particles;
particle_t	*particles;
static int	r_numparticles;

vec3_t		r_pright, r_pup, r_ppn;
static	vec3_t	rider_origin;

/* Not static: R_ShowPointFile (gl_rmain.c) colors the leak arrows with it,
 * so the archived cvar keeps meaning something now that the pointfile no
 * longer goes through the palette-indexed particle system. */
cvar_t		leak_color = {"leak_color", "251", CVAR_ARCHIVE};
static	cvar_t	snow_flurry= {"snow_flurry", "1", CVAR_ARCHIVE};
static	cvar_t	snow_active= {"snow_active", "1", CVAR_ARCHIVE};
static	cvar_t	r_particle_adv = {"r_particle_adv", "0", CVAR_ARCHIVE};
static	cvar_t	r_particle_jstrails = {"r_particle_jstrails", "0", CVAR_ARCHIVE};
static	cvar_t	r_particle_jsradius = {"r_particle_jsradius", "0", CVAR_ARCHIVE};
/* Rain shipped with no collision test whatsoever, so drops fell through
 * floors, ceilings and everything else and expired purely on a timer.  That
 * confined the effect to open sky -- the reason SoT only uses it in a couple
 * of outdoor areas.  Snow has always done this test; rain simply never got
 * it.  Cvar'd because it changes how existing maps look, and turning it off
 * restores the stock behaviour exactly.  uhexen2-km0d. */
static	cvar_t	r_raincollide = {"r_raincollide", "1", CVAR_ARCHIVE};

/* Weather density multipliers.  The per-burst counts come from the map -- 300
 * drops every 0.1s for rain, 4-50 flakes per volume for snow -- and Raven
 * chose them for the small brushes the original maps use.  A map-scale volume
 * spreads that same budget over a far bigger footprint and thins out to almost
 * nothing: SoT's demo1 rain brush is 1222x1438 units, roughly 7x the area of a
 * stock-sized one, for identical drops per burst, which is most of why its
 * rain reads as absent rather than light.  Scaling here rather than in the
 * gamecode is what makes it work on content we cannot rebuild.  uhexen2-2rxl. */
static	cvar_t	r_rainintensity = {"r_rainintensity", "2", CVAR_ARCHIVE};
static	cvar_t	r_snowintensity = {"r_snowintensity", "2", CVAR_ARCHIVE};


static particle_t *AllocParticle (void);

void R_RunParticleEffect2 (vec3_t org, vec3_t dmin, vec3_t dmax, int color, ptype_t effect, int count);
void R_RunParticleEffect3 (vec3_t org, vec3_t box, int color, ptype_t effect, int count);
void R_RunParticleEffect4 (vec3_t org, float radius, int color, ptype_t effect, int count);

//=============================================================================


/*
===============
R_InitParticles
===============
*/
/*
===============
r_particles -- upstream's spelling, which conflates two knobs this engine
keeps apart.

Ironwail has ONE cvar: 0 off, 1 round, 2 square (its default).  We have two,
and deliberately -- r_drawparticles is the off switch and gl_particles is the
style, because routing "off" through the style cvar is exactly what
uhexen2-2rxl was: gl_particles 0 sampled particletexture at the (0.5,0.5) seam
of a 2x2 atlas, discarded every point, and drew no rain, snow, blood or sparks
at all.  Garrett reported that against Shadows of Chaos.  See the comment on
r_drawparticles in gl_rmain.c; that split is not up for renaming.

So this is an adapter rather than an alias.  It maps both ways and touches
neither cvar's meaning:

	r_particles 0		->  r_drawparticles 0   (style left alone)
	r_particles 1		->  r_drawparticles 1, gl_particles 1 (round)
	r_particles 2		->  r_drawparticles 1, gl_particles 0 (square)
	back:  off ? 0 : (round ? 1 : 2)

Turning particles off deliberately leaves gl_particles where the player left
it, for the same reason vid_desktopfullscreen survives going windowed: the
style is a preference about next time, not a statement about now.

Not archived -- r_drawparticles and gl_particles are the archived pair, and
config.cfg should carry one spelling of a setting.  An imported config saying
`r_particles 2` still lands, because it is read like any other cvar.
uhexen2-a5nn.33
===============
*/
cvar_t	r_particles = {"r_particles", "1", CVAR_NONE};

static qboolean	r_particles_syncing;

static void R_ParticlesCompat_f (cvar_t *var)
{
	qboolean	saved = r_particles_syncing;

	if (saved)
		return;
	r_particles_syncing = true;

	if (var == &r_particles)
	{
		int	n = r_particles.integer;

		if (n <= 0)
		{
			Cvar_SetQuick (&r_drawparticles, "0");
		}
		else
		{
			Cvar_SetQuick (&r_drawparticles, "1");
			Cvar_SetQuick (&gl_particles, (n == 2) ? "0" : "1");
		}
	}
	else
	{
		Cvar_SetQuick (&r_particles,
			       !r_drawparticles.integer ? "0" :
			       (gl_particles.integer ? "1" : "2"));
	}

	r_particles_syncing = false;
}

/*
===============
R_TestParticles_f

`testparticles [<distance>]': a fixed set of particles on the view plane
<distance> (default 128) units ahead, the same set every run, where every
effect in the game spawns from rand () and the frame time.  Every live
particle is cleared first, so nothing an effect left behind joins the set.
For the GL-against-SDL_GPU sweep, tools/sweep-particles-gpu.steps (#340 P3b),
and cheat-gated with testentity (CL_TestFixtureAllowed).  Spawn it paused:
snow and rain only hold still while cl.paused stops the step in
R_UpdateParticles, and unpaused they fall, land and go.  Otherwise the set
lasts until the next map, bar a raindrop or snowflake placed inside solid,
which the collision tests kill even while paused.

  top left      128 pt_static, palette colours 0-254 in steps of 2
  top right     128 pt_static, the translucent table, 256-510 in steps of 2
  bottom left   8 snowflakes, four sizes in each renderer
  bottom right  16 raindrops, their streaks fanned across the view
  centre        16 overlapping, opaque and translucent by turns
===============
*/
#define TESTPART_PALETTE	128
#define TESTPART_SNOW		8
#define TESTPART_RAIN		16
#define TESTPART_OVERLAP	16

static void R_TestParticles_f (void)
{
#ifdef GLQUAKE
	static const byte	snow_count[4] = { 10, 30, 40, 69 };
#else
	/* Software counts samples (centre and up to four neighbours), not
	 * atlas sizes. */
	static const byte	snow_count[4] = { 1, 2, 3, 5 };
#endif
	vec3_t		fwd, right, up, centre;
	float		dist = 128.0f, r, u;
	particle_t	*p;
	int		i, n;

	if (Cmd_Argc () > 2)
	{
		Con_Printf ("usage: testparticles [<distance>]\n");
		return;
	}
	if (!CL_TestFixtureAllowed ())
		return;
	if (Cmd_Argc () == 2)
		dist = atof (Cmd_Argv (1));

	R_ClearParticles ();
	AngleVectors (r_refdef.viewangles, fwd, right, up);
	VectorMA (r_refdef.vieworg, dist, fwd, centre);

	for (i = 0; i < 2 * TESTPART_PALETTE + TESTPART_SNOW + TESTPART_RAIN + TESTPART_OVERLAP; i++)
	{
		p = AllocParticle ();
		if (!p)
		{
			Con_Printf ("testparticles: out of particles after %d\n", i);
			return;
		}
		p->type = pt_static;
		p->die = cl.time + 1000000.0;
		p->ramp = 0;
		p->flags = 0;
		p->count = 0;
		VectorClear (p->vel);
		VectorClear (p->min_org);
		VectorClear (p->max_org);

		n = i;
		if (n < 2 * TESTPART_PALETTE)
		{
			r = ((n < TESTPART_PALETTE) ? -96.0f : 36.0f) + (n & 15) * 4.0f;
			u = 48.0f - ((n % TESTPART_PALETTE) >> 4) * 4.0f;
			p->color = n * 2;
		}
		else if ((n -= 2 * TESTPART_PALETTE) < TESTPART_SNOW)
		{
			r = -96.0f + (n & 3) * 18.0f;
			u = -12.0f - (n >> 2) * 18.0f;
			p->type = pt_snow;
			p->count = snow_count[n & 3];
			p->color = (n < 4) ? 15 : 256 + 16 * n + 2;
			/* moving, or the snow branch fades it a step every 7 frames */
			VectorScale (up, -8.0f, p->vel);
		}
		else if ((n -= TESTPART_SNOW) < TESTPART_RAIN)
		{
			r = 36.0f + (n & 7) * 8.0f;
			u = -12.0f - (n >> 3) * 20.0f;
			p->type = pt_rain;
			p->color = 256 + 4 * n;
			VectorScale (up, -400.0f, p->vel);
			VectorMA (p->vel, (n - 8) * 40.0f, right, p->vel);
		}
		else
		{
			n -= TESTPART_RAIN;
			r = -6.0f + n * 0.75f;
			u = 0.0f;
			p->color = (n & 1) ? 256 + 96 + n : 144 + n;
		}
		/* laid out for 128 units ahead, scaled to cover the same part of
		 * the screen at any distance */
		VectorMA (centre, r * dist / 128.0f, right, p->org);
		VectorMA (p->org, u * dist / 128.0f, up, p->org);
	}
	Con_Printf ("testparticles: %d particles\n", i);
}

/*
===============
R_TestEffect_f

`testeffect <kind> [<distance>]': one effect <distance> (default 128) units
ahead, through the same entry point the game calls, so with r_particledesc
set it shows the scripted effect and without it the built-in one (#1304 R1).
Cheat-gated like testparticles.  Kinds:

  explosion      R_ParticleExplosion (te_explosion)
  tarexplosion   R_BlobExplosion (te_tarexplosion)
  lavasplash     R_LavaSplash (te_lavasplash)
  teleport       R_TeleportSplash (te_teleport)
  blood          R_RunParticleEffect4, SpawnPuff's red flesh (pe4_2)
  gunshot        TE_GUNSHOT (te_gunshot, then pe_0)
  trail <rt>     R_RocketTrail across the view, rt_* number <rt> (tr_*)
===============
*/
static void R_TestEffect_f (void)
{
	vec3_t		fwd, right, up, centre, a, b;
	const char	*kind;
	float		dist = 128.0f;
	int		argi = 2, rt = 0;

	if (Cmd_Argc () < 2)
	{
		Con_Printf ("usage: testeffect <explosion|tarexplosion|lavasplash|teleport|blood|gunshot|trail <rt>> [<distance>]\n");
		return;
	}
	if (!CL_TestFixtureAllowed ())
		return;
	kind = Cmd_Argv (1);
	if (!q_strcasecmp (kind, "trail"))
	{
		if (Cmd_Argc () < 3)
		{
			Con_Printf ("usage: testeffect trail <rt number 0-%d> [<distance>]\n", rt_purify);
			return;
		}
		rt = atoi (Cmd_Argv (2));
		if (rt < 0 || rt > rt_purify)
		{
			Con_Printf ("testeffect: trail type %d is not 0-%d\n", rt, rt_purify);
			return;
		}
		argi = 3;
	}
	if (Cmd_Argc () > argi)
		dist = atof (Cmd_Argv (argi));

	AngleVectors (r_refdef.viewangles, fwd, right, up);
	VectorMA (r_refdef.vieworg, dist, fwd, centre);

	if (!q_strcasecmp (kind, "explosion"))
		R_ParticleExplosion (centre);
	else if (!q_strcasecmp (kind, "tarexplosion"))
		R_BlobExplosion (centre);
	else if (!q_strcasecmp (kind, "lavasplash"))
		R_LavaSplash (centre);
	else if (!q_strcasecmp (kind, "teleport"))
		R_TeleportSplash (centre);
	else if (!q_strcasecmp (kind, "blood"))
		R_RunParticleEffect4 (centre, 24, 256 + 8 * 16 + 4, pt_fastgrav, 48);
	else if (!q_strcasecmp (kind, "gunshot"))
	{
		if (!r_partscript_live || !R_PartScript_Effect ("te_gunshot", centre, NULL, 1, -1))
			R_RunParticleEffect (centre, vec3_origin, 0, 20);
	}
	else if (!q_strcasecmp (kind, "trail"))
	{
		VectorMA (centre, -dist * 0.5f, right, a);
		VectorMA (centre, dist * 0.5f, right, b);
		R_RocketTrail (a, b, rt);
	}
	else
		Con_Printf ("testeffect: unknown kind \"%s\"\n", kind);
}

void R_InitParticles (void)
{
	int		i;

	i = COM_CheckParm ("-particles");

	if (i && i < com_argc-1)
	{
		r_numparticles = atoi(com_argv[i+1]);
		if (r_numparticles < ABSOLUTE_MIN_PARTICLES)
			r_numparticles = ABSOLUTE_MIN_PARTICLES;
	}
	else
	{
		r_numparticles = MAX_PARTICLES;
	}

	particles = (particle_t *) Hunk_AllocName (r_numparticles * sizeof(particle_t), "particles");

	Cvar_RegisterVariable (&r_particles);
	/* Callbacks after every registration, and the seed after those: a
	 * mirror that fires against an unregistered twin is dropped silently. */
	Cvar_SetCallback (&r_particles, R_ParticlesCompat_f);
	Cvar_SetCallback (&r_drawparticles, R_ParticlesCompat_f);
	Cvar_SetCallback (&gl_particles, R_ParticlesCompat_f);
	R_ParticlesCompat_f (&r_drawparticles);	/* seed from what we actually are */

	Cvar_RegisterVariable (&leak_color);
	//JFM: snow test
	Cvar_RegisterVariable (&snow_flurry);
	Cvar_RegisterVariable (&snow_active);
	Cvar_RegisterVariable (&r_raincollide);
	Cvar_RegisterVariable (&r_rainintensity);
	Cvar_RegisterVariable (&r_snowintensity);
	Cvar_RegisterVariable (&r_particle_adv);
	Cvar_RegisterVariable (&r_particle_jstrails);
	Cvar_RegisterVariable (&r_particle_jsradius);
	Cmd_AddCommand ("testparticles", R_TestParticles_f);
	Cmd_AddCommand ("testeffect", R_TestEffect_f);
	R_PartScript_Init ();
#ifdef GLQUAKE
	R_GPU_Particles_Init();
#endif
}


void R_DarkFieldParticles (entity_t *ent)
{
	int		i, j, k;
	particle_t	*p;
	float		vel;
	vec3_t		dir;
	vec3_t		org;

	org[0] = ent->origin[0];
	org[1] = ent->origin[1];
	org[2] = ent->origin[2];

	for (i = -16; i < 16; i += 8)
	{
		for (j = -16; j < 16; j += 8)
		{
			for (k = 0; k < 32; k += 8)
			{
				p = AllocParticle();
				if (!p)
					return;

				p->die = cl.time + 0.2 + (rand() & 7) * 0.02;
				p->color = 150 + (rand() % 6);
				p->type = pt_slowgrav;

				dir[0] = j * 8;
				dir[1] = i * 8;
				dir[2] = k * 8;

				p->org[0] = org[0] + i + (rand() & 3);
				p->org[1] = org[1] + j + (rand() & 3);
				p->org[2] = org[2] + k + (rand() & 3);

				VectorNormalizeFast (dir);
				vel = 50 + (rand() & 63);
				VectorScale (dir, vel, p->vel);
			}
		}
	}
}


/*
===============
AllocParticle
===============
*/
static particle_t *AllocParticle (void)
{
	particle_t	*p;

	if (!free_particles)
		return NULL;

	p = free_particles;
	free_particles = p->next;
	p->next = active_particles;
	active_particles = p;

	return p;
}

/*
===============
R_ClearParticles
===============
*/
void R_ClearParticles (void)
{
	int		i;

	R_PartScript_Clear ();
	if (!r_numparticles)
		return;
	free_particles = &particles[0];
	active_particles = NULL;

	for (i = 0; i < r_numparticles-1; i++)
		particles[i].next = &particles[i+1];
	particles[r_numparticles-1].next = NULL;
}


vec3_t	r_pointfile[MAX_POINTFILE_POINTS];
int	r_numpointfile;
qboolean r_pointfile_isleak;

void R_ClearPointFile (void)
{
	r_numpointfile = 0;
	r_pointfile_isleak = false;
}

/*
===============
PointFile_Collinear

True when b lies (near enough) on the segment a-c, so b can be dropped.
===============
*/
static qboolean PointFile_Collinear (const vec3_t a, const vec3_t b, const vec3_t c)
{
	vec3_t	ab, bc, ac;

	VectorSubtract (b, a, ab);
	VectorSubtract (c, b, bc);
	VectorSubtract (c, a, ac);

	return VectorLength (ab) + VectorLength (bc) < VectorLength (ac) * 1.00001f;
}

/*
===============
R_ReadPointFile_f

Load the leak path qbsp wrote to maps/<map>.pts.  Ironwail 26902e0e2
replaced the old one-particle-per-point trail with direction arrows;
R_ShowPointFile (gl_rmain.c) draws them.

`pointfile leak` is the auto-load form R_NewMap issues when the world has
no visdata.  It differs from a hand-typed `pointfile` in two ways: a missing
.pts file is silent (a leaked map the mapper never re-ran qbsp on would
otherwise nag on every load), and a successful load marks the path as a
confirmed leak so R_ShowPointFile labels its origin on screen.
===============
*/
void R_ReadPointFile_f (void)
{
	fshandle_t	fh;
	char	line[128];
	vec3_t	org;
	int		r;
	int		c;
	qboolean	truncated;
	qboolean	autoload;
	char	name[MAX_QPATH];

	autoload = (Cmd_Argc () > 1 && !q_strcasecmp (Cmd_Argv (1), "leak"));

	R_ClearPointFile ();

	if (cls.state != ca_connected)
		return; // need an active map.

	q_snprintf (name, sizeof(name), "maps/%s.pts", cl.mapname);

	/* FS_OpenFileHandle, not FS_OpenFile: a .pts leak file shipped inside a
	 * deflated .pk3 has no FILE * to hand back.  uhexen2-pzha. */
	if (FS_OpenFileHandle (name, &fh, NULL) < 0)
	{
		if (!autoload)
			Con_Printf ("couldn't open %s\n", name);
		return;
	}

	Con_Printf ("Reading %s...\n", name);
	c = 0;
	truncated = false;
	VectorClear (org); // silence pesky compiler warnings
	for ( ;; )
	{
		/* fscanf() has no fshandle_t equivalent, and does not need one:
		 * the file is one "x y z" triple per line. */
		if (!FS_fgets (line, sizeof(line), &fh))
			break;
		r = sscanf (line, "%f %f %f", &org[0], &org[1], &org[2]);
		if (r != 3)
			break;
		c++;

		if (r_numpointfile == MAX_POINTFILE_POINTS)
		{
			truncated = true;
			continue;	// keep counting so the reported total stays honest
		}

		VectorCopy (org, r_pointfile[r_numpointfile]);
		r_numpointfile++;

		// Collapse straight runs: qbsp emits a dense polyline, and one long
		// arrow reads far better than a chain of coincident stubs.
		if (r_numpointfile >= 3 &&
		    PointFile_Collinear (r_pointfile[r_numpointfile - 3],
					 r_pointfile[r_numpointfile - 2],
					 r_pointfile[r_numpointfile - 1]))
		{
			VectorCopy (r_pointfile[r_numpointfile - 1], r_pointfile[r_numpointfile - 2]);
			r_numpointfile--;
		}
	}

	FS_fclose (&fh);
	Con_Printf ("%i points read (%i significant)\n", c, r_numpointfile);
	if (truncated)
		Con_Printf ("pointfile truncated at %i stored points, leak path is incomplete\n",
			    MAX_POINTFILE_POINTS);

	/* Only the auto-load form knows the map actually leaked; a hand-typed
	 * `pointfile` may well be a mapper inspecting a stale .pts on a map
	 * that now seals, so it gets the arrows without the on-screen label. */
	r_pointfile_isleak = (autoload && r_numpointfile >= 1);
}


#if 0	/* EF_BRIGHTFIELD used this */
/*
===============
R_EntityParticles
===============
*/

#if defined(GLQUAKE)  /* otherwise from r_alias.c (r_shared.h) */
#define NUMVERTEXNORMALS 162
static const float	r_avertexnormals[NUMVERTEXNORMALS][3] = {
#include "anorms.h"
};
#endif
static	vec3_t	avelocities[NUMVERTEXNORMALS];
static	float	beamlength = 16;

void R_EntityParticles (entity_t *ent)
{
	int		i;
	particle_t	*p;
	float		angle, dist;
	float		sp, sy, cp, cy;
	vec3_t		forward;

	dist = 64;

	if (!avelocities[0][0])
	{
		for (i = 0; i < NUMVERTEXNORMALS; i++)
		{
			avelocities[i][0] = (rand() & 255) * 0.01;
			avelocities[i][1] = (rand() & 255) * 0.01;
			avelocities[i][2] = (rand() & 255) * 0.01;
		}
	}

	for (i = 0; i < NUMVERTEXNORMALS; i++)
	{
		angle = cl.time * avelocities[i][0];
		sy = sin(angle);
		cy = cos(angle);
		angle = cl.time * avelocities[i][1];
		sp = sin(angle);
		cp = cos(angle);
		angle = cl.time * avelocities[i][2];

		forward[0] = cp*cy;
		forward[1] = cp*sy;
		forward[2] = -sp;

		p = AllocParticle();
		if (!p)
			return;

		p->die = cl.time + 0.01;
		p->color = 0x6f;
		p->type = pt_fireball;	//pt_explode;

		p->org[0] = ent->origin[0] + r_avertexnormals[i][0]*dist + forward[0]*beamlength;
		p->org[1] = ent->origin[1] + r_avertexnormals[i][1]*dist + forward[1]*beamlength;
		p->org[2] = ent->origin[2] + r_avertexnormals[i][2]*dist + forward[2]*beamlength;
	}
}
#endif


/*
===============
R_ParseParticleEffect

Parse an effect out of the server message
===============
*/
void R_ParseParticleEffect (void)
{
	vec3_t		org, dir;
	int		i, count, msgcount, color;

	for (i = 0; i < 3; i++)
		org[i] = MSG_ReadCoord ();
	for (i = 0; i < 3; i++)
		dir[i] = MSG_ReadChar () * (1.0/16);
	msgcount = MSG_ReadByte ();
	color = MSG_ReadByte ();

	if (msgcount == 255)
		count = 1024;
	else
		count = msgcount;

	R_RunParticleEffect (org, dir, color, count);
}

/*
===============
R_ParseParticleEffect2

Parse an effect out of the server message
===============
*/
void R_ParseParticleEffect2 (void)
{
	vec3_t		org, dmin, dmax;
	int		i, msgcount, color;
	ptype_t		effect;

	for (i = 0; i < 3; i++)
		org[i] = MSG_ReadCoord ();
	for (i = 0; i < 3; i++)
		dmin[i] = MSG_ReadFloat ();
	for (i = 0; i < 3; i++)
		dmax[i] = MSG_ReadFloat ();
	color = MSG_ReadShort ();
	msgcount = MSG_ReadByte ();
	effect = (ptype_t) MSG_ReadByte ();

	R_RunParticleEffect2 (org, dmin, dmax, color, effect, msgcount);
}

/*
===============
R_ParseParticleEffect3

Parse an effect out of the server message
===============
*/
void R_ParseParticleEffect3 (void)
{
	vec3_t		org, box;
	int		i, msgcount, color;
	ptype_t		effect;

	for (i = 0; i < 3; i++)
		org[i] = MSG_ReadCoord ();
	for (i = 0; i < 3; i++)
		box[i] = MSG_ReadByte ();
	color = MSG_ReadShort ();
	msgcount = MSG_ReadByte ();
	effect = (ptype_t) MSG_ReadByte ();

	R_RunParticleEffect3 (org, box, color, effect, msgcount);
}

/*
===============
R_ParseParticleEffect4

Parse an effect out of the server message
===============
*/
void R_ParseParticleEffect4 (void)
{
	vec3_t		org;
	int		i, msgcount, color;
	ptype_t		effect;
	float		radius;

	for (i = 0; i < 3; i++)
		org[i] = MSG_ReadCoord ();
	radius = MSG_ReadByte();
	color = MSG_ReadShort ();
	msgcount = MSG_ReadByte ();
	effect = (ptype_t) MSG_ReadByte ();

	R_RunParticleEffect4 (org, radius, color, effect, msgcount);
}


/*
===============
R_ParticleExplosion

===============
*/
void R_ParticleExplosion (vec3_t org)
{
	int		i, j;
	particle_t	*p;

	if (r_partscript_live && R_PartScript_Effect ("te_explosion", org, NULL, 1, -1))
		return;
	for (i = 0; i < 1024; i++)
	{
		p = AllocParticle();
		if (!p)
			return;

		p->die = cl.time + 5;
		p->color = ramp1[0];
		p->ramp = rand() & 3;
		if (i & 1)
		{
			p->type = pt_explode;
			for (j = 0; j < 3; j++)
			{
				p->org[j] = org[j] + ((rand() & 31) - 16);
				p->vel[j] = (rand() & 511) - 256;
			}
		}
		else
		{
			p->type = pt_explode2;
			for (j = 0; j < 3; j++)
			{
				p->org[j] = org[j] + ((rand() & 31) - 16);
				p->vel[j] = (rand() & 511) - 256;
			}
		}
	}
}

/*
===============
R_ParticleExplosion2
color mapped explosion
===============
*/
void R_ParticleExplosion2 (vec3_t org, int colorStart, int colorLength)
{
	int		i, j;
	particle_t	*p;
	int		colorMod = 0;

	if (r_partscript_live && R_PartScript_ColorEffect ("te_explosion2", org, NULL, 1, colorStart))
		return;
	for (i = 0; i < 512; i++)
	{
		p = AllocParticle();
		if (!p)
			return;

		p->die = cl.time + 0.3;
		p->color = colorStart + (colorMod % colorLength);
		colorMod++;

		p->type = pt_blob;
		for (j = 0; j < 3; j++)
		{
			p->org[j] = org[j] + ((rand() & 31) - 16);
			p->vel[j] = (rand() & 511) - 256;
		}
	}
}

/*
===============
R_BlobExplosion
tarbaby explosion
===============
*/
void R_BlobExplosion (vec3_t org)
{
	int		i, j;
	particle_t	*p;

	if (r_partscript_live && R_PartScript_Effect ("te_tarexplosion", org, NULL, 1, -1))
		return;
	for (i = 0; i < 1024; i++)
	{
		p = AllocParticle();
		if (!p)
			return;

		p->die = cl.time + 1 + (rand() & 8) * 0.05;

		if (i & 1)
		{
			p->type = pt_blob;
			p->color = 66 + (rand() % 6);
			for (j = 0; j < 3; j++)
			{
				p->org[j] = org[j] + ((rand() & 31) - 16);
				p->vel[j] = (rand() & 511) - 256;
			}
		}
		else
		{
			p->type = pt_blob2;
			p->color = 150 + (rand() % 6);
			for (j = 0; j < 3; j++)
			{
				p->org[j] = org[j] + ((rand() & 31) - 16);
				p->vel[j] = (rand() & 511) - 256;
			}
		}
	}
}


/*
===============
R_RunParticleEffect

===============
*/
void R_RunParticleEffect (vec3_t org, vec3_t dir, int color, int count)
{
	int		i, j;
	particle_t	*p;

	if (r_partscript_live && R_PartScript_RunParticleEffect (org, dir, color, count))
		return;
	for (i = 0; i < count; i++)
	{
		p = AllocParticle();
		if (!p)
			return;

		if (count == 1024)
		{	// rocket explosion
			p->die = cl.time + 5;
			p->color = ramp1[0];
			p->ramp = rand() & 3;
			if (i & 1)
			{
				p->type = pt_explode;
				for (j = 0; j < 3; j++)
				{
					p->org[j] = org[j] + ((rand() & 31) - 16);
					p->vel[j] = (rand() & 511) - 256;
				}
			}
			else
			{
				p->type = pt_explode2;
				for (j = 0; j < 3; j++)
				{
					p->org[j] = org[j] + ((rand() & 31) - 16);
					p->vel[j] = (rand() & 511) - 256;
				}
			}
		}
		else
		{
			p->die = cl.time + 0.1 * (rand() % 5);
//			p->color = (color & ~7) + (rand() & 7);
//			p->color = 265 + (rand() % 9);
			p->color = 256 + 16 + 12 + (rand() & 3);
			p->type = pt_slowgrav;
			for (j = 0; j < 3; j++)
			{
				p->org[j] = org[j] + ((rand() & 15) - 8);
				p->vel[j] = dir[j] * 15;// + (rand() % 300) - 150;
			}
		}
	}
}

/*
===============
R_RunParticleEffect2

===============
*/
void R_RunParticleEffect2 (vec3_t org, vec3_t dmin, vec3_t dmax, int color, ptype_t effect, int count)
{
	int		i, j;
	particle_t	*p;
	float		num;

	if (r_partscript_live && R_PartScript_RunParticleEffectN (2, org, dmin, dmax, 0, color, effect, count))
		return;
	for (i = 0; i < count; i++)
	{
		p = AllocParticle();
		if (!p)
			return;

	//	p->die = cl.time + 0.1 * (rand() % 5);
		p->die = cl.time + 2;
		p->color = color;
		p->type = effect;
		p->ramp = 0;
		for (j = 0; j < 3; j++)
		{
			num = rand() * (1.0 / RAND_MAX);
			p->org[j] = org[j] + ((rand() & 8) - 4); //added randomness to org
			p->vel[j] = dmin[j] + ((dmax[j] - dmin[j]) * num);
		}
	}
}

/*
===============
R_RunParticleEffect3

===============
*/
void R_RunParticleEffect3 (vec3_t org, vec3_t box, int color, ptype_t effect, int count)
{
	int		i, j;
	particle_t	*p;
	float		num;

	if (r_partscript_live && R_PartScript_RunParticleEffectN (3, org, box, box, 0, color, effect, count))
		return;
	for (i = 0; i < count; i++)
	{
		p = AllocParticle();
		if (!p)
			return;

	//	p->die = cl.time + 0.1 * (rand() % 5);
		p->die = cl.time + 2;
		p->color = color;
		p->type = effect;
		p->ramp = 0;
		for (j = 0; j < 3; j++)
		{
			num = rand() * (1.0 / RAND_MAX);
			p->org[j] = org[j] + ((rand() & 15) - 8);
			p->vel[j] = (box[j] * num * 2) - box[j];
		}
	}
}

/*
===============
R_RunParticleEffect4

===============
*/
void R_RunParticleEffect4 (vec3_t org, float radius, int color, ptype_t effect, int count)
{
	int		i, j;
	particle_t	*p;
	float		num;

#ifdef GLQUAKE
	/* Both games' fx.hc SpawnPuff sends red flesh as particle4, fast
	 * gravity, 256 + 8*16 + random(9). The same colours alone also
	 * occur in spells. Mark the burst, not each allocated particle. */
	if (effect == pt_fastgrav && color >= 384 && color <= 393 && count > 0)
		R_AddDecal (org, DECAL_BLOOD);
#endif
	if (r_partscript_live && R_PartScript_RunParticleEffectN (4, org, org, org, radius, color, effect, count))
		return;

	for (i = 0; i < count; i++)
	{
		p = AllocParticle();
		if (!p)
			return;

	//	p->die = cl.time + 0.1 * (rand() % 5);
		p->die = cl.time + 2;
		p->color = color;
		p->type = effect;
		p->ramp = 0;
		for (j = 0; j < 3; j++)
		{
			num = rand() * (1.0 / RAND_MAX);
			p->org[j] = org[j] + ((rand() & 15) - 8);
			p->vel[j] = (radius * num * 2) - radius;
		}
	}
}

/*
===============
R_LavaSplash

===============
*/
void R_LavaSplash (vec3_t org)
{
	int		i, j, k;
	particle_t	*p;
	float		vel;
	vec3_t		dir;

	if (r_partscript_live && R_PartScript_Effect ("te_lavasplash", org, NULL, 1, -1))
		return;
	for (i = -16; i < 16; i++)
	{
		for (j = -16; j < 16; j++)
		{
			for (k = 0; k < 1; k++)
			{
				p = AllocParticle();
				if (!p)
					return;

				p->die = cl.time + 2 + (rand() & 31) * 0.02;
				p->color = 224 + (rand() & 7);
				p->type = pt_slowgrav;

				dir[0] = j*8 + (rand() & 7);
				dir[1] = i*8 + (rand() & 7);
				dir[2] = 256;

				p->org[0] = org[0] + dir[0];
				p->org[1] = org[1] + dir[1];
				p->org[2] = org[2] + (rand() & 63);

				VectorNormalizeFast (dir);
				vel = 50 + (rand() & 63);
				VectorScale (dir, vel, p->vel);
			}
		}
	}
}

/*
===============
R_TeleportSplash

===============
*/
void R_TeleportSplash (vec3_t org)
{
	int		i, j, k;
	particle_t	*p;
	float		vel;
	vec3_t		dir;

	if (r_partscript_live && R_PartScript_Effect ("te_teleport", org, NULL, 1, -1))
		return;
	for (i = -16; i < 16; i += 4)
	{
		for (j = -16; j < 16; j += 4)
		{
			for (k = -24; k < 32; k += 4)
			{
				p = AllocParticle();
				if (!p)
					return;

				p->die = cl.time + 0.2 + (rand() & 7) * 0.02;
				p->color = 7 + (rand() & 7);
				p->type = pt_slowgrav;

				dir[0] = j * 8;
				dir[1] = i * 8;
				dir[2] = k * 8;

				p->org[0] = org[0] + i + (rand() & 3);
				p->org[1] = org[1] + j + (rand() & 3);
				p->org[2] = org[2] + k + (rand() & 3);

				VectorNormalizeFast (dir);
				vel = 50 + (rand() & 63);
				VectorScale (dir, vel, p->vel);
			}
		}
	}
}

/*
===============
R_RunQuakeEffect

===============
*/
void R_RunQuakeEffect (vec3_t org, float distance)
{
	int		i;
	particle_t	*p;
	float		num, num2;

	for (i = 0; i < 100; i++)
	{
		p = AllocParticle();
		if (!p)
			return;

		p->die = cl.time + 0.3 * (rand() % 5);
		p->color = (rand() & 3) + ((rand() % 3) * 16) + (13 * 16) + 256 + 11;
		p->type = pt_quake;
		p->ramp = 0;

		num = rand() * (1.0 / RAND_MAX);
		num2 = distance * num;
		num = rand() * (1.0 / RAND_MAX);
		q_sincosrad(num * 2 * M_PI, &p->org[1], &p->org[0]);
		p->org[0] *= num2;
		p->org[1] *= num2;
		p->org[0] += org[0];
		p->org[1] += org[1];
		num = rand() * (1.0 / RAND_MAX);
		p->org[2] = org[2] + 15*num;
		p->org[2] = org[2];

		num = rand() * (1.0 / RAND_MAX);
		p->vel[0] = (num * 40) - 20;
		num = rand() * (1.0 / RAND_MAX);
		p->vel[1] = (num * 40) - 20;
		num = rand() * (1.0 / RAND_MAX);
		p->vel[2] = 65*num + 80;
	}
}

/*
===============
R_SunStaffTrail

===============
*/
void R_SunStaffTrail(vec3_t source, vec3_t dest)
{
	int		i;
	particle_t	*p;
	vec3_t		vec, dist;
	float		length, size;

	VectorSubtract(dest, source, vec);
	length = r_particle_jstrails.integer ? VectorNormalize(vec) : VectorNormalizeFast(vec);
	dist[0] = vec[0];
	dist[1] = vec[1];
	dist[2] = vec[2];

	size = 10;

	while (length > 0)
	{
		length -= size;

		if ((p = AllocParticle()) == NULL)
			return;

		p->die = cl.time + 2;

		p->ramp = rand() & 3;
		p->color = ramp6[(int)(p->ramp)];

		p->type = pt_spit;

		for (i = 0; i < 3; i++)
		{
			p->org[i] = source[i] + ((rand() & 3) - 2);
		}

		p->vel[0] = (rand() % 10) - 5;
		p->vel[1] = (rand() % 10) - 5;
		p->vel[2] = (rand() % 10);

		VectorAdd(source, dist, source);
	}
}

void RiderParticle (int count, vec3_t origin)
{
	int		i;
	particle_t	*p;
	float	radius, angle;

	VectorCopy(origin, rider_origin);

	for (i = 0; i < count; i++)
	{
		p = AllocParticle();
		if (!p)
			return;

		p->die = cl.time + 4;
		p->color = 256 + 16 + 15;
		p->type = pt_rd;
		p->ramp = 0;

		angle = (rand() % 360) / (2 * M_PI);
		radius = Particle_OrbitRadius (rand(), r_particle_jsradius.integer);
		q_sincosrad(angle, &p->org[0], &p->org[1]);
		p->org[0] *= radius;
		p->org[1] *= radius;
		p->org[0] += origin[0];
		p->org[1] += origin[1];
		p->org[2]  = origin[2];
		p->org[2] += (rand() & 255) - 30;

		p->vel[0] = (rand() & 255) - 127;
		p->vel[1] = (rand() & 255) - 127;
		p->vel[2] = (rand() & 255) - 127;
	}
}

void GravityWellParticle (int count, vec3_t origin, int color)
{
	int		i;
	particle_t	*p;
	float	radius,angle;

	VectorCopy(origin, rider_origin);

	for (i = 0; i < count; i++)
	{
		p = AllocParticle();
		if (!p)
			return;

		p->die = cl.time + 4;
		p->color = color + (rand() & 15);
		p->type = pt_gravwell;
		p->ramp = 0;

		angle = (rand() % 360) / (2 * M_PI);
		radius = Particle_OrbitRadius (rand(), r_particle_jsradius.integer);
		q_sincosrad(angle, &p->org[0], &p->org[1]);
		p->org[0] *= radius;
		p->org[1] *= radius;
		p->org[0] += origin[0];
		p->org[1] += origin[1];
		p->org[2]  = origin[2];
		p->org[2] += (rand() & 255) - 30;

		p->vel[0] = (rand() & 255) - 127;
		p->vel[1] = (rand() & 255) - 127;
		p->vel[2] = (rand() & 255) - 127;
	}
}

/*
===============
R_RocketTrail

===============
*/
void R_RocketTrail (vec3_t start, vec3_t end, int type)
{
	vec3_t	vec, dist;
	float	len;
	const int js = r_particle_jstrails.integer && type != rt_grensmoke && type != rt_purify;
	const particle_trail_t trail = Particle_Trail (type, js);
	int			j;
	particle_t	*p;
	static int tracercount;

	if (r_partscript_live && R_PartScript_Trail (start, end, type))
		return;

	VectorSubtract (end, start, vec);
	len = js ? VectorNormalize (vec) : VectorNormalizeFast (vec);
	VectorScale (vec, trail.step, dist);

	while (len > 0)
	{
		len -= trail.cost;

		p = AllocParticle();
		if (!p)
			return;

		VectorClear (p->vel);
		p->die = cl.time + trail.lifetime;

		switch (type)
		{
			case rt_rocket_trail:
			// rocket trail
				p->ramp = rand() & 3;
				p->color = ramp3[(int)p->ramp];
				p->type = pt_fire;
				for (j = 0; j < 3; j++)
					p->org[j] = start[j] + ((rand() % 6) - 3);
				break;

			case rt_smoke:
			// smoke smoke
				p->ramp = (rand() & 3) + 2;
				p->color = ramp3[(int)p->ramp];
				p->type = pt_fire;
				for (j = 0; j < 3; j++)
					p->org[j] = start[j] + ((rand() % 6) - 3);
				break;

			case rt_blood:
			// blood
				p->type = pt_slowgrav;
				p->color = 134 + (rand() & 7);
				for (j = 0; j < 3; j++)
					p->org[j] = start[j] + ((rand() % 6) - 3);
				break;

			case rt_tracer:;
			case rt_tracer2:;
			// tracer
				p->die = cl.time + 0.5;
				p->type = pt_static;
				if (type == 3)
					p->color = 130 + (rand() & 6);	// 243 + (rand() & 3);
				else
					p->color = 230 + ((tracercount & 4) << 1);

				tracercount++;

				VectorCopy (start, p->org);
				if (tracercount & 1)
				{
					p->vel[0] = 30 * vec[1];
					p->vel[1] = 30 * -vec[0];
				}
				else
				{
					p->vel[0] = 30 * -vec[1];
					p->vel[1] = 30 * vec[0];
				}
				break;

			case rt_slight_blood:
			// slight blood
				p->type = pt_slowgrav;
				p->color = 134 + (rand() & 7);
				for (j = 0; j < 3; j++)
					p->org[j] = start[j] + ((rand() % 6) - 3);
				break;

			case rt_bloodshot:
			// bloodshot trail
				p->type = pt_darken;
				p->color = 136 + (rand() & 5);
				for (j = 0; j < 3; j++)
					p->org[j] = start[j] + ((rand() & 3) - 2);
				break;

			case rt_voor_trail:
			// voor trail
				p->color = 9*16 + 8 + (rand() & 3);
				p->type = pt_static;
				p->die = cl.time + 0.3;
				for (j = 0; j < 3; j++)
					p->org[j] = start[j] + ((rand() & 15) - 8);
				break;

			case rt_fireball:
			// Fireball
				p->ramp = rand() & 3;
				p->color = ramp4[(int)(p->ramp)];
				p->type = pt_fireball;
				for (j = 0; j < 3; j++)
					p->org[j] = start[j] + ((rand() & 3) - 2);
				p->org[2] += 2;	// compensate for model
				p->vel[0] = (rand() % 200) - 100;
				p->vel[1] = (rand() % 200) - 100;
				p->vel[2] = (rand() % 200) - 100;
				break;

			case rt_acidball:
			// Acid ball
				p->ramp = rand() & 3;
				p->color = ramp10[(int)(p->ramp)];
				p->type = pt_acidball;
				p->die = cl.time + 0.5;
				for (j = 0; j < 3; j++)
					p->org[j] = start[j] + ((rand() & 3) - 2);
				p->org[2] += 2;	// compensate for model
				p->vel[0] = (rand() % 40) - 20;
				p->vel[1] = (rand() % 40) - 20;
				p->vel[2] = (rand() % 40) - 20;
				break;

			case rt_ice:
			// Ice
				p->ramp = rand() & 3;
				p->color = ramp5[(int)(p->ramp)];
				p->type = pt_ice;
				for (j = 0; j < 3; j++)
					p->org[j] = start[j] + ((rand() & 3) - 2);
				p->org[2] += 2;	// compensate for model
				p->vel[0] = (rand() % 16) - 8;
				p->vel[1] = (rand() % 16) - 8;
				p->vel[2] = (rand() % 20) - 40;
				break;

			case rt_spit:
			// Spit
				p->ramp = rand() & 3;
				p->color = ramp6[(int)(p->ramp)];
				p->type = pt_spit;
				for (j = 0; j < 3; j++)
					p->org[j] = start[j] + ((rand() & 3) - 2);
				p->org[2] += 2;	// compensate for model
				p->vel[0] = (rand() % 10) - 5;
				p->vel[1] = (rand() % 10) - 5;
				p->vel[2] = (rand() % 10);
				break;

			case rt_spell:
			// Spell
				p->ramp = rand() & 3;
				p->color = ramp6[(int)(p->ramp)];
				p->type = pt_spell;
				for (j = 0; j < 3; j++)
					p->org[j] = start[j] + ((rand() & 3) - 2);
				p->vel[0] = (rand() % 10) - 5;
				p->vel[1] = (rand() % 10) - 5;
				p->vel[2] = (rand() % 10);
				p->vel[0] = vec[0] * -10;
				p->vel[1] = vec[1] * -10;
				p->vel[2] = vec[2] * -10;
				break;

			case rt_vorpal:
			// vorpal missile
				p->type = pt_vorpal;
				p->color = 44 + (rand() & 3) + 256;
				for (j = 0; j < 2; j++)
					p->org[j] = start[j] + ((rand() % 48) - 24);

				p->org[2] = start[2] + ((rand() & 15) - 8);

				break;

			case rt_setstaff:
			// set staff
				p->type = pt_setstaff;
				p->color = ramp9[0];
				p->ramp = rand() & 3;

				for (j = 0; j < 2; j++)
					p->org[j] = start[j] + ((rand() % 6) - 3);

				p->org[2] = start[2] + ((rand() % 10) - 5);

				p->vel[0] = (rand() & 7) - 4;
				p->vel[1] = (rand() & 7) - 4;
				break;

			case rt_magicmissile:
			// magic missile
				p->type = pt_magicmissile;
				p->color = 148 + (rand() & 11);
				p->ramp = rand() & 3;
				for (j = 0; j < 2; j++)
					p->org[j] = start[j] + ((rand() % 48) - 24);

				p->org[2] = start[2] + ((rand() % 48) - 24);

				p->vel[2] = -((rand() & 15) + 8);
				break;

			case rt_boneshard:
			// bone shard
				p->type = pt_boneshard;
				p->color = 368 + (rand() & 16);
				for (j = 0; j < 2; j++)
					p->org[j] = start[j] + ((rand() % 48) - 24);

				p->org[2] = start[2] + ((rand() % 48) - 24);

				p->vel[2] = -((rand() & 15) + 8);
				break;

			case rt_scarab:
			// scarab staff
				p->type = pt_scarab;
				p->color = 250 + (rand() & 3);
				for (j = 0; j < 3; j++)
					p->org[j] = start[j] + (rand() & 7);

				p->vel[2] = -(rand() & 7);
				break;

			case rt_grensmoke:
			// HexenWorld: smoke trail for grenade
				p->color = 283 + (rand() & 3);
				p->type = pt_grensmoke;
				for (j = 0; j < 3; j++)
					p->org[j] = start[j] + ((rand() % 6) - 3);
				break;

			case rt_purify:
			// HexenWorld: purifier
				p->type = pt_setstaff;
				p->color = ramp9[0];
				p->ramp = rand() & 3;
				for (j = 0; j < 3; j++)
					p->org[j] = start[j] + ((rand() % 3) - 1);
				break;
		}

		VectorAdd (start, dist, start);
	}
}

/*
===============
R_WeatherCount

Scale a weather burst by its intensity cvar.  Clamped at both ends: a negative
value is a typo rather than an instruction, and 8x the stock counts already
outruns the pool on a snow map, so honouring more would only trade weather for
every other particle in the game.  A non-zero multiplier never rounds a
non-empty burst down to nothing, so fractional values thin the weather rather
than switching it off -- 0 is the only way to ask for none.
===============
*/
static int R_WeatherCount (int count, const cvar_t *intensity)
{
	float	scale = intensity->value;
	int	scaled;

	if (count <= 0 || scale <= 0)
		return 0;
	if (scale > 8)
		scale = 8;

	scaled = (int)(count * scale + 0.5f);
	return (scaled < 1) ? 1 : scaled;
}

/*
===============
R_PickRainSpawn

Choose a point on the volume's top plane for one drop, avoiding solid.

Rain never had the retry loop snow has, which cost nothing while drops fell
through everything: one spawned inside a wall simply emerged below it a moment
later.  With r_raincollide on it dies on its first update instead, and that is
not hypothetical -- Raven's own castle4 embeds rain brushes in the
architecture, and ten of its seventeen volumes have 50-98% of their top plane
inside solid.  Without this the collision test silently deleted most of the
rain from a retail map, which is a poor trade for drops no longer sailing
through floors.

Returns false when the tries run out, and the caller then skips that drop
rather than spending a particle on one that dies immediately.  Deliberately
NOT snow's Sys_Error next door: a rain brush buried in geometry is a mapping
quirk, not a reason to end the game.

With collision off this returns on the first try having drawn exactly the two
random numbers the stock code drew, so that path is untouched down to the RNG
sequence.
===============
*/
static qboolean R_PickRainSpawn (vec3_t org, vec3_t e_size, vec3_t out)
{
	int	sx = (int)e_size[0];
	int	sy = (int)e_size[1];
	int	tries;

	for (tries = 0; tries < 50; tries++)
	{
		/* A zero-thickness volume would divide by zero here.  Stock never
		 * guarded it; nothing in the shipping maps hits it, but a mapper
		 * should not be able to crash the client with a flat brush. */
		out[0] = org[0] + ((sx > 0) ? (rand() % sx) : 0);
		out[1] = org[1] + ((sy > 0) ? (rand() % sy) : 0);
		out[2] = org[2];

		if (!r_raincollide.integer || !cl.worldmodel)
			return true;

		if (Mod_PointInLeaf (out, cl.worldmodel)->contents == CONTENTS_EMPTY)
			return true;
	}

	return false;
}

/*
===============
R_RainEffect

===============
*/
void R_RainEffect (vec3_t org, vec3_t e_size, int x_dir, int y_dir, int z_dir, int color, int count)
{
	int		i;
	particle_t	*p;
	float		z_time, fall;

	count = R_WeatherCount (count, &r_rainintensity);
	if (r_partscript_live)
	{
		vec3_t	maxs, dir;

		VectorAdd (org, e_size, maxs);
		maxs[2] = org[2];	/* rain starts on the top face, not above it */
		dir[0] = x_dir;
		dir[1] = y_dir;
		dir[2] = z_dir ? -fabsf ((float) z_dir) : -600.0f;
		if (R_PartScript_Weather ("te_rain", org, maxs, dir, count, color))
			return;
	}

	/* How far the drop is allowed to fall before its timer gives up.
	 * Stock is the volume's own height, so a drop dies exactly as it
	 * leaves the brush -- which is why rain from a brush suspended
	 * above the floor stops in mid-air instead of reaching the ground.
	 * SoT's demo1 is the case that showed it: the volume bottom sits
	 * 587 units above one of the two player starts, so at that spawn
	 * the rain is a band overhead and never arrives.
	 *
	 * With collision on, the timer no longer has to be the thing that
	 * stops a drop -- the world is -- so let it keep falling and land.
	 * Still bounded, because a drop over a pit, or over a leak, may
	 * never hit anything at all: below the bottom of the world it can
	 * no longer be in front of anybody, and that bound scales with the
	 * map rather than being a number picked out of the air.
	 *
	 * Gated on r_raincollide because without the collision test this
	 * would only buy longer flights through solid geometry.  Never
	 * shortens the stock fall, so a volume taller than the drop's room
	 * below it keeps behaving exactly as it did.  uhexen2-2rxl. */
	fall = e_size[2];
	if (r_raincollide.integer && cl.worldmodel)
	{
		float	room = org[2] - cl.worldmodel->mins[2];
		if (room > fall)
			fall = room;
	}

	for (i = 0; i < count; i++)
	{
		vec3_t	spawn;

		/* Pick the spot before committing a particle to it, so a volume
		 * whose top plane is largely buried costs skipped drops rather
		 * than particles that die on the frame they were born. */
		if (!R_PickRainSpawn (org, e_size, spawn))
			continue;

		p = AllocParticle();
		if (!p)
			return;

		p->vel[0] = x_dir;	// X and Y motion
		p->vel[1] = y_dir;
		if (z_dir)
		{
		/* Fall speed the mapper asked for.  It rides in on the Z of the
		 * effect's direction vector, which the server has always sent and
		 * the client has always parsed and then ignored for rain -- so
		 * this costs no protocol change, and content that leaves it at
		 * zero (all of it, as far as we know) keeps the stock random
		 * speed below.  Jittered +/-25% because a field of drops all
		 * falling at exactly one speed reads as a moving texture rather
		 * than as rain.  Floored so a typo cannot produce drops that
		 * hang in the air long enough to exhaust the particle pool.
		 * uhexen2-km0d. */
			int speed = abs(z_dir);
			speed = speed * (768 + (rand() & 511)) / 1024;
			if (speed < 64)
				speed = 64;
			p->vel[2] = -speed;
		}
		else
		{
			p->vel[2] = -(rand() % 956);
			if (p->vel[2] > -256)
			{
				p->vel[2] += -256;
			}
		}

		z_time = -(fall/p->vel[2]);
		p->die = cl.time + z_time;
		p->color = color;
		p->ramp = rand() & 3;
		//p->veer = veer;

		p->type = pt_rain;

		VectorCopy (spawn, p->org);
	}
}

/*
===============
R_SnowEffect

MG
===============
*/
void R_SnowEffect (vec3_t org1, vec3_t org2, int flags, vec3_t alldir, int count)
{
	int		i, j, holdint;
	particle_t	*p;
	mleaf_t		*l;

	/* Every spawn below has to ask the world whether its point is solid, and
	 * the caller can get here without one: CL_UpdateEffects runs from
	 * CL_ReadFromServer straight after CL_ParseServerMessage, which reaches it
	 * with cl.worldmodel still NULL whenever CL_ParseServerInfo took one of its
	 * early returns.  Skipping a batch of flakes costs nothing -- the effect
	 * fires again on the next tick -- and R_PickRainSpawn next door already
	 * declines the same way.  uhexen2-3hts. */
	if (!cl.worldmodel)
		return;

	count *= snow_active.integer;
	count = R_WeatherCount (count, &r_snowintensity);
	if (r_partscript_live && R_PartScript_Weather ("te_snow", org1, org2, alldir, count, -1))
		return;
	for (i = 0; i < count; i++)
	{
		p = AllocParticle();
		if (!p)
			return;

		p->vel[0] = alldir[0];	// X and Y motion
		p->vel[1] = alldir[1];
		p->vel[2] = alldir[2] * ((rand() & 15) + 7)/10;

		p->flags = flags;

#ifdef GLQUAKE
		// have a console variable 'happy_snow' that makes all snowflakes happy snow!
		if ((rand() & 0x7f) <= 1)
			p->count = 69;	// happy snow!
		else if (flags & SFL_FLUFFY || (flags & SFL_MIXED && (rand() & 3)))
			p->count = (rand() & 31) + 10;	// From 10 to 41 scale, will be divided
		else
			p->count = 10;
#else
		if (flags & SFL_FLUFFY || (flags & SFL_MIXED && (rand() & 3)))
			p->count = (rand() & 3) + 2;	// From 2 to 5 extra
		else
			p->count = 1;	// Only one particle
#endif

		if (flags & SFL_HALF_BRIGHT)	// Start darker
			p->color = 26 + (rand() % 5);
		else
			p->color = 18 + (rand() % 12);

		if (!(flags & SFL_NO_TRANS))	// Start translucent
			p->color += 256;

		p->die = cl.time + 7;
		p->ramp = rand() & 3;
		//p->veer = veer;
		p->type = pt_snow;

		holdint = org2[0] - org1[0];
		p->org[0] = org1[0] + (rand() % holdint);
		holdint = org2[1] - org1[1];
		p->org[1] = org1[1] + (rand() % holdint);
		p->org[2] = org2[2];

		j = 50;
		l = Mod_PointInLeaf (p->org, cl.worldmodel);
	//	while (SV_PointContents(p->org) != CONTENTS_EMPTY && j < 50)
		while (l->contents != CONTENTS_EMPTY && j)
		{	// Make sure it doesn't start in a solid
			holdint = org2[0] - org1[0];
			p->org[0] = org1[0] + (rand() % holdint);
			holdint = org2[1] - org1[1];
			p->org[1] = org1[1] + (rand() % holdint);
			j--;	// No infinite loops
			l = Mod_PointInLeaf (p->org, cl.worldmodel);
		}
		if (l->contents != CONTENTS_EMPTY)
			Sys_Error ("Snow entity top plane is not in an empty area (sorry!)");

		VectorCopy(org1, p->min_org);
		VectorCopy(org2, p->max_org);
	}
}

/*
===============
R_ColoredParticleExplosion

===============
*/
void R_ColoredParticleExplosion (vec3_t org, int color, int radius, int counter)
{
	int		i, j;
	particle_t	*p;

	if (r_partscript_live && R_PartScript_ColorEffect ("te_coloredexplosion", org, NULL, counter, color))
		return;
	for (i = 0; i < counter; i++)
	{
		p = AllocParticle();
		if (!p)
			return;

		p->die = cl.time + 3;
		p->color = color;
		p->ramp = rand() & 3;

		if (i & 1)
		{
			p->type = pt_c_explode;
			for (j = 0; j < 3; j++)
			{
				p->org[j] = org[j] + ((rand() % (radius * 2)) - radius);
				p->vel[j] = (rand() & 511) - 256;
			}
		}
		else
		{
			p->type = pt_c_explode2;
			for (j = 0; j < 3; j++)
			{
				p->org[j] = org[j] + ((rand() % (radius * 2)) - radius);
				p->vel[j] = (rand() & 511) - 256;
			}
		}
	}
}

/*
===============
R_DrawParticles
===============
*/
extern	cvar_t	sv_gravity;

#if defined(GLQUAKE)
static const float ptex_coord[4][3][2] =
{
	{ {1.000, 0.000}, {1.000, 0.500}, {0.500, 0.000} },	// any, or snow count < 30
	{ {0.000, 1.000}, {0.500, 1.000}, {0.000, 0.500} },	// snow count >= 30
	{ {0.000, 0.000}, {0.815, 0.000}, {0.000, 0.815} },	// snow count >= 40
	{ {1.000, 1.000}, {1.000, 0.180}, {0.180, 1.000} }	// snow count >= 69 : happy snow!
};

/* How far a raindrop's billboard is stretched along its own velocity, and
 * how far it is squeezed across, relative to the 1.5-unit half-size every
 * other particle uses.  Long and thin is what makes it read as rain. */
#define RAIN_STREAK 3.0f
#define RAIN_WIDTH  0.5f

/* showtris: r_showtris's pass (GitHub #81).  The same triangles, white, on
 * the flat shader, with the blend and texture state left to the caller --
 * and always as triangles, since a wireframe of points is nothing. */
static void R_DrawParticles_Real (qboolean showtris)
{
    particle_t      *p;
    int             color;
    qboolean        square;
    GLuint          atlas;
#define SCALE_BASE  ((p->type == pt_snow) ? p->count/10 : 1)

    if (!active_particles)
        return;

    /* The off switch (uhexen2-a5nn.11).  Deliberately not spelled
     * r_particles: see the cvar's own comment in gl_rmain.c for why
     * importing upstream's numbering would collide with gl_particles and
     * walk back into uhexen2-2rxl.  Particles still SIMULATE with this off,
     * so toggling it mid-flight does not desync anything -- only the draw
     * is skipped. */
    if (!r_drawparticles.integer)
        return;

    square = !gl_particles.integer && !showtris;
    atlas = square ? 0 : R_JSParticleTexture ();

    /* Square mode draws flat colour, so it must NOT sample particletexture.
     * That texture is a 2x2 atlas of four flake/spark sprites, and the one
     * texcoord the point path can supply -- (0.5, 0.5) -- lands exactly on
     * the seam where all four quadrants meet, which is empty in the stock
     * 16x16 dot texture.  spart_frag multiplies the sample into the vertex
     * colour and then `if (color.a < 0.01) discard;`, so every point was
     * thrown away and gl_particles 0 rendered nothing at all: no rain, no
     * snow, no blood, no sparks.  Binding solid white makes the multiply a
     * no-op and gives square mode the flat particle it is asking for.
     * Reported against SoT by Garrett; uhexen2-2rxl. */
    if (!showtris)
    {
    R_BindTextureSlot (0, square ? gl_solid_white_texture : atlas ? atlas : particletexture);
    R_SetBlend (true);
    /* Inside an OIT pass, OIT_BeginTranslucency already configured the
     * per-buffer blend funcs (accum: ONE/ONE, reveal: ZERO/ONE_MINUS_SRC_COLOR).
     * Overriding with a single-buffer glBlendFunc would break WBOIT. */
    if (!OIT_InPass())
        R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    GL_SetAlphaThreshold(0.0f);
    }

    VectorScale(vup, atlas ? 2.0f : 1.5f, r_pup);
    VectorScale(vright, atlas ? 2.0f : 1.5f, r_pright);

    {
        glprogram_t *prog = showtris ? &gl_shader_flat
                                     : OIT_InPass() ? &gl_shader_particle_oit
                                                    : &gl_shader_particle;

#ifdef USE_SDL_GPU
    if (square && R_GPU () && RG_PointsUnsized ())
    {
        /* A device with no point size (-gpu on D3D12, #340 P7) draws every
         * point one pixel wide, and Vulkan without largePoints has only
         * size 1 in spec.  The squares are drawn as quads instead,
         * facing the view and two target pixels across at each particle's
         * depth, as GL_SetPointSize (2) makes them on GL: a pixel spans
         * depth * 2 tan(fov_y / 2) / height world units, height being the
         * viewport the point would have been sized against. */
        GLint   vp[4];
        float   ppx;    /* world units per target pixel, per unit of depth */

        R_GetViewport (vp);
        ppx = (vp[3] > 0) ? 2.0f * tanf (r_refdef.fov_y * (float) M_PI / 360.0f) / (float) vp[3] : 0.0f;
        GL_ImmBegin();
        for (p = active_particles; p; p = p->next)
        {
            vec3_t  c[4];
            float   depth, h;
            int     k;
            /* clockwise in view (right, then up), as the billboard path's
             * org, org+up, org+right is: this engine culls FRONT faces
             * (GL_Init), and the other winding drew nothing */
            static const int order[6] = { 0, 2, 1, 0, 3, 2 };

            depth = (p->org[0] - r_origin[0]) * vpn[0] + (p->org[1] - r_origin[1]) * vpn[1] +
                    (p->org[2] - r_origin[2]) * vpn[2];
            if (depth <= 0.0f)
                continue;       /* behind the eye: a point there is clipped too */
            h = depth * ppx;    /* half of two pixels */
            if (GL_ImmCount() >= GL_IMM_MAX_VERTS - 6)
            {
                GL_ImmEnd(GL_TRIANGLES, prog);
                GL_ImmBegin();
            }
            color = ((int)p->color) & 0x01ff;
            if (color < 256)
                GL_ImmColor3ubv((byte *)&d_8to24table[color]);
            else
                GL_ImmColor4ubv((byte *)&d_8to24TranslucentTable[color-256]);
            for (k = 0; k < 4; k++)
            {
                float   r = (k == 0 || k == 3) ? -h : h;
                float   u = (k < 2) ? -h : h;

                c[k][0] = p->org[0] + vright[0] * r + vup[0] * u;
                c[k][1] = p->org[1] + vright[1] * r + vup[1] * u;
                c[k][2] = p->org[2] + vright[2] * r + vup[2] * u;
            }
            GL_ImmTexCoord2f(0.5f, 0.5f);
            for (k = 0; k < 6; k++)
                GL_ImmVertex3f(c[order[k]][0], c[order[k]][1], c[order[k]][2]);
        }
        GL_ImmEnd(GL_TRIANGLES, prog);
    }
    else
#endif
    if (square)
    {
        /* Square/point mode: batch points, flush when buffer nears full */
        GL_SetPointSize(2.0f);
        GL_ImmBegin();
        GL_ImmTexCoord2f(0.5f, 0.5f);  /* retained across batch flushes */
        for (p = active_particles; p; p = p->next)
        {
            if (GL_ImmCount() >= GL_IMM_MAX_VERTS - 1)
            {
                GL_ImmEnd(GL_POINTS, prog);
                GL_ImmBegin();
            }
            color = ((int)p->color) & 0x01ff;
            if (color < 256)
                GL_ImmColor3ubv((byte *)&d_8to24table[color]);
            else
                GL_ImmColor4ubv((byte *)&d_8to24TranslucentTable[color-256]);
            GL_ImmVertex3f(p->org[0], p->org[1], p->org[2]);
        }
        GL_ImmEnd(GL_POINTS, prog);
        GL_SetPointSize(1.0f);
    }
    else
    {
        /* Billboard mode: CPU-built triangles, flush in batches */
        GL_ImmBegin();
        for (p = active_particles; p; p = p->next)
        {
            float scale;
            int i;
            /* Billboard axes.  Every particle but rain gets the shared
             * view-aligned pair; rain gets its own, built below. */
            const float *pup = r_pup, *pright = r_pright;
            vec3_t rain_up, rain_side;

            if (GL_ImmCount() >= GL_IMM_MAX_VERTS - (atlas ? 6 : 3))
            {
                GL_ImmEnd(GL_TRIANGLES, prog);
                GL_ImmBegin();
            }

            color = ((int)p->color) & 0x01ff;
            if (showtris)
                GL_ImmColor4f(1.0f, 1.0f, 1.0f, 1.0f);
            else if (color < 256)
                GL_ImmColor3ubv((byte *)&d_8to24table[color]);
            else
                GL_ImmColor4ubv((byte *)&d_8to24TranslucentTable[color-256]);

            scale = (p->org[0] - r_origin[0])*vpn[0] +
                    (p->org[1] - r_origin[1])*vpn[1] +
                    (p->org[2] - r_origin[2])*vpn[2];
            if (atlas)
            {
                /* Clockwise quad. Rain rotates the strip through 90 degrees;
                 * every flake uses the same scale and sprite. */
                static const int corners[6] = {0, 1, 3, 0, 3, 2};
                static const float uv[3][4][2] = {
                    {{.95f,.05f}, {.95f,.45f}, {.55f,.05f}, {.55f,.45f}},
                    {{.45f,.05f}, {.45f,.45f}, {.05f,.05f}, {.05f,.45f}},
                    {{.45f,.55f}, {.05f,.55f}, {.45f,.95f}, {.05f,.95f}}
                };
                int tile = p->type == pt_rain ? 2 : p->type == pt_snow ? 1 : 0;
                vec3_t v[4];
                scale = scale < 20 ? 1 : 1 + scale * 0.004;
                VectorCopy(p->org, v[0]);
                VectorMA(p->org, scale, pup, v[1]);
                VectorMA(p->org, scale, pright, v[2]);
                VectorMA(v[1], scale, pright, v[3]);
                for (i = 0; i < 6; ++i)
                {
                    int k = corners[i];
                    GL_ImmTexCoord2f(uv[tile][k][0], uv[tile][k][1]);
                    GL_ImmVertex3f(v[k][0], v[k][1], v[k][2]);
                }
                continue;
            }
            if (scale < 20)
                scale = SCALE_BASE;
            else
                scale = SCALE_BASE + scale * 0.004;

            i = 0;
            if (p->type == pt_snow)
            {
                if (p->count >= 69)      i = 3;
                else if (p->count >= 40) i = 2;
                else if (p->count >= 30) i = 1;
            }
            else if (p->type == pt_rain)
            {
            /* Rain and snow drew the same round blob off the same sprite,
             * which is why a downpour read as drifting flakes -- Mathuzzz
             * asked for rain that looks like rain.  Rather than spend an
             * atlas slot (all four are taken by the snow sizes) stretch the
             * billboard along the drop's own velocity and thin it across:
             * same sprite, same triangle, same vertex count, but it now
             * draws as a streak pointing the way the drop is going.
             *
             * The streak trails from the head, so it is built along -vel.
             * Width runs perpendicular to both the fall and the view, which
             * degenerates when you look straight up or down the rain; in
             * that case the length comes out zero and we keep the stock
             * view-aligned pair.  uhexen2-km0d. */
                vec3_t vdir;
                VectorCopy(p->vel, vdir);
                if (VectorNormalize(vdir) > 0.0f)
                {
                    CrossProduct(vdir, vpn, rain_side);
                    if (VectorNormalize(rain_side) > 0.0f)
                    {
                        VectorScale(vdir, -1.5f * RAIN_STREAK, rain_up);
                        VectorScale(rain_side, 1.5f * RAIN_WIDTH, rain_side);
                        pup = rain_up;
                        pright = rain_side;
                    }
                }
            }

            GL_ImmTexCoord2f(ptex_coord[i][0][0], ptex_coord[i][0][1]);
            GL_ImmVertex3f(p->org[0], p->org[1], p->org[2]);
            GL_ImmTexCoord2f(ptex_coord[i][1][0], ptex_coord[i][1][1]);
            GL_ImmVertex3f(p->org[0] + pup[0]*scale,
                           p->org[1] + pup[1]*scale,
                           p->org[2] + pup[2]*scale);
            GL_ImmTexCoord2f(ptex_coord[i][2][0], ptex_coord[i][2][1]);
            GL_ImmVertex3f(p->org[0] + pright[0]*scale,
                           p->org[1] + pright[1]*scale,
                           p->org[2] + pright[2]*scale);
        }
        GL_ImmEnd(GL_TRIANGLES, prog);
    }
    }

    if (showtris)
        return;
    GL_SetAlphaThreshold(0.01f);
    /* OIT_EndTranslucency will restore blend state; don't yank GL_BLEND
     * mid-pass or subsequent OIT draws lose their MRT contribution. */
    if (!OIT_InPass())
        R_SetBlend (false);
}

void R_DrawParticles (void)
{
    R_DrawParticles_Real (false);
    R_PartScript_Draw (false);
}

void R_DrawParticles_ShowTris (void)
{
    R_DrawParticles_Real (true);
    R_PartScript_Draw (true);
}

#else	/* !GLQUAKE */

void R_DrawParticles (void)
{
	particle_t	*p;
	int		i;
	float		vel0, vel1, vel2;
	vec3_t		save_org;
	/* File-local extern, matching sv_gravity above: the software build's
	 * header set has no glquake.h to declare it, and the cvar itself lives
	 * in r_soft_web.c with the renderer's other owned cvars. */
	extern	cvar_t	r_drawparticles;

	if (!r_drawparticles.integer)
		return;

	D_StartParticles ();

	VectorScale (vright, xscaleshrink, r_pright);
	VectorScale (vup, yscaleshrink, r_pup);
	VectorCopy (vpn, r_ppn);

	for (p = active_particles ; p ; p = p->next)
	{
		switch (p->type)
		{
		case pt_snow:
			VectorCopy(p->org, save_org);
			D_DrawParticle (p);

			for (i = 1; i < p->count; i++)
			{
				switch (i)
				{
				// FIXME:  More translucency
				//	   on outside particles?

			//	case 0:
			//	// original
			//		break;
				case 1:
				// One to right
					p->org[0] = save_org[0] + vright[0];
					p->org[1] = save_org[1] + vright[1];
					p->org[2] = save_org[2] + vright[2];
					break;
				case 2:
				// One above
					p->org[0] = save_org[0] + vup[0];
					p->org[1] = save_org[1] + vup[1];
					p->org[2] = save_org[2] + vup[2];
					break;
				case 3:
				// One to left
					p->org[0] = save_org[0] - vright[0];
					p->org[1] = save_org[1] - vright[1];
					p->org[2] = save_org[2] - vright[2];
					break;
				case 4:
				// One below
					p->org[0] = save_org[0] - vup[0];
					p->org[1] = save_org[1] - vup[1];
					p->org[2] = save_org[2] - vup[2];
					break;
				default:
					Con_Printf ("count too big!\n");
					break;
				}
				D_DrawParticle (p);
			}
			VectorCopy(save_org, p->org);	// Restore origin
			break;

		case pt_rain:
			VectorCopy(p->org, save_org);

			vel0 = p->vel[0]*.001;
			vel1 = p->vel[1]*.001;
			vel2 = p->vel[2]*.001;

			for (i = 0; i < 4; i++)
			{
				D_DrawParticle(p);
				p->org[0] += vel0;
				p->org[1] += vel1;
				p->org[2] += vel2;
 			}
			D_DrawParticle(p);

			VectorCopy(save_org, p->org);	// Restore origin
			break;

		default:
			D_DrawParticle (p);
			break;
		}
	}
	R_PartScript_DrawSoft ();

	D_EndParticles ();
}
#endif	/* R_DrawParticles */


void R_UpdateParticles (void)
{
	particle_t	*p, *kill;
	float		grav, grav2, percent;
	int		i;
	float		time2, time3, time4;
	float		time1;
	float		dvel;
	float		frametime;
	float		vel0, vel1, vel2;
	float		colindex;
	vec3_t		diff;
//	vec3_t		save_org;
//	float		speed;
//	qboolean	in_solid;

	if (cls.state == ca_disconnected)
		return;

	/* Particles outlive a level change.  Neither CL_ClearState nor
	 * Host_ClearMemory touches the active list -- the only R_ClearParticles
	 * calls are R_NewMap, CL_Disconnect and Host_Restart_f -- and R_NewMap runs
	 * at the very END of CL_ParseServerInfo.  So between Host_ClearMemory's
	 * memset of cl and the new map's serverinfo there is a window with no world
	 * and the previous map's particles still on the list.  cls is not memset
	 * across a changelevel, so cls.state stays ca_connected right through it
	 * and the test above lets the loop run.
	 *
	 * Three sites below then ask Mod_PointInLeaf about a NULL model -- rain
	 * collision under r_raincollide (default on), and both halves of the snow
	 * melt -- which is a Sys_Error to desktop on any map with weather, on level
	 * change.  Nothing can draw a particle without a world anyway, and R_NewMap
	 * clears the list on arrival, so the whole pass is dead work here.
	 * uhexen2-3hts. */
	if (!cl.worldmodel)
		return;

	/* Render rate, for smooth motion -- but not while the game is paused.
	 * Upstream stepped particles by cl.time - cl.oldtime, which a pause
	 * holds at 0; host_frametime keeps running, so snow, rain and smoke
	 * kept moving under the PAUSED plaque (and, their die times being in
	 * cl.time, fell forever).  Seen while signing off #84. */
	frametime = cl.paused ? 0.0f : host_frametime;
//	Con_Printf("%10.5f\n", frametime);
	time4 = frametime * 20;
	time3 = frametime * 15;
	time2 = frametime * 10;
	time1 = frametime * 5;
	grav = frametime * sv_gravity.value * 0.05;
	grav2 = frametime * sv_gravity.value * 0.025;
	dvel = 4 * frametime;
	percent = (frametime / HX_FRAME_TIME);
	R_PartScript_Update (frametime);

	for ( ;; )
	{
		kill = active_particles;
		if (kill && kill->die < cl.time)
		{
			active_particles = kill->next;
			kill->next = free_particles;
			free_particles = kill;
			continue;
		}
		break;
	}

	for (p = active_particles ; p ; p = p->next)
	{
		for ( ;; )
		{
			kill = p->next;
			if (kill && kill->die < cl.time)
			{
				p->next = kill->next;
				kill->next = free_particles;
				free_particles = kill;
				continue;
			}
			break;
		}

		if (p->type == pt_rain)
		{
			/* Not while paused (frametime 0): four steps of vel * .001 and
			 * one of vel * -.004 cancel only in exact arithmetic, so each
			 * paused frame left a float residue, and a drop drifted by
			 * however many frames the pause lasted -- the GL-against--gpu
			 * particle sweeps then compared raindrops a fraction of a pixel
			 * apart run to run (#340).  The collision test below still
			 * runs, paused or not. */
			if (frametime != 0.0f)
			{
				vel0 = p->vel[0]*.001;
				vel1 = p->vel[1]*.001;
				vel2 = p->vel[2]*.001;
				for (i = 0; i < 4; i++)
				{
					p->org[0] += vel0;
					p->org[1] += vel1;
					p->org[2] += vel2;
				}
				p->org[0] += p->vel[0] * (frametime - .004);
				p->org[1] += p->vel[1] * (frametime - .004);
				p->org[2] += p->vel[2] * (frametime - .004);
			}

			/* Stop at the first solid the drop lands in, rather than
			 * sailing through it.  A point test, like the one snow does:
			 * a drop moving 256-955 u/s covers 4-16 units per frame at
			 * 60fps, so it can still tunnel through a brush thinner than
			 * that.  Snow carries the same limitation and Raven left a
			 * commented-out stepped sweep next to it; if thin-brush
			 * tunnelling ever shows up in practice, that is where the fix
			 * goes for both.  uhexen2-km0d. */
			if (r_raincollide.integer)
			{
				mleaf_t	*l = Mod_PointInLeaf (p->org, cl.worldmodel);
				if (l->contents != CONTENTS_EMPTY)
					p->die = -1;
			}
		}
		else if (p->type == pt_snow)
		{
			if (p->vel[0] == 0 && p->vel[1] == 0 && p->vel[2] == 0)
			{
			// Stopped moving
				if (p->color == 256 + 31)	// Most translucent white
				{
				// Go away
					p->die = -1;
				}
				else
				{
				// Count fifty and fade in translucency
				// once each time
					p->ramp += 1;
					if (p->ramp >= 7)
					{
						p->color += 1;	//Get more translucent
						p->ramp = 0;
					}
				}
			}
			else
			{
			// FIXME: If flake going fast enough, can go through,
			//	  do a check in increments ot 10, max?
			// if not in_bounds Get length of diff, add in
			// increments of 4 & check solid
				mleaf_t		*l;

				if (snow_flurry.integer == 1)
				{
				    if (rand() & 31)
				    {
				// Add flurry movement
					float			snow_speed;
					vec3_t			save_vel;
					snow_speed = p->vel[0] * p->vel[0] +
							p->vel[1] * p->vel[1] +
							p->vel[2] * p->vel[2];
					snow_speed = Q_sqrt(snow_speed);

					VectorCopy(p->vel, save_vel);

					save_vel[0] += ( (rand() * (2.0 / RAND_MAX)) - 1 ) * 30;
					save_vel[1] += ( (rand() * (2.0 / RAND_MAX)) - 1 ) * 30;
					if ((rand() & 7) || p->vel[2] > 10)
						save_vel[2] += ( (rand() * (2.0 / RAND_MAX)) - 1 ) * 30;

					VectorNormalizeFast(save_vel);
					VectorScale(save_vel, snow_speed, p->vel);	// retain speed but use new dir
				    }
				}

				/*
				VectorScale(p->vel, frametime, diff);
				speed = VectorNormalize(diff);
				in_solid = false;
				if (!(p->flags & SFL_IN_BOUNDS))
				{
				// Not cut off by bounds
					if (speed >= 8)
					{
					// Moving more than 8 pixels this turn
						for (i = 4; i < speed; i += 4)
						{
						// Check for solid in increments of 4
							VectorScale(diff, i, save_org);
							VectorAdd(p->org, save_org, save_org);
						//	if (SV_PointContents(save_org) != CONTENTS_EMPTY)
								l = Mod_PointInLeaf (save_org, cl.worldmodel);
							if (l->contents != CONTENTS_EMPTY)
							{
								in_solid = true;
								VectorCopy(save_org, p->org);
								break;
							}
						}
					}
				}

				if (!in_solid)
				*/
				{
					VectorScale(p->vel, frametime, diff);
					VectorAdd(p->org, diff, p->org);
				}

				if (p->flags & SFL_IN_BOUNDS)
				{
				// Always stay inside the boundry!
					if ( p->org[0] < p->min_org[0]	||
						p->org[0] > p->max_org[0] ||
						p->org[1] < p->min_org[1] ||
						p->org[1] > p->max_org[1] ||
						p->org[2] < p->min_org[2] ||
						p->org[2] > p->max_org[2] )
					{
						p->die = -1;
					}
				}
				else
				{
					// if hit solid, go to last position,
					// no velocity, fade out.
					l = Mod_PointInLeaf (p->org, cl.worldmodel);
					if (l->contents != CONTENTS_EMPTY) // || in_solid == true
					{
						if (p->flags & SFL_NO_MELT)
						{
						// Don't melt, just die
							p->die = -1;
						}
						else
						{
						// still have small prob of snow melting on emitter
							VectorScale(diff, 0.2, p->vel);
							i = 6;
							while (l->contents != CONTENTS_EMPTY)
							{
								p->org[0] -= p->vel[0];
								p->org[1] -= p->vel[1];
								p->org[2] -= p->vel[2];
								i--; //no infinite loops
								if (!i)
								{
									p->die = -1;	//should never happen now!
									break;
								}
								l = Mod_PointInLeaf (p->org, cl.worldmodel);
							}
							p->vel[0] = p->vel[1] = p->vel[2] = 0;
							p->ramp = 0;
						}
					}
				}
			}
		}
		else
		{
			p->org[0] += p->vel[0] * frametime;
			p->org[1] += p->vel[1] * frametime;
			p->org[2] += p->vel[2] * frametime;
		}

		switch (p->type)
		{
		case pt_static:
			break;

		case pt_fire:
			p->ramp += time1;
			if ((int)p->ramp >= 6)
				p->die = -1;
			else
				p->color = ramp3[(int)p->ramp];
			p->vel[2] += grav;
			break;

		case pt_explode:
			p->ramp += time2;
			if ((int)p->ramp >= 8)
				p->die = -1;
			else
				p->color = ramp1[(int)p->ramp];
			for (i = 0; i < 3; i++)
				p->vel[i] += p->vel[i]*dvel;
			p->vel[2] -= grav;
			break;

		case pt_explode2:
			p->ramp += time3;
			if ((int)p->ramp >= 8)
				p->die = -1;
			else
				p->color = ramp2[(int)p->ramp];
			for (i = 0; i < 3; i++)
				p->vel[i] -= p->vel[i] * frametime;
			p->vel[2] -= grav;
			break;

		case pt_c_explode:
			p->ramp += time2;
			if ((int)p->ramp >= 8)
				p->die = -1;
			else if (time2)
				p->color--;
			for (i = 0; i < 3; i++)
				p->vel[i] += p->vel[i]*dvel;
			p->vel[2] -= grav;
			break;

		case pt_c_explode2:
			p->ramp += time3;
			if ((int)p->ramp >= 8)
				p->die = -1;
			else if (time3)
				p->color -= 2;
			for (i = 0; i < 3; i++)
				p->vel[i] -= p->vel[i] * frametime;
			p->vel[2] -= grav;
			break;

		case pt_grav:
#ifdef QUAKE2
			p->vel[2] -= grav * 20;
			break;
#endif
		case pt_slowgrav:
			p->vel[2] -= grav;
			break;

		case pt_fastgrav:
			p->vel[2] -= grav * 4;
			break;

		case pt_grensmoke:
			p->vel[0] += time3 * ((rand() % 3) - 1);
			p->vel[1] += time3 * ((rand() % 3) - 1);
			p->vel[2] += time3 * ((rand() % 3) - 1);
			break;

		case pt_rain:
			break;

		case pt_snow:
			break;

		case pt_fireball:
			p->ramp += time3;
			if ((int)p->ramp >= 16)
				p->die = -1;
			else
				p->color = ramp4[(int)p->ramp];
			break;

		case pt_acidball:
			p->ramp += time4 * 1.4;
			if ((int)p->ramp >= 23)
				p->die = -1;
			else if ((int)p->ramp >= 15)
				p->color = ramp11[(int)p->ramp - 15];
			else
				p->color = ramp10[(int)p->ramp];
			p->vel[2] -= grav;
			break;

		case pt_spit:
			p->ramp += time3;
			if ((int)p->ramp >= 16)
				p->die = -1;
			else
				p->color = ramp6[(int)p->ramp];
		//	p->vel[2] += grav * 2;
			break;

		case pt_ice:
			if (r_particle_adv.value == 1)
				Particle_IceToSnow (p);
			p->ramp += time4;
			if ((int)p->ramp >= 16)
				p->die = -1;
			else
				p->color = ramp5[(int)p->ramp];
			p->vel[2] -= grav;
			break;

		case pt_spell:
			p->ramp += time2;
			if ((int)p->ramp >= 16)
				p->die = -1;
			else
				p->color = ramp7[(int)p->ramp];
		//	p->vel[2] += grav * 2;
			break;

		case pt_test:
			p->vel[2] += 1.3;
			p->ramp += time3;
			if ((int)p->ramp >= 13 || ((int)p->ramp > 10 && (int)p->vel[2] < 20) )
				p->die = -1;
			else
				p->color = ramp8[(int)p->ramp];
			break;

		case pt_quake:
			p->vel[0] *= 1.05;
			p->vel[1] *= 1.05;
			p->vel[2] -= grav * 4;
			break;

		case pt_rd:
			if (!frametime)
				break;

			p->ramp += percent;
			if ((int)p->ramp > 50)
			{
				p->ramp = 50;
				p->die = -1;
			}
			p->color = 256 + 16 + 16 - (p->ramp / (50/16));

			VectorSubtract(rider_origin, p->org, diff);

			/*
			p->org[0] += diff[0] * p->ramp / 80;
			p->org[1] += diff[1] * p->ramp / 80;
			p->org[2] += diff[2] * p->ramp / 80;
			*/
			vel0 = 1 / (51 - p->ramp);
			p->org[0] += diff[0] * vel0;
			p->org[1] += diff[1] * vel0;
			p->org[2] += diff[2] * vel0;

			break;

		case pt_gravwell:
			if (!frametime)
				break;

			p->ramp += percent;
			if ((int)p->ramp > 35)
			{
				p->ramp = 35;
				p->die = -1;
			}

			VectorSubtract(rider_origin, p->org, diff);
			/*
			p->org[0] += diff[0] * p->ramp / 80;
			p->org[1] += diff[1] * p->ramp / 80;
			p->org[2] += diff[2] * p->ramp / 80;
			*/

			vel0 = 1 / (36 - p->ramp);
			p->org[0] += diff[0] * vel0;
			p->org[1] += diff[1] * vel0;
			p->org[2] += diff[2] * vel0;

			break;

		case pt_vorpal:
			--p->color;
			if ((int)p->color <= 37 + 256)
				p->die = -1;
			break;

		case pt_setstaff:
			p->ramp += time1;
			if ((int)p->ramp >= 16)
				p->die = -1;
			else
				p->color = ramp9[(int)p->ramp];

			p->vel[0] *= 1.08 * percent;
			p->vel[1] *= 1.08 * percent;
			p->vel[2] -= grav2;
			break;

		case pt_redfire:
			p->ramp += frametime * 3;
			if ((int)p->ramp >= 8)
				p->die = -1;
			else
				p->color = ramp12[(int)p->ramp] + 256;

			p->vel[0] *= .9;
			p->vel[1] *= .9;
			p->vel[2] += grav/2;
			break;

		case pt_bluestep:
		// HexenWorld: footstep puff, as its client ran it
			p->ramp += frametime * 8;
			if ((int)p->ramp >= 16)
				p->die = -1;
			else
				p->color = ramp13[(int)p->ramp] + 256;

			p->vel[0] *= .9;
			p->vel[1] *= .9;
			p->vel[2] += grav;
			break;

		case pt_magicmissile:
			--p->color;
			if ((int)p->color < 149)
				p->color = 149;
			p->ramp += time1;
			if ((int)p->ramp > 16)
				p->die = -1;
			break;

		case pt_boneshard:
			--p->color;
			if ((int)p->color < 368)
				p->die = -1;
			break;

		case pt_scarab:
			--p->color;
			if ((int)p->color < 250)
				p->die = -1;
			break;

		case pt_darken:
			p->vel[2] -= grav;	//Also gravity
			--p->color;
			colindex = 0;
			while (colindex < 224)
			{
				if (colindex == 192 || colindex == 200)
					colindex += 8;
				else
					colindex += 16;
				if (p->color == colindex)
					p->die = -1;
			}
		    break;
		}
	}
}

