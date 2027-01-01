/* gl_postprocess.h -- GLSL post-process gamma/contrast correction
 *
 * Since SDL3 removed hardware gamma support, this implements gamma and
 * contrast adjustment via a full-screen GLSL post-process pass.  The
 * scene is rendered into an FBO, then blitted to the default framebuffer
 * with a shader that applies gamma and contrast correction.
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#ifndef __GL_POSTPROCESS_H
#define __GL_POSTPROCESS_H

/* The nearest-colour palette LUT's grid edge (r_softemu 1/2, GitHub #80; see
 * gl_postprocess.c).  Here rather than there because the GPU builder's
 * program row in gl_shader.c compiles it in as LUT_DIM (#340 P1b). */
#define PP_LUT_DIM	128

/* Call once after GL context creation (from GL_Init or similar). */
void GL_PostProcess_Init (void);

/* Call when the GL context is being torn down. */
void GL_PostProcess_Shutdown (void);

/* Call at the start of each frame, before any rendering.
 * Binds the scene FBO if gamma/contrast adjustment is active. */
void GL_PostProcess_BeginFrame (void);

/* Call after 3D rendering but before 2D HUD drawing.
 * Resolves the scaled FBO to native resolution so HUD renders crisp. */
void GL_PostProcess_End3D (void);

/* Call at the end of each frame, after all rendering but before
 * SDL_GL_SwapWindow.  Blits the scene texture to the default
 * framebuffer with gamma/contrast applied. */
void GL_PostProcess_EndFrame (void);

/* Returns true if post-processing is currently active. */
qboolean GL_PostProcess_Active (void);

/* MSAA samples the scene FBO uses (0 = none): vid_config_fsaa clamped to
 * the driver and forced 0 under -gpu.  gl_lodbias auto reads this. */
int PP_SceneSamples (void);

/* Returns true if the post-process chain initialized successfully at all. */
qboolean GL_PostProcess_Available (void);

/* Request a brief waterwarp preview animation (duration in seconds). */
void GL_PostProcess_RequestWaterwarpPreview (float duration);
void GL_PostProcess_ResetWaterwarpPreview (void);

/* jsHexen2 display settings are separate from native lightmap and screen controls. */
extern cvar_t r_js_display;
extern cvar_t waterscreendeform;

/* Render scale cvar (0.25 - 1.0, lower = chunkier pixels) */
extern cvar_t r_scale;

/* Software rendering emulation (0=off, 1=dithered, 2=banded) */
extern cvar_t r_softemu;
extern cvar_t r_dither;
extern cvar_t r_softemu_dither_screen;
extern cvar_t r_softemu_dither_texture;
extern cvar_t r_softemu_lightmap_banding;
extern cvar_t r_softemu_mdl_warp;
extern cvar_t r_softemu_spans;
/* r_softemu_spans' cell width in render pixels (0 = off), and an override for
 * one immediate-mode batch; gl_rmain.c.  GitHub #176. */
struct glprogram_s;
float R_SpanCell (qboolean liquid);
void R_SetSpanCell (const struct glprogram_s *p, float cell);
/* -1 auto, 0 naive RGB, 1 Riemersma, 2 OKLab.  Selects the colour-distance
 * function the r_softemu 1/2 nearest-colour LUT minimises; inert at
 * r_softemu 3 unless the game ships no gfx/colormap.lmp.  uhexen2-h8yy. */
extern cvar_t r_softemu_metric;
/* The four floats the world shader's u_softemu wants; see the definition in
 * gl_postprocess.c for how our r_softemu ladder maps onto Ironwail's.
 * uhexen2-a5nn.3. */
void R_SoftEmuParams (float out[4]);
/* True when alias models should draw through the noperspective shader
 * variant this frame.  uhexen2-ktjv. */
qboolean R_SoftEmuMdlWarp (void);

/* HDR rendering (0=off, 1=ACES tonemapping) */
extern cvar_t r_hdr;

/* Screen-space reflections on floors and water (0=off, 1=on, #200). */
extern cvar_t r_ssr;
void GL_PostProcess_SetSsrView (const float proj[16], const float world_mv[16]);
extern cvar_t r_sunshafts;
qboolean GL_PostProcess_SunShaftsOn (void);
extern cvar_t r_projection;
extern cvar_t ffov;
qboolean GL_PostProcess_ProjectionActive (void);
qboolean GL_PostProcess_ProjectionCapturing (void);
int GL_PostProcess_ProjectionSize (void);
qboolean GL_PostProcess_ProjectionBegin (int *out_size);
void GL_PostProcess_ProjectionBindFace (int face);
void GL_PostProcess_ProjectionEnd (const float forward[3], const float right[3], const float up[3]);
extern cvar_t r_hdr_exposure;
/* Auto exposure (eye adaptation) on top of it, FTEQW's cvar (#1304 P1) */
extern cvar_t r_hdr_irisadaptation;

/* Order-Independent Transparency (WBOIT) */
extern cvar_t r_oit;

/* Bloom post-process (bright-pass → downsample pyramid → upsample composite) */
extern cvar_t r_bloom;
extern cvar_t r_bloom_intensity;
extern cvar_t r_bloom_threshold;

/* Depth of field (GitHub #181), desktop OpenGL only; see gl_postprocess.c */
extern cvar_t r_dof;
extern cvar_t r_dof_focus;
extern cvar_t r_dof_range;
extern cvar_t r_dof_strength;
void OIT_BeginTranslucency (void);
void OIT_EndTranslucency (GLuint scene_fbo);
qboolean OIT_NextPass (void);	/* r_oit 2: draw the translucents again while true (#87) */
qboolean OIT_KeepChains (void);	/* this pass's lists are drawn again; do not consume them */
qboolean OIT_Active (void);	/* OIT is built and r_oit is on */
qboolean OIT_InPass (void);	/* currently between Begin/EndTranslucency */
void OIT_ApplyPassBlend (void);	/* the current OIT pass's per-target blend (#587) */
#ifdef USE_SDL_GPU
void OIT_GpuStatus (void);	/* renderer_status: OIT under -gpu MSAA (#340 P6e) */
#endif
GLuint GL_GetSceneFBO (void);
/* The scene FBO's sample count while it is bound for the 3D view, 0 when
 * there is none or it is not multisampled (#340 P6d: SSAO steps down under
 * -gpu MSAA). */
int GL_PostProcess_SceneFBOSamples (void);
#ifdef USE_SDL_GPU
/* renderer_status under -gpu: the MSAA scene and what steps down with it. */
void GL_PostProcess_GPUStatus (void);
#endif

/* Sampler-readable depth/stencil texture from the scene FBO, or 0 if no
 * FBO is active (or running in the dead MSAA branch). Used by Hi-Z
 * occlusion culling — uhexen2-xd87. */
GLuint GL_PostProcess_GetSceneDepthTex (void);

/* Current scene FBO size in pixels (after r_scale).  Returns false if no
 * FBO is active. */
qboolean GL_PostProcess_GetSceneSize (int *w, int *h);

/* Soft particles (uhexen2-mf9u).  r_softparticles fades a sprite's alpha as
 * it approaches the opaque geometry behind it, so billboards that intersect
 * a wall dissolve into it instead of being sliced along the intersection.
 * r_softparticles_scale is the fade distance in world units. */
extern cvar_t r_softparticles;
extern cvar_t r_softparticles_scale;

/* Snapshot the opaque scene depth for this frame's soft-particle fade and
 * corona occlusion.  Call after the last opaque draw and before any
 * translucent one; a no-op when neither wants it, and for the soft particles
 * when the scene is multisampled. */
void GL_SoftDepth_Capture (qboolean coronas);

/* The depth snapshot taken by GL_SoftDepth_Capture, or 0 when there isn't
 * one for this frame.  Sample it at gl_FragCoord.xy — it is the size of the
 * current render target. */
GLuint GL_SoftDepth_GetTex (void);

/* The same snapshot for gl_coronas.c's occlusion taps, which also take one
 * sample of a multisampled scene's depth (#1304 L6); 0 when there is none. */
GLuint GL_CoronaDepth_GetTex (void);

/* OIT_OUTPUT macro for injection into translucent fragment shaders.
 * Replaces `out vec4 fragColor` with MRT outputs when OIT==1. */
extern const char *OIT_OUTPUT_GLSL_STR;

#endif	/* __GL_POSTPROCESS_H */
