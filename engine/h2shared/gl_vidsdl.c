/*
 * gl_vidsdl.c -- SDL GL vid component
 * Select window size and mode and init SDL in GL mode.
 *
 * Changed 7/11/04 by S.A.
 * - Fixed fullscreen opengl mode, window sizes
 * - Options are now: -fullscreen, -height, -width, -bpp
 * - The "-mode" option has been removed
 *
 * Changed 7/01/06 by O.S
 * - Added video modes enumeration via SDL
 * - Added video mode changing on the fly.
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2004-2005  Steven Atkinson <stevenaaus@yahoo.com>
 * Copyright (C) 2005-2016  O.Sezer <sezero@users.sourceforge.net>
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

#define	__GL_FUNC_EXTERN

#include "quakedef.h"
#include "cfgfile.h"
#include "bgmusic.h"
#include "cdaudio.h"
#include "sdl_inc.h"
#include "platform_window.h"
#include "menu_pointer.h"
#include "gl_postprocess.h"
#include "gl_shader.h"
#include "gl_lightcluster.h"
#include "gl_shadow.h"		/* R_Shadow_Shutdown, #97 */
#include "gl_ssao.h"
#include "gl_waterreflect.h"	/* R_WaterReflect_Shutdown (#30) */
#include "gl_pipeline.h"
#include "gl_vbo.h"
#include "gl_uniforms.h"
#include "gl_texteff.h"		/* R_TextEff_Apply after the static rebuild (#808) */
#include "gl_sky.h"		/* Sky_ContextLost/Restored across the context teardown */
#include "filenames.h"
#ifdef USE_SDL_GPU
#include "rg_device.h"	/* -gpu: SDL_GPU device, null GL table (#340) */
#endif

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <emscripten/html5_webgl.h>
#endif


/* GL 4.3 debug message callback */
#ifndef GL_DEBUG_OUTPUT
#define GL_DEBUG_OUTPUT				0x92E0
#define GL_DEBUG_OUTPUT_SYNCHRONOUS		0x8242
#define GL_DEBUG_SEVERITY_HIGH			0x9146
#define GL_DEBUG_SEVERITY_MEDIUM		0x9147
#define GL_DEBUG_SEVERITY_LOW			0x9148
#define GL_DEBUG_SEVERITY_NOTIFICATION		0x826B
#define GL_DEBUG_SOURCE_API			0x8246
#define GL_DEBUG_TYPE_ERROR			0x824C
#define GL_DEBUG_TYPE_UNDEFINED_BEHAVIOR	0x824D
#define GL_DEBUG_TYPE_PERFORMANCE		0x8250
#define GL_DEBUG_TYPE_OTHER			0x8251
#endif
typedef void (APIENTRY *GLDEBUGPROC)(GLenum source, GLenum type, GLuint id,
	GLenum severity, GLsizei length, const char *message, const void *userParam);
typedef void (APIENTRY *glDebugMessageCallback_f)(GLDEBUGPROC callback, const void *userParam);

/* KHR_debug is GL 4.3 / GLES 3.2 and the engine requests an ES 3.0 context,
 * so none of this exists on that tier — it polls glGetError instead, below. */
#ifndef USE_GLES
static glDebugMessageCallback_f glDebugMessageCallback_fp;

static const char *GL_DebugSeverityStr (GLenum severity)
{
	switch (severity)
	{
	case GL_DEBUG_SEVERITY_HIGH:		return "HIGH";
	case GL_DEBUG_SEVERITY_MEDIUM:		return "MEDIUM";
	case GL_DEBUG_SEVERITY_LOW:		return "LOW";
	case GL_DEBUG_SEVERITY_NOTIFICATION:	return "NOTE";
	default:				return "?";
	}
}

static void APIENTRY GL_DebugCallback (GLenum source, GLenum type, GLuint id,
	GLenum severity, GLsizei length, const char *message, const void *userParam)
{
	(void)source; (void)id; (void)length; (void)userParam;
	if (severity == GL_DEBUG_SEVERITY_NOTIFICATION)
		return;  /* skip noise */
	Con_Printf ("GL [%s]: %s\n", GL_DebugSeverityStr(severity), message);
	if (type == GL_DEBUG_TYPE_ERROR || type == GL_DEBUG_TYPE_UNDEFINED_BEHAVIOR)
		Con_Printf ("GL: fatal error type — check qconsole.log\n");
}
#endif	/* !USE_GLES */

/* ------------------------------------------------------------------ */
/* Error reporting for the ES tier                                     */
/* ------------------------------------------------------------------ */

/* KHR_debug is GL 4.3 / GLES 3.2, and VID_SetMode asks SDL only for an ES 3.0
 * context, so the callback above does not exist on this tier and every GL
 * error it makes would be discarded unseen.  That is not hypothetical: the
 * GL_RGB8 upload bug (uhexen2-6yh1) failed 55 texture uploads on every map
 * load — blacking out the status bar, conback, the sky and the liquid warps —
 * and printed nothing at all, in the browser or anywhere else, until someone
 * hand-instrumented glTexImage2D.  A drained glGetError once a frame would
 * have said so on the first run.  uhexen2-ekuj.
 *
 * One glGetError per frame is negligible.  The budget exists because a single
 * bad call in a per-object loop can raise thousands of errors a frame, and a
 * console that scrolls is no more useful than a silent one; it is reset by
 * GL_Init so startup and every vid_restart get a fresh allowance rather than
 * one allowance for the whole session. */
#ifdef USE_GLES
#define GL_ERROR_REPORT_BUDGET	32

static int	gl_errors_reported;

static const char *GL_ErrorStr (GLenum e)
{
	switch (e)
	{
	case 0x0500:	return "GL_INVALID_ENUM";
	case 0x0501:	return "GL_INVALID_VALUE";
	case 0x0502:	return "GL_INVALID_OPERATION";
	case 0x0503:	return "GL_STACK_OVERFLOW";
	case 0x0504:	return "GL_STACK_UNDERFLOW";
	case 0x0505:	return "GL_OUT_OF_MEMORY";
	case 0x0506:	return "GL_INVALID_FRAMEBUFFER_OPERATION";
	default:	return "GL_?";
	}
}

/* Drain the error queue and report what is in it.  `tag` names the point in
 * the frame that noticed, which is as much locality as glGetError can give —
 * the offending call is somewhere since the previous drain. */
static void GL_PollErrors (const char *tag)
{
	GLenum	e;
	int	drained = 0;

	/* Bounded because a lost context returns the same error forever and
	 * this would otherwise not terminate. */
	while (drained < 64 && (e = glGetError_fp()) != 0)
	{
		drained++;
		if (gl_errors_reported >= GL_ERROR_REPORT_BUDGET)
			continue;
		gl_errors_reported++;
		Con_Printf ("GL error %s (0x%04x) detected at %s\n",
			    GL_ErrorStr(e), (unsigned int)e, tag);
		if (gl_errors_reported == GL_ERROR_REPORT_BUDGET)
			Con_Printf ("GL: further errors suppressed until vid_restart\n");
	}
}
#else
#define GL_PollErrors(tag)	((void)0)
#endif	/* USE_GLES */

#define WARP_WIDTH		320
#define WARP_HEIGHT		200
static vid_window_t	video = { .current = -1 };
static vid_selection_t	selection;
static vid_backend_t	backend;
static SDL_DisplayMode	**display_modes;

/* SDL owns these records. The policy may read their fields only during the
 * synchronous collect/best call, before SDL_free. */
static void VID_ReadDisplay (int i, vid_size_t *size, float *rate)
{
	size->width = display_modes[i]->w;
	size->height = display_modes[i]->h;
	*rate = display_modes[i]->refresh_rate;
}

#	define WM_TITLEBAR_TEXT	"Hexen II"
#	define WM_ICON_TEXT	"HEXEN2"

typedef struct {
	int	red,
		green,
		blue,
		alpha,
		depth,
		stencil;
} attributes_t;
static attributes_t	vid_attribs;

static SDL_Window	*window;
static SDL_GLContext	glcontext;
#ifdef USE_SDL_GPU
#ifdef GL_DLSYM
static qboolean GL_OpenLibrary (const char *name);	/* the GL fallback */
#endif
/* Why OpenGL could not start, once SDL_GPU has been asked to stand in (#833). */
static char		vid_gl_refused[256];
#endif

// vars for vid state
viddef_t	vid;			// global video state
modestate_t	modestate = MS_UNINIT;

static qboolean	vid_initialized = false;
qboolean	in_mode_set = false;

// cvar vid_mode must be set before calling
// VID_SetMode, VID_ChangeVideoMode or VID_Restart_f
static cvar_t	vid_mode = {"vid_mode", "0", CVAR_NONE};
static cvar_t	vid_config_consize = {"vid_config_consize", "640", CVAR_ARCHIVE};
/* --- the console canvas, in Ironwail's two spellings ---------------------
 *
 * Upstream has a pair: scr_conwidth is an absolute width and wins when it is
 * set, scr_conscale is a divisor over the framebuffer width and takes over
 * when the width is unset (zero).  We had only the absolute half, spelled
 * vid_config_consize, and no way at all to say "console at half the mode",
 * which is the form that survives a resolution change.
 *
 * scr_conwidth is a plain alias of vid_config_consize: same value space, same
 * clamps.  vid_config_consize stays the archived name -- it is what every
 * existing config carries, and it is read out of config.cfg early by name
 * (read_vars below) because VID_Init needs it before the mode is set.
 *
 * Zero is upstream's "unset", and taking it that way costs nothing here: the
 * old code clamped a zero up to MIN_WIDTH, so it produced the same console as
 * 320 and could not have meant anything else.
 *
 * The one place we cannot follow upstream is the default.  Theirs is
 * conwidth 0 / conscale 1, so their multiplier is live out of the box; ours
 * has been an absolute 640 since long before this, and changing that would
 * move the console and HUD scale under every player at once.  So the width
 * keeps its default and wins, which would leave `scr_conscale 2` looking
 * broken -- setting the multiplier therefore hands it the console by zeroing
 * the width (VID_ConSize_f), which is exactly the state upstream ships in.
 *
 * uhexen2-a5nn.33
 */
static cvar_t	alias_scr_conwidth = {"scr_conwidth", "640", CVAR_NONE};
static cvar_t	scr_conscale = {"scr_conscale", "0", CVAR_ARCHIVE};
/* --- the 2D pixel aspect -------------------------------------------------
 *
 * Ironwail's scr_pixelaspect, name and default verbatim.  Displayed pixel
 * width / height for the INTERFACE: 1 is square, and "5:6" is the 320x200
 * stretched over 4:3 look the original games were authored for.  Accepts
 * either a "num:denom" string or a plain number, clamped to 0.5..2, all of
 * which is upstream's VID_RecalcInterfaceSize verbatim.
 *
 * NOT the same knob as vid_pixelaspect (uhexen2-c01c), which answers the same
 * question for the 3D field of view and has nothing to do with the 2D canvas.
 * The names are this close because the concept is the same and the two things
 * it is applied to are not; each cvar's comment points at the other, which is
 * the one case where two similar names beats renaming either.
 *
 * uhexen2-a5nn.37
 */
static cvar_t	scr_pixelaspect = {"scr_pixelaspect", "1", CVAR_ARCHIVE};
/* Raised around every engine-side write to the pair, so a writeback cannot
 * re-enter the callback that produced it. */
static qboolean	vid_consize_recalc = false;
/* Not archived any more: vid_width / vid_height / vid_fullscreen /
 * vid_desktopfullscreen below are the archived spelling now, and these three
 * mirror to them.  Writing both would put two names for one setting in
 * config.cfg, where a hand-edit of one and not the other resolves by file
 * order.  An older config.cfg that still carries these reads back fine --
 * reading one sets its twin.  uhexen2-a5nn.26 */
static cvar_t	vid_config_glx = {"vid_config_glx", "640", CVAR_NONE};
static cvar_t	vid_config_gly = {"vid_config_gly", "480", CVAR_NONE};
static cvar_t	vid_config_fscr= {"vid_config_fscr", "1", CVAR_NONE};	/* 0=windowed, 1=borderless, 2=fullscreen */
static cvar_t	vid_window_x = {"vid_window_x", "-1", CVAR_ARCHIVE};
static cvar_t	vid_window_y = {"vid_window_y", "-1", CVAR_ARCHIVE};
static cvar_t	vid_vsync = {"vid_vsync", "0", CVAR_ARCHIVE};	/* 0=off, 1=on, -1=adaptive */
/* Which renderer backend to start with, read at startup (RG_Init reads it
 * from config.cfg ahead of the video, as -gpu would be): "opengl", or one of
 * SDL_GPU's drivers -- "vulkan", "direct3d12" on Windows -- which starts the
 * SDL_GPU backend on that driver (#340), or "auto": SDL_GPU on Vulkan when
 * the device passes RG_CreateDevice's probe (it gives the engine what GL 4.3
 * does), OpenGL otherwise, with renderer_status saying which and why.
 * "gles" on the GLES tier and "metal" on macOS, each the only backend
 * there; any other value, auto included, starts the one backend the build
 * has.  Archived, so a choice made in the Rendering menu holds; it takes
 * effect at the next start.  The default stays "opengl".  -gpu and
 * -gpudriver still win over it.  GitHub #103. */
#if defined(USE_GLES)
static cvar_t	r_renderer = {"r_renderer", "gles", CVAR_ARCHIVE};
#else
#ifdef USE_SDL_GPU
#ifdef RG_ONLY
#define R_RENDERER_DEFAULT	"metal"
#endif
#endif
#ifndef R_RENDERER_DEFAULT
#define R_RENDERER_DEFAULT	"opengl"
#endif
static cvar_t	r_renderer = {"r_renderer", R_RENDERER_DEFAULT, CVAR_ARCHIVE};
#endif

qboolean VID_RendererAuto (void)
{
#ifdef USE_SDL_GPU
	return RG_AutoDecided ();
#else
	return false;
#endif
}

const char *VID_RendererName (void)
{
#ifdef USE_SDL_GPU
	if (R_GPU ())
		return RG_DriverName ();
#endif
#if defined(USE_GLES)
	return "gles";
#else
	return "opengl";
#endif
}
extern cvar_t	gl_texture_anisotropy;	/* defined in gl_draw.c */
static cvar_t	vid_borderless = {"vid_borderless", "0", CVAR_ARCHIVE};
/* Ironwail's: a window dragged to a new size keeps that size across a restart
 * only when this is set.  Off, the mode cvars stay the player's request.  #1270 */
static cvar_t	vid_saveresize = {"vid_saveresize", "0", CVAR_ARCHIVE};
/* Pixel aspect ratio: displayed pixel width / height.  0 means derive it
 * from the video mode, see VID_PixelAspect.  Set it explicitly for a
 * display whose scaling the engine cannot see -- a CRT, a scaler box, or
 * a panel forcing its own aspect.  uhexen2-c01c */
static cvar_t	vid_pixelaspect = {"vid_pixelaspect", "0", CVAR_ARCHIVE};
// cvars for compatibility with the software version
static cvar_t	vid_config_swx = {"vid_config_swx", "320", CVAR_ARCHIVE};
static cvar_t	vid_config_swy = {"vid_config_swy", "240", CVAR_ARCHIVE};

/* --- the Quake-lineage spelling of the mode ------------------------------
 *
 * Every engine in this family since FitzQuake calls it vid_width /
 * vid_height / vid_fullscreen, and that is what a shipped autoexec.cfg, a
 * mod's cfg or a wiki page tells a player to write.  uHexen2 calls the same
 * three things vid_config_glx / vid_config_gly / vid_config_fscr, so all of
 * that landed on nothing at all: `vid_width 800` in a cfg was inert and the
 * only way to ask for a resolution was -width on the command line.
 *
 * This is not a second mode system.  It is the front door onto the one that
 * is already here -- each vid_config_* cvar mirrors to the upstream-named
 * one and back, so whichever name a config, a mod or the menu writes, both
 * agree afterwards.  Nothing outside this file ever read vid_config_glx.
 *
 * vid_fullscreen and vid_desktopfullscreen are two booleans over our one
 * tri-state vid_config_fscr:
 *
 *	fscr 0 = windowed	<->  vid_fullscreen 0
 *	fscr 1 = borderless	<->  vid_fullscreen 1, vid_desktopfullscreen 1
 *	fscr 2 = exclusive	<->  vid_fullscreen 1, vid_desktopfullscreen 0
 *
 * Going windowed deliberately leaves vid_desktopfullscreen alone: it says
 * how to go fullscreen next time, not what is happening now.  Upstream's
 * VID_SyncCvars carries the same note.
 *
 * uhexen2-a5nn.26, item 2 of the a5nn.23 inventory diff.
 */
static cvar_t	vid_width = {"vid_width", "640", CVAR_ARCHIVE};
static cvar_t	vid_height = {"vid_height", "480", CVAR_ARCHIVE};
static cvar_t	vid_fullscreen = {"vid_fullscreen", "1", CVAR_ARCHIVE};
static cvar_t	vid_desktopfullscreen = {"vid_desktopfullscreen", "1", CVAR_ARCHIVE};
/* 0 = whatever the display is already doing, which is also what the mode list
 * gives us because it carries no refresh rate at all.  Nonzero picks the
 * nearest advertised rate at the requested size in exclusive fullscreen;
 * either way VID_SetMode writes back what was actually obtained. */
static cvar_t	vid_refreshrate = {"vid_refreshrate", "0", CVAR_ARCHIVE};

/* A mode cvar is a request, not a setting: nothing moves until vid_restart,
 * the same contract as upstream.  vid_locked suppresses both the reminder and
 * the restart itself, and is held across a gamedir switch so the incoming
 * mod's config.cfg cannot yank the player's resolution out from under them
 * (Host_Game_f queues `vid_unlock` behind the exec).
 *
 * vid_internal_change marks a write the engine made rather than the player --
 * a mirror propagating to its twin, or a writeback of the size actually
 * obtained.  Those must neither print the reminder nor arm vid_changed. */
static qboolean	vid_locked = false;
static qboolean	vid_changed = false;
static qboolean	vid_internal_change = false;

byte		globalcolormap[VID_GRADES*256];
float		RTint[256], GTint[256], BTint[256];
unsigned short	d_8to16table[256];
unsigned int	d_8to24table[256];
unsigned int	d_8to24TranslucentTable[256];
unsigned char	*inverse_pal;

// gl stuff
static void GL_Init (void);

#ifdef GL_DLSYM
static const char	*gl_library;
#endif

static const char	*gl_vendor;
static const char	*gl_renderer;
static const char	*gl_version;

void VID_GetDriverInfo (const char **vendor, const char **device, const char **version)
{
#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		RG_GetDriverInfo (vendor, device, version);
		return;
	}
#endif
	*vendor = gl_vendor;
	*device = gl_renderer;
	*version = gl_version;
}

GLint		gl_max_size = 256;
GLint		gl_hardware_max_size = 256;
GLfloat		gl_max_anisotropy;
gl_renderer_caps_t gl_renderer_caps;
qboolean	gl_have_s3tc = false;
qboolean	gl_have_rgtc = false;
qboolean	gl_have_bptc = false;
float		gldepthmin, gldepthmax;
qboolean	gl_clipcontrol_able = false;
/* User toggle: gl_reversed_z 0 + vid_restart forces forward-Z for
 * debugging regressions in the reversed-Z path. Default on. */
cvar_t		gl_reversed_z = {"gl_reversed_z", "1", CVAR_ARCHIVE};

/* Gamma stuff */
#define	USE_GAMMA_RAMPS			0
static qboolean	gammaworks = false;	// whether hw-gamma works

/* Only the scene FBO is multisampled. Window MSAA caused screen-door
 * transparency; writing that zero back disabled scene AA too (#eh1c). */
static qboolean	sdl_has_multisample = false;
int		gl_max_samples = 0;	/* GL_MAX_SAMPLES query, populated post-context-init */
cvar_t	vid_config_fsaa = {"vid_config_fsaa", "4", CVAR_NONE};	/* read by gl_lodbias auto-scale */
static cvar_t	vid_fsaa = {"vid_fsaa", "4", CVAR_ARCHIVE};	/* upstream spelling; mirrors vid_config_fsaa */
/* Per-sample shading inside the multisampled scene FBO, as a fraction of the
 * samples: 0 = off (one shade per pixel, MSAA smooths geometry edges only),
 * 1 = shade every sample, which is supersampling within the MSAA target and
 * therefore also attacks the aliasing MSAA cannot see -- specular, alpha test,
 * high-frequency textures.  Expensive in proportion.
 *
 * Means nothing unless the scene FBO is actually multisampled (vid_fsaa >= 2)
 * and the driver has glMinSampleShading; gl_postprocess.c checks both.  The
 * ES/WebGL2 tier has neither the entry point nor the extension, so this reads
 * back and archives there and simply never applies.  uhexen2-a5nn.27 */
cvar_t	vid_fsaamode = {"vid_fsaamode", "0", CVAR_ARCHIVE};

// stencil buffer
qboolean	have_stencil = false;

/*
================
GL_InitRendererCaps

Collect what this context can actually do into gl_renderer_caps, for
`renderer_status` and for the Options menu's feature gating.  Every answer here
is read from the tier the rest of the engine already branches on -- the ES tier
has no SSBOs, compute, indirect draw or per-draw-buffer blending at all, and on
the desktop the corresponding entry points are the same ones gl_buffer.c and
gl_postprocess.c probe.  Nothing here decides anything those files do not
already decide for themselves.

Ported from alextnewman/hexenwail d2c46f078.
================
*/
static void GL_InitRendererCaps (void)
{
	memset(&gl_renderer_caps, 0, sizeof(gl_renderer_caps));

#ifdef USE_GLES
	gl_renderer_caps.profile = GL_RENDERER_GLES3;
	gl_renderer_caps.profile_name = "OpenGL ES 3.0 / WebGL2";
	/* GL_TEXTURE_LOD_BIAS is not a texture parameter in ES 3.0 or WebGL2
	 * (0x8501 raises GL_INVALID_ENUM there, GitHub #149).  memset already
	 * cleared it; spelled out so the tier split reads in one place. */
	gl_renderer_caps.texture_lod_bias = false;
	/* Texture swizzle is core ES 3.0 but WebGL2 removed it: every
	 * GL_TEXTURE_SWIZZLE_A call raised GL_INVALID_ENUM in the browser
	 * (254 on demo1), and the opaque alpha it was there to force never
	 * happened.  GL_Upload32 writes that alpha into the texels instead
	 * where this is false.  GitHub #112. */
#ifdef __EMSCRIPTEN__
	gl_renderer_caps.texture_swizzle = false;
#else
	gl_renderer_caps.texture_swizzle = true;
#endif
	/* Anisotropy and float color buffers are extensions on this tier.  In
	 * the browser they must be *enabled* on the context before the enums
	 * become legal, which SDL_GL_ExtensionSupported does not do -- a bare
	 * support query would leave the later glGetFloatv raising
	 * GL_INVALID_ENUM. */
#ifdef __EMSCRIPTEN__
	{
		EMSCRIPTEN_WEBGL_CONTEXT_HANDLE ctx = emscripten_webgl_get_current_context();

		gl_renderer_caps.anisotropy = ctx > 0 &&
			emscripten_webgl_enable_extension(ctx, "EXT_texture_filter_anisotropic") != 0;
		gl_renderer_caps.float_color_buffer = ctx > 0 &&
			emscripten_webgl_enable_extension(ctx, "EXT_color_buffer_float") != 0;
	}
#else
	gl_renderer_caps.anisotropy =
		SDL_GL_ExtensionSupported("GL_EXT_texture_filter_anisotropic");
	gl_renderer_caps.float_color_buffer =
		SDL_GL_ExtensionSupported("GL_EXT_color_buffer_float");
#endif
#else
	gl_renderer_caps.profile = GL_RENDERER_DESKTOP_43;
	gl_renderer_caps.profile_name = "Desktop OpenGL 4.3";
	/* Asserted, not probed.  This tier already requires GL 4.3, where the EXT
	 * is universal (and the ARB spelling is core in 4.6) -- but a driver is
	 * not obliged to advertise both strings, and a probe that came back false
	 * would silently drop anisotropy everywhere and hide the Options row.
	 * Trading a guarantee for a query is not worth it on the tier that has the
	 * guarantee; the ES arm above is where the probe is load-bearing. */
	gl_renderer_caps.anisotropy = true;
	gl_renderer_caps.float_color_buffer = true;	/* core since GL 3.0 */
	gl_renderer_caps.texture_lod_bias = true;	/* core since GL 1.4 */
	gl_renderer_caps.texture_swizzle = true;	/* core since GL 3.3 */
	gl_renderer_caps.shader_storage = (glBindBufferBase_fp != NULL);
	gl_renderer_caps.compute_shaders =
		(glDispatchCompute_fp != NULL) && (glMemoryBarrier_fp != NULL);
	gl_renderer_caps.indirect_draw =
		(glDrawElementsIndirect_fp != NULL) && (glMultiDrawElementsIndirect_fp != NULL);
	gl_renderer_caps.indexed_blending =
		(glBlendFunci_fp != NULL) && (glDrawBuffers_fp != NULL) && (glClearBufferfv_fp != NULL);
	gl_renderer_caps.sample_shading = (glMinSampleShading_fp != NULL);
	gl_renderer_caps.gpu_particles = gl_renderer_caps.shader_storage;
	gl_renderer_caps.skeletal_animation = gl_renderer_caps.shader_storage;
	gl_renderer_caps.oit =
		gl_renderer_caps.indexed_blending && gl_renderer_caps.float_color_buffer;
#endif

	Con_Diagf (GL, "Renderer profile: %s\n", gl_renderer_caps.profile_name);
	Con_Diagf (GL, "HDR render targets: %s\n", gl_renderer_caps.float_color_buffer ? "supported" : "unavailable");
	Con_Diagf (GL, "Shader storage buffers: %s\n", gl_renderer_caps.shader_storage ? "supported" : "CPU fallback");
	Con_Diagf (GL, "Compute shaders: %s\n", gl_renderer_caps.compute_shaders ? "supported" : "CPU fallback");
	Con_Diagf (GL, "Indirect draws: %s\n", gl_renderer_caps.indirect_draw ? "supported" : "sorted draws");
	Con_Diagf (GL, "Order-independent transparency: %s\n",
		   gl_renderer_caps.oit ? "supported" : "sorted transparency");
}

/*
================
GL_RunFramebufferSelfTest

Render-to-texture is load-bearing for the whole post-process chain, and a
driver (or a browser's WebGL2 implementation) that silently refuses an RGBA8
color attachment produces a black screen with no other symptom.  Clear a 2x2
RGBA8 FBO to a known colour and read one texel back.

Diagnostic only: a failure is reported and recorded in gl_renderer_caps, not
fatal.  Bricking startup on a self-test false negative would be worse than the
degraded rendering it is warning about, and the PWA launcher runs its own
WebGL2 gate (web/lib/webgl-diagnostics.js) before it will start the engine at
all -- which, unlike a Sys_Error here, can put the reason in front of the user.

Ported from alextnewman/hexenwail d2c46f078.
================
*/
static qboolean GL_RunFramebufferSelfTest (void)
{
	GLuint		texture = 0, framebuffer = 0;
	GLenum		status;
	GLint		old_fbo = 0, old_texture = 0, old_viewport[4];
	GLfloat		old_clear[4];
	unsigned char	pixel[4] = {0, 0, 0, 0};
	qboolean	passed;

	glGetIntegerv_fp(GL_FRAMEBUFFER_BINDING, &old_fbo);
	glGetIntegerv_fp(GL_VIEWPORT, old_viewport);
	glGetFloatv_fp(GL_COLOR_CLEAR_VALUE, old_clear);

	/* GL_TEXTURE_BINDING_2D is per-unit; this is unit 0's, which gl_texbind.c
	 * keeps active between its calls, and the unit the edit bind below uses. */
	glGetIntegerv_fp(GL_TEXTURE_BINDING_2D, &old_texture);
	R_GenTextures(1, &texture);
	R_BindTextureForEdit (GL_TEXTURE_2D, texture);
	R_TexImage2D(GL_TEXTURE_2D, texture, 0, GL_RGBA8, 2, 2,
			GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	R_TexSetFilter(GL_TEXTURE_2D, texture, GL_NEAREST, GL_NEAREST);

	glGenFramebuffers_fp(1, &framebuffer);
	glBindFramebuffer_fp(GL_FRAMEBUFFER, framebuffer);
	glFramebufferTexture2D_fp(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
				  GL_TEXTURE_2D, texture, 0);
	status = glCheckFramebufferStatus_fp(GL_FRAMEBUFFER);
	if (status == GL_FRAMEBUFFER_COMPLETE)
	{
		glViewport_fp(0, 0, 2, 2);
		glClearColor_fp(0.25f, 0.5f, 0.75f, 1.0f);
		glClear_fp(GL_COLOR_BUFFER_BIT);
		glReadPixels_fp(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
	}

	/* +/-2 on each channel: the clear colour lands between 8-bit steps
	 * (0.25*255 = 63.75) and rounding is the driver's to choose. */
	passed = (status == GL_FRAMEBUFFER_COMPLETE) &&
		 pixel[0] >= 62 && pixel[0] <= 66 &&
		 pixel[1] >= 126 && pixel[1] <= 129 &&
		 pixel[2] >= 190 && pixel[2] <= 193 &&
		 pixel[3] == 255;

	glBindFramebuffer_fp(GL_FRAMEBUFFER, (GLuint)old_fbo);
	glDeleteFramebuffers_fp(1, &framebuffer);
	R_BindTextureForEdit (GL_TEXTURE_2D, (GLuint)old_texture);
	R_DeleteTextures (1, &texture);
	glViewport_fp(old_viewport[0], old_viewport[1], old_viewport[2], old_viewport[3]);
	glClearColor_fp(old_clear[0], old_clear[1], old_clear[2], old_clear[3]);

	gl_renderer_caps.fbo_selftest = passed;
	/* Quiet when it passes, loud when it does not: the pixel/status detail
	 * is what a broken-render report needs, and is worth nothing otherwise. */
	if (passed)
		Con_Diagf (GL, "RGBA8 framebuffer test: passed (status=0x%x pixel=%u,%u,%u,%u)\n",
			   (unsigned int)status, pixel[0], pixel[1], pixel[2], pixel[3]);
	else
		Con_SafePrintf ("WARNING: RGBA8 framebuffer test failed (status=0x%x pixel=%u,%u,%u,%u).\n"
				"Post-processing and render scale will not work.\n",
				(unsigned int)status, pixel[0], pixel[1], pixel[2], pixel[3]);
	return passed;
}

/* Show the diagnostics for this context, including the named compression
 * extensions we probe. gl_max_size can change after the context is created. */
static void GL_Info_f (void)
{
	if (cmd_source != src_command)
		return;
	Con_ShowReport (CON_REPORT_GL);
	if (gl_max_size != gl_hardware_max_size)
		CON_Printf (_PRINT_SAFE | _PRINT_NONOTIFY, "Texture size limited to %d by gl_max_size\n", (int) gl_max_size);
	CON_Printf (_PRINT_SAFE | _PRINT_NONOTIFY, "Use renderer_status for current rendering paths.\n");
}

static void GL_RendererStatus_f (void)
{
#ifdef USE_SDL_GPU
	if (R_GPU())
	{
		RG_Status();
		GL_PostProcess_GPUStatus ();
	}
	RG_StartStatus ();
#endif
#ifdef USE_SDL_GPU
	if (vid_gl_refused[0])
		Con_Printf ("[RENDERER] OpenGL could not start (%s); SDL_GPU took over\n", vid_gl_refused);
#endif
	Con_Printf("[RENDERER] %s | GL=%s | GLSL=%s\n",
		   gl_renderer_caps.profile_name, gl_version,
		   (const char *)glGetString_fp(GL_SHADING_LANGUAGE_VERSION));
	Con_Printf("[RENDERER] drawable=%dx%d viewport=%d,%d %dx%d\n",
		   video.drawable.width, video.drawable.height, glx, gly, glwidth, glheight);
	Con_Printf("[RENDERER] postprocess=%s HDR-targets=%s OIT=%s SSBO=%s "
		   "anisotropy=%s lod-bias=%s FBO-test=%s sample-shading=%s\n",
		   gl_renderer_caps.postprocess ? "ready" : "unavailable",
		   gl_renderer_caps.float_color_buffer ? "yes" : "no",
		   gl_renderer_caps.oit ? "yes" : "sorted fallback",
		   gl_renderer_caps.shader_storage ? "yes" : "CPU fallback",
		   gl_renderer_caps.anisotropy ? "yes" : "no",
		   gl_renderer_caps.texture_lod_bias ? "yes" : "no",
		   gl_renderer_caps.fbo_selftest ? "pass" : "fail",
		   gl_renderer_caps.sample_shading ? "yes" : "no");
	GL_ReportShaderStatus();
	GL_ReportLightmapStatus();
	R_SSAO_Status ();
	Con_Printf("[RENDERER] texture-create calls naming a texture other than the one bound: %d\n",
		   R_TexCreate_Mismatches ());
}

static void GL_RendererSafe_f (void)
{
	Cvar_Set("r_hdr", "0");
	Cvar_Set("r_oit", "0");
	Cvar_Set("r_bloom", "0");
	Cvar_Set("r_js_display", "0");
	Cvar_Set("r_dof", "0");
	Cvar_Set("r_scale", "1");
	Cvar_Set("r_softemu", "0");
	Cvar_Set("gl_fxaa", "0");
	Cvar_Set("r_motionblur", "0");
	Cvar_Set("gl_lightmapfmt", "GL_RGBA");
	Cvar_Set("gl_lmatlas", "1");
	Con_Printf("[RENDERER] Safe graphics defaults applied; reload the map if one is running.\n");
}

// this is useless: things aren't like those in quake
//static qboolean	fullsbardraw = false;

// menu drawing
static void VID_MenuDraw (void);
static void VID_MenuKey (int key);

// input stuff
static void ClearAllStates (void);
static int	enable_mouse;
cvar_t		_enable_mouse = {"_enable_mouse", "1", CVAR_ARCHIVE};


//====================================

//====================================

void VID_LockBuffer (void)
{
// nothing to do
}

void VID_UnlockBuffer (void)
{
// nothing to do
}

void VID_HandlePause (qboolean paused)
{
	switch (hw_window_mouse (_enable_mouse.integer, 0, paused))
	{
	case -1: IN_DeactivateMouse (); break;
	case 1: IN_ReactivateMouse (); break;
	}
}

/*
================
VID_SetWindowTitle
================
*/
void VID_SetWindowTitle (const char *title)
{
	char	buf[1024];

	if (!window)
		return;
	if (!title || !*title)
	{
		SDL_SetWindowTitle (window, WM_TITLEBAR_TEXT);
		return;
	}
	q_snprintf (buf, sizeof(buf), "%s%s", title, WM_TITLEBAR_TEXT);
	SDL_SetWindowTitle (window, buf);
}

SDL_Window *VID_GetWindow (void)
{
	return window;
}

void VID_PointerToFramebuffer (float wx, float wy, float *fx, float *fy)
{
	int	w = 0, h = 0, pw = 0, ph = 0;

	if (window)
	{
		SDL_GetWindowSize (window, &w, &h);
		SDL_GetWindowSizeInPixels (window, &pw, &ph);
	}
	/* GL_BeginRendering puts the framebuffer at 0,0 of the drawable */
	*fx = MenuPointer_PointsToPixels (wx, w, pw);
	*fy = MenuPointer_PointsToPixels (wy, h, ph);
}

qboolean VID_HasMouseOrInputFocus (void)
{
	return (SDL_GetWindowFlags(window) & (SDL_WINDOW_MOUSE_FOCUS | SDL_WINDOW_INPUT_FOCUS)) != 0;
}

qboolean VID_IsMinimized (void)
{
	/* SDL3: SDL_WINDOW_SHOWN removed; check SDL_WINDOW_MINIMIZED instead */
	return (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) != 0;
}

static int VID_Fullscreen (void)
{
	return window && (SDL_GetWindowFlags (window) & SDL_WINDOW_FULLSCREEN);
}

static vid_size_t VID_Drawable (void)
{
	vid_size_t size = {0};
	if (window)
		SDL_GetWindowSizeInPixels (window, &size.width, &size.height);
	return size;
}

static vid_size_t VID_Logical (int query)
{
	vid_size_t size;
	if (!query || !window || !SDL_GetWindowSize (window, &size.width, &size.height))
		return (vid_size_t){0};
	return size;
}

static float VID_RefreshRate (void)
{
	const SDL_DisplayMode *dm = SDL_GetCurrentDisplayMode (SDL_GetDisplayForWindow (window));
	return dm ? dm->refresh_rate : 0;
}

static void VID_SetCanvas (vid_size_t size)
{
	vid.width = vid.conwidth = size.width;
	vid.height = vid.conheight = size.height;
	VID_RecalcInterfaceSize ();
}

static void VID_WriteSizeCvars (vid_size_t request)
{
	Cvar_SetValueQuick (&vid_config_glx, request.width);
	Cvar_SetValueQuick (&vid_config_gly, request.height);
}

#ifdef __EMSCRIPTEN__
EMSCRIPTEN_KEEPALIVE void Hexenwail_ResizeCanvas (int css_width, int css_height)
{
	vid_update_t update;
	qboolean saved;
	if (!window || css_width <= 0 || css_height <= 0)
		return;
	SDL_SetWindowSize (window, css_width, css_height);
	SDL_SyncWindow (window);
	update = hw_window_resize (&video, 1, 0, 0, 0, 0, VID_Drawable (), 1);
	if (!update.changed)
		return;
	VID_SetCanvas (video.drawable);
	saved = vid_internal_change;
	vid_internal_change = true;
	VID_WriteSizeCvars (update.request);
	vid_internal_change = saved;
	vid.recalc_refdef = 1;
	glViewport_fp (0, 0, video.drawable.width, video.drawable.height);
	Con_SafeDPrintf ("[RENDERER] Canvas synchronized: CSS=%dx%d drawable=%dx%d\n",
			 css_width, css_height, video.drawable.width, video.drawable.height);
}
#endif


//====================================

/*
 * The window icon is the Hexenwail XII mark, embedded as a 128px RGBA PNG
 * by tools/gen_icons.sh.  It
 * replaces the 32px one-bit xbm the engine inherited from uHexen2, which drew
 * a red stencil in taskbars and alt-tab switchers.
 *
 * Every desktop target sets it: X11 and Windows take it per window, and on
 * macOS SDL hands it to NSApp as the Dock icon, which is the only icon a bare
 * (non-.app) binary gets.  Wayland ignores it unless the compositor speaks
 * xdg-toplevel-icon; there the icon comes from the .desktop file that the app
 * id set in Sys_SDLInit names.  The browser has no window icon to set.
 */
#if !defined(__EMSCRIPTEN__)
#include "../resource/hexenwail_icon.h"
#include "stb_image.h"	/* declarations only; img_load.c holds the implementation */
#endif

static void VID_SetIcon (void)
{
#if !defined(__EMSCRIPTEN__)
	SDL_Surface	*icon;
	unsigned char	*rgba;
	int		w, h, channels;

	rgba = stbi_load_from_memory (hexenwail_icon_png, (int) sizeof(hexenwail_icon_png),
				      &w, &h, &channels, 4);
	if (rgba == NULL || w != HEXENWAIL_ICON_SIZE || h != HEXENWAIL_ICON_SIZE)
	{
		Con_SafeDPrintf ("VID_SetIcon: embedded icon failed to decode\n");
		if (rgba)
			stbi_image_free (rgba);
		return;
	}

	/* stb_image returns R,G,B,A bytes in memory order, which SDL names
	 * ABGR8888 on little-endian and RGBA8888 on big-endian; RGBA32 is the
	 * alias that means "these bytes" on both. */
	icon = SDL_CreateSurfaceFrom (w, h, SDL_PIXELFORMAT_RGBA32, rgba, w * 4);
	if (icon)
	{
		if (!SDL_SetWindowIcon (window, icon))
			Con_SafeDPrintf ("VID_SetIcon: %s\n", SDL_GetError());
		SDL_DestroySurface (icon);	/* SDL copied the pixels */
	}
	stbi_image_free (rgba);
#endif
}

/*
================
VID_StoreConWidth

Keep the archived width in step with the console we actually built -- but only
when that cvar is what asked for it.  A console driven by scr_conscale must
leave the width at zero: the first writeback would freeze it at whatever the
current mode made it, and the multiplier would never be read again.
================
*/
static void VID_StoreConWidth (int w)
{
	if (!w)
		return;
	vid_consize_recalc = true;
	Cvar_SetValueQuick (&vid_config_consize, w);
	vid_consize_recalc = false;
}


/*
================
VID_RecalcInterfaceSize

Resolves scr_pixelaspect and re-derives the 2D canvas from the console
geometry.  Ironwail's VID_RecalcInterfaceSize: same parser, same 0.5..2 clamp,
same two formulas.  uhexen2-a5nn.37

What it is applied to is where this diverges.  Upstream squashes the
framebuffer and derives the console FROM the result; here the console size is
computed first, by machinery (VID_ConWidth, VID_ChangeConsize,
vid_config_consize) that clamps against modelist[] and archives what it
settles on, and squashing its inputs would put a non-integral height into
arithmetic that round-trips through a cvar.  So conwidth/conheight stay the
console's own geometry and vid.width/vid.height become that geometry squashed
-- which is what CANVAS_DEFAULT orthos to and what every 2D draw call already
reads, so the whole console-scaled half of the interface follows with no call
site changed.

Derived, never accumulated: it always recomputes from conwidth/conheight, so
setting the cvar twice does not squash twice.
================
*/
void VID_RecalcInterfaceSize (void)
{
	float num = 0, denom = 1;
	vid_canvas_t canvas;
	if (scr_pixelaspect.string && *scr_pixelaspect.string &&
	    sscanf (scr_pixelaspect.string, "%f:%f", &num, &denom) != 2)
	{
		num = scr_pixelaspect.value;
		denom = 1;
	}
	canvas = hw_window_canvas ((vid_size_t){vid.conwidth, vid.conheight}, num, denom);
	vid.guipixelaspect = canvas.aspect;
	if (canvas.dimensions.width)
	{
		vid.width = canvas.dimensions.width;
		vid.height = canvas.dimensions.height;
	}
}

/*
================
VID_PixelAspect_f -- called when scr_pixelaspect changes

Applies immediately, the way scr_conwidth and scr_conscale do -- this is an
ordinary cvar a player types, and one that did nothing until the next
vid_restart would be indistinguishable from one nothing reads.
================
*/
static void VID_PixelAspect_f (cvar_t *var)
{
	(void) var;
	VID_RecalcInterfaceSize ();
	vid.recalc_refdef = 1;
}

static void VID_ConWidth (int modenum)
{
	int fs = VID_Fullscreen ();
	vid_size_t logical = VID_Logical (!fs && !video.browser);
	vid_console_t plan = hw_window_console (&video, modenum, logical, fs,
					     vid_config_consize.integer, scr_conscale.value);
	VID_StoreConWidth (plan.store_width);
	if (plan.dimensions.width)
		VID_SetCanvas (plan.dimensions);
}

/*
================
VID_AutoConScale

Put the console on a multiplier chosen from the mode, which is the half of
upstream's scr_autoscale that has anything to do here.  The formula is theirs
(SCR_AutoScale_f): the smaller of the two axes' multiples of 640x480, never
below 1, so a window narrower than it is tall does not get a console that
overflows it.

The other four scales that command sets already have this built in -- ours read
0 as "auto" and re-derive on every resolution change, where upstream's are
plain numbers it has to bake.  Only the console width had no auto to fall back
on, and now it has scr_conscale.  uhexen2-a5nn.33
================
*/
void VID_AutoConScale (void)
{
	float scale = hw_window_autoscale (&video, vid_initialized);
	if (scale)
		Cvar_SetValueQuick (&scr_conscale, scale);
}

/*
================
VID_ConSize_f

Callback on both halves of the pair.  Two jobs.

First, keep the precedence honest.  scr_conwidth wins when it is set, and here
it is set by default, so a player who typed scr_conscale and saw nothing happen
would be right to call it broken; the multiplier therefore takes the width to
zero, and an explicit width takes the multiplier to zero.  Whichever one was
typed last is the one in charge, which is the only rule that reads the same
from the console as it does from a config file.

Second, apply it now.  vid_config_consize was only ever read at mode set, so
setting it did nothing until the next vid_restart.  Upstream's pair applies
immediately (SCR_Conwidth_f), and these are ordinary cvars a player types.
================
*/
static void VID_ConSize_f (cvar_t *var)
{
	if (vid_consize_recalc)
		return;
	vid_consize_recalc = true;

	if (var == &scr_conscale)
	{
		if (var->value > 0.0f)
			Cvar_SetValueQuick (&vid_config_consize, 0);
	}
	else if (vid_config_consize.integer > 0)
	{
		Cvar_SetValueQuick (&scr_conscale, 0);
	}

	if (vid_initialized && video.current >= 0)
	{
		VID_SetCanvas (video.drawable);
		/* The player just said what they want; the "do not re-shrink at
		 * a bigger mode" guard is about mode changes, not about this. */
		video.scaled = true;
		VID_ConWidth (video.current);
		vid.recalc_refdef = 1;
	}

	vid_consize_recalc = false;
}

void VID_ChangeConsize (int dir)
{
	vid_size_t size = hw_window_step_width (&video, dir, vid.conwidth, vid.width);
	if (!size.width)
		return;
	VID_SetCanvas (size);
	/* The menu's +/- is an explicit width, so it moves the console onto
	 * vid_config_consize and takes scr_conscale out of the picture.  Leaving
	 * the multiplier set would win it back at the next mode change and the
	 * player's adjustment would evaporate. */
	vid_consize_recalc = true;
	Cvar_SetValueQuick (&scr_conscale, 0);
	Cvar_SetValueQuick (&vid_config_consize, vid.conwidth);
	vid_consize_recalc = false;
	vid.recalc_refdef = 1;
}

float VID_ReportConsize(void)
{
	return (float)video.modes[video.current].width / vid.conwidth;
}


/*
================
VID_PixelAspect

Displayed width of one pixel divided by its height.  1.0 on any display that
shows the framebuffer at its own resolution; below 1.0 when a wide pixel count
is squeezed into a narrower picture.

This exists because a resolution does not tell you the shape of the picture.
320x200 in a window on a modern panel really is 16:10 with square pixels, but
the same 320x200 as an exclusive fullscreen mode is stretched over whatever the
panel is, and on the VGA hardware the mode came from it was 4:3 -- pixel aspect
0.8333, which is exactly the number r_main.c has carried in the software
renderer since Raven wrote it ("proper 320*200 pixelAspect = 0.8333333").  The
GL path never had it, so it computed the field of view for the pixel rectangle
rather than the picture.

Windowed is square by construction: the window's pixels are the desktop's
pixels.  Fullscreen is the stretch the display applies, taken as the desktop
mode's shape over the mode we are actually rendering -- which yields 1.0 for
fullscreen-desktop, where those are the same thing.

A display whose scaling we cannot see (a CRT, a scaler, a panel forcing its own
aspect) is what vid_pixelaspect is for; any positive value wins outright.
uhexen2-c01c
================
*/
float VID_PixelAspect (void)
{
	const SDL_DisplayMode *dm = NULL;
	if (vid_pixelaspect.value <= 0 && modestate == MS_FULLDIB && window)
		dm = SDL_GetDesktopDisplayMode (SDL_GetPrimaryDisplay ());
	return hw_window_aspect (&video, vid_pixelaspect.value,
				 dm ? (vid_size_t){dm->w, dm->h} : (vid_size_t){0});
}


/*
=================
VID_FSAAMode_f

Clamp into the range glMinSampleShading will apply anyway.  GL silently clamps
to [0,1], so without this `vid_fsaamode 5` reads back 5 for the rest of the
session while behaving as 1 -- a cvar reporting a number that is not what it is
doing.  Upstream leaves it to GL; the readback is worth the four lines.
=================
*/
static void VID_FSAAMode_f (cvar_t *var)
{
	if (var->value < 0.0f)
		Cvar_SetQuick (var, "0");
	else if (var->value > 1.0f)
		Cvar_SetQuick (var, "1");
}

/*
=================
VID_Changed_f

Upstream's reminder that a mode cvar is a request and nothing has moved yet.
Silent for changes the engine made itself -- a mirror propagating to its twin,
or VID_SetMode writing back the size it actually got -- because those are not
pending anything.
=================
*/
static void VID_Changed_f (cvar_t *var)
{
	int action = hw_window_changed (vid_internal_change, in_mode_set, vid_initialized, vid_locked);
	if (action)
		vid_changed = true;
	if (action == 2)
		Con_Printf ("%s %s will be applied after a vid_restart\n",
			    var->name, var->string);
}

/*
=================
VID_MirrorSize_f
VID_MirrorFullscreen_f
VID_MirrorFSAA_f

Keep each uHexen2-named mode cvar and its Quake-lineage twin equal, whichever
one was written.  Recursion is not a hazard: Cvar_SetQuick returns without
touching the callback when the value is already what it is being set to, so
the mirror bottoms out on the first hop back.  The guard is for the reminder,
not for termination -- without it a `vid_fullscreen 1` would print a line
naming vid_config_fscr too.
=================
*/
static void VID_MirrorSize_f (cvar_t *var)
{
	qboolean	saved = vid_internal_change;

	vid_internal_change = true;
	if (var == &vid_width)
		Cvar_SetValueQuick (&vid_config_glx, var->value);
	else if (var == &vid_config_glx)
		Cvar_SetValueQuick (&vid_width, var->value);
	else if (var == &vid_height)
		Cvar_SetValueQuick (&vid_config_gly, var->value);
	else
		Cvar_SetValueQuick (&vid_height, var->value);
	vid_internal_change = saved;

	VID_Changed_f (var);
}

static void VID_MirrorFullscreen_f (cvar_t *var)
{
	qboolean	saved = vid_internal_change;

	vid_mirror_t m = hw_window_mirror (var == &vid_config_fscr, vid_config_fscr.integer,
					   vid_fullscreen.integer, vid_desktopfullscreen.integer);
	vid_internal_change = true;
	if (m.fullscreen >= 0)
	{
		Cvar_SetQuick (&vid_fullscreen, m.fullscreen ? "1" : "0");
		/* Its synchronous mirror can rewrite the legacy value before
		 * the desktop preference is propagated. */
		m = hw_window_mirror (1, vid_config_fscr.integer, vid_fullscreen.integer,
				      vid_desktopfullscreen.integer);
	}
	if (m.desktop >= 0)
		Cvar_SetQuick (&vid_desktopfullscreen, m.desktop ? "1" : "0");
	if (m.config >= 0)
		Cvar_SetValueQuick (&vid_config_fscr, m.config);
	vid_internal_change = saved;

	VID_Changed_f (var);
}

static void VID_MirrorFSAA_f (cvar_t *var)
{
	qboolean	saved = vid_internal_change;

	vid_internal_change = true;
	Cvar_SetValueQuick ((var == &vid_fsaa) ? &vid_config_fsaa : &vid_fsaa,
			    var->value);
	vid_internal_change = saved;

	/* Sample count changes need a restart here even though upstream can do
	 * it live: the scene FBO is reallocated at the new count, which is what
	 * VID_MenuNeedApply already tells the menu. */
	VID_Changed_f (var);
}

/*
=================
VID_ModeCvar_f

vid_mode is the mode-list index, and `vid_mode N; vid_restart` is the old
uHexen2 idiom -- the Display menu's Apply uses it too.  Resolve it back into a
size so that the request the restart reads is the one that was just made,
rather than the size left over from the mode before it.
=================
*/
static void VID_ModeCvar_f (cvar_t *var)
{
	qboolean	saved;

	if (!hw_window_mode_valid (&video, var->integer))
		return;

	saved = vid_internal_change;
	vid_internal_change = true;
	Cvar_SetValueQuick (&vid_width, video.modes[var->integer].width);
	Cvar_SetValueQuick (&vid_height, video.modes[var->integer].height);
	vid_internal_change = saved;
}

/*
=================
VID_SyncCvars

Put the mode cvars back in line with the mode that is actually running, so a
player reading them back sees what is on screen rather than what they asked
for and did not get.  Clears the pending flag with them.
=================
*/
static void VID_SyncCvars (void)
{
	qboolean	saved = vid_internal_change;

	vid_update_t update = hw_window_sync (&video, window != NULL, VID_Fullscreen (),
					      window ? VID_RefreshRate () : 0);
	if (!update.changed)
		return;
	vid_internal_change = true;
	VID_WriteSizeCvars (update.request);
	Cvar_SetQuick (&vid_fullscreen, update.fullscreen ? "1" : "0");
	if (update.refresh >= 0)
		Cvar_SetValueQuick (&vid_refreshrate, update.refresh);
	vid_internal_change = saved;

	vid_changed = false;
}

/*
================
VID_Lock -- ericw, via Ironwail

Hold every mode change until `vid_unlock`.  Used across a gamedir switch: the
incoming mod's config.cfg is about to be exec'd and it carries its own
vid_width / vid_height / vid_fullscreen, which must not move the window the
player is looking at.  Host_Game_f queues the unlock behind the exec.
================
*/
void VID_Lock (void)
{
	vid_locked = true;
	/* The incoming config.cfg carries its own r_renderer too, maybe one
	 * saved before the choice was shared between gamedirs (rg_device.c,
	 * RG_RENDERER_FILE).  The renderer belongs to the machine, not the mod,
	 * so it is held as well, and that copy can neither move it nor be
	 * saved over the shared one. */
	Cvar_LockVar ("r_renderer");
}

static void VID_Unlock_f (void)
{
	VID_SyncCvars ();
	vid_locked = false;
	Cvar_UnlockVar ("r_renderer");
}

static int VID_GPUActive (void)
{
#ifdef USE_SDL_GPU
	return R_GPU ();
#else
	return 0;
#endif
}

static void VID_ApplyVSync (void)
{
	int gpu = VID_GPUActive (), success = 1;
#ifdef USE_SDL_GPU
	if (gpu)
		RG_SetVSync (vid_vsync.integer);
	else
#endif
		success = SDL_GL_SetSwapInterval (vid_vsync.integer);
	if (hw_window_vsync (vid_vsync.integer, gpu, success))
	{
		Con_Printf ("Adaptive vsync not supported, falling back to vsync on\n");
		Cvar_SetQuick (&vid_vsync, "1");
		SDL_GL_SetSwapInterval (1);
	}
}

static void VID_ReportRequest (int modenum)
{
	vid_size_t mode = video.modes[modenum];
	Con_Diagf (GL, "Requested video mode: %dx%d, 32-bit (mode %d)\n",
		   mode.width, mode.height, modenum);
}

static void VID_ApplyFullscreen (int modenum)
{
	int count = 0, best;
	vid_size_t mode = video.modes[modenum];
	switch (hw_window_fullscreen (&video, vid_config_fscr.integer, VID_Fullscreen ()))
	{
	case VID_FS_IGNORE: return;
	case VID_FS_BROWSER:
		Con_Diagf (GL, "Fullscreen is controlled by the browser.\n");
		return;
	case VID_FS_OFFSCREEN:
		Con_Diagf (GL, "Offscreen video uses a windowed surface.\n");
		return;
	case VID_FS_LEAVE:
		if (!SDL_SetWindowFullscreen (window, false))
			Con_SafePrintf ("WARNING: Could not leave fullscreen: %s\n", SDL_GetError ());
		SDL_SyncWindow (window);
		return;
	case VID_FS_EXCLUSIVE:
		display_modes = SDL_GetFullscreenDisplayModes (SDL_GetDisplayForWindow (window), &count);
		best = hw_window_best (mode, vid_refreshrate.value, display_modes ? count : 0, VID_ReadDisplay);
		if (best < 0 || !SDL_SetWindowFullscreenMode (window, display_modes[best]))
		{
			Con_SafePrintf ("WARNING: Exclusive fullscreen at %dx%d is unavailable. Trying borderless fullscreen.\n",
					mode.width, mode.height);
			SDL_SetWindowFullscreenMode (window, NULL);
		}
		SDL_free (display_modes);
		break;
	case VID_FS_DESKTOP:
		SDL_SetWindowFullscreenMode (window, NULL);
		break;
	}
	if (!SDL_SetWindowFullscreen (window, true))
		Con_SafePrintf ("WARNING: Could not enter fullscreen: %s\n", SDL_GetError ());
	SDL_SyncWindow (window);
}

static void VID_AdoptWindowSize (int modenum)
{
	int fs = VID_Fullscreen ();
	vid_size_t logical = VID_Logical (!fs);
	vid_size_t mode = video.modes[modenum];
	vid_update_t update = hw_window_adopt (&video, modenum, fs, vid_config_fscr.integer,
					       VID_Drawable (), logical, VID_RefreshRate ());
	float scale = SDL_GetWindowDisplayScale (window);
	char scaling[32] = "";
	if (update.warn)
		Con_SafePrintf ("WARNING: Requested window size %dx%d is unavailable. Using %dx%d.\n",
				mode.width, mode.height, logical.width, logical.height);
	if (scale > 0)
		q_snprintf (scaling, sizeof(scaling), "%.0f%% scaling, ", 100.0 * scale);
	modestate = fs ? MS_FULLDIB : MS_WINDOWED;
	VID_WriteSizeCvars (update.request);
	if (update.fullscreen >= 0)
		Cvar_SetValueQuick (&vid_config_fscr, update.fullscreen);
	if (update.refresh >= 0)
		Cvar_SetValueQuick (&vid_refreshrate, update.refresh);
	VID_SetCanvas (video.drawable);
	VID_ConWidth (modenum);
	Con_Infof (GL, "\nVideo: %dx%d, %s%s\n", video.drawable.width, video.drawable.height,
		   scaling, hw_window_driver (SDL_GetCurrentVideoDriver ()));
}

static void VID_AdoptFullscreen (int fs, int write)
{
	qboolean saved = vid_internal_change;
	modestate = fs ? MS_FULLDIB : MS_WINDOWED;
	if (write < 0)
		return;
	Con_DPrintf ("Window %s fullscreen\n", fs ? "entered" : "left");
	vid_internal_change = true;
	Cvar_SetQuick (&vid_fullscreen, write ? "1" : "0");
	vid_internal_change = saved;
}

static void VID_AdoptResize (void)
{
	int fs = VID_Fullscreen ();
	vid_size_t old = video.drawable;
	vid_update_t update;
	vid.resized = false;
	update = hw_window_resize (&video, window != NULL, in_mode_set, fs, vid_config_fscr.integer,
				   vid_saveresize.integer, VID_Drawable (), 0);
	if (update.changed < 0)
		return;
	VID_AdoptFullscreen (fs, update.fullscreen);
	if (!update.changed)
		return;
	Con_DPrintf ("Window resized: %dx%d -> %dx%d\n", old.width, old.height,
		     video.drawable.width, video.drawable.height);
	VID_SetCanvas (video.drawable);
	if (update.request.width)
	{
		qboolean saved = vid_internal_change;
		vid_internal_change = true;
		if (update.mode >= 0)
			Cvar_SetValueQuick (&vid_mode, update.mode);
		VID_WriteSizeCvars (update.request);
		vid_internal_change = saved;
	}
	VID_ConWidth (video.current);
	vid.recalc_refdef = 1;
}

#if defined(GL_DLSYM) && !defined(USE_GLES)
/* GL 4.3 or newer, by the "major.minor" GL_VERSION starts with. */
static qboolean GL_VersionIs43 (int major, int minor)
{
	return major > 4 || (major == 4 && minor >= 3);
}
#endif

#ifdef USE_SDL_GPU
/* Why the context VID_SetMode just made cannot run the GL renderer, or NULL.
 *
 * #833: on Windows with no OpenGL driver for the adapter (Microsoft Basic
 * Display Adapter, a driver installed without its OpenGL ICD, a remote
 * session), WGL has no accelerated pixel format.  SDL then takes a generic
 * one, finds no wglCreateContextAttribsARB, and hands back the GL 1.1 GDI
 * context as a success.  glGetString resolves from opengl32.dll's exports;
 * the first GL 1.2+ entry point, glCompressedTexImage2D, cannot.  Nothing on
 * the engine's side makes that context run GL 4.3, so it is caught here,
 * while SDL_GPU can still take the window. */
static const char *VID_GLUnusable (char *why, size_t size)
{
	glGetString_f	getstring;
	const char	*version, *renderer;
	int		major, minor;

	if (!glcontext)
	{
		q_snprintf (why, size, "no OpenGL 4.3 context (%s)", SDL_GetError ());
		return why;
	}
	getstring = (glGetString_f) SDL_GL_GetProcAddress ("glGetString");
	version = getstring ? (const char *) getstring (GL_VERSION) : NULL;
	if (version && sscanf (version, "%d.%d", &major, &minor) == 2 && GL_VersionIs43 (major, minor))
		return NULL;
	renderer = getstring ? (const char *) getstring (GL_RENDERER) : NULL;
	q_snprintf (why, size, "the OpenGL context is %s on %s, and 4.3 is required",
		    version ? version : "of unknown version", renderer ? renderer : "an unknown renderer");
	return why;
}

#endif

static void VID_SetMode (int modenum)
{
	vid_size_t mode = video.modes[modenum];
	vid_backend_result_t result;

	in_mode_set = true;
	backend.initialized = vid_initialized;
	backend.borderless = vid_borderless.integer;
	backend.fullscreen = vid_config_fscr.integer;
	backend.x = vid_window_x.integer;
	backend.y = vid_window_y.integer;
	do
	{
		vid_create_t plan = hw_window_create (&video, &backend);
		SDL_WindowFlags flags = SDL_WINDOW_HIGH_PIXEL_DENSITY;
		int success, refused = 0;
		SDL_GL_SetAttribute (SDL_GL_RED_SIZE, 8);
		SDL_GL_SetAttribute (SDL_GL_GREEN_SIZE, 8);
		SDL_GL_SetAttribute (SDL_GL_BLUE_SIZE, 8);
		SDL_GL_SetAttribute (SDL_GL_ALPHA_SIZE, 8);
		SDL_GL_SetAttribute (SDL_GL_DEPTH_SIZE, 24);
		SDL_GL_SetAttribute (SDL_GL_STENCIL_SIZE, 8);
		SDL_GL_SetAttribute (SDL_GL_DOUBLEBUFFER, 1);
		SDL_GL_SetAttribute (SDL_GL_CONTEXT_MAJOR_VERSION, plan.major);
		SDL_GL_SetAttribute (SDL_GL_CONTEXT_MINOR_VERSION, plan.minor);
		SDL_GL_SetAttribute (SDL_GL_CONTEXT_PROFILE_MASK, backend.gles ?
				    SDL_GL_CONTEXT_PROFILE_ES : SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
		VID_ReportRequest (modenum);
		if (plan.opengl) flags |= SDL_WINDOW_OPENGL;
		if (plan.borderless) flags |= SDL_WINDOW_BORDERLESS;
		if (plan.resizable) flags |= SDL_WINDOW_RESIZABLE;
		window = SDL_CreateWindow ("", mode.width, mode.height, flags);
		if (!window)
			Sys_Error ("Couldn't set video mode: %s", SDL_GetError ());
		if (plan.resizable)
			SDL_SetWindowMinimumSize (window, plan.minimum.width, plan.minimum.height);
		SDL_SetWindowPosition (window, plan.center ? (int)SDL_WINDOWPOS_CENTERED : backend.x,
				       plan.center ? (int)SDL_WINDOWPOS_CENTERED : backend.y);
		VID_ApplyFullscreen (modenum);
#ifdef USE_SDL_GPU
		if (!plan.opengl)
			success = RG_CreateDevice (window, vid_vsync.integer);
		else
#endif
		{
			glcontext = SDL_GL_CreateContext (window);
			success = glcontext != NULL;
#ifdef USE_SDL_GPU
			if (plan.probe)
				VID_GLUnusable (vid_gl_refused, sizeof(vid_gl_refused));
#endif
		}
#ifdef USE_SDL_GPU
		refused = vid_gl_refused[0] != 0;
#endif
		result = hw_window_backend (&backend, success, refused);
		switch (result)
		{
		case VID_NO_GL:
			SDL_DestroyWindow (window);
			window = NULL;
			Sys_Error ("Couldn't create gl context: %s", SDL_GetError ());
#ifdef USE_SDL_GPU
		case VID_NO_GPU:
			Sys_Error ("SDL_GPU (Metal) could not start, and this build has no other renderer; "
				   "the console log says why");
		case VID_NEITHER:
			Sys_Error ("OpenGL could not start: %s.\n"
				   "SDL_GPU could not start either; the log says why.\n"
				   "Check your graphics driver.\n"
				   "Include qconsole.log (-condebug) in your report.", vid_gl_refused);
		case VID_TRY_GPU:
			Con_SafePrintf ("OpenGL cannot start: %s; trying SDL_GPU\n", vid_gl_refused);
			if (glcontext)
				SDL_GL_DestroyContext (glcontext);
			glcontext = NULL;
			SDL_DestroyWindow (window);
			window = NULL;
			break;
		case VID_TRY_GL:
			Con_SafePrintf ("SDL_GPU unavailable, falling back to OpenGL\n");
			SDL_DestroyWindow (window);
			window = NULL;
			if (!GL_OpenLibrary (gl_library))
				Sys_Error ("Unable to load GL library %s", gl_library ? gl_library : SDL_GetError ());
			break;
#endif
		default: break;
		}
	} while (result != VID_BACKEND_READY);
	VID_SetIcon ();
	VID_SetWindowTitle (NULL);
	VID_ApplyVSync ();
	VID_AdoptWindowSize (modenum);
	IN_HideMouse ();
	in_mode_set = false;
}


//====================================

static void VID_InitGamma (void)
{
	gammaworks = false;
	/* SDL2 removed standalone SDL_SetGamma/SDL_GetGammaRamp;
	 * For now, hw-gamma via SDL is not supported. */

	if (!gammaworks)
		Con_Diagf (GL, "Gamma correction: post-processing\n");
}

static void VID_ShutdownGamma (void)
{
	/* hw-gamma restore via SDL not supported */
}

static void VID_SetGamma (void)
{
	/* hw-gamma via SDL not supported */
}

void VID_ShiftPalette (const unsigned char *palette)
{
	VID_SetGamma();
}


static const char *GL_ContextString (GLenum name)
{
	const char *value = (const char *)glGetString_fp (name);
	return value ? value : "(unknown)";
}

static void GL_LogContext (void)
{
	gl_vendor = GL_ContextString (GL_VENDOR);
	gl_renderer = GL_ContextString (GL_RENDERER);
	gl_version = GL_ContextString (GL_VERSION);
	Con_Infof (GL, "Renderer: %s\n", gl_renderer);
	Con_Infof (GL, "OpenGL: %s\n", gl_version);
	Con_Diagf (GL, "OpenGL vendor: %s\n", gl_vendor);
}

#ifndef USE_GLES
/* On Windows only the Sys_Error text reaches the error dialog. */
static void GL_ContextError (const char *reason)
{
	Sys_Error ("%s\nOpenGL 4.3 compatibility profile required.\n"
		   "GL_VERSION: %s\nGL_VENDOR: %s\nGL_RENDERER: %s\n"
		   "Check your graphics driver and any -gllibrary override.\n"
		   "Include qconsole.log (-condebug) in your report.",
		   reason, gl_version, gl_vendor, gl_renderer);
}

/* Program creation (R_Program_Create) is in gl_shader.c */
static void GL_LoadFunctionPointers (void)
{
	/* On desktop GL, dynamically load function pointers */
	/* load shader function pointers */
	glCreateShader_fp = (glCreateShader_f) SDL_GL_GetProcAddress("glCreateShader");
	glDeleteShader_fp = (glDeleteShader_f) SDL_GL_GetProcAddress("glDeleteShader");
	glShaderSource_fp = (glShaderSource_f) SDL_GL_GetProcAddress("glShaderSource");
	glCompileShader_fp = (glCompileShader_f) SDL_GL_GetProcAddress("glCompileShader");
	glGetShaderiv_fp = (glGetShaderiv_f) SDL_GL_GetProcAddress("glGetShaderiv");
	glGetShaderInfoLog_fp = (glGetShaderInfoLog_f) SDL_GL_GetProcAddress("glGetShaderInfoLog");
	glCreateProgram_fp = (glCreateProgram_f) SDL_GL_GetProcAddress("glCreateProgram");
	glDeleteProgram_fp = (glDeleteProgram_f) SDL_GL_GetProcAddress("glDeleteProgram");
	glAttachShader_fp = (glAttachShader_f) SDL_GL_GetProcAddress("glAttachShader");
	glLinkProgram_fp = (glLinkProgram_f) SDL_GL_GetProcAddress("glLinkProgram");
	glUseProgram_fp = (glUseProgram_f) SDL_GL_GetProcAddress("glUseProgram");
	glGetProgramiv_fp = (glGetProgramiv_f) SDL_GL_GetProcAddress("glGetProgramiv");
	glGetProgramInfoLog_fp = (glGetProgramInfoLog_f) SDL_GL_GetProcAddress("glGetProgramInfoLog");
	glGetUniformLocation_fp = (glGetUniformLocation_f) SDL_GL_GetProcAddress("glGetUniformLocation");
	glUniform1i_fp = (glUniform1i_f) SDL_GL_GetProcAddress("glUniform1i");
	glBindAttribLocation_fp = (glBindAttribLocation_f) SDL_GL_GetProcAddress("glBindAttribLocation");

	/* VBO/VAO functions */
	glGenBuffers_fp = (glGenBuffers_f) SDL_GL_GetProcAddress("glGenBuffers");
	glDeleteBuffers_fp = (glDeleteBuffers_f) SDL_GL_GetProcAddress("glDeleteBuffers");
	glBindBuffer_fp = (glBindBuffer_f) SDL_GL_GetProcAddress("glBindBuffer");
	glBufferData_fp = (glBufferData_f) SDL_GL_GetProcAddress("glBufferData");
	glBufferSubData_fp = (glBufferSubData_f) SDL_GL_GetProcAddress("glBufferSubData");
	glGetBufferSubData_fp = (glGetBufferSubData_f) SDL_GL_GetProcAddress("glGetBufferSubData");
	glGenVertexArrays_fp = (glGenVertexArrays_f) SDL_GL_GetProcAddress("glGenVertexArrays");
	glDeleteVertexArrays_fp = (glDeleteVertexArrays_f) SDL_GL_GetProcAddress("glDeleteVertexArrays");
	glBindVertexArray_fp = (glBindVertexArray_f) SDL_GL_GetProcAddress("glBindVertexArray");
	glVertexAttribPointer_fp = (glVertexAttribPointer_f) SDL_GL_GetProcAddress("glVertexAttribPointer");
	glEnableVertexAttribArray_fp = (glEnableVertexAttribArray_f) SDL_GL_GetProcAddress("glEnableVertexAttribArray");
	glDisableVertexAttribArray_fp = (glDisableVertexAttribArray_f) SDL_GL_GetProcAddress("glDisableVertexAttribArray");
	glVertexAttrib4f_fp = (glVertexAttrib4f_f) SDL_GL_GetProcAddress("glVertexAttrib4f");
	glDrawArrays_fp = (glDrawArrays_f) SDL_GL_GetProcAddress("glDrawArrays");
	glDrawElements_fp = (glDrawElements_f) SDL_GL_GetProcAddress("glDrawElements");

	/* Instancing functions (GL 3.1 / ES 3.0) */
	glDrawElementsInstanced_fp = (glDrawElementsInstanced_f) SDL_GL_GetProcAddress("glDrawElementsInstanced");
	glVertexAttribDivisor_fp = (glVertexAttribDivisor_f) SDL_GL_GetProcAddress("glVertexAttribDivisor");
	glVertexAttribIPointer_fp = (glVertexAttribIPointer_f) SDL_GL_GetProcAddress("glVertexAttribIPointer");

	/* Separate vertex attribute bindings (GL 4.3 / ARB_vertex_attrib_binding)
	 * — used by the streaming immediate-mode emulator (uhexen2-y1v5). */
	glVertexAttribFormat_fp = (glVertexAttribFormat_f) SDL_GL_GetProcAddress("glVertexAttribFormat");
	glVertexAttribBinding_fp = (glVertexAttribBinding_f) SDL_GL_GetProcAddress("glVertexAttribBinding");
	glBindVertexBuffer_fp = (glBindVertexBuffer_f) SDL_GL_GetProcAddress("glBindVertexBuffer");

	/* UBO functions (GL 3.1 / ES 3.0) */
	glGetUniformBlockIndex_fp = (glGetUniformBlockIndex_f) SDL_GL_GetProcAddress("glGetUniformBlockIndex");
	glUniformBlockBinding_fp = (glUniformBlockBinding_f) SDL_GL_GetProcAddress("glUniformBlockBinding");
	glGetActiveUniformBlockiv_fp = (glGetActiveUniformBlockiv_f) SDL_GL_GetProcAddress("glGetActiveUniformBlockiv");
	glBindBufferRange_fp = (glBindBufferRange_f) SDL_GL_GetProcAddress("glBindBufferRange");


	/* Compute shader + indirect draw (GL 4.3) */
	glDispatchCompute_fp = (glDispatchCompute_f) SDL_GL_GetProcAddress("glDispatchCompute");
	glMemoryBarrier_fp = (glMemoryBarrier_f) SDL_GL_GetProcAddress("glMemoryBarrier");
	glMultiDrawElementsIndirect_fp = (glMultiDrawElementsIndirect_f) SDL_GL_GetProcAddress("glMultiDrawElementsIndirect");
	glDrawElementsIndirect_fp = (glDrawElementsIndirect_f) SDL_GL_GetProcAddress("glDrawElementsIndirect");

	/* Dynamic-light cube shadow maps (gl_shadow.c, #97).  Optional: the
	 * maps turn themselves off without them. */
	glFramebufferTextureLayer_fp = (glFramebufferTextureLayer_f) SDL_GL_GetProcAddress("glFramebufferTextureLayer");
	glMultiDrawElements_fp = (glMultiDrawElements_f) SDL_GL_GetProcAddress("glMultiDrawElements");

	/* Image load/store + immutable storage (GL 4.2) — Hi-Z (uhexen2-xd87) */
	glBindImageTexture_fp = (glBindImageTexture_f) SDL_GL_GetProcAddress("glBindImageTexture");
	glTexStorage2D_fp = (glTexStorage2D_f) SDL_GL_GetProcAddress("glTexStorage2D");

	/* SSBO functions (GL 4.3 core) */
	glBindBufferBase_fp = (glBindBufferBase_f) SDL_GL_GetProcAddress("glBindBufferBase");

	/* Per-sample fragment shading (GL 4.0) — vid_fsaamode */
	glMinSampleShading_fp = (glMinSampleShading_f) SDL_GL_GetProcAddress("glMinSampleShading");

	/* Per-buffer blending + MRT (GL 4.0) */
	glBlendFunci_fp = (glBlendFunci_f) SDL_GL_GetProcAddress("glBlendFunci");
	glDrawBuffers_fp = (glDrawBuffers_f) SDL_GL_GetProcAddress("glDrawBuffers");
	glClearBufferfv_fp = (glClearBufferfv_f) SDL_GL_GetProcAddress("glClearBufferfv");

	/* GL_ARB_clip_control (core 4.5) — reversed-Z. Optional; null on
	 * older drivers, in which case GL_Init keeps the standard depth
	 * pipeline. */
	glClipControl_fp = (glClipControl_f) SDL_GL_GetProcAddress("glClipControl");

	/* Timer queries (GL 3.3 / GL_ARB_timer_query) */
	glGenQueries_fp = (glGenQueries_f) SDL_GL_GetProcAddress("glGenQueries");
	glDeleteQueries_fp = (glDeleteQueries_f) SDL_GL_GetProcAddress("glDeleteQueries");
	glQueryCounter_fp = (glQueryCounter_f) SDL_GL_GetProcAddress("glQueryCounter");
	glGetQueryObjectui64v_fp = (glGetQueryObjectui64v_f) SDL_GL_GetProcAddress("glGetQueryObjectui64v");
	glGetQueryObjectiv_fp = (glGetQueryObjectiv_f) SDL_GL_GetProcAddress("glGetQueryObjectiv");

	/* Streaming buffer ring (gl_buffer.c) — uhexen2-8pc2.
	 * GL_ARB_buffer_storage (4.4) for persistent-mapped host buffers,
	 * GL_ARB_sync (3.2) for fence-based ring sync, GL_ARB_multi_bind
	 * (4.4) for atomic multi-SSBO bind.  Each is optional; the ring
	 * adapts based on which entry points resolved (probed in GL_Init). */
	glBufferStorage_fp = (glBufferStorage_f) SDL_GL_GetProcAddress("glBufferStorage");
	glMapBufferRange_fp = (glMapBufferRange_f) SDL_GL_GetProcAddress("glMapBufferRange");
	glUnmapBuffer_fp = (glUnmapBuffer_f) SDL_GL_GetProcAddress("glUnmapBuffer");
	glFenceSync_fp = (glFenceSync_f) SDL_GL_GetProcAddress("glFenceSync");
	glDeleteSync_fp = (glDeleteSync_f) SDL_GL_GetProcAddress("glDeleteSync");
	glClientWaitSync_fp = (glClientWaitSync_f) SDL_GL_GetProcAddress("glClientWaitSync");
	glWaitSync_fp = (glWaitSync_f) SDL_GL_GetProcAddress("glWaitSync");
	glBindBuffersRange_fp = (glBindBuffersRange_f) SDL_GL_GetProcAddress("glBindBuffersRange");

	if (!glCreateShader_fp || !glShaderSource_fp || !glCompileShader_fp ||
	    !glCreateProgram_fp || !glAttachShader_fp || !glLinkProgram_fp ||
	    !glUseProgram_fp || !glGetUniformLocation_fp || !glUniform1i_fp)
	{
		GL_ContextError ("Required GL 4.3 shader functions not found");
	}
}
#endif /* !USE_GLES */


#ifdef GL_DLSYM
static qboolean GL_OpenLibrary (const char *name)
{
	/* SDL3 returns bool -- true on success.  SDL2 returned int, -1 on
	 * failure, and a bool is never -1: the old test read every failed
	 * load as a success and made the basedir retry below unreachable. */
	bool	ret;
	char	gl_liblocal[MAX_OSPATH];

	ret = SDL_GL_LoadLibrary(name);

	if (!ret)
	{
		// In case of user-specified gl library, look for it under the
		// installation directory, too: the user may forget providing
		// a valid path information. In that case, make sure it doesnt
		// contain any path information and exists in our own basedir,
		// then try loading it
		if (name != NULL &&
		    FIND_FIRST_DIRSEP(name) == NULL && !HAS_DRIVE_SPEC(name))
		{
			FS_MakePath_BUF (FS_BASEDIR, NULL, gl_liblocal, MAX_OSPATH, name);
			if (! (Sys_FileType(gl_liblocal) & FS_ENT_FILE))
				return false;

			Con_SafePrintf ("WARNING: Could not load OpenGL library %s. Trying %s.\n",
					name, gl_liblocal);

			ret = SDL_GL_LoadLibrary(gl_liblocal);
			if (!ret)
				return false;

			Con_Diagf (GL, "OpenGL loader: %s\n", gl_liblocal);
			return true;
		}

		return false;
	}

	Con_Diagf (GL, "OpenGL loader: %s\n", name ? name : "SDL default");

	return true;
}
#endif	/* GL_DLSYM */


#if defined(GL_DLSYM) && !defined(USE_GLES)
static void GL_Init_Functions (void)
{
	int major, minor;

	/* Windows exports only GL 1.1 from opengl32.dll. Identify the actual
	 * context before looking up anything that needs driver dispatch (#833).
	 * GL_MAJOR_VERSION and the GLSL string aren't legal on a 1.1 context. */
	gl_version = gl_vendor = gl_renderer = "(unknown)";
	if (!glcontext || SDL_GL_GetCurrentContext() != glcontext)
		GL_ContextError ("The OpenGL context is not current.");
	glGetString_fp = (glGetString_f) SDL_GL_GetProcAddress("glGetString");
	if (!glGetString_fp)
		GL_ContextError ("glGetString not found in GL library");
	GL_LogContext ();
	if (sscanf (gl_version, "%d.%d", &major, &minor) != 2)
		GL_ContextError ("Could not determine the desktop OpenGL version.");
	if (!GL_VersionIs43 (major, minor))
		GL_ContextError ("The OpenGL context is too old.");

	/* GL_ResetFunctions clears the table on vid_restart. Only glGetString
	 * has already been resolved for this context. */
#define GL_FUNCTION(ret, func, params)					\
    do {								\
	if (!func##_fp)							\
		func##_fp = (func##_f) SDL_GL_GetProcAddress(#func);	\
	if (!func##_fp)							\
		GL_ContextError (#func " not found in GL library");	\
    } while (0);
#define GL_FUNCTION_OPT(ret, func, params)
#include "gl_func.h"
}
#endif	/* GL_DLSYM && !USE_GLES */

#ifndef USE_GLES
static void GL_ResetFunctions (void)
{
#ifdef	GL_DLSYM
#define GL_FUNCTION(ret, func, params)	\
	func##_fp = NULL;
#endif
#define GL_FUNCTION_OPT(ret, func, params) \
	func##_fp = NULL;
#include "gl_func.h"

	have_stencil = false;
}
#else
/* Emscripten: functions are statically linked, no reset needed */
static inline void GL_ResetFunctions (void) { }
#endif

#ifdef USE_SDL_GPU
/*
===============
GL_Init_NullGL

GL_Init for SDL_GPU mode (#340 P0).  Every GL entry point is a counting
no-op (rg_null.c), and the renderer is initialised against them exactly as
it is against a driver, so the engine runs unchanged and gpu_unrouted shows
what it called.  What this skips is what has a real GL context behind it:
the SDL_GL_* queries, the debug callback, the FBO self-test (it reads
pixels back), and the GL-only capability probes, which stay false.
===============
*/
static void GL_Init_NullGL (void)
{
	RG_NullGL_Install();

	/* The swapchain's colour format; depth and stencil are the backend's
	 * offscreen scene target (rg_frame.c).  Its stencil turns on the sky
	 * depth+stencil pre-pass and the stencilled skybox, as a GL visual's
	 * stencil bits do in GL_Init (#340 P2c). */
	memset (&vid_attribs, 0, sizeof(attributes_t));
	vid_attribs.red = vid_attribs.green = vid_attribs.blue = vid_attribs.alpha = 8;
	have_stencil = RG_DepthHasStencil ();

	gl_vendor = (const char *)glGetString_fp (GL_VENDOR);
	gl_renderer = (const char *)glGetString_fp (GL_RENDERER);
	gl_version = (const char *)glGetString_fp (GL_VERSION);
	Con_Diagf (GL, "OpenGL: inactive (%s; gpu_unrouted counts GL calls)\n", gl_renderer);

	gl_hardware_max_size = RG_MaxTextureSize ();
	GL_ApplyMaxSize ();
	Con_Diagf (GL, "Maximum texture size: %d\n", (int) gl_hardware_max_size);
	/* The device's, not the null table's 0 (#340 P6d): the MSAA scene's
	 * renderbuffers are rg_target.c's, and the menu's Antialiasing row and
	 * PP_SceneSamples' clamp both read this. */
	gl_max_samples = RG_MaxSamples ();
	Con_Diagf (GL, "Maximum MSAA samples: %d\n", gl_max_samples);
	R_TexBind_Init();
	gl_have_s3tc = gl_have_rgtc = gl_have_bptc = false;

	/* Nothing behind GL, so no capability is real: GL_InitRendererCaps
	 * would probe stubs.  Each phase of #340 turns its own on as it routes
	 * it. */
	memset (&gl_renderer_caps, 0, sizeof(gl_renderer_caps));
	gl_renderer_caps.profile = GL_RENDERER_DESKTOP_43;
	gl_renderer_caps.profile_name = "SDL_GPU";
	/* Read-only storage buffers in graphics stages (#340 P2e): rg_buffer.c
	 * binds each GL binding point at its block's slot, so instanced alias
	 * models and skeletal skinning draw as on GL. */
	gl_renderer_caps.shader_storage = true;
	gl_renderer_caps.skeletal_animation = true;
	/* Compute (#340 P5a-2): rg_compute.c runs each dispatch as a compute
	 * pass, so the palette LUT is built on the GPU, as on GL, and so is
	 * the light cluster's froxel grid (P5b) and the world cull, whose
	 * indirect draws are SDL_DrawGPUIndexedPrimitivesIndirect (P5c), its
	 * Hi-Z pyramid (P5d) and SSAO (P5e).  The GPU particles stay off on
	 * every tier. */
	gl_renderer_caps.compute_shaders = true;
	gl_renderer_caps.indirect_draw = true;
	/* RG_TexParameter carries GL_TEXTURE_LOD_BIAS into the sampler's
	 * mip_lod_bias; without this GL_ApplyLodBias dropped gl_lodbias under
	 * -gpu (GitHub #521).  SDL_GPU's Metal driver ignores mip_lod_bias
	 * (SDL_gpu.h), so there the bias is accepted and has no effect. */
	gl_renderer_caps.texture_lod_bias = true;
	/* r_hdr's RGBA16F targets: SDL_GPU requires every driver to render to
	 * R16G16B16A16_FLOAT, and RGT_Format maps GL_RGBA16F to it (#340 P4e).
	 * Before GL_PostProcess_Init, which reads it. */
	gl_renderer_caps.float_color_buffer = true;
	/* OIT's two colour targets with a blend each (#340 P6c): SDL_GPU asks
	 * every Vulkan device for independentBlend, and rg_pipeline.c keys a
	 * blend per target.  renderer_status says so, as GL's caps do. */
	gl_renderer_caps.indexed_blending = true;
	gl_renderer_caps.oit = true;
	/* RG_TexParameter carries GL_TEXTURE_MAX_ANISOTROPY_EXT into the
	 * sampler's max_anisotropy.  Before Draw_Init registers
	 * gl_texture_anisotropy, whose callback clamps to this cap. */
	gl_renderer_caps.anisotropy = true;
	gl_max_anisotropy = RG_MaxAnisotropy ();
	Con_Diagf (GL, "Maximum anisotropy: %gx\n", (double) gl_max_anisotropy);
	Con_Diagf (GL, "Renderer profile: %s\n", gl_renderer_caps.profile_name);
	Con_Diagf (GL, "Texture compression: unavailable\n");

	R_PipelineResetState ();
	R_Uniforms_Init();
	GL_Shaders_Init();
	GL_VBO_Init();
	GL_PostProcess_Init();
	/* The chain runs on rg_target.c's render targets (#340 P4a-2).  The FBO
	 * self-test is GL's (GL_RunFramebufferSelfTest reads pixels back) and
	 * is not run. */
	gl_renderer_caps.postprocess = GL_PostProcess_Available();
	gl_renderer_caps.fbo_selftest = false;

	/* No persistent mapping (glMapBufferRange is a stub returning NULL), no
	 * fences, no multi-bind: the ring takes its BufferSubData path. */
	gl_buffer_storage_able = false;
	gl_sync_able = false;
	gl_multi_bind_able = false;
	gl_ssbo_align = gl_ubo_align = 256;
	GL_CreateFrameResources ();

	/* SDL_GPU's clip space is GL_ZERO_TO_ONE's, so -gpu always runs the
	 * reversed-Z path (#340 P2b), whatever gl_reversed_z says -- it has no
	 * [-1,1] clip to fall back to.  GL_Frustum emits [0,1] and every call
	 * site takes its gl_clipcontrol_able branch, as GL_Init sets it up. */
	gl_clipcontrol_able = true;
	Con_Diagf (GL, "Depth buffer: reversed Z (SDL_GPU)\n");
	R_SetDepthFunc (GL_GEQUAL);
	R_SetClearDepth (0.0);
	R_SetCullFace (GL_FRONT);
	R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	R_ProfileSetGPUUnavailable ("SDL_GPU has no timer queries (#451)");

	/* A NULL here would be called on the first frame that reaches it, far
	 * from the loader that wrote it; RG_NullGL_Verify has named it above. */
	if (RG_NullGL_Verify ())
		Sys_Error ("SDL_GPU: GL entry points were reloaded after the null table was installed");
}
#endif	/* USE_SDL_GPU */

/*
===============
GL_Init
===============
*/
static void GL_Init (void)
{
#ifdef USE_SDL_GPU
	if (R_GPU())
	{
		GL_Init_NullGL();
		return;
	}
#endif
#if defined(GL_DLSYM) && !defined(USE_GLES)
	// initialize gl function pointers
	GL_Init_Functions();
#endif

	// collect the visual attributes
	memset (&vid_attribs, 0, sizeof(attributes_t));
	SDL_GL_GetAttribute(SDL_GL_RED_SIZE, &vid_attribs.red);
	SDL_GL_GetAttribute(SDL_GL_GREEN_SIZE, &vid_attribs.green);
	SDL_GL_GetAttribute(SDL_GL_BLUE_SIZE, &vid_attribs.blue);
	SDL_GL_GetAttribute(SDL_GL_ALPHA_SIZE, &vid_attribs.alpha);
	SDL_GL_GetAttribute(SDL_GL_DEPTH_SIZE, &vid_attribs.depth);
	SDL_GL_GetAttribute(SDL_GL_STENCIL_SIZE, &vid_attribs.stencil);
	if (vid_attribs.red == vid_attribs.green && vid_attribs.red == vid_attribs.blue &&
	    vid_attribs.red == vid_attribs.alpha)
		Con_Diagf (GL, "Framebuffer: RGBA%d, %d-bit depth, %d-bit stencil\n",
			   vid_attribs.red, vid_attribs.depth, vid_attribs.stencil);
	else
		Con_Diagf (GL, "Framebuffer: R%d G%d B%d A%d, %d-bit depth, %d-bit stencil\n",
			   vid_attribs.red, vid_attribs.green, vid_attribs.blue, vid_attribs.alpha,
			   vid_attribs.depth, vid_attribs.stencil);

#if !defined(GL_DLSYM) || defined(USE_GLES)
	GL_LogContext ();
#endif
	Con_Diagf (GL, "GLSL: %s\n", GL_ContextString (GL_SHADING_LANGUAGE_VERSION));
	Con_Diagf (GL, "Drawable: %dx%d, logical video: %dx%d\n",
		   video.drawable.width, video.drawable.height, vid.width, vid.height);

	glGetIntegerv_fp(GL_MAX_TEXTURE_SIZE, &gl_hardware_max_size);
	if (gl_hardware_max_size < 256)	// Refuse to work when less than 256
		Sys_Error ("OpenGL must support textures of at least 256x256 pixels.");
	GL_ApplyMaxSize ();
	Con_Diagf (GL, "Maximum texture size: %d\n", (int) gl_hardware_max_size);

	/* MSAA capability query — populated post-context for the menu picker.
	 * Ironwail-parity: enumerate supported sample counts at runtime. */
	glGetIntegerv_fp(GL_MAX_SAMPLES, &gl_max_samples);
	if (gl_max_samples < 0) gl_max_samples = 0;
	Con_Diagf (GL, "Maximum MSAA samples: %d\n", gl_max_samples);

	/* GL 4.3: multitexture is always available */
#ifndef USE_GLES
	glActiveTexture_fp = (glActiveTexture_f) SDL_GL_GetProcAddress("glActiveTexture");
	if (!glActiveTexture_fp)
		GL_ContextError ("glActiveTexture not found in GL library");
#endif
	/* Seeds the binding shadow and puts the active unit where gl_texbind.c
	 * promises to keep it.  On Emscripten glActiveTexture_fp is a direct
	 * call (gl_func.h), so R_TexBind_Init needs no separate branch here. */
	R_TexBind_Init();

	/* NPOT textures: always available on GL 4.3 */
	Con_Diagf (GL, "Non-power-of-two textures: supported\n");

	/* Block-compressed texture families, for the DDS/KTX replacement loader
	 * (uhexen2-0vgo.5).  S3TC is queried by name because it is an extension
	 * on every driver -- it was never promoted to core GL, patents having
	 * outlived the format's relevance.  RGTC and BPTC are core on the
	 * desktop tier this engine targets but do not exist on ES, so they are
	 * compiled out rather than probed there. */
	gl_have_s3tc = SDL_GL_ExtensionSupported("GL_EXT_texture_compression_s3tc") ||
		       SDL_GL_ExtensionSupported("GL_S3_s3tc");
#ifndef USE_GLES
	gl_have_rgtc = true;	/* core since GL 3.0 */
	gl_have_bptc = true;	/* core since GL 4.2 */
#else
	gl_have_rgtc = false;
	gl_have_bptc = false;
#endif
	/* RGTC and BPTC are both core on desktop; ES has only optional S3TC. */
	Con_Diagf (GL, "Texture compression: %s%s\n",
		   gl_have_s3tc ? "S3TC" : (gl_have_rgtc ? "" : "none"),
		   gl_have_rgtc ? (gl_have_s3tc ? ", RGTC, BPTC" : "RGTC, BPTC") : "");

	/* stencil buffer */
	have_stencil = !!vid_attribs.stencil;

#ifndef USE_GLES
	/* load shader and VBO function pointers (Emscripten uses direct calls) */
	GL_LoadFunctionPointers();

	/* GL 4.3 debug output — logs errors to console/qconsole.log before GPU hang */
	glDebugMessageCallback_fp = (glDebugMessageCallback_f)
		SDL_GL_GetProcAddress("glDebugMessageCallback");
	if (glDebugMessageCallback_fp)
	{
		glEnable_fp(GL_DEBUG_OUTPUT);
		glEnable_fp(GL_DEBUG_OUTPUT_SYNCHRONOUS);  /* callback fires before bad call returns */
		glDebugMessageCallback_fp(GL_DebugCallback, NULL);
		Con_Diagf (GL, "OpenGL debug output: enabled\n");
	}
#else
	/* No KHR_debug at ES 3.0, so errors are polled instead — see
	 * GL_PollErrors.  Fresh report budget per GL_Init, i.e. per startup and
	 * per vid_restart.  uhexen2-ekuj. */
	gl_errors_reported = 0;
	Con_Diagf (GL, "OpenGL error polling: enabled (no KHR_debug on OpenGL ES)\n");
#endif

	/* After GL_LoadFunctionPointers: the desktop half of this reads the
	 * entry points it just resolved. */
	GL_InitRendererCaps();

	/* Anisotropy is core on the desktop tier and an extension on ES, where
	 * querying the max without the extension enabled is a GL_INVALID_ENUM
	 * rather than a zero. */
	gl_max_anisotropy = 1;
	if (gl_renderer_caps.anisotropy)
	{
		glGetFloatv_fp(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &gl_max_anisotropy);
		Con_Diagf (GL, "Maximum anisotropy: %gx\n", (double) gl_max_anisotropy);
	}
	else
		Con_Diagf (GL, "Anisotropic filtering: unavailable\n");

	/* Force the draw state to a known value and seed the pipeline shadow
	 * from it.  Everything below sets state through gl_pipeline.c, which
	 * drops calls that would not change anything -- so it has to start from
	 * a state it actually knows.  Once per context, i.e. here and again
	 * after every vid_restart.  uhexen2-p4ln.1.
	 * After GL_InitRendererCaps, which only queries -- so it cannot have
	 * moved any state out from under the shadow being seeded here. */
	R_PipelineResetState ();

	/* Before GL_Shaders_Init: linking a program is what looks its blocks up
	 * and reports whether the driver agrees with the C mirror's size, and
	 * that check wants the buffers to already exist.  uhexen2-p4ln. */
	R_Uniforms_Init();
	{
		double start = Sys_DoubleTime (), menu, post;
		GL_Shaders_Init();
		menu = Sys_DoubleTime ();
		GL_VBO_Init();
		GL_PostProcess_Init();
		gl_renderer_caps.postprocess = GL_PostProcess_Available();
		post = Sys_DoubleTime ();
		GL_RunFramebufferSelfTest();
		if (!vid_initialized)
			Con_Profilef ("OpenGL timings:\n"
				      "  Menu shaders                 %8.1f ms\n"
				      "  Buffers and post-processing  %8.1f ms\n"
				      "  Framebuffer test             %8.1f ms\n",
				      (menu - start) * 1000, (post - menu) * 1000, (Sys_DoubleTime () - post) * 1000);
	}

	/* Init does a lot of texture and shader work; drain before the first
	 * frame so anything it raised is attributed here rather than to the
	 * frame that happens to poll next. */
	GL_PollErrors ("GL_Init");

	/* Streaming buffer ring (gl_buffer.c) — uhexen2-8pc2.
	 * Probe extension availability by entry-point load, query offset
	 * alignments, then allocate FRAMES_IN_FLIGHT host buffers. */
#ifndef USE_GLES
	gl_buffer_storage_able = (glBufferStorage_fp != NULL) &&
				 (glMapBufferRange_fp != NULL) &&
				 (glUnmapBuffer_fp != NULL);
	gl_sync_able = (glFenceSync_fp != NULL) &&
		       (glClientWaitSync_fp != NULL) &&
		       (glDeleteSync_fp != NULL);
	gl_multi_bind_able = (glBindBuffersRange_fp != NULL);

	glGetIntegerv_fp (GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT,
			  &gl_ssbo_align);
	glGetIntegerv_fp (GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT,
			  &gl_ubo_align);
	if (gl_ssbo_align < 1) gl_ssbo_align = 256;
	if (gl_ubo_align < 1)  gl_ubo_align  = 256;

	GL_CreateFrameResources ();

	Con_Diagf (GL, "Streaming buffers: %s, %s, %s\n",
		   gl_buffer_storage_able ? "persistent mapping" : "BufferSubData fallback",
		   gl_sync_able ? "fence sync" : "no sync",
		   gl_multi_bind_able ? "multi-bind" : "per-slot bind");
#endif

	/* Reversed-Z depth (Ironwail-parity). Detect by entry-point load:
	 * if the driver exposes glClipControl, switch the clip space to
	 * [0,1] and flip depth defaults so far=0, near=1, depth-test=GEQUAL.
	 * Per-call-site flips for sky / mirror / viewmodel are gated on
	 * gl_clipcontrol_able elsewhere. */
#ifndef USE_GLES
	gl_clipcontrol_able = (glClipControl_fp != NULL) && (gl_reversed_z.value != 0.0f);
	if (gl_clipcontrol_able)
	{
		glClipControl_fp (GL_LOWER_LEFT, GL_ZERO_TO_ONE);
		R_SetDepthFunc (GL_GEQUAL);
		R_SetClearDepth (0.0);
	}
	Con_Diagf (GL, "Depth buffer: %s\n", gl_clipcontrol_able ? "reversed Z (ARB_clip_control)" : "forward Z");
#endif

//	glClearColor_fp(1,0,0,0);
	R_SetCullFace (GL_FRONT);

	/* Leave unit 0 unbound. Sampling state belongs to each texture at
	 * creation; WebGL has no default texture to configure here. #882 */
	R_BindTextureForEdit (GL_TEXTURE_2D, 0);

	R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

/*
=================
GL_BeginRendering
=================
*/
void GL_BeginRendering (int *x, int *y, int *width, int *height)
{
	if (vid.resized)
		VID_AdoptResize ();

	*x = *y = 0;
	*width = video.drawable.width;
	*height = video.drawable.height;

//	glViewport_fp (*x, *y, *width, *height);

#ifdef USE_SDL_GPU
	/* The frame's command buffer and scene target (#340 P1c); there is no
	 * GL ring or fence to cycle. */
	if (R_GPU())
	{
		RG_BeginFrame (*width, *height);
		return;
	}
#endif
#ifndef USE_GLES
	/* Wait on the slot we're about to reuse (and drain its garbage),
	 * then advance the ring writes to that slot.  uhexen2-8pc2. */
	GL_AcquireFrameResources ();
#endif
}


void GL_EndRendering (void)
{
#ifndef USE_GLES
	/* Insert a GPU fence on the current slot so the next Acquire can
	 * tell when its work has retired, advance ring index.  Must precede
	 * SwapWindow so the fence covers all of this frame's GPU work. */
	GL_ReleaseFrameResources ();
#endif

	/* Before the swap, so anything this frame queued is attributed to this
	 * frame rather than the next one.  No-op off the ES tier, where the
	 * debug callback reports errors as they happen.  uhexen2-ekuj. */
	GL_PollErrors ("end of frame");

#ifdef USE_SDL_GPU
	/* Ended whether or not it is shown: SCR_UpdateScreen records a frame
	 * even while scr_skipupdate holds (a minimised window), and a frame
	 * never ended would keep growing (#340 P1c). */
	if (R_GPU())
		RG_EndFrame (!scr_skipupdate);
	else
#endif
	if (!scr_skipupdate)
	{
		SDL_GL_SwapWindow(window);
	}

	switch (hw_window_mouse (_enable_mouse.integer, enable_mouse, -1))
	{
	case 1: IN_ReactivateMouse (); break;
	case -1: IN_DeactivateMouse (); break;
	}
	enable_mouse = _enable_mouse.integer;
}


const int ColorIndex[16] = {
	0, 31, 47, 63, 79, 95, 111, 127, 143, 159, 175, 191, 199, 207, 223, 231
};

const unsigned int ColorPercent[16] = {
	25, 51, 76, 102, 114, 127, 140, 153, 165, 178, 191, 204, 216, 229, 237, 247
};

#define	INVERSE_PALNAME	"gfx/invpal.lmp"
static int ConvertTrueColorToPal (const unsigned char *true_color, const unsigned char *palette)
{
	int	i;
	long	min_dist;
	int	min_index;
	long	r, g, b;

	min_dist = 256 * 256 + 256 * 256 + 256 * 256;
	min_index = -1;
	r = (long) true_color[0];
	g = (long) true_color[1];
	b = (long) true_color[2];

	for (i = 0; i < 256; i++)
	{
		long palr, palg, palb, dist;
		long dr, dg, db;

		palr = palette[3*i];
		palg = palette[3*i+1];
		palb = palette[3*i+2];
		dr = palr - r;
		dg = palg - g;
		db = palb - b;
		dist = dr * dr + dg * dg + db * db;
		if (dist < min_dist)
		{
			min_dist = dist;
			min_index = i;
		}
	}
	return min_index;
}

static void VID_CreateInversePalette (const unsigned char *palette)
{
	long	r, g, b;
	long	idx = 0;
	unsigned char	true_color[3];

	Con_Tracef ("Creating inverse palette\n");

	for (r = 0; r < (1 << INVERSE_PAL_R_BITS); r++)
	{
		for (g = 0; g < (1 << INVERSE_PAL_G_BITS); g++)
		{
			for (b = 0; b < (1 << INVERSE_PAL_B_BITS); b++)
			{
				true_color[0] = (unsigned char)(r << (8 - INVERSE_PAL_R_BITS));
				true_color[1] = (unsigned char)(g << (8 - INVERSE_PAL_G_BITS));
				true_color[2] = (unsigned char)(b << (8 - INVERSE_PAL_B_BITS));
				inverse_pal[idx] = ConvertTrueColorToPal(true_color, palette);
				idx++;
			}
		}
	}

	FS_CreatePath(FS_MakePath(FS_USERDIR, NULL, INVERSE_PALNAME));
	FS_WriteFile (INVERSE_PALNAME, inverse_pal, INVERSE_PAL_SIZE);
}

static void VID_InitPalette (const unsigned char *palette)
{
	const unsigned char	*pal;
	unsigned short	r, g, b;
	unsigned short	i, p, c;
	unsigned int	v, *table;
	int		mark;

#if ENDIAN_RUNTIME_DETECT
	switch (host_byteorder)
	{
	case BIG_ENDIAN:	/* R G B A */
		MASK_r	=	0xff000000;
		MASK_g	=	0x00ff0000;
		MASK_b	=	0x0000ff00;
		MASK_a	=	0x000000ff;
		SHIFT_r	=	24;
		SHIFT_g	=	16;
		SHIFT_b	=	8;
		SHIFT_a	=	0;
		break;
	case LITTLE_ENDIAN:	/* A B G R */
		MASK_r	=	0x000000ff;
		MASK_g	=	0x0000ff00;
		MASK_b	=	0x00ff0000;
		MASK_a	=	0xff000000;
		SHIFT_r	=	0;
		SHIFT_g	=	8;
		SHIFT_b	=	16;
		SHIFT_a	=	24;
		break;
	default:
		break;
	}
	MASK_rgb	=	(MASK_r|MASK_g|MASK_b);
#endif	/* ENDIAN_RUNTIME_DETECT */

//
// 8 8 8 encoding
//
	pal = palette;
	table = d_8to24table;
	for (i = 0; i < 256; i++)
	{
		r = pal[0];
		g = pal[1];
		b = pal[2];
		pal += 3;

		v = (255 << SHIFT_a) + (r << SHIFT_r) + (g << SHIFT_g) + (b << SHIFT_b);
		*table++ = v;
	}

	d_8to24table[255] &= MASK_rgb;	// 255 is transparent

	pal = palette;
	table = d_8to24TranslucentTable;

	for (i = 0; i < 16; i++)
	{
		c = ColorIndex[i] * 3;

		r = pal[c];
		g = pal[c + 1];
		b = pal[c + 2];

		for (p = 0; p < 16; p++)
		{
			v = (ColorPercent[15 - p] << SHIFT_a) + (r << SHIFT_r) + (g << SHIFT_g) + (b << SHIFT_b);
			*table++ = v;

			RTint[i*16 + p] = ((float)r) / ((float)ColorPercent[15-p]);
			GTint[i*16 + p] = ((float)g) / ((float)ColorPercent[15-p]);
			BTint[i*16 + p] = ((float)b) / ((float)ColorPercent[15-p]);
		}
	}

	// Initialize the palettized textures data
	mark = Hunk_LowMark ();
	inverse_pal = (unsigned char *) FS_LoadHunkFile (INVERSE_PALNAME, NULL);
	if (inverse_pal != NULL && fs_filesize != INVERSE_PAL_SIZE)
	{
		Hunk_FreeToLowMark (mark);
		inverse_pal = NULL;
	}
	if (inverse_pal == NULL)
	{
		inverse_pal = (unsigned char *) Hunk_AllocName (INVERSE_PAL_SIZE + 1, INVERSE_PALNAME);
		VID_CreateInversePalette (palette);
	}
}

void VID_SetPalette (const unsigned char *palette)
{
// nothing to do
}


/*
===================================================================

MAIN WINDOW

===================================================================
*/

/*
================
ClearAllStates
================
*/
static void ClearAllStates (void)
{
	Key_ClearStates ();
	IN_ClearStates ();
}

/*
=================
VID_ChangeVideoMode
intended only as a callback for VID_Restart_f
=================
*/
static void VID_ChangeVideoMode (int newmode)
{
	int temp = scr_disabled_for_loading;
	vid_resources_t resources = {window != NULL, modestate == MS_WINDOWED, glcontext != NULL,
				     0, 1, 0, cl.worldmodel != NULL};
	vid_stage_t step = VID_RESTART;
#ifdef GL_DLSYM
	resources.dynamic = 1;
#endif
	while ((step = hw_window_stage (VID_RESTART, step, &resources)) != VID_DONE)
	{
		switch (step)
		{
		case VID_SUSPEND:
			scr_disabled_for_loading = true;
			VID_ShutdownGamma ();
			CDAudio_Pause ();
			BGM_Pause ();
			S_ClearBuffer ();
			break;
		case VID_FREE_GL:
			GL_PostProcess_Shutdown ();
			R_FreeWorldVBO ();
			R_FreeSkyStencilVBO ();
			R_FreeWorldCull ();
			R_HiZ_Shutdown ();
			GL_ImmInvalidateState ();
			GL_VBO_Shutdown ();
			R_GPU_Particles_Shutdown ();
			/* Before the shader manager: GL reuses program names. */
			R_LightCluster_Shutdown ();
			R_SSAO_Shutdown ();
			R_WaterReflect_Shutdown ();
			R_Shadow_Shutdown ();
			GL_Shaders_Shutdown();
			R_Uniforms_Shutdown ();
			R_TexBind_Shutdown ();
#ifndef USE_GLES
			GL_DeleteFrameResources ();
#endif
			/* The skybox cache holds pointers into TexMgr's pool.
			 * Invalidate both while the old names still exist (#205). */
			Sky_ContextLost();
			TexMgr_ContextLost();
			GL_AliasGPUMeshes_ContextLost();
			R_ProfileContextLost();
			D_ClearOpenGLTextures (0);
			memset (lightmap_textures, 0, sizeof(lightmap_textures));
			GL_ResetFunctions ();
			draw_reinit = true;
			IN_DeactivateMouse ();
			IN_ShowMouse ();
			break;
		case VID_DROP_CONTEXT:
			SDL_GL_DestroyContext(glcontext);
			glcontext = NULL;
			break;
		case VID_DROP_WINDOW:
			SDL_DestroyWindow (window);
			window = NULL;
			break;
		case VID_STOP_VIDEO:
			SDL_QuitSubSystem (SDL_INIT_VIDEO);
			break;
		case VID_INIT_VIDEO:
			Con_ResetReport (CON_REPORT_GL);
			if (!SDL_InitSubSystem (SDL_INIT_VIDEO))
				Sys_Error ("Couldn't init video: %s", SDL_GetError ());
			break;
#ifdef GL_DLSYM
		case VID_OPEN_GL:
			if (!GL_OpenLibrary (gl_library))
				Sys_Error ("Unable to load GL library %s", gl_library ? gl_library : SDL_GetError ());
			break;
#endif
		case VID_CREATE:
			VID_SetMode (newmode);
			break;
		case VID_RESTORE_RENDERER:
			/* Draw_PicFromWad overwrote the original picture data. */
			W_LoadWadFile ("gfx.wad");
			GL_Init ();
			VID_InitGamma ();
			TexMgr_Init();
			Draw_Init();
			SCR_Init ();
			R_InitParticleTexture ();
			R_InitExtraTextures ();
			Sbar_Init ();
			Draw_CheckStaticSet ("VID_ChangeVideoMode");
			vid.recalc_refdef = 1;
			IN_ReInit ();
			ClearAllStates ();
			CDAudio_Resume ();
			BGM_Resume ();
			Mod_ReloadTextures();
			/* The scrolling sky is restored by Mod_ReloadTextures;
			 * a skybox which overrides it must be re-read from disk. */
			Sky_ContextRestored();
			GL_BuildLightmaps ();
			resources.world = cl.worldmodel != NULL;
			break;
		case VID_RESTORE_WORLD:
			R_BuildWorldVBO ();
			R_BuildSkyStencilVBO ();
#ifndef USE_GLES
			R_BuildWorldCull ();
#endif
			break;
		case VID_RESUME:
			/* These overrides must not land inside the static set. */
			Draw_ApplyExternalFonts ();
			R_TextEff_Apply ();
			draw_reinit = false;
			scr_disabled_for_loading = temp;
			VID_ShiftPalette (NULL);
			break;
		default: break;
		}
	}
}

static void VID_Restart_f (void)
{
	vid_size_t size = {vid_width.integer, vid_height.integer};
	vid_restart_plan_t plan = hw_window_restart (&video, vid_locked, vid_mode.integer, size,
						   window != NULL, VID_GPUActive (), VID_Fullscreen ());
	if (plan.action == VID_LOCKED)
	{
		Con_Printf ("Video settings are locked; \"vid_unlock\" to apply them\n");
		return;
	}
	if (plan.action == VID_INVALID)
		Con_Printf ("%d x %d is not a valid mode\n", size.width, size.height);
	if (plan.set_mode)
		Cvar_SetValueQuick (&vid_mode, plan.mode);
	if (plan.action != VID_INVALID)
		Con_Printf ("Re-initializing video:\n");
	switch (plan.action)
	{
	case VID_RECREATE:
		VID_ChangeVideoMode (plan.mode);
		break;
	case VID_LEAVE_FIRST:
		SDL_SetWindowFullscreen (window, false);
		SDL_SyncWindow (window);
		/* fall through */
	case VID_IN_PLACE:
		VID_ReportRequest (plan.mode);
		SDL_SetWindowSize (window, size.width, size.height);
		SDL_SyncWindow (window);
		VID_ApplyFullscreen (plan.mode);
		VID_AdoptWindowSize (plan.mode);
		vid.recalc_refdef = 1;
		break;
	default: break;
	}
	VID_SyncCvars ();
}

static void VID_Test_f (void)
{
	vid_snapshot_t old;
	switch (hw_window_test (&video, vid_locked, vid_changed, vid_config_fscr.integer, &old))
	{
	case VID_LOCKED:
		Con_Printf ("Video settings are locked; \"vid_unlock\" to apply them\n");
		return;
	case VID_NO_CHANGE:
		Con_Printf ("no pending video mode change to test\n");
		return;
	default: break;
	}
	VID_Restart_f ();
	if (!hw_window_confirm (&video, vid_config_fscr.integer, &old) ||
	    SCR_ModalMessage ("Keep this video mode?\n(y/n -- reverting in 5 seconds)\n", 5.0f))
		return;
	Con_Printf ("Reverting to %d x %d\n", old.size.width, old.size.height);
	Cvar_SetValueQuick (&vid_config_fscr, old.fs);
	Cvar_SetValueQuick (&vid_mode, old.mode);
	Cvar_SetValueQuick (&vid_width, old.size.width);
	Cvar_SetValueQuick (&vid_height, old.size.height);
	VID_Restart_f ();
}

static void VID_PrepareModes (void)
{
	int count = 0, browser = 0;
	SDL_DisplayID *displays = SDL_GetDisplays (&count);
#ifdef __EMSCRIPTEN__
	browser = 1;
#endif
	video.count = 0;
	for (int i = 0; displays && i < count; ++i)
	{
		int n = 0;
		display_modes = SDL_GetFullscreenDisplayModes (displays[i], &n);
		if (display_modes)
		{
			hw_window_collect (&video, n, VID_ReadDisplay);
			SDL_free (display_modes);
		}
	}
	SDL_free (displays);
	hw_window_prepare (&video, browser, SDL_GetCurrentVideoDriver (), COM_CheckParm ("-force"));
	if (!video.enumerated)
	{
		Con_Diagf (GL, "Fullscreen modes: none reported\n");
		if (video.offscreen)
			Con_Diagf (GL, "Maximum offscreen size: %dx%d\n", video.maximum.width, video.maximum.height);
	}
	else if (video.modes[video.fallback].width != 640 || video.modes[video.fallback].height != 480)
		Con_Diagf (GL, "640x480 not listed. Default video mode: %dx%d\n", video.maximum.width, video.maximum.height);
	VID_WriteSizeCvars (video.modes[video.fallback]);
}

static void VID_Configure (const vid_options_t *options)
{
	vid_size_t configured = {vid_config_glx.integer, vid_config_gly.integer};
	vid_initial_t initial;
	int width;
	if (options->fs >= 0)
		Cvar_SetValueQuick (&vid_config_fscr, options->fs);
	switch (hw_window_desktop (&video, vid_config_fscr.integer, configured))
	{
	case -1:
		Sys_Error ("No fullscreen modes available at this color depth");
	case 1:
	{
		const SDL_DisplayMode *dm = SDL_GetDesktopDisplayMode (SDL_GetPrimaryDisplay ());
		if (dm)
		{
			configured = (vid_size_t){dm->w, dm->h};
			VID_WriteSizeCvars (configured);
		}
		break;
	}
	}
	initial = hw_window_initial (&video, options, configured,
				     options->width ? atoi (com_argv[options->width]) : 0,
				     options->height ? atoi (com_argv[options->height]) : 0,
				     vid_config_consize.integer, vid_mode.integer);
	width = video.modes[initial.mode].width;
	if (initial.unavailable)
		Con_SafePrintf ("WARNING: Requested video mode %dx%d is unavailable. Using %dx%d.\n",
				initial.requested.width, initial.requested.height, width, video.modes[initial.mode].height);
	else
		Cvar_SetValueQuick (&vid_mode, initial.mode);
	VID_StoreConWidth (initial.track_width);
	if (options->conwidth)
	{
		vid_consize_recalc = true;
		Cvar_SetValueQuick (&vid_config_consize, atoi (com_argv[options->conwidth]));
		if (vid_config_consize.integer > 0)
			Cvar_SetValueQuick (&scr_conscale, 0);
		vid_consize_recalc = false;
	}
	VID_StoreConWidth (hw_window_width (&video, width, vid_config_consize.integer, scr_conscale.value));
	if (options->samples)
		Cvar_SetValueQuick (&vid_config_fsaa, atoi (com_argv[options->samples]));
}

static void VID_ListModes_f (void)
{
	int	i;
	const vid_size_t *standard = hw_window_standard (&video);

	Con_Printf ("Maximum allowed mode: %d x %d\n", video.maximum.width, video.maximum.height);
	Con_Printf ("Windowed modes enabled:\n");
	for (i = 0; i < video.num_standard; i++)
		Con_Printf ("%2d:  %d x %d\n", i, standard[i].width, standard[i].height);
	Con_Printf ("Fullscreen modes enumerated:");
	if (video.enumerated)
	{
		Con_Printf ("\n");
		for (i = 0; i < video.count; i++)
			Con_Printf ("%2d:  %d x %d\n", i, video.modes[i].width, video.modes[i].height);
	}
	else
	{
		Con_Printf (" None\n");
	}
}

static void VID_NumModes_f (void)
{
	Con_Printf ("%d video modes in current list\n", video.count);
}

/*
=================
VID_DescribeCurrentMode_f

Ironwail's vid_describecurrentmode.  vid_listmodes already answers "what modes
are there", and vid_nummodes "how many" -- but nothing answered "what am I in
right now" after the fact: VID_SetMode prints the mode once, as it sets it, and
by the time a tester is being asked what they are running, that line is a
thousand lines up the scrollback if it is still there at all.

Prints more than the mode entry because on a modern display the mode entry is
no longer the whole answer: the drawable can differ from the requested size
under HiDPI scaling, and the console is scaled separately again, so all three
are reported.  The refresh rate is read from SDL rather than from the mode
list, which does not carry one.
=================
*/
static void VID_DescribeCurrentMode_f (void)
{
	const SDL_DisplayMode	*dm;
	const char		*screenmode;
	int			depth = 0;

	if (!vid_initialized || video.current < 0)
	{
		Con_Printf ("Video mode not set yet\n");
		return;
	}

	switch (vid_config_fscr.integer)
	{
	case 0:  screenmode = "windowed";	break;
	case 1:  screenmode = "borderless";	break;
	default: screenmode = "fullscreen";	break;
	}

	SDL_GL_GetAttribute (SDL_GL_BUFFER_SIZE, &depth);

	Con_Printf ("mode %d: %d x %d x %d %s\n", video.current,
		    video.modes[video.current].width, video.modes[video.current].height,
		    depth, screenmode);
	Con_Printf ("drawable  : %d x %d\n", video.drawable.width, video.drawable.height);
	Con_Printf ("console   : %d x %d\n", vid.conwidth, vid.conheight);

	dm = SDL_GetCurrentDisplayMode (SDL_GetDisplayForWindow (window));
	if (dm && dm->refresh_rate > 0.0f)
		Con_Printf ("refresh   : %.4g Hz\n", dm->refresh_rate);
	else
		Con_Printf ("refresh   : unknown\n");
}

static SDL_Cursor *vid_cursors[MCURSOR_COUNT];
static mousecursor_t vid_cursor_current;

void VID_InitMouseCursors (void)
{
	vid_cursors[MCURSOR_DEFAULT] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT);
	vid_cursors[MCURSOR_IBEAM] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_TEXT);
	vid_cursors[MCURSOR_HAND] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_POINTER);
	vid_cursor_current = MCURSOR_DEFAULT;
	SDL_SetCursor(vid_cursors[MCURSOR_DEFAULT]);
}

void VID_SetMouseCursor (mousecursor_t cursor)
{
	if (cursor < 0 || cursor >= MCURSOR_COUNT)
		return;
	if (cursor == vid_cursor_current)
		return;
	vid_cursor_current = cursor;
	SDL_SetCursor(vid_cursors[cursor]);
}

/* Yield at VID_CONFIGURE for the engine's early config read. SDL must
 * already be running there, but there is no window until the second call. */
static void VID_Startup (vid_stage_t step, const vid_options_t *options)
{
	vid_resources_t resources = {0};
	resources.gpu = backend.gpu_requested;
	if (step == VID_START)
	{
		resources.video = SDL_WasInit (SDL_INIT_VIDEO) != 0;
#ifdef GL_DLSYM
		resources.dynamic = 1;
		gl_library = options->library ? com_argv[options->library] : NULL;
		backend.named_library = gl_library != NULL;
#else
		(void) options;
#endif
	}
	for (;;)
	{
		step = hw_window_stage (VID_START, step, &resources);
		switch (step)
		{
		case VID_INIT_VIDEO:
			if (!SDL_InitSubSystem (SDL_INIT_VIDEO))
				Sys_Error ("Couldn't init video: %s", SDL_GetError ());
			break;
#ifdef GL_DLSYM
		case VID_OPEN_GL:
			if (!GL_OpenLibrary (gl_library))
			{
				if (backend.named_library)
					Sys_Error ("Unable to load GL library %s", gl_library);
				Con_SafePrintf ("SDL could not load the GL library ahead of the window (%s); "
						"it tries again when the window is created\n", SDL_GetError ());
			}
			break;
#endif
		case VID_CREATE:
			VID_SetMode (vid_mode.integer);
			break;
		case VID_INITIALIZE_RENDERER:
			ClearAllStates ();
			GL_SetupLightmapFmt ();
			GL_Init ();
			VID_InitGamma ();
			VID_InitMouseCursors ();
			break;
		default: return;
		}
	}
}

/*
===================
VID_Init
===================
*/
void	VID_Init (const unsigned char *palette)
{
#ifndef __MORPHOS__
	static char nvidia_env_vsync[32] = "__GL_SYNC_TO_VBLANK=1";
#endif
	int i, temp;
	vid_options_t options = hw_window_options (com_argc);
	const char	*read_vars[] = {
				"vid_config_fscr",
				"vid_config_fsaa",
				"vid_config_glx",
				"vid_config_gly",
				"vid_config_consize",
				/* Both new spellings of the same thing.  They
				 * have to be read this early for the same
				 * reason vid_config_consize does: VID_Init
				 * builds the console canvas below, before the
				 * config proper is ever exec'd.  uhexen2-a5nn.33 */
				"scr_conwidth",
				"scr_conscale",
				"gl_lightmapfmt",
				"gl_reversed_z",
				"vid_vsync",
				/* The archived spelling of the mode, plus
				 * vid_refreshrate.  Both spellings have to be
				 * read this early or a config carrying only the
				 * new names would be seen after the mode had
				 * already been set.  uhexen2-a5nn.26 */
				"vid_width",
				"vid_height",
				"vid_fullscreen",
				"vid_desktopfullscreen",
				"vid_refreshrate",
				"vid_fsaa" };
#define num_readvars	( sizeof(read_vars)/sizeof(read_vars[0]) )

	Cvar_RegisterVariable (&vid_config_fsaa);
	Cvar_RegisterVariable (&vid_config_fscr);
	Cvar_RegisterVariable (&vid_window_x);
	Cvar_RegisterVariable (&vid_window_y);
	Cvar_RegisterVariable (&vid_vsync);
	Cvar_RegisterVariable (&r_renderer);
	Cvar_RegisterVariable (&vid_borderless);
	Cvar_RegisterVariable (&vid_saveresize);
	Cvar_RegisterVariable (&vid_pixelaspect);
	Cvar_RegisterVariable (&vid_config_swy);
	Cvar_RegisterVariable (&vid_config_swx);
	Cvar_RegisterVariable (&vid_config_gly);
	Cvar_RegisterVariable (&vid_config_glx);
	Cvar_RegisterVariable (&vid_config_consize);
	Cvar_RegisterVariable (&scr_conscale);
	/* Callbacks before the alias: Cvar_RegisterAlias captures the target's
	 * callback to chain it, so one installed afterwards would be replaced
	 * outright and silently stop firing. */
	Cvar_SetCallback (&vid_config_consize, VID_ConSize_f);
	Cvar_SetCallback (&scr_conscale, VID_ConSize_f);
	Cvar_RegisterVariable (&scr_pixelaspect);
	Cvar_SetCallback (&scr_pixelaspect, VID_PixelAspect_f);
	Cvar_RegisterAlias (&alias_scr_conwidth, &vid_config_consize);
	Cvar_RegisterVariable (&vid_mode);
	Cvar_RegisterVariable (&_enable_mouse);
	Cvar_RegisterVariable (&gl_lightmapfmt);
	Cvar_RegisterVariable (&gl_reversed_z);
	Cvar_RegisterVariable (&vid_width);
	Cvar_RegisterVariable (&vid_height);
	Cvar_RegisterVariable (&vid_fullscreen);
	Cvar_RegisterVariable (&vid_desktopfullscreen);
	Cvar_RegisterVariable (&vid_refreshrate);
	Cvar_RegisterVariable (&vid_fsaa);
	Cvar_RegisterVariable (&vid_fsaamode);
	Cvar_SetCallback (&vid_fsaamode, VID_FSAAMode_f);

	/* Set after every registration above, so that wiring the mirrors cannot
	 * fire a callback against a twin that is not registered yet --
	 * Cvar_SetQuick drops writes to an unregistered cvar on the floor. */
	Cvar_SetCallback (&vid_width, VID_MirrorSize_f);
	Cvar_SetCallback (&vid_height, VID_MirrorSize_f);
	Cvar_SetCallback (&vid_config_glx, VID_MirrorSize_f);
	Cvar_SetCallback (&vid_config_gly, VID_MirrorSize_f);
	Cvar_SetCallback (&vid_fullscreen, VID_MirrorFullscreen_f);
	Cvar_SetCallback (&vid_desktopfullscreen, VID_MirrorFullscreen_f);
	Cvar_SetCallback (&vid_config_fscr, VID_MirrorFullscreen_f);
	Cvar_SetCallback (&vid_fsaa, VID_MirrorFSAA_f);
	Cvar_SetCallback (&vid_config_fsaa, VID_MirrorFSAA_f);
	Cvar_SetCallback (&vid_refreshrate, VID_Changed_f);
	Cvar_SetCallback (&vid_mode, VID_ModeCvar_f);

	Cmd_AddCommand ("vid_listmodes", VID_ListModes_f);
	/* Ironwail's name for the same listing. */
	Cmd_AddCommand ("vid_describemodes", VID_ListModes_f);
	Cmd_AddCommand ("vid_nummodes", VID_NumModes_f);
	Cmd_AddCommand ("vid_describecurrentmode", VID_DescribeCurrentMode_f);
	Cmd_AddCommand ("vid_restart", VID_Restart_f);
	Cmd_AddCommand ("vid_test", VID_Test_f);
	Cmd_AddCommand ("vid_unlock", VID_Unlock_f);
	Cmd_AddCommand ("renderer_status", GL_RendererStatus_f);
	Cmd_AddCommand ("gl_info", GL_Info_f);
	Cmd_AddCommand ("renderer_safe", GL_RendererSafe_f);
#ifdef USE_SDL_GPU
	RG_Init ();
	backend.gpu_available = 1;
	backend.gpu_requested = RG_Requested ();
#ifdef RG_ONLY
	backend.gpu_only = 1;
#endif
#endif
#ifdef USE_GLES
	backend.gles = 1;
#endif

	VID_InitPalette (palette);

	vid.numpages = 2;

	// SDL3 always supports multisampling
	sdl_has_multisample = true;

#ifndef __MORPHOS__
	// enable vsync for nvidia geforce or newer - S.A
	if (options.sync)
	{
		putenv(nvidia_env_vsync);
		Con_Diagf (GL, "NVIDIA OpenGL vertical sync: requested\n");
	}
#endif

	VID_Startup (VID_START, &options);
	VID_PrepareModes ();
	Cvar_SetValueQuick (&vid_mode, video.fallback);

	// perform an early read of config.cfg
	CFG_ReadCvars (read_vars, num_readvars);

	VID_Configure (&options);

	vid.maxwarpwidth = WARP_WIDTH;
	vid.maxwarpheight = WARP_HEIGHT;
	vid.colormap = host_colormap;

	/* Hexen II is NOT Quake here, and 224 is Quake's answer, not Raven's.
	 *
	 * gfx/colormap.lmp is VID_GRADES(64) rows of 256 plus one trailing byte,
	 * and that byte is the count of fullbright colours at the top of the
	 * palette.  It is 1 in both the 1997 demo and retail data1: ONE fullbright
	 * colour, index 255.  That is measurable rather than folklore -- push every
	 * palette index through all 64 lighting rows of that file and only 0 and
	 * 255 come back unchanged.  224..254 are ordinary browns and golds in
	 * Raven's palette and they do get lit, which is why hardcoding Quake's 224
	 * lights up a third of the palette on every alias skin and BSP miptex and
	 * makes the whole world brighter and flatter (uhexen2-6rqa: measured
	 * mean|d| 7.9 across 38% of pixels on Blackmarsh).
	 *
	 * So 255 it is, and Mod_LoadFullbrightTexture() (gl_model.c) then finds
	 * nothing: its scan tests `data[i] >= vid.fullbright && data[i] < 255', and
	 * the one colour Raven nominates is also the transparency index (0 alpha in
	 * d_8to24table).  Hexen II having no usable fullbrights is the correct
	 * answer and has been the engine's behaviour all along -- see uhexen2-6rqa
	 * before "fixing" that upper bound to let 255 through.
	 *
	 * Still derived rather than hardcoded, so a mod shipping its own colormap
	 * gets what it asked for.  The read is ONE byte: it used to be a 4-byte int
	 * at this offset, three bytes past the end of the buffer, which is
	 * undefined behaviour that happened to give the right answer because the
	 * bytes past the end read as zero (uhexen2-me41).  Guarded on the length so
	 * a colormap carrying only the 64 rows falls back instead of over-reading. */
	vid.fullbright = 255;
	if (host_colormapsize > 256 * VID_GRADES)
	{
		int	fbcount = host_colormap[256 * VID_GRADES];
		if (fbcount >= 1 && fbcount <= 255)
			vid.fullbright = 256 - fbcount;
		else
			Con_DPrintf ("Bogus fullbright count %d in colormap, using %d\n",
					fbcount, vid.fullbright);
	}
	Con_Tracef ("Fullbright start index: %d\n", vid.fullbright);

	temp = scr_disabled_for_loading;
	scr_disabled_for_loading = true;
	VID_Startup (VID_CONFIGURE, &options);

	// lock the early-read cvars until Host_Init is finished
	for (i = 0; i < (int)num_readvars; i++)
		Cvar_LockVar (read_vars[i]);

	vid_initialized = true;
	/* The config read above armed vid_changed; the mode it asked for is now
	 * the mode that is running, so nothing is pending. */
	VID_SyncCvars ();
	scr_disabled_for_loading = temp;
	vid.recalc_refdef = 1;

	vid_menudrawfn = VID_MenuDraw;
	vid_menukeyfn = VID_MenuKey;

//	if (COM_CheckParm("-fullsbar"))
//		fullsbardraw = true;
}


void	VID_Shutdown (void)
{
	vid_resources_t resources = {window != NULL, modestate == MS_WINDOWED, glcontext != NULL,
				     backend.gpu_available, 0, 0, 0};
	vid_stage_t step = VID_EXIT;
	GL_PostProcess_Shutdown ();
	VID_ShutdownGamma ();
	while ((step = hw_window_stage (VID_EXIT, step, &resources)) != VID_DONE)
	{
		switch (step)
		{
		case VID_SAVE_POSITION:
		{
			int wx, wy;
			SDL_GetWindowPosition (window, &wx, &wy);
			Cvar_SetValueQuick (&vid_window_x, wx);
			Cvar_SetValueQuick (&vid_window_y, wy);
			break;
		}
		case VID_DROP_CONTEXT:
			SDL_GL_DestroyContext (glcontext);
			glcontext = NULL;
			break;
#ifdef USE_SDL_GPU
		case VID_DROP_DEVICE:
			RG_Shutdown ();
			break;
#endif
		case VID_DROP_CURSORS:
			for (int i = 0; i < MCURSOR_COUNT; i++)
			{
				if (vid_cursors[i])
					SDL_DestroyCursor (vid_cursors[i]);
				vid_cursors[i] = NULL;
			}
			break;
		case VID_DROP_WINDOW:
			SDL_DestroyWindow (window);
			window = NULL;
			break;
		case VID_STOP_VIDEO: SDL_QuitSubSystem (SDL_INIT_VIDEO); break;
		default: break;
		}
	}
}


static void VID_SwitchWindow (int dir)
{
	int fs = VID_Fullscreen ();
	vid_toggle_t action = hw_window_toggle (&video, &selection, dir, window != NULL, fs,
						vid_config_fscr.integer, vid_desktopfullscreen.integer);
	if (action == VID_TOGGLE_NONE)
		return;
#ifdef __EMSCRIPTEN__
	/* The stage, including its touch controls, belongs to the page. */
	EM_ASM({
		if (Module.hexenwailToggleFullscreen)
			Module.hexenwailToggleFullscreen();
	});
#else
	if (dir)
		VID_AdoptFullscreen (fs, hw_window_reconcile (vid_config_fscr.integer, fs));
	if (action != VID_TOGGLE_ADOPT)
	{
		vid_update_t update;
		qboolean saved = vid_internal_change;
		S_ClearBuffer ();
		if ((action == VID_TOGGLE_ENTER && !SDL_SetWindowFullscreenMode (window, NULL)) ||
		    !SDL_SetWindowFullscreen (window, action == VID_TOGGLE_ENTER))
		{
			Con_Printf ("SDL_SetWindowFullscreen failed\n");
			return;
		}
		SDL_SyncWindow (window);
		if (action == VID_TOGGLE_EXIT)
		{
			vid_size_t mode = video.modes[video.current];
			SDL_SetWindowSize (window, mode.width, mode.height);
			SDL_SyncWindow (window);
		}
		update = hw_window_adopt (&video, video.current, VID_Fullscreen (), selection.fs,
					  VID_Drawable (), (vid_size_t){0}, 0);
		VID_SetCanvas (video.drawable);
		vid_internal_change = true;
		VID_WriteSizeCvars (update.request);
		Cvar_SetValueQuick (&vid_config_fscr, selection.fs);
		vid_internal_change = saved;
		modestate = selection.fs ? MS_FULLDIB : MS_WINDOWED;
		vid.recalc_refdef = 1;
		glViewport_fp (0, 0, video.drawable.width, video.drawable.height);
		if (Key_GetDest () & key_menu)
			IN_MenuPointerFollowDest ();
	}
#endif
}

void VID_ToggleFullscreen (void)
{
	VID_SwitchWindow (0);
}


void D_ShowLoadingSize (void)
{
#if defined(DRAW_PROGRESSBARS)
	int cur_perc;
	static int prev_perc;

	if (!vid_initialized)
		return;

	cur_perc = loading_stage * 100;
	if (total_loading_size)
		cur_perc += current_loading_size * 100 / total_loading_size;
	if (cur_perc == prev_perc)
		return;
	prev_perc = cur_perc;

	glDrawBuffer_fp (GL_FRONT);

	SCR_DrawLoading();

	glFlush_fp();

	glDrawBuffer_fp (GL_BACK);
#endif	/* DRAW_PROGRESSBARS */
}


//========================================================
// Video menu stuff
//========================================================

static int	vid_cursor;
static qboolean	need_apply;
static qboolean	vid_menu_firsttime = true;

enum {
	VID_FULLSCREEN,	// make sure the fullscreen entry (0)
	VID_ASPECT,	// aspect ratio filter
	VID_RESOLUTION,	// is lower than resolution entry (1)
	VID_MULTISAMPLE,
	VID_VSYNC,
	VID_TEXFILTER,
	VID_ANISOTROPY,
	VID_BLANKLINE,	// spacer line
	VID_RESET,
	VID_APPLY,
	VID_ITEMS
};

/*
================
VID_MenuDraw
================
*/
static void VID_MenuDraw (void)
{
	ScrollTitle("gfx/menu/title7.lmp");

	if (vid_menu_firsttime)
	{	// settings for entering the menu first time
		VID_MenuInit ();
		vid_cursor = hw_window_cursor (0, 0, video.enumerated, 0);
		vid_menu_firsttime = false;
	}

	need_apply = VID_MenuNeedApply ();

	M_Print (76, 92 + 8*VID_FULLSCREEN, "Window Mode   :");
	M_PrintWhite (76+16*8, 92 + 8*VID_FULLSCREEN,
		selection.fs == 2 ? "Fullscreen" : selection.fs == 1 ? "Borderless" : "Windowed");

	M_Print (76, 92 + 8*VID_ASPECT, "Aspect Ratio  :");
	M_PrintWhite (76+16*8, 92 + 8*VID_ASPECT, VID_MenuGetAspect ());

	M_Print (76, 92 + 8*VID_RESOLUTION, "Resolution    :");
	{
		qboolean current;
		const char *name = VID_MenuGetResolution (&current);
		if (current)
			M_PrintWhite (76+16*8, 92 + 8*VID_RESOLUTION, name);
		else
			M_Print (76+16*8, 92 + 8*VID_RESOLUTION, name);
	}

	M_Print (76, 92 + 8*VID_MULTISAMPLE, "Antialiasing  :");
	if (sdl_has_multisample)
	{
		if (selection.samples == vid_config_fsaa.integer)
			M_PrintWhite (76+16*8, 92 + 8*VID_MULTISAMPLE, va("%d", selection.samples));
		else
			M_Print (76+16*8, 92 + 8*VID_MULTISAMPLE, va("%d", selection.samples));
	}
	else
		M_PrintWhite (76+16*8, 92 + 8*VID_MULTISAMPLE, "N/A");

	M_Print (76, 92 + 8*VID_VSYNC, "VSync         :");
	if (vid_vsync.integer == -1)
		M_PrintWhite (76+16*8, 92 + 8*VID_VSYNC, "Adaptive");
	else if (vid_vsync.integer)
		M_PrintWhite (76+16*8, 92 + 8*VID_VSYNC, "On");
	else
		M_PrintWhite (76+16*8, 92 + 8*VID_VSYNC, "Off");

	M_Print (76, 92 + 8*VID_TEXFILTER, "Textures      :");
	M_PrintWhite (76+16*8, 92 + 8*VID_TEXFILTER,
		(gl_filter_idx <= 2) ? "Classic" : "Smooth");

	M_Print (76, 92 + 8*VID_ANISOTROPY, "Anisotropy    :");
	if (gl_max_anisotropy >= 2)
		M_PrintWhite (76+16*8, 92 + 8*VID_ANISOTROPY, va("%dx", (int)gl_texture_anisotropy.value));
	else
		M_PrintWhite (76+16*8, 92 + 8*VID_ANISOTROPY, "N/A");

	if (need_apply)
	{
		M_Print (76, 92 + 8*VID_RESET, "RESET CHANGES");
		M_Print (76, 92 + 8*VID_APPLY, "APPLY CHANGES");
	}

	M_DrawCharacter (64, 92 + vid_cursor*8, 12+((int)(realtime*4)&1));
}

/*
================
VID_MenuKey
================
*/
static void VID_MenuKey (int key)
{
	int dir = key == K_LEFTARROW ? -1 : 1;
	switch (key)
	{
	case K_ESCAPE:
		vid_cursor = hw_window_cursor (0, 0, video.enumerated, need_apply);
		M_Menu_Options_f ();
		break;
	case K_UPARROW:
	case K_DOWNARROW:
		S_LocalSound ("raven/menu1.wav");
		vid_cursor = hw_window_cursor (vid_cursor, key == K_UPARROW ? -1 : 1,
					       video.enumerated, need_apply);
		break;
	case K_ENTER:
		if (vid_cursor == VID_RESET)
			VID_MenuReset ();
		else if (vid_cursor == VID_APPLY && need_apply)
			VID_MenuApply ();
		if (vid_cursor == VID_RESET || vid_cursor == VID_APPLY)
			vid_cursor = hw_window_cursor (0, 0, video.enumerated, need_apply);
		break;
	case K_LEFTARROW:
	case K_RIGHTARROW:
		switch (vid_cursor)
		{
		case VID_FULLSCREEN: VID_MenuAdjustWindowMode (dir); break;
		case VID_ASPECT:
			S_LocalSound ("raven/menu1.wav");
			VID_MenuAdjustAspect (dir);
			break;
		case VID_RESOLUTION:
		{
			int previous = selection.mode;
			VID_MenuAdjustResolution (dir);
			if (selection.mode != previous)
				S_LocalSound ("raven/menu1.wav");
			break;
		}
		case VID_MULTISAMPLE: VID_MenuAdjustMultisample (dir); break;
		case VID_VSYNC: VID_MenuAdjustVSync (dir); break;
		case VID_TEXFILTER: VID_MenuAdjustTexFilter (); break;
		case VID_ANISOTROPY: VID_MenuAdjustAnisotropy (dir); break;
		}
		break;
	}
}


/*
================
Video menu helper functions for combined Display menu
================
*/
void VID_MenuInit (void)
{
	VID_MenuReset ();
	selection.aspect = 0;
}

qboolean VID_MenuWindowModePending (void)
{
	/* A successful live toggle writes the mode back immediately. Any
	 * remaining difference, including a refused SDL toggle, needs Apply. */
	return hw_window_pending (&video, &selection, vid_config_fscr.integer, vid_config_fsaa.integer) & 1;
}

qboolean VID_MenuNeedApply (void)
{
	return hw_window_pending (&video, &selection, vid_config_fscr.integer, vid_config_fsaa.integer) != 0;
}

void VID_MenuApply (void)
{
	if (!vid_locked)
	{
		qboolean saved = vid_internal_change;
		vid_internal_change = true;	/* restarting now, not a pending request */
		Cvar_SetValueQuick (&vid_mode, selection.mode);
		Cvar_SetValueQuick (&vid_config_fscr, selection.fs);
		Cvar_SetValueQuick (&vid_config_fsaa, selection.samples);
		vid_internal_change = saved;
	}
	VID_Restart_f ();
}

void VID_MenuReset (void)
{
	selection.fs = vid_config_fscr.integer;
	selection.mode = video.current;
	selection.samples = vid_config_fsaa.integer;
}

const char *VID_MenuGetResolution (qboolean *is_current)
{
	static char description[33];
	vid_size_t size = video.modes[selection.mode];
	*is_current = selection.mode == video.current;
	q_snprintf (description, sizeof(description), "%d x %d%s", size.width, size.height,
		    selection.mode == video.user ? " (user mode)" : "");
	return description;
}

const char *VID_MenuGetAspect (void)
{
	return hw_window_aspect_name (selection.aspect);
}

int VID_MenuGetWindowMode (void)
{
#ifdef __EMSCRIPTEN__
	/* The page can leave fullscreen (Esc) or decline the request. */
	return EM_ASM_INT({
		return (document.fullscreenElement || document.webkitFullscreenElement) ? 1 : 0;
	});
#else
	return selection.fs;
#endif
}

int VID_MenuGetMultisample (qboolean *is_current, qboolean *available)
{
	/* Availability is the scene FBO's, not the window's: the driver has to be
	 * able to allocate a multisampled renderbuffer at >1 sample. */
	*available = sdl_has_multisample && (gl_max_samples > 1);
	*is_current = selection.samples == vid_config_fsaa.integer;
	return selection.samples;
}

int VID_MenuGetVSync (void)
{
	return vid_vsync.integer;
}

qboolean VID_MenuGetTexFilter (void)
{
	return (gl_filter_idx > 2);
}

int VID_MenuGetAnisotropy (qboolean *available)
{
	*available = (gl_max_anisotropy >= 2);
	return (int)gl_texture_anisotropy.value;
}

void VID_MenuAdjustWindowMode (int dir)
{
	VID_SwitchWindow (dir);
}

void VID_MenuAdjustAspect (int dir)
{
	hw_window_filter (&video, &selection, dir, 1);
}

void VID_MenuAdjustResolution (int dir)
{
	hw_window_filter (&video, &selection, dir, 0);
}

void VID_MenuAdjustMultisample (int dir)
{
	if (sdl_has_multisample)
		selection.samples = hw_window_samples (selection.samples, gl_max_samples, dir);
}

void VID_MenuAdjustVSync (int dir)
{
	Cvar_SetValueQuick (&vid_vsync, hw_window_step_sync (vid_vsync.integer, dir));
	VID_ApplyVSync ();
}

void VID_MenuAdjustTexFilter (void)
{
	Cvar_Set ("gl_texturemode", (gl_filter_idx <= 2) ?
		"GL_LINEAR_MIPMAP_LINEAR" : "GL_NEAREST_MIPMAP_LINEAR");
}

void VID_MenuAdjustAnisotropy (int dir)
{
	int av;
	if (gl_max_anisotropy < 2) return;
	av = (int)gl_texture_anisotropy.value;
	if (dir < 0)
		av = (av <= 1) ? (int)gl_max_anisotropy : av / 2;
	else
	{
		av = av * 2;
		if (av > (int)gl_max_anisotropy) av = 1;
		if (av < 1) av = 2;
	}
	Cvar_SetValueQuick(&gl_texture_anisotropy, av);
}

