/* gl_shader.c -- GLSL shader manager
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#include "quakedef.h"
#include "sdl_inc.h"
#include "platform_loader.h"
#include "gl_matrix.h"
#include "gl_shader.h"
#include "gl_pipeline.h"
#include "gl_lightcluster.h"	/* froxel grid dimensions and binding points (uhexen2-26bm) */
#include "gl_uniforms.h"	/* the two shared std140 blocks (uhexen2-p4ln) */
#include "gl_shadow.h"		/* DlShadow and u_dlshadowmap, world and alias stages (#97) */
#include "gl_texteff.h"		/* u_caustictex / u_detailtex units, world and alias stages (#808) */
#include "gl_envmap.h"		/* u_envmap's unit and the fallback cube (#31) */
#include "gl_postprocess.h"	/* PP_LUT_DIM, the palette-LUT builder's LUT_DIM (#340 P1b) */
#ifdef USE_SDL_GPU
#include "rg_device.h"	/* R_GPU (), RG_ProgramCreate (#340 P1c) */
#endif

/* Generated from the .glsl files in engine/shaders by EmbedShaders.cmake.
 * Embedded rather than loaded at runtime: the engine has no shader search
 * path, so a missing file would be an unrecoverable black screen. */
#include "shaders_gen.h"

/* Paste an integer macro into a GLSL source string.  The froxel grid's
 * dimensions and binding points have to agree between the compute pass that
 * fills the grid and the fragment shaders that read it, and the only way to
 * guarantee that is for both to say LIGHT_TILES_X rather than 32.  The compute
 * side gets them as #defines in a generated header (gl_lightcluster.c); the
 * world shaders are fixed strings, so they get them spliced in here. */
#define GLSL_STR_(x)	#x
#define GLSL_STR(x)	GLSL_STR_(x)

extern float	r_fog_density;
extern float	r_fog_color[3];

/* Last build of each variant in this context, including lazy programs.
 * These names are diagnostic only; program ownership stays with the passes. */
static struct {
	GLuint program;
	qboolean attempted;
} shader_builds[RPROG_COUNT];

glprogram_t	gl_shader_world;
glprogram_t	gl_shader_world_opaque;	/* uhexen2-5c6r: early_fragment_tests, no discard */
glprogram_t	gl_shader_alias;
/* Affine-mapping twins, compiled from the same sources with NOPERSP defined.
 * Selected per draw by R_SoftEmuMdlWarp; unused and inert at r_softemu 0,
 * which is the default.  uhexen2-ktjv. */
glprogram_t	gl_shader_alias_np;
glprogram_t	gl_shader_skeletal_np;
glprogram_t	gl_shader_skeletal;
glprogram_t	gl_shader_skeletal_oit;
/* The TextEff twins (#809).  The world pair is never drawn with directly:
 * GL_SelectWorldTexEff copies the chosen pair into gl_shader_world /
 * gl_shader_world_opaque once per view, so the many world call sites stay as
 * they are; world_base keeps the plain pair for the way back. */
glprogram_t	gl_shader_alias_texeff;
glprogram_t	gl_shader_skeletal_texeff;
glprogram_t	gl_shader_alias_np_texeff;
glprogram_t	gl_shader_skeletal_np_texeff;
glprogram_t	gl_shader_alias_texeff_oit;
glprogram_t	gl_shader_alias_np_texeff_oit;
glprogram_t	gl_shader_skeletal_texeff_oit;
glprogram_t	gl_shader_skeletal_np_texeff_oit;
static glprogram_t	gl_shader_world_texeff, gl_shader_world_opaque_texeff;
static glprogram_t	gl_shader_world_base, gl_shader_world_opaque_base;
static qboolean	world_texeff_selected;
glprogram_t	gl_shader_2d;
glprogram_t	gl_shader_particle;
glprogram_t	gl_shader_flat;
glprogram_t	gl_shader_sky_layers;	/* two scrolling cloud layers (uhexen2-a5nn.4) */
glprogram_t	gl_shader_sky_boxside;	/* one sky texture, UVs from the vertex */
glprogram_t	gl_shader_sky_cubemap;	/* skybox as a cubemap, sampled by direction (uhexen2-ctk9) */
glprogram_t	gl_shader_corona;	/* r_coronas flares (#1304 L6) */

/* null fullbright texture: 1x1 black RGBA bound at unit 2 for world
 * surfaces whose diffuse texture has no fullbright pixels.  Lets
 * sworld_frag unconditionally sample u_texture2 and add the result
 * (zero contribution) instead of branching per-fragment.  uhexen2-sjvf. */
GLuint		gl_null_fb_texture;
GLuint		gl_flat_normal_texture;	/* uhexen2-mfql */
GLuint		gl_null_gloss_texture;	/* uhexen2-mfql */

/* Solid white 1x1 RGBA.  The shaders that back the immediate-mode batches
 * all sample a texture unconditionally and multiply it into the vertex
 * colour, so a caller that wants a flat untextured draw has to hand them
 * something that multiplies by one.  Binding this is that "no texture". */
GLuint		gl_solid_white_texture;

/* OIT variants of translucent shaders */
glprogram_t	gl_shader_world_oit;
glprogram_t	gl_shader_world_water, gl_shader_world_water_oit;
glprogram_t	gl_shader_alias_water, gl_shader_alias_water_oit;
glprogram_t	gl_shader_alias_oit;
glprogram_t	gl_shader_alias_np_oit;
glprogram_t	gl_shader_skeletal_np_oit;
glprogram_t	gl_shader_particle_oit;
gl_particle_gpu_prog_t	gl_shader_particle_gpu;

/* Forward declarations */
static void GL_InitProgramUniforms (glprogram_t *p);

/* Program creation is R_Program_Create (gl_progid.h), further down beside the
 * program table it reads: it needs the header macros defined below. */

/* The OIT program builder below is desktop-only: OIT cannot run on the ES
 * tier at all (no glBlendFunci in WebGL2), so nothing there would call it.
 * See GL_Shaders_Init and uhexen2-ha7n. */
#ifndef USE_GLES
/*
===============
GL_InitOITProgramSplit

The OIT twin of a program: the same two stages, the fragment one compiled with
"#define OIT 1" after its header chunk (GLSL_OIT_TWIN, in the twin's
rprog_defs row).  That swaps the stage's colour output for
engine/shaders/oit.inc -- the accum/revealage outputs, the moment maths and
the main() that wraps the stage's own -- so the twin is a variant of the file,
not a splice of it.  (It was a splice, of gl_shader.c's oit_preamble, until
#450 W3.)  Fails the program rather than build one that cannot be told which
OIT output to write: a twin without OitFrag would write WBOIT output into the
moment pass.
===============
*/
static void GL_InitOITProgramSplit (glprogram_t *p, rprog_id_t id)
{
	const char	*name = R_Program_Name (id);

	if (p->program)
	{
		GL_InitProgramUniforms (p);
		if (p->ub_ofrag < 0)
		{
			Con_Printf ("ERROR: Shader %s has no OitFrag block.\n", name);
			R_DeleteProgram (p->program);
			p->program = 0;
			shader_builds[id].program = 0;
		}
	}
	if (p->program)
	{
		/* bind texture unit defaults (mirrors GL_InitProgramSplit) */
		R_UseProgram (p->program);
		R_ProgramSamplerUnit (p->program, p->u_texture0, "u_texture0", 0);
		R_ProgramSamplerUnit (p->program, p->u_texture1, "u_texture1", 1);
		R_ProgramSamplerUnit (p->program, p->u_texture2, "u_texture2", 2);
		R_ProgramSamplerUnit (p->program, p->u_texture3, "u_texture3", 3);	/* uhexen2-mfql */
		R_ProgramSamplerUnit (p->program, p->u_texture4, "u_texture4", 4);
		R_ProgramSamplerUnit (p->program, p->u_lightgrid, "u_lightgrid", LIGHT_GRID_TMU);	/* uhexen2-26bm */
		R_ProgramSamplerUnit (p->program, p->u_lmlayer1, "u_lmlayer1", LMSTYLE_TMU);	/* #439 */
		R_ProgramSamplerUnit (p->program, p->u_lmlayer2, "u_lmlayer2", LMSTYLE_TMU + 1);
		R_ProgramSamplerUnit (p->program, p->u_lmlayer3, "u_lmlayer3", LMSTYLE_TMU + 2);
		R_ProgramSamplerUnit (p->program, p->u_soft_depth, "u_soft_depth", 1);	/* uhexen2-mf9u */
		/* MBOIT moment targets (#87): their own units, the 2D and the
		 * multisample pair apart, so the two sampler types never share a
		 * unit -- that is an error at draw time even when one is unused */
		R_ProgramSamplerUnit (p->program, p->u_mboit_b0, "u_mboit_b0", MBOIT_TMU_B0);
		R_ProgramSamplerUnit (p->program, p->u_mboit_mom, "u_mboit_mom", MBOIT_TMU_MOM);
		R_ProgramSamplerUnit (p->program, p->u_mboit_b0_ms, "u_mboit_b0_ms", MBOIT_TMU_B0_MS);
		R_ProgramSamplerUnit (p->program, p->u_mboit_mom_ms, "u_mboit_mom_ms", MBOIT_TMU_MOM_MS);
		R_Shadow_InitProgram (p->program);	/* #97 */
		R_TextEff_InitProgram (p->program);	/* #808 */
		R_EnvMap_InitProgram (p->program);	/* #31 */
		R_UseProgram (0);
	}
	else
	{
		Con_SafePrintf ("ERROR: Failed to load shader %s.\n", name);
	}
}
#endif	/* !USE_GLES */

/* ------------------------------------------------------------------ */
/* Helper to look up all common uniforms                               */
/* ------------------------------------------------------------------ */

static void GL_InitProgramUniforms (glprogram_t *p)
{
	p->u_texture0        = R_ProgramSamplerLoc (p->program, "u_texture0");
	p->u_texture1        = R_ProgramSamplerLoc (p->program, "u_texture1");
	p->u_texture2        = R_ProgramSamplerLoc (p->program, "u_texture2");
	p->u_texture3        = R_ProgramSamplerLoc (p->program, "u_texture3");
	p->u_texture4        = R_ProgramSamplerLoc (p->program, "u_texture4");
	p->u_lmlayer1        = R_ProgramSamplerLoc (p->program, "u_lmlayer1");
	p->u_lmlayer2        = R_ProgramSamplerLoc (p->program, "u_lmlayer2");
	p->u_lmlayer3        = R_ProgramSamplerLoc (p->program, "u_lmlayer3");
	p->u_deluxemap       = R_ProgramSamplerLoc (p->program, "u_deluxemap");	/* #1304 L3 */
	p->u_mboit_b0        = R_ProgramSamplerLoc (p->program, "u_mboit_b0");	/* #87 */
	p->u_mboit_mom       = R_ProgramSamplerLoc (p->program, "u_mboit_mom");
	p->u_mboit_b0_ms     = R_ProgramSamplerLoc (p->program, "u_mboit_b0_ms");
	p->u_mboit_mom_ms    = R_ProgramSamplerLoc (p->program, "u_mboit_mom_ms");
	/* Clustered dynamic lighting (uhexen2-26bm); -1 on every non-world
	 * program and on the whole ES tier. */
	p->u_lightgrid       = R_ProgramSamplerLoc (p->program, "u_lightgrid");
	p->u_soft_depth       = R_ProgramSamplerLoc (p->program, "u_soft_depth");

	/* The two shared uniform blocks, for the shaders that have moved to
	 * engine/shaders/.  Looked up on every program the same way the
	 * samplers above are, and -1 on the ones that declare no such block.
	 * These two indices are what GL_ImmEnd keys its block path on. */
	R_BindProgramBlocks(p->program, &p->ub_vert, &p->ub_frag);
	/* And the alias family's own (#450): >= 0 on exactly the programs that
	 * link salias_frag, which is what GL_ImmEnd and R_SetSpanCell key their
	 * AliasFrag writes on. */
	p->ub_afrag = R_BindAliasFragBlock(p->program);
	/* AliasVert: present on the skeletal programs, whose vertex stage
	 * reads its lighting from it (#450 S4).  Only the binding matters -- no
	 * draw keys on the index, so it is not kept.  The instanced pair are
	 * linked by GL_InitAliasInstProgram and bind it there. */
	R_BindAliasVertBlock(p->program);
	/* WorldFrag: >= 0 on exactly the three world programs (#450 W2), which is
	 * what GL_ImmPushBlocks and R_SetSpanCell key their world writes on. */
	p->ub_wfrag = R_BindWorldFragBlock(p->program);
	/* OitFrag: >= 0 on exactly the OIT twins (#450 W3), which
	 * GL_InitOITProgramSplit requires of each. */
	p->ub_ofrag = R_BindOITFragBlock(p->program);
}

/* ------------------------------------------------------------------ */
/* Shader sources                                                      */
/* ------------------------------------------------------------------ */

/* GLSL version header: desktop GL 4.3 vs WebGL2 (ES 3.0).  The text is
 * engine/shaders/glonly/tier_core.glsl / tier_es.glsl, which shaders_gen.h
 * embeds as string-literal macros so the headers below can still paste
 * further #defines onto them. */
#ifdef USE_GLES
#define GLSL_VERT_HEADER	TIER_ES
#define GLSL_FRAG_HEADER	TIER_ES
#else
#define GLSL_VERT_HEADER	TIER_CORE
#define GLSL_FRAG_HEADER	TIER_CORE
#endif
/* The tier switches the world fragment stages used to splice in -- no
 * early_fragment_tests below ES 3.10, the bitfieldReverse fallback ES 3.00
 * needs -- are #ifdef GL_ES in those files now (#450 W2): early-Z in
 * sworld_opaque_frag.glsl, with the note on why the cutout twin must never
 * have it (uhexen2-238u); the fallback in softemu_noise.inc. */

/* --- shader_2d: orthographic HUD/text rendering ---
 * Lives in engine/shaders/s2d_vert.glsl and s2d_frag.glsl, and reaches us as
 * s2d_vert[] / s2d_frag[] via shaders_gen.h.  Their #version headers are
 * supplied separately, as a second glShaderSource chunk, so the files stay
 * tier-agnostic; the RPROG_2D row of rprog_defs below is what pairs them up.
 * u_mvp and u_alpha_threshold sit inside uniform blocks there rather than
 * being loose uniforms, which is the one thing Vulkan GLSL will not have. */

/* --- shader_flat: untextured, vertex-colored (dlights, blendpoly) ---
 * Lives in engine/shaders/sflat_vert.glsl and sflat_frag.glsl, and reaches us
 * as sflat_vert[] / sflat_frag[] via shaders_gen.h.  Same arrangement as s2d
 * above: u_mvp is a member of the shared VertParams block rather than a loose
 * uniform, so gl_shader_flat.u_mvp is now -1 -- and the two paths that used to
 * upload it by hand (the sky stencil pass in gl_rsurf.c and r_showtris in
 * gl_rmain.c) go through R_SetMVP + R_FlushUniforms instead. */

/* --- shader_world: textured + lightmap multitexture, with fog ---
 * All three stages are files: engine/shaders/sworld_vert.glsl (#450, world
 * slice W1), sworld_frag.glsl and sworld_opaque_frag.glsl (slice W2), reaching
 * us as sworld_vert[] / sworld_frag[] / sworld_opaque_frag[] via
 * shaders_gen.h.  Their header comments carry the notes that were here.  The
 * vertex stage reads VertParams; the fragment stages read FragParams and
 * WorldFrag, so every world draw path writes the whole fragment set with
 * R_SetWorldFrag and flushes before it draws -- see r_worldfrag_t in
 * gl_uniforms.h.  The helpers the fragment literals used to splice are .inc
 * files beside them: bicubic_lm, caustics, turb_uv, span_uv, softemu_noise,
 * material, lightgrid, world_dlight and lmstyles. */

/* The froxel-grid sizes for the file-backed fragment stages that read the
 * light cluster (alias and world), as #defines in their header chunk, because
 * the files cannot see these C constants and MAX_LIGHTSTYLES differs per
 * game.  lightgrid.inc's #ifndef defaults are only for the offline SPIR-V
 * compile.  Desktop only: clustered lighting and GPU lightstyles need an SSBO
 * and a compute pass, and the ES/WebGL2 tier has neither.  #450. */
#ifndef USE_GLES
#define GLSL_LIGHTGRID_CONSTS \
	"#define LIGHT_TILES_X " GLSL_STR(LIGHT_TILES_X) "\n" \
	"#define LIGHT_TILES_Y " GLSL_STR(LIGHT_TILES_Y) "\n" \
	"#define LIGHT_TILES_Z " GLSL_STR(LIGHT_TILES_Z) "\n" \
	"#define MAX_LIGHTSTYLES " GLSL_STR(MAX_LIGHTSTYLES) "\n" \
	"#define LIGHT_SSBO_BINDING " GLSL_STR(LIGHT_SSBO_BINDING) "\n"

#else	/* ES/WebGL2: no SSBO, no findLSB, no compute pass to fill the grid */
#define GLSL_LIGHTGRID_CONSTS	""	/* lightgrid.inc is #ifndef GL_ES */
#endif

/* The header chunk every alias-family program compiles salias_frag.glsl with:
 * the tier's version line, plus the froxel-grid sizes on desktop.  The
 * affine (NOPERSP) twins, all desktop-only, append "#define NOPERSP 1\n". */
#define GLSL_ALIAS_FRAG_HEADER	GLSL_FRAG_HEADER GLSL_LIGHTGRID_CONSTS

/* The same pair for the three world programs' fragment stages (#450 W2),
 * which include lightgrid.inc and lmstyles.inc on desktop. */
#define GLSL_WORLD_FRAG_HEADER	GLSL_FRAG_HEADER GLSL_LIGHTGRID_CONSTS

/* --- shader_alias: vertex-colored, textured, fog (models) ---
 * Both stages are files now: engine/shaders/salias_vert.glsl (#450, alias
 * slice S1) and engine/shaders/salias_frag.glsl (slice S2), reaching us as
 * salias_vert[] / salias_frag[] via shaders_gen.h.  Their header comments
 * carry the notes that were here.  salias_frag is also the fragment stage of
 * the skeletal and instanced programs below, whose vertex stages are files
 * too (slices S4 and S3); it reads its non-opaque uniforms from FragParams and AliasFrag,
 * so every path drawing with one of these programs writes the members it needs
 * first -- see r_aliasfrag_t in gl_uniforms.h. */

/* --- shader_skeletal: skeletal animation with bone-weighted deformation ---
 * Lives in engine/shaders/sskeletal_vert.glsl since #450 alias slice S4,
 * paired with salias_frag.glsl, and reaches us as sskeletal_vert[] via
 * shaders_gen.h.  Its storage buffer, blocks and varyings are listed in that
 * file's header comment.  Desktop only: the bone matrices arrive in a std430
 * shader storage block, which is GLSL ES 3.10 and absent from WebGL2
 * entirely.  See GL_Shaders_Init and uhexen2-dfay.  Its header chunk is the
 * tier's version line; the affine twins append "#define NOPERSP 1\n", as for
 * the other alias programs. */

/* --- shader_particle: textured triangles with per-vertex color ---
 * Lives in engine/shaders/spart_vert.glsl and spart_frag.glsl, and reaches us
 * as spart_vert[] / spart_frag[] via shaders_gen.h.  Same arrangement as s2d
 * above: u_mvp / u_modelview are members of the shared VertParams block and
 * u_fog_density / u_fog_color are members of FragParams, rather than loose
 * uniforms, so gl_shader_particle.u_mvp and .u_fog_* are now -1 -- and the
 * per-frame uploads go through R_Set* + R_FlushUniforms in GL_ImmPushBlocks
 * instead. */

/* --- shader_particle_gpu: SSBO-driven billboard particles ---
 * Lives in engine/shaders/spart_gpu_vert.glsl, paired with spart_frag.glsl.
 * Desktop-only: shader storage blocks are GLSL ES 3.10, not 3.00.  The
 * u_pup / u_pright / u_vpn / u_origin / u_ctime uniforms are VertParams
 * members now (R_SetParticleBasis); the u_fog_* declarations the old inline
 * body carried are dropped -- they were never read by this stage. */

/* --- shader_alias_instanced: GL 4.3 SSBO-based instanced alias models ---
 * Lives in engine/shaders/salias_inst_vert.glsl since #450 alias slice S3,
 * paired with salias_frag.glsl, and reaches us as salias_inst_vert[] via
 * shaders_gen.h.  Its storage buffers, blocks and varyings are listed in
 * that file's header comment.  Desktop-only: shader storage blocks are GLSL
 * ES 3.10, not 3.00.
 *
 * Its header chunk is the tier's version line plus the four ShadedotRow
 * constants from gl_shader.h, which the file cannot see; its #ifndef copies
 * of them are only for the offline SPIR-V compile.  The affine twin appends
 * "#define NOPERSP 1\n", as for the other alias programs. */
#ifndef USE_GLES
#define GLSL_ALIAS_INST_VERT_HEADER \
	GLSL_VERT_HEADER \
	"#define ALIAS_INST_SHADEDOT_ROW_MASK " GLSL_STR(ALIAS_INST_SHADEDOT_ROW_MASK) "\n" \
	"#define ALIAS_INST_DLIGHT_BIT " GLSL_STR(ALIAS_INST_DLIGHT_BIT) "\n" \
	"#define ALIAS_INST_FULLBRIGHT_BIT " GLSL_STR(ALIAS_INST_FULLBRIGHT_BIT) "\n" \
	"#define ALIAS_INST_YAW_SHIFT " GLSL_STR(ALIAS_INST_YAW_SHIFT) "\n"
#endif /* !USE_GLES */

/* --- shader_sky: two-layer scrolling sky (solid + alpha) --- */
/* THE SKY PROGRAMS (uhexen2-a5nn.4).
 *
 * One program used to serve every sky mode, branching on u_alpha_threshold:
 * over 0.5 meant "one texture, UVs from the vertex", under it meant "two
 * scrolling layers, UVs from the view direction".  Ironwail compiles four
 * specialised programs instead (Quake/glquake.h:541-544) and we now compile
 * two of them, which is every mode we actually have.
 *
 * THE BRANCH WAS NOT FREE, AND NOT ONLY BECAUSE OF THE BRANCH.
 * u_alpha_threshold is engine-global alpha-test state shared with every other
 * program, so borrowing it as a mode switch meant three call sites had to
 * save it, set it and restore it around their draws.  Each is a documented
 * bug: uhexen2-khsa (leaving it hot at 1.0 turned the next entity's discard
 * into `if (color.a < 1.0)`, which on NVIDIA killed about half the fragments
 * of a fully opaque skin -- the screen-door), uhexen2-sp7v (the skybox path
 * had no save/restore at all) and uhexen2-nudx (a brush entity with a sky
 * face discarding its own translucent faces).  Two programs delete the borrow
 * rather than documenting it a fourth time.
 *
 * WHAT IS DELIBERATELY NOT PORTED.  Upstream carries a [dither] axis on three
 * of its four sky programs; our softemu screen dither lives in the
 * post-process pass instead (see R_SoftEmuParams, uhexen2-a5nn.3), so there is
 * no axis here to compile.  skystencil has no counterpart either -- our sky
 * surfaces reach the depth buffer through the ordinary world chain.
 * skycubemap, including its [anim] variant, is the one real gap and is not
 * here: we have no cubemap sky path at all to hang it on.
 */

/* The two #define lines that make a variant of a stage, each spelled once:
 * the affine (NOPERSP) twins of the alias family, and the OIT twins'
 * fragment stage (see GL_InitOITProgramSplit). */
#define GLSL_NOPERSP	"#define NOPERSP 1\n"
#define GLSL_WATER	"#define WATER_REFLECTION 1\n"
#define GLSL_OIT_TWIN	"#define OIT 1\n"
/* The jsHexen2 TextEff twins (#809): the shine and overlay on the world
 * stages, the chrome on the alias ones.  Every #809 statement, varying and
 * sampler sits under #ifdef TEXEFF, so the programs without it are the stages
 * as they were before #809 (tools/test_texteff_chrome.py pins that), and
 * the GPU runs them whenever the effects are off. */
#define GLSL_TEXEFF	"#define TEXEFF 1\n"

/* GLSL version headers for the post-process programs (gl_postprocess.c).
 * Every shader there used to be hardcoded to "#version 430 core", so the
 * entire post-process chain -- gamma/contrast, FXAA, bloom, motion blur,
 * softemu palettization and the OIT resolve -- failed to compile on the ES
 * tier and silently disabled itself.  That went unnoticed because only the
 * browser could reach the tier and nobody was reading its shader log; a
 * desktop -DUSE_GLES=ON build (uhexen2-0py6) makes it a visible crash
 * instead.  uhexen2-7wdv.
 *
 * GLSL ES 3.00 declares no default float precision in the fragment language,
 * so it must be stated.  int is declared mediump there, which is as little as
 * 16 bits -- not enough for bayer16's 32-bit shifts -- hence highp int.
 * sampler3D likewise has no default (only sampler2D and samplerCube do), and
 * softemu's palette LUT is a sampler3D, so it wants a stated precision too.
 * Those lines are engine/shaders/glonly/tier_es_pp.glsl (TIER_ES_PP in
 * shaders_gen.h); the desktop header is tier_core.glsl, as above.  (They
 * lived in gl_postprocess.c until the program table, #340 P1b.) */
#ifdef USE_GLES
#define PP_VERT_HEADER	TIER_ES_PP
#define PP_FRAG_HEADER	TIER_ES_PP
/* bitfieldReverse (GLSL 4.00 / ES 3.10) used to be spliced in here for the
 * ES tier as PP_BITFIELD_REVERSE.  Since #450 the polyfill lives in
 * engine/shaders/spp_frag.glsl under #ifdef GL_ES, which the ES compiler
 * predefines, so the tier choice no longer needs C. */
#else
#define PP_VERT_HEADER	TIER_CORE
#define PP_FRAG_HEADER	TIER_CORE
#endif

#ifndef USE_GLES
/* The light-cluster compute pass's constants (gl_lightcluster.c): the grid it
 * fills has to be the grid GLSL_LIGHTGRID_CONSTS describes to its readers, so
 * both are pasted from the same C macros.  MAX_LIGHTS is the client's
 * MAX_DLIGHTS. */
#define GLSL_LIGHTCLUSTER_HEADER \
	TIER_CORE \
	"#define LIGHT_TILES_X " GLSL_STR(LIGHT_TILES_X) "\n" \
	"#define LIGHT_TILES_Y " GLSL_STR(LIGHT_TILES_Y) "\n" \
	"#define LIGHT_TILES_Z " GLSL_STR(LIGHT_TILES_Z) "\n" \
	"#define MAX_LIGHTS " GLSL_STR(MAX_DLIGHTS) "\n" \
	"#define MAX_LIGHTSTYLES " GLSL_STR(MAX_LIGHTSTYLES) "\n" \
	"#define LIGHT_SSBO_BINDING " GLSL_STR(LIGHT_SSBO_BINDING) "\n"

/* The softemu palette-LUT builder's (gl_postprocess.c): MODE is the
 * softemu_metric_t the variant searches with, LUT_DIM the grid it fills. */
#define GLSL_SOFTEMU_LUT_DIM	"#define LUT_DIM " GLSL_STR(PP_LUT_DIM) "\n"
#endif /* !USE_GLES */

/* ------------------------------------------------------------------ */
/* The program table (#340 P1b)                                        */
/* ------------------------------------------------------------------ */

/* One stage: the two glShaderSource chunks GL compiles -- the tier header and
 * the engine/shaders body -- and the name of EmbedShaders.cmake's offline copy
 * of exactly that pair, <build>/engine/generated/spirv/<blob>.vk.spv.  The
 * header is kept a separate chunk rather than spliced because the files in
 * engine/shaders deliberately have no #version: one file has to serve the
 * desktop tier, the ES tier and the offline SPIR-V compile, and those want
 * three different ones.  tools/test_program_routing.py checks each blob is
 * the copy EmbedShaders writes for the header's #define set. */
typedef struct {
	const char	*header;
	const char	*body;
	const char	*blob;
} rprog_stage_t;

/* How GL links a program: which of the fixed attribute locations it binds
 * (gl_shader.h ATTR_*), each the way the program's builder did before ids. */
enum {
	RPROG_LINK_ATTRIBS,	/* all four: the draw programs, SSAO composite, shadow maps */
	RPROG_LINK_TEXCOORD,	/* a_texcoord only: the instanced alias pair */
	RPROG_LINK_PLAIN,	/* none: the post-process programs */
	RPROG_LINK_COMPUTE	/* one compute stage, in stage[RPROG_STAGE_COMPUTE] */
};

typedef struct {
	const char	*name;		/* the id, lower case, without RPROG_ */
	int		link;		/* RPROG_LINK_* */
	rprog_stage_t	stage[RPROG_MAX_STAGES];
} rprog_def_t;

/* Rows a tier does not build are left out, so they read as zero (name NULL).
 * The ES tier builds the 17 the WebGL smoke test compiles
 * (scripts/webgl-engine-shader-smoke.mjs); everything under #ifndef USE_GLES
 * needs SSBOs, compute, noperspective or glBlendFunci, which it lacks. */
static const rprog_def_t rprog_defs[RPROG_COUNT] = {
	/* gl_shader.c: GL_Shaders_Init */
	[RPROG_2D] = { "2d", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER, s2d_vert, "s2d.vert" },
		{ GLSL_FRAG_HEADER, s2d_frag, "s2d.frag" } } },
	[RPROG_FLAT] = { "flat", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER, sflat_vert, "sflat.vert" },
		{ GLSL_FRAG_HEADER, sflat_frag, "sflat.frag" } } },
	[RPROG_WORLD] = { "world", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER, sworld_vert, "sworld.vert" },
		{ GLSL_WORLD_FRAG_HEADER, sworld_frag, "sworld.frag" } } },
	[RPROG_WORLD_OPAQUE] = { "world_opaque", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER, sworld_vert, "sworld.vert" },
		{ GLSL_WORLD_FRAG_HEADER, sworld_opaque_frag, "sworld_opaque.frag" } } },
	[RPROG_WORLD_WATER] = { "world_water", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER, sworld_vert, "sworld.vert" },
		{ GLSL_WORLD_FRAG_HEADER GLSL_WATER, sworld_frag, "sworld_water.frag" } } },
	[RPROG_ALIAS_WATER] = { "alias_water", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER, salias_vert, "salias.vert" },
		{ GLSL_ALIAS_FRAG_HEADER GLSL_WATER, salias_frag, "salias_water.frag" } } },
	[RPROG_ALIAS] = { "alias", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER, salias_vert, "salias.vert" },
		{ GLSL_ALIAS_FRAG_HEADER, salias_frag, "salias.frag" } } },
	/* The TextEff programs supported on both tiers (#809). */
	[RPROG_WORLD_TEXEFF] = { "world_texeff", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER GLSL_TEXEFF, sworld_vert, "sworld_texeff.vert" },
		{ GLSL_WORLD_FRAG_HEADER GLSL_TEXEFF, sworld_frag, "sworld_texeff.frag" } } },
	[RPROG_WORLD_OPAQUE_TEXEFF] = { "world_opaque_texeff", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER GLSL_TEXEFF, sworld_vert, "sworld_texeff.vert" },
		{ GLSL_WORLD_FRAG_HEADER GLSL_TEXEFF, sworld_opaque_frag, "sworld_opaque_texeff.frag" } } },
	[RPROG_ALIAS_TEXEFF] = { "alias_texeff", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER GLSL_TEXEFF, salias_vert, "salias_texeff.vert" },
		{ GLSL_ALIAS_FRAG_HEADER GLSL_TEXEFF, salias_frag, "salias_texeff.frag" } } },
	[RPROG_PARTICLE] = { "particle", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER, spart_vert, "spart.vert" },
		{ GLSL_FRAG_HEADER, spart_frag, "spart.frag" } } },
	[RPROG_SKY_LAYERS] = { "sky_layers", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER, ssky_layers_vert, "ssky_layers.vert" },
		{ GLSL_FRAG_HEADER, ssky_layers_frag, "ssky_layers.frag" } } },
	[RPROG_SKY_BOXSIDE] = { "sky_boxside", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER, ssky_side_vert, "ssky_side.vert" },
		{ GLSL_FRAG_HEADER, ssky_side_frag, "ssky_side.frag" } } },
	[RPROG_SKY_CUBEMAP] = { "sky_cubemap", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER, ssky_cube_vert, "ssky_cube.vert" },
		{ GLSL_FRAG_HEADER, ssky_cube_frag, "ssky_cube.frag" } } },
	/* gl_coronas.c's flares (#1304 L6) */
	[RPROG_CORONA] = { "corona", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER, scorona_vert, "scorona.vert" },
		{ GLSL_FRAG_HEADER, scorona_frag, "scorona.frag" } } },
	/* gl_postprocess.c: PP_InitShader, OIT_InitShader */
	[RPROG_POSTPROCESS] = { "postprocess", RPROG_LINK_PLAIN, {
		{ PP_VERT_HEADER, spp_vert, "spp.vert" },
		{ PP_FRAG_HEADER, spp_frag, "spp.frag" } } },
	[RPROG_BLOOM_BRIGHT] = { "bloom_bright", RPROG_LINK_PLAIN, {
		{ PP_VERT_HEADER, sbloom_vert, "sbloom.vert" },
		{ PP_FRAG_HEADER, sbloom_bright_frag, "sbloom_bright.frag" } } },
	[RPROG_BLOOM_DOWN] = { "bloom_down", RPROG_LINK_PLAIN, {
		{ PP_VERT_HEADER, sbloom_vert, "sbloom.vert" },
		{ PP_FRAG_HEADER, sbloom_down_frag, "sbloom_down.frag" } } },
	[RPROG_BLOOM_UP] = { "bloom_up", RPROG_LINK_PLAIN, {
		{ PP_VERT_HEADER, sbloom_vert, "sbloom.vert" },
		{ PP_FRAG_HEADER, sbloom_up_frag, "sbloom_up.frag" } } },
	[RPROG_EXPOSURE] = { "exposure", RPROG_LINK_PLAIN, {
		{ PP_VERT_HEADER, sbloom_vert, "sbloom.vert" },
		{ PP_FRAG_HEADER, sexposure_frag, "sexposure.frag" } } },
	[RPROG_SSR] = { "ssr", RPROG_LINK_PLAIN, {
		{ PP_VERT_HEADER, sbloom_vert, "sbloom.vert" },
		{ PP_FRAG_HEADER, sssr_frag, "sssr.frag" } } },
	[RPROG_SUNSHAFT] = { "sunshaft", RPROG_LINK_PLAIN, {
		{ PP_VERT_HEADER, sbloom_vert, "sbloom.vert" },
		{ PP_FRAG_HEADER, ssunshaft_frag, "ssunshaft.frag" } } },
	[RPROG_PROJECTION] = { "projection", RPROG_LINK_PLAIN, {
		{ PP_VERT_HEADER, sbloom_vert, "sbloom.vert" },
		{ PP_FRAG_HEADER, sprojection_frag, "sprojection.frag" } } },
	[RPROG_OIT_RESOLVE] = { "oit_resolve", RPROG_LINK_PLAIN, {
		{ PP_VERT_HEADER, soit_resolve_vert, "soit_resolve.vert" },
		{ PP_FRAG_HEADER, soit_resolve_frag, "soit_resolve.frag" } } },
#ifndef USE_GLES
	/* gl_shader.c, desktop only: the affine and OIT twins, skeletal, the GPU
	 * particles and the instanced alias pair */
	[RPROG_ALIAS_NP] = { "alias_np", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER GLSL_NOPERSP, salias_vert, "salias_np.vert" },
		{ GLSL_ALIAS_FRAG_HEADER GLSL_NOPERSP, salias_frag, "salias_np.frag" } } },
	[RPROG_SKELETAL] = { "skeletal", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER, sskeletal_vert, "sskeletal.vert" },
		{ GLSL_ALIAS_FRAG_HEADER, salias_frag, "salias.frag" } } },
	[RPROG_SKELETAL_NP] = { "skeletal_np", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER GLSL_NOPERSP, sskeletal_vert, "sskeletal_np.vert" },
		{ GLSL_ALIAS_FRAG_HEADER GLSL_NOPERSP, salias_frag, "salias_np.frag" } } },
	[RPROG_SKELETAL_TEXEFF] = { "skeletal_texeff", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER GLSL_TEXEFF, sskeletal_vert, "sskeletal_texeff.vert" },
		{ GLSL_ALIAS_FRAG_HEADER GLSL_TEXEFF, salias_frag, "salias_texeff.frag" } } },
	[RPROG_ALIAS_NP_TEXEFF] = { "alias_np_texeff", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER GLSL_NOPERSP GLSL_TEXEFF, salias_vert, "salias_np_texeff.vert" },
		{ GLSL_ALIAS_FRAG_HEADER GLSL_NOPERSP GLSL_TEXEFF, salias_frag, "salias_np_texeff.frag" } } },
	[RPROG_SKELETAL_NP_TEXEFF] = { "skeletal_np_texeff", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER GLSL_NOPERSP GLSL_TEXEFF, sskeletal_vert, "sskeletal_np_texeff.vert" },
		{ GLSL_ALIAS_FRAG_HEADER GLSL_NOPERSP GLSL_TEXEFF, salias_frag, "salias_np_texeff.frag" } } },
	[RPROG_WORLD_WATER_OIT] = { "world_water_oit", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER, sworld_vert, "sworld.vert" },
		{ GLSL_WORLD_FRAG_HEADER GLSL_WATER GLSL_OIT_TWIN, sworld_frag, "sworld_water_oit.frag" } } },
	[RPROG_ALIAS_WATER_OIT] = { "alias_water_oit", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER, salias_vert, "salias.vert" },
		{ GLSL_ALIAS_FRAG_HEADER GLSL_WATER GLSL_OIT_TWIN, salias_frag, "salias_water_oit.frag" } } },
	[RPROG_WORLD_OIT] = { "world_oit", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER, sworld_vert, "sworld.vert" },
		{ GLSL_WORLD_FRAG_HEADER GLSL_OIT_TWIN, sworld_frag, "sworld_oit.frag" } } },
	[RPROG_ALIAS_OIT] = { "alias_oit", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER, salias_vert, "salias.vert" },
		{ GLSL_ALIAS_FRAG_HEADER GLSL_OIT_TWIN, salias_frag, "salias_oit.frag" } } },
	[RPROG_ALIAS_NP_OIT] = { "alias_np_oit", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER GLSL_NOPERSP, salias_vert, "salias_np.vert" },
		{ GLSL_ALIAS_FRAG_HEADER GLSL_NOPERSP GLSL_OIT_TWIN, salias_frag, "salias_np_oit.frag" } } },
	[RPROG_SKELETAL_OIT] = { "skeletal_oit", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER, sskeletal_vert, "sskeletal.vert" },
		{ GLSL_ALIAS_FRAG_HEADER GLSL_OIT_TWIN, salias_frag, "salias_oit.frag" } } },
	[RPROG_SKELETAL_NP_OIT] = { "skeletal_np_oit", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER GLSL_NOPERSP, sskeletal_vert, "sskeletal_np.vert" },
		{ GLSL_ALIAS_FRAG_HEADER GLSL_NOPERSP GLSL_OIT_TWIN, salias_frag, "salias_np_oit.frag" } } },
	[RPROG_ALIAS_TEXEFF_OIT] = { "alias_texeff_oit", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER GLSL_TEXEFF, salias_vert, "salias_texeff.vert" },
		{ GLSL_ALIAS_FRAG_HEADER GLSL_TEXEFF GLSL_OIT_TWIN, salias_frag, "salias_texeff_oit.frag" } } },
	[RPROG_ALIAS_NP_TEXEFF_OIT] = { "alias_np_texeff_oit", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER GLSL_NOPERSP GLSL_TEXEFF, salias_vert, "salias_np_texeff.vert" },
		{ GLSL_ALIAS_FRAG_HEADER GLSL_NOPERSP GLSL_TEXEFF GLSL_OIT_TWIN, salias_frag, "salias_np_texeff_oit.frag" } } },
	[RPROG_SKELETAL_TEXEFF_OIT] = { "skeletal_texeff_oit", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER GLSL_TEXEFF, sskeletal_vert, "sskeletal_texeff.vert" },
		{ GLSL_ALIAS_FRAG_HEADER GLSL_TEXEFF GLSL_OIT_TWIN, salias_frag, "salias_texeff_oit.frag" } } },
	[RPROG_SKELETAL_NP_TEXEFF_OIT] = { "skeletal_np_texeff_oit", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER GLSL_NOPERSP GLSL_TEXEFF, sskeletal_vert, "sskeletal_np_texeff.vert" },
		{ GLSL_ALIAS_FRAG_HEADER GLSL_NOPERSP GLSL_TEXEFF GLSL_OIT_TWIN, salias_frag, "salias_np_texeff_oit.frag" } } },
	[RPROG_PARTICLE_OIT] = { "particle_oit", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER, spart_vert, "spart.vert" },
		{ GLSL_FRAG_HEADER GLSL_OIT_TWIN, spart_frag, "spart_oit.frag" } } },
	[RPROG_PARTICLE_GPU] = { "particle_gpu", RPROG_LINK_ATTRIBS, {
		{ GLSL_VERT_HEADER, spart_gpu_vert, "spart_gpu.vert" },
		{ GLSL_FRAG_HEADER, spart_frag, "spart.frag" } } },
	[RPROG_ALIAS_INSTANCED] = { "alias_instanced", RPROG_LINK_TEXCOORD, {
		{ GLSL_ALIAS_INST_VERT_HEADER, salias_inst_vert, "salias_inst.vert" },
		{ GLSL_ALIAS_FRAG_HEADER, salias_frag, "salias.frag" } } },
	[RPROG_ALIAS_INSTANCED_NP] = { "alias_instanced_np", RPROG_LINK_TEXCOORD, {
		{ GLSL_ALIAS_INST_VERT_HEADER GLSL_NOPERSP, salias_inst_vert, "salias_inst_np.vert" },
		{ GLSL_ALIAS_FRAG_HEADER GLSL_NOPERSP, salias_frag, "salias_np.frag" } } },
	/* gl_postprocess.c, desktop only: the MSAA resolve (sampler2DMS is ES
	 * 3.10), depth of field (built only for desktop GL, not -gpu) and the
	 * GPU palette-LUT builder */
	[RPROG_OIT_RESOLVE_MSAA] = { "oit_resolve_msaa", RPROG_LINK_PLAIN, {
		{ PP_VERT_HEADER, soit_resolve_vert, "soit_resolve.vert" },
		{ PP_FRAG_HEADER, soit_resolve_msaa_frag, "soit_resolve_msaa.frag" } } },
	[RPROG_DOF] = { "dof", RPROG_LINK_PLAIN, {
		{ PP_VERT_HEADER, sbloom_vert, "sbloom.vert" },
		{ PP_FRAG_HEADER, sdof_frag, "sdof.frag" } } },
	[RPROG_SOFTEMU_LUT_MODE0] = { "softemu_lut_mode0", RPROG_LINK_COMPUTE, {
		{ TIER_CORE "#define MODE 0\n" GLSL_SOFTEMU_LUT_DIM, softemu_lut_comp, "softemu_lut_mode0.comp" } } },
	[RPROG_SOFTEMU_LUT_MODE1] = { "softemu_lut_mode1", RPROG_LINK_COMPUTE, {
		{ TIER_CORE "#define MODE 1\n" GLSL_SOFTEMU_LUT_DIM, softemu_lut_comp, "softemu_lut_mode1.comp" } } },
	[RPROG_SOFTEMU_LUT_MODE2] = { "softemu_lut_mode2", RPROG_LINK_COMPUTE, {
		{ TIER_CORE "#define MODE 2\n" GLSL_SOFTEMU_LUT_DIM, softemu_lut_comp, "softemu_lut_mode2.comp" } } },
	/* gl_ssao.c: SS_BuildPrograms */
	[RPROG_SSAO_PREPARE] = { "ssao_prepare", RPROG_LINK_COMPUTE, {
		{ TIER_CORE, ssao_prepare_comp, "ssao_prepare.comp" } } },
	[RPROG_SSAO_MIP] = { "ssao_mip", RPROG_LINK_COMPUTE, {
		{ TIER_CORE, ssao_mip_comp, "ssao_mip.comp" } } },
	[RPROG_SSAO_EVALUATE_Q1] = { "ssao_evaluate_q1", RPROG_LINK_COMPUTE, {
		{ TIER_CORE "#define QUALITY 1\n", ssao_evaluate_comp, "ssao_evaluate_q1.comp" } } },
	[RPROG_SSAO_EVALUATE_Q2] = { "ssao_evaluate_q2", RPROG_LINK_COMPUTE, {
		{ TIER_CORE "#define QUALITY 2\n", ssao_evaluate_comp, "ssao_evaluate_q2.comp" } } },
	[RPROG_SSAO_EVALUATE_Q3] = { "ssao_evaluate_q3", RPROG_LINK_COMPUTE, {
		{ TIER_CORE "#define QUALITY 3\n", ssao_evaluate_comp, "ssao_evaluate_q3.comp" } } },
	[RPROG_SSAO_FILTER] = { "ssao_filter", RPROG_LINK_COMPUTE, {
		{ TIER_CORE, ssao_filter_comp, "ssao_filter.comp" } } },
	[RPROG_SSAO_COMPOSITE] = { "ssao_composite", RPROG_LINK_ATTRIBS, {
		{ TIER_CORE, ssao_composite_vert, "ssao_composite.vert" },
		{ TIER_CORE, ssao_composite_frag, "ssao_composite.frag" } } },
	/* gl_shadow.c: SH_BuildPrograms */
	[RPROG_SHADOW] = { "shadow", RPROG_LINK_ATTRIBS, {
		{ TIER_CORE, sshadow_vert, "sshadow.vert" },
		{ TIER_CORE, sshadow_frag, "sshadow.frag" } } },
	[RPROG_SHADOW_DEBUG] = { "shadow_debug", RPROG_LINK_ATTRIBS, {
		{ TIER_CORE, sshadowdbg_vert, "sshadowdbg.vert" },
		{ TIER_CORE, sshadowdbg_frag, "sshadowdbg.frag" } } },
	[RPROG_SHADOW_ALIAS] = { "shadow_alias", RPROG_LINK_ATTRIBS, {
		{ TIER_CORE, sshadow_alias_vert, "sshadow_alias.vert" },
		{ TIER_CORE, sshadow_frag, "sshadow.frag" } } },
	/* gl_worldcull.c: R_BuildWorldCull, R_HiZ_Ensure */
	[RPROG_CULL_CLEAR] = { "cull_clear", RPROG_LINK_COMPUTE, {
		{ TIER_CORE, cull_clear_comp, "cull_clear.comp" } } },
	[RPROG_CULL_MARK] = { "cull_mark", RPROG_LINK_COMPUTE, {
		{ TIER_CORE, cull_mark_comp, "cull_mark.comp" } } },
	[RPROG_HIZ_COPY] = { "hiz_copy", RPROG_LINK_COMPUTE, {
		{ TIER_CORE, hiz_copy_comp, "hiz_copy.comp" } } },
	[RPROG_HIZ_REDUCE] = { "hiz_reduce", RPROG_LINK_COMPUTE, {
		{ TIER_CORE, hiz_reduce_comp, "hiz_reduce.comp" } } },
	/* -gpu only (#340 P5f): the scene depth into the pyramid's mip 0 as a
	 * draw, so the reduce after it needs no wait; GL copies with hiz_copy */
	[RPROG_HIZ_COPY_DRAW] = { "hiz_copy_draw", RPROG_LINK_ATTRIBS, {
		{ TIER_CORE, ssao_composite_vert, "ssao_composite.vert" },
		{ TIER_CORE, hiz_copy_frag, "hiz_copy.frag" } } },
	/* gl_lightcluster.c: LC_Init */
	[RPROG_LIGHTCLUSTER] = { "lightcluster", RPROG_LINK_COMPUTE, {
		{ GLSL_LIGHTCLUSTER_HEADER, lightcluster_comp, "lightcluster.comp" } } },
#endif /* !USE_GLES */
};

/* The per-blob counts SDL_GPU creates each stage with; see gl_progid.h. */
#include "gl_progid_refl.h"

static const char *RP_StageKind (GLenum type)
{
	if (type == GL_VERTEX_SHADER)
		return "vertex";
	return (type == GL_FRAGMENT_SHADER) ? "fragment" : "compute";
}

/* The only glShaderSource in the renderer: a stage is its row's two chunks
 * and nothing else. */
static GLuint RP_CompileStage (GLenum type, const rprog_stage_t *st)
{
	const char	*chunks[2];
	GLuint		shader;

	chunks[0] = st->header;
	chunks[1] = st->body;
	shader = glCreateShader_fp (type);
	glShaderSource_fp (shader, 2, chunks, NULL);
	glCompileShader_fp (shader);
	return shader;
}

static const rprog_def_t *RP_Def (rprog_id_t id)
{
	if ((unsigned int)id >= RPROG_COUNT || !rprog_defs[id].name)
		return NULL;
	return &rprog_defs[id];
}

static int RP_NumStages (const rprog_def_t *def)
{
	return (def->link == RPROG_LINK_COMPUTE) ? 1 : 2;
}

#ifndef USE_GLES
#include "gl_programcache.h"
#endif

/* Keep the stage names for diagnostics until link completion. A status
 * query here would serialize the driver's compiler workers. */
static GLuint RP_Submit (rprog_id_t id, GLuint *sh)
{
	static const GLenum	graphics[2] = { GL_VERTEX_SHADER, GL_FRAGMENT_SHADER };
	const rprog_def_t	*def = RP_Def (id);
	GLuint			prog;
	int			i, n;

	if (!def)
	{
		Con_Printf ("[SHADER] program %d is not built on this renderer tier\n", (int)id);
		return 0;
	}
	shader_builds[id].attempted = true;
	shader_builds[id].program = 0;
#ifdef USE_SDL_GPU
	if (R_GPU ())
		return RG_ProgramCreate (id);
#endif
#ifndef USE_GLES
	prog = RP_CacheLoad (def);
	if (prog)
	{
		sh[0] = 0;	/* already linked; no source stages to release */
		return prog;
	}
#endif
	n = RP_NumStages (def);
	for (i = 0; i < n; i++)
		sh[i] = RP_CompileStage ((n == 1) ? GL_COMPUTE_SHADER : graphics[i], &def->stage[i]);
	if (n == 2)
		Con_Tracef ("Shader %s: linking vertex %u and fragment %u\n",
			    def->name, sh[0], sh[1]);

	prog = glCreateProgram_fp ();
	for (i = 0; i < n; i++)
		glAttachShader_fp (prog, sh[i]);
	/* fixed attribute locations, before linking */
	if (def->link == RPROG_LINK_ATTRIBS)
	{
		glBindAttribLocation_fp (prog, ATTR_POSITION, "a_position");
		glBindAttribLocation_fp (prog, ATTR_TEXCOORD, "a_texcoord");
		glBindAttribLocation_fp (prog, ATTR_LMCOORD,  "a_lmcoord");
		glBindAttribLocation_fp (prog, ATTR_COLOR,    "a_color");
	}
	else if (def->link == RPROG_LINK_TEXCOORD)
		glBindAttribLocation_fp (prog, ATTR_TEXCOORD, "a_texcoord");
#ifndef USE_GLES
	RP_CachePrepare (prog);
#endif
	glLinkProgram_fp (prog);
	return prog;
}

static GLuint RP_Loaded (rprog_id_t id, GLuint prog)
{
	shader_builds[id].program = prog;
	Con_Tracef ("Shader %s: loaded (program %u)\n", R_Program_Name (id), prog);
	return prog;
}

static GLuint RP_Finish (rprog_id_t id, GLuint prog, const GLuint *sh)
{
	const rprog_def_t *def;
	GLint status;
	char log[2048];
	int i, n;

	if (!prog)
		return 0;
#ifdef USE_SDL_GPU
	if (R_GPU ())
		return RP_Loaded (id, prog);
#endif
#ifndef USE_GLES
	if (!sh[0])
		return RP_Loaded (id, prog);
#endif
	def = RP_Def (id);
	n = RP_NumStages (def);
	glGetProgramiv_fp (prog, GL_LINK_STATUS, &status);
	for (i = 0; i < n; i++)
	{
		if (!status)
		{
			GLenum type = n == 1 ? GL_COMPUTE_SHADER : (i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
			GLint compiled;
			glGetShaderiv_fp (sh[i], GL_COMPILE_STATUS, &compiled);
			if (!compiled)
			{
				glGetShaderInfoLog_fp (sh[i], sizeof(log), NULL, log);
				Con_Printf ("ERROR: Failed to compile shader %s (%s).\n%s\n",
					    def->name, RP_StageKind (type), log);
				Con_Printf ("Shader source (first 300 characters):\n%.300s\n", def->stage[i].body);
			}
		}
		glDeleteShader_fp (sh[i]);
	}
	if (!status)
	{
		glGetProgramInfoLog_fp (prog, sizeof(log), NULL, log);
		Con_Printf ("ERROR: Failed to link shader %s.\n%s\n", def->name, log);
		R_DeleteProgram (prog);
		return 0;
	}
#ifndef USE_GLES
	RP_CacheStore (def, prog);
#endif
	return RP_Loaded (id, prog);
}

/* Outstanding links belong to this context, never to the draw globals.
 * A map can start at any point, including before the first menu frame. */
typedef struct {
	GLuint program, stages[RPROG_MAX_STAGES];
} pending_program_t;

static pending_program_t pending[RPROG_COUNT];

static void RP_Queue (rprog_id_t id)
{
	pending[id].program = RP_Submit (id, pending[id].stages);
}

GLuint R_Program_Create (rprog_id_t id)
{
	GLuint sh[RPROG_MAX_STAGES];
	GLuint prog;

	if ((unsigned int)id < RPROG_COUNT && pending[id].program)
	{
		prog = pending[id].program;
		pending[id].program = 0;
		return RP_Finish (id, prog, pending[id].stages);
	}
	prog = RP_Submit (id, sh);
	return RP_Finish (id, prog, sh);
}

/*
===============
R_ProgramSamplerLoc / R_ProgramSamplerUnit

The sampler-unit seam (#340 P2a).  The GL arms are the glGetUniformLocation /
glUniform1i pair every program's builder made before, call for call.  The
SDL_GPU arms read and write the program's reflected samplers: SDL_GPU binds a
sampler by its slot in the SPIR-V, and the slot says nothing about which GL
texture unit the renderer put the texture on (u_lightgrid is slot 4 in
salias_frag and unit LIGHT_GRID_TMU), so the unit has to be told.
===============
*/
GLint R_ProgramSamplerLoc (GLuint prog, const char *name)
{
#ifdef USE_SDL_GPU
	if (R_GPU ())
		return RG_ProgramSampler (prog, name);
#endif
	return glGetUniformLocation_fp (prog, name);
}

void R_ProgramSamplerUnit (GLuint prog, GLint loc, const char *name, GLint unit)
{
	if (loc < 0)
		return;
#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		RG_ProgramSamplerUnit (prog, name, unit);
		return;
	}
#endif
	(void) prog;
	(void) name;
	glUniform1i_fp (loc, unit);
}

void R_DeleteProgram (GLuint program)
{
#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		RG_ProgramDelete (program);
		return;
	}
#endif
	glDeleteProgram_fp (program);
}

const char *R_Program_Name (rprog_id_t id)
{
	const rprog_def_t *def = RP_Def (id);

	return def ? def->name : NULL;
}

const char *R_Program_Blob (rprog_id_t id, int stage)
{
	const rprog_def_t *def = RP_Def (id);

	if (!def || stage < 0 || stage >= RP_NumStages (def))
		return NULL;
	return def->stage[stage].blob;
}

const rprog_refl_t *R_Program_Reflection (rprog_id_t id, int stage)
{
	const char	*blob = R_Program_Blob (id, stage);
	size_t		i;

	if (!blob)
		return NULL;
	for (i = 0; i < sizeof(rprog_refl) / sizeof(rprog_refl[0]); i++)
	{
		if (!strcmp (rprog_refl[i].blob, blob))
			return &rprog_refl[i];
	}
	return NULL;
}

/* ------------------------------------------------------------------ */
/* Init / Shutdown                                                     */
/* ------------------------------------------------------------------ */

/* Build program `id` into p: its stages are the id's rprog_defs row. */
static qboolean GL_InitProgramSplit (glprogram_t *p, rprog_id_t id)
{
	const char	*name = R_Program_Name (id);

	if (!p->program)
	{
		Con_Printf ("ERROR: Failed to load shader %s.\n", name);
		return false;
	}
	GL_InitProgramUniforms(p);

	/* bind texture unit defaults */
	R_UseProgram (p->program);
	R_ProgramSamplerUnit (p->program, p->u_texture0, "u_texture0", 0);
	R_ProgramSamplerUnit (p->program, p->u_texture1, "u_texture1", 1);
	R_ProgramSamplerUnit (p->program, p->u_texture2, "u_texture2", 2);
		R_ProgramSamplerUnit (p->program, p->u_texture3, "u_texture3", 3);	/* uhexen2-mfql */
		R_ProgramSamplerUnit (p->program, p->u_texture4, "u_texture4", 4);
	R_ProgramSamplerUnit (p->program, p->u_lightgrid, "u_lightgrid", LIGHT_GRID_TMU);	/* uhexen2-26bm */
	R_ProgramSamplerUnit (p->program, p->u_lmlayer1, "u_lmlayer1", LMSTYLE_TMU);	/* #439 */
	R_ProgramSamplerUnit (p->program, p->u_lmlayer2, "u_lmlayer2", LMSTYLE_TMU + 1);
	R_ProgramSamplerUnit (p->program, p->u_lmlayer3, "u_lmlayer3", LMSTYLE_TMU + 2);
	R_ProgramSamplerUnit (p->program, p->u_deluxemap, "u_deluxemap", DELUXEMAP_TMU);	/* #1304 L3 */
	/* uhexen2-mf9u.  Unit 1 is free on every program that declares this —
	 * gl_shader_alias has no u_texture1 — so the depth snapshot can sit
	 * there permanently and only the sprite path ever binds to it. */
	R_ProgramSamplerUnit (p->program, p->u_soft_depth, "u_soft_depth", 1);
	/* The cube shadow maps' block and sampler, on the world and alias
	 * programs that declare them (#97). */
	R_Shadow_InitProgram (p->program);
	/* The TextEff caustic frame and detail texture, on the world and alias
	 * programs that declare them (#808). */
	R_TextEff_InitProgram (p->program);
	/* The cubemap chrome's cube, on the alias TextEff twins (#31). */
	R_EnvMap_InitProgram (p->program);
	R_UseProgram (0);
	return true;
}

#ifndef USE_GLES
static qboolean GL_InitParticleGPUProgram (gl_particle_gpu_prog_t *p)
{
	p->base.program = R_Program_Create (RPROG_PARTICLE_GPU);
	if (!p->base.program)
	{
		Con_Printf ("ERROR: Failed to load shader particle_gpu.\n");
		return false;
	}
	GL_InitProgramUniforms(&p->base);

	/* Bind texture unit defaults */
	R_UseProgram (p->base.program);
	R_ProgramSamplerUnit (p->base.program, p->base.u_texture0, "u_texture0", 0);
	R_UseProgram (0);
	return true;
}
#endif /* !USE_GLES */

void GL_ParticleGPU_SetUniforms (const gl_particle_gpu_prog_t *prog,
				  const float *pup, const float *pright,
				  const float *vpn, const float *origin,
				  float ctime)
{
	float mvp[16], mv[16];

	/* The GPU particle path has no draw caller yet, so `prog` carries no
	 * live locations -- the setters below write the shared shadow, not
	 * the program.  (void)prog keeps the signature for when the path is
	 * wired; the loose glUniform* pushes this replaced are in
	 * GL_ImmPushBlocks for the plain program. */
	(void)prog;

	GL_GetMVP(mvp);
	GL_GetModelview(mv);

	R_SetMVP (mvp);
	R_SetModelView (mv);
	R_SetFog (r_fog_density, r_fog_color);
	R_SetParticleBasis (pup, pright, vpn, origin, ctime);
	R_FlushUniforms ();
}

gl_alias_inst_prog_t gl_shader_alias_inst;
gl_alias_inst_prog_t gl_shader_alias_inst_np;	/* affine twin, uhexen2-ktjv */

/* Shadedots table — defined in gl_rmain.c */
extern float r_avertexnormal_dots[16][256];

#ifndef USE_GLES
static qboolean GL_InitAliasInstProgram (gl_alias_inst_prog_t *p, rprog_id_t id)
{
	const char	*name = R_Program_Name (id);
	GLuint		prog;

	/* RPROG_ALIAS_INSTANCED, or its affine twin _NP with "#define NOPERSP 1"
	 * on both stages' header chunks -- one source, two programs.
	 * uhexen2-ktjv.  The only per-vertex attribute is the texcoord, so the
	 * row links with RPROG_LINK_TEXCOORD. */
	prog = R_Program_Create (id);
	if (!prog)
		return false;

	memset(p, 0, sizeof(*p));
	p->program = prog;
	p->u_lightgrid = R_ProgramSamplerLoc (prog, "u_lightgrid");	/* uhexen2-waum */
	/* This program is linked by hand rather than by GL_InitProgramSplit, so
	 * it binds its blocks by hand too (#450, hazard 9).  Without this its
	 * four blocks would all sit at binding 0 -- Hi-Z's HizParams. */
	R_BindProgramBlocks(prog, &p->ub_vert, &p->ub_frag);
	p->ub_afrag = R_BindAliasFragBlock(prog);
	R_BindAliasVertBlock(prog);

	/* Bind skin texture to unit 0 */
	R_UseProgram (prog);
	{
		GLint u_tex = R_ProgramSamplerLoc (prog, "u_texture0");
		R_ProgramSamplerUnit (prog, u_tex, "u_texture0", 0);
		/* Material maps on units 3 and 4, matching the world program and
		 * what GL_InitProgramSplit does for every other user of salias_frag.
		 * Without this both samplers default to unit 0 and every model
		 * would read its own skin as a normal map.  uhexen2-4kcb. */
		u_tex = R_ProgramSamplerLoc (prog, "u_texture3");
		R_ProgramSamplerUnit (prog, u_tex, "u_texture3", 3);
		u_tex = R_ProgramSamplerLoc (prog, "u_texture4");
		R_ProgramSamplerUnit (prog, u_tex, "u_texture4", 4);
		/* The soft-depth snapshot's unit, 1, the one every other program
		 * declaring it gets.  This path never samples it (soft params are 0
		 * here), but left unset GL aimed it at the skin's unit and -gpu had
		 * no unit to bind at all (#532). */
		u_tex = R_ProgramSamplerLoc (prog, "u_soft_depth");
		R_ProgramSamplerUnit (prog, u_tex, "u_soft_depth", 1);
	}
	/* The froxel grid lives on its own unit for the whole world+entity draw;
	 * GL_InitProgramSplit does this for every other program that declares it. */
	R_ProgramSamplerUnit (p->program, p->u_lightgrid, "u_lightgrid", LIGHT_GRID_TMU);	/* uhexen2-waum */
	R_Shadow_InitProgram (prog);	/* #97: salias_frag's DlShadow and u_dlshadowmap */
	R_TextEff_InitProgram (prog);	/* #808: salias_frag's u_caustictex */
	R_EnvMap_InitProgram (prog);	/* #31: no-op unless a TEXEFF twin links here */
	R_UseProgram (0);

	/* Create and fill shadedots SSBO (static data, upload once).
	 * Uses binding=2 to match the non-instanced GPU alias shader. */
	R_GenBuffers (1, &p->ubo_shadedots);
	GL_BindBuffer (GL_SHADER_STORAGE_BUFFER, p->ubo_shadedots);
	R_BufferData (GL_SHADER_STORAGE_BUFFER, 16 * 256 * sizeof(float),
			r_avertexnormal_dots, GL_STATIC_DRAW);
	GL_BindBuffer (GL_SHADER_STORAGE_BUFFER, 0);

	Con_Tracef ("Shader %s: shadedots SSBO %u\n", name, p->ubo_shadedots);
	return true;
}
#endif /* !USE_GLES */

void GL_AliasInst_Init (void)
{
#ifndef USE_GLES
	GL_InitAliasInstProgram(&gl_shader_alias_inst_np, RPROG_ALIAS_INSTANCED_NP);
	if (!GL_InitAliasInstProgram(&gl_shader_alias_inst, RPROG_ALIAS_INSTANCED))
		Con_SafePrintf ("WARNING: Failed to initialize the instanced alias shader.\n");
#endif
}

void GL_AliasInst_Shutdown (void)
{
	R_PipelineForgetProgram ();	/* GL reuses program names */
	if (gl_shader_alias_inst.program)
		R_DeleteProgram (gl_shader_alias_inst.program);
	if (gl_shader_alias_inst.ubo_shadedots)
		GL_ForgetBuffer(gl_shader_alias_inst.ubo_shadedots);
		R_DeleteBuffers (1, &gl_shader_alias_inst.ubo_shadedots);
	memset(&gl_shader_alias_inst, 0, sizeof(gl_shader_alias_inst));
	if (gl_shader_alias_inst_np.program)
		R_DeleteProgram (gl_shader_alias_inst_np.program);
	if (gl_shader_alias_inst_np.ubo_shadedots)
		GL_ForgetBuffer(gl_shader_alias_inst_np.ubo_shadedots);
		R_DeleteBuffers (1, &gl_shader_alias_inst_np.ubo_shadedots);
	memset(&gl_shader_alias_inst_np, 0, sizeof(gl_shader_alias_inst_np));
}

typedef struct {
	glprogram_t *target;
	rprog_id_t id;
} shader_job_t;

/* Queue every link before the first blocking query. GL calls stay on
 * the context thread; drivers without parallel compilation run inline. */
static void GL_BuildBatch (const shader_job_t *jobs, size_t count)
{
	GLuint stages[RPROG_COUNT][RPROG_MAX_STAGES];
	size_t i;

	for (i = 0; i < count; i++)
		jobs[i].target->program = RP_Submit (jobs[i].id, stages[i]);
	for (i = 0; i < count; i++)
	{
		glprogram_t *p = jobs[i].target;
		p->program = RP_Finish (jobs[i].id, p->program, stages[i]);
	}
}

static qboolean parallel_compile;

#ifndef USE_GLES
static qboolean oit_shaders_attempted;

static void GL_EnableParallelCompile (void)
{
	typedef void (APIENTRY *threads_fn)(GLuint);
	threads_fn set_threads = NULL;

#ifdef USE_SDL_GPU
	if (!R_GPU ())
#endif
	{
		set_threads = (threads_fn) hw_gl_threads ();
	}
	if (set_threads)
	{
		set_threads (~0u); /* driver-selected worker count */
		parallel_compile = true;
		Con_Tracef ("Parallel shader compilation: requested\n");
	}
}
#endif

static const shader_job_t gameplay_jobs[] = {
		{ &gl_shader_world, RPROG_WORLD },
		{ &gl_shader_world_water, RPROG_WORLD_WATER },
		{ &gl_shader_alias_water, RPROG_ALIAS_WATER },
		{ &gl_shader_world_opaque, RPROG_WORLD_OPAQUE },
		{ &gl_shader_alias, RPROG_ALIAS },
#ifndef USE_GLES
	/* Affine-mapping twin (uhexen2-ktjv).  Same sources, NOPERSP defined:
	 * an interpolation qualifier cannot be switched by a uniform, so this
	 * is the one r_softemu stage that costs a program.  Compiled whether or
	 * not r_softemu is on -- building it lazily would put a shader compile
	 * inside a frame the first time someone flipped the cvar.
	 *
	 * DESKTOP ONLY.  GLSL ES 3.00 has `smooth` and `flat` and nothing else:
	 * `noperspective` is a reserved word there, not a qualifier, so this
	 * would be a guaranteed compile failure logged on every WebGL2 startup.
	 * R_AliasProgram falls back to the perspective-correct program when the
	 * twin has no program, so the ES tier simply does not get the effect --
	 * which is the same answer the ES tier already gives for skeletal
	 * models (uhexen2-dfay). */
	/* NOPERSP reaches both file-backed stages through their header chunks. */
		{ &gl_shader_alias_np, RPROG_ALIAS_NP },
		{ &gl_shader_alias_np_texeff, RPROG_ALIAS_NP_TEXEFF },
	/* Skipped on the ES tier: sskeletal_vert reads its bone matrices from a
	 * `layout(std430) buffer`, and shader storage blocks are GLSL ES 3.10,
	 * not 3.00 — WebGL2 has none at all.  Compiling it there only produced a
	 * guaranteed failure on every startup, and left the driver linking a
	 * program built from a shader it had already rejected.  On desktop
	 * GL_DrawAliasSkeletal draws PV_IQM models with it (uhexen2-7ok0.3);
	 * its ES arm is an empty stub, so skeletal models stay unsupported on
	 * that tier until it gets a UBO or texture-buffer skinning path.
	 * uhexen2-dfay. */
	/* Both stages are files (#450, alias slices S4 and S2); NOPERSP reaches
	 * the affine twin's two through their header chunks. */
		{ &gl_shader_skeletal, RPROG_SKELETAL },
		{ &gl_shader_skeletal_np, RPROG_SKELETAL_NP },
		{ &gl_shader_skeletal_texeff, RPROG_SKELETAL_TEXEFF },
		{ &gl_shader_skeletal_np_texeff, RPROG_SKELETAL_NP_TEXEFF },
#endif
	/* The TextEff twins (#809).  Built up front like the affine twins, so
	 * turning an effect on never compiles inside a frame. */
		{ &gl_shader_world_texeff, RPROG_WORLD_TEXEFF },
		{ &gl_shader_world_opaque_texeff, RPROG_WORLD_OPAQUE_TEXEFF },
		{ &gl_shader_alias_texeff, RPROG_ALIAS_TEXEFF },
		{ &gl_shader_particle, RPROG_PARTICLE },
		{ &gl_shader_sky_layers, RPROG_SKY_LAYERS },
		{ &gl_shader_sky_boxside, RPROG_SKY_BOXSIDE },
		{ &gl_shader_sky_cubemap, RPROG_SKY_CUBEMAP },
		{ &gl_shader_corona, RPROG_CORONA },
#ifndef USE_GLES
		/* These have dedicated uniform and buffer setup below. */
		{ NULL, RPROG_PARTICLE_GPU },
		{ NULL, RPROG_ALIAS_INSTANCED_NP },
		{ NULL, RPROG_ALIAS_INSTANCED }
#endif
};

static size_t warm_submitted, warm_finished;
static qboolean gameplay_ready;

/* After presentation, feed one link per frame and never wait on an
 * asynchronous compiler. A direct +map or vid_restart instead submits
 * the remaining batch together and waits before the first 3-D draw. */
void GL_WarmupShaders (qboolean required)
{
	const size_t count = sizeof(gameplay_jobs) / sizeof(gameplay_jobs[0]);
	double start;

	if (gameplay_ready)
		return;
	start = Sys_DoubleTime ();
	while (warm_submitted < count)
	{
		RP_Queue (gameplay_jobs[warm_submitted].id);
		warm_submitted++;
		if (!required)
			break;
	}
	while (warm_finished < warm_submitted)
	{
		const shader_job_t *job = &gameplay_jobs[warm_finished];
		const pending_program_t *link = &pending[job->id];
		if (!required && parallel_compile && link->program && link->stages[0])
		{
			GLint done;
			glGetProgramiv_fp (link->program, 0x91B1 /* GL_COMPLETION_STATUS_ARB */, &done);
			if (!done)
				return;
		}
		if (job->target)
		{
			job->target->program = R_Program_Create (job->id);
			GL_InitProgramSplit (job->target, job->id);
		}
		warm_finished++;
	}
	if (warm_finished != count)
		return;
#ifndef USE_GLES
	GL_InitParticleGPUProgram(&gl_shader_particle_gpu);
#endif
	GL_AliasInst_Init();
	gl_shader_world_base = gl_shader_world;
	gl_shader_world_opaque_base = gl_shader_world_opaque;
	world_texeff_selected = false;
	gameplay_ready = true;
	Con_Diagf (SHADER, "First-view shader wait: %.1f ms\n",
		   required ? (Sys_DoubleTime () - start) * 1000 : 0.0);
	{
		size_t i;
		for (i = 0; i < count; i++)
			if (!shader_builds[gameplay_jobs[i].id].program)
				break;
		Con_Diagf (SHADER, "Gameplay shaders: %s\n", i == count ? "ready" : "some failed");
	}
#ifndef USE_GLES
	if (rp_cache.enabled)
	{
		Con_Diagf (SHADER, "Shader cache at warmup: %u hits, %u misses\n",
			   rp_cache.hits, rp_cache.misses);
		if (rp_cache.stores)
			Con_Diagf (SHADER, "Shader cache: %u stored\n", rp_cache.stores);
		if (rp_cache.rejected)
			Con_Diagf (SHADER, "Shader cache: %u rejected\n", rp_cache.rejected);
		else
			Con_Tracef ("Shader cache: 0 rejected\n");
		if (rp_cache.write_failures)
			Con_Infof (SHADER, "WARNING: Shader cache write failures: %u\n", rp_cache.write_failures);
		else
			Con_Tracef ("Shader cache: 0 write failures\n");
	}
#endif
}

void GL_Shaders_Init (void)
{
	static const shader_job_t jobs[] = {
		{ &gl_shader_2d, RPROG_2D },
		{ &gl_shader_flat, RPROG_FLAT }
	};
	size_t i;

	Con_ResetReport (CON_REPORT_SHADER);
	memset (shader_builds, 0, sizeof(shader_builds));
	Con_Tracef ("Initializing shaders\n");
	warm_submitted = warm_finished = 0;
	gameplay_ready = parallel_compile = false;
#ifndef USE_GLES
	oit_shaders_attempted = false;
#ifdef USE_SDL_GPU
	if (R_GPU ())
		rp_cache.enabled = false;
	else
#endif
		RP_CacheInit ();
	GL_EnableParallelCompile ();
#endif
	GL_BuildBatch (jobs, sizeof(jobs) / sizeof(jobs[0]));
	for (i = 0; i < sizeof(jobs) / sizeof(jobs[0]); i++)
		GL_InitProgramSplit (jobs[i].target, jobs[i].id);
	Con_Diagf (SHADER, "Menu shaders: %s\n",
		   gl_shader_2d.program && gl_shader_flat.program ? "ready" : "some failed");

	/* Create the 1x1 black sentinel texture used as u_texture2 in
	 * gl_shader_world for surfaces with no fullbright pixels.  Sampled
	 * unconditionally; black contributes 0 to the additive sum.
	 * uhexen2-sjvf. */
	{
		static const unsigned char black_pixel[4] = {0, 0, 0, 255};
		R_GenTextures(1, &gl_null_fb_texture);
		R_BindTextureSlot (0, gl_null_fb_texture);
		R_TexImage2D(GL_TEXTURE_2D, gl_null_fb_texture, 0, GL_RGBA8, 1, 1,
				GL_RGBA, GL_UNSIGNED_BYTE, black_pixel);
		R_TexSetFilter(GL_TEXTURE_2D, gl_null_fb_texture, GL_NEAREST, GL_NEAREST);
		R_TexSetWrap(GL_TEXTURE_2D, gl_null_fb_texture, GL_REPEAT);
	}

	/* Material-map sentinels, bound at units 3 and 4 for any surface whose
	 * pack shipped no _norm/_bump/_gloss.  Both fetches are unconditional
	 * inside the material branch, so the sentinels have to be the identity
	 * for that maths: (128,128,255) decodes to (0,0,1), a normal pointing
	 * straight out of the surface, which yields exactly the flat response
	 * the shader divides by and therefore no change; black gloss multiplies
	 * the highlight to nothing.  This is the same shape as gl_null_fb_texture
	 * above, and for the same reason -- one program, no per-surface variant.
	 * uhexen2-mfql. */
	{
		static const unsigned char flat_normal_pixel[4] = {128, 128, 255, 255};
		static const unsigned char black_pixel2[4] = {0, 0, 0, 255};

		R_GenTextures(1, &gl_flat_normal_texture);
		R_BindTextureSlot (0, gl_flat_normal_texture);
		R_TexImage2D(GL_TEXTURE_2D, gl_flat_normal_texture, 0, GL_RGBA8, 1, 1,
				GL_RGBA, GL_UNSIGNED_BYTE, flat_normal_pixel);
		R_TexSetFilter(GL_TEXTURE_2D, gl_flat_normal_texture, GL_NEAREST, GL_NEAREST);
		R_TexSetWrap(GL_TEXTURE_2D, gl_flat_normal_texture, GL_REPEAT);

		R_GenTextures(1, &gl_null_gloss_texture);
		R_BindTextureSlot (0, gl_null_gloss_texture);
		R_TexImage2D(GL_TEXTURE_2D, gl_null_gloss_texture, 0, GL_RGBA8, 1, 1,
				GL_RGBA, GL_UNSIGNED_BYTE, black_pixel2);
		R_TexSetFilter(GL_TEXTURE_2D, gl_null_gloss_texture, GL_NEAREST, GL_NEAREST);
		R_TexSetWrap(GL_TEXTURE_2D, gl_null_gloss_texture, GL_REPEAT);
	}

	/* Companion to the above: 1x1 opaque white, so an immediate-mode batch
	 * can draw flat vertex colour through a shader that always samples a
	 * texture.  R_DrawParticles' square mode is the first caller.
	 * uhexen2-2rxl. */
	{
		static const unsigned char white_pixel[4] = {255, 255, 255, 255};
		R_GenTextures(1, &gl_solid_white_texture);
		R_BindTextureSlot (0, gl_solid_white_texture);
		R_TexImage2D(GL_TEXTURE_2D, gl_solid_white_texture, 0, GL_RGBA8, 1, 1,
				GL_RGBA, GL_UNSIGNED_BYTE, white_pixel);
		R_TexSetFilter(GL_TEXTURE_2D, gl_solid_white_texture, GL_NEAREST, GL_NEAREST);
		R_TexSetWrap(GL_TEXTURE_2D, gl_solid_white_texture, GL_REPEAT);
	}
	/* The cubemap chrome's cube when the sky is not a skybox (#31). */
	R_EnvMap_CreateFallback ();
}

#ifndef USE_GLES
/* Only an active transparency pass can select these twelve variants.
 * Remember failures too: never retry a broken shader every frame. */
void GL_EnsureOITShaders (void)
{
	static const shader_job_t jobs[] = {
		{ &gl_shader_world_oit, RPROG_WORLD_OIT },
		{ &gl_shader_world_water_oit, RPROG_WORLD_WATER_OIT },
		{ &gl_shader_alias_water_oit, RPROG_ALIAS_WATER_OIT },
		{ &gl_shader_alias_oit, RPROG_ALIAS_OIT },
		{ &gl_shader_alias_np_oit, RPROG_ALIAS_NP_OIT },
		{ &gl_shader_skeletal_oit, RPROG_SKELETAL_OIT },
		{ &gl_shader_skeletal_np_oit, RPROG_SKELETAL_NP_OIT },
		{ &gl_shader_alias_texeff_oit, RPROG_ALIAS_TEXEFF_OIT },
		{ &gl_shader_alias_np_texeff_oit, RPROG_ALIAS_NP_TEXEFF_OIT },
		{ &gl_shader_skeletal_texeff_oit, RPROG_SKELETAL_TEXEFF_OIT },
		{ &gl_shader_skeletal_np_texeff_oit, RPROG_SKELETAL_NP_TEXEFF_OIT },
		{ &gl_shader_particle_oit, RPROG_PARTICLE_OIT }
	};
	size_t i;

	if (oit_shaders_attempted)
		return;
	oit_shaders_attempted = true;

	GL_BuildBatch (jobs, sizeof(jobs) / sizeof(jobs[0]));
	for (i = 0; i < sizeof(jobs) / sizeof(jobs[0]); i++)
		GL_InitOITProgramSplit (jobs[i].target, jobs[i].id);
}
#endif


void GL_ShaderInfo_f (void)
{
	int i, loaded = 0, failed = 0, queued = 0;

	if (cmd_source != src_command)
		return;
	Con_ShowReport (CON_REPORT_SHADER);
	for (i = 0; i < RPROG_COUNT; i++)
	{
		if (!shader_builds[i].attempted)
			continue;
		if (shader_builds[i].program)
		{
			loaded++;
			CON_Printf (_PRINT_SAFE | _PRINT_NONOTIFY, "Shader %s: loaded (program %u)\n",
				    rprog_defs[i].name, shader_builds[i].program);
		}
		else
		{
			if (pending[i].program)
				queued++;
			else
				failed++;
			CON_Printf (_PRINT_SAFE | _PRINT_NONOTIFY, "Shader %s: %s\n", rprog_defs[i].name,
				    pending[i].program ? "pending" : "failed");
		}
	}
	CON_Printf (_PRINT_SAFE | _PRINT_NONOTIFY, "Shader variants: %d loaded, %d pending, %d failed\n",
		    loaded, queued, failed);
#ifndef USE_GLES
	if (rp_cache.enabled)
	{
		CON_Printf (_PRINT_SAFE | _PRINT_NONOTIFY, "Shader cache now: %u hits, %u misses, %u stored\n",
			    rp_cache.hits, rp_cache.misses, rp_cache.stores);
		if (rp_cache.rejected)
			CON_Printf (_PRINT_SAFE | _PRINT_NONOTIFY, "Rejected binaries: %u\n", rp_cache.rejected);
		if (rp_cache.write_failures)
			CON_Printf (_PRINT_SAFE | _PRINT_NONOTIFY, "Write failures: %u\n", rp_cache.write_failures);
	}
#endif
}

/* Backs `renderer_status`.  A program that failed to link is a zero here, and
 * on the ES tier several are deliberately never built at all -- so "disabled"
 * and "FAILED" are different answers.  Ported from alextnewman/hexenwail
 * d2c46f078. */
void GL_ReportShaderStatus (void)
{
	const char *missing = gameplay_ready ? "FAILED" : "pending";
	Con_Printf("[RENDERER] shaders: 2d=%s flat=%s world=%s world_opaque=%s "
		   "alias=%s particle=%s sky_layers=%s sky_boxside=%s sky_cubemap=%s "
		   "skeletal=%s OIT=%s/%s/%s\n",
		   gl_shader_2d.program ? "ok" : "FAILED",
		   gl_shader_flat.program ? "ok" : "FAILED",
		   gl_shader_world.program ? "ok" : missing,
		   gl_shader_world_opaque.program ? "ok" : missing,
		   gl_shader_alias.program ? "ok" : missing,
		   gl_shader_particle.program ? "ok" : missing,
		   gl_shader_sky_layers.program ? "ok" : missing,
		   gl_shader_sky_boxside.program ? "ok" : missing,
		   gl_shader_sky_cubemap.program ? "ok" : missing,
		   gl_shader_skeletal.program ? "ok" : "disabled",
		   gl_shader_world_oit.program ? "ok" : "disabled",
		   gl_shader_alias_oit.program ? "ok" : "disabled",
		   gl_shader_particle_oit.program ? "ok" : "disabled");
}

/* The world pair the next view draws with: the TextEff twins (#809) while
 * `on`, the plain pair otherwise.  Copies into gl_shader_world /
 * gl_shader_world_opaque, whose addresses every world call site and
 * GL_ImmEnd already use, so nothing else has to know.  Between views only:
 * R_TextEff_SetupFrame calls it.  A twin that failed to build leaves the plain
 * pair in place, and the effect off. */
qboolean GL_SelectWorldTexEff (qboolean on)
{
	if (on && (!gl_shader_world_texeff.program || !gl_shader_world_opaque_texeff.program))
		on = false;
	if (on != world_texeff_selected)
	{
		gl_shader_world = on ? gl_shader_world_texeff : gl_shader_world_base;
		gl_shader_world_opaque = on ? gl_shader_world_opaque_texeff : gl_shader_world_opaque_base;
		world_texeff_selected = on;
	}
	return on;
}

void GL_Shaders_Shutdown (void)
{
	glprogram_t *progs[] = {
		&gl_shader_2d, &gl_shader_flat, &gl_shader_world,
		&gl_shader_world_opaque,
		&gl_shader_alias, &gl_shader_skeletal, &gl_shader_particle,
		&gl_shader_sky_layers, &gl_shader_sky_boxside, &gl_shader_sky_cubemap,
		&gl_shader_corona,
		&gl_shader_particle_gpu.base,
		&gl_shader_alias_np, &gl_shader_skeletal_np,
		&gl_shader_world_oit, &gl_shader_alias_oit, &gl_shader_skeletal_oit,
		&gl_shader_world_water, &gl_shader_alias_water,
		&gl_shader_world_water_oit, &gl_shader_alias_water_oit,
		&gl_shader_alias_np_oit, &gl_shader_skeletal_np_oit,
		&gl_shader_particle_oit,
		&gl_shader_world_texeff, &gl_shader_world_opaque_texeff,
		&gl_shader_alias_texeff, &gl_shader_skeletal_texeff,
		&gl_shader_alias_np_texeff, &gl_shader_skeletal_np_texeff,
		&gl_shader_alias_texeff_oit, &gl_shader_skeletal_texeff_oit,
		&gl_shader_alias_np_texeff_oit, &gl_shader_skeletal_np_texeff_oit
	};
	int i;

	/* A restart in the menu can discard unfinished links without waiting.
	 * All queued gameplay programs have two stages unless loaded as binaries. */
	for (i = 0; i < RPROG_COUNT; i++)
	{
		pending_program_t *link = &pending[i];
		if (!link->program)
			continue;
		if (link->stages[0])
		{
			glDeleteShader_fp (link->stages[0]);
			glDeleteShader_fp (link->stages[1]);
		}
		R_DeleteProgram (link->program);
		link->program = 0;
	}

	/* gl_shader_world / _opaque back to the plain pair first, so each
	 * program name below is deleted exactly once (#809) */
	GL_SelectWorldTexEff (false);
	R_PipelineForgetProgram ();	/* GL reuses program names */
	for (i = 0; i < (int)(sizeof(progs)/sizeof(progs[0])); i++)
	{
		if (progs[i]->program)
		{
			R_DeleteProgram (progs[i]->program);
			progs[i]->program = 0;
		}
	}
	GL_AliasInst_Shutdown();

	/* The two 1x1 sentinels GL_Shaders_Init creates are regenerated on the
	 * next init, so leaving them bound here leaked one pair per vid_restart.
	 * d2c46f078. */
	if (gl_null_fb_texture)
	{
		R_DeleteTextures (1, &gl_null_fb_texture);
		gl_null_fb_texture = 0;
	}
	if (gl_flat_normal_texture)
	{
		R_DeleteTextures (1, &gl_flat_normal_texture);
		gl_flat_normal_texture = 0;
	}
	if (gl_null_gloss_texture)
	{
		R_DeleteTextures (1, &gl_null_gloss_texture);
		gl_null_gloss_texture = 0;
	}
	if (gl_solid_white_texture)
	{
		R_DeleteTextures (1, &gl_solid_white_texture);
		gl_solid_white_texture = 0;
	}
	R_EnvMap_DeleteFallback ();	/* #31 */
	R_ResetTextureBindings ();
}
