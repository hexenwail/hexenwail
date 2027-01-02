/* gl_uniforms.h -- the two std140 uniform blocks shared by every file-backed
 * draw program
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

/* Two blocks, one buffer each, split BY SHADER STAGE:
 *
 *   VertParams  bound at UBO_BINDING_VERT -- the matrices, the particle
 *               billboard basis, the pose/instance indices.
 *   FragParams  bound at UBO_BINDING_FRAG -- fog, the alpha mask pair, the
 *               world lighting knobs, caustics, sky fog and wind.
 *
 * Split by stage rather than by update frequency because SDL_GPU's stage
 * separation is a hard constraint -- SDL_PushGPUVertexUniformData and
 * SDL_PushGPUFragmentUniformData are separate calls into separate descriptor
 * sets (1 and 3) -- where frequency is only an optimization.  A frequency
 * split can still be layered on later by halving either block; shader bodies
 * would not notice, because they name members through the aliases in
 * engine/shaders/uniforms.inc rather than by slot.
 *
 * Eye position and cl.time are the only values both stages want, and a stage
 * cannot reach into the other's descriptor set, so they are duplicated.
 * R_SetEyePos and R_SetFrameTime write both copies, which is what keeps them
 * from drifting.
 *
 * Every member is vec4, mat4 or ivec4 -- see engine/shaders/uniforms.inc for
 * why that is a safety property and not a style choice.  The mirrors below are
 * therefore exact by construction, pinned by COMPILE_TIME_ASSERT in the .c and
 * checked once against the driver's own GL_UNIFORM_BLOCK_DATA_SIZE.
 *
 * uhexen2-p4ln.
 */

#ifndef GL_UNIFORMS_H
#define GL_UNIFORMS_H

/* C mirrors.  Field order and types must match uniforms.inc exactly. */
typedef struct {
	float	mvp[16];	/*   0 */
	float	modelview[16];	/*  64 */
	float	model[16];	/* 128 */
	float	viewproj[16];	/* 192 */
	float	scene[4];	/* 256  xyz eye position, w cl.time */
	float	pup[4];		/* 272  xyz particle billboard up */
	float	pright[4];	/* 288  xyz particle billboard right */
	float	vpn[4];		/* 304  xyz view forward */
	float	porigin[4];	/* 320  xyz camera origin, w particle time */
	int	posei[4];	/* 336  x pose base, y instance base, z pose vertex type,
				 *      w skeletal blend-from pose base */
	float	alias[4];	/* 352  x alias dynamic-light scale (#450), y skeletal pose blend */
} r_vertparams_t;		/* 368 */

typedef struct {
	float	scene[4];	/*   0  xyz eye position, w cl.time */
	float	fog[4];		/*  16  xyz fog color, w density or inverse linear range */
	float	mask[4];	/*  32  x alpha threshold, y force-opaque alpha,
				 *      z lightmap overbright, w bicubic lightmap */
	float	caustics[4];	/*  48  xy world caustics, zw alias caustics */
	float	soft[4];	/*  64  xyz soft-particle params */
	float	skyfog[4];	/*  80  rgb sky fog color, a blend */
	float	sky[4];		/*  96  xy sky wind uv offset, z linear fog start (0 = EXP2) */
	float	debug[4];	/* 112  x r_fullbright, y r_lightmap */
	float	skydir[4];	/* 128  xyz cubemap wind direction, w cubemap yaw */
	float	texeff[4];	/* 144  TextEff: xy sampler mode and scale, zw detail
				 *      strength and scale (negative for repeats per tile) */
	float	water[4];	/* 160  planar water reflection (#30): x target scale
				 *      (0 off), y eye height above the water, z warp
				 *      offset, w warp phase */
	float	refract[4];	/* 176  water refraction (#1304 W2): x 1 on this face,
				 *      y ripple offset, z 2 when the target holds a
				 *      refraction column (0 one column), w 0 */
	float	ripple[4];	/* 192  water ripple map (#1304 W3): x diffuse uv scale (0 off),
				 *      y 1/world_span, z wobble scale, w crest highlight */
} r_fragparams_t;		/* 208 */

/* AliasFrag (engine/shaders/alias.inc), salias_frag's own block, at
 * UBO_BINDING_ALIAS_FRAG (#450, alias slice S2).  A block member is GLOBAL,
 * where the loose uniforms these replaced were per-program state, so every
 * path that draws with an alias-family program writes what it reads first:
 *
 *   lightview, grid  R_LightCluster_BindForAlias, once a frame, before any
 *                    alias draw.  Read only where v_dlightscale > 0, which
 *                    needs R_LightCluster_AliasActive -- the same gate the
 *                    write is behind.
 *   warp xy (turb)   GL_ImmEnd from imm_turb; the skeletal and instanced
 *                    draws write 0.
 *   warp z (spans)   R_SetSpanCell around the brush-poly and liquid batches,
 *                    back to 0 after each; the skeletal and instanced draws
 *                    write 0.
 *   material,        GL_ImmEnd from imm_alias_material / imm_alias_lightdir;
 *   lightdir         the skeletal draw passes the same pair through; the
 *                    instanced draw writes them per batch (world-space light),
 *                    and 0 material for its fullbright pass.
 *
 * Seeded with material and lightdir (0,0,1), imm_*'s resting values. */
typedef struct {
	float	lightview[16];	/*   0  world -> eye, no entity transform */
	float	grid[4];	/*  64  xy viewport origin, zw froxels per pixel */
	float	gridz[4];	/*  80  xy zlogscale, zlogbias */
	float	warp[4];	/*  96  xy liquid warp (amplitude, time), z span cell */
	float	material[4];	/* 112  normal intensity, gloss intensity, exponent, ORM */
	float	lightdir[4];	/* 128  xyz model light direction */
	float	chrome[4];	/* 144  x TextEff chrome (#809), 2 * strength, 0 = off;
				 *      y cubemap chrome (#31) strength, 0 = off */
	float	envbasis[16];	/* 160  eye -> skybox cube direction (#31) */
} r_aliasfrag_t;		/* 224 */

/* AliasVert (engine/shaders/alias.inc), the alias vertex stages' own block, at
 * UBO_BINDING_ALIAS_VERT (#450, alias slices S3 and S4):
 *
 *   lightview    salias_inst_vert's.  R_LightCluster_BindForAlias through
 *                R_SetAliasLightGrid, once a frame, the same lc_view as
 *                AliasFrag's copy.  The stage reads it on every vertex to
 *                build v_eyepos; only the fragment stage's use of that
 *                varying is gated on v_dlightscale > 0.
 *   shade, light sskeletal_vert's.  GL_DrawAliasSkeletal through
 *                R_SetSkelLight, every skeletal draw, before its flush.
 *
 * Seeded with an identity lightview and zero lighting.  The loose lightview it
 * replaced started at GL's zeros; either value only reaches v_eyepos, which
 * the fragment stage ignores while the scale is 0, and the scale is 0
 * whenever the grid is not live.  The lighting seed is never read: no
 * skeletal draw reaches its flush without writing both. */
typedef struct {
	float	lightview[16];	/*   0  world -> eye, no entity transform */
	float	shade[4];	/*  64  xyz model-space shade vector, w fullbright pass */
	float	light[4];	/*  80  rgb light (tint and scale folded in), a entity alpha */
	float	chrome[4];	/*  96  TextEff chrome (#809): xyz eye in model space, w uv scale */
	float	chromed[4];	/* 112  xy chrome uv drift, z 1 = chrome on */
} r_aliasvert_t;		/* 128 */

/* WorldFrag (engine/shaders/world.inc), the world fragment stages' own block,
 * at UBO_BINDING_WORLD_FRAG (#450, world slice W2).  sworld_frag and
 * sworld_opaque_frag also read FragParams' fog, alpha pair, overbright,
 * bicubic, world caustics and debug views.  A block member is GLOBAL, where
 * the loose uniforms these replaced were each program's own, so EVERY path
 * that draws with a world program writes all of it, every draw, through one
 * R_SetWorldFrag call, then flushes, then draws.  The per-draw arguments, by
 * path (the overbright is R_WorldOverbright on every one, 1 under
 * r_fullbright, so no path draws brighter than another; GitHub #489):
 *
 *   path                          fog        alpha        force  warp
 *   GL_ImmPushBlocks              r_fog_*    imm_* (-1->0) imm   imm_turb
 *   DrawTextureChains_FlushBatch  bind-time  0.01         1      0
 *   DrawTextureChains_DrawDeferred r_fog_*   0.666 / 0.01 1      0
 *   R_DrawBrushModel              r_fog_*    0.01         1      0
 *   R_DispatchBrushInstancedPass  r_fog_*    0.01 / 0.666 1      0
 *   R_DrawWorldCulled             r_fog_*    0.01         1      0
 *
 * Everything else comes from the frame
 * record the R_SetWorldFrame* setters below fill, once a frame, from where the
 * values are decided: R_SetupFrame (caustics, bicubic, debug views, material,
 * softemu, span cell, offset mapping), R_LightCluster_BindForWorld (the froxel lookup, dlight
 * scale, one-sided tolerance and the realtime map lights' switch, #158) and R_LightStyles_FrameSetup (the lightstyle
 * mode).  Two frame values are overridden mid-frame, both by lit water around
 * its batches: the span cell, through R_SetSpanCell, exactly as it did the
 * loose u_spans, and the one-sided tolerance, through R_SetWorldLiquid, which
 * turns it off because a liquid is seen, and lit, from both sides (#97).
 *
 * Seeded like the loose uniforms started: all zero (every effect off), with an
 * identity lightview. */
typedef struct {
	float	lightview[16];	/*   0  world -> eye, no entity transform */
	float	grid[4];	/*  64  xy viewport origin, zw froxels per pixel */
	float	gridz[4];	/*  80  xy zlogscale, zlogbias; z dynamic-light scale;
				 *      w one-sided tolerance, 0 = both sides (#97) */
	float	warp[4];	/*  96  xy liquid warp (amplitude, time), z span cell */
	float	material[4];	/* 112  normal intensity, gloss intensity, exponent, ORM */
	float	softemu[4];	/* 128  texture dither, banding, screen dither, any live */
	float	lmstyles[4];	/* 144  x 1 = GPU lightstyles, y the CPU shift as a factor,
				 *      z 1 = deluxemap atlas bound (#1304 L3) */
	float	shiny[4];	/* 160  TextEff shine (#809): x 2 * alpha (0 = off), y uv scale,
				 *      z distance factor, w normalize; per texture */
	float	rusty[4];	/* 176  TextEff overlay (#809): x uv scale (0 = off); per texture */
	float	rtworld[4];	/* 192  realtime map lights (#158): x 1 = on, y baked lightmap scale */
	float	rtmin[4];	/* 208  rgb the compiler's minlight floor, lightmap units */
	float	offsetmap[4];	/* 224  offset mapping (#1304 M1): x mode (0 off, 1 offset,
				 *      2 relief), y depth in texture repeats */
} r_worldfrag_t;		/* 240 */

/* OitFrag (engine/shaders/oit.inc), the OIT twins' own block, at
 * UBO_BINDING_OIT_FRAG (#450 W3): what the OIT programs' fragment stages
 * output this pass.  Unlike every other block here it is not written per draw,
 * and need not be.  It is per-PASS state with exactly one writer,
 * R_SetOITMode, called at each OIT pass transition in gl_postprocess.c
 * (OIT_BeginTranslucency, OIT_NextPass, OIT_EndTranslucency) before any draw of
 * that pass, so every OIT draw's own flush carries it.  The loose u_oit_mode /
 * u_mboit_ms it replaced were per-program, but GL_SetOITMode wrote all six
 * programs the same value at the same moments, so one global copy holds
 * exactly what each of them did.  No other program declares the block, so a
 * stale value can only ever be the previous pass's, and no OIT program draws
 * outside a pass.
 *
 * Seeded with mode 0, single-sampled: what GL_InitOITProgramSplit seeded the
 * loose pair with. */
typedef struct {
	int	mode[4];	/*   0  x mode (0 WBOIT, 1 MBOIT moments, 2 MBOIT
				 *      composite), y moment targets multisampled */
} r_oitfrag_t;			/* 16 */

void	R_Uniforms_Init (void);
void	R_Uniforms_Shutdown (void);

/* Point a freshly linked program's blocks at our binding points and report
 * which of them it actually declares, -1 for a block it does not.  Safe on a
 * program declaring neither, which is every shader still written as a C string
 * literal.  The out pointers may be NULL.
 *
 * The pinning cannot be expressed in the shader: layout(binding=) on a uniform
 * block is GL 4.2 / GLSL ES 3.10 and the ES tier runs ES 3.00.  So this is the
 * only place the binding point is chosen, and UBO_BINDING_* in gl_shader.h is
 * the only place the two sides meet. */
void	R_BindProgramBlocks (GLuint program, GLint *out_vert, GLint *out_frag);

/* The same for AliasFrag: its block index in `program`, pinned to
 * UBO_BINDING_ALIAS_FRAG, or -1 if the program declares no such block, which
 * is every program but those that link salias_frag. */
GLint	R_BindAliasFragBlock (GLuint program);

/* The same for AliasVert, at UBO_BINDING_ALIAS_VERT; -1 for every program but
 * the instanced ones (#450 S3) and the skeletal ones (S4). */
GLint	R_BindAliasVertBlock (GLuint program);

/* The same for WorldFrag, at UBO_BINDING_WORLD_FRAG; -1 for every program but
 * the three world ones (#450 W2). */
GLint	R_BindWorldFragBlock (GLuint program);

/* The same for OitFrag, at UBO_BINDING_OIT_FRAG; -1 for every program but the
 * OIT twins (#450 W3). */
GLint	R_BindOITFragBlock (GLuint program);

/* Setters.  Each writes the CPU shadow and marks its block dirty only when the
 * value actually changed; nothing reaches the GPU until R_FlushUniforms. */

/* VertParams */
void	R_SetMVP (const float *m16);
void	R_SetModelView (const float *m16);
void	R_SetModelMatrix (const float *m16);
void	R_SetViewProj (const float *m16);
void	R_SetParticleBasis (const float *pup, const float *pright,
			    const float *vpn, const float *origin, float ptime);
/* sskeletal_vert's pose selection (#450 S4): the current and blend-from pose
 * bases, both already multiplied by numbones, and the 0..1 blend from the
 * latter to the former.  One setter for all three, for the reason
 * R_SetAlphaMask is one: a skeletal draw that set the pair without the blend
 * would inherit the previous skeletal entity's. */
void	R_SetSkelPose (int base, int base2, float blend);
void	R_SetInstBase (int v);
void	R_SetPoseVertType (int v);
void	R_SetAliasDlight (float scale);	/* u_alias_dlight, salias_vert (#450) */

/* Both blocks -- see the header comment on why these two are duplicated. */
void	R_SetEyePos (const float *xyz);
void	R_SetFrameTime (float t);

/* FragParams */
void	R_SetFog (float density, const float *rgb);
/* ONE setter for the alpha-mask pair, and deliberately not two.  A loose
 * uniform is per-PROGRAM state, so a draw path that set only the threshold
 * inherited its own program's last force-opaque value -- which was usually the
 * value it wanted.  A block member is global, so the same code inherits
 * whatever the last *unrelated* batch left there.  That is the defect that got
 * the first attempt at this reverted (three world-path call sites set the
 * threshold alone).  Requiring both arguments makes writing half of the pair
 * impossible rather than merely discouraged. */
void	R_SetAlphaMask (float threshold, float force_opaque);
void	R_SetOverbright (float v);
void	R_SetLightmapBicubic (float v);
void	R_SetWorldCaustics (float intensity, float time);
void	R_SetAliasCausticsU (float intensity, float time);
/* TextEff caustics (#808): textured 1 makes both families sample the frame
 * R_TextEff_BindUnits puts on TEXEFF_CAUSTIC_TMU instead of the procedural
 * pattern, at uvscale texture repeats per world unit.  Frame-level. */
void	R_SetCausticsTexture (float textured, float uvscale);
void	R_SetSoftParams (float x, float y, float z);
void	R_SetSkyFog (float r, float g, float b, float a);
void	R_SetSkyWind (float u, float v);
/* The cubemap sky's wind as a direction offset, plus r_skybox_speed as a yaw. */
void	R_SetSkyCubeWind (const float *dir3, float yaw);
/* Planar water reflection (#30), around one liquid batch: scale 0 is off,
 * which is where every other draw must find it. */
void	R_SetWaterReflectU (float scale, float eyeheight, float offset, float phase);
void	R_SetWaterRefractU (float on, float offset, float columns);
void	R_SetWaterRippleU (float uv_scale, float inv_span, float wobble_scale, float hi_scale);
void	R_SetLightDebug (float fullbright, float lightmapdbg);

/* AliasFrag; R_SetAliasLightGrid writes AliasVert's copy of the view too */
void	R_SetAliasLightGrid (const float *view16, const float *grid4,
			     float zlogscale, float zlogbias);
void	R_SetAliasTurb (float amplitude, float time);
void	R_SetAliasSpans (float cell);
void	R_SetAliasMaterialU (float normal, float gloss, float glossexp, float orm);
void	R_SetAliasLightDirU (const float *dir3);
/* TextEff chrome (#809): 2 * the category strength, 0 for every draw that is
 * not a chrome model.  Written by R_TextEff_BindAliasChrome only. */
void	R_SetAliasChromeU (float strength2);
/* Cubemap chrome (#31): the entity's strength, 0 for every draw that is not
 * a cubemap chrome model, and the eye -> cube basis (EnvMap_Basis).  Written
 * by R_EnvMap_BindAlias only; the basis is left alone while off. */
void	R_SetAliasEnvmapU (float strength, const float *basis16);

/* AliasVert: sskeletal_vert's lighting (#450 S4).  shadevec3 is the model-
 * space shade vector, light4 the rgb light with tint and scale folded in plus
 * the entity alpha, fullbright 1 during the additive fullbright redraw.  One
 * call writes the whole set, so none of it can be inherited from the last
 * skeletal draw. */
void	R_SetSkelLight (const float *shadevec3, const float *light4, float fullbright);
/* AliasVert: sskeletal_vert's chrome uv inputs (#809), the eye in the
 * skinned model's space, the uv scale and drift, and whether the entity has
 * chrome at all (the stage skips the uv otherwise).  R_TextEff_BindAliasChrome. */
void	R_SetAliasChromeVert (const float *eye3, float scale, const float *drift2, qboolean on);

/* The world frame record (#450 W2).  These write no block and dirty nothing:
 * they fill the record R_SetWorldFrag copies into FragParams and WorldFrag on
 * every world draw.  See r_worldfrag_t for who calls which, and when. */
void	R_SetWorldFrame (float caustics_intensity, float caustics_time, float bicubic,
			 float fullbright, float lightmapdbg,
			 const float *material3, const float *softemu4);
void	R_SetWorldSpans (float cell);
void	R_SetWorldDlight (float scale, const float *view16, const float *grid4,
			  float zlogscale, float zlogbias, float onesided);
/* Lit water's bracket: true before its batches, false after.  true writes a
 * one-sided tolerance of 0 (light both sides) into the record, false puts the
 * frame's back. */
void	R_SetWorldLiquid (qboolean liquid);
/* R_LightStyles_FrameSetup: the lightstyle mode, and whether the deluxemap
 * atlas is bound at DELUXEMAP_TMU for the world programs to read (#1304 L3). */
void	R_SetWorldLMStyles (float on, float shift, float deluxe);
/* r_rtworld (#158), from R_LightCluster_BindForWorld: on, the baked
 * lightmap's scale under it, and the compiler's minlight in lightmap units. */
void	R_SetWorldRTWorld (float on, float lmscale, const float *minlight3);
/* r_offsetmapping (#1304 M1), from R_SetupWorldFrame: GL_OffsetMapParams. */
void	R_SetWorldOffsetMap (float mode, float scale);
void	R_BindWorldMaterial (qboolean orm, const float *activate3);
/* TextEff detail texture (#808): strength 0 is off.  R_SetWorldFrag writes it
 * into FragParams' texeff.zw, as 0 inside the R_SetWorldLiquid bracket. */
void	R_SetWorldDetail (float strength, float scale);
/* TextEff shine and overlay (#809) of the texture about to be drawn:
 * shiny4 x 2 * alpha (0 = off), y uv scale, z distance factor, w normalize;
 * rusty the overlay uv scale (0 = off).  Unlike the frame record this lands in
 * WorldFrag at once (and R_SetWorldFrag carries it from then on), because the
 * per-texture binds come after the batch's flush on most paths.  True when
 * WorldFrag changed, so the caller must flush before its draw. */
qboolean R_SetWorldShiny (const float *shiny4, float rusty);

/* Everything the world fragment stages read, for the draw about to be made:
 * the per-draw values given here, and the frame record's.  The only writer of
 * WorldFrag, and every world draw path calls it before its flush, as ONE call,
 * for the reason R_SetAlphaMask is one: a path that set some of these and not
 * the rest would draw with whatever the last alias, sprite or sky batch left. */
void	R_SetWorldFrag (float fog_density, const float *fog_rgb,
			float alpha_threshold, float force_opaque, float overbright,
			float turb_amplitude, float turb_time);

/* OitFrag: the output the OIT programs write this pass, 0 WBOIT, 1 MBOIT
 * moments, 2 MBOIT composite, and whether the moment targets the composite
 * reads are multisampled.  The block's only writer; see r_oitfrag_t. */
void	R_SetOITMode (int mode, qboolean ms);

/* Upload whichever blocks changed.  One push per dirty block, whole block,
 * immediately before the draw that reads it. */
void	R_FlushUniforms (void);

/* Force the next flush to re-upload every block and re-assert its binding.
 * For context loss and for anything that may have moved the indexed uniform
 * bindings out from under us. */
void	R_InvalidateUniforms (void);

#endif	/* GL_UNIFORMS_H */
