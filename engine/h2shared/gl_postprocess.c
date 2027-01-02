/* gl_postprocess.c -- GLSL post-process gamma/contrast correction
 *
 * Renders the scene into an FBO, then blits to the default framebuffer
 * with a shader that applies gamma and contrast.  When both gamma and
 * contrast are 1.0 (identity), the FBO is not used and there is zero
 * performance cost.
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
#include "gl_postprocess.h"
#include "gl_matrix.h"
#include "gl_shader.h"
#include "gl_uniforms.h"	/* R_SetOITMode, the OIT twins' OitFrag (#450 W3) */
#include "gl_pipeline.h"
#include "gl_vbo.h"
#include "draw.h"
#include "gl_fbo.h"	/* framebuffers and renderbuffers, through the seam (#340 P4a-1) */
#include "gl_compute.h"	/* dispatch, barriers, program deletes, through the seam (#340 P5a-1) */
#include "gl_ssao.h"	/* R_SSAO_WantsSceneFBO: SSAO draws through the scene FBO (#539) */
#include "gl_sky.h"	/* gl_farclip: r_dof linearises depth against the far plane */
#include "gl_dof_math.h"
#include "gl_exposure_math.h"
#include "gl_ssr_math.h"
#include "gl_sunshafts_math.h"
#include "gl_projection_math.h"
#include "r_rtlights.h"
#include "gl_display_math.h"
#include "gl_postprocshader.h"
#ifdef USE_SDL_GPU
#include "rg_device.h"	/* R_GPU(): the chain's -gpu gates and uniform mirrors */
#endif

/* GL defines that may be missing on some platforms (MinGW, ES3) */
#ifndef GL_RGBA16F
#define GL_RGBA16F 0x881A
#endif
#ifndef GL_DEPTH24_STENCIL8
#define GL_DEPTH24_STENCIL8 0x88F0
#endif
#ifndef GL_DEPTH_STENCIL_ATTACHMENT
#define GL_DEPTH_STENCIL_ATTACHMENT 0x821A
#endif
#ifndef GL_DEPTH_STENCIL
#define GL_DEPTH_STENCIL 0x84F9
#endif
#ifndef GL_UNSIGNED_INT_24_8
#define GL_UNSIGNED_INT_24_8 0x84FA
#endif
#ifndef GL_COLOR_ATTACHMENT1
#define GL_COLOR_ATTACHMENT1 0x8CE1
#endif
#ifndef GL_FRAMEBUFFER_BINDING
#define GL_FRAMEBUFFER_BINDING 0x8CA6
#endif
#ifndef GL_TEXTURE_2D_MULTISAMPLE
#define GL_TEXTURE_2D_MULTISAMPLE 0x9100
#endif
#ifndef GL_R32F
#define GL_R32F 0x822E
#endif
#ifndef GL_RED
#define GL_RED 0x1903
#endif

/* OIT needs per-draw-buffer blend equations (glBlendFunci, GL 4.0), which
 * WebGL2 does not expose.  There glBlendFunci_fp is a no-op function-like
 * macro, so it cannot be tested as a value — go through this helper instead. */
#ifdef USE_GLES
#define HW_OIT_HAS_BLEND_FUNCI	0
#else
#define HW_OIT_HAS_BLEND_FUNCI	(glBlendFunci_fp != NULL)
#endif

/* The programs in this file -- post-process, bloom, OIT resolve, the GPU
 * palette-LUT builder -- are built by id (R_Program_Create, #340 P1b).  Their
 * sources, and the PP_*_HEADER tier headers they compile with (TIER_ES_PP on
 * the ES tier, uhexen2-7wdv), are their rows in gl_shader.c's rprog_defs. */

/* FBO state — scaled 3D scene */
static GLuint	pp_fbo;		/* render target (may be multisampled) */
static GLuint	pp_color_rb;	/* multisampled color renderbuffer (0 if no MSAA) */
static GLuint	pp_depth_rb;	/* multisampled depth/stencil renderbuffer (0 if no MSAA) */
static GLuint	pp_depth_tex;	/* non-MSAA depth/stencil texture, sampler-readable for Hi-Z (uhexen2-xd87) */
static GLuint	pp_resolve_fbo;	/* resolve target (non-multisampled, for shader blit) */
static GLuint	pp_color_tex;	/* resolved color texture */
static int	pp_width, pp_height;
static int	pp_samples;	/* MSAA sample count (0 or 1 = no MSAA) */
static qboolean	pp_fbo_failed;	/* true if FBO creation failed — don't retry every frame */
#ifdef USE_SDL_GPU
static unsigned long	pp_msaa_fbos;	/* MSAA scene FBOs built under -gpu (#340 P6d) */
#endif
static GLuint	pp_copyback_tex;/* fallback texture for copyback mode (no FBO) */
static int	pp_copyback_w, pp_copyback_h;

/* Soft-particle depth snapshot (uhexen2-mf9u).  Sprites need to read the
 * depth of the opaque scene behind them, but at sprite-draw time that depth
 * is the bound framebuffer's own attachment — sampling it is a rendering
 * feedback loop, undefined under the GL 4.3 spec.  Blit a private copy once,
 * after the opaque pass and before any translucency, and sample that.
 * Snapshotting there also makes the fade opaque-only by construction, which
 * is what it should be: a sprite ought to dissolve into the wall behind it,
 * not into whichever translucent entity happened to sort earlier. */
static GLuint	soft_depth_fbo;
static GLuint	soft_depth_tex;
static int	soft_depth_w, soft_depth_h;
static GLenum	soft_depth_fmt;		/* internal format the texture was built with */
static qboolean	soft_depth_valid;	/* captured successfully this frame */
/* This frame's copy is one sample of a multisampled depth buffer, made for the
 * coronas' occlusion test alone: right to a sample for a 16-tap fraction, not
 * for the soft particles' per-pixel fade (#1304 L6). */
static qboolean	soft_depth_resolved;

/* FBO state — native res for 2D composite */
static GLuint	pp_native_fbo;
static GLuint	pp_native_color_tex;
static GLuint	pp_native_depth_rb;
static int	pp_native_w, pp_native_h;
static GLenum	pp_native_fmt;		/* colour format the native FBO was built with */

/* Native bloom pyramid or the two equal-size diamond work surfaces. */
#define BLOOM_LEVELS 4
static GLuint	bloom_fbo[BLOOM_LEVELS];
static GLuint	bloom_tex[BLOOM_LEVELS];
static int	bloom_w[BLOOM_LEVELS], bloom_h[BLOOM_LEVELS];

/* Bloom shader programs */
static qboolean bloom_attempted, dof_attempted, exposure_attempted, ssr_attempted, sunshaft_attempted, proj_attempted;
static GLuint	bloom_bright_prog;	/* threshold extraction */
static GLuint	bloom_down_prog;	/* downsample 4-tap box */
static GLuint	bloom_up_prog;		/* upsample 3x3 tent + additive blend */

/* Bloom shader uniform locations */
static GLint	bloom_bright_loc_scene, bloom_down_loc_scene, bloom_up_loc_scene;

/* The bloom passes' one uniform block (engine/shaders/bloom.inc), replacing
 * the loose u_rcpframe / u_threshold the inline programs took (#450).  GL
 * binding point 6: 0 Hi-Z, 1/2 the shared vert/frag blocks, 3 SsaoParams,
 * 4 CullParams, 5 LcParams.  Assigned from C with glUniformBlockBinding,
 * since ES 3.00 cannot name a block binding in the shader. */
#define BLOOM_PARAMS_UBO_BINDING	6

typedef struct {
	float	p[4];	/* step, stage parameter, diamond mode (zero for native) */
	float	view[4];	/* diamond extraction: view origin and extent in texture UVs */
} bloom_params_t;

COMPILE_TIME_ASSERT(bloomparams_size, sizeof(bloom_params_t) == 32);
static GLuint	bloom_dummy_vao;		/* dummy VAO required for glDrawArrays in GL 4.3 core */

/* Depth of field (r_dof, GitHub #181).  Runs on every tier (desktop GL,
 * GLES3/WebGL2 and SDL_GPU -gpu).  The targets exist only while r_dof is on:
 *   dof_tex      the blurred scene, the scene's size and colour format
 *   dof_focus    the auto-focus distance, 1x1 R32F, ping-ponged per frame
 *                (allocated only when float_color_buffer is available;
 *                manual focus r_dof_focus > 0 still works without it)
 *   dof_depth    a 1x copy of the scene depth, under MSAA only (a
 *                multisampled renderbuffer cannot be sampled) */
static GLuint	dof_prog;
static GLint	dof_loc_scene, dof_loc_depth, dof_loc_focus;	/* PP_InitDofShader */
static GLuint	dof_vao;
static GLuint	dof_fbo, dof_tex;
static GLuint	dof_focus_fbo[2], dof_focus_tex[2];
static int	dof_focus_cur;
static double	dof_focus_time;		/* realtime of the last focus pass, 0 = snap */
static GLuint	dof_depth_fbo, dof_depth_tex;

/* DofParams (engine/shaders/sdof_frag.glsl), GL binding point 16: 0 Hi-Z,
 * 1/2 the shared blocks, 3 SsaoParams, 4 CullParams, 5 LcParams,
 * 6 BloomParams, 7 OitParams, 8/9 PpVert/PpParams, 10-15 gl_shader.h's.
 * Its own buffer, as bloom's (see PP_PushBloomParams). */
#define DOF_PARAMS_UBO_BINDING	16

typedef struct {
	float	p0[4];	/* za, zb, viewmodel cutoff, manual focus (0 = auto) */
	float	p1[4];	/* range, largest circle in pixels, far plane, unused */
	float	p2[4];	/* crosshair uv, focus ease, mode (0 blur, 1 focus) */
	float	p3[4];	/* the 3D view in uv: x0, y0, x1, y1 (bottom-up) */
} dof_params_t;

COMPILE_TIME_ASSERT(dofparams_size, sizeof(dof_params_t) == 64);
static dof_params_t	dof_params;
static GLuint		dof_ubo;

/* Auto exposure, r_hdr_irisadaptation (#1304 P1): engine/shaders/
 * sexposure_frag.glsl, run by PP_AutoExposure.  ExposureParams is GL binding
 * point 17, after DofParams' 16; its own buffer, as bloom's. */
#define AE_PARAMS_UBO_BINDING	17
#define AE_LUM_SIZE		64	/* the luminance target's side; sexposure_frag.glsl's */
#define AE_LEVELS		7	/* 64, 32, 16, 8, 4, 2, 1 */

typedef struct {
	float	p0[4];	/* mode, multiplier, min, max */
	float	p1[4];	/* dt, fade up, fade down, reset */
	float	p2[4];	/* the 3D view in uv: x0, y0, x1, y1 (bottom-up) */
} ae_params_t;

COMPILE_TIME_ASSERT(aeparams_size, sizeof(ae_params_t) == 48);
static ae_params_t	ae_params;
static GLuint		ae_prog, ae_ubo, ae_vao;
/* The log-luma pyramid, R32F: ae_tex[0] is AE_LUM_SIZE square, each level
 * half the last, ae_tex[AE_LEVELS - 1] one texel.  Then the exposure, two
 * 1x1 RGBA32F targets that swap each frame (exposure, mean log2 luma,
 * target): float32, because a frame's step at 0.1 per second and a high
 * frame rate is below half a float16 ulp at 2, and would round to nothing. */
static GLuint		ae_fbo[AE_LEVELS], ae_tex[AE_LEVELS];
static GLuint		ae_exp_fbo[2], ae_exp_tex[2];
static int		ae_cur;
static double		ae_time;	/* realtime of the last measured frame, 0 = none */
static const void	*ae_world;	/* the map it was measured on */
static qboolean		ae_failed;	/* targets refused: off until vid_restart */

/* Screen-space reflections, r_ssr (#200): engine/shaders/sssr_frag.glsl, run
 * by PP_SsrPass on the 3D scene before 2D HUD draws.  SsrParams is GL binding
 * point 18, after ExposureParams' 17; its own buffer, as exposure's. */
#define SSR_PARAMS_UBO_BINDING	18

typedef struct {
	float	p0[4];	/* za, zb, p00, p11 */
	float	p1[4];	/* strength, max_steps, max_dist, thickness */
	float	p2[4];	/* world_up_eye.xyz, slope_min */
	float	p3[4];	/* the 3D view in uv: x0, y0, x1, y1 (bottom-up) */
	float	p4[4];	/* vmcut, zfar, 0, 0 */
} ssr_params_t;

COMPILE_TIME_ASSERT(ssrparams_size, sizeof(ssr_params_t) == 80);
static ssr_params_t	ssr_params;
static GLuint		ssr_prog, ssr_ubo, ssr_vao;
static GLuint		ssr_fbo, ssr_tex;
static GLuint		ssr_depth_fbo, ssr_depth_tex;
static float		ssr_p00, ssr_p11;
static float		ssr_world_mv[16];
static qboolean		ssr_view_valid;

/* Crepuscular rays / sun shafts, r_sunshafts (#1304 P2):
 * engine/shaders/ssunshaft_frag.glsl, run by PP_SunShaftsPass on the 3D
 * scene before 2D HUD draws.  SunShaftParams is GL binding point 19, after
 * SsrParams' 18; its own buffer, as SSR's. */
#define SUNSHAFT_PARAMS_UBO_BINDING	19

typedef struct {
	float	p0[4];	/* sun_uv.x, sun_uv.y, aspect, pass (0=occ, 1=rays) */
	float	p1[4];	/* density, decay, weight, intensity * view_fade */
	float	p2[4];	/* color.r, color.g, color.b, samples */
	float	p3[4];	/* the 3D view in uv: x0, y0, x1, y1 (bottom-up) */
} sunshaft_params_t;

COMPILE_TIME_ASSERT(sunshaftparams_size, sizeof(sunshaft_params_t) == 64);
static sunshaft_params_t sunshaft_params;
static GLuint		sunshaft_prog, sunshaft_ubo, sunshaft_vao;
static GLuint		sunshaft_fbo, sunshaft_tex;
static GLuint		sunshaft_occ_fbo, sunshaft_occ_tex;
static GLuint		sunshaft_depth_tex;
static qboolean		sunshaft_view_valid;

/* Wide-FOV cubemap projections, r_projection 1..6 (#1304 P4):
 * engine/shaders/sprojection_frag.glsl, run by PP_ProjectionPass on the
 * 6-face cubemap captured at the camera origin.  ProjParams is GL binding
 * point 20, after SunShaftParams' 19. */
#define PROJ_PARAMS_UBO_BINDING	20

typedef struct {
	float	p0[4];	/* camera forward.xyz, mode (1..6) */
	float	p1[4];	/* camera right.xyz, ffov_deg */
	float	p2[4];	/* camera up.xyz, aspect */
	float	p3[4];	/* the 3D view in uv: x0, y0, x1, y1 (bottom-up) */
} proj_params_t;

COMPILE_TIME_ASSERT(projparams_size, sizeof(proj_params_t) == 64);
static proj_params_t	proj_params;
static GLuint		proj_prog, proj_ubo, proj_vao;
static GLuint		proj_fbo, proj_tex;
static GLuint		proj_cube_fbo, proj_cube_tex, proj_cube_depth;
static int		proj_cube_size;
static GLenum		proj_cube_fmt;
static GLuint		proj_prev_draw, proj_prev_read;
static qboolean		proj_capturing, proj_captured, proj_cube_failed;
static float		proj_fwd[3], proj_right[3], proj_up[3];

/* Shader state */
static GLuint	pp_program;
static GLint	pp_loc_scene;

/* The post-process program's parameters (#450).  They were sixteen loose
 * uniforms; now u_mvp is the PpVert block and the rest PpParams, in
 * engine/shaders/spp_{vert,frag}.glsl.  GL binding points 8 and 9 (0 Hi-Z,
 * 1/2 the shared blocks, 3 SsaoParams, 4 CullParams, 5 LcParams,
 * 6 BloomParams, 7 OitParams).
 *
 * pp_params is a SHADOW, written field by field where the glUniform calls
 * used to be and uploaded whole before each draw.  It persists between draws
 * on purpose: loose uniforms kept their last value per program, and the
 * native-resolution pass need not set lutmax with softemu disabled. Two own
 * buffers rather than the GL_Upload ring, because this runs on the ES tier,
 * where GL_Upload is a stub (see PP_PushBloomParams). */
#define PP_VERT_UBO_BINDING	8
#define PP_FRAG_UBO_BINDING	9
/* spp_frag's u_exposure: after scene 0, paletteLUT 1 and u_bloom 2. */
#define PP_EXPOSURE_UNIT	3

typedef struct {
	float	p0[4];	/* gamma, contrast, dither, lutmax */
	float	p1[4];	/* scale, waterwarp, time, fxaa_on */
	float	p2[4];	/* rcpFrame.xy, viewdelta.xy */
	float	p3[4];	/* motionblur, hdr_exposure, u_bloom_strength, js_overbright */
	GLint	i0[4];	/* softemu, autoexposure, postproc_mode, postproc_strength */
} pp_params_t;		/* 80 bytes, std140 */

COMPILE_TIME_ASSERT(ppparams_size, sizeof(pp_params_t) == 80);

static pp_params_t	pp_params;
static float		pp_vert_mvp[16];
static GLuint		pp_vert_ubo, pp_frag_ubo;

/* The contrast the shader applies: v_contrast clamped to Ironwail's 1..2
 * (gl_rmain.c: q_min(2.0f, q_max(1.0f, vid_contrast.value))).  Below 1 it
 * is identity, as upstream, not a darkening. */
static float PP_Contrast (void)
{
	float c = v_contrast.value;
	if (c < 1.0f) c = 1.0f;
	if (c > 2.0f) c = 2.0f;
	return c;
}
static GLint	pp_loc_paletteLUT;
static GLint	pp_loc_exposure;	/* spp_frag's u_exposure, unit PP_EXPOSURE_UNIT */
static GLint	pp_loc_bloom_tex;

/* Palette LUT state.  LUT_DIM^3 grid, RGBA8 -- see PP_UploadLUT for why the
 * colour is baked rather than looked up from a palette uniform, and why RGBA
 * and not RGB (rgba8 is an image-storable format; rgb8 is not, and the compute
 * builder writes into this same texture). */
/* The nearest-colour LUT is Ironwail's 128^3 (GitHub #80): at 32^3 the grid
 * quantised colour before the palette match even ran, a floor under every
 * metric.  The CPU builder that the ES / WebGL2 tier depends on searches a
 * sorted palette with an exact lower bound instead of all 255 entries, which
 * is what makes 128^3 affordable there (PP_BuildPaletteLUT_CPU).
 *
 * The colormap LUT (r_softemu 3) stays 32^3: its candidates depend on the
 * target's luma, so it has no such bound, and 128^3 would be 537M
 * evaluations.  The shader is told which grid it is reading (lutmax).
 * PP_LUT_DIM itself is in gl_postprocess.h, because the compute builder's
 * program row (gl_shader.c) pastes it into its LUT_DIM. */
#define PP_LUT_TEXELS	(PP_LUT_DIM * PP_LUT_DIM * PP_LUT_DIM)
#define PP_CMAP_DIM	32
#define PP_CMAP_TEXELS	(PP_CMAP_DIM * PP_CMAP_DIM * PP_CMAP_DIM)

/* Colour-distance functions the nearest-colour search can minimise, in
 * upstream's order -- r_softemu_metric indexes this directly, and the compute
 * variants are compiled with MODE set to it (Ironwail gl_shaders.c:379).
 * uhexen2-h8yy. */
typedef enum {
	SOFTEMU_METRIC_NAIVE     = 0,	/* Euclidean, straight on sRGB */
	SOFTEMU_METRIC_RIEMERSMA = 1,	/* compuphase.com/cmetric.htm, on linear RGB */
	SOFTEMU_METRIC_OKLAB     = 2,	/* bottosson.github.io/posts/oklab */
	SOFTEMU_METRIC_COUNT
} softemu_metric_t;

static GLuint	pp_palette_lut;		/* nearest-colour LUT (r_softemu 1/2) */
static GLuint	pp_colormap_lut;	/* via gfx/colormap.lmp (r_softemu 3) */
static qboolean	pp_lut_built;
/* Which metric pp_palette_lut currently holds.  COUNT is the "nothing valid
 * yet" sentinel, so the first PP_UpdatePaletteLUT always builds. */
static softemu_metric_t	pp_lut_metric = SOFTEMU_METRIC_COUNT;
static void PP_BuildPaletteLUT (void);

static qboolean	pp_initialized;
static qboolean	pp_active;		/* true when scene is being rendered to FBO this frame */
static qboolean	pp_native_active;	/* true when End3D transferred 3D → composite FBO; EndFrame skips warp/blur */
static float	pp_prev_yaw, pp_prev_pitch;	/* view angle tracking for motionblur delta */
static vec3_t	pp_prev_origin;			/* position tracking for motionblur delta */
static int	pp_saved_glwidth, pp_saved_glheight;	/* original viewport dims */
static float	pp_waterwarp_preview_end;	/* cl.time when waterwarp preview should end */

cvar_t	r_scale = {"r_scale", "1", CVAR_ARCHIVE};
cvar_t	r_softemu = {"r_softemu", "0", CVAR_ARCHIVE};
cvar_t	r_dither = {"r_dither", "0.5", CVAR_ARCHIVE};	/* dither strength (0-2), reduced to avoid AMD noise artifacts */
/* Ironwail's per-stage decomposition of r_softemu (uhexen2-a5nn.3).  Names,
 * defaults and archive flags are upstream's (Quake/gl_texmgr.c:41-45) so a
 * config means the same thing in both engines.  r_dither stays the master
 * strength and these scale it, exactly as upstream multiplies the two.
 *
 * The ladders are not identical and the mapping is written down in
 * R_SoftEmuParams below, because our r_softemu 0-3 is Off / Dithered / Banded
 * / Colormap and upstream's is OFF / FINE / COARSE / BANDED. */
cvar_t	r_softemu_dither_screen  = {"r_softemu_dither_screen",  "1.0", CVAR_ARCHIVE};
cvar_t	r_softemu_dither_texture = {"r_softemu_dither_texture", "1.0", CVAR_ARCHIVE};
/* -1 = follow the mode (on at r_softemu 3), 0 = never, > 0 = always. */
cvar_t	r_softemu_lightmap_banding = {"r_softemu_lightmap_banding", "-1", CVAR_ARCHIVE};
/* -1 = follow the mode (on at r_softemu 3), 0 = never, > 0 = always.  The one
 * softemu sub-cvar Ironwail puts in its menu. */
cvar_t	r_softemu_mdl_warp = {"r_softemu_mdl_warp", "-1", CVAR_ARCHIVE};
/* The 1997 span rasteriser's texture interpolation on world surfaces:
 * perspective-correct every 8 pixels, linear between (sworld_frag's SpanUV,
 * after D_DrawSpans8).  Its own switch, not a stage of r_softemu: the palette
 * look and this are independent, and either is wanted without the other.
 * Alias models already have theirs, r_softemu_mdl_warp.  GitHub #176. */
cvar_t	r_softemu_spans = {"r_softemu_spans", "0", CVAR_ARCHIVE};
/* Which colour-distance function the nearest-colour LUT minimises: -1 auto,
 * 0 naive RGB, 1 Riemersma, 2 OKLab.  Upstream's name, default and archive
 * flag (Ironwail gl_texmgr.c:41).  uhexen2-h8yy.
 *
 * APPLIES TO r_softemu 1 AND 2 ONLY.  Mode 3 resolves through gfx/colormap.lmp,
 * an authored table with no distance function anywhere in it -- see the essay
 * on PP_BuildColormapLUT -- so this changes nothing there.  The one exception
 * is a game with no colormap.lmp, where mode 3 falls back to the nearest-colour
 * table and the metric starts mattering again; PP_SelectMetric treats exactly
 * that case as upstream's BANDED.  PP_MetricChanged says so on the console
 * rather than let somebody set it under mode 3 and watch nothing happen. */
cvar_t	r_softemu_metric = {"r_softemu_metric", "-1", CVAR_ARCHIVE};

/*
===============
R_SoftEmuParams

The four floats the world fragment shader's u_softemu carries.  All zero at
r_softemu 0, which is the default, so a stock configuration reaches none of
the stages.

WHERE OUR LADDER AND UPSTREAM'S DIVERGE.  Ironwail runs OFF / FINE / COARSE /
BANDED; ours runs Off / Dithered / Banded / Colormap, and the names line up
badly.  What matters is which of upstream's shader variants each of ours
corresponds to:

  r_softemu 1 "Dithered" ~ FINE   -- screen-space dither, and upstream does it
                                     in the POSTPROCESS pass, not in the world
                                     shader.  So nothing here is live; the
                                     scale still applies, in GL_PostProcess.
  r_softemu 2 "Banded"   ~ COARSE -- upstream's DITHER == 1: luxel-snapped
                                     lightmap UVs, a negative LOD bias, and
                                     the two-noise texture dither.
  r_softemu 3 "Colormap" ~ BANDED -- upstream's DITHER >= 2: the same snap and
                                     a harder LOD bias, the lightmap quantised
                                     to 64 levels, and NO dithering at all.
                                     Ours additionally routes the result
                                     through gfx/colormap.lmp downstream,
                                     which upstream has no equivalent for.

NOISESCALE is upstream's 9/255 (Quake/gl_rmain.c), the amplitude one dither
step covers at 8 bits.
===============
*/
void R_SoftEmuParams (float out[4])
{
	static const float NOISESCALE = 9.0f / 255.0f;
	const int	mode = r_softemu.integer;
	float		noise;
	qboolean	banding;

	out[0] = out[1] = out[2] = out[3] = 0.0f;

	/* -1, the shipped value, means "follow the mode"; 0 never, > 0 always.
	 * "Always" has to raise the live flag too, or the banded lightmap would
	 * be sampled off the luxel grid and read as a posterised gradient. */
	banding = (r_softemu_lightmap_banding.value < 0.0f)
		? (mode == 3)
		: (r_softemu_lightmap_banding.value > 0.0f);

	if (mode < 2 && !banding)
		return;

	out[3] = 1.0f;
	out[1] = banding ? 1.0f : 0.0f;

	/* Upstream's BANDED variant carries no noise: the point of it is the
	 * bands.  Dithering them back out again would undo the mode. */
	if (mode == 2 && !banding)
	{
		noise = NOISESCALE * r_dither.value;
		out[0] = noise * r_softemu_dither_texture.value;
		out[2] = noise * r_softemu_dither_screen.value;
		if (out[0] < 0.0f) out[0] = 0.0f;
		if (out[2] < 0.0f) out[2] = 0.0f;
	}
}

/*
===============
R_SoftEmuMdlWarp

Whether alias models draw with affine (non-perspective-correct) texture
mapping this frame.

Upstream's ladder, translated (Ironwail r_alias.c:327-339): under its BANDED
mode any nonzero value turns it on, so the shipped -1 does; under anything
else it takes an explicitly positive one.  Ours is the same test against our
own top mode -- see R_SoftEmuParams for why r_softemu 3 is the one that
corresponds.  uhexen2-ktjv.
===============
*/
qboolean R_SoftEmuMdlWarp (void)
{
	if (r_softemu.integer == 3)
		return r_softemu_mdl_warp.value != 0.0f;
	return r_softemu_mdl_warp.value > 0.0f;
}
cvar_t	r_hdr = {"r_hdr", "0", CVAR_ARCHIVE};		/* 0=off, 1=ACES tonemap */
cvar_t	r_hdr_exposure = {"r_hdr_exposure", "1.0", CVAR_ARCHIVE};
/* Auto exposure, FTEQW's r_hdr_irisadaptation and its tuning, at FTEQW's
 * defaults (renderer.c), under r_hdr only (#1304 P1):
 *   r_hdr_irisadaptation             0 off, 1 on
 *   r_hdr_irisadaptation_multiplier  the exposure a frame of geometric-mean
 *                                    luminance 0.04 asks for (exposure.inc)
 *   r_hdr_irisadaptation_minvalue    the exposure it never goes below
 *   r_hdr_irisadaptation_maxvalue    ... or above
 *   r_hdr_irisadaptation_fade_up     exposure per second it gains in the dark
 *   r_hdr_irisadaptation_fade_down   exposure per second it loses in the light
 * The result multiplies the 3D scene before the tonemap, on top of
 * r_hdr_exposure.  gl_exposure_math.h and exposure.inc have the arithmetic. */
cvar_t	r_hdr_irisadaptation = {"r_hdr_irisadaptation", "0", CVAR_ARCHIVE};
cvar_t	r_hdr_irisadaptation_multiplier = {"r_hdr_irisadaptation_multiplier", "2", CVAR_ARCHIVE};
cvar_t	r_hdr_irisadaptation_minvalue = {"r_hdr_irisadaptation_minvalue", "0.5", CVAR_ARCHIVE};
cvar_t	r_hdr_irisadaptation_maxvalue = {"r_hdr_irisadaptation_maxvalue", "4", CVAR_ARCHIVE};
cvar_t	r_hdr_irisadaptation_fade_down = {"r_hdr_irisadaptation_fade_down", "0.5", CVAR_ARCHIVE};
cvar_t	r_hdr_irisadaptation_fade_up = {"r_hdr_irisadaptation_fade_up", "0.1", CVAR_ARCHIVE};
/* 0 off, 1 weighted blended OIT, 2 moment-based OIT (GitHub #87; falls
 * back to 1 where the moment targets cannot be built). */
cvar_t	r_oit = {"r_oit", "0", CVAR_ARCHIVE};
cvar_t	r_bloom = {"r_bloom", "0", CVAR_ARCHIVE};		/* bloom post-process */
cvar_t	r_bloom_intensity = {"r_bloom_intensity", "1.0", CVAR_ARCHIVE};	/* bloom glow strength */
cvar_t	r_bloom_threshold = {"r_bloom_threshold", "1.0", CVAR_ARCHIVE};	/* luminance threshold */

/* Keep the two profiles independent: in particular, the native gamma
 * slider has the opposite direction and cannot hold values above 1. */
cvar_t	r_js_display = {"r_js_display", "0", CVAR_ARCHIVE};
cvar_t	waterscreendeform = {"waterscreendeform", "2", CVAR_ARCHIVE};
static cvar_t	gl_gamma_level = {"gl_gamma_level", "1", CVAR_ARCHIVE};
static cvar_t	gl_contrast_level = {"gl_contrast_level", "1", CVAR_ARCHIVE};
static cvar_t	gl_overbright_level = {"gl_overbright_level", "10", CVAR_ARCHIVE};
static cvar_t	gl_bloom = {"gl_bloom", "1", CVAR_ARCHIVE};
static cvar_t	gl_bloom_alpha = {"gl_bloom_alpha", "0.24", CVAR_ARCHIVE};
static cvar_t	gl_bloom_intensity = {"gl_bloom_intensity", "1.1", CVAR_ARCHIVE};
static cvar_t	gl_bloom_darken = {"gl_bloom_darken", "3", CVAR_ARCHIVE};
static cvar_t	gl_bloom_diamond_size = {"gl_bloom_diamond_size", "8", CVAR_ARCHIVE};
static cvar_t	gl_bloom_sample_size = {"gl_bloom_sample_size", "256", CVAR_ARCHIVE};
static cvar_t	gl_bloom_fast_sample = {"gl_bloom_fast_sample", "0", CVAR_ARCHIVE};
static qboolean	pp_js_display;	/* latched with the FBO layout at BeginFrame */

/* Depth of field (GitHub #181), every tier (desktop GL, GLES3/WebGL2 and
 * SDL_GPU -gpu; auto-focus r_dof_focus 0 needs float_color_buffer, while
 * manual focus r_dof_focus > 0 works without it).
 *   r_dof           0 off, 1 on
 *   r_dof_focus     focus distance in world units; 0 = auto, the depth under
 *                   the crosshair, eased over about 0.1 s (DOF_FOCUS_TAU)
 *   r_dof_range     units either side of the focus over which the blur grows
 *                   from none to full
 *   r_dof_strength  the full blur's radius, in 1% of the view height (0..4)
 * The viewmodel stays sharp.  gl_dof_math.h has the arithmetic. */
cvar_t	r_dof = {"r_dof", "0", CVAR_ARCHIVE};
cvar_t	r_dof_focus = {"r_dof_focus", "0", CVAR_ARCHIVE};
cvar_t	r_dof_range = {"r_dof_range", "512", CVAR_ARCHIVE};
cvar_t	r_dof_strength = {"r_dof_strength", "1", CVAR_ARCHIVE};
/* Screen-space reflections (r_ssr, GitHub #200).  Off by default so the
 * vanilla look is unchanged.  Raymarches upward-facing floor and water
 * reflections from the scene colour and depth targets. */
cvar_t	r_ssr = {"r_ssr", "0", CVAR_ARCHIVE};
static cvar_t	r_ssr_strength = {"r_ssr_strength", "0.6", CVAR_ARCHIVE};
static cvar_t	r_ssr_maxsteps = {"r_ssr_maxsteps", "32", CVAR_ARCHIVE};
static cvar_t	r_ssr_maxdist = {"r_ssr_maxdist", "512", CVAR_ARCHIVE};
static cvar_t	r_ssr_thickness = {"r_ssr_thickness", "16", CVAR_ARCHIVE};
static cvar_t	r_ssr_slope = {"r_ssr_slope", "0.85", CVAR_ARCHIVE};
/* Crepuscular rays / sun shafts (r_sunshafts, GitHub #1304 P2).  Off by
 * default so the vanilla look is unchanged.  Uses the scene sky stencil mask
 * and FTEQW's radial light-scattering blur from the map's sun direction (or
 * r_sunshafts_dir / FTEQW's 0.2 0.5 0.8 fallback). */
cvar_t	r_sunshafts = {"r_sunshafts", "0", CVAR_ARCHIVE};
static cvar_t	r_sunshafts_intensity = {"r_sunshafts_intensity", "0.75", CVAR_ARCHIVE};
static cvar_t	r_sunshafts_decay = {"r_sunshafts_decay", "0.94", CVAR_ARCHIVE};
static cvar_t	r_sunshafts_density = {"r_sunshafts_density", "0.85", CVAR_ARCHIVE};
static cvar_t	r_sunshafts_weight = {"r_sunshafts_weight", "0.20", CVAR_ARCHIVE};
static cvar_t	r_sunshafts_samples = {"r_sunshafts_samples", "48", CVAR_ARCHIVE};
static cvar_t	r_sunshafts_dir = {"r_sunshafts_dir", "", CVAR_ARCHIVE};
static cvar_t	r_sunshafts_color = {"r_sunshafts_color", "", CVAR_ARCHIVE};
/* Wide-FOV cubemap projections (r_projection 1..6 + ffov, GitHub #1304 P4).
 * 0 = regular rectilinear perspective (default, zero overhead).
 * 1 = stereographic, 2 = fisheye, 3 = panoramic, 4 = LAEA,
 * 5 = equirectangular, 6 = panini. */
cvar_t	r_projection = {"r_projection", "0", CVAR_ARCHIVE};
cvar_t	ffov = {"ffov", "120", CVAR_ARCHIVE};
static cvar_t	r_projection_size = {"r_projection_size", "512", CVAR_ARCHIVE};
/* Soft particles (uhexen2-mf9u).  Default off until it has been looked at on
 * real hardware; costs one full-res depth blit per frame plus a depth fetch
 * per sprite fragment when on.
 *
 * The scale is the fade distance in world units, and 8 is a measured choice,
 * not a guess.  sm_expld.spr — the sprite the original report came in about —
 * is 48 units across and detonates centred on the impact surface, so the fade
 * distance trades artifact removal against washing the sprite out.  Compared
 * headless on demo1 (Necromancer, raven staff, explosions on the plinth): 24
 * dissolves most of the flame and visibly drains the explosion; 8 removes the
 * hard rectangular cut while leaving the flame at close to full brightness. */
cvar_t	r_softparticles = {"r_softparticles", "0", CVAR_ARCHIVE};
cvar_t	r_softparticles_scale = {"r_softparticles_scale", "8", CVAR_ARCHIVE};
/* Test hook: the clock the screen warp's phase reads (#340 P4c).  -1, the
 * default, is realtime, which a pause does not stop, so no two runs catch the
 * warp at one phase; >= 0 holds it at that many seconds, which is what lets
 * tools/sweep-warp-gpu.steps compare GL and -gpu frame by frame.  Not
 * archived: a config left frozen would stop the warp for good. */
cvar_t	r_pp_time = {"r_pp_time", "-1", CVAR_NONE};

static float PP_Time (void)
{
	return (r_pp_time.value >= 0.0f) ? r_pp_time.value : (float)realtime;
}

/* r_hdr wants RGBA16F colour attachments, which are core on the desktop tier
 * but need EXT_color_buffer_float on ES/WebGL2.  Without it the FBO comes back
 * incomplete and the whole post-process chain falls over, so read the cvar
 * through here rather than directly.  d2c46f078. */
static qboolean PP_HDRActive (void)
{
	return r_hdr.integer && gl_renderer_caps.float_color_buffer;
}

/* ------------------------------------------------------------------ */
/* Order-Independent Transparency (McGuire & Bavoil WBOIT)            */
/* ------------------------------------------------------------------ */

extern cvar_t	vid_config_fsaa;	/* MSAA sample count (drives the GL context) */
extern cvar_t	vid_fsaamode;		/* per-sample shading fraction, uhexen2-a5nn.27 */

static GLuint	oit_accum_tex;		/* RGBA16F accumulation */
static GLuint	oit_revealage_tex;	/* RGBA16F revealage (.r used) */
static GLuint	oit_fbo;		/* MRT FBO sharing scene depth/stencil */
static GLuint	oit_resolve_prog;	/* fullscreen resolve shader (sampler2D) */
static GLuint	oit_resolve_prog_msaa;	/* per-sample resolve (sampler2DMS) */
static GLuint	oit_resolve_vao;	/* dummy VAO required for glDrawArrays
					 * in GL 4.3 core profile — without one
					 * bound, the resolve draw was a silent
					 * GL_INVALID_OPERATION and the entire OIT
					 * composite was being discarded. */
static GLint	oit_resolve_loc_accum;
static GLint	oit_resolve_loc_reveal;
static GLint	oit_resolve_msaa_loc_accum;
static GLint	oit_resolve_msaa_loc_reveal;
static int	oit_samples;		/* >1 when accum/revealage are multisampled */
static int	oit_width, oit_height;
static qboolean	oit_available;		/* scene attachments are ready */
static int	oit_built_mode;		/* 0 none, 1 WBOIT only, 2 WBOIT + MBOIT (#2075) */
static qboolean	oit_resolve_attempted;
static qboolean	oit_in_pass;		/* true between Begin/EndTranslucency */
/* Moment-based OIT (r_oit 2, GitHub #87).  The moment pass accumulates b0 and
 * four power moments of depth into these; the composite pass then re-draws
 * the translucents into oit_accum_tex, weighted by the transmittance
 * reconstructed from them, and the ordinary resolve composites the result.
 * 32-bit float: the moments of a deep stack lose everything in fp16. */
static GLuint	mboit_b0_tex;		/* R32F  absorbance sum */
static GLuint	mboit_mom_tex;		/* RGBA32F  depth moments */
static GLuint	mboit_fbo;
static qboolean	mboit_available;
static int	mboit_pass;		/* 0 none, 1 moments, 2 composite */
#ifdef USE_SDL_GPU
/* OIT under MSAA on -gpu (#340 P6e).  SDL_GPU samples no multisampled
 * texture, so GL's per-sample composite (sampler2DMS + gl_SampleID) and its
 * moment reads have no -gpu arm.  Instead the four targets are multisampled
 * renderbuffers, which share the scene's multisampled depth as GL's textures
 * do, and each is resolved (rg_target.c's RESOLVE_AND_STORE, P6d) into the
 * 1x texture of the same name before anything reads it: b0 and the moments
 * before the composite pass, accum and revealage before the resolve.  The
 * readers then take the 1x path unchanged.  Where GL composites each sample
 * against its own opaque sample, this composites the pixel's average against
 * each, and where GL's moment reads take sample 0 these take the average:
 * the two differ only at pixels a translucent edge covers in part.
 * Indexed OIT_RB_*. */
enum { OIT_RB_ACCUM, OIT_RB_REVEAL, OIT_RB_B0, OIT_RB_MOM, OIT_NUM_RB };
static GLuint	oit_ms_rb[OIT_NUM_RB];	/* the multisampled target */
static GLuint	oit_rd_fbo[OIT_NUM_RB];	/* it alone: the resolve's read side */
static GLuint	oit_rs_fbo[OIT_NUM_RB];	/* its 1x texture alone: the draw side */
static qboolean	oit_gpu_resolve;	/* the above are in use */
static unsigned long	oit_gpu_resolves, oit_gpu_resolves_declined;
#endif

/* OIT resolve shaders: engine/shaders/soit_resolve_vert.glsl,
 * soit_resolve_frag.glsl and the desktop-only soit_resolve_msaa_frag.glsl,
 * built as RPROG_OIT_RESOLVE(_MSAA) (#450).  The MSAA variant uses sampler2DMS and
 * gl_SampleID, which are GLSL ES 3.10, and glTexImage2DMultisample_fp is a
 * no-op on the ES tier, so oit_samples never exceeds 1 there and that program
 * is never built on ES (OIT_InitShader).
 *
 * u_mboit, the loose int that said whether TexReveal holds MBOIT's b0 (#87),
 * is now the OitParams block (oit_resolve.inc), GL binding point 7: 0 Hi-Z,
 * 1/2 the shared blocks, 3 SsaoParams, 4 CullParams, 5 LcParams,
 * 6 BloomParams.  Like BloomParams it lives in its own buffer, not the
 * GL_Upload ring, because the resolve runs on the ES tier, where GL_Upload is
 * a stub. */
#define OIT_PARAMS_UBO_BINDING	7

typedef struct {
	GLint	p[4];	/* x: MBOIT (1) or WBOIT (0) */
} oit_params_t;

COMPILE_TIME_ASSERT(oitparams_size, sizeof(oit_params_t) == 16);

static GLuint	oit_ubo;
/* What the resolve uploads: oit_ubo's contents on GL, the registered mirror
 * under -gpu (#340 P6a). */
static oit_params_t	oit_params;

/* ------------------------------------------------------------------ */
/* Bloom post-process shaders                                          */
/* ------------------------------------------------------------------ */

/* engine/shaders/sbloom_vert.glsl and sbloom_{bright,down,up}_frag.glsl
 * (#450), built as RPROG_BLOOM_*.  They carry no #version: PP_VERT_HEADER /
 * PP_FRAG_HEADER go in as a separate chunk, so one file serves both tiers. */

/* ------------------------------------------------------------------ */

/* Everywhere the chain asks "is native bloom on", it asks this. Under -gpu since
 * #340 P4e: the passes are R_DrawArrays's bufferless draws and BloomParams
 * is a registered mirror. */
static qboolean PP_BloomOn (void)
{
	return !pp_js_display && r_bloom.integer != 0;
}

/* Every "is DOF on" asks this.  r_dof first, so at r_dof 0 each ask is one
 * integer test and nothing else is touched. */
static qboolean PP_DofOn (void)
{
	return r_dof.integer != 0 && dof_prog != 0;
}

/* Every "is SSR on" asks this.  r_ssr first, so at r_ssr 0 nothing is touched. */
static qboolean PP_SsrOn (void)
{
	return r_ssr.integer != 0 && ssr_prog != 0;
}

/* Every "is sun shafts on" asks this.  r_sunshafts first, so at 0 nothing is touched. */
static qboolean PP_SunShaftsOn (void)
{
	return r_sunshafts.integer != 0 && sunshaft_prog != 0 && have_stencil;
}

qboolean GL_PostProcess_SunShaftsOn (void)
{
	return pp_active && PP_SunShaftsOn ();
}

/* Every "is wide-FOV projection on" asks this.  r_projection first, so at 0
 * nothing is touched. */
static qboolean PP_ProjectionOn (void)
{
	return PROJ_ClampMode (r_projection.integer) != PROJ_RECTILINEAR && proj_prog != 0;
}

qboolean GL_PostProcess_ProjectionActive (void)
{
	return pp_active && PP_ProjectionOn ();
}

qboolean GL_PostProcess_ProjectionCapturing (void)
{
	return proj_capturing;
}

int GL_PostProcess_ProjectionSize (void)
{
	return proj_cube_size;
}

/* Configurable post-process shader (#1304 P3): built-in preset name or
 * shaders/postproc/<name>.pp descriptor file.  Empty string = off (vanilla). */
static cvar_t	r_postprocshader = {"r_postprocshader", "", CVAR_ARCHIVE};
static cvar_t	r_postprocshader_strength = {"r_postprocshader_strength", "1", CVAR_ARCHIVE};
static pp_shader_preset_t pp_custom_preset;
static qboolean	pp_custom_dirty = true;

static void PP_ResolvePostProcShader (void)
{
	const char *name = r_postprocshader.string;

	pp_custom_dirty = false;
	pp_custom_preset.mode = PP_SHADER_NONE;
	pp_custom_preset.strength = 1.0f;
	pp_custom_preset.has_strength = 0;

	if (PP_ShaderIsExplicitOff (name))
		return;

	pp_custom_preset.mode = PP_ShaderLookup (name);
	if (pp_custom_preset.mode != PP_SHADER_NONE)
		return;

	if (PP_ShaderValidRelName (name))
	{
		char	path[128];
		char	buf[4096];
		fshandle_t fh;
		long	sz;
		const char *trimmed;
		size_t	tlen;

		PP_ShaderTrim (name, &trimmed, &tlen);
		q_snprintf (path, sizeof(path), "shaders/postproc/%.*s.pp", (int)tlen, trimmed);
		sz = FS_OpenFileHandle_Silent (path, &fh, NULL);
		if (sz > 0)
		{
			size_t nread = (size_t)sz < sizeof(buf) - 1 ? (size_t)sz : sizeof(buf) - 1;
			size_t got = FS_fread (buf, 1, nread, &fh);
			FS_fclose (&fh);
			buf[got] = '\0';
			if (PP_ShaderParsePreset (buf, &pp_custom_preset))
				return;
			Con_Printf ("r_postprocshader: invalid preset '%s'\n", path);
			return;
		}
		if (sz == 0)
			FS_fclose (&fh);
	}

	Con_Printf ("r_postprocshader: unknown shader '%s' (run r_postprocshader_list)\n", name);
}

static void PP_PostProcShaderChanged (cvar_t *var)
{
	(void)var;
	pp_custom_dirty = true;
}

static qboolean PP_PostProcShaderActive (void)
{
	float s;

	if (pp_custom_dirty)
		PP_ResolvePostProcShader ();
	if (pp_custom_preset.mode == PP_SHADER_NONE)
		return false;
	s = pp_custom_preset.has_strength ? pp_custom_preset.strength : r_postprocshader_strength.value;
	return PP_ShaderPackStrength (s) > 0;
}

static void PP_PostProcShaderList_f (void)
{
	int i;

	if (pp_custom_dirty)
		PP_ResolvePostProcShader ();
	Con_Printf ("r_postprocshader presets:\n");
	for (i = 1; i < PP_SHADER_COUNT; i++)
		Con_Printf ("  %2d: %s\n", i, PP_ShaderCanonicalName ((pp_shader_id_t)i));
	Con_Printf ("Active: %s (strength %.2f, cvar='%s')\n",
		    PP_ShaderCanonicalName (pp_custom_preset.mode),
		    PP_ShaderClampStrength (pp_custom_preset.has_strength
					    ? pp_custom_preset.strength
					    : r_postprocshader_strength.value),
		    r_postprocshader.string);
}

static void PP_PostProcShaderReload_f (void)
{
	pp_custom_dirty = true;
	PP_ResolvePostProcShader ();
	Con_Printf ("r_postprocshader: active '%s'\n", PP_ShaderCanonicalName (pp_custom_preset.mode));
}

static qboolean PP_NeedsPostProcess (void)
{
	if (!pp_initialized)
		return false;
#ifdef USE_SDL_GPU
	/* Framebuffer 0 under -gpu is single-sample (rg_frame.c): MSAA is the
	 * chain's multisampled scene FBO and its resolve, the chain otherwise
	 * the identity (#340 P6d, Q5).  GL's framebuffer 0 is single-sample
	 * too (no window MSAA), and there vid_fsaa acts only while something
	 * else raises the chain; -gpu antialiases whenever it is asked. */
	if (R_GPU () && PP_SceneSamples () > 1)
		return true;
#endif
	if (pp_js_display)
	{
		/* Projection alone needs no FBO. In particular, don't switch on
		 * MSAA just by selecting a neutral display ramp. */
		if (gl_gamma_level.value != 1 || gl_contrast_level.value != 1 ||
		    gl_overbright_level.value > 10 || (gl_bloom.integer && gl_bloom_alpha.value > 0))
			return true;
	}
	else
	{
		if (v_gamma.value != 1.0f || PP_Contrast () != 1.0f)
			return true;
		if (r_waterwarp.value > 0)
			return true;
	}
	if (r_scale.value < 1.0f)
		return true;
	if (r_softemu.value > 0)
		return true;
	if (gl_fxaa.value > 0)
		return true;
	if (Cvar_VariableValue("r_motionblur") > 0)
		return true;
	if (PP_HDRActive())
		return true;
	/* OIT's accum/revealage FBO is built as a sibling of the scene FBO
	 * in PP_CreateFBO and shares its depth/stencil attachment, so the
	 * postprocess pipeline must be up for any WBOIT to happen.  Without
	 * this, setting r_oit 1 at runtime left OIT_Active() false because
	 * oit_fbo was never created — and the user had to enable an
	 * unrelated effect (FXAA, HDR, …) to "wake" the pipeline. */
	if (r_oit.integer)
		return true;
	if (PP_BloomOn ())
		return true;
	if (PP_DofOn ())
		return true;
	if (PP_PostProcShaderActive ())
		return true;
	/* SSAO snapshots and composites into the scene FBO, so like OIT it has
	 * to raise the chain itself: without this r_ssao 1 on a default config
	 * (gamma 1, nothing else on) drew nothing at all (#539).  What the chain
	 * brings -- the scene FBO at vid_fsaa samples (4 by default, so MSAA
	 * edges), its resolve and present blits, Hi-Z and soft particles off on
	 * the MSAA path -- then lands on r_ssao users alone.  Not on a driver
	 * whose FBO failed: the copyback fallback has no scene FBO, SSAO could
	 * not run, and the copy would be all cost. */
	if (!pp_fbo_failed && R_SSAO_WantsSceneFBO ())
		return true;
	if (PP_SsrOn ())
		return true;
	if (PP_SunShaftsOn ())
		return true;
	if (PP_ProjectionOn ())
		return true;
	return false;
}

/* ------------------------------------------------------------------ */
/* FBO management                                                      */
/* ------------------------------------------------------------------ */

static void PP_DeleteBloomFBOs (void);	/* forward decl to avoid implicit declaration */
static void PP_DeleteDofFBOs (void);
static void PP_DeleteSsrFBOs (void);
static void PP_DeleteSunShaftFBOs (void);
static void PP_DeleteProjectionFBOs (void);
static void PP_DeleteProjectionCube (void);

/* r_hdr changes the FBO colour format and r_bloom decides whether the
 * pyramid exists at all, but the per-frame gate only rebuilds on a size
 * change -- so a runtime toggle used to do nothing until vid_restart.
 * The callbacks can fire mid-frame from the console or the menu, so they
 * only raise a flag; PP_BeginFrame does the reallocation at the same safe
 * point the size-change rebuild already uses.  uhexen2-3p6p. */
static qboolean	pp_rebuild_pending;

static void PP_FormatChanged (cvar_t *var)
{
	if ((var == &gl_bloom && !r_js_display.integer) || (var == &r_bloom && r_js_display.integer))
		return;
	pp_rebuild_pending = true;
}


static void PP_DeleteFBO (void)
{
	if (pp_color_tex)   { R_DeleteTextures (1, &pp_color_tex); pp_color_tex = 0; }
	if (pp_color_rb)    { R_DeleteRenderbuffers(1, &pp_color_rb); pp_color_rb = 0; }
	if (pp_depth_rb)    { R_DeleteRenderbuffers(1, &pp_depth_rb); pp_depth_rb = 0; }
	if (pp_depth_tex)   { R_DeleteTextures (1, &pp_depth_tex); pp_depth_tex = 0; }
	if (pp_resolve_fbo) { R_DeleteFramebuffers(1, &pp_resolve_fbo); pp_resolve_fbo = 0; }
	if (pp_fbo)         { R_DeleteFramebuffers(1, &pp_fbo); pp_fbo = 0; }
	PP_DeleteBloomFBOs();
	PP_DeleteDofFBOs();
	PP_DeleteSsrFBOs();
	PP_DeleteSunShaftFBOs();
	PP_DeleteProjectionFBOs();
	pp_width = pp_height = pp_samples = 0;
}

static void PP_DeleteNativeFBO (void)
{
	if (pp_native_color_tex) { R_DeleteTextures (1, &pp_native_color_tex); pp_native_color_tex = 0; }
	if (pp_native_depth_rb)  { R_DeleteRenderbuffers(1, &pp_native_depth_rb); pp_native_depth_rb = 0; }
	if (pp_native_fbo)       { R_DeleteFramebuffers(1, &pp_native_fbo); pp_native_fbo = 0; }
	pp_native_w = pp_native_h = 0;
	pp_native_fmt = 0;
}

static void PP_DeleteBloomFBOs (void)
{
	int i;
	for (i = 0; i < BLOOM_LEVELS; i++) {
		if (bloom_tex[i]) { R_DeleteTextures (1, &bloom_tex[i]); bloom_tex[i] = 0; }
		if (bloom_fbo[i]) { R_DeleteFramebuffers(1, &bloom_fbo[i]); bloom_fbo[i] = 0; }
		bloom_w[i] = bloom_h[i] = 0;
	}
}

static qboolean PP_CreateNativeFBO (int width, int height)
{
	GLenum status;

	/* Size alone is not enough: r_hdr selects the colour format, so a
	 * runtime toggle must reallocate even at an unchanged resolution.
	 * uhexen2-3p6p. */
	if (width == pp_native_w && height == pp_native_h && pp_native_fbo &&
	    pp_native_fmt == (GLenum)(PP_HDRActive() ? GL_RGBA16F : GL_RGBA8))
		return true;	/* already correct size and format */

	PP_DeleteNativeFBO();

	{
	GLenum native_fmt = PP_HDRActive() ? GL_RGBA16F : GL_RGBA8;
	GLenum native_type = PP_HDRActive() ? GL_FLOAT : GL_UNSIGNED_BYTE;
	R_GenTextures(1, &pp_native_color_tex);
	R_BindTextureForEdit (GL_TEXTURE_2D, pp_native_color_tex);
	R_TexImage2D(GL_TEXTURE_2D, pp_native_color_tex, 0, native_fmt, width, height,
			GL_RGBA, native_type, NULL);
	R_TexSetFilter(GL_TEXTURE_2D, pp_native_color_tex, GL_NEAREST, GL_NEAREST);
	R_TexSetWrap(GL_TEXTURE_2D, pp_native_color_tex, GL_CLAMP_TO_EDGE);
	R_BindTextureForEdit (GL_TEXTURE_2D, 0);

	R_GenRenderbuffers(1, &pp_native_depth_rb);
	R_BindRenderbuffer(GL_RENDERBUFFER, pp_native_depth_rb);
	R_RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, width, height);
	R_BindRenderbuffer(GL_RENDERBUFFER, 0);

	R_GenFramebuffers(1, &pp_native_fbo);
	R_BindFramebuffer(GL_FRAMEBUFFER, pp_native_fbo);
	R_FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
			       GL_TEXTURE_2D, pp_native_color_tex, 0);
	R_FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
				  GL_RENDERBUFFER, pp_native_depth_rb);

	status = R_CheckFramebufferStatus(GL_FRAMEBUFFER);
	R_BindFramebuffer(GL_FRAMEBUFFER, 0);

	if (status != GL_FRAMEBUFFER_COMPLETE)
	{
		PP_DeleteNativeFBO();
		return false;
	}

	pp_native_w = width;
	pp_native_h = height;
	pp_native_fmt = native_fmt;
	}  /* end native_fmt scope */
	return true;
}

/* Forward declaration — OIT FBO created after scene FBO */
static qboolean OIT_CreateFBO (int width, int height, GLuint depth_stencil_rb, GLuint depth_stencil_tex, int samples);
static void OIT_DeleteFBO (void);

static qboolean PP_AllocateBloomTargets (int count, qboolean hdr)
{
	GLenum color_fmt = hdr ? GL_RGBA16F : GL_RGBA8;
	GLenum color_type = hdr ? GL_FLOAT : GL_UNSIGNED_BYTE;
	GLenum status;
	int i;

	for (i = 0; i < count; i++)
	{
		/* Bloom texture */
		R_GenTextures(1, &bloom_tex[i]);
		R_BindTextureForEdit (GL_TEXTURE_2D, bloom_tex[i]);
		R_TexImage2D(GL_TEXTURE_2D, bloom_tex[i], 0, color_fmt, bloom_w[i], bloom_h[i],
				GL_RGBA, color_type, NULL);
		R_TexSetFilter(GL_TEXTURE_2D, bloom_tex[i], GL_LINEAR, GL_LINEAR);
		R_TexSetWrap(GL_TEXTURE_2D, bloom_tex[i], GL_CLAMP_TO_EDGE);
		R_BindTextureForEdit (GL_TEXTURE_2D, 0);

		/* Bloom FBO */
		R_GenFramebuffers(1, &bloom_fbo[i]);
		R_BindFramebuffer(GL_FRAMEBUFFER, bloom_fbo[i]);
		R_FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
				       GL_TEXTURE_2D, bloom_tex[i], 0);

		status = R_CheckFramebufferStatus(GL_FRAMEBUFFER);
		R_BindFramebuffer(GL_FRAMEBUFFER, 0);

		if (status != GL_FRAMEBUFFER_COMPLETE)
		{
			Con_DPrintf("Bloom: FBO %d incomplete (status 0x%x, %dx%d)\n",
				    i, status, bloom_w[i], bloom_h[i]);
			PP_DeleteBloomFBOs();
			return false;
		}
	}

	return true;
}

static qboolean PP_CreateBloomFBOs (int width, int height)
{
	int i;

	PP_DeleteBloomFBOs ();
	if (!PP_BloomOn ())
		return true;
	for (i = 0; i < BLOOM_LEVELS; i++)
	{
		bloom_w[i] = (width >> (i + 1)) > 1 ? (width >> (i + 1)) : 1;
		bloom_h[i] = (height >> (i + 1)) > 1 ? (height >> (i + 1)) : 1;
	}
	return PP_AllocateBloomTargets (BLOOM_LEVELS, PP_HDRActive ());
}

static void PP_DeleteDofFBOs (void)
{
	int i;

	if (dof_tex)       { R_DeleteTextures (1, &dof_tex); dof_tex = 0; }
	if (dof_fbo)       { R_DeleteFramebuffers (1, &dof_fbo); dof_fbo = 0; }
	if (dof_depth_tex) { R_DeleteTextures (1, &dof_depth_tex); dof_depth_tex = 0; }
	if (dof_depth_fbo) { R_DeleteFramebuffers (1, &dof_depth_fbo); dof_depth_fbo = 0; }
	for (i = 0; i < 2; i++)
	{
		if (dof_focus_tex[i]) { R_DeleteTextures (1, &dof_focus_tex[i]); dof_focus_tex[i] = 0; }
		if (dof_focus_fbo[i]) { R_DeleteFramebuffers (1, &dof_focus_fbo[i]); dof_focus_fbo[i] = 0; }
	}
	dof_focus_time = 0.0;
}

/* One colour texture and the framebuffer around it; false when the driver
 * calls it incomplete, leaving the caller to free what was made. */
static qboolean PP_CreateTarget (GLuint *fbo, GLuint *tex, GLint ifmt, GLenum fmt, GLenum type,
				    int w, int h, GLenum filter, const void *pixels)
{
	GLenum status;

	R_GenTextures (1, tex);
	R_BindTextureForEdit (GL_TEXTURE_2D, *tex);
	/* Allocate with NULL so -gpu marks the texture as a render target
	 * (rg_resource.c sets COLOR_TARGET on dataless storage); upload initial
	 * pixels separately via R_TexSubImage2D. */
	R_TexImage2D (GL_TEXTURE_2D, *tex, 0, ifmt, w, h, fmt, type, NULL);
	if (pixels)
		R_TexSubImage2D (GL_TEXTURE_2D, *tex, 0, 0, 0, w, h, fmt, type, pixels);
	R_TexSetFilter (GL_TEXTURE_2D, *tex, filter, filter);
	R_TexSetWrap (GL_TEXTURE_2D, *tex, GL_CLAMP_TO_EDGE);
	R_BindTextureForEdit (GL_TEXTURE_2D, 0);

	R_GenFramebuffers (1, fbo);
	R_BindFramebuffer (GL_FRAMEBUFFER, *fbo);
	R_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, *tex, 0);
	status = R_CheckFramebufferStatus (GL_FRAMEBUFFER);
	R_BindFramebuffer (GL_FRAMEBUFFER, 0);
	if (status != GL_FRAMEBUFFER_COMPLETE)
	{
		Con_DPrintf ("PostProcess: %dx%d target incomplete (status 0x%x)\n", w, h, status);
		return false;
	}
	return true;
}

/* Called beside PP_CreateBloomFBOs, so the same rebuild (a size change, or
 * PP_FormatChanged on an r_dof / r_hdr toggle) makes and frees these.
 * Allocates nothing at r_dof 0. */
static qboolean PP_CreateDofFBOs (int width, int height, int samples)
{
	/* A sane first focus, so a pass that finds nothing under the crosshair
	 * (the viewmodel covering it) reads a distance, not garbage. */
	static const float	focus_init = 256.0f;
	GLenum	color_fmt, color_type;
	int	i;

	PP_DeleteDofFBOs ();

	if (!PP_DofOn ())
		return true;

	color_fmt = PP_HDRActive() ? GL_RGBA16F : GL_RGBA8;
	color_type = PP_HDRActive() ? GL_FLOAT : GL_UNSIGNED_BYTE;

	if (!PP_CreateTarget (&dof_fbo, &dof_tex, color_fmt, GL_RGBA, color_type,
				 width, height, GL_NEAREST, NULL))
		goto fail;
	/* Auto-focus targets are 1x1 R32F (EXT_color_buffer_float on ES/WebGL2).
	 * Without float colour render targets, leave them 0: manual focus
	 * (r_dof_focus > 0) still works while auto-focus returns false cleanly. */
	if (gl_renderer_caps.float_color_buffer)
	{
		for (i = 0; i < 2; i++)
		{
			if (!PP_CreateTarget (&dof_focus_fbo[i], &dof_focus_tex[i], GL_R32F, GL_RED, GL_FLOAT,
						 1, 1, GL_NEAREST, &focus_init))
				goto fail;
		}
	}

	if (samples > 1)
	{
#ifdef USE_SDL_GPU
		if (!R_GPU ())
#endif
		{
			/* The blit destination for the MSAA depth, as GL_SoftDepth_Capture
			 * builds its own: packed, like pp_depth_rb, and no draw buffer. */
			GLenum	none = GL_NONE, status;

			R_GenTextures (1, &dof_depth_tex);
			R_BindTextureForEdit (GL_TEXTURE_2D, dof_depth_tex);
			R_TexImage2D (GL_TEXTURE_2D, dof_depth_tex, 0, GL_DEPTH24_STENCIL8, width, height,
					GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, NULL);
			R_TexSetFilter (GL_TEXTURE_2D, dof_depth_tex, GL_NEAREST, GL_NEAREST);
			R_TexSetWrap (GL_TEXTURE_2D, dof_depth_tex, GL_CLAMP_TO_EDGE);
			R_BindTextureForEdit (GL_TEXTURE_2D, 0);

			R_GenFramebuffers (1, &dof_depth_fbo);
			R_BindFramebuffer (GL_FRAMEBUFFER, dof_depth_fbo);
			R_FramebufferTexture2D (GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
						GL_TEXTURE_2D, dof_depth_tex, 0);
			R_DrawBuffers (1, &none);
			status = R_CheckFramebufferStatus (GL_FRAMEBUFFER);
			R_BindFramebuffer (GL_FRAMEBUFFER, 0);
			if (status != GL_FRAMEBUFFER_COMPLETE)
			{
				Con_DPrintf ("DOF: depth copy target incomplete (status 0x%x)\n", status);
				goto fail;
			}
		}
	}
	dof_focus_cur = 0;
	return true;

fail:
	PP_DeleteDofFBOs ();
	return false;
}

static void PP_DeleteSsrFBOs (void)
{
	if (ssr_tex)       { R_DeleteTextures (1, &ssr_tex); ssr_tex = 0; }
	if (ssr_fbo)       { R_DeleteFramebuffers (1, &ssr_fbo); ssr_fbo = 0; }
	if (ssr_depth_tex) { R_DeleteTextures (1, &ssr_depth_tex); ssr_depth_tex = 0; }
	if (ssr_depth_fbo) { R_DeleteFramebuffers (1, &ssr_depth_fbo); ssr_depth_fbo = 0; }
}

/* Allocates nothing when r_ssr is 0. */
static qboolean PP_CreateSsrFBOs (int width, int height, int samples)
{
	GLenum	color_fmt, color_type;

	PP_DeleteSsrFBOs ();
	if (!PP_SsrOn ())
		return true;

	color_fmt = PP_HDRActive () ? GL_RGBA16F : GL_RGBA8;
	color_type = PP_HDRActive () ? GL_FLOAT : GL_UNSIGNED_BYTE;
	if (!PP_CreateTarget (&ssr_fbo, &ssr_tex, color_fmt, GL_RGBA, color_type,
			      width, height, GL_NEAREST, NULL))
		goto fail;

	if (samples > 1)
	{
#ifdef USE_SDL_GPU
		if (!R_GPU ())
#endif
		{
			GLenum	none = GL_NONE, status;

			R_GenTextures (1, &ssr_depth_tex);
			R_BindTextureForEdit (GL_TEXTURE_2D, ssr_depth_tex);
			R_TexImage2D (GL_TEXTURE_2D, ssr_depth_tex, 0, GL_DEPTH24_STENCIL8, width, height,
				      GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, NULL);
			R_TexSetFilter (GL_TEXTURE_2D, ssr_depth_tex, GL_NEAREST, GL_NEAREST);
			R_TexSetWrap (GL_TEXTURE_2D, ssr_depth_tex, GL_CLAMP_TO_EDGE);
			R_BindTextureForEdit (GL_TEXTURE_2D, 0);

			R_GenFramebuffers (1, &ssr_depth_fbo);
			R_BindFramebuffer (GL_FRAMEBUFFER, ssr_depth_fbo);
			R_FramebufferTexture2D (GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
						GL_TEXTURE_2D, ssr_depth_tex, 0);
			R_DrawBuffers (1, &none);
			status = R_CheckFramebufferStatus (GL_FRAMEBUFFER);
			R_BindFramebuffer (GL_FRAMEBUFFER, 0);
			if (status != GL_FRAMEBUFFER_COMPLETE)
			{
				Con_DPrintf ("SSR: depth copy target incomplete (status 0x%x)\n", status);
				goto fail;
			}
		}
	}
	return true;

fail:
	PP_DeleteSsrFBOs ();
	return false;
}

static void PP_DeleteSunShaftFBOs (void)
{
	if (sunshaft_tex)       { R_DeleteTextures (1, &sunshaft_tex); sunshaft_tex = 0; }
	if (sunshaft_fbo)       { R_DeleteFramebuffers (1, &sunshaft_fbo); sunshaft_fbo = 0; }
	if (sunshaft_occ_tex)   { R_DeleteTextures (1, &sunshaft_occ_tex); sunshaft_occ_tex = 0; }
	if (sunshaft_occ_fbo)   { R_DeleteFramebuffers (1, &sunshaft_occ_fbo); sunshaft_occ_fbo = 0; }
	if (sunshaft_depth_tex) { R_DeleteTextures (1, &sunshaft_depth_tex); sunshaft_depth_tex = 0; }
}

/* Allocates nothing when r_sunshafts is 0. */
static qboolean PP_CreateSunShaftFBOs (int width, int height, int samples)
{
	GLenum	color_fmt, color_type, status;
	GLuint	ds_tex = 0;

	PP_DeleteSunShaftFBOs ();
	if (!PP_SunShaftsOn ())
		return true;

	color_fmt = PP_HDRActive () ? GL_RGBA16F : GL_RGBA8;
	color_type = PP_HDRActive () ? GL_FLOAT : GL_UNSIGNED_BYTE;
	if (!PP_CreateTarget (&sunshaft_fbo, &sunshaft_tex, color_fmt, GL_RGBA, color_type,
			      width, height, GL_NEAREST, NULL))
		goto fail;

	if (samples > 1)
	{
#ifdef USE_SDL_GPU
		if (R_GPU ())
			return true;	/* -gpu MSAA skips stencil resolve, matching SSR */
#endif
		R_GenTextures (1, &sunshaft_depth_tex);
		R_BindTextureForEdit (GL_TEXTURE_2D, sunshaft_depth_tex);
		R_TexImage2D (GL_TEXTURE_2D, sunshaft_depth_tex, 0, GL_DEPTH24_STENCIL8, width, height,
			      GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, NULL);
		R_TexSetFilter (GL_TEXTURE_2D, sunshaft_depth_tex, GL_NEAREST, GL_NEAREST);
		R_TexSetWrap (GL_TEXTURE_2D, sunshaft_depth_tex, GL_CLAMP_TO_EDGE);
		R_BindTextureForEdit (GL_TEXTURE_2D, 0);
		ds_tex = sunshaft_depth_tex;
	}
	else
		ds_tex = pp_depth_tex;

	if (!ds_tex)
		return true;

	R_GenTextures (1, &sunshaft_occ_tex);
	R_BindTextureForEdit (GL_TEXTURE_2D, sunshaft_occ_tex);
	R_TexImage2D (GL_TEXTURE_2D, sunshaft_occ_tex, 0, color_fmt, width, height,
		      GL_RGBA, color_type, NULL);
	R_TexSetFilter (GL_TEXTURE_2D, sunshaft_occ_tex, GL_LINEAR, GL_LINEAR);
	R_TexSetWrap (GL_TEXTURE_2D, sunshaft_occ_tex, GL_CLAMP_TO_EDGE);
	R_BindTextureForEdit (GL_TEXTURE_2D, 0);

	R_GenFramebuffers (1, &sunshaft_occ_fbo);
	R_BindFramebuffer (GL_FRAMEBUFFER, sunshaft_occ_fbo);
	R_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
				GL_TEXTURE_2D, sunshaft_occ_tex, 0);
	R_FramebufferTexture2D (GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
				GL_TEXTURE_2D, ds_tex, 0);
	status = R_CheckFramebufferStatus (GL_FRAMEBUFFER);
	R_BindFramebuffer (GL_FRAMEBUFFER, 0);
	if (status != GL_FRAMEBUFFER_COMPLETE)
	{
		Con_DPrintf ("SunShafts: occlusion target incomplete (status 0x%x)\n", status);
		goto fail;
	}
	return true;

fail:
	PP_DeleteSunShaftFBOs ();
	return false;
}

static void PP_DeleteProjectionFBOs (void)
{
	if (proj_tex) { R_DeleteTextures (1, &proj_tex); proj_tex = 0; }
	if (proj_fbo) { R_DeleteFramebuffers (1, &proj_fbo); proj_fbo = 0; }
}

static void PP_DeleteProjectionCube (void)
{
	if (proj_cube_fbo)   { R_DeleteFramebuffers (1, &proj_cube_fbo); proj_cube_fbo = 0; }
	if (proj_cube_tex)   { R_DeleteTextures (1, &proj_cube_tex); proj_cube_tex = 0; }
	if (proj_cube_depth) { R_DeleteTextures (1, &proj_cube_depth); proj_cube_depth = 0; }
	proj_cube_size = 0;
	proj_cube_fmt = 0;
	proj_captured = false;
}

/* Allocates nothing when r_projection is 0. */
static qboolean PP_CreateProjectionFBOs (int width, int height)
{
	GLenum	color_fmt, color_type;

	PP_DeleteProjectionFBOs ();
	if (!PP_ProjectionOn ())
		return true;

	color_fmt = PP_HDRActive () ? GL_RGBA16F : GL_RGBA8;
	color_type = PP_HDRActive () ? GL_FLOAT : GL_UNSIGNED_BYTE;
	if (!PP_CreateTarget (&proj_fbo, &proj_tex, color_fmt, GL_RGBA, color_type,
			      width, height, GL_NEAREST, NULL))
	{
		PP_DeleteProjectionFBOs ();
		return false;
	}
	return true;
}

static qboolean PP_EnsureProjectionCube (int size, GLenum fmt)
{
	GLuint	prev_draw, prev_read;
	GLenum	status;

	if (proj_cube_fbo && size == proj_cube_size && fmt == proj_cube_fmt)
		return true;
	PP_DeleteProjectionCube ();

	R_GenTextures (1, &proj_cube_tex);
	R_BindTextureForEdit (GL_TEXTURE_CUBE_MAP, proj_cube_tex);
#ifdef USE_GLES
	{
		int	f;

		for (f = 0; f < 6; f++)
			R_TexImage2D (GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, proj_cube_tex, 0, fmt,
				      size, size, GL_RGBA,
				      fmt == GL_RGBA16F ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE, NULL);
	}
#else
	R_TexStorage2D (GL_TEXTURE_CUBE_MAP, proj_cube_tex, 1, fmt, size, size);
#endif
	R_TexSetFilter (GL_TEXTURE_CUBE_MAP, proj_cube_tex, GL_LINEAR, GL_LINEAR);
	R_TexSetWrap (GL_TEXTURE_CUBE_MAP, proj_cube_tex, GL_CLAMP_TO_EDGE);
	R_BindTextureForEdit (GL_TEXTURE_CUBE_MAP, 0);

	R_GenTextures (1, &proj_cube_depth);
	R_BindTextureForEdit (GL_TEXTURE_2D, proj_cube_depth);
#ifdef USE_GLES
	R_TexImage2D (GL_TEXTURE_2D, proj_cube_depth, 0, GL_DEPTH24_STENCIL8,
		      size, size, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, NULL);
#else
	R_TexStorage2D (GL_TEXTURE_2D, proj_cube_depth, 1, GL_DEPTH24_STENCIL8, size, size);
#endif
	R_TexSetFilter (GL_TEXTURE_2D, proj_cube_depth, GL_NEAREST, GL_NEAREST);
	R_TexSetWrap (GL_TEXTURE_2D, proj_cube_depth, GL_CLAMP_TO_EDGE);
	R_BindTextureForEdit (GL_TEXTURE_2D, 0);

	prev_draw = R_FramebufferBinding (GL_DRAW_FRAMEBUFFER_BINDING);
	prev_read = R_FramebufferBinding (GL_READ_FRAMEBUFFER_BINDING);
	R_GenFramebuffers (1, &proj_cube_fbo);
	R_BindFramebuffer (GL_FRAMEBUFFER, proj_cube_fbo);
	R_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
				GL_TEXTURE_CUBE_MAP_POSITIVE_X, proj_cube_tex, 0);
	R_FramebufferTexture2D (GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
				GL_TEXTURE_2D, proj_cube_depth, 0);
	status = R_CheckFramebufferStatus (GL_FRAMEBUFFER);
	R_BindFramebuffer (GL_DRAW_FRAMEBUFFER, prev_draw);
	R_BindFramebuffer (GL_READ_FRAMEBUFFER, prev_read);
	if (status != GL_FRAMEBUFFER_COMPLETE)
	{
		Con_Printf ("r_projection: %dx%d cubemap target incomplete (0x%x), off until vid_restart\n",
			    size, size, status);
		PP_DeleteProjectionCube ();
		proj_cube_failed = true;
		return false;
	}
	proj_cube_size = size;
	proj_cube_fmt = fmt;
	return true;
}

qboolean GL_PostProcess_ProjectionBegin (int *out_size)
{
	int	size;
	GLenum	fmt;

	if (!GL_PostProcess_ProjectionActive () || proj_cube_failed || !proj_fbo)
		return false;
	size = PROJ_ClampSize (r_projection_size.integer, gl_hardware_max_size);
	fmt = PP_HDRActive () ? GL_RGBA16F : GL_RGBA8;
	if (!PP_EnsureProjectionCube (size, fmt))
		return false;
	proj_prev_draw = R_FramebufferBinding (GL_DRAW_FRAMEBUFFER_BINDING);
	proj_prev_read = R_FramebufferBinding (GL_READ_FRAMEBUFFER_BINDING);
	R_BindFramebuffer (GL_FRAMEBUFFER, proj_cube_fbo);
	proj_capturing = true;
	if (out_size)
		*out_size = proj_cube_size;
	return true;
}

void GL_PostProcess_ProjectionBindFace (int face)
{
	R_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
				GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, proj_cube_tex, 0);
	R_SetViewport (0, 0, proj_cube_size, proj_cube_size);
	R_SetDepthMask (true);
	R_SetClearStencil (0);
	R_ClearBuffers (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT |
			(have_stencil ? GL_STENCIL_BUFFER_BIT : 0));
}

void GL_PostProcess_ProjectionEnd (const float forward[3], const float right[3], const float up[3])
{
	proj_capturing = false;
	VectorCopy (forward, proj_fwd);
	VectorCopy (right, proj_right);
	VectorCopy (up, proj_up);
	proj_captured = true;
	R_BindFramebuffer (GL_DRAW_FRAMEBUFFER, proj_prev_draw);
	R_BindFramebuffer (GL_READ_FRAMEBUFFER, proj_prev_read);
}

/* The MSAA sample count the scene FBO is built with: vid_config_fsaa after
 * the driver clamp and the -gpu gate.  Public because gl_lodbias auto scales
 * from it, and must read what the renderer uses, not what the player asked
 * for (GitHub #521).  The one runtime fallback it cannot see is an MSAA FBO
 * the driver reports incomplete, which falls back to 0 below. */
int PP_SceneSamples (void)
{
	int samples = (vid_config_fsaa.integer > 1) ? vid_config_fsaa.integer : 0;

	/* Clamp to what the driver can actually allocate.  config.cfg is a plain
	 * text file and survives GPU swaps, so an inherited 16 on an 8-sample
	 * driver is an ordinary case, not a corrupt one -- clamp it rather than
	 * letting the allocation fail into the fallback path on every restart.
	 * gl_max_samples is the engine's one GL_MAX_SAMPLES query (gl_vidsdl.c,
	 * populated post-context-init and already the bound the Options menu picks
	 * against); the cap cannot change within a context, so re-querying it here
	 * would only risk the two clamps drifting apart. */
	if (samples > gl_max_samples)
		samples = gl_max_samples;
#ifdef USE_SDL_GPU
	/* The count the device makes for every scene format, so the colour and
	 * depth renderbuffers agree: 2x where only 4x exists is 4x, as a GL
	 * driver rounds up (#340 P6d; gl_max_samples is RG_MaxSamples). */
	if (R_GPU ())
		samples = RG_SceneSamples (samples);
#endif
	if (samples < 2)
		samples = 0;
	return samples;
}

static qboolean PP_CreateFBO (int width, int height)
{
	GLenum status;
	/* OIT now follows Ironwail: when MSAA is active the accum/revealage
	 * targets are created as GL_TEXTURE_2D_MULTISAMPLE and resolved
	 * per-sample, so they share the multisampled depth/stencil cleanly. */
	int samples = PP_SceneSamples ();

	PP_DeleteFBO();

	/* resolve texture (always non-multisampled — this is what the shader reads) */
	{
		GLenum color_fmt = PP_HDRActive() ? GL_RGBA16F : GL_RGBA8;
		GLenum color_type = PP_HDRActive() ? GL_FLOAT : GL_UNSIGNED_BYTE;
	R_GenTextures(1, &pp_color_tex);
	R_BindTextureForEdit (GL_TEXTURE_2D, pp_color_tex);
	R_TexImage2D(GL_TEXTURE_2D, pp_color_tex, 0, color_fmt, width, height,
			GL_RGBA, color_type, NULL);
	R_TexSetFilter(GL_TEXTURE_2D, pp_color_tex, GL_NEAREST, GL_NEAREST);
	R_TexSetWrap(GL_TEXTURE_2D, pp_color_tex, GL_CLAMP_TO_EDGE);
	R_BindTextureForEdit (GL_TEXTURE_2D, 0);

	if (samples > 1 && glRenderbufferStorageMultisample_fp && glBlitFramebuffer_fp)
	{
		/* multisampled render FBO */
		R_GenRenderbuffers(1, &pp_color_rb);
		R_BindRenderbuffer(GL_RENDERBUFFER, pp_color_rb);
		R_RenderbufferStorageMultisample(GL_RENDERBUFFER, samples, color_fmt, width, height);

		R_GenRenderbuffers(1, &pp_depth_rb);
		R_BindRenderbuffer(GL_RENDERBUFFER, pp_depth_rb);
		R_RenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH24_STENCIL8, width, height);
		R_BindRenderbuffer(GL_RENDERBUFFER, 0);

		R_GenFramebuffers(1, &pp_fbo);
		R_BindFramebuffer(GL_FRAMEBUFFER, pp_fbo);
		R_FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
					  GL_RENDERBUFFER, pp_color_rb);
		R_FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
					  GL_RENDERBUFFER, pp_depth_rb);

		status = R_CheckFramebufferStatus(GL_FRAMEBUFFER);
		if (status != GL_FRAMEBUFFER_COMPLETE)
		{
			Con_Printf("PostProcess: MSAA FBO incomplete (status 0x%x), falling back\n", status);
			/* clean up only MSAA resources, keep pp_color_tex for non-MSAA fallback */
			R_BindFramebuffer(GL_FRAMEBUFFER, 0);
			if (pp_fbo)       { R_DeleteFramebuffers(1, &pp_fbo); pp_fbo = 0; }
			if (pp_color_rb)  { R_DeleteRenderbuffers(1, &pp_color_rb); pp_color_rb = 0; }
			if (pp_depth_rb)  { R_DeleteRenderbuffers(1, &pp_depth_rb); pp_depth_rb = 0; }
			samples = 0;
			/* fall through to non-MSAA path below */
		}
		else
		{
			/* resolve FBO (non-multisampled texture) */
			R_GenFramebuffers(1, &pp_resolve_fbo);
			R_BindFramebuffer(GL_FRAMEBUFFER, pp_resolve_fbo);
			R_FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
					       GL_TEXTURE_2D, pp_color_tex, 0);

			status = R_CheckFramebufferStatus(GL_FRAMEBUFFER);
			R_BindFramebuffer(GL_FRAMEBUFFER, 0);

			if (status != GL_FRAMEBUFFER_COMPLETE)
			{
				Con_Printf("PostProcess: resolve FBO incomplete\n");
				PP_DeleteFBO();
				pp_fbo_failed = true;
				return false;
			}

			pp_samples = samples;
			pp_width = width;
			pp_height = height;
			Con_Diagf (GL, "Scene framebuffer: %dx%d, %s\n", width, height, va ("%dx MSAA", samples));
#ifdef USE_SDL_GPU
			/* As on GL's MSAA chain, the scene's depth is no texture, so
			 * Hi-Z and soft particles skip; SDL_GPU has no depth resolve
			 * at all, so SSAO does too (gl_ssao.c).  Said once, and
			 * counted in renderer_status. */
			if (R_GPU ())
			{
				static qboolean	said;

				pp_msaa_fbos++;
				if (!said)
				{
					said = true;
					Con_Infof (GL, "WARNING: %dx MSAA on SDL_GPU disables depth sampling.\n"
						   "  Hi-Z, soft particles and SSAO are off.\n", samples);
				}
			}
#endif
			OIT_CreateFBO(width, height, pp_depth_rb, 0, samples);
			/* Bloom samples the resolved texture, so it applies under MSAA
			 * exactly as it does without.  Omitting this left r_bloom 1 a
			 * silent no-op whenever vid_config_fsaa >= 2.  uhexen2-3p6p. */
			PP_CreateBloomFBOs(width, height);
			PP_CreateDofFBOs(width, height, samples);
			PP_CreateSsrFBOs(width, height, samples);
			PP_CreateSunShaftFBOs(width, height, samples);
			PP_CreateProjectionFBOs(width, height);
			return true;
		}
	}

	/* non-MSAA path — depth/stencil as a sampler-readable texture so the
	 * Hi-Z compute pass (uhexen2-xd87) can read it. */
	R_GenTextures(1, &pp_depth_tex);
	R_BindTextureForEdit (GL_TEXTURE_2D, pp_depth_tex);
	R_TexImage2D(GL_TEXTURE_2D, pp_depth_tex, 0, GL_DEPTH24_STENCIL8, width, height,
			GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, NULL);
	R_TexSetFilter(GL_TEXTURE_2D, pp_depth_tex, GL_NEAREST, GL_NEAREST);
	R_TexSetWrap(GL_TEXTURE_2D, pp_depth_tex, GL_CLAMP_TO_EDGE);
	/* GL_TEXTURE_COMPARE_MODE defaults to NONE so sampler2D returns the
	 * raw depth value rather than a comparison result. */
	R_BindTextureForEdit (GL_TEXTURE_2D, 0);

	R_GenFramebuffers(1, &pp_fbo);
	R_BindFramebuffer(GL_FRAMEBUFFER, pp_fbo);
	R_FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
			       GL_TEXTURE_2D, pp_color_tex, 0);
	R_FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
			       GL_TEXTURE_2D, pp_depth_tex, 0);

	status = R_CheckFramebufferStatus(GL_FRAMEBUFFER);
	R_BindFramebuffer(GL_FRAMEBUFFER, 0);

	if (status != GL_FRAMEBUFFER_COMPLETE)
	{
		Con_Printf("PostProcess: FBO incomplete (status 0x%x, %dx%d, tex=%u, depth_tex=%u)\n",
			   status, width, height, pp_color_tex, pp_depth_tex);
		PP_DeleteFBO();
		pp_fbo_failed = true;
		return false;
	}

	pp_samples = 0;
	pp_width = width;
	pp_height = height;
	Con_Diagf (GL, "Scene framebuffer: %dx%d, %s\n", width, height, "no MSAA");
	}  /* end color_fmt scope */
	OIT_CreateFBO(width, height, 0, pp_depth_tex, 0);
	PP_CreateBloomFBOs(width, height);
	PP_CreateDofFBOs(width, height, 0);
	PP_CreateSsrFBOs(width, height, 0);
	PP_CreateSunShaftFBOs(width, height, 0);
	PP_CreateProjectionFBOs(width, height);
	return true;
}

/* ------------------------------------------------------------------ */
/* Shader                                                              */
/* ------------------------------------------------------------------ */

/* The post-process program is engine/shaders/spp_vert.glsl and spp_frag.glsl
 * (#450); PP_InitShader builds it as RPROG_POSTPROCESS. */

/* Pin a program's uniform block to its binding point, checking the driver's
 * layout against the C mirror's size (the RU_CheckBlockSize practice).  The
 * binding dies with the program, so vid_restart is covered.  Used by the
 * bloom (BloomParams) and OIT-resolve (OitParams) programs. */
static void PP_BindUniformBlock (GLuint prog, const char *block, GLuint binding, size_t mirror)
{
	GLuint	blk;
	GLint	size = 0;

#ifdef USE_SDL_GPU
	/* The program's reflection fixes each block's slot under -gpu. */
	if (R_GPU ())
		return;
#endif
	if (!prog || !glGetUniformBlockIndex_fp || !glUniformBlockBinding_fp)
		return;
	blk = glGetUniformBlockIndex_fp(prog, block);
	if (blk == GL_INVALID_INDEX)
		return;
	if (glGetActiveUniformBlockiv_fp)
	{
		glGetActiveUniformBlockiv_fp(prog, blk, GL_UNIFORM_BLOCK_DATA_SIZE, &size);
		if (size != (GLint)mirror)
			Con_Printf("WARNING: uniform block %s is %d bytes on this driver, "
				   "C mirror is %d -- its uniforms will be wrong\n",
				   block, (int)size, (int)mirror);
	}
	glUniformBlockBinding_fp(prog, blk, binding);
}

/* Write one bloom pass's parameters into bloom_ubo and bind it.
 *
 * NOT the GL_Upload frame ring that gl_worldcull.c and gl_lightcluster.c use:
 * on the ES tier GL_Upload is a stub that hands back buffer 0 (gl_buffer.c,
 * the USE_GLES arm), and bloom runs on both tiers.  Through the ring, the ES
 * build read BloomParams as zeros -- threshold 0 and a zero step -- and
 * bloomed every pixel, while the desktop build stayed pixel-identical.  So
 * the bloom passes own one buffer, the way gl_ssao.c owns ss_ubo.  A
 * glBufferSubData between draws is ordered against the earlier draws by GL
 * itself, so seven of them a frame are correct on every driver. */
static GLuint	bloom_ubo;
/* What bloom_ubo holds; under -gpu the registered BloomParams mirror, which
 * each draw snapshots as it is recorded, so seven writes a frame stay seven
 * blocks (#340 P4e). */
static bloom_params_t	bloom_params;

static void PP_PushBloomParams (float rcp_w, float rcp_h, float threshold, float diamond)
{
	bloom_params.p[0] = rcp_w;
	bloom_params.p[1] = rcp_h;
	bloom_params.p[2] = threshold;
	bloom_params.p[3] = diamond;
#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		RG_UniformBlockFlushed ("BloomParams");
		return;
	}
#endif
	GL_BindBuffer(GL_UNIFORM_BUFFER, bloom_ubo);
	glBufferSubData_fp(GL_UNIFORM_BUFFER, 0, sizeof(bloom_params), &bloom_params);
	GL_BindBuffer(GL_UNIFORM_BUFFER, 0);
	GL_BindBufferBase(GL_UNIFORM_BUFFER, BLOOM_PARAMS_UBO_BINDING, bloom_ubo);
}

/* Upload the post-process shadow (u_mvp from the current matrices) into its
 * two blocks and bind them.  Called right before each pp_program draw. */
static void PP_PushParams (void)
{
	GL_GetMVP(pp_vert_mvp);
#ifdef USE_SDL_GPU
	/* The mirrors PP_InitShader registered are the blocks under -gpu. */
	if (R_GPU ())
	{
		RG_UniformBlockFlushed ("PpVert");
		RG_UniformBlockFlushed ("PpParams");
		return;
	}
#endif
	GL_BindBuffer(GL_UNIFORM_BUFFER, pp_vert_ubo);
	glBufferSubData_fp(GL_UNIFORM_BUFFER, 0, sizeof(pp_vert_mvp), pp_vert_mvp);
	GL_BindBuffer(GL_UNIFORM_BUFFER, pp_frag_ubo);
	glBufferSubData_fp(GL_UNIFORM_BUFFER, 0, sizeof(pp_params), &pp_params);
	GL_BindBuffer(GL_UNIFORM_BUFFER, 0);
	GL_BindBufferBase(GL_UNIFORM_BUFFER, PP_VERT_UBO_BINDING, pp_vert_ubo);
	GL_BindBufferBase(GL_UNIFORM_BUFFER, PP_FRAG_UBO_BINDING, pp_frag_ubo);
}

/* r_dof's program, block and VAO, on every tier (desktop GL, GLES3/WebGL2
 * and SDL_GPU -gpu).  Optional, like bloom: a failure costs the effect, not
 * the chain. */
static void PP_InitDofShader (void)
{
	dof_attempted = true;
	dof_prog = R_Program_Create (RPROG_DOF);
	if (!dof_prog)
		return;
	dof_loc_scene = R_ProgramSamplerLoc (dof_prog, "u_scene");
	dof_loc_depth = R_ProgramSamplerLoc (dof_prog, "u_depth");
	dof_loc_focus = R_ProgramSamplerLoc (dof_prog, "u_focus");
	PP_BindUniformBlock (dof_prog, "DofParams", DOF_PARAMS_UBO_BINDING, sizeof(dof_params_t));
	R_UseProgram (dof_prog);
	R_ProgramSamplerUnit (dof_prog, dof_loc_scene, "u_scene", 0);
	R_ProgramSamplerUnit (dof_prog, dof_loc_depth, "u_depth", 1);
	R_ProgramSamplerUnit (dof_prog, dof_loc_focus, "u_focus", 2);
	R_UseProgram (0);

	R_GenVertexArrays (1, &dof_vao);
#ifdef USE_SDL_GPU
	if (R_GPU ())
		RG_UniformBlockRegister ("DofParams", &dof_params, sizeof(dof_params));
	else
#endif
	{
		glGenBuffers_fp (1, &dof_ubo);
		GL_BindBuffer (GL_UNIFORM_BUFFER, dof_ubo);
		glBufferData_fp (GL_UNIFORM_BUFFER, sizeof(dof_params_t), NULL, GL_DYNAMIC_DRAW);
		GL_BindBuffer (GL_UNIFORM_BUFFER, 0);
	}
}

/* r_dof rebuilds like r_bloom, and says so if its shader failed to build
 * or if auto-focus lacks float colour targets, rather than silently doing
 * nothing.  Only once the chain is up: before that dof_prog is not built
 * yet anywhere. */
static void PP_DofChanged (cvar_t *var)
{
	PP_FormatChanged (var);
	if (var->integer && pp_initialized && !dof_attempted)
		PP_InitDofShader ();
	if (var->integer && pp_initialized && !dof_prog)
		Con_Printf ("r_dof: depth of field is unavailable on this renderer\n");
	else if (var->integer && pp_initialized && !gl_renderer_caps.float_color_buffer)
		Con_Printf ("r_dof: floating-point render targets unavailable; auto-focus disabled (set r_dof_focus > 0 for manual focus)\n");
}
static void PP_PushDofParams (void)
{
#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		RG_UniformBlockFlushed ("DofParams");
		return;
	}
#endif
	GL_BindBuffer (GL_UNIFORM_BUFFER, dof_ubo);
	glBufferSubData_fp (GL_UNIFORM_BUFFER, 0, sizeof(dof_params), &dof_params);
	GL_BindBuffer (GL_UNIFORM_BUFFER, 0);
	GL_BindBufferBase (GL_UNIFORM_BUFFER, DOF_PARAMS_UBO_BINDING, dof_ubo);
}

/* r_hdr_irisadaptation's program, block and VAO, on every tier: the passes
 * are fullscreen triangles into float targets, which the ES tier has
 * wherever r_hdr does (EXT_color_buffer_float) and -gpu routes like
 * bloom's.  Optional: a failure leaves ae_prog 0 and the cvar inert. */
static void PP_InitAutoExposureShader (void)
{
	GLint	loc_src, loc_prev;

	ae_prog = R_Program_Create (RPROG_EXPOSURE);
	if (!ae_prog)
		return;
	loc_src = R_ProgramSamplerLoc (ae_prog, "u_src");
	loc_prev = R_ProgramSamplerLoc (ae_prog, "u_prev");
	PP_BindUniformBlock (ae_prog, "ExposureParams", AE_PARAMS_UBO_BINDING, sizeof(ae_params_t));
	R_UseProgram (ae_prog);
	R_ProgramSamplerUnit (ae_prog, loc_src, "u_src", 0);
	R_ProgramSamplerUnit (ae_prog, loc_prev, "u_prev", 1);
	R_UseProgram (0);
	R_GenVertexArrays (1, &ae_vao);
#ifdef USE_SDL_GPU
	if (R_GPU ())
		RG_UniformBlockRegister ("ExposureParams", &ae_params, sizeof(ae_params));
	else
#endif
	{
		glGenBuffers_fp (1, &ae_ubo);
		GL_BindBuffer (GL_UNIFORM_BUFFER, ae_ubo);
		glBufferData_fp (GL_UNIFORM_BUFFER, sizeof(ae_params_t), NULL, GL_DYNAMIC_DRAW);
		GL_BindBuffer (GL_UNIFORM_BUFFER, 0);
	}
}

static void PP_PushAutoExposureParams (void)
{
#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		RG_UniformBlockFlushed ("ExposureParams");
		return;
	}
#endif
	GL_BindBuffer (GL_UNIFORM_BUFFER, ae_ubo);
	glBufferSubData_fp (GL_UNIFORM_BUFFER, 0, sizeof(ae_params), &ae_params);
	GL_BindBuffer (GL_UNIFORM_BUFFER, 0);
	GL_BindBufferBase (GL_UNIFORM_BUFFER, AE_PARAMS_UBO_BINDING, ae_ubo);
}

/* r_ssr's program, block and VAO, on every tier (Desktop GL, GLES3/WebGL2,
 * and SDL_GPU -gpu).  Optional: a failure leaves ssr_prog 0 and r_ssr inert. */
static void PP_InitSsrShader (void)
{
	GLint	loc_scene, loc_depth;

	ssr_prog = R_Program_Create (RPROG_SSR);
	if (!ssr_prog)
		return;
	loc_scene = R_ProgramSamplerLoc (ssr_prog, "u_scene");
	loc_depth = R_ProgramSamplerLoc (ssr_prog, "u_depth");
	PP_BindUniformBlock (ssr_prog, "SsrParams", SSR_PARAMS_UBO_BINDING, sizeof(ssr_params_t));
	R_UseProgram (ssr_prog);
	R_ProgramSamplerUnit (ssr_prog, loc_scene, "u_scene", 0);
	R_ProgramSamplerUnit (ssr_prog, loc_depth, "u_depth", 1);
	R_UseProgram (0);
	R_GenVertexArrays (1, &ssr_vao);
#ifdef USE_SDL_GPU
	if (R_GPU ())
		RG_UniformBlockRegister ("SsrParams", &ssr_params, sizeof(ssr_params));
	else
#endif
	{
		glGenBuffers_fp (1, &ssr_ubo);
		GL_BindBuffer (GL_UNIFORM_BUFFER, ssr_ubo);
		glBufferData_fp (GL_UNIFORM_BUFFER, sizeof(ssr_params_t), NULL, GL_DYNAMIC_DRAW);
		GL_BindBuffer (GL_UNIFORM_BUFFER, 0);
	}
}

static void PP_PushSsrParams (void)
{
#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		RG_UniformBlockFlushed ("SsrParams");
		return;
	}
#endif
	GL_BindBuffer (GL_UNIFORM_BUFFER, ssr_ubo);
	glBufferSubData_fp (GL_UNIFORM_BUFFER, 0, sizeof(ssr_params), &ssr_params);
	GL_BindBuffer (GL_UNIFORM_BUFFER, 0);
	GL_BindBufferBase (GL_UNIFORM_BUFFER, SSR_PARAMS_UBO_BINDING, ssr_ubo);
}

void GL_PostProcess_SetSsrView (const float proj[16], const float world_mv[16])
{
	if (!proj || !world_mv || !(proj[0] > 0.0f) || !(proj[5] > 0.0f))
	{
		ssr_view_valid = false;
		sunshaft_view_valid = false;
		return;
	}
	ssr_p00 = proj[0];
	ssr_p11 = proj[5];
	memcpy (ssr_world_mv, world_mv, sizeof(ssr_world_mv));
	ssr_view_valid = true;
	sunshaft_view_valid = true;
}

/* r_sunshafts' program, block and VAO, on every tier (Desktop GL, GLES3/WebGL2,
 * and SDL_GPU -gpu).  Optional: a failure leaves sunshaft_prog 0 and r_sunshafts
 * inert. */
static void PP_InitSunShaftShader (void)
{
	GLint	loc_scene, loc_occ;

	sunshaft_prog = R_Program_Create (RPROG_SUNSHAFT);
	if (!sunshaft_prog)
		return;
	loc_scene = R_ProgramSamplerLoc (sunshaft_prog, "u_scene");
	loc_occ = R_ProgramSamplerLoc (sunshaft_prog, "u_occ");
	PP_BindUniformBlock (sunshaft_prog, "SunShaftParams",
			     SUNSHAFT_PARAMS_UBO_BINDING, sizeof(sunshaft_params_t));
	R_UseProgram (sunshaft_prog);
	R_ProgramSamplerUnit (sunshaft_prog, loc_scene, "u_scene", 0);
	R_ProgramSamplerUnit (sunshaft_prog, loc_occ, "u_occ", 1);
	R_UseProgram (0);
	R_GenVertexArrays (1, &sunshaft_vao);
#ifdef USE_SDL_GPU
	if (R_GPU ())
		RG_UniformBlockRegister ("SunShaftParams", &sunshaft_params, sizeof(sunshaft_params));
	else
#endif
	{
		glGenBuffers_fp (1, &sunshaft_ubo);
		GL_BindBuffer (GL_UNIFORM_BUFFER, sunshaft_ubo);
		glBufferData_fp (GL_UNIFORM_BUFFER, sizeof(sunshaft_params_t), NULL, GL_DYNAMIC_DRAW);
		GL_BindBuffer (GL_UNIFORM_BUFFER, 0);
	}
}

static void PP_PushSunShaftParams (void)
{
#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		RG_UniformBlockFlushed ("SunShaftParams");
		return;
	}
#endif
	GL_BindBuffer (GL_UNIFORM_BUFFER, sunshaft_ubo);
	glBufferSubData_fp (GL_UNIFORM_BUFFER, 0, sizeof(sunshaft_params), &sunshaft_params);
	GL_BindBuffer (GL_UNIFORM_BUFFER, 0);
	GL_BindBufferBase (GL_UNIFORM_BUFFER, SUNSHAFT_PARAMS_UBO_BINDING, sunshaft_ubo);
}

/* r_projection's program, block and VAO, on every tier (Desktop GL,
 * GLES3/WebGL2, and SDL_GPU -gpu).  Optional: a failure leaves proj_prog 0
 * and r_projection inert. */
static void PP_InitProjectionShader (void)
{
	GLint	loc_cube;

	proj_prog = R_Program_Create (RPROG_PROJECTION);
	if (!proj_prog)
		return;
	loc_cube = R_ProgramSamplerLoc (proj_prog, "u_projcube");
	PP_BindUniformBlock (proj_prog, "ProjParams",
			     PROJ_PARAMS_UBO_BINDING, sizeof(proj_params_t));
	R_UseProgram (proj_prog);
	R_ProgramSamplerUnit (proj_prog, loc_cube, "u_projcube", 0);
	R_UseProgram (0);
	R_GenVertexArrays (1, &proj_vao);
#ifdef USE_SDL_GPU
	if (R_GPU ())
		RG_UniformBlockRegister ("ProjParams", &proj_params, sizeof(proj_params));
	else
#endif
	{
		glGenBuffers_fp (1, &proj_ubo);
		GL_BindBuffer (GL_UNIFORM_BUFFER, proj_ubo);
		glBufferData_fp (GL_UNIFORM_BUFFER, sizeof(proj_params_t), NULL, GL_DYNAMIC_DRAW);
		GL_BindBuffer (GL_UNIFORM_BUFFER, 0);
	}
}

static void PP_PushProjectionParams (void)
{
#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		RG_UniformBlockFlushed ("ProjParams");
		return;
	}
#endif
	GL_BindBuffer (GL_UNIFORM_BUFFER, proj_ubo);
	glBufferSubData_fp (GL_UNIFORM_BUFFER, 0, sizeof(proj_params), &proj_params);
	GL_BindBuffer (GL_UNIFORM_BUFFER, 0);
	GL_BindBufferBase (GL_UNIFORM_BUFFER, PROJ_PARAMS_UBO_BINDING, proj_ubo);
}

static void PP_DeleteAutoExposureTargets (void)
{
	int	i;

	for (i = 0; i < AE_LEVELS; i++)
	{
		if (ae_tex[i]) { R_DeleteTextures (1, &ae_tex[i]); ae_tex[i] = 0; }
		if (ae_fbo[i]) { R_DeleteFramebuffers (1, &ae_fbo[i]); ae_fbo[i] = 0; }
	}
	for (i = 0; i < 2; i++)
	{
		if (ae_exp_tex[i]) { R_DeleteTextures (1, &ae_exp_tex[i]); ae_exp_tex[i] = 0; }
		if (ae_exp_fbo[i]) { R_DeleteFramebuffers (1, &ae_exp_fbo[i]); ae_exp_fbo[i] = 0; }
	}
	ae_time = 0.0;
}

/* Made the first frame the effect runs, not with the scene FBO: their size
 * does not follow the view's, and at r_hdr_irisadaptation 0 nothing is
 * allocated.  The exposure targets start undefined; the first frame snaps
 * (AE_Reset), so the shader never reads them before writing one. */
static qboolean PP_CreateAutoExposureTargets (void)
{
	int	i;

	for (i = 0; i < AE_LEVELS; i++)
	{
		int	size = AE_LUM_SIZE >> i;

		if (!PP_CreateTarget (&ae_fbo[i], &ae_tex[i], GL_R32F, GL_RED, GL_FLOAT,
				      size, size, GL_NEAREST, NULL))
			goto fail;
	}
	for (i = 0; i < 2; i++)
	{
		if (!PP_CreateTarget (&ae_exp_fbo[i], &ae_exp_tex[i], GL_RGBA32F, GL_RGBA, GL_FLOAT,
				      1, 1, GL_NEAREST, NULL))
			goto fail;
	}
	ae_cur = 0;
	ae_time = 0.0;
	return true;

fail:
	PP_DeleteAutoExposureTargets ();
	return false;
}

/* On under r_hdr only.  An 8-bit scene has clipped every highlight before it
 * can be measured, and an exposure above 1 would band what is left; so with
 * r_hdr 0 (or no float targets) the cvar does nothing, and the frame is the
 * one it would be without it. */
static qboolean PP_AutoExposureOn (void)
{
	return r_hdr_irisadaptation.integer && PP_HDRActive () && ae_prog && !ae_failed;
}

static void PP_AutoExposureDraw (float mode, GLuint fbo, int w, int h)
{
	ae_params.p0[0] = mode;
	R_SetViewport (0, 0, w, h);
	R_BindFramebuffer (GL_FRAMEBUFFER, fbo);
	PP_PushAutoExposureParams ();
	R_DrawArrays (GL_TRIANGLES, 0, 3);
}

/* Auto exposure's measurement, on the 3D scene alone (End3D, before the
 * scene is copied to the native composite target).  src is the resolved
 * scene.  Leaves this frame's exposure in ae_exp_tex[ae_cur], for the copy
 * that applies it: PP_AutoExposureApply, or PP_BlitWith3DEffects under
 * water or with motion blur.  Every pass stays on the GPU: the CPU never
 * reads the luminance back, so no frame waits on one.  False when the
 * targets could not be made; the effect is then off and the frame is
 * copied as without it. */
static qboolean PP_AutoExposureMeasure (GLuint src)
{
	float		lo, hi, dt;
	int		next, i, reset;

	if (!ae_fbo[0] && !PP_CreateAutoExposureTargets ())
	{
		ae_failed = true;
		Con_Printf ("r_hdr_irisadaptation: the luminance targets could not be made; auto exposure is off\n");
		return false;
	}

	AE_Bounds (r_hdr_irisadaptation_minvalue.value, r_hdr_irisadaptation_maxvalue.value, &lo, &hi);
	reset = AE_Reset (realtime, ae_time, cl.worldmodel, ae_world, &dt);
	ae_time = realtime;
	ae_world = cl.worldmodel;

	ae_params.p0[1] = AE_NonNegative (r_hdr_irisadaptation_multiplier.value);
	ae_params.p0[2] = lo;
	ae_params.p0[3] = hi;
	ae_params.p1[0] = dt;
	ae_params.p1[1] = AE_NonNegative (r_hdr_irisadaptation_fade_up.value);
	ae_params.p1[2] = AE_NonNegative (r_hdr_irisadaptation_fade_down.value);
	ae_params.p1[3] = reset ? 1.0f : 0.0f;
	/* The 3D view in uv, y flipped (vrect counts down from the top, GL up
	 * from the bottom): the status bar and the border below viewsize 110
	 * are not the scene, and would pull the average toward their colour. */
	ae_params.p2[0] = r_refdef.vrect.x / (float)vid.width;
	ae_params.p2[1] = 1.0f - (r_refdef.vrect.y + r_refdef.vrect.height) / (float)vid.height;
	ae_params.p2[2] = (r_refdef.vrect.x + r_refdef.vrect.width) / (float)vid.width;
	ae_params.p2[3] = 1.0f - r_refdef.vrect.y / (float)vid.height;

	R_SetDepthTest (false);
	R_SetBlend (false);
	R_SetCull (false);
	R_BindVertexArray (ae_vao);
	R_UseProgram (ae_prog);

	R_BindTextureSlot (0, src);
	PP_AutoExposureDraw (0.0f, ae_fbo[0], AE_LUM_SIZE, AE_LUM_SIZE);
	for (i = 1; i < AE_LEVELS; i++)
	{
		R_BindTextureSlot (0, ae_tex[i - 1]);
		PP_AutoExposureDraw (1.0f, ae_fbo[i], AE_LUM_SIZE >> i, AE_LUM_SIZE >> i);
	}

	next = ae_cur ^ 1;
	R_BindTextureSlot (0, ae_tex[AE_LEVELS - 1]);
	R_BindTextureSlot (1, ae_exp_tex[ae_cur]);
	PP_AutoExposureDraw (2.0f, ae_exp_fbo[next], 1, 1);
	ae_cur = next;

	R_BindTextureSlot (1, 0);
	R_BindTextureSlot (0, 0);
	R_UseProgram (0);
	R_BindVertexArray (0);
	R_SetDepthTest (true);
	return true;
}

/* The scene's copy to the native composite target, multiplied by this
 * frame's exposure: in place of End3D's blit, so the exposure costs no
 * fullscreen pass of its own.  Leaves dst_fbo bound at dst_w x dst_h. */
static void PP_AutoExposureApply (GLuint src, GLuint dst_fbo, int dst_w, int dst_h)
{
	R_SetDepthTest (false);
	R_SetBlend (false);
	R_SetCull (false);
	R_BindVertexArray (ae_vao);
	R_UseProgram (ae_prog);
	R_BindTextureSlot (0, src);
	R_BindTextureSlot (1, ae_exp_tex[ae_cur]);
	PP_AutoExposureDraw (3.0f, dst_fbo, dst_w, dst_h);
	R_BindTextureSlot (1, 0);
	R_BindTextureSlot (0, 0);
	R_UseProgram (0);
	R_BindVertexArray (0);
	R_SetDepthTest (true);
}

/* r_hdr_irisadaptation_status: what the eye is doing, read back from the
 * exposure target -- a synchronous readback, so a command, never per frame.
 * Desktop GL and the ES tier; -gpu reads back RGBA8 only (RG_ReadPixels),
 * so there it says only that the effect is running. */
static void PP_AutoExposureStatus_f (void)
{
	float	v[4];
	GLuint	prev;

	if (!r_hdr_irisadaptation.integer)
		Con_Printf ("r_hdr_irisadaptation is 0\n");
	else if (!PP_HDRActive ())
		Con_Printf ("r_hdr_irisadaptation needs r_hdr 1 (and float render targets)\n");
	else if (!ae_prog || ae_failed)
		Con_Printf ("r_hdr_irisadaptation: unavailable on this renderer\n");
	if (!ae_exp_fbo[ae_cur] || ae_time <= 0.0)
	{
		Con_Printf ("auto exposure: no frame measured yet\n");
		return;
	}
#ifdef USE_SDL_GPU
	/* Asked anyway, it would be counted as an unhandled call. */
	if (R_GPU ())
	{
		Con_Printf ("auto exposure: measured at %.2f s; -gpu reads back RGBA8 only, so not its value\n",
			    ae_time);
		return;
	}
#endif
	prev = R_FramebufferBinding (GL_READ_FRAMEBUFFER_BINDING);
	R_BindFramebuffer (GL_READ_FRAMEBUFFER, ae_exp_fbo[ae_cur]);
	R_ReadPixels (0, 0, 1, 1, GL_RGBA, GL_FLOAT, v);
	R_BindFramebuffer (GL_READ_FRAMEBUFFER, prev);
	Con_Printf ("auto exposure %.4f, target %.4f, frame luminance %.5f (log2 %.3f), measured at %.2f s\n",
		    v[0], v[2], exp2f (v[1]), v[1], ae_time);
}

static qboolean PP_InitShader (void)
{
	pp_program = R_Program_Create(RPROG_POSTPROCESS);
	if (!pp_program) return false;

	pp_loc_scene = R_ProgramSamplerLoc(pp_program, "scene");
	pp_loc_paletteLUT = R_ProgramSamplerLoc(pp_program, "paletteLUT");
	PP_BindUniformBlock(pp_program, "PpVert", PP_VERT_UBO_BINDING, sizeof(pp_vert_mvp));
	PP_BindUniformBlock(pp_program, "PpParams", PP_FRAG_UBO_BINDING, sizeof(pp_params_t));
	/* A fresh program starts with every loose uniform at zero; so does the
	 * shadow that replaced them. */
	memset(&pp_params, 0, sizeof(pp_params));
#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		RG_UniformBlockRegister ("PpVert", pp_vert_mvp, sizeof(pp_vert_mvp));
		RG_UniformBlockRegister ("PpParams", &pp_params, sizeof(pp_params));
		RG_UniformBlockRegister ("BloomParams", &bloom_params, sizeof(bloom_params));
	}
	else
#endif
	if (!pp_vert_ubo)
	{
		glGenBuffers_fp(1, &pp_vert_ubo);
		GL_BindBuffer(GL_UNIFORM_BUFFER, pp_vert_ubo);
		glBufferData_fp(GL_UNIFORM_BUFFER, sizeof(pp_vert_mvp), NULL, GL_DYNAMIC_DRAW);
		glGenBuffers_fp(1, &pp_frag_ubo);
		GL_BindBuffer(GL_UNIFORM_BUFFER, pp_frag_ubo);
		glBufferData_fp(GL_UNIFORM_BUFFER, sizeof(pp_params_t), NULL, GL_DYNAMIC_DRAW);
		GL_BindBuffer(GL_UNIFORM_BUFFER, 0);
	}

	/* bind samplers once */
	R_UseProgram (pp_program);
	R_ProgramSamplerUnit(pp_program, pp_loc_scene, "scene", 0);
	R_ProgramSamplerUnit(pp_program, pp_loc_paletteLUT, "paletteLUT", 1);
	pp_loc_bloom_tex = R_ProgramSamplerLoc(pp_program, "u_bloom");
	R_ProgramSamplerUnit(pp_program, pp_loc_bloom_tex, "u_bloom", 2);
	pp_loc_exposure = R_ProgramSamplerLoc(pp_program, "u_exposure");
	R_ProgramSamplerUnit(pp_program, pp_loc_exposure, "u_exposure", PP_EXPOSURE_UNIT);
	R_UseProgram (0);

	return true;
}

static void PP_InitBloomShaders (void)
{
	bloom_attempted = true;
	bloom_bright_prog = R_Program_Create(RPROG_BLOOM_BRIGHT);
	if (!bloom_bright_prog) return;

	bloom_bright_loc_scene = R_ProgramSamplerLoc(bloom_bright_prog, "u_scene");
	PP_BindUniformBlock(bloom_bright_prog, "BloomParams", BLOOM_PARAMS_UBO_BINDING, sizeof(bloom_params_t));

	bloom_down_prog = R_Program_Create(RPROG_BLOOM_DOWN);
	if (!bloom_down_prog) return;

	bloom_down_loc_scene = R_ProgramSamplerLoc(bloom_down_prog, "u_scene");
	PP_BindUniformBlock(bloom_down_prog, "BloomParams", BLOOM_PARAMS_UBO_BINDING, sizeof(bloom_params_t));

	bloom_up_prog = R_Program_Create(RPROG_BLOOM_UP);
	if (!bloom_up_prog) return;

	bloom_up_loc_scene = R_ProgramSamplerLoc(bloom_up_prog, "u_scene");
	PP_BindUniformBlock(bloom_up_prog, "BloomParams", BLOOM_PARAMS_UBO_BINDING, sizeof(bloom_params_t));

	/* GL 4.3 core profile requires a VAO bound for any draw call. */
	R_GenVertexArrays(1, &bloom_dummy_vao);

	/* BloomParams storage; same lifetime as the programs and VAO above.
	 * Under -gpu the block is bloom_params itself (#340 P4e). */
#ifdef USE_SDL_GPU
	if (!R_GPU ())
#endif
	{
		glGenBuffers_fp(1, &bloom_ubo);
		GL_BindBuffer(GL_UNIFORM_BUFFER, bloom_ubo);
		glBufferData_fp(GL_UNIFORM_BUFFER, sizeof(bloom_params_t), NULL, GL_DYNAMIC_DRAW);
		GL_BindBuffer(GL_UNIFORM_BUFFER, 0);
	}
}

/* ------------------------------------------------------------------ */
/* Palette LUT                                                         */
/* ------------------------------------------------------------------ */

extern unsigned int d_8to24table[256];

/* ITU-R BT.601 luma, fixed point: (r*77 + g*151 + b*28) >> 8 spans 0..255. */
#define PP_LUMA(r,g,b)	((((r) * 77) + ((g) * 151) + ((b) * 28)) >> 8)

/* The grid coordinate -> 8-bit channel value the LUT is built against.
 *
 * Integer, and shared verbatim with the compute builder, because the two have
 * to agree exactly: a float (gid * 255/31) rounds 31 to 254.99998 on some
 * drivers and the top corner of the cube would then disagree between tiers. */
#define PP_GRID_TO_8BIT(i)	(((i) * 255) / (PP_LUT_DIM - 1))

/* Creates the empty 3D texture both LUT routes fill: CPU builders through
 * PP_UploadLUT, the compute builder by imageStore.  An edit bind, so on unit
 * 0's 3D target, and unbound again; the post-process pass binds it on unit 1
 * when it samples it. */
static GLuint PP_CreateLUTTexture (int dim)
{
	GLuint tex = 0;

	R_GenTextures(1, &tex);
	R_BindTextureForEdit (GL_TEXTURE_3D, tex);
	R_TexImage3D(GL_TEXTURE_3D, tex, 0, GL_RGBA8,
			dim, dim, dim,
			GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	R_TexSetFilter(GL_TEXTURE_3D, tex, GL_NEAREST, GL_NEAREST);
	R_TexSetWrap(GL_TEXTURE_3D, tex, GL_CLAMP_TO_EDGE);
	R_BindTextureForEdit (GL_TEXTURE_3D, 0);

	return tex;
}

/* Takes a LUT_DIM^3 grid of palette *indices* -- which is what both CPU
 * builders below compute -- and uploads it as resolved RGBA8 colour into
 * *tex, creating the texture on first use.
 *
 * The shader used to fetch the index and look it up in a `uniform vec3
 * palette[256]`.  That array alone is 256 uniform vectors, over the 224 a
 * WebGL2 implementation is only required to offer a fragment shader, so the
 * entire post-process program could fail to link on a conforming browser or
 * mobile GL ES driver -- taking gamma, contrast, FXAA and render scale down
 * with softemu.  Resolving the colour here costs 128 KB of texture per LUT
 * instead, and drops a per-frame 768-float uniform upload on every tier.
 *
 * RGBA rather than RGB purely so the compute builder can write the same
 * texture: rgba8 is one of the image formats GL 4.3 requires, rgb8 is not.
 * The alpha byte is never read -- the post-process shader takes .rgb.
 *
 * Safe to bake because d_8to24table is built once in VID_InitPalette and never
 * mutated afterwards; palette flashes go through v_blend, not this table.
 * Ported from alextnewman/hexenwail d2c46f078. */
static qboolean PP_UploadLUT (GLuint *tex, const unsigned char *lut, int dim)
{
	/* static: 8 MB at 128^3, far too much for the stack */
	static unsigned char rgba[PP_LUT_TEXELS * 4];
	int i, texels = dim * dim * dim;

	if (!*tex)
	{
		*tex = PP_CreateLUTTexture(dim);
		if (!*tex)
			return false;
	}

	for (i = 0; i < texels; i++)
	{
		unsigned int c = d_8to24table[lut[i]];
		rgba[i * 4 + 0] = (c >>  0) & 0xff;
		rgba[i * 4 + 1] = (c >>  8) & 0xff;
		rgba[i * 4 + 2] = (c >> 16) & 0xff;
		rgba[i * 4 + 3] = 255;
	}

	R_BindTextureForEdit (GL_TEXTURE_3D, *tex);
	R_TexImage3D(GL_TEXTURE_3D, *tex, 0, GL_RGBA8,
			dim, dim, dim,
			GL_RGBA, GL_UNSIGNED_BYTE, rgba);
	R_BindTextureForEdit (GL_TEXTURE_3D, 0);

	return true;
}

/* ------------------------------------------------------------------ */
/* Colour metrics (uhexen2-h8yy)                                       */
/*                                                                     */
/* Transliterated from Ironwail's palette_init compute shader          */
/* (Quake/gl_shaders.h, NormalizeColor / ColorDistanceSquared), which  */
/* the GPU builder further down compiles very nearly verbatim.  Two    */
/* implementations of one function is a drift hazard, so they are kept */
/* adjacent, in the same order, with the same constants, and the       */
/* compute source quotes the C by structure rather than paraphrasing   */
/* it.  The CPU copy is the authoritative one: it is what the ES /     */
/* WebGL2 tier runs, and what the GPU path falls back to.              */
/*                                                                     */
/* Checked against the retail palette rather than assumed.  Under the  */
/* naive metric this reproduces the exact integer nearest-colour table */
/* over all 32768 grid points of the then 32^3 grid -- zero worse      */
/* choices.  (Now 128^3: GitHub #80.)                                  */
/*                                                                     */
/* The two implementations were then diffed against each other on a    */
/* real driver (GL 4.3, NVIDIA 580): Riemersma byte-identical over the */
/* whole grid, OKLab one texel apart, naive 260 texels apart.  Every   */
/* one of those is a TIE -- two palette entries at identical distance, */
/* with `dist < bestdist` keeping whichever it reached first, and      */
/* float rounding deciding which that is.  Zero cells where one side   */
/* picked a genuinely worse colour, and zero cells the compute pass    */
/* left unwritten.  Ties are the only thing the two may split on, and  */
/* they are common under the naive metric precisely because plain RGB  */
/* distance is the one with no perceptual tie-breaking in it.          */
/*                                                                     */
/* Measured mean CIELAB dE over the grid -- a yardstick none of the    */
/* three optimises for -- is naive 26.4, Riemersma 25.3, OKLab 22.6,   */
/* worst case 126.1 / 96.0 / 72.9.  That is why -1 resolves to OKLab.  */
/* ------------------------------------------------------------------ */

static float PP_SRGBToLinear (float v)
{
	return (v > 0.04045f) ? powf((v + 0.055f) / 1.055f, 2.4f) : (v / 12.92f);
}

/* One 8-bit channel through the per-channel part of PP_NormalizeColor:
 * scale, and to linear for every metric but naive.  Split out so the LUT
 * builder can do it once per grid coordinate (GitHub #80); the whole-colour
 * function below calls exactly this, so the two cannot drift. */
static float PP_NormalizeChannel (softemu_metric_t metric, int v8)
{
	float c = (float)v8 * (1.0f / 255.0f);

	if (metric >= SOFTEMU_METRIC_RIEMERSMA)
		c = PP_SRGBToLinear(c);
	return c;
}

/* The channel-mixing part of PP_NormalizeColor: OKLab from linear RGB, in
 * place.  Only OKLab mixes channels. */
static void PP_MixChannels (softemu_metric_t metric, float c[3])
{
	if (metric >= SOFTEMU_METRIC_OKLAB)
	{
		{
			/* A perceptual color space for image processing -- Bjorn
			 * Ottosson.  https://bottosson.github.io/posts/oklab/ */
			float l = 0.4122214708f * c[0] + 0.5363325363f * c[1] + 0.0514459929f * c[2];
			float m = 0.2119034982f * c[0] + 0.6806995451f * c[1] + 0.1073969566f * c[2];
			float s = 0.0883024619f * c[0] + 0.2817188376f * c[1] + 0.6299787005f * c[2];

			/* powf, not cbrtf: the shader has no cbrt and uses pow, and
			 * the two paths matching matters more here than the last ulp.
			 * Linear RGB is non-negative, so pow is well defined. */
			float l_ = powf(l, 1.0f / 3.0f);
			float m_ = powf(m, 1.0f / 3.0f);
			float s_ = powf(s, 1.0f / 3.0f);

			c[0] = 0.2104542553f * l_ + 0.7936177850f * m_ - 0.0040720468f * s_;
			c[1] = 1.9779984951f * l_ - 2.4285922050f * m_ + 0.4505937099f * s_;
			c[2] = 0.0259040371f * l_ + 0.7827717662f * m_ - 0.8086757660f * s_;
		}
	}
}

/* 8-bit sRGB triple -> the space `metric` measures distance in. */
static void PP_NormalizeColor (softemu_metric_t metric, int r8, int g8, int b8, float out[3])
{
	out[0] = PP_NormalizeChannel(metric, r8);
	out[1] = PP_NormalizeChannel(metric, g8);
	out[2] = PP_NormalizeChannel(metric, b8);
	PP_MixChannels(metric, out);
}

static float PP_ColorDistanceSquared (softemu_metric_t metric, const float c0[3], const float c1[3])
{
	float d0 = c1[0] - c0[0];
	float d1 = c1[1] - c0[1];
	float d2 = c1[2] - c0[2];

	if (metric == SOFTEMU_METRIC_RIEMERSMA)
	{
		/* Colour metric -- Thiadmer Riemersma.
		 * https://www.compuphase.com/cmetric.htm */
		float rmean = (c0[0] + c1[0]) * 0.5f;
		return d0 * d0 * (2.0f + rmean) + d1 * d1 * 4.0f + d2 * d2 * (3.0f - rmean);
	}
	if (metric == SOFTEMU_METRIC_OKLAB)
	{
		d0 *= 1.25f;	/* lightness */
		d2 *= 1.5f;	/* blue-yellow */
	}
	return d0 * d0 + d1 * d1 + d2 * d2;
}

static const char *PP_MetricName (softemu_metric_t metric)
{
	switch (metric)
	{
	case SOFTEMU_METRIC_NAIVE:	return "naive RGB";
	case SOFTEMU_METRIC_RIEMERSMA:	return "Riemersma";
	case SOFTEMU_METRIC_OKLAB:	return "OKLab";
	default:			return "?";
	}
}

/*
===============
PP_SelectMetric

Which metric the nearest-colour LUT should be built with right now.

r_softemu_metric >= 0 names one outright.  The shipped -1 defers, and Ironwail
(gl_texmgr.c:2030-2042) then picks naive RGB in exactly one situation: its
BANDED mode on a connected map with no .lit file, where reproducing the 1997
image is the whole point and a perceptual metric would improve it away from
that.  Everywhere else it takes OKLab, which simply matches better.

Translating the condition rather than the code: our BANDED-equivalent is
r_softemu 3 (see R_SoftEmuParams), and mode 3 does not normally consult a
distance metric at all -- it reads the colormap LUT, which is authored.  The
only way mode 3 reaches this table is a game shipping no gfx/colormap.lmp, and
that fallback is precisely upstream's case, so it is the one that gets naive.

The .lit half of upstream's test has no counterpart here: coloured lighting is
not what the metric is choosing between, and we carry no per-model litfile
flag to test anyway.
===============
*/
static softemu_metric_t PP_SelectMetric (void)
{
	int m;

	if (r_softemu_metric.value < 0.0f)
	{
		if (r_softemu.integer == 3 && !pp_colormap_lut)
			return SOFTEMU_METRIC_NAIVE;
		return SOFTEMU_METRIC_OKLAB;
	}

	m = (int)r_softemu_metric.value;
	if (m < 0)
		m = 0;
	if (m >= SOFTEMU_METRIC_COUNT)
		m = SOFTEMU_METRIC_COUNT - 1;
	return (softemu_metric_t)m;
}

/* The cvar is live -- PP_UpdatePaletteLUT notices the change on the next frame
 * and rebuilds -- but at r_softemu 3 with a colormap present the rebuilt table
 * is not the one that gets bound, so the screen does not change and the
 * setting looks broken.  Say why instead. */
static void PP_MetricChanged (cvar_t *var)
{
	(void) var;
	if (r_softemu.integer == 3 && pp_colormap_lut)
		Con_Printf("r_softemu_metric has no effect at r_softemu 3: that mode resolves\n"
			   "through gfx/colormap.lmp, which is authored, not searched.\n");
}

/* r_softemu 3 -- quantize the way the 1997 rasterizer did.
 *
 * The software renderer never chose a colour by RGB distance.  Every lit pixel
 * was colormap[light * 256 + texel]: an authored table whose darkening ramps
 * take a deliberately non-linear path through the palette, with hue shifts at
 * the dark end that a Euclidean nearest-colour search cannot reproduce.
 *
 * The post-process only ever sees the product of texel and light, so splitting
 * one back into the other is an inference.  The table's own calibration makes
 * the split: row ~30 is the identity row (colormap[30*256 + i] == i for most
 * i), so a fully lit texel sits mid-ramp and the rows above it are Raven's
 * overbright headroom.  Luminance is therefore the light axis -- for a
 * candidate texel, the light level is the row of that texel's ramp whose
 * luminance lands nearest the incoming pixel's.  Pinning the light level that
 * way leaves exactly one reachable colour per texel, and the texel is then
 * whichever of those 255 candidates is closest in RGB.
 *
 * So brightness picks the light level and chroma picks the texel: the
 * rasterizer's own split, run backwards.  The result is whatever Raven's table
 * says lives at that pair, which is why it is not the nearest palette entry --
 * 27.8% of the 32^3 grid lands elsewhere, and the disagreement concentrates in
 * the dark ranges (56% of dark grid points move, mean delta 40/255, against
 * 25% and 11/255 in the midtones) where the authored ramps bend.
 *
 * Ramp luminance is not quite monotonic in light level (90 of the 256 ramps
 * wobble), so the level search has to be exhaustive rather than a bisection.
 */
static qboolean PP_BuildColormapLUT (void)
{
	/* static: ~114 KB of tables, too much for the stack on Windows */
	static unsigned char lut[PP_CMAP_TEXELS];
	static unsigned char rampluma[VID_GRADES][256];	/* [light][texel] -> luma */
	static unsigned char bestlevel[256][256];	/* [texel][target luma] -> light */
	const byte *cmap = host_colormap;
	int r, g, b, i, l, y;

	if (!glTexImage3D_fp || !cmap)
		return false;

	for (l = 0; l < VID_GRADES; l++)
	{
		for (i = 0; i < 256; i++)
		{
			unsigned int c = d_8to24table[cmap[l * 256 + i]];
			rampluma[l][i] = (unsigned char)
				PP_LUMA((int)((c >> 0) & 0xff),
					(int)((c >> 8) & 0xff),
					(int)((c >> 16) & 0xff));
		}
	}

	for (i = 0; i < 256; i++)
	{
		for (y = 0; y < 256; y++)
		{
			int best = 0;
			int bestdist = 0x7fffffff;

			for (l = 0; l < VID_GRADES; l++)
			{
				int d = (int)rampluma[l][i] - y;
				if (d < 0)
					d = -d;
				if (d < bestdist)
				{
					bestdist = d;
					best = l;
				}
			}
			bestlevel[i][y] = (unsigned char)best;
		}
	}

	for (b = 0; b < PP_CMAP_DIM; b++)
	{
		for (g = 0; g < PP_CMAP_DIM; g++)
		{
			for (r = 0; r < PP_CMAP_DIM; r++)
			{
				int tr = (r * 255) / (PP_CMAP_DIM - 1);
				int tg = (g * 255) / (PP_CMAP_DIM - 1);
				int tb = (b * 255) / (PP_CMAP_DIM - 1);
				int ty = PP_LUMA(tr, tg, tb);
				int best = 0;
				int bestdist = 0x7fffffff;

				/* skip texel 255 (transparent / fullbright), as the
				 * nearest-colour LUT does.  No other texel's ramp
				 * resolves to 255 in the retail colormap, so mode 3
				 * never emits it either. */
				for (i = 0; i < 255; i++)
				{
					int entry = cmap[bestlevel[i][ty] * 256 + i];
					unsigned int pal = d_8to24table[entry];
					int dr = tr - (int)((pal >>  0) & 0xff);
					int dg = tg - (int)((pal >>  8) & 0xff);
					int db = tb - (int)((pal >> 16) & 0xff);
					int dist = dr*dr + dg*dg + db*db;
					if (dist < bestdist)
					{
						bestdist = dist;
						best = entry;
					}
				}
				lut[(b * PP_CMAP_DIM + g) * PP_CMAP_DIM + r] = (unsigned char)best;
			}
		}
	}

	return PP_UploadLUT(&pp_colormap_lut, lut, PP_CMAP_DIM);
}

/* Per-axis bounds on PP_ColorDistanceSquared, as weights on the squared
 * per-channel differences: the distance always lies between
 * sum(lo[k] * d[k]^2) and sum(hi[k] * d[k]^2).  Exact (lo == hi) for the two
 * Euclidean metrics -- naive, and OKLab with its 1.25 / 1.5 axis scales --
 * and for Riemersma from rmean in [0,1] (linear RGB): its red and blue
 * weights move between 2 and 3, green is 4.  GitHub #80. */
static void PP_MetricWeights (softemu_metric_t metric, float lo[3], float hi[3])
{
	switch (metric)
	{
	case SOFTEMU_METRIC_RIEMERSMA:
		lo[0] = 2.0f; lo[1] = 4.0f; lo[2] = 2.0f;
		hi[0] = 3.0f; hi[1] = 4.0f; hi[2] = 3.0f;
		break;
	case SOFTEMU_METRIC_OKLAB:
		lo[0] = hi[0] = 1.5625f; lo[1] = hi[1] = 1.0f; lo[2] = hi[2] = 2.25f;
		break;
	default:
		lo[0] = hi[0] = lo[1] = hi[1] = lo[2] = hi[2] = 1.0f;
		break;
	}
}

#define PP_LUT_BLOCK	8	/* grid cells per block edge; divides PP_LUT_DIM */

/*
===============
PP_FillPaletteGrid

The nearest-colour grid: for every PP_LUT_DIM^3 cell, the palette index a
scan of all `count' entries keeping the first strict minimum would pick --
ties included -- but without scanning them all.  The grid is cut into
PP_LUT_BLOCK^3 blocks; for each, the box its targets span in metric space
gives every entry a lower and an upper bound on its distance to any target
inside.  The least upper bound caps every target's nearest distance, so only
entries whose lower bound does not exceed it can be nearest -- or tie for
nearest -- anywhere in the block.  Those are then scanned per cell in index
order with the same strict comparison as the full scan, so the result is the
same table.  The cap is widened by a relative margin far above float
rounding, which can only admit extra candidates, never drop one.

Shared verbatim with tools/test_softemu_lut.py, which checks it cell for cell
against the full scan.  GitHub #80.
===============
*/
static void PP_FillPaletteGrid (softemu_metric_t metric, float palcolors[][3], int count,
				unsigned char *lut)
{
	static float	targets[PP_LUT_BLOCK][PP_LUT_BLOCK][PP_LUT_BLOCK][3];
	static float	axis[PP_LUT_DIM];
	static int	cand[256];
	float		wlo[3], whi[3];
	int		br, bg, bb, r, g, b, i, k, ncand;

	PP_MetricWeights(metric, wlo, whi);

	/* The per-channel part of the transform, once per grid coordinate: the
	 * same calls PP_NormalizeColor makes, so the targets are bit-identical
	 * to whole-colour calls.  Only OKLab's channel mixing is left per cell. */
	for (i = 0; i < PP_LUT_DIM; i++)
		axis[i] = PP_NormalizeChannel(metric, PP_GRID_TO_8BIT(i));

	for (bb = 0; bb < PP_LUT_DIM; bb += PP_LUT_BLOCK)
	for (bg = 0; bg < PP_LUT_DIM; bg += PP_LUT_BLOCK)
	for (br = 0; br < PP_LUT_DIM; br += PP_LUT_BLOCK)
	{
		float	boxlo[3] = { 1e30f, 1e30f, 1e30f };
		float	boxhi[3] = { -1e30f, -1e30f, -1e30f };
		float	cap = 1e30f;

		for (b = 0; b < PP_LUT_BLOCK; b++)
		for (g = 0; g < PP_LUT_BLOCK; g++)
		for (r = 0; r < PP_LUT_BLOCK; r++)
		{
			float	*t = targets[b][g][r];
			t[0] = axis[br + r];
			t[1] = axis[bg + g];
			t[2] = axis[bb + b];
			PP_MixChannels(metric, t);
			for (k = 0; k < 3; k++)
			{
				if (t[k] < boxlo[k]) boxlo[k] = t[k];
				if (t[k] > boxhi[k]) boxhi[k] = t[k];
			}
		}

		/* least upper bound over entries: no target in the box is farther
		 * than this from its nearest entry */
		for (i = 0; i < count; i++)
		{
			float	upper = 0.0f;
			for (k = 0; k < 3; k++)
			{
				float	d0 = palcolors[i][k] - boxlo[k];
				float	d1 = boxhi[k] - palcolors[i][k];
				float	d = (d0 > d1) ? d0 : d1;
				upper += whi[k] * d * d;
			}
			if (upper < cap)
				cap = upper;
		}
		cap = cap * 1.001f + 1e-9f;

		ncand = 0;
		for (i = 0; i < count; i++)
		{
			float	lower = 0.0f;
			for (k = 0; k < 3; k++)
			{
				float	d = 0.0f;
				if (palcolors[i][k] < boxlo[k])
					d = boxlo[k] - palcolors[i][k];
				else if (palcolors[i][k] > boxhi[k])
					d = palcolors[i][k] - boxhi[k];
				lower += wlo[k] * d * d;
			}
			if (lower <= cap)
				cand[ncand++] = i;
		}

		for (b = 0; b < PP_LUT_BLOCK; b++)
		for (g = 0; g < PP_LUT_BLOCK; g++)
		for (r = 0; r < PP_LUT_BLOCK; r++)
		{
			int	best = 0;
			float	bestdist = 1e+30f;
			for (k = 0; k < ncand; k++)
			{
				float	dist = PP_ColorDistanceSquared(metric, targets[b][g][r],
								       palcolors[cand[k]]);
				if (dist < bestdist)
				{
					bestdist = dist;
					best = cand[k];
				}
			}
			lut[((bb + b) * PP_LUT_DIM + (bg + g)) * PP_LUT_DIM + (br + r)] =
				(unsigned char)best;
		}
	}
}

/*
===============
PP_BuildPaletteLUT_CPU

The nearest-colour table, built under `metric`.  Runs on every tier; on the ES
/ WebGL2 one it is the only route, since that tier has no compute shaders.
128^3 (Ironwail's grid) by a full scan is 537M distance evaluations, too slow
at load; PP_FillPaletteGrid returns the same table from a few candidates per
cell.  GitHub #80.
===============
*/
static qboolean PP_BuildPaletteLUT_CPU (softemu_metric_t metric)
{
	/* static: 2 MB of indices, and this is called from the frame path when
	 * the metric changes */
	static unsigned char	lut[PP_LUT_TEXELS];
	static float		palcolors[256][3];
	int	i;

	if (!glTexImage3D_fp)
		return false;

	/* transform the palette once, not once per grid point */
	for (i = 0; i < 255; i++)
	{
		unsigned int pal = d_8to24table[i];
		PP_NormalizeColor(metric,
				  (int)((pal >>  0) & 0xff),
				  (int)((pal >>  8) & 0xff),
				  (int)((pal >> 16) & 0xff),
				  palcolors[i]);
	}

	/* 255, not 256: index 255 is skipped (transparent / fullbright).
	 * Upstream searches all 256 -- Quake's last entry is an ordinary
	 * colour, ours is the transparency key, and emitting it would paint
	 * holes. */
	PP_FillPaletteGrid(metric, palcolors, 255, lut);

	return PP_UploadLUT(&pp_palette_lut, lut, PP_LUT_DIM);
}

/* ------------------------------------------------------------------ */
/* GPU palette LUT (uhexen2-h8yy)                                      */
/*                                                                     */
/* Ironwail generates this table with a compute pass and three         */
/* compile-time metric variants (gl_shaders.c:379).  Desktop GL 4.3    */
/* only: the ES / WebGL2 tier has no compute shaders at all, so it     */
/* keeps PP_BuildPaletteLUT_CPU, and this is an accelerator rather     */
/* than the sole route.  Both must agree, which is why the maths below */
/* is line-for-line the C above it -- same order, same constants, same */
/* index-255 skip, same integer grid mapping.                          */
/* ------------------------------------------------------------------ */

static qboolean	pp_lut_gpu_built;	/* whether the live table came from the GPU */

#ifndef USE_GLES

static GLuint	pp_palette_init_prog[SOFTEMU_METRIC_COUNT];
static GLuint	pp_palette_tex;		/* 256x1 RGBA8, index -> colour */
static qboolean	pp_lut_gpu_failed;	/* compile failed once; do not keep trying */

/* The pass is engine/shaders/softemu_lut_comp.glsl (#450); its header comment
 * carries the notes on how it departs from Ironwail's palette_init.  One
 * program per metric, each its own id: the row's header chunk supplies
 * #version, MODE (the metric) and LUT_DIM, which replaced the loose
 * `uniform int u_dim` -- it was always PP_LUT_DIM. */
static const rprog_id_t pp_palette_init_id[SOFTEMU_METRIC_COUNT] = {
	[SOFTEMU_METRIC_NAIVE]     = RPROG_SOFTEMU_LUT_MODE0,
	[SOFTEMU_METRIC_RIEMERSMA] = RPROG_SOFTEMU_LUT_MODE1,
	[SOFTEMU_METRIC_OKLAB]     = RPROG_SOFTEMU_LUT_MODE2
};

/* d_8to24table as a 256x1 texture, so the compute pass can read it without an
 * SSBO.  Built once; the table is fixed after VID_InitPalette. */
static GLuint PP_CreatePaletteTexture (void)
{
	unsigned char	rgba[256 * 4];
	GLuint		tex = 0;
	int		i;

	for (i = 0; i < 256; i++)
	{
		unsigned int c = d_8to24table[i];
		rgba[i * 4 + 0] = (c >>  0) & 0xff;
		rgba[i * 4 + 1] = (c >>  8) & 0xff;
		rgba[i * 4 + 2] = (c >> 16) & 0xff;
		rgba[i * 4 + 3] = 255;
	}

	R_GenTextures(1, &tex);
	R_BindTextureForEdit (GL_TEXTURE_2D, tex);
	R_TexImage2D(GL_TEXTURE_2D, tex, 0, GL_RGBA8, 256, 1,
			GL_RGBA, GL_UNSIGNED_BYTE, rgba);
	R_TexSetFilter(GL_TEXTURE_2D, tex, GL_NEAREST, GL_NEAREST);
	R_TexSetWrap(GL_TEXTURE_2D, tex, GL_CLAMP_TO_EDGE);
	R_BindTextureForEdit (GL_TEXTURE_2D, 0);

	return tex;
}

static qboolean PP_BuildPaletteLUT_GPU (softemu_metric_t metric)
{
	GLint	loc;

	pp_lut_gpu_built = false;

	if (pp_lut_gpu_failed || !glTexImage3D_fp)
		return false;
	if (!gl_renderer_caps.compute_shaders || !glBindImageTexture_fp)
		return false;
	if (!R_StorageFormatOk (GL_RGBA8, GL_TEXTURE_3D, GL_WRITE_ONLY))
		return false;

	if (!pp_palette_init_prog[metric])
	{
		pp_palette_init_prog[metric] = R_Program_Create(pp_palette_init_id[metric]);
		if (!pp_palette_init_prog[metric])
		{
			/* One failure means the driver rejects the pass, not this
			 * variant of it -- do not recompile it every frame. */
			pp_lut_gpu_failed = true;
			return false;
		}
		/* u_palette reads unit 0, which TEXBIND(0) already says to GL; the
		 * Vulkan SPIR-V keeps only its slot, so -gpu is told (#340 P5a-2). */
		R_UseProgram (pp_palette_init_prog[metric]);
		loc = R_ProgramSamplerLoc (pp_palette_init_prog[metric], "u_palette");
		R_ProgramSamplerUnit (pp_palette_init_prog[metric], loc, "u_palette", 0);
	}

	if (!pp_palette_tex)
	{
		pp_palette_tex = PP_CreatePaletteTexture();
		if (!pp_palette_tex)
			return false;
	}

	if (!pp_palette_lut)
	{
		pp_palette_lut = PP_CreateLUTTexture(PP_LUT_DIM);
		if (!pp_palette_lut)
			return false;
	}

	R_UseProgram (pp_palette_init_prog[metric]);
	R_BindTextureSlot (0, pp_palette_tex);
	/* u_palette is pinned to unit 0 in the shader (TEXBIND(0)); LUT_DIM is
	 * compiled in.  Nothing to upload. */

	R_BindImageTexture (0, pp_palette_lut, 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_RGBA8);
	R_DispatchCompute (PP_LUT_DIM / 8, PP_LUT_DIM / 8, PP_LUT_DIM / 4);
	R_MemoryBarrier (GL_TEXTURE_FETCH_BARRIER_BIT);

	R_BindImageTexture (0, 0, 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_RGBA8);
	R_BindTextureSlot (0, 0);
	R_UseProgram (0);

	pp_lut_gpu_built = true;
	return true;
}

static void PP_FreePaletteGPU (void)
{
	int i;

	for (i = 0; i < SOFTEMU_METRIC_COUNT; i++)
	{
		if (pp_palette_init_prog[i])
		{
			R_DeleteProgram (pp_palette_init_prog[i]);
			pp_palette_init_prog[i] = 0;
		}
	}
	if (pp_palette_tex)
	{
		R_DeleteTextures (1, &pp_palette_tex);
		pp_palette_tex = 0;
	}
	pp_lut_gpu_failed = false;
	pp_lut_gpu_built = false;
}

/*
===============
PP_LutCheck_f

r_softemu_lutcheck (#340 P5a-2): the live palette LUT read back through
R_ReadTexImage, its CRC-32, and how many of its cells differ from the table
PP_FillPaletteGrid gives for the same metric.  On either backend, so the GPU
builder can be held to GL's, and both to the CPU's, by number: a pass that
never ran, wrote one slice, or read a missing palette shows here as a CRC
that moved and a count far from 0.
===============
*/
static void PP_LutCheck_f (void)
{
	static float	palcolors[256][3];
	unsigned char	*live, *cpu, *grid;
	unsigned long	live_crc, cpu_crc;
	int		i, diff = 0;

	if (pp_initialized && pp_lut_metric == SOFTEMU_METRIC_COUNT)
		PP_BuildPaletteLUT ();
	if (!pp_lut_built || !pp_palette_lut || pp_lut_metric >= SOFTEMU_METRIC_COUNT)
	{
		Con_Printf ("r_softemu_lutcheck: no palette LUT has been built\n");
		return;
	}
	live = (unsigned char *) malloc (PP_LUT_TEXELS * 4);
	cpu = (unsigned char *) malloc (PP_LUT_TEXELS * 4);
	grid = (unsigned char *) malloc (PP_LUT_TEXELS);
	if (!live || !cpu || !grid)
	{
		Con_Printf ("r_softemu_lutcheck: out of memory\n");
		free (live); free (cpu); free (grid);
		return;
	}
	if (!R_ReadTexImage (GL_TEXTURE_3D, pp_palette_lut, 0, GL_RGBA, GL_UNSIGNED_BYTE, live))
	{
		Con_Printf ("r_softemu_lutcheck: the LUT cannot be read back\n");
		free (live); free (cpu); free (grid);
		return;
	}
	/* PP_BuildPaletteLUT_CPU's table, resolved to colour as PP_UploadLUT
	 * stores it. */
	for (i = 0; i < 255; i++)
	{
		unsigned int pal = d_8to24table[i];
		PP_NormalizeColor(pp_lut_metric, (int)((pal >> 0) & 0xff), (int)((pal >> 8) & 0xff),
				  (int)((pal >> 16) & 0xff), palcolors[i]);
	}
	PP_FillPaletteGrid(pp_lut_metric, palcolors, 255, grid);
	for (i = 0; i < PP_LUT_TEXELS; i++)
	{
		unsigned int c = d_8to24table[grid[i]];
		cpu[i * 4 + 0] = (c >>  0) & 0xff;
		cpu[i * 4 + 1] = (c >>  8) & 0xff;
		cpu[i * 4 + 2] = (c >> 16) & 0xff;
		cpu[i * 4 + 3] = 255;
		diff += memcmp (live + i * 4, cpu + i * 4, 4) != 0;
	}
	live_crc = SDL_crc32 (0, live, PP_LUT_TEXELS * 4);
	cpu_crc = SDL_crc32 (0, cpu, PP_LUT_TEXELS * 4);
	Con_Printf ("r_softemu_lutcheck: %s metric, %s-built LUT crc32 %08lx, CPU grid crc32 %08lx, "
		    "%d of %d cells differ\n", PP_MetricName (pp_lut_metric),
		    pp_lut_gpu_built ? "GPU" : "CPU", live_crc, cpu_crc, diff, PP_LUT_TEXELS);
	free (live);
	free (cpu);
	free (grid);
}

#else	/* USE_GLES: no compute shaders on this tier at all */

static qboolean PP_BuildPaletteLUT_GPU (softemu_metric_t metric)
{
	(void)metric;
	pp_lut_gpu_built = false;
	return false;
}

static void PP_FreePaletteGPU (void)
{
	pp_lut_gpu_built = false;
}

#endif	/* !USE_GLES */

/*
===============
PP_UpdatePaletteLUT

Rebuilds the nearest-colour LUT when the metric it was built under stops being
the one PP_SelectMetric wants -- an r_softemu_metric change, or a mode change
that moves the automatic choice.  Cheap to call every frame: the common case
is one comparison.

Mirrors Ironwail's cached_softemu_metric early-out (gl_texmgr.c:2049).  It also
compares the palette itself there; we do not, because d_8to24table is fixed
after VID_InitPalette here -- the same invariant PP_UploadLUT bakes colour on.
===============
*/
static void PP_UpdatePaletteLUT (void)
{
	softemu_metric_t metric = PP_SelectMetric();

	if (metric == pp_lut_metric)
		return;

	/* Recorded either way, so a failure is not retried on every single frame
	 * -- the CPU builder is tens of milliseconds and this runs from the frame
	 * path.  Changing the cvar moves the metric and buys one more attempt. */
	pp_lut_metric = metric;

	if (PP_BuildPaletteLUT_GPU(metric) || PP_BuildPaletteLUT_CPU(metric))
	{
		pp_lut_built = true;
		Con_Diagf (GL, "Palette lookup table: %s metric, built on %s\n",
			   PP_MetricName (metric), pp_lut_gpu_built ? "GPU" : "CPU");
	}
	else
	{
		/* Nothing to bind: GL_PostProcess_EndFrame tests pp_lut_built before
		 * it binds a LUT, so softemu goes inert rather than sampling a stale
		 * or absent table. */
		pp_lut_built = false;
		Con_SafePrintf ("WARNING: Palette lookup table failed (%s metric). r_softemu is off.\n",
				PP_MetricName (metric));
	}
}

static void PP_BuildPaletteLUT (void)
{
	/* Colormap first: PP_SelectMetric asks whether it exists, because a game
	 * with no gfx/colormap.lmp is the one case where r_softemu 3 falls
	 * through to the nearest-colour table and wants upstream's naive RGB. */
	if (PP_BuildColormapLUT())
		Con_Diagf (GL, "Colormap lookup table: ready\n");
	else
		Con_SafePrintf ("WARNING: No colormap. r_softemu 3 uses the nearest color.\n");

	PP_UpdatePaletteLUT();
}

/* ------------------------------------------------------------------ */
/* OIT FBO + resolve                                                   */
/* ------------------------------------------------------------------ */

static int OIT_WantedMode (void)
{
	if (r_oit.integer >= 2)
		return 2;
	return r_oit.integer > 0 ? 1 : 0;
}

static void OIT_DeleteMboit (void)
{
	if (mboit_b0_tex) { R_DeleteTextures (1, &mboit_b0_tex); mboit_b0_tex = 0; }
	if (mboit_mom_tex) { R_DeleteTextures (1, &mboit_mom_tex); mboit_mom_tex = 0; }
	if (mboit_fbo) { R_DeleteFramebuffers(1, &mboit_fbo); mboit_fbo = 0; }
#ifdef USE_SDL_GPU
	{
		int	k;

		for (k = OIT_RB_B0; k < OIT_NUM_RB; k++)
		{
			if (oit_rd_fbo[k]) { R_DeleteFramebuffers (1, &oit_rd_fbo[k]); oit_rd_fbo[k] = 0; }
			if (oit_rs_fbo[k]) { R_DeleteFramebuffers (1, &oit_rs_fbo[k]); oit_rs_fbo[k] = 0; }
			if (oit_ms_rb[k]) { R_DeleteRenderbuffers (1, &oit_ms_rb[k]); oit_ms_rb[k] = 0; }
		}
	}
#endif
	mboit_available = false;
}

static void OIT_DeleteFBO (void)
{
	if (oit_accum_tex) { R_DeleteTextures (1, &oit_accum_tex); oit_accum_tex = 0; }
	if (oit_revealage_tex) { R_DeleteTextures (1, &oit_revealage_tex); oit_revealage_tex = 0; }
	if (oit_fbo) { R_DeleteFramebuffers(1, &oit_fbo); oit_fbo = 0; }
	OIT_DeleteMboit ();
#ifdef USE_SDL_GPU
	{
		int	k;

		for (k = 0; k < OIT_RB_B0; k++)
		{
			if (oit_rd_fbo[k]) { R_DeleteFramebuffers (1, &oit_rd_fbo[k]); oit_rd_fbo[k] = 0; }
			if (oit_rs_fbo[k]) { R_DeleteFramebuffers (1, &oit_rs_fbo[k]); oit_rs_fbo[k] = 0; }
			if (oit_ms_rb[k]) { R_DeleteRenderbuffers (1, &oit_ms_rb[k]); oit_ms_rb[k] = 0; }
		}
		oit_gpu_resolve = false;
	}
#endif
	oit_samples = 0;
	oit_available = false;
	oit_built_mode = 0;
}

/* True when the OIT targets are multisampled textures, read through the
 * _MS samplers and the per-sample resolve: GL's MSAA path.  Under -gpu MSAA
 * the readers see 1x textures (#340 P6e). */
static qboolean OIT_MsTextures (void)
{
#ifdef USE_SDL_GPU
	if (oit_gpu_resolve)
		return false;
#endif
	return oit_samples > 1;
}

#ifdef USE_SDL_GPU
/* oit_ms_rb[k], multisampled like the scene, and the framebuffer pair a
 * resolve of it into tex (1x, made by the caller) blits between.  False if
 * either is incomplete: a format the device offers at another sample count
 * than the scene's is GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE here. */
static qboolean OIT_GpuTarget (int k, GLenum fmt, int width, int height, GLuint tex)
{
	GLenum	rd, rs;

	R_GenRenderbuffers (1, &oit_ms_rb[k]);
	R_BindRenderbuffer (GL_RENDERBUFFER, oit_ms_rb[k]);
	R_RenderbufferStorageMultisample (GL_RENDERBUFFER, oit_samples, fmt, width, height);
	R_BindRenderbuffer (GL_RENDERBUFFER, 0);
	R_GenFramebuffers (1, &oit_rd_fbo[k]);
	R_BindFramebuffer (GL_FRAMEBUFFER, oit_rd_fbo[k]);
	R_FramebufferRenderbuffer (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, oit_ms_rb[k]);
	rd = R_CheckFramebufferStatus (GL_FRAMEBUFFER);
	R_GenFramebuffers (1, &oit_rs_fbo[k]);
	R_BindFramebuffer (GL_FRAMEBUFFER, oit_rs_fbo[k]);
	R_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
	rs = R_CheckFramebufferStatus (GL_FRAMEBUFFER);
	R_BindFramebuffer (GL_FRAMEBUFFER, 0);
	if (rd != GL_FRAMEBUFFER_COMPLETE || rs != GL_FRAMEBUFFER_COMPLETE)
	{
		Con_SafePrintf ("OIT: the %dx multisampled target %d or its resolve is incomplete "
				"(0x%x, 0x%x)\n", oit_samples, k, rd, rs);
		return false;
	}
	return true;
}

/* Resolves oit_ms_rb[k] into its 1x texture.  Leaves both framebuffer
 * bindings on the pair: every caller binds its own target next. */
static void OIT_GpuResolve (int k)
{
	R_BindFramebuffer (GL_READ_FRAMEBUFFER, oit_rd_fbo[k]);
	R_BindFramebuffer (GL_DRAW_FRAMEBUFFER, oit_rs_fbo[k]);
	if (R_BlitFramebuffer (0, 0, oit_width, oit_height, 0, 0, oit_width, oit_height,
			       GL_COLOR_BUFFER_BIT, GL_NEAREST))
		oit_gpu_resolves++;
	else
		oit_gpu_resolves_declined++;	/* the 1x texture keeps what it had */
}

void OIT_GpuStatus (void)
{
	if (!oit_gpu_resolve)
		return;
	Con_Printf ("[RENDERER] SDL_GPU OIT under %dx MSAA: targets resolved for the composite "
		    "(%lu resolves, %lu declined since the targets were made)\n",
		    oit_samples, oit_gpu_resolves, oit_gpu_resolves_declined);
}
#endif

static qboolean OIT_CreateFBO (int width, int height, GLuint depth_stencil_rb, GLuint depth_stencil_tex, int samples)
{
	GLenum status;
	GLenum drawbufs[2] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
	GLenum textarget;
	const char *resolve = "";
	int want = OIT_WantedMode ();

	/* Demand-allocate OIT/MBOIT targets (#2075 / #2076): at r_oit 0 allocate
	 * nothing, at r_oit 1 allocate only WBOIT, at r_oit 2 also allocate the
	 * fp32 MBOIT moment pair.  At 2560x1440 4x MSAA this avoids ~652 MiB of
	 * standing unused VRAM when r_oit is 0 and ~369 MiB when r_oit is 1. */
	OIT_DeleteFBO();
	if (want == 0)
		return true;
#ifdef USE_GLES
	/* ES 3.0 and WebGL2 have no multisample textures, so the two OIT
	 * targets cannot match a multisampled scene's depth.  Creating them as
	 * GL_TEXTURE_2D_MULTISAMPLE anyway failed both binds and both
	 * attachments, and the depth-only FBO left behind still checked
	 * complete: "OIT: FBO ready", drawing translucency into nothing.
	 * Under MSAA on this tier there is no OIT; sorted translucency it is.
	 * GitHub #112. */
	if (samples > 1)
	{
		Con_SafePrintf("OIT: unavailable with MSAA on the GLES tier (no multisample textures)\n");
		oit_samples = 0;
		oit_built_mode = want;
		return false;
	}
#endif
	oit_samples = (samples > 1) ? samples : 0;
#ifdef USE_SDL_GPU
	/* No multisampled texture can be sampled: multisampled renderbuffers,
	 * resolved into the 1x textures below (#340 P6e). */
	oit_gpu_resolve = R_GPU () && oit_samples > 1;
#endif
	textarget = OIT_MsTextures () ? GL_TEXTURE_2D_MULTISAMPLE : GL_TEXTURE_2D;

	/* Accumulation texture (RGBA16F). When MSAA is active these must be
	 * multisampled to share the scene's multisampled depth/stencil. */
	R_GenTextures(1, &oit_accum_tex);
	R_BindTextureForEdit (textarget, oit_accum_tex);
	if (OIT_MsTextures ())
		R_TexImage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, oit_accum_tex, oit_samples,
					   GL_RGBA16F, width, height, GL_TRUE);
	else
	{
		R_TexImage2D(GL_TEXTURE_2D, oit_accum_tex, 0, GL_RGBA16F, width, height,
				GL_RGBA, GL_FLOAT, NULL);
		R_TexSetFilter(GL_TEXTURE_2D, oit_accum_tex, GL_NEAREST, GL_NEAREST);
	}

	R_GenTextures(1, &oit_revealage_tex);
	R_BindTextureForEdit (textarget, oit_revealage_tex);
	if (OIT_MsTextures ())
		R_TexImage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, oit_revealage_tex, oit_samples,
					   GL_RGBA16F, width, height, GL_TRUE);
	else
	{
		R_TexImage2D(GL_TEXTURE_2D, oit_revealage_tex, 0, GL_RGBA16F, width, height,
				GL_RGBA, GL_FLOAT, NULL);
		R_TexSetFilter(GL_TEXTURE_2D, oit_revealage_tex, GL_NEAREST, GL_NEAREST);
	}
#ifdef USE_SDL_GPU
	if (oit_gpu_resolve &&
	    !(OIT_GpuTarget (OIT_RB_ACCUM, GL_RGBA16F, width, height, oit_accum_tex) &&
	      OIT_GpuTarget (OIT_RB_REVEAL, GL_RGBA16F, width, height, oit_revealage_tex)))
	{
		OIT_DeleteFBO();
		oit_built_mode = want;
		return false;
	}
#endif

	/* FBO with both color attachments + shared depth/stencil. The scene
	 * FBO supplies depth as either a multisampled renderbuffer (MSAA
	 * branch) or a sampler-readable texture (non-MSAA, lets Hi-Z compute
	 * read it). */
	R_GenFramebuffers(1, &oit_fbo);
	R_BindFramebuffer(GL_FRAMEBUFFER, oit_fbo);
#ifdef USE_SDL_GPU
	if (oit_gpu_resolve)
	{
		R_FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
					  GL_RENDERBUFFER, oit_ms_rb[OIT_RB_ACCUM]);
		R_FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1,
					  GL_RENDERBUFFER, oit_ms_rb[OIT_RB_REVEAL]);
	}
	else
#endif
	{
		R_FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
				       textarget, oit_accum_tex, 0);
		R_FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1,
				       textarget, oit_revealage_tex, 0);
	}
	if (depth_stencil_tex)
		R_FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
				       GL_TEXTURE_2D, depth_stencil_tex, 0);
	else
		R_FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
					  GL_RENDERBUFFER, depth_stencil_rb);
	R_DrawBuffers(2, drawbufs);

	status = R_CheckFramebufferStatus(GL_FRAMEBUFFER);
	R_BindFramebuffer(GL_FRAMEBUFFER, 0);

	if (status != GL_FRAMEBUFFER_COMPLETE)
	{
		Con_SafePrintf("OIT: FBO incomplete (status 0x%x)\n", status);
		OIT_DeleteFBO();
		oit_built_mode = want;
		return false;
	}

	oit_width = width;
	oit_height = height;
	oit_available = true;
	oit_built_mode = want;
#ifdef USE_SDL_GPU
	if (oit_gpu_resolve)
		resolve = va (", %dx MSAA resolved for compositing", oit_samples);
#endif
	Con_Diagf (GL, "OIT framebuffer: %dx%d%s\n", width, height, resolve);

#ifndef USE_GLES
	/* The MBOIT moment targets (#87), sharing the scene depth like the WBOIT
	 * pair.  Optional: without them r_oit 2 falls back to weighted blended.
	 * Allocated only when r_oit >= 2 (#2075). */
	if (want >= 2)
	{
		GLenum	fmts[2] = { GL_R32F, GL_RGBA32F };
		GLenum	cfmts[2] = { GL_RED, GL_RGBA };
		GLuint	*texs[2] = { &mboit_b0_tex, &mboit_mom_tex };
		int	k;
		qboolean	targets = true;	/* -gpu: each moment target's pair complete */

		for (k = 0; k < 2; k++)
		{
			R_GenTextures(1, texs[k]);
			R_BindTextureForEdit (textarget, *texs[k]);
			if (OIT_MsTextures ())
				R_TexImage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, *texs[k], oit_samples,
							   fmts[k], width, height, GL_TRUE);
			else
			{
				R_TexImage2D(GL_TEXTURE_2D, *texs[k], 0, fmts[k], width, height,
						cfmts[k], GL_FLOAT, NULL);
				R_TexSetFilter(GL_TEXTURE_2D, *texs[k], GL_NEAREST, GL_NEAREST);
			}
#ifdef USE_SDL_GPU
			if (oit_gpu_resolve && targets)
				targets = OIT_GpuTarget (OIT_RB_B0 + k, fmts[k], width, height, *texs[k]);
#endif
		}
		R_GenFramebuffers(1, &mboit_fbo);
		R_BindFramebuffer(GL_FRAMEBUFFER, mboit_fbo);
#ifdef USE_SDL_GPU
		if (oit_gpu_resolve)
		{
			if (oit_ms_rb[OIT_RB_B0])
				R_FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
							  GL_RENDERBUFFER, oit_ms_rb[OIT_RB_B0]);
			if (oit_ms_rb[OIT_RB_MOM])
				R_FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1,
							  GL_RENDERBUFFER, oit_ms_rb[OIT_RB_MOM]);
		}
		else
#endif
		{
			R_FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, textarget, mboit_b0_tex, 0);
			R_FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, textarget, mboit_mom_tex, 0);
		}
		if (depth_stencil_tex)
			R_FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
					       GL_TEXTURE_2D, depth_stencil_tex, 0);
		else
			R_FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
						  GL_RENDERBUFFER, depth_stencil_rb);
		R_DrawBuffers(2, drawbufs);
		status = R_CheckFramebufferStatus(GL_FRAMEBUFFER);
		R_BindFramebuffer(GL_FRAMEBUFFER, 0);
		R_BindTextureForEdit (textarget, 0);
		mboit_available = (status == GL_FRAMEBUFFER_COMPLETE) && targets;
		if (!mboit_available)
			Con_SafePrintf("OIT: MBOIT moment targets incomplete (status 0x%x); r_oit 2 falls back to 1\n", status);
#ifdef USE_SDL_GPU
		/* The moment pass blends into both; blending into R32F and
		 * RGBA32F is optional in Vulkan, where GL 4.3 requires it.
		 * Counted in renderer_status (#340 P6c). */
		else if (R_GPU () && !(RG_TargetFormatBlends (GL_R32F) && RG_TargetFormatBlends (GL_RGBA32F)))
		{
			mboit_available = false;
			Con_SafePrintf("OIT: the device cannot blend into the MBOIT moment targets (R32F, RGBA32F); "
				       "r_oit 2 falls back to 1\n");
		}
#endif
		if (!mboit_available)
			OIT_DeleteMboit ();
	}
#endif
	return true;
}

static qboolean OIT_InitShader (void)
{
	/* Created into the file-scope names, which OIT_EndTranslucency's
	 * per-frame sampler re-set names (tools/test_rg_sampler_units.py). */
	oit_resolve_prog = R_Program_Create(RPROG_OIT_RESOLVE);
	if (!oit_resolve_prog)
		return false;

	oit_resolve_loc_accum = R_ProgramSamplerLoc(oit_resolve_prog, "TexAccum");
	oit_resolve_loc_reveal = R_ProgramSamplerLoc(oit_resolve_prog, "TexReveal");
	PP_BindUniformBlock(oit_resolve_prog, "OitParams", OIT_PARAMS_UBO_BINDING, sizeof(oit_params_t));
	memset(&oit_params, 0, sizeof(oit_params));
#ifdef USE_SDL_GPU
	/* The block is oit_params itself, as BloomParams is bloom_params. */
	if (R_GPU ())
		RG_UniformBlockRegister ("OitParams", &oit_params, sizeof(oit_params));
	else
#endif
	if (!oit_ubo)
	{
		R_GenBuffers(1, &oit_ubo);
		GL_BindBuffer(GL_UNIFORM_BUFFER, oit_ubo);
		R_BufferData(GL_UNIFORM_BUFFER, sizeof(oit_params_t), NULL, GL_DYNAMIC_DRAW);
		GL_BindBuffer(GL_UNIFORM_BUFFER, 0);
	}

#ifndef USE_GLES
	/* MSAA per-sample resolve variant — best-effort. If it fails to build
	 * the MSAA OIT path is simply never selected, since oit_samples stays 0
	 * then.  Not built at all on the ES tier — see oit_resolve_frag_msaa —
	 * nor under -gpu, where its sampler2DMS can never be bound: there the
	 * MSAA targets are resolved and this 1x program composites them
	 * (#340 P6e). */
#ifdef USE_SDL_GPU
	if (!R_GPU ())
#endif
	oit_resolve_prog_msaa = R_Program_Create(RPROG_OIT_RESOLVE_MSAA);
	if (oit_resolve_prog_msaa)
	{
		oit_resolve_msaa_loc_accum = R_ProgramSamplerLoc(oit_resolve_prog_msaa, "TexAccum");
		oit_resolve_msaa_loc_reveal = R_ProgramSamplerLoc(oit_resolve_prog_msaa, "TexReveal");
		PP_BindUniformBlock(oit_resolve_prog_msaa, "OitParams", OIT_PARAMS_UBO_BINDING,
				    sizeof(oit_params_t));
	}
#endif /* !USE_GLES */

	/* GL 4.3 core profile requires a VAO bound for any draw call. */
	R_GenVertexArrays(1, &oit_resolve_vao);

	Con_Diagf (SHADER, "OIT resolve shader: ready\n");
	return true;
}

/* The per-target blend of the OIT pass being drawn, from mboit_pass:
 *   0 WBOIT          accum ONE, ONE; revealage ZERO, ONE_MINUS_SRC_COLOR
 *   1 MBOIT moments  b0 ONE, ONE;    moments ONE, ONE (both sum)
 *   2 MBOIT composite accum ONE, ONE; revealage ZERO, ONE (kept as it is)
 * In the composite GL draws one buffer, so target 1's pair is inert there;
 * -gpu keeps revealage bound (see OIT_NextPass) and this pair leaves it
 * unchanged, unread by MBOIT.
 * The pass transitions and GL_ImmEnd's per-draw re-assert both come here,
 * so the re-assert cannot hand one pass another's pair: it used to apply
 * WBOIT's unconditionally, and the moment target, blended ZERO from its
 * clear of 0, kept no moments (#587). */
void OIT_ApplyPassBlend (void)
{
	if (!oit_in_pass)
		return;
	R_SetBlendFuncIndexed (0, GL_ONE, GL_ONE);
	if (mboit_pass == 0)
		R_SetBlendFuncIndexed (1, GL_ZERO, GL_ONE_MINUS_SRC_COLOR);
	else if (mboit_pass == 1)
		R_SetBlendFuncIndexed (1, GL_ONE, GL_ONE);
	else if (mboit_pass == 2)
		R_SetBlendFuncIndexed (1, GL_ZERO, GL_ONE);
}

void OIT_BeginTranslucency (void)
{
	static const float zeroes[4] = {0.f, 0.f, 0.f, 0.f};
	static const float ones[4] = {1.f, 1.f, 1.f, 1.f};

	/* OIT_Active, not r_oit alone: map_checks suppresses OIT, and a pass
	 * begun anyway draws the plain programs' one output into two blended
	 * targets, which is undefined (#587). */
	if (!OIT_Active ())
		return;

	if (!oit_resolve_attempted)
	{
		oit_resolve_attempted = true;
		if (glDrawBuffers_fp && glClearBufferfv_fp)
			OIT_InitShader ();
		if (!(OIT_MsTextures () ? oit_resolve_prog_msaa : oit_resolve_prog))
			Con_SafePrintf ("WARNING: Order-independent transparency is unavailable.\n");
	}
	if (!(OIT_MsTextures () ? oit_resolve_prog_msaa : oit_resolve_prog))
		return;
#ifndef USE_GLES
	GL_EnsureOITShaders ();
#endif
	oit_in_pass = true;

	/* r_oit 2: the moment pass first; OIT_NextPass moves on to the
	 * composite.  Both targets sum additively. */
	if (r_oit.integer >= 2 && mboit_available)
	{
		mboit_pass = 1;
		R_BindFramebuffer(GL_FRAMEBUFFER, mboit_fbo);
		R_ClearBufferfv(GL_COLOR, 0, zeroes);
		R_ClearBufferfv(GL_COLOR, 1, zeroes);
		R_SetBlend (true);
		OIT_ApplyPassBlend ();
		R_SetDepthMask (false);
		R_SetOITMode (1, OIT_MsTextures ());
		return;
	}

	mboit_pass = 0;
	R_SetOITMode (0, false);
	R_BindFramebuffer(GL_FRAMEBUFFER, oit_fbo);
	R_ClearBufferfv(GL_COLOR, 0, zeroes);
	R_ClearBufferfv(GL_COLOR, 1, ones);

	R_SetBlend (true);
	OIT_ApplyPassBlend ();

	/* Translucent geometry reads depth but doesn't write it */
	R_SetDepthMask (false);
}

/* Moves an r_oit 2 translucency pass from moments to composite; the caller
 * draws its translucents again while this returns true (gl_rmain.c).  The
 * composite writes oit_accum_tex only, reading the moment targets through
 * MBOIT_TMU_*.  GitHub #87.  GL draws one buffer, so the OIT programs'
 * second output goes nowhere.  Vulkan wants a target behind every output
 * (Undefined-Value-ShaderOutputNotConsumed on out_reveal), so -gpu keeps
 * revealage bound: oit.inc writes 0 to it in this mode and the pass blends
 * ZERO, ONE, so it is left as it was, and MBOIT never reads it. */
qboolean OIT_NextPass (void)
{
	static const float zeroes[4] = {0.f, 0.f, 0.f, 0.f};
	GLenum	one = GL_COLOR_ATTACHMENT0;
	GLenum	textarget = OIT_MsTextures () ? GL_TEXTURE_2D_MULTISAMPLE : GL_TEXTURE_2D;

	if (!oit_in_pass || mboit_pass != 1)
		return false;

	mboit_pass = 2;
#ifdef USE_SDL_GPU
	/* the composite pass reads the moments: 1x, resolved (#340 P6e) */
	if (oit_gpu_resolve)
	{
		OIT_GpuResolve (OIT_RB_B0);
		OIT_GpuResolve (OIT_RB_MOM);
	}
#endif
	R_BindFramebuffer(GL_FRAMEBUFFER, oit_fbo);
#ifdef USE_SDL_GPU
	if (!R_GPU ())
#endif
	R_DrawBuffers(1, &one);
	R_ClearBufferfv(GL_COLOR, 0, zeroes);
	R_SetBlend (true);
	OIT_ApplyPassBlend ();
	R_SetDepthMask (false);

	R_BindTextureTarget (OIT_MsTextures () ? MBOIT_TMU_B0_MS : MBOIT_TMU_B0, textarget, mboit_b0_tex);
	R_BindTextureTarget (OIT_MsTextures () ? MBOIT_TMU_MOM_MS : MBOIT_TMU_MOM, textarget, mboit_mom_tex);

	R_SetOITMode (2, OIT_MsTextures ());
	return true;
}

/* True while translucents are being drawn for a pass that will be drawn
 * again: the r_oit 2 moment pass.  Draw code that consumes a list as it
 * draws it (R_DrawWaterSurfaces nulls its texture chains) keeps it for the
 * composite.  GitHub #87. */
qboolean OIT_KeepChains (void)
{
	return oit_in_pass && mboit_pass == 1;
}

void OIT_EndTranslucency (GLuint scene_fbo)
{
	GLenum textarget;
	GLuint prog;
	qboolean cull_was_on, mboit;
	GLint saved_viewport[4];

	/* pairs with OIT_BeginTranslucency, whichever way it decided */
	if (!oit_in_pass)
		return;

	textarget = OIT_MsTextures () ? GL_TEXTURE_2D_MULTISAMPLE : GL_TEXTURE_2D;
	prog = OIT_MsTextures () ? oit_resolve_prog_msaa : oit_resolve_prog;

	oit_in_pass = false;

	/* r_oit 2: the composite left oit_accum_tex holding transmittance-
	 * weighted colour; resolve it with b0 standing in for revealage. */
	mboit = (mboit_pass == 2);
	if (mboit_pass)
	{
		GLenum	two[2] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
		GLenum	mt = OIT_MsTextures () ? GL_TEXTURE_2D_MULTISAMPLE : GL_TEXTURE_2D;

		R_BindFramebuffer(GL_FRAMEBUFFER, oit_fbo);
		R_DrawBuffers(2, two);
		R_BindTextureTarget (OIT_MsTextures () ? MBOIT_TMU_B0_MS : MBOIT_TMU_B0, mt, 0);
		R_BindTextureTarget (OIT_MsTextures () ? MBOIT_TMU_MOM_MS : MBOIT_TMU_MOM, mt, 0);
		R_SetOITMode (0, false);
		mboit_pass = 0;
	}

	cull_was_on = R_GetCull();
	R_GetViewport(saved_viewport);

#ifdef USE_SDL_GPU
	/* what the resolve reads, 1x (#340 P6e); r_oit 2's b0 was resolved
	 * for the composite pass and has not been drawn into since */
	if (oit_gpu_resolve)
	{
		OIT_GpuResolve (OIT_RB_ACCUM);
		if (!mboit)
			OIT_GpuResolve (OIT_RB_REVEAL);
	}
#endif
	R_BindFramebuffer(GL_FRAMEBUFFER, scene_fbo);

	R_UseProgram (prog);

	R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	R_SetBlend (true);
	R_SetDepthMask (false);
	R_SetDepthTest (false);

	R_BindTextureTarget (0, textarget, oit_accum_tex);
	R_BindTextureTarget (1, textarget, mboit ? mboit_b0_tex : oit_revealage_tex);

	if (OIT_MsTextures ())
	{
		R_ProgramSamplerUnit(oit_resolve_prog_msaa, oit_resolve_msaa_loc_accum, "TexAccum", 0);
		R_ProgramSamplerUnit(oit_resolve_prog_msaa, oit_resolve_msaa_loc_reveal, "TexReveal", 1);
	}
	else
	{
		R_ProgramSamplerUnit(oit_resolve_prog, oit_resolve_loc_accum, "TexAccum", 0);
		R_ProgramSamplerUnit(oit_resolve_prog, oit_resolve_loc_reveal, "TexReveal", 1);
	}
	oit_params.p[0] = mboit ? 1 : 0;
#ifdef USE_SDL_GPU
	if (R_GPU ())
		RG_UniformBlockFlushed ("OitParams");
	else
#endif
	{
		GL_BindBuffer(GL_UNIFORM_BUFFER, oit_ubo);
		R_BufferSubData(GL_UNIFORM_BUFFER, 0, sizeof(oit_params), &oit_params);
		GL_BindBuffer(GL_UNIFORM_BUFFER, 0);
		GL_BindBufferBase(GL_UNIFORM_BUFFER, OIT_PARAMS_UBO_BINDING, oit_ubo);
	}

	/* Full-buffer for the resolve triangle, but SAVED and put back below.
	 * The scene's viewport is not the whole buffer: R_SetupGL() derives it
	 * from r_refdef.vrect, and SCR_CalcRefdef() gives the status bar 36 lines
	 * whenever viewsize < 110, so the 3D view is (0,36,W,H-36).  Leaving the
	 * full-buffer viewport behind put everything drawn after this -- glows,
	 * viewmodel, mirror, the bbox/pointfile debug draws -- through a different
	 * viewport transform than the world it is meant to sit on: same clip
	 * coords, so a downward shift plus a vertical stretch.  Measured at
	 * 640x480 viewsize 100, the mana-orb glows landed 24 px below their orbs
	 * while the world stayed pixel-identical.  uhexen2-osya.
	 *
	 * Same reasoning as the cull-state save/restore below, and the same
	 * mid-frame reason it has to be a restore and not a re-assert: this runs
	 * between R_RenderScene and those passes, none of which set a viewport of
	 * their own.  Queried rather than recomputed so a caller that arrives with
	 * some other viewport gets its own back. */
	R_SetViewport(0, 0, pp_width, pp_height);
	R_SetColorMask (true, true, true, true);

	/* The resolve triangle is counter-clockwise in NDC, i.e. front-facing,
	 * and this engine culls FRONT faces (gl_vidsdl.c :: GL_Init(), and
	 * R_SetupGL re-asserts it every frame when gl_cull is on).  Leave culling
	 * enabled and the whole fullscreen triangle is thrown away before
	 * rasterisation: accum and revealage are written correctly and then
	 * composited nowhere, so every translucent thing routed through OIT --
	 * sprites, particles, translucent water -- renders as absolutely nothing.
	 * That is uhexen2-z4r1, and uhexen2-a0hp / uhexen2-mex9 before it; it
	 * looked hardware-specific only because nobody had reproduced it on a
	 * second stack.  PP_BlitWith3DEffects and the final blit both disable
	 * culling before their fullscreen draws; this one has to as well.
	 *
	 * Restored rather than left off, because unlike those two this runs
	 * mid-frame -- R_DrawAllGlows, R_DrawViewModel and R_Mirror all draw
	 * after it and expect the scene's cull state.  Read back rather than
	 * assumed, since gl_cull 0 legitimately leaves it off; the read is off
	 * gl_pipeline.c's shadow, which knows it exactly and for free. */
	R_SetCull (false);

	/* GL 4.3 core profile requires a VAO bound for glDrawArrays. */
	R_BindVertexArray(oit_resolve_vao);
	R_DrawArrays(GL_TRIANGLES, 0, 3);
	R_BindVertexArray(0);

	if (cull_was_on)
		R_SetCull (true);

	R_SetViewport(saved_viewport[0], saved_viewport[1],
		      saved_viewport[2], saved_viewport[3]);

	R_BindTextureTarget (1, textarget, 0);
	R_UseProgram (0);
	R_SetDepthTest (true);
	R_SetDepthMask (true);
	R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

qboolean OIT_Active (void)
{
	/* The cube target has its own depth, not the scene's OIT attachments. */
	if (r_envmap)
		return false;
	/* map_checks suppresses the pass without tearing the pipeline down, so
	 * the mapper sees unordered translucency the way a plain blend gives it
	 * and toggling the mode back off restores OIT with no vid_restart.
	 * uhexen2-a5nn.34 */
	if (map_checks.integer)
		return false;
	return oit_available && r_oit.integer && HW_OIT_HAS_BLEND_FUNCI;
}

qboolean OIT_InPass (void)
{
	return oit_in_pass;
}

/* The scene FBO only while this frame renders into it.  pp_fbo outlives the
 * chain: when nothing needs post any more (r_ssao 1 -> 0 at runtime, #539)
 * it stays allocated, and handing it out made Hi-Z build from, and soft
 * particles match formats against, a buffer nothing draws into. */
GLuint GL_GetSceneFBO (void)
{
	return pp_active ? pp_fbo : 0;
}

int GL_PostProcess_SceneFBOSamples (void)
{
	return GL_GetSceneFBO () ? pp_samples : 0;
}

#ifdef USE_SDL_GPU
void GL_PostProcess_GPUStatus (void)
{
	Con_Printf ("[RENDERER] MSAA: vid_fsaa %d, the scene %dx (gl_max_samples %d), %s; %lu MSAA scene "
		    "FBOs built under -gpu, Hi-Z, soft particles and SSAO off with them\n",
		    vid_config_fsaa.integer, pp_samples, gl_max_samples,
		    pp_samples > 1 ? "through the post-process chain and its resolve" : "off",
		    pp_msaa_fbos);
}
#endif

GLuint GL_PostProcess_GetSceneDepthTex (void)
{
	return pp_active ? pp_depth_tex : 0;	/* 0 in the MSAA branch too */
}

/* ------------------------------------------------------------------ */
/* Soft-particle depth snapshot (uhexen2-mf9u)                         */
/* ------------------------------------------------------------------ */

static void PP_DeleteSoftDepth (void)
{
	if (soft_depth_tex) { R_DeleteTextures (1, &soft_depth_tex); soft_depth_tex = 0; }
	if (soft_depth_fbo) { R_DeleteFramebuffers(1, &soft_depth_fbo); soft_depth_fbo = 0; }
	soft_depth_w = soft_depth_h = 0;
	soft_depth_fmt = 0;
	soft_depth_valid = false;
}

void GL_SoftDepth_Capture (qboolean coronas)
{
	GLenum	fmt, attach, status;
	GLuint	prev_draw = 0, prev_read = 0;
	int	w = glwidth, h = glheight;	/* pp rebinds these to the scaled scene size */
	qboolean	packed;

	soft_depth_valid = false;
	soft_depth_resolved = false;
	if (r_envmap)
		return;

	if ((!r_softparticles.integer && !coronas) ||
	    !glBlitFramebuffer_fp || w <= 0 || h <= 0)
		return;

	/* MSAA scene: resolving a multisampled depth buffer down to one sample
	 * is implementation-defined, so the snapshot would not reliably match
	 * what the depth test actually compared against.  Skip and let sprites
	 * keep the hard cut rather than fade against a guess.  Mirrors how
	 * R_BuildHiZForNextFrame declines the same path.  The coronas still take
	 * the copy: which sample it holds moves a 16-tap visible fraction by a
	 * tap at an edge, and a light with none would never fade (#1304 L6).
	 * SDL_GPU can only copy single-sampled depth, so leave the coronas
	 * to their BSP trace there rather than request an unsupported blit. */
	if (GL_GetSceneFBO () && pp_samples > 1)
	{
		if (!coronas
#ifdef USE_SDL_GPU
		    || R_GPU ()
#endif
		   )
			return;
		soft_depth_resolved = true;
	}

	/* glBlitFramebuffer wants matching depth formats.  The scene FBO carries
	 * packed depth/stencil; the default-framebuffer case mirrors the format
	 * the Hi-Z standalone resolve has been blitting from fb 0 since
	 * uhexen2-9912.  Under -gpu framebuffer 0 is a render target too, in
	 * the scene's own depth format, which is what GL_DEPTH24_STENCIL8 names
	 * there (rg_resource.c RGT_Format); the backend copies depth only
	 * between textures of one format, so both sources take that (#340 P4b). */
	packed = GL_GetSceneFBO () != 0;
#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		/* A snapshot the device cannot sample binds a placeholder, read as
		 * the near plane: every soft sprite would fade out entirely. */
		if (!RG_DepthSampled ())
			return;
		packed = true;
	}
#endif
	if (packed)	{ fmt = GL_DEPTH24_STENCIL8;  attach = GL_DEPTH_STENCIL_ATTACHMENT; }
	else		{ fmt = GL_DEPTH_COMPONENT24; attach = GL_DEPTH_ATTACHMENT; }

	if (soft_depth_tex && soft_depth_fbo &&
	    soft_depth_w == w && soft_depth_h == h && soft_depth_fmt == fmt)
		goto blit;

	PP_DeleteSoftDepth();

	R_GenTextures(1, &soft_depth_tex);
	R_BindTextureForEdit (GL_TEXTURE_2D, soft_depth_tex);
	R_TexImage2D(GL_TEXTURE_2D, soft_depth_tex, 0, fmt, w, h,
			(fmt == GL_DEPTH24_STENCIL8) ? GL_DEPTH_STENCIL : GL_DEPTH_COMPONENT,
			(fmt == GL_DEPTH24_STENCIL8) ? GL_UNSIGNED_INT_24_8 : GL_UNSIGNED_INT,
			NULL);
	R_TexSetFilter(GL_TEXTURE_2D, soft_depth_tex, GL_NEAREST, GL_NEAREST);
	R_TexSetWrap(GL_TEXTURE_2D, soft_depth_tex, GL_CLAMP_TO_EDGE);
	R_BindTextureForEdit (GL_TEXTURE_2D, 0);

	prev_draw = R_FramebufferBinding(GL_DRAW_FRAMEBUFFER_BINDING);
	R_GenFramebuffers(1, &soft_depth_fbo);
	R_BindFramebuffer(GL_DRAW_FRAMEBUFFER, soft_depth_fbo);
	R_FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, attach,
			       GL_TEXTURE_2D, soft_depth_tex, 0);
	/* Depth-only FBO needs DRAW_BUFFER = NONE for completeness on strict
	 * drivers; it is only ever a blit destination. */
	{
		GLenum none = GL_NONE;
		R_DrawBuffers(1, &none);
	}
	status = R_CheckFramebufferStatus(GL_DRAW_FRAMEBUFFER);
	R_BindFramebuffer(GL_DRAW_FRAMEBUFFER, prev_draw);
	if (status != GL_FRAMEBUFFER_COMPLETE)
	{
		Con_DPrintf("Soft particles: depth FBO incomplete (0x%x)\n", status);
		PP_DeleteSoftDepth();
		return;
	}

	soft_depth_w = w;
	soft_depth_h = h;
	soft_depth_fmt = fmt;

blit:
	/* Read from whatever the scene is currently drawing into — pp_fbo when
	 * postprocess is up, the default framebuffer otherwise, and either one
	 * again on the mirror pass.  GL_NEAREST is the only legal depth filter. */
	prev_draw = R_FramebufferBinding(GL_DRAW_FRAMEBUFFER_BINDING);
	prev_read = R_FramebufferBinding(GL_READ_FRAMEBUFFER_BINDING);
	R_BindFramebuffer(GL_READ_FRAMEBUFFER, prev_draw);
	R_BindFramebuffer(GL_DRAW_FRAMEBUFFER, soft_depth_fbo);
	soft_depth_valid = R_BlitFramebuffer(0, 0, w, h, 0, 0, w, h,
					     GL_DEPTH_BUFFER_BIT, GL_NEAREST);
	R_BindFramebuffer(GL_DRAW_FRAMEBUFFER, prev_draw);
	R_BindFramebuffer(GL_READ_FRAMEBUFFER, prev_read);
}

GLuint GL_SoftDepth_GetTex (void)
{
	return (soft_depth_valid && !soft_depth_resolved) ? soft_depth_tex : 0;
}

GLuint GL_CoronaDepth_GetTex (void)
{
	return soft_depth_valid ? soft_depth_tex : 0;
}

qboolean GL_PostProcess_GetSceneSize (int *w, int *h)
{
	if (!pp_initialized || !GL_GetSceneFBO () || pp_width <= 0 || pp_height <= 0)
		return false;
	if (w) *w = pp_width;
	if (h) *h = pp_height;
	return true;
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

void GL_PostProcess_Init (void)
{
	static qboolean registered;

	/* The console outlives the graphics context. Register its controls
	 * once, but always rebuild the context-owned resources below. */
	if (!registered)
	{
		Cvar_RegisterVariable(&r_scale);
		Cvar_RegisterVariable(&r_softemu);
		Cvar_RegisterVariable(&r_dither);
		Cvar_RegisterVariable(&r_softemu_dither_screen);
		Cvar_RegisterVariable(&r_softemu_dither_texture);
		Cvar_RegisterVariable(&r_softemu_lightmap_banding);
		Cvar_RegisterVariable(&r_softemu_mdl_warp);
		Cvar_RegisterVariable(&r_softemu_spans);
		Cvar_RegisterVariable(&r_softemu_metric);
		Cvar_RegisterVariable(&r_hdr);
		Cvar_RegisterVariable(&r_hdr_exposure);
		Cvar_RegisterVariable(&r_hdr_irisadaptation);
		Cvar_RegisterVariable(&r_hdr_irisadaptation_multiplier);
		Cvar_RegisterVariable(&r_hdr_irisadaptation_minvalue);
		Cvar_RegisterVariable(&r_hdr_irisadaptation_maxvalue);
		Cvar_RegisterVariable(&r_hdr_irisadaptation_fade_down);
		Cvar_RegisterVariable(&r_hdr_irisadaptation_fade_up);
		Cmd_AddCommand ("r_hdr_irisadaptation_status", PP_AutoExposureStatus_f);
		Cvar_RegisterVariable(&r_oit);
		Cvar_RegisterVariable(&r_bloom);
		Cvar_RegisterVariable(&r_bloom_intensity);
		Cvar_RegisterVariable(&r_bloom_threshold);
		Cvar_RegisterVariable(&r_js_display);
		Cvar_RegisterVariable(&gl_gamma_level);
		Cvar_RegisterVariable(&gl_contrast_level);
		Cvar_RegisterVariable(&gl_overbright_level);
		Cvar_RegisterVariable(&gl_bloom);
		Cvar_RegisterVariable(&gl_bloom_alpha);
		Cvar_RegisterVariable(&gl_bloom_intensity);
		Cvar_RegisterVariable(&gl_bloom_darken);
		Cvar_RegisterVariable(&gl_bloom_diamond_size);
		Cvar_RegisterVariable(&gl_bloom_sample_size);
		Cvar_RegisterVariable(&gl_bloom_fast_sample);
		Cvar_RegisterVariable(&waterscreendeform);
		Cvar_RegisterVariable(&r_dof);
		Cvar_RegisterVariable(&r_dof_focus);
		Cvar_RegisterVariable(&r_dof_range);
		Cvar_RegisterVariable(&r_dof_strength);
		Cvar_RegisterVariable(&r_ssr);
		Cvar_RegisterVariable(&r_ssr_strength);
		Cvar_RegisterVariable(&r_ssr_maxsteps);
		Cvar_RegisterVariable(&r_ssr_maxdist);
		Cvar_RegisterVariable(&r_ssr_thickness);
		Cvar_RegisterVariable(&r_ssr_slope);
		Cvar_RegisterVariable(&r_sunshafts);
		Cvar_RegisterVariable(&r_sunshafts_intensity);
		Cvar_RegisterVariable(&r_sunshafts_decay);
		Cvar_RegisterVariable(&r_sunshafts_density);
		Cvar_RegisterVariable(&r_sunshafts_weight);
		Cvar_RegisterVariable(&r_sunshafts_samples);
		Cvar_RegisterVariable(&r_sunshafts_dir);
		Cvar_RegisterVariable(&r_sunshafts_color);
		Cvar_RegisterVariable(&r_projection);
		Cvar_RegisterVariable(&ffov);
		Cvar_RegisterVariable(&r_projection_size);
		Cvar_RegisterVariable(&r_softparticles);
		Cvar_RegisterVariable(&r_softparticles_scale);
		Cvar_RegisterVariable(&r_pp_time);
		Cvar_RegisterVariable(&r_postprocshader);
		Cvar_RegisterVariable(&r_postprocshader_strength);
		Cmd_AddCommand ("r_postprocshader_list", PP_PostProcShaderList_f);
		Cmd_AddCommand ("r_postprocshader_reload", PP_PostProcShaderReload_f);

		Cvar_SetCallback(&r_hdr, PP_FormatChanged);
		Cvar_SetCallback(&r_bloom, PP_FormatChanged);
		Cvar_SetCallback(&r_js_display, PP_FormatChanged);
		Cvar_SetCallback(&gl_bloom, PP_FormatChanged);
		Cvar_SetCallback(&r_dof, PP_DofChanged);
		Cvar_SetCallback(&r_ssr, PP_FormatChanged);
		Cvar_SetCallback(&r_sunshafts, PP_FormatChanged);
		Cvar_SetCallback(&r_projection, PP_FormatChanged);
		Cvar_SetCallback(&r_softemu_metric, PP_MetricChanged);
		Cvar_SetCallback(&r_postprocshader, PP_PostProcShaderChanged);
#ifndef USE_GLES
		Cmd_AddCommand ("r_softemu_lutcheck", PP_LutCheck_f);
#endif
		registered = true;
	}

	/* Report only -- deliberately NOT Cvar_Set("r_hdr", "0"), which is what
	 * d2c46f078 did here.  PP_HDRActive() already gates every functional
	 * reader, so an archived r_hdr 1 cannot reach an RGBA16F allocation on a
	 * context without EXT_color_buffer_float; resetting the cvar would only
	 * rewrite the config of somebody who also plays on a desktop.  Same
	 * reasoning as the r_oit note directly below. */
	if (r_hdr.integer && !gl_renderer_caps.float_color_buffer)
		Con_SafePrintf("[RENDERER] Floating-point render targets unavailable; HDR inactive\n");

	/* r_oit used to be force-reset to 0 here, discarding an archived 1 on
	 * every startup, because OIT rendered nothing at all.  That was
	 * uhexen2-z4r1: the resolve's fullscreen triangle was front-face culled,
	 * so correctly filled accum/revealage buffers were composited nowhere.
	 * Fixed in 8dcbc6284, so the workaround is now hiding a fixed bug and
	 * stopping anybody from accumulating playtime on the feature.
	 *
	 * Still defaults to 0 -- WBOIT is an approximation, not a free upgrade,
	 * and this only lets the setting persist for someone who opts in.
	 * uhexen2-hhs1. */

	pp_initialized = false;
	pp_active = false;
	pp_fbo = 0;
	pp_color_tex = 0;
	pp_depth_rb = 0;
	pp_depth_tex = 0;
	pp_program = 0;
	pp_width = pp_height = 0;
	/* Context is new — drop the old names rather than deleting them. */
	soft_depth_fbo = 0;
	soft_depth_tex = 0;
	soft_depth_w = soft_depth_h = 0;
	soft_depth_fmt = 0;
	soft_depth_valid = false;
	/* The post-process uniform buffers (#450) are names in the same dead
	 * context; their creation paths test for 0 (oit_ubo, pp_*_ubo) or
	 * regenerate unconditionally (bloom_ubo). */
	oit_ubo = 0;
	oit_built_mode = 0;
	bloom_ubo = 0;
	dof_ubo = 0;
	dof_prog = 0;
	dof_vao = 0;
	ae_ubo = 0;
	ae_prog = 0;
	ae_vao = 0;
	ssr_ubo = 0;
	ssr_prog = 0;
	ssr_vao = 0;
	ssr_fbo = ssr_tex = 0;
	ssr_depth_fbo = ssr_depth_tex = 0;
	ssr_view_valid = false;
	sunshaft_ubo = 0;
	sunshaft_prog = 0;
	sunshaft_vao = 0;
	sunshaft_fbo = sunshaft_tex = 0;
	sunshaft_occ_fbo = sunshaft_occ_tex = 0;
	sunshaft_depth_tex = 0;
	sunshaft_view_valid = false;
	proj_ubo = 0;
	proj_prog = 0;
	proj_vao = 0;
	proj_fbo = proj_tex = 0;
	proj_cube_fbo = proj_cube_tex = proj_cube_depth = 0;
	proj_cube_size = 0;
	proj_cube_fmt = 0;
	proj_capturing = proj_captured = proj_cube_failed = false;
	memset (ae_fbo, 0, sizeof(ae_fbo));
	memset (ae_tex, 0, sizeof(ae_tex));
	memset (ae_exp_fbo, 0, sizeof(ae_exp_fbo));
	memset (ae_exp_tex, 0, sizeof(ae_exp_tex));
	ae_time = 0.0;
	ae_failed = false;
	pp_vert_ubo = 0;
	pp_frag_ubo = 0;

	/* GL 4.3: shaders always available */

	/* check for FBO function pointers */
#ifndef USE_GLES
#ifdef USE_SDL_GPU
	/* -gpu loads no GL library, so every lookup here would return NULL and
	 * overwrite rg_null.c's stub for the same pointer (#340). */
	if (!R_GPU())
#endif
	{
		if (!hw_gl_framebuffers ())
		{
			Con_SafePrintf("PostProcess: FBO functions not available\n");
			return;
		}
	}
#endif /* !USE_GLES */

	if (!PP_InitShader())
	{
		Con_SafePrintf("PostProcess: shader init failed\n");
		return;
	}

	pp_initialized = true;
	Con_Diagf (GL, "Post-processing: gamma and contrast available\n");
	oit_resolve_attempted = false;
	bloom_attempted = dof_attempted = exposure_attempted = ssr_attempted = sunshaft_attempted = proj_attempted = false;
	/* A restart keeps the cvar but loses the context and its program. */
	PP_DofChanged (&r_dof);
}

void GL_PostProcess_Shutdown (void)
{
	R_PipelineForgetProgram ();	/* GL reuses program names */
	OIT_DeleteFBO();
	if (oit_resolve_prog) { R_DeleteProgram(oit_resolve_prog); oit_resolve_prog = 0; }
	if (oit_resolve_prog_msaa) { R_DeleteProgram(oit_resolve_prog_msaa); oit_resolve_prog_msaa = 0; }
	if (oit_ubo) { GL_ForgetBuffer(oit_ubo); glDeleteBuffers_fp(1, &oit_ubo); oit_ubo = 0; }
	if (bloom_ubo) { GL_ForgetBuffer(bloom_ubo); glDeleteBuffers_fp(1, &bloom_ubo); bloom_ubo = 0; }
	if (bloom_bright_prog) { R_DeleteProgram(bloom_bright_prog); bloom_bright_prog = 0; }
	if (bloom_down_prog) { R_DeleteProgram(bloom_down_prog); bloom_down_prog = 0; }
	if (bloom_up_prog) { R_DeleteProgram(bloom_up_prog); bloom_up_prog = 0; }
	if (bloom_dummy_vao) { R_DeleteVertexArrays(1, &bloom_dummy_vao); bloom_dummy_vao = 0; }
	if (dof_ubo) { GL_ForgetBuffer(dof_ubo); glDeleteBuffers_fp(1, &dof_ubo); dof_ubo = 0; }
	if (dof_prog) { R_DeleteProgram(dof_prog); dof_prog = 0; }
	if (dof_vao) { R_DeleteVertexArrays(1, &dof_vao); dof_vao = 0; }
	if (ae_ubo) { GL_ForgetBuffer(ae_ubo); glDeleteBuffers_fp(1, &ae_ubo); ae_ubo = 0; }
	if (ae_prog) { R_DeleteProgram(ae_prog); ae_prog = 0; }
	if (ae_vao) { R_DeleteVertexArrays(1, &ae_vao); ae_vao = 0; }
	if (ssr_ubo) { GL_ForgetBuffer(ssr_ubo); glDeleteBuffers_fp(1, &ssr_ubo); ssr_ubo = 0; }
	if (ssr_prog) { R_DeleteProgram(ssr_prog); ssr_prog = 0; }
	if (ssr_vao) { R_DeleteVertexArrays(1, &ssr_vao); ssr_vao = 0; }
	ssr_view_valid = false;
	if (sunshaft_ubo) { GL_ForgetBuffer(sunshaft_ubo); glDeleteBuffers_fp(1, &sunshaft_ubo); sunshaft_ubo = 0; }
	if (sunshaft_prog) { R_DeleteProgram(sunshaft_prog); sunshaft_prog = 0; }
	if (sunshaft_vao) { R_DeleteVertexArrays(1, &sunshaft_vao); sunshaft_vao = 0; }
	sunshaft_view_valid = false;
	if (proj_ubo) { GL_ForgetBuffer(proj_ubo); glDeleteBuffers_fp(1, &proj_ubo); proj_ubo = 0; }
	if (proj_prog) { R_DeleteProgram(proj_prog); proj_prog = 0; }
	if (proj_vao) { R_DeleteVertexArrays(1, &proj_vao); proj_vao = 0; }
	PP_DeleteProjectionCube ();
	proj_capturing = proj_captured = proj_cube_failed = false;
	PP_DeleteAutoExposureTargets ();
	ae_failed = false;
	if (pp_vert_ubo) { GL_ForgetBuffer(pp_vert_ubo); glDeleteBuffers_fp(1, &pp_vert_ubo); pp_vert_ubo = 0; }
	if (pp_frag_ubo) { GL_ForgetBuffer(pp_frag_ubo); glDeleteBuffers_fp(1, &pp_frag_ubo); pp_frag_ubo = 0; }
	PP_DeleteFBO();
	PP_DeleteNativeFBO();
	PP_DeleteSoftDepth();
	if (pp_program)
	{
		R_DeleteProgram(pp_program);
		pp_program = 0;
	}
	if (pp_palette_lut)
	{
		R_DeleteTextures (1, &pp_palette_lut);
		pp_palette_lut = 0;
	}
	if (pp_colormap_lut)
	{
		R_DeleteTextures (1, &pp_colormap_lut);
		pp_colormap_lut = 0;
	}
	PP_FreePaletteGPU();
	pp_lut_built = false;
	pp_lut_metric = SOFTEMU_METRIC_COUNT;
	pp_initialized = false;
	pp_active = false;
	pp_native_active = false;
	pp_prev_yaw = pp_prev_pitch = 0.0f;
	pp_fbo_failed = false;
	if (pp_copyback_tex) { R_DeleteTextures (1, &pp_copyback_tex); pp_copyback_tex = 0; }
	pp_copyback_w = pp_copyback_h = 0;
}

/*
=================
PP_ApplySampleShading

vid_fsaamode, applied to the scene FBO for the 3D pass only.

Three conditions, and all three are load-bearing.  The driver has to have
glMinSampleShading at all (GL 4.0; the ES/WebGL2 tier has neither the entry
point nor the extension, which is why gl_renderer_caps carries the answer
rather than this file guessing).  The target has to be genuinely multisampled,
because GL_SAMPLE_SHADING against a single-sample framebuffer is a no-op that
still costs a state change every frame.  And the player has to have asked,
because shading every sample is supersampling and priced like it.

Turned off again in End3D rather than left on: the resolve blit and everything
2D draw after it render to single-sample targets, where the state is dead
weight at best.
=================
*/
static void PP_ApplySampleShading (void)
{
#ifndef USE_GLES
	static float	pp_reported_frac = -1.0f;
	float		frac;

#ifdef USE_SDL_GPU
	/* No sample-rate shading in SDL_GPU: GL_SetSampleShading's -gpu arm
	 * counts the ask (#340 P6d, Q10). */
	if (R_GPU ())
	{
		if (pp_samples > 1 && vid_fsaamode.value > 0.0f)
			GL_SetSampleShading (q_min (vid_fsaamode.value, 1.0f));
		return;
	}
#endif
	if (!gl_renderer_caps.sample_shading || pp_samples <= 1)
		return;

	frac = vid_fsaamode.value;
	if (frac < 0.0f)
		frac = 0.0f;
	else if (frac > 1.0f)
		frac = 1.0f;

	GL_SetSampleShading (frac);

	/* Reported on change only -- per frame it would be a wall of text, and
	 * never reported at all leaves no way to tell "the cvar did nothing"
	 * from "the cvar was never reached", which are different bugs.  The
	 * three preconditions above are all silent failures otherwise. */
	if (frac != pp_reported_frac)
	{
		pp_reported_frac = frac;
		Con_Diagf (GL, "Sample shading: %s (%.2f of %d samples)\n",
			   (frac > 0.0f) ? "on" : "off", frac, pp_samples);
	}
#endif
}

static void PP_EndSampleShading (void)
{
#ifndef USE_GLES
	if (gl_renderer_caps.sample_shading)
		GL_SetSampleShading (0.0f);
#endif
}

void GL_PostProcess_BeginFrame (void)
{
	int w, h;
	float scale;

	pp_active = false;
	pp_native_active = false;
	pp_js_display = r_js_display.integer != 0;
	if (!pp_initialized)
		return;
	/* Config can enable a pass before its change callback is installed.
	 * Build only the passes this frame can use, once per context. */
	if (!exposure_attempted && r_hdr_irisadaptation.integer && PP_HDRActive ())
	{
		exposure_attempted = true;
		PP_InitAutoExposureShader ();
	}
	if (!ssr_attempted && r_ssr.integer)
	{
		ssr_attempted = true;
		PP_InitSsrShader ();
	}
	if (!sunshaft_attempted && r_sunshafts.integer)
	{
		sunshaft_attempted = true;
		PP_InitSunShaftShader ();
	}
	if (!proj_attempted && PROJ_ClampMode (r_projection.integer) != PROJ_RECTILINEAR)
	{
		proj_attempted = true;
		PP_InitProjectionShader ();
	}
	proj_captured = false;
	if (!bloom_attempted && (PP_BloomOn () ||
	    (pp_js_display && gl_bloom.integer && gl_bloom_alpha.value > 0)))
		PP_InitBloomShaders ();

	/* Release OIT/MBOIT targets the frame r_oit returns to 0, even if no
	 * other post-process pass keeps PP_NeedsPostProcess() true (#2075). */
	if (OIT_WantedMode () == 0 && (oit_fbo || mboit_fbo || oit_built_mode != 0))
		OIT_DeleteFBO ();

	if (!PP_NeedsPostProcess())
		return;

	/* clamp render scale */
	scale = r_scale.value;
	if (scale < 0.25f) scale = 0.25f;
	if (scale > 1.0f) scale = 1.0f;

	/* get current viewport size, apply scale */
	w = (int)(glwidth * scale);
	h = (int)(glheight * scale);
	if (w <= 0 || h <= 0)
		return;

	/* (re)create FBO if size changed — MSAA changes go through
	 * vid_restart which destroys and recreates everything */
	if (pp_fbo_failed)
	{
		static qboolean warned;
#ifdef USE_SDL_GPU
		/* The copyback reads the framebuffer back (R_TexCopySubImage2D),
		 * which -gpu does not do: with no FBO, no post-process. */
		if (R_GPU ())
		{
			if (!warned)
			{
				Con_Printf("PostProcess: FBO failed, post-process off under -gpu\n");
				warned = true;
			}
			return;
		}
#endif
		if (!warned)
		{
			Con_Printf("PostProcess: FBO failed, using copyback fallback for gamma/contrast\n");
			warned = true;
		}
		/* No FBO — scene renders to default framebuffer.
		 * EndFrame will copy backbuffer to texture and apply shader. */
		pp_active = true;
		pp_saved_glwidth = glwidth;
		pp_saved_glheight = glheight;
		return;
	}
	if (w != pp_width || h != pp_height || pp_rebuild_pending)
	{
		pp_rebuild_pending = false;
		if (!PP_CreateFBO(w, h))
			return;
	}
	else if (OIT_WantedMode () != oit_built_mode)
	{
		int want = OIT_WantedMode ();

		if (want == 1 && oit_built_mode == 2 && oit_available)
		{
			OIT_DeleteMboit ();
			oit_built_mode = 1;
		}
		else
			OIT_CreateFBO (pp_width, pp_height, pp_depth_rb, pp_depth_tex, pp_samples);
	}

	/* save original viewport and override with scaled resolution */
	pp_saved_glwidth = glwidth;
	pp_saved_glheight = glheight;
	glwidth = w;
	glheight = h;

	/* bind scene FBO */
	R_BindFramebuffer(GL_FRAMEBUFFER, pp_fbo);
	PP_ApplySampleShading ();
	pp_active = true;
}

/* Apply warp+blur shader to src_tex into the currently-bound framebuffer.
 * Uses identity gamma/contrast/fxaa — 3D-scene effects only. */
/* exposure_tex: r_hdr_irisadaptation's 1x1 exposure to multiply the scene
 * by (End3D, PP_AutoExposureMeasure's), or 0 for none. */
static void PP_BlitWith3DEffects (GLuint src_tex, int w, int h, float warp, float blur, float scale,
				  GLuint exposure_tex)
{
	R_SetDepthTest (false);
	R_SetBlend (false);
	R_SetCull (false);

	GL_MatrixMode(GL_MAT_PROJECTION);
	GL_PushMatrix();
	GL_LoadIdentity();
	GL_Ortho(0, 1, 0, 1, -1, 1);
	GL_MatrixMode(GL_MAT_MODELVIEW);
	GL_PushMatrix();
	GL_LoadIdentity();

	R_BindTextureSlot (0, src_tex);
	R_TexSetFilter(GL_TEXTURE_2D, src_tex, GL_NEAREST, GL_NEAREST);
	R_TexSetWrap(GL_TEXTURE_2D, src_tex, GL_CLAMP_TO_EDGE);

	R_UseProgram (pp_program);
	/* the PpVert MVP is taken from the current matrices in PP_PushParams */
	pp_params.p0[0] = 1.0f;			/* gamma */
	pp_params.p0[1] = 1.0f;			/* contrast */
	pp_params.p3[1] = 0.0f;			/* hdr_exposure */
	pp_params.p3[3] = 0.0f;			/* js_overbright */
	pp_params.i0[0] = 0;			/* softemu */
	pp_params.i0[1] = exposure_tex ? 1 : 0;	/* autoexposure */
	pp_params.i0[2] = 0;			/* postproc_mode */
	pp_params.i0[3] = 0;			/* postproc_strength */
	if (exposure_tex)
		R_BindTextureSlot (PP_EXPOSURE_UNIT, exposure_tex);
	pp_params.p0[2] = 0.0f;			/* dither */
	pp_params.p1[3] = 0.0f;			/* fxaa_on */
	pp_params.p1[0] = scale;		/* scale */
	pp_params.p1[1] = warp;			/* waterwarp */
	pp_params.p1[2] = PP_Time ();		/* time */
	pp_params.p2[0] = 1.0f / w;		/* rcpFrame */
	pp_params.p2[1] = 1.0f / h;		/* rcpFrame.y */
	/* No bloom here.  This pass (the 3D effects: motion blur, and water warp
	 * when underwater) runs before EndFrame builds this frame's bloom.  It
	 * never set the strength, so it inherited the previous frame's -- in the
	 * shadow, as in the loose uniform before it -- and sampled whatever was
	 * still on unit 2, the previous frame's bloom_tex[0].  So with r_bloom on
	 * it composited LAST frame's bloom into the image this frame's bloom is
	 * then extracted from and added to again: a second, stale bloom. */
	pp_params.p3[2] = 0.0f;			/* u_bloom_strength */
	{
		float yaw   = cl.viewangles[1];
		float pitch = cl.viewangles[0];
		float dy = (yaw   - pp_prev_yaw)   * 0.002f;
		float dp = (pitch - pp_prev_pitch) * 0.002f;

		/* position-based velocity: project movement onto screen axes */
		{
			vec3_t delta;
			float move_h, move_v;
			VectorSubtract(r_origin, pp_prev_origin, delta);
			move_h = DotProduct(delta, vright) * 0.0004f;
			move_v = DotProduct(delta, vup)    * 0.0004f;
			dy += move_h;
			dp += move_v;
			VectorCopy(r_origin, pp_prev_origin);
		}

		if (dy >  0.03f) dy =  0.03f; else if (dy < -0.03f) dy = -0.03f;
		if (dp >  0.03f) dp =  0.03f; else if (dp < -0.03f) dp = -0.03f;
		pp_params.p3[0] = blur;		/* motionblur */
		pp_params.p2[2] = dy;		/* viewdelta */
		pp_params.p2[3] = dp;		/* viewdelta.y */
		pp_prev_yaw   = yaw;
		pp_prev_pitch = pitch;
	}
	PP_PushParams();

	GL_ImmBegin();
	GL_ImmColor4f(1, 1, 1, 1);
	GL_ImmTexCoord2f(0, 0); GL_ImmVertex2f(0, 0);
	GL_ImmTexCoord2f(1, 0); GL_ImmVertex2f(1, 0);
	GL_ImmTexCoord2f(1, 1); GL_ImmVertex2f(1, 1);
	GL_ImmTexCoord2f(0, 1); GL_ImmVertex2f(0, 1);
	GL_ImmDraw(GL_QUADS);

	if (exposure_tex)
		R_BindTextureSlot (PP_EXPOSURE_UNIT, 0);

	R_UseProgram (0);

	GL_MatrixMode(GL_MAT_PROJECTION);
	GL_PopMatrix();
	GL_MatrixMode(GL_MAT_MODELVIEW);
	GL_PopMatrix();

	R_SetDepthTest (true);
}

/* r_dof's passes (GitHub #181): pp_color_tex blurred into dof_tex.  Only
 * from End3D, under PP_DofOn, after the MSAA colour resolve.  False leaves
 * the frame as it was: nothing built, a target missing, a depth copy the
 * driver declined. */
static qboolean PP_DofPass (void)
{
	GLuint		depth;
	float		za, zb, zfar, focus_fixed;
	qboolean	reversed = gl_clipcontrol_able;

	if (!dof_fbo || pp_width <= 0 || pp_height <= 0)
		return false;

	focus_fixed = DOF_ManualFocus (r_dof_focus.value);
	if (focus_fixed <= 0.0f && (!dof_focus_fbo[0] || !dof_focus_fbo[1]))
		return false;

	/* The projection R_SetupGL builds: NEARCLIP 4 there, the far plane
	 * gl_farclip clamped as it is there (gl_lightcluster.c reads the same
	 * pair).  gldepthmin/max still hold the main view's range. */
	zfar = gl_farclip.value;
	if (zfar < 4096.0f) zfar = 4096.0f;
	else if (zfar > 262144.0f) zfar = 262144.0f;
	if (!DOF_DepthParams (4.0f, zfar, reversed, gldepthmin, gldepthmax, &za, &zb))
		return false;

	if (pp_samples > 1)
	{
#ifdef USE_SDL_GPU
		if (R_GPU ())
			return false;
#endif
		/* Sample 0 of each pixel, or whichever the driver picks: a blur
		 * radius does not need the average. */
		if (!dof_depth_fbo)
			return false;
		R_BindFramebuffer (GL_READ_FRAMEBUFFER, pp_fbo);
		R_BindFramebuffer (GL_DRAW_FRAMEBUFFER, dof_depth_fbo);
		if (!R_BlitFramebuffer (0, 0, pp_width, pp_height, 0, 0, pp_width, pp_height,
					GL_DEPTH_BUFFER_BIT, GL_NEAREST))
			return false;
		depth = dof_depth_tex;
	}
	else
		depth = pp_depth_tex;
#ifdef USE_SDL_GPU
	if (R_GPU () && !RG_DepthSampled ())
		return false;
#endif
	if (!depth)
		return false;

	dof_params.p0[0] = za;
	dof_params.p0[1] = zb;
	dof_params.p0[2] = DOF_ViewmodelCutoff (reversed, gldepthmin, gldepthmax, za, zb);
	dof_params.p0[3] = focus_fixed;
	dof_params.p1[0] = (r_dof_range.value > DOF_RANGE_MIN) ? r_dof_range.value : DOF_RANGE_MIN;
	dof_params.p1[1] = DOF_MaxCoCPixels (r_dof_strength.value, pp_height);
	dof_params.p1[2] = zfar;
	dof_params.p1[3] = 0.0f;
	/* The 3D view in uv, y flipped (vrect counts down from the top, GL up
	 * from the bottom).  Below viewsize 110 the rest of the target is not
	 * the scene, so every tap is held inside it.  The crosshair is its
	 * centre, which the status bar pushes off the screen's (Draw_Crosshair). */
	dof_params.p3[0] = r_refdef.vrect.x / (float)vid.width;
	dof_params.p3[1] = 1.0f - (r_refdef.vrect.y + r_refdef.vrect.height) / (float)vid.height;
	dof_params.p3[2] = (r_refdef.vrect.x + r_refdef.vrect.width) / (float)vid.width;
	dof_params.p3[3] = 1.0f - r_refdef.vrect.y / (float)vid.height;
	dof_params.p2[0] = (r_refdef.vrect.x + r_refdef.vrect.width * 0.5f) / (float)vid.width;
	dof_params.p2[1] = 1.0f - (r_refdef.vrect.y + r_refdef.vrect.height * 0.5f) / (float)vid.height;

	R_SetDepthTest (false);
	R_SetBlend (false);
	R_SetCull (false);
	R_BindVertexArray (dof_vao);
	R_UseProgram (dof_prog);
	R_BindTextureSlot (0, pp_color_tex);
	R_BindTextureSlot (1, depth);

	if (focus_fixed > 0.0f)
		dof_focus_time = 0.0;	/* back to auto snaps rather than easing from stale */
	else
	{
		int	next = dof_focus_cur ^ 1;
		float	dt = (dof_focus_time > 0.0) ? (float)(realtime - dof_focus_time) : DOF_FOCUS_RESET;

		dof_focus_time = realtime;
		dof_params.p2[2] = DOF_FocusAlpha (dt);
		dof_params.p2[3] = 1.0f;
		R_BindTextureSlot (2, dof_focus_tex[dof_focus_cur]);
		R_SetViewport (0, 0, 1, 1);
		R_BindFramebuffer (GL_FRAMEBUFFER, dof_focus_fbo[next]);
		PP_PushDofParams ();
		R_DrawArrays (GL_TRIANGLES, 0, 3);
		dof_focus_cur = next;
	}

	dof_params.p2[2] = 0.0f;
	dof_params.p2[3] = 0.0f;
	/* In manual-focus mode without float_color_buffer, dof_focus_tex is 0;
	 * bind pp_color_tex on unit 2 so WebGL2/ANGLE never see an unbound
	 * sampler2D (u_focus is not read when u_focus_fixed > 0). */
	R_BindTextureSlot (2, dof_focus_tex[dof_focus_cur] ? dof_focus_tex[dof_focus_cur] : pp_color_tex);
	R_SetViewport (0, 0, pp_width, pp_height);
	R_BindFramebuffer (GL_FRAMEBUFFER, dof_fbo);
	PP_PushDofParams ();
	R_DrawArrays (GL_TRIANGLES, 0, 3);

	/* Nothing left on units 1 and 2: pp_depth_tex is the scene FBO's own
	 * attachment again next frame. */
	R_BindTextureSlot (2, 0);
	R_BindTextureSlot (1, 0);
	R_UseProgram (0);
	R_BindVertexArray (0);
	R_SetDepthTest (true);
	return true;
}

/* r_ssr's pass (GitHub #200): raymarch upward-facing floor and water
 * reflections from `src_color_tex` + scene depth into ssr_tex.  Returns false
 * (leaving the scene unchanged) when targets are unavailable or depth cannot
 * be sampled (e.g. MSAA under -gpu). */
static qboolean PP_SsrPass (GLuint src_color_tex)
{
	GLuint		depth;
	float		za, zb, zfar, up_eye[3];
	qboolean	reversed = gl_clipcontrol_able;
	qboolean	valid = ssr_view_valid;

	ssr_view_valid = false;
	if (!ssr_fbo || !valid || !src_color_tex || pp_width <= 0 || pp_height <= 0)
		return false;

	zfar = gl_farclip.value;
	if (zfar < 4096.0f) zfar = 4096.0f;
	else if (zfar > 262144.0f) zfar = 262144.0f;
	if (!DOF_DepthParams (4.0f, zfar, reversed, gldepthmin, gldepthmax, &za, &zb))
		return false;

	if (pp_samples > 1)
	{
#ifdef USE_SDL_GPU
		if (R_GPU ())
			return false;
#endif
		if (!ssr_depth_fbo)
			return false;
		R_BindFramebuffer (GL_READ_FRAMEBUFFER, pp_fbo);
		R_BindFramebuffer (GL_DRAW_FRAMEBUFFER, ssr_depth_fbo);
		if (!R_BlitFramebuffer (0, 0, pp_width, pp_height, 0, 0, pp_width, pp_height,
					GL_DEPTH_BUFFER_BIT, GL_NEAREST))
			return false;
		depth = ssr_depth_tex;
	}
	else
		depth = pp_depth_tex;
	if (!depth)
		return false;

	SSR_WorldUpEye (ssr_world_mv, up_eye);
	ssr_params.p0[0] = za;
	ssr_params.p0[1] = zb;
	ssr_params.p0[2] = ssr_p00;
	ssr_params.p0[3] = ssr_p11;
	ssr_params.p1[0] = SSR_ClampStrength (r_ssr_strength.value);
	ssr_params.p1[1] = (float) SSR_ClampSteps (r_ssr_maxsteps.integer);
	ssr_params.p1[2] = SSR_ClampDist (r_ssr_maxdist.value);
	ssr_params.p1[3] = SSR_ClampThickness (r_ssr_thickness.value);
	ssr_params.p2[0] = up_eye[0];
	ssr_params.p2[1] = up_eye[1];
	ssr_params.p2[2] = up_eye[2];
	ssr_params.p2[3] = SSR_ClampSlope (r_ssr_slope.value);
	ssr_params.p3[0] = r_refdef.vrect.x / (float) vid.width;
	ssr_params.p3[1] = 1.0f - (r_refdef.vrect.y + r_refdef.vrect.height) / (float) vid.height;
	ssr_params.p3[2] = (r_refdef.vrect.x + r_refdef.vrect.width) / (float) vid.width;
	ssr_params.p3[3] = 1.0f - r_refdef.vrect.y / (float) vid.height;
	ssr_params.p4[0] = DOF_ViewmodelCutoff (reversed, gldepthmin, gldepthmax, za, zb);
	ssr_params.p4[1] = zfar;
	ssr_params.p4[2] = 0.0f;
	ssr_params.p4[3] = 0.0f;

	R_SetDepthTest (false);
	R_SetBlend (false);
	R_SetCull (false);
	R_BindVertexArray (ssr_vao);
	R_UseProgram (ssr_prog);
	R_BindTextureSlot (0, src_color_tex);
	R_BindTextureSlot (1, depth);
	R_SetViewport (0, 0, pp_width, pp_height);
	R_BindFramebuffer (GL_FRAMEBUFFER, ssr_fbo);
	PP_PushSsrParams ();
	R_DrawArrays (GL_TRIANGLES, 0, 3);

	/* Release depth texture before next frame attaches pp_depth_tex to pp_fbo. */
	R_BindTextureSlot (1, 0);
	R_UseProgram (0);
	R_BindVertexArray (0);
	R_SetDepthTest (true);
	return true;
}

/* r_sunshafts' pass (GitHub #1304 P2): extract visible sky pixels using the
 * scene stencil mask (stencil == 1), then radially blur them from the sun's
 * projected screen position and additively composite onto `src_color_tex`.
 * Returns false (leaving the scene unchanged) when the sun is behind the
 * camera, intensity is 0, or stencil/targets are unavailable. */
static qboolean PP_SunShaftsPass (GLuint src_color_tex)
{
	float		intensity, fade, aspect;
	float		tosun[3], sun_col[3], parsed[3], rt_dir[3], rt_col[3], rt_as;
	float		view_uv[4], sun_uv[2];
	qboolean	have_rt_sun;
	qboolean	valid = sunshaft_view_valid;

	sunshaft_view_valid = false;
	if (!sunshaft_fbo || !sunshaft_occ_fbo || !valid || !src_color_tex ||
	    !have_stencil || pp_width <= 0 || pp_height <= 0 ||
	    vid.width <= 0 || vid.height <= 0)
		return false;

	intensity = SUNSHAFTS_ClampIntensity (r_sunshafts_intensity.value);
	if (intensity <= 0.0f)
		return false;

	have_rt_sun = (R_RTLights_Sun (rt_dir, rt_col, &rt_as) != 0);
	if (SUNSHAFTS_ParseVec3 (r_sunshafts_dir.string, parsed) &&
	    SUNSHAFTS_NormalizeDir (parsed, tosun))
		;
	else if (have_rt_sun && SUNSHAFTS_NormalizeDir (rt_dir, tosun))
		;
	else
		SUNSHAFTS_DefaultDir (tosun);

	if (SUNSHAFTS_ParseVec3 (r_sunshafts_color.string, parsed) &&
	    SUNSHAFTS_NormalizeColor (parsed, sun_col))
		;
	else if (have_rt_sun && SUNSHAFTS_NormalizeColor (rt_col, sun_col))
		;
	else
		SUNSHAFTS_DefaultColor (sun_col);

	view_uv[0] = r_refdef.vrect.x / (float) vid.width;
	view_uv[1] = 1.0f - (r_refdef.vrect.y + r_refdef.vrect.height) / (float) vid.height;
	view_uv[2] = (r_refdef.vrect.x + r_refdef.vrect.width) / (float) vid.width;
	view_uv[3] = 1.0f - r_refdef.vrect.y / (float) vid.height;

	if (!SUNSHAFTS_ProjectSun (ssr_world_mv, ssr_p00, ssr_p11, tosun, view_uv, sun_uv, &fade))
		return false;

	if (pp_samples > 1)
	{
#ifdef USE_SDL_GPU
		if (R_GPU ())
			return false;
#endif
		R_BindFramebuffer (GL_READ_FRAMEBUFFER, pp_fbo);
		R_BindFramebuffer (GL_DRAW_FRAMEBUFFER, sunshaft_occ_fbo);
		if (!R_BlitFramebuffer (0, 0, pp_width, pp_height, 0, 0, pp_width, pp_height,
					GL_STENCIL_BUFFER_BIT, GL_NEAREST))
			return false;
	}

	aspect = (float) pp_width / (float) pp_height;
	sunshaft_params.p0[0] = sun_uv[0];
	sunshaft_params.p0[1] = sun_uv[1];
	sunshaft_params.p0[2] = aspect;
	sunshaft_params.p0[3] = 0.0f;	/* pass 0: sky extraction under stencil == 1 */
	sunshaft_params.p1[0] = SUNSHAFTS_ClampDensity (r_sunshafts_density.value);
	sunshaft_params.p1[1] = SUNSHAFTS_ClampDecay (r_sunshafts_decay.value);
	sunshaft_params.p1[2] = SUNSHAFTS_ClampWeight (r_sunshafts_weight.value);
	sunshaft_params.p1[3] = intensity * fade;
	sunshaft_params.p2[0] = sun_col[0];
	sunshaft_params.p2[1] = sun_col[1];
	sunshaft_params.p2[2] = sun_col[2];
	sunshaft_params.p2[3] = (float) SUNSHAFTS_ClampSamples (r_sunshafts_samples.integer);
	sunshaft_params.p3[0] = view_uv[0];
	sunshaft_params.p3[1] = view_uv[1];
	sunshaft_params.p3[2] = view_uv[2];
	sunshaft_params.p3[3] = view_uv[3];

	/* Pass 0: clear colour only (preserving scene stencil), then copy sky
	 * radiance where stencil == 1.  Bind src_color_tex on unit 1 too so
	 * sunshaft_occ_tex is never bound while rendered to and all declared
	 * samplers remain valid under -gpu. */
	R_SetDepthTest (false);
	R_SetDepthMask (false);
	R_SetBlend (false);
	R_SetCull (false);
	R_SetViewport (0, 0, pp_width, pp_height);
	R_BindFramebuffer (GL_FRAMEBUFFER, sunshaft_occ_fbo);
	R_SetClearColor (0.0f, 0.0f, 0.0f, 0.0f);
	R_ClearBuffers (GL_COLOR_BUFFER_BIT);
	R_SetStencilTest (true);
	R_SetStencilFunc (GL_EQUAL, 1, 0xFF);
	R_SetStencilOp (GL_KEEP, GL_KEEP, GL_KEEP);
	R_BindVertexArray (sunshaft_vao);
	R_UseProgram (sunshaft_prog);
	R_BindTextureSlot (0, src_color_tex);
	R_BindTextureSlot (1, src_color_tex);
	PP_PushSunShaftParams ();
	R_DrawArrays (GL_TRIANGLES, 0, 3);
	R_SetStencilTest (false);
	R_SetDepthMask (true);

	/* Pass 1: radial light-scattering march across sunshaft_occ_tex, added
	 * onto src_color_tex into sunshaft_fbo. */
	sunshaft_params.p0[3] = 1.0f;
	R_BindFramebuffer (GL_FRAMEBUFFER, sunshaft_fbo);
	R_BindTextureSlot (0, src_color_tex);
	R_BindTextureSlot (1, sunshaft_occ_tex);
	PP_PushSunShaftParams ();
	R_DrawArrays (GL_TRIANGLES, 0, 3);

	R_BindTextureSlot (1, 0);
	R_UseProgram (0);
	R_BindVertexArray (0);
	R_SetDepthTest (true);
	return true;
}

/* r_projection's pass (GitHub #1304 P4): sample the 6-face cubemap captured
 * at the player camera through the selected wide-FOV projection into proj_fbo. */
static qboolean PP_ProjectionPass (void)
{
	int	mode;
	float	aspect;

	if (!proj_fbo || !proj_cube_tex || !proj_captured ||
	    pp_width <= 0 || pp_height <= 0 || vid.width <= 0 || vid.height <= 0 ||
	    r_refdef.vrect.width <= 0 || r_refdef.vrect.height <= 0)
		return false;

	mode = PROJ_ClampMode (r_projection.integer);
	if (mode == PROJ_RECTILINEAR)
		return false;

	aspect = (float) r_refdef.vrect.width / (float) r_refdef.vrect.height;
	proj_params.p0[0] = proj_fwd[0];
	proj_params.p0[1] = proj_fwd[1];
	proj_params.p0[2] = proj_fwd[2];
	proj_params.p0[3] = (float) mode;
	proj_params.p1[0] = proj_right[0];
	proj_params.p1[1] = proj_right[1];
	proj_params.p1[2] = proj_right[2];
	proj_params.p1[3] = PROJ_ClampFov (ffov.value);
	proj_params.p2[0] = proj_up[0];
	proj_params.p2[1] = proj_up[1];
	proj_params.p2[2] = proj_up[2];
	proj_params.p2[3] = aspect;
	proj_params.p3[0] = r_refdef.vrect.x / (float) vid.width;
	proj_params.p3[1] = 1.0f - (r_refdef.vrect.y + r_refdef.vrect.height) / (float) vid.height;
	proj_params.p3[2] = (r_refdef.vrect.x + r_refdef.vrect.width) / (float) vid.width;
	proj_params.p3[3] = 1.0f - r_refdef.vrect.y / (float) vid.height;

	R_SetDepthTest (false);
	R_SetDepthMask (false);
	R_SetBlend (false);
	R_SetCull (false);
	R_SetViewport (0, 0, pp_width, pp_height);
	R_BindFramebuffer (GL_FRAMEBUFFER, proj_fbo);
	R_BindVertexArray (proj_vao);
	R_UseProgram (proj_prog);
	R_BindTextureTarget (0, GL_TEXTURE_CUBE_MAP, proj_cube_tex);
	PP_PushProjectionParams ();
	R_DrawArrays (GL_TRIANGLES, 0, 3);

	R_BindTextureTarget (0, GL_TEXTURE_CUBE_MAP, 0);
	R_UseProgram (0);
	R_BindVertexArray (0);
	R_SetDepthMask (true);
	R_SetDepthTest (true);
	return true;
}

static float PP_WaterWarp (void)
{
	extern mleaf_t *r_viewleaf;
	if (!pp_js_display && r_waterwarp.value &&
	    ((r_viewleaf && r_viewleaf->contents <= CONTENTS_WATER) || cl.time < pp_waterwarp_preview_end))
		return r_waterwarp.value;
	return 0.0f;
}

/* jsHexen2 1.21.01: downsample just the view, screen-blend shifted
 * copies of the darkened image, then add it back before drawing the HUD.
 * Run after the resolve/upscale so neither MSAA nor r_scale changes the
 * size of the halo. The native pyramid is not used in this profile. */
static void PP_DiamondBloom (void)
{
	const vrect_t *v = &r_refdef.vrect;
	int w, h, kernel;
	float size = gl_bloom_diamond_size.value;
	float alpha = fminf (1.0f, gl_bloom_alpha.value);
	qboolean stepped;

	if (!gl_bloom.integer || alpha <= 0 || !bloom_bright_prog || !bloom_down_prog || !bloom_up_prog ||
	    v->width <= 0 || v->height <= 0)
		return;

	{
		float view_w, view_h;
		int bw, bh;
		GL_ViewRectToPixels (v, pp_native_w, pp_native_h, &view_w, &view_h);
		bw = (int)(view_w + 0.5f);
		bh = (int)(view_h + 0.5f);
		if (bw < 1) bw = 1;
		if (bh < 1) bh = 1;
		JS_BloomSize (gl_bloom_sample_size.value, pp_native_w, pp_native_h, bw, bh, &w, &h);
	}
	if (w != bloom_w[0] || h != bloom_h[0])
	{
		PP_DeleteBloomFBOs ();
		bloom_w[0] = bloom_w[1] = w;
		bloom_h[0] = bloom_h[1] = h;
		if (!PP_AllocateBloomTargets (2, false))
		{
			/* Don't retry a failed size every frame. */
			bloom_w[0] = w;
			bloom_h[0] = h;
			R_BindFramebuffer (GL_FRAMEBUFFER, pp_native_fbo);
			return;
		}
	}
	if (!bloom_fbo[0])
		return;

	R_SetDepthTest (false);
	R_SetCull (false);
	R_SetBlend (false);
	R_BindVertexArray (bloom_dummy_vao);
	R_SetViewport (0, 0, w, h);
	R_BindFramebuffer (GL_FRAMEBUFFER, bloom_fbo[0]);
	R_UseProgram (bloom_bright_prog);
	R_BindTextureSlot (0, pp_native_color_tex);
	R_ProgramSamplerUnit (bloom_bright_prog, bloom_bright_loc_scene, "u_scene", 0);
	bloom_params.view[0] = v->x / (float)vid.width;
	bloom_params.view[1] = (vid.height - v->y - v->height) / (float)vid.height;
	bloom_params.view[2] = v->width / (float)vid.width;
	bloom_params.view[3] = v->height / (float)vid.height;
	stepped = !gl_bloom_fast_sample.integer && pp_native_w > 2 * w;
	PP_PushBloomParams (1.0f / w, 1.0f / h, ceilf (fminf (10, fmaxf (0, gl_bloom_darken.value))),
			    stepped ? 2.0f : 1.0f);
	R_DrawArrays (GL_TRIANGLES, 0, 3);

	kernel = size > 7 || size <= 3 ? 8 : size > 5 ? 6 : 4;
	R_BindFramebuffer (GL_FRAMEBUFFER, bloom_fbo[1]);
	R_UseProgram (bloom_down_prog);
	R_BindTextureSlot (0, bloom_tex[0]);
	R_ProgramSamplerUnit (bloom_down_prog, bloom_down_loc_scene, "u_scene", 0);
	PP_PushBloomParams (0, 0, fminf (2, fmaxf (0, gl_bloom_intensity.value)), kernel);
	R_DrawArrays (GL_TRIANGLES, 0, 3);

	R_BindFramebuffer (GL_FRAMEBUFFER, pp_native_fbo);
	R_SetViewport (v->x * pp_native_w / vid.width, (vid.height - v->y - v->height) * pp_native_h / vid.height,
		       v->width * pp_native_w / vid.width, v->height * pp_native_h / vid.height);
	R_UseProgram (bloom_up_prog);
	R_BindTextureSlot (0, bloom_tex[1]);
	R_ProgramSamplerUnit (bloom_up_prog, bloom_up_loc_scene, "u_scene", 0);
	PP_PushBloomParams (0, 0, alpha, 1.0f);
	R_SetBlend (true);
	R_SetBlendFunc (GL_ONE, GL_ONE);
	R_DrawArrays (GL_TRIANGLES, 0, 3);
	R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	R_SetBlend (false);
	R_BindVertexArray (0);
	R_UseProgram (0);
	R_SetViewport (0, 0, pp_native_w, pp_native_h);
	R_SetDepthTest (true);
}

void GL_PostProcess_End3D (void)
{
	int native_w, native_h;
	float warp, blur, scale;
	qboolean dof_done, ssr_done, sunshaft_done, proj_done, exposed;
	GLuint scene_tex;

	if (!pp_active)
		return;

	PP_EndSampleShading ();

	if (pp_fbo_failed)
	{
		/* Copyback path: 3D scene is in the default framebuffer.
		 * Apply warp/blur now so 2D draws on top of the processed scene. */
		int w = pp_saved_glwidth;
		int h = pp_saved_glheight;

		warp = PP_WaterWarp ();
		blur = Cvar_VariableValue("r_motionblur");

		if (warp > 0.0f || blur > 0.0f)
		{
			/* Grab the 3D scene from the backbuffer */
			if (!pp_copyback_tex || w != pp_copyback_w || h != pp_copyback_h)
			{
				if (pp_copyback_tex)
					R_DeleteTextures (1, &pp_copyback_tex);
				R_GenTextures(1, &pp_copyback_tex);
				R_BindTextureForEdit (GL_TEXTURE_2D, pp_copyback_tex);
				R_TexImage2D(GL_TEXTURE_2D, pp_copyback_tex, 0, GL_RGB10_A2, w, h,
						GL_RGBA, GL_UNSIGNED_BYTE, NULL);
				R_TexSetFilter(GL_TEXTURE_2D, pp_copyback_tex, GL_NEAREST, GL_NEAREST);
				R_TexSetWrap(GL_TEXTURE_2D, pp_copyback_tex, GL_CLAMP_TO_EDGE);
				pp_copyback_w = w;
				pp_copyback_h = h;
			}
			R_BindTextureForEdit (GL_TEXTURE_2D, pp_copyback_tex);
			R_TexCopySubImage2D(GL_TEXTURE_2D, pp_copyback_tex, 0, 0, 0, 0, 0, w, h);

			/* Apply warp+blur, writing the processed 3D back into the default framebuffer */
			R_BindFramebuffer(GL_FRAMEBUFFER, 0);
			R_SetViewport(0, 0, w, h);
			scale = r_scale.value;
			if (scale < 0.25f) scale = 0.25f;
			if (scale > 1.0f)  scale = 1.0f;
			PP_BlitWith3DEffects(pp_copyback_tex, w, h, warp, blur, scale, 0);

			/* 2D will now draw on top of the already-warped 3D scene.
			 * Tell EndFrame to skip warp/blur and only apply gamma/FXAA. */
			pp_native_active = true;
		}
		return;
	}

	/* Resolve MSAA render buffer → pp_color_tex so the shader can sample it */
	if (pp_samples > 1)
	{
		R_BindFramebuffer(GL_READ_FRAMEBUFFER, pp_fbo);
		R_BindFramebuffer(GL_DRAW_FRAMEBUFFER, pp_resolve_fbo);
		R_BlitFramebuffer(0, 0, pp_width, pp_height,
				   0, 0, pp_width, pp_height,
				   GL_COLOR_BUFFER_BIT, GL_NEAREST);
	}

	/* Scene depth is final and pp_depth_tex is sampler-readable: build the
	 * Hi-Z pyramid that next frame's cull dispatch consumes (uhexen2-xd87). */
#ifndef USE_GLES
	R_BuildHiZForNextFrame();
#endif

	/* Depth of field, on the 3D scene alone: here, before the 2D draws over
	 * it.  Its result replaces pp_color_tex as what goes to native size. */
	dof_done = PP_DofOn () && PP_DofPass ();

	/* Restore native viewport */
	glwidth = pp_saved_glwidth;
	glheight = pp_saved_glheight;
	native_w = glwidth;
	native_h = glheight;

	/* Ensure composite FBO exists at native resolution */
	if (!PP_CreateNativeFBO(native_w, native_h))
	{
		pp_active = false;
		R_BindFramebuffer(GL_FRAMEBUFFER, 0);
		return;
	}

	/* The eye adapts to the 3D scene alone, before bloom and the tonemap
	 * see it: measured here, applied by the copy below. */
	scene_tex = dof_done ? dof_tex : pp_color_tex;
	ssr_done = PP_SsrOn () && PP_SsrPass (scene_tex);
	if (ssr_done)
		scene_tex = ssr_tex;
	sunshaft_done = PP_SunShaftsOn () && PP_SunShaftsPass (scene_tex);
	if (sunshaft_done)
		scene_tex = sunshaft_tex;
	proj_done = PP_ProjectionOn () && PP_ProjectionPass ();
	if (proj_done)
		scene_tex = proj_tex;
	exposed = PP_AutoExposureOn () && PP_AutoExposureMeasure (scene_tex);

	/* Bind composite FBO — 2D will draw into this after we return */
	R_BindFramebuffer(GL_FRAMEBUFFER, pp_native_fbo);
	R_SetViewport(0, 0, native_w, native_h);

	/* Compute 3D-only effect strengths */
	warp = PP_WaterWarp ();
	blur = Cvar_VariableValue("r_motionblur");
	scale = r_scale.value;
	if (scale < 0.25f) scale = 0.25f;
	if (scale > 1.0f)  scale = 1.0f;

	if (warp > 0.0f || blur > 0.0f)
	{
		/* Shader blit: apply warp+blur, upscale to native res.
		 * Identity gamma/contrast/fxaa so only 3D effects are baked in. */
		PP_BlitWith3DEffects(scene_tex, native_w, native_h, warp, blur, scale,
				     exposed ? ae_exp_tex[ae_cur] : 0);
	}
	else if (exposed)
		PP_AutoExposureApply (scene_tex, pp_native_fbo, native_w, native_h);
	else
	{
		/* Simple blit: upscale (or same-size copy) with no shader overhead */
		GLuint src = dof_done ? dof_fbo : (pp_samples > 1) ? pp_resolve_fbo : pp_fbo;
		if (ssr_done)
			src = ssr_fbo;
		if (sunshaft_done)
			src = sunshaft_fbo;
		if (proj_done)
			src = proj_fbo;
		R_BindFramebuffer(GL_READ_FRAMEBUFFER, src);
		R_BindFramebuffer(GL_DRAW_FRAMEBUFFER, pp_native_fbo);
		R_BlitFramebuffer(0, 0, pp_width, pp_height,
				   0, 0, native_w, native_h,
				   GL_COLOR_BUFFER_BIT, GL_NEAREST);
		R_BindFramebuffer(GL_FRAMEBUFFER, pp_native_fbo);
	}

	if (pp_js_display)
		PP_DiamondBloom ();

	/* pp_native_fbo is now bound; 2D draws will composite on top of the 3D scene.
	 * EndFrame will read pp_native_color_tex and apply gamma/contrast/FXAA only. */
	pp_native_active = true;
}

void GL_PostProcess_EndFrame (void)
{
	GLuint blit_tex;
	int blit_w, blit_h;
	float lutmax;	/* grid size - 1 of the LUT bound for softemu (#80) */

	/* Drain any pending HUD glyph quads before we touch FBOs and shaders. */
	Draw_FlushCharBatch ();

	if (!pp_active)
		return;

	pp_active = false;

	/* Copyback fallback: no FBO, copy backbuffer to texture */
	if (pp_fbo_failed)
	{
		int w = pp_saved_glwidth;
		int h = pp_saved_glheight;
		if (!pp_copyback_tex || w != pp_copyback_w || h != pp_copyback_h)
		{
			if (pp_copyback_tex)
				R_DeleteTextures (1, &pp_copyback_tex);
			R_GenTextures(1, &pp_copyback_tex);
			R_BindTextureForEdit (GL_TEXTURE_2D, pp_copyback_tex);
			R_TexImage2D(GL_TEXTURE_2D, pp_copyback_tex, 0, GL_RGBA, w, h,
					GL_RGBA, GL_UNSIGNED_BYTE, NULL);
			R_TexSetFilter(GL_TEXTURE_2D, pp_copyback_tex, GL_NEAREST, GL_NEAREST);
			R_TexSetWrap(GL_TEXTURE_2D, pp_copyback_tex, GL_CLAMP_TO_EDGE);
			pp_copyback_w = w;
			pp_copyback_h = h;
		}
		R_BindTextureForEdit (GL_TEXTURE_2D, pp_copyback_tex);
		R_TexCopySubImage2D(GL_TEXTURE_2D, pp_copyback_tex, 0, 0, 0, 0, 0, w, h);
		blit_tex = pp_copyback_tex;
		blit_w = w;
		blit_h = h;
		goto apply_shader;
	}

	/* determine which texture has the composited scene */
	if (pp_native_active)
	{
		/* End3D transferred 3D → composite FBO (with warp/blur already applied);
		 * 2D then drew on top — read the composite from here. */
		blit_tex = pp_native_color_tex;
		blit_w = pp_native_w;
		blit_h = pp_native_h;
	}
	else if (pp_samples > 1)
	{
		/* MSAA: resolve to pp_color_tex */
		R_BindFramebuffer(GL_READ_FRAMEBUFFER, pp_fbo);
		R_BindFramebuffer(GL_DRAW_FRAMEBUFFER, pp_resolve_fbo);
		R_BlitFramebuffer(0, 0, pp_width, pp_height,
				   0, 0, pp_width, pp_height,
				   GL_COLOR_BUFFER_BIT, GL_NEAREST);
		blit_tex = pp_color_tex;
		blit_w = pp_width;
		blit_h = pp_height;
	}
	else
	{
		blit_tex = pp_color_tex;
		blit_w = pp_width;
		blit_h = pp_height;
	}

	/* restore original viewport dimensions */
	glwidth = pp_saved_glwidth;
	glheight = pp_saved_glheight;

	/* Bloom post-process pass */
	/* All three programs: PP_InitBloomShaders stops at the first that fails, before
	 * the VAO and BloomParams exist. */
	if (PP_BloomOn () && bloom_fbo[0] && bloom_bright_prog && bloom_down_prog && bloom_up_prog)
	{
		GLuint bloom_src = pp_native_active ? pp_native_color_tex : pp_color_tex;
		int bloom_src_w = pp_native_active ? pp_native_w : pp_width;
		int bloom_src_h = pp_native_active ? pp_native_h : pp_height;
		int i;

		/* GL 4.3 core profile requires a VAO bound for glDrawArrays. */
		R_BindVertexArray(bloom_dummy_vao);

		/* Bright pass: extract overbright pixels */
		R_SetViewport(0, 0, bloom_w[0], bloom_h[0]);
		R_BindFramebuffer(GL_FRAMEBUFFER, bloom_fbo[0]);
		R_UseProgram (bloom_bright_prog);
		R_BindTextureSlot (0, bloom_src);
		R_ProgramSamplerUnit(bloom_bright_prog, bloom_bright_loc_scene, "u_scene", 0);
		PP_PushBloomParams(1.0f / bloom_src_w, 1.0f / bloom_src_h, r_bloom_threshold.value, 0);
		R_DrawArrays(GL_TRIANGLES, 0, 3);

		/* Downsample chain: level 0 → 1 → 2 → 3 */
		for (i = 1; i < BLOOM_LEVELS; i++)
		{
			R_SetViewport(0, 0, bloom_w[i], bloom_h[i]);
			R_BindFramebuffer(GL_FRAMEBUFFER, bloom_fbo[i]);
			R_UseProgram (bloom_down_prog);
			R_BindTextureSlot (0, bloom_tex[i-1]);
			R_ProgramSamplerUnit(bloom_down_prog, bloom_down_loc_scene, "u_scene", 0);
			PP_PushBloomParams(1.0f / bloom_w[i-1], 1.0f / bloom_h[i-1], 0.0f, 0);
			R_DrawArrays(GL_TRIANGLES, 0, 3);
		}

		/* Upsample + additive blend: level 3 → 2 → 1 → 0.
		 * The upsample shader outputs the tent-filtered coarser level
		 * only; GL_ONE/GL_ONE blending accumulates it into the
		 * downsampled content already in bloom_tex[i] via the ROP,
		 * avoiding the feedback loop that arose from sampling
		 * bloom_tex[i] in the shader while also rendering to it. */
		R_SetBlend (true);
		R_SetBlendFunc (GL_ONE, GL_ONE);
		for (i = BLOOM_LEVELS - 2; i >= 0; i--)
		{
			R_SetViewport(0, 0, bloom_w[i], bloom_h[i]);
			R_BindFramebuffer(GL_FRAMEBUFFER, bloom_fbo[i]);
			R_UseProgram (bloom_up_prog);
			R_BindTextureSlot (0, bloom_tex[i + 1]);
			R_ProgramSamplerUnit(bloom_up_prog, bloom_up_loc_scene, "u_scene", 0);
			PP_PushBloomParams(1.0f / bloom_w[i+1], 1.0f / bloom_h[i+1], 0.0f, 0);
			R_DrawArrays(GL_TRIANGLES, 0, 3);
		}
		/* Back to the resting pair every other additive pass restores:
		 * blended draws that set no func of their own (the sky's front
		 * layer at r_skyalpha < 1) inherit it, and one bloom frame used to
		 * leave the sky additive until restart.  GitHub #547. */
		R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		R_SetBlend (false);

		R_BindVertexArray(0);
		/* bloom_tex[0] now contains the final bloom result at 1/2 scene res */
	}

	/* unbind scene FBO -- render to default framebuffer */
	R_BindFramebuffer(GL_FRAMEBUFFER, 0);

apply_shader:
	/* set full viewport for the blit */
	R_SetViewport(0, 0, glwidth, glheight);

	/* Before anything is bound: this may dispatch a compute pass and will
	 * clobber unit 0.  No-op unless the metric actually changed. */
	if ((int)r_softemu.value > 0)
	{
		if (pp_lut_metric == SOFTEMU_METRIC_COUNT)
			PP_BuildPaletteLUT ();
		else
			PP_UpdatePaletteLUT ();
	}

	/* disable depth test, blending, etc. for the blit */
	R_SetDepthTest (false);
	R_SetBlend (false);
	R_SetCull (false);

	/* set up orthographic projection for full-screen quad */
	GL_MatrixMode(GL_MAT_PROJECTION);
	GL_PushMatrix();
	GL_LoadIdentity();
	GL_Ortho(0, 1, 0, 1, -1, 1);
	GL_MatrixMode(GL_MAT_MODELVIEW);
	GL_PushMatrix();
	GL_LoadIdentity();

	/* bind composited scene texture */
	R_BindTextureSlot (0, blit_tex);
	R_TexSetFilter(GL_TEXTURE_2D, blit_tex, GL_NEAREST, GL_NEAREST);
	R_TexSetWrap(GL_TEXTURE_2D, blit_tex, GL_CLAMP_TO_EDGE);

	/* bind palette LUT on texture unit 1 if softemu is active */
	lutmax = (float)(PP_LUT_DIM - 1);
	if ((int)r_softemu.value > 0 && pp_lut_built)
	{
		/* mode 3 swaps in the colormap-derived LUT; the shader is identical
		 * either way, only the table it reads changes */
		qboolean cmap = ((int)r_softemu.value == 3 && pp_colormap_lut);
		GLuint lut = cmap ? pp_colormap_lut : pp_palette_lut;
		lutmax = (float)((cmap ? PP_CMAP_DIM : PP_LUT_DIM) - 1);
		R_BindTextureTarget (1, GL_TEXTURE_3D, lut);
	}

	/* activate shader and set all uniforms before drawing */
	R_UseProgram (pp_program);
	/* the PpVert MVP is taken from the current matrices in PP_PushParams */
	if (pp_js_display)
	{
		pp_params.p0[0] = fminf (2, fmaxf (0.5f, gl_gamma_level.value));	/* gamma */
		pp_params.p0[1] = fminf (2, fmaxf (0.5f, gl_contrast_level.value));	/* contrast */
		pp_params.p3[3] = fminf (40, fmaxf (10, gl_overbright_level.value)) * 0.1f;	/* js_overbright */
	}
	else
	{
		pp_params.p0[0] = v_gamma.value;	/* gamma */
		pp_params.p0[1] = PP_Contrast ();	/* contrast */
		pp_params.p3[3] = 0.0f;			/* js_overbright */
	}
	pp_params.p3[1] = PP_HDRActive() ? r_hdr_exposure.value : 0.0f;	/* hdr_exposure */

	/* softemu uniforms */
	pp_params.i0[0] = (int)r_softemu.value;	/* softemu */
	/* End3D's copy of the scene applied the exposure already. */
	pp_params.i0[1] = 0;			/* autoexposure */
	if (PP_PostProcShaderActive ())
	{
		float pps = pp_custom_preset.has_strength
			    ? pp_custom_preset.strength
			    : r_postprocshader_strength.value;
		pp_params.i0[2] = (int)pp_custom_preset.mode;	/* postproc_mode */
		pp_params.i0[3] = PP_ShaderPackStrength (pps);	/* postproc_strength */
	}
	else
	{
		pp_params.i0[2] = 0;			/* postproc_mode */
		pp_params.i0[3] = 0;			/* postproc_strength */
	}
	pp_params.p0[3] = lutmax;		/* lutmax */
	{
		/* r_softemu_dither_screen scales the master strength, which is what
		 * upstream does with the same pair (Quake/gl_rmain.c: NOISESCALE *
		 * r_dither.value * r_softemu_dither_screen.value).  This is the FINE
		 * half of the split -- the screen dither upstream applies here in the
		 * postprocess rather than in the world shader.  Default 1.0, so the
		 * shipped behaviour is unchanged.  uhexen2-a5nn.3. */
		float d = r_dither.value * r_softemu_dither_screen.value;
		if (d < 0.0f)
			d = 0.0f;
		pp_params.p0[2] = d;		/* dither */
	}
	{
		float scale = r_scale.value;
		if (scale < 0.25f) scale = 0.25f;
		if (scale > 1.0f) scale = 1.0f;
		pp_params.p1[0] = scale;	/* scale */
	}

	/* Warp and blur: already baked into pp_native_color_tex when pp_native_active.
	 * Apply here only for the copyback fallback path (pp_native_active=false). */
	pp_params.p1[1] = pp_native_active ? 0.0f : PP_WaterWarp ();	/* waterwarp */
	pp_params.p1[2] = PP_Time ();				/* time */
	pp_params.p1[3] = Cvar_VariableValue("gl_fxaa");	/* fxaa_on */
	pp_params.p2[0] = 1.0f / glwidth;			/* rcpFrame */
	pp_params.p2[1] = 1.0f / glheight;			/* rcpFrame.y */
	{
		float blur = 0, dy = 0, dp = 0;
		if (!pp_native_active)
		{
			float yaw   = cl.viewangles[1];
			float pitch = cl.viewangles[0];
			blur = Cvar_VariableValue("r_motionblur");
			dy = (yaw   - pp_prev_yaw)   * 0.0005f;
			dp = (pitch - pp_prev_pitch) * 0.0005f;

			/* position-based velocity: project movement onto screen axes */
			{
				vec3_t delta;
				float move_h, move_v;
				VectorSubtract(r_origin, pp_prev_origin, delta);
				move_h = DotProduct(delta, vright) * 0.0001f;
				move_v = DotProduct(delta, vup)    * 0.0001f;
				dy += move_h;
				dp += move_v;
				VectorCopy(r_origin, pp_prev_origin);
			}

			if (dy >  0.03f) dy =  0.03f; else if (dy < -0.03f) dy = -0.03f;
			if (dp >  0.03f) dp =  0.03f; else if (dp < -0.03f) dp = -0.03f;
			pp_prev_yaw   = yaw;
			pp_prev_pitch = pitch;
		}
		pp_params.p3[0] = blur;		/* motionblur */
		pp_params.p2[2] = dy;		/* viewdelta */
		pp_params.p2[3] = dp;		/* viewdelta.y */
	}

	/* bloom composite texture */
	if (pp_loc_bloom_tex >= 0)
	{
		R_BindTextureSlot (2, (PP_BloomOn () && bloom_tex[0]) ? bloom_tex[0] : 0);
		R_ProgramSamplerUnit(pp_program, pp_loc_bloom_tex, "u_bloom", 2);
	}
	pp_params.p3[2] = PP_BloomOn () ? r_bloom_intensity.value : 0.0f;	/* u_bloom_strength */
	PP_PushParams();

	/* draw full-screen quad using streaming VBO (shader already active) */
	GL_ImmBegin();
	GL_ImmColor4f(1, 1, 1, 1);
	GL_ImmTexCoord2f(0, 0); GL_ImmVertex2f(0, 0);
	GL_ImmTexCoord2f(1, 0); GL_ImmVertex2f(1, 0);
	GL_ImmTexCoord2f(1, 1); GL_ImmVertex2f(1, 1);
	GL_ImmTexCoord2f(0, 1); GL_ImmVertex2f(0, 1);
	GL_ImmDraw(GL_QUADS);	/* draw without changing shader */

	R_UseProgram (0);

	/* unbind palette LUT from unit 1 to avoid interfering with lightmap binds */
	if ((int)r_softemu.value > 0 && pp_lut_built)
	{
		R_BindTextureTarget (1, GL_TEXTURE_3D, 0);
	}

	/* restore matrices */
	GL_MatrixMode(GL_MAT_PROJECTION);
	GL_PopMatrix();
	GL_MatrixMode(GL_MAT_MODELVIEW);
	GL_PopMatrix();

	/* re-enable depth test (it's normally on) */
	R_SetDepthTest (true);
}

qboolean GL_PostProcess_Active (void)
{
	return pp_active;
}

/* Active is "post-processing ran this frame"; Available is "the shader linked
 * and the chain could run at all".  `renderer_status` wants the second.  */
qboolean GL_PostProcess_Available (void)
{
	return pp_initialized;
}

void GL_PostProcess_RequestWaterwarpPreview (float duration)
{
	pp_waterwarp_preview_end = cl.time + duration;
}

void GL_PostProcess_ResetWaterwarpPreview (void)
{
	pp_waterwarp_preview_end = -1.0f;  /* Clear preview timer on level change */
}
